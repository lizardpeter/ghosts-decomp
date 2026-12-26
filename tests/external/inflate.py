"""Exercise both Store zlib copies and MP's database copy against the same upstream callbacks."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_EXEC, UC_PROT_READ

from listings import ROOT
from differential.harness import HEAP

# MP, SP, MP db_ (separate on Windows, folded together in the PS4 symbols).
ROUTINES = {
    "inflate_blocks_free": ("14056C6E0", "1404A5360", "140694BD0"),
    "inflate_blocks_new": ("14056C780", "1404A5400", "140694C70"),
    "inflate_blocks_reset": ("14056C860", "1404A54E0", "140694D50"),
    "inflate_codes_free": ("14056CEC0", "1404A5B40", "1406953B0"),
    "inflate_codes_new": ("14056CED0", "1404A5B50", "1406953C0"),
}
ALLOC, FREE, CHECK = 0x700000, 0x700010, 0x700020
OBSERVE = {ALLOC: "qii", FREE: "qq", CHECK: "iqi"}
STREAM, PREVIOUS, HUFTS, WINDOW = (HEAP + i * 4096 for i in (1, 2, 3, 6))
Word = ct.c_uint64


def entries(index):
    for name, group in ROUTINES.items():
        yield group[index], name
        if index == 0:
            yield group[2], "db_" + name


def compile_reference(out):
    src = ROOT / "external/zlib-1.1.4"
    path = out / "inflate.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fno-strict-aliasing", "-ffunction-sections",
                    "-fvisibility=hidden", "-Wl,--gc-sections", "-Wl,-z,defs", "-I", src,
                    Path(__file__).with_name("inflate_reference.c"), src / "infblock.c",
                    src / "infcodes.c", "-o", path], check=True)
    ref = ct.CDLL(str(path)).inflate_reference
    ref.argtypes = [ct.c_uint, ct.c_void_p, ct.c_void_p, ct.c_void_p, ct.POINTER(Word), ct.POINTER(Word)]
    ref.restype = Word
    return ref


def trace(log):
    events = []
    pos = 0
    while log[pos]:
        address = {1: ALLOC, 2: FREE, 3: CHECK}[log[pos]]
        end = pos + 1 + len(OBSERVE[address])
        events.append((address, *log[pos + 1:end]))
        pos = end
    return events


def compare(machine, ref, count, rng, index):
    machine.mu.mem_map(ALLOC, 4096, UC_PROT_READ | UC_PROT_EXEC)
    machine.poke(ALLOC, b"\xcc" * 4096)
    for va, name in entries(index):
        op = {"inflate_blocks_free": 0, "inflate_blocks_new": 1, "inflate_blocks_reset": 2,
              "inflate_codes_free": 3, "inflate_codes_new": 4}[name.removeprefix("db_")]
        for i in range(count):
            mode = i % 10
            fail = i % 4 if op == 1 else i % 2 if op == 4 else 0
            callback = CHECK if (i // (4 if op == 1 else 10)) % 2 else 0
            previous = PREVIOUS if i // 20 % 2 else 0
            checksum, opaque = rng.getrandbits(32), rng.getrandbits(64)
            size = 1 << rng.randint(8, 15)
            bl, bd = rng.randint(1, 15), rng.randint(1, 15)
            tl, td = HUFTS + 8 * rng.randrange(500), HUFTS + 8 * rng.randrange(500, 1440)
            state, stream, old = (bytearray(rng.randbytes(n)) for n in (128, 112, 20))
            struct.pack_into("<QQQ", stream, 0x30, ALLOC, FREE, opaque)
            if op in (0, 2):
                struct.pack_into("<I", state, 0, mode)
                struct.pack_into("<QQ", state, 8, HUFTS + 64, HUFTS + 128)
                struct.pack_into("<QQQQQQ", state, 0x38, HUFTS, WINDOW, WINDOW + size,
                                 WINDOW + rng.randrange(size), WINDOW + rng.randrange(size), callback)
            args, ret = [([HEAP, STREAM], "int"), ([STREAM, callback, size], "int64"),
                         ([HEAP, STREAM, previous], "void"), ([HEAP, STREAM], "void"),
                         ([bl, bd, tl, td, STREAM], "int64")][op]
            host = [ct.create_string_buffer(bytes(buf), len(buf)) for buf in (state, stream, old)]
            inputs = (Word * 11)(HEAP, callback, fail, checksum, opaque, size, previous, bl, bd, tl, td)
            log = (Word * 32)()
            value = ref(op, *host, inputs, log)
            addresses = iter(0 if step == fail else p for step, p in enumerate((HEAP, HUFTS, WINDOW), 1))
            fakes = {ALLOC: lambda mu: next(addresses), FREE: lambda mu: None, CHECK: lambda mu: checksum}
            expected = (None if ret == "void" else value, [buf.raw for buf in host], {}, trace(log))
            got = machine.call(int(va, 16), [*args, state, stream, old], ret, fakes=fakes, observe=OBSERVE)
            if got != expected:
                diff = [(j, k, a, b) for j, (actual, want) in enumerate(zip(got[1], expected[1]))
                        for k, (a, b) in enumerate(zip(actual, want)) if a != b]
                raise AssertionError(f"{va} {name} case {i}: result {got[0]} vs {expected[0]}, "
                                     f"events {got[3]} vs {expected[3]}, globals {got[2]}, bytes {diff[:10]}")
        print(f"{va} {name}: {count} cases", flush=True)
