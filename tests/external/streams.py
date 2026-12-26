"""Compare the Store inflate API on the shared stream prefix and allocation graph."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_EXEC, UC_PROT_READ

from listings import ROOT
from differential.harness import HEAP
from inflate import ALLOC, FREE, Word

ROUTINES = {
    "inflateInit_": ("14056D990", "1404A6610", "140695E80"),
    "inflateInit2_": ("14056D7D0", "1404A6450", "140695CC0"),
    "inflateEnd": ("14056D770", "1404A63F0", "140695C60"),
}
CHECK = (0x14056A400, 0x1404A31A0, 0x1406940C0)
INTERNAL, BLOCKS, TREES, WINDOW = [HEAP + offset for offset in (128, 192, 4096, 16384)]


def entries(index):
    for name, group in ROUTINES.items():
        yield group[index], name
        if index == 0:
            yield group[2], "db_" + name


def selected(index):
    from inflate import entries as blocks
    return {va: "zlib" for va, _ in [*blocks(index), *entries(index)]}


def compile_reference(out):
    src = ROOT / "external/zlib-1.1.4"
    path = out / "streams.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fno-strict-aliasing", "-ffunction-sections",
                    "-fvisibility=hidden", "-Wl,--gc-sections,-z,defs,--wrap=adler32", "-I", src,
                    "-include", Path(__file__).with_name("stream_types.h"),
                    Path(__file__).with_name("stream_reference.c"), src / "infblock.c", src / "infcodes.c",
                    src / "adler32.c", "-o", path], check=True)
    ref = ct.CDLL(str(path)).stream_reference
    ref.argtypes = [ct.c_uint, ct.c_void_p, ct.c_int, ct.c_char_p, ct.c_int, ct.POINTER(Word), ct.POINTER(Word)]
    ref.restype = ct.c_int
    return ref


def compare(machine, ref, count, rng, index):
    # These callback fakes are scoped to this call. The database build
    # has no listing for its initial checksum callback.
    pages = {p for start, end, _ in machine.mu.mem_regions() for p in range(start, end + 1, 4096)}
    for target in (ALLOC, CHECK[index], *([CHECK[2]] if index == 0 else [])):
        page = target & ~4095
        if page not in pages:
            machine.mu.mem_map(page, 4096, UC_PROT_READ | UC_PROT_EXEC)
            machine.poke(page, b"\xcc" * 4096)
            pages.add(page)
    for va, name in entries(index):
        op = {"inflateInit_": 0, "inflateInit2_": 1, "inflateEnd": 2}[name.removeprefix("db_")]
        checksum = CHECK[2 if name.startswith("db_") else index]
        stream_size = 88 if name.startswith("db_") else 80
        observe = {ALLOC: "qii", FREE: "qq", checksum: "iqi"}
        for i in range(count):
            fail = i % 5
            w = (8, 15, -8, -15, 7, 16, 0, -16, 9, 12, 14)[i // 5 % 11]
            version = (b"1.1.4", b"2.0", None, b"1")[i % 4] if i % 13 == 0 else b"1.1.4"
            size = (168 - stream_size) if i % 23 == 1 else stream_size
            data = bytearray(384)
            data[:40] = rng.randbytes(40)
            data[72:80] = rng.randbytes(8)
            data[304:352] = rng.randbytes(48)
            struct.pack_into("<QQQ", data, 48, ALLOC, FREE, rng.getrandbits(64))
            if version:
                data[352:352 + len(version)] = version
            if op == 2:
                struct.pack_into("<Q", data, 40, INTERNAL if i % 5 else 0)
                struct.pack_into("<Q", data, 56, FREE if i % 7 else 0)
                struct.pack_into("<Q", data, 152, BLOCKS if i % 3 else 0)
                struct.pack_into("<QQ", data, 192 + 56, TREES, WINDOW)
            host = ct.create_string_buffer(bytes(data), 16384 + 32768)
            log = (Word * 40)()
            value = ref(op, host, w, version, size, (Word * 4)(HEAP, fail, checksum, stream_size), log)
            events = []
            pos = 0
            while log[pos]:
                fn = (ALLOC, FREE, checksum)[log[pos] - 1]
                end = pos + len(observe[fn]) + 1
                events.append((fn, *log[pos + 1:end]))
                pos = end
            ptr = HEAP + 352 if version else 0
            args = ([data, ptr, size], [data, w, ptr, size], [data])[op]
            addresses = iter(0 if step == fail else p for step, p in enumerate((INTERNAL, BLOCKS, TREES, WINDOW), 1))
            fakes = {ALLOC: lambda mu: next(addresses), FREE: lambda mu: None, checksum: lambda mu: 1}
            expected = (value, [host[:len(data)]], {}, events)
            got = machine.call(int(va, 16), args, "int", fakes=fakes, observe=observe)
            if got != expected:
                diff = [(k, a, b) for k, (a, b) in enumerate(zip(got[1][0], expected[1][0])) if a != b]
                raise AssertionError(f"{va} {name} case {i}: result {got[0]} vs {value}, "
                                     f"events {got[3]} vs {events}, globals {got[2]}, bytes {diff[:10]}")
        print(f"{va} {name}: {count} cases", flush=True)
