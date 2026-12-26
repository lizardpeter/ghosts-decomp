"""Check the embedded JPEG stream and the ordering of component cleanup calls."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_READ
from listings import ROOT, callback_pages
from differential.harness import HEAP

READ, FREE = 0x180003000, 0x180003020
SLOTS = {0x140805100: READ, 0x14BAD70C0: FREE}


def entries(index):
    return [] if index else [("140699810", "refill_buffer"), ("140696AE0", "cleanup_jpeg")]


def compile_reference(out):
    path = out / "jpeg_io.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-fno-strict-aliasing",
                    "-I", ROOT / "external/stb_image-1.33", Path(__file__).with_name("jpeg_io_reference.c"),
                    "-Wl,--wrap=free,-z,defs", "-o", path, "-lm"], check=True)
    fn = ct.CDLL(str(path)).io_reference
    fn.argtypes = [ct.c_void_p, ct.c_uint64, ct.c_int, ct.POINTER(ct.c_uint64)]
    fn.restype = None
    return fn


def compare(machine, ref, count, rng, index):
    callback_pages(machine, SLOTS.values())
    for slot, target in SLOTS.items():
        machine.mu.mem_map(slot & ~4095, 4096, UC_PROT_READ)
        machine.poke(slot, struct.pack("<Q", target))
    for cleanup, (va, name) in enumerate(entries(index)):
        for i in range(count):
            if cleanup:
                data = bytearray(0x3800)
                n = i % 5
                struct.pack_into("<I", data, 8, n)
                for c in range(4):
                    raw = HEAP + 0x5000 + 128 * c + rng.randrange(16) if rng.randrange(2) else 0
                    line = HEAP + 0x6000 + 128 * c if rng.randrange(2) else 0
                    struct.pack_into("<3Q", data, 0x3678 + 72*c, (raw + 15) & ~15, raw, line)
                length = -1
            else:
                length = (0, 1, 128, rng.randint(2, 127))[i % 4]
                data = bytearray(rng.randbytes(384))
                struct.pack_into("<QI", data, 16, HEAP + 256, 128)
                struct.pack_into("<IQQ", data, 156, 1, HEAP + 156, HEAP + 156)
            host = ct.create_string_buffer(bytes(data), len(data))
            log = (ct.c_uint64 * 9)()
            ref(host, HEAP, length, log)
            if cleanup:
                trace = [(FREE, p) for p in log if p]
            else:
                trace = [(READ, HEAP + 28, 1, log[0], HEAP + 256)]

            def read(mu):
                if length:
                    mu.mem_write(HEAP + 28, bytes(data[256:256 + length]))
                return length

            got = machine.call(int(va, 16), [data], "void", observe={READ: "qqqq", FREE: "q"},
                               fakes={READ: read, FREE: lambda mu: None})
            if got != (None, [host.raw], {}, trace):
                raise AssertionError(f"{va} case {i}: {got[0]}, {got[3]} vs {trace}")
        print(f"{va} {name}: {count} cases", flush=True)
