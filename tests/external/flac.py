"""FLAC 1.2.1 metadata, alignment and prediction checks on independent MP and SP entries."""
import ctypes as ct
import struct
import subprocess

from listings import ROOT
from differential.harness import HEAP

# (multiplayer, campaign). Both sides are checked against the C independently.
ROUTINES = {
    "bitreader_bits_left_for_byte_alignment": ("1406CE270", "140654BC0"),
    "bitreader_clear": ("1406CE280", "140654BD0"),
    "bitreader_get_input_bits_unconsumed": ("1406CE310", "140654C60"),
    "bitreader_is_consumed_byte_aligned": ("1406CE460", "140654DB0"),
    "bitreader_reset_read_crc16": ("1406CF090", "1406559E0"),
    "bitmath_ilog2": ("1406CF490", "140655DE0"),
    "format_entropy_coding_method_partitioned_rice_contents_init": ("1406CF710", "140656060"),
    "fixed_restore_signal": ("1406CF4D0", "140655E20"),
    "lpc_restore_signal": ("1406CF720", "140656070"),
    "lpc_restore_signal_wide": ("1406CFFF0", "140656940"),
}


def compile_reference(out):
    flac = ROOT / "external/flac-1.2.1"
    src = flac / "src/libFLAC"
    path = out / "flac.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-std=gnu99", "-fgnu89-inline", '-DVERSION="1.2.1"',
                    "-DNDEBUG", "-DFLAC__NO_ASM", "-I", flac / "include", "-I", src / "include",
                    "-O2", "-fwrapv", *(src / f"{u}.c" for u in ("bitmath", "bitreader", "format", "fixed", "lpc", "crc")),
                    "-o", path, "-lm"], check=True)
    return ct.CDLL(str(path))


def integers(rng, n, limit):
    return struct.pack(f"<{n}i", *(rng.randint(-limit, limit) for _ in range(n)))


def prediction(name, fn, i, rng):
    # Warm-up samples precede the data pointer. Compare them and an untouched
    # trailer as well as the samples produced by the predictor.
    length = 1 + i % 30
    if name == "fixed_restore_signal":
        order = 1 + i % 4  # order zero calls an external memcpy
        residual = integers(rng, length, 8)
        data = integers(rng, order, 64) + rng.randbytes(length * 4 + 16)
        buf = ct.create_string_buffer(data, len(data))
        fn(residual, length, order, ct.byref(buf, order * 4))
        args = [residual, length, order, HEAP + 4096 + order * 4, data]
        return args, (None, [residual, buf.raw])
    # Higher orders use a jump table outside the listed function bytes.
    # Include large samples that distinguish the two accumulator widths.
    order = 1 + i % 12
    shift = 14 if i % 3 else 8
    coeff = integers(rng, order, 128)
    limit = 1 << (25 if i % 3 else 10)
    data = integers(rng, order, limit) + rng.randbytes(length * 4 + 16)
    residual = integers(rng, length, limit)
    dest = ct.create_string_buffer(data, len(data))
    fn(residual, length, coeff, order, shift, ct.byref(dest, order * 4))
    args = [residual, length, coeff, order, shift, HEAP + 8192 + order * 4, data]
    return args, (None, [residual, coeff, dest.raw])


def compare(machine, ref, count, rng, invoke, build_index):
    for name, pair in ROUTINES.items():
        va = pair[build_index]
        api = "FLAC__" + name
        fn = getattr(ref, api)
        fn.restype = ct.c_int if name.startswith(("bitreader_", "bitmath_")) else None
        if name == "bitreader_reset_read_crc16":
            fn.restype = None
        for i in range(count):
            if name.startswith(("lpc_", "fixed_")):
                args, expected = prediction(name, fn, i, rng)
            elif name == "bitmath_ilog2":
                n = (1 << (i % 32)) if i % 3 else rng.randint(1, 0xffffffff)
                args, expected = [n], (fn(ct.c_uint(n)), [])
            else:
                # The selected bitreader functions only inspect scalar fields.
                # Use no refill callback and never follow a buffer pointer.
                consumed = (i % 4) * 8 if name == "bitreader_reset_read_crc16" else i % 32
                prefix = struct.pack("<Q7I", 0, 128, rng.randrange(64, 128), i % 4, rng.randrange(64),
                                     consumed, rng.getrandbits(16), 0)
                state = prefix + rng.randbytes(220)
                if name.startswith("format_"):
                    state = rng.randbytes(64)
                buf = ct.create_string_buffer(state, len(state))
                extra = [rng.getrandbits(16)] if name == "bitreader_reset_read_crc16" else []
                args, expected = [state, *extra], (fn(buf, *extra), [buf.raw])
            invoke(machine, va, args, "int" if fn.restype else "void", expected, f"{api} case {i}")
        print(f"{va} {api}: {count} cases", flush=True)
