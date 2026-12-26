"""Compare zlib checksums, block metadata and bit emission, including untouched state."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from listings import ROOT
from differential.harness import HEAP

BLOCKS = {
    "bi_flush": ("14056EA20", "1404A76A0"),
    "bi_windup": ("14056EAB0", "1404A7730"),
    "_tr_stored_block": ("14056E8D0", "1404A7550"),
    "init_block": ("14056F560", "1404A81E0"),
    "set_data_type": ("140570170", "1404A8DF0"),
}
ADLER = ("14056A400", "1404A31A0")


def compile_reference(out):
    src = ROOT / "external/zlib-1.1.4"
    path = out / "deflate.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-DZ_PREFIX", "-I", src,
                    Path(__file__).with_name("deflate_reference.c"), src / "adler32.c", "-o", path], check=True)
    ref = ct.CDLL(str(path))
    ref.block_reference.argtypes = [ct.c_int, ct.c_void_p, ct.c_void_p, ct.c_void_p, ct.c_uint, ct.c_int]
    ref.block_reference.restype = None
    ref.z_adler32.argtypes = [ct.c_ulong, ct.c_void_p, ct.c_uint]
    ref.z_adler32.restype = ct.c_uint
    return ref


OPERATIONS = {"bi_flush": 0, "bi_windup": 1, "_tr_stored_block": 2, "init_block": 3, "set_data_type": 4}


def block_case(machine, ref, invoke, va, name, i, state, pending, valid, bits, src, length, final, out):
    op = OPERATIONS[name]
    stored = name == "_tr_stored_block"
    # The state occupies two pages. Only the stored-block case has
    # another input buffer before the backing pending buffer.
    struct.pack_into("<Q", state, 0x10, HEAP + (3 if stored else 2) * 4096)
    struct.pack_into("<I", state, 0x28, pending)
    struct.pack_into("<H", state, 0x1708, bits)
    struct.pack_into("<I", state, 0x170c, valid)
    if name == "set_data_type" and i % 2:
        state[0xb4:0x4b4] = bytes(1024)
        struct.pack_into("<H", state, 0xb4 + 4 * 65, 400)
        struct.pack_into("<H", state, 0xb4, 99 + i % 3)
    host = ct.create_string_buffer(bytes(state), len(state))
    buf = ct.create_string_buffer(out, len(out))
    ref.block_reference(op, host, buf, src, length, final)
    args = [state, src, length, final, out] if stored else [state, out]
    expected = [host.raw, src, buf.raw] if stored else [host.raw, buf.raw]
    invoke(machine, va, args, "void", (None, expected), f"{name} case {i}")


def compare(machine, ref, count, rng, invoke, build_index):
    for name, pair in BLOCKS.items():
        va = pair[build_index]
        for i in range(count):
            state = bytearray(rng.randbytes(0x1720))
            pending = i % 32
            valid = i % 17
            length = (i * 13) % 256
            final = (i // 3) % 2
            src = rng.randbytes(length + 16)
            out = rng.randbytes(320)
            block_case(machine, ref, invoke, va, name, i, state, pending, valid,
                       rng.getrandbits(valid), src, length, final, out)
        print(f"{va} {name}: {count} cases", flush=True)
    va = ADLER[build_index]
    for i in range(count):
        length = (0, 1, 15, 16, 17, 5551, 5552, 5553)[i] if i < 8 else rng.randrange(513)
        seed = rng.randrange(65521) | (rng.randrange(65521) << 16)
        payload = rng.randbytes(length + 16)
        expected = ct.c_int(ref.z_adler32(seed, payload, length)).value
        invoke(machine, va, [seed, payload, length], "int", (expected, [payload]), f"adler32 case {i}")
    print(f"{va} adler32: {count} cases", flush=True)
