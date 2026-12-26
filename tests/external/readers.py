"""Exercise the FLAC reader and Rice metadata lifecycle. Compare allocator arguments as well as memory."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_EXEC, UC_PROT_READ

from listings import ROOT
from differential.harness import HEAP

ROUTINES = {
    "cpu_info": (0, "1406CE260", "140654BB0"),
    "bitreader_delete": (1, "1406CE290", "140654BE0"),
    "bitreader_free": (2, "1406CE2D0", "140654C20"),
    "bitreader_init": (3, "1406CE3D0", "140654D20"),
    "bitreader_new": (4, "1406CE470", "140654DC0"),
    "format_entropy_coding_method_partitioned_rice_contents_clear": (5, "1406CF640", "140655F90"),
}
IMPORTS = [(0x1407AC78C, 0x1407AC846, 0x1407AC786), (0x1406A6A5E, 0x1406A6B18, 0x1406A6A58)]
Word = ct.c_uint64


def compile_reference(out):
    flac = ROOT / "external/flac-1.2.1"
    src = flac / "src/libFLAC"
    path = out / "readers.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-std=gnu99", "-fgnu89-inline", '-DVERSION="1.2.1"',
                    "-DNDEBUG", "-DFLAC__NO_ASM", "-I", flac / "include", "-I", src / "include",
                    "-O2", "-fwrapv", "-Wl,--wrap=malloc,--wrap=calloc,--wrap=free,-z,defs",
                    Path(__file__).with_name("reader_reference.c"),
                    *(src / f"{u}.c" for u in ("bitreader", "format", "cpu", "crc", "bitmath")),
                    "-o", path, "-lm"], check=True)
    ref = ct.CDLL(str(path)).reader_reference
    ref.argtypes = [ct.c_uint, ct.c_void_p, ct.c_void_p, ct.POINTER(Word), ct.POINTER(Word)]
    ref.restype = Word
    return ref


def compare(machine, ref, count, rng, index):
    malloc, calloc, free = IMPORTS[index]
    observe = {malloc: "q", calloc: "qq", free: "q"}
    page = malloc & ~4095
    machine.mu.mem_map(page, 4096, UC_PROT_READ | UC_PROT_EXEC)
    machine.poke(page, b"\xcc" * 4096)
    for name, row in ROUTINES.items():
        op, va = row[0], row[index + 1]
        for i in range(count):
            state = bytearray(rng.randbytes(128))
            cpu = struct.pack("<II", 0, 2) + rng.randbytes(48)
            if op in (1, 2, 5):
                struct.pack_into("<Q", state, 0, HEAP + 8192 if i % 2 else 0)
            if op == 5:
                struct.pack_into("<Q", state, 8, HEAP + 12288 if i // 2 % 2 else 0)
            if op == 3:
                state[:112] = bytes(112)
            target = HEAP + 16384 if i % 2 else 0
            callback, user = rng.getrandbits(48), rng.getrandbits(48)
            host = ct.create_string_buffer(bytes(state), len(state))
            log = (Word * 12)()
            result = ref(op, host, cpu, (Word * 3)(target, callback, user), log)
            events = []
            pos = 0
            while log[pos]:
                fn = IMPORTS[index][log[pos] - 1]
                end = pos + len(observe[fn]) + 1
                values = log[pos + 1:end]
                if fn == free and values == [ct.addressof(host)]:
                    values = [HEAP]
                events.append((fn, *values))
                pos = end
            ret = {3: "int", 4: "int64"}.get(op, "void")
            expected = (None if ret == "void" else result, [host.raw, cpu], {}, events)
            fakes = {malloc: lambda mu: target, calloc: lambda mu: target, free: lambda mu: None}
            got = machine.call(int(va, 16), [state, cpu, callback, user], ret, fakes=fakes, observe=observe)
            if got != expected:
                raise AssertionError(f"{va} {name} case {i}: result {got[0]} vs {expected[0]}, "
                                     f"events {got[3]} vs {events}, globals {got[2]}, "
                                     f"state differences {[k for k, (a,b) in enumerate(zip(got[1][0], host.raw)) if a != b]}")
        print(f"{va} FLAC__{name}: {count} cases", flush=True)
