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
    "bitreader_read_raw_int32": ("1406CE580", "140654ED0"),
    "bitreader_read_raw_uint32": ("1406CE5D0", "140654F20"),
    "bitreader_read_raw_uint64": ("1406CE740", "140655090"),
    "bitreader_read_utf8_uint32": ("1406CEDE0", "140655730"),
    "bitreader_read_utf8_uint64": ("1406CEF20", "140655870"),
    "bitreader_read_byte_block_aligned_no_crc": ("1406CE480", "140654DD0"),
    "bitreader_skip_bits_no_crc": ("1406CF0A0", "1406559F0"),
    "bitreader_skip_byte_block_aligned_no_crc": ("1406CF1C0", "140655B10"),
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


def read_word(name, fn, i, rng, *, scalar_value=None):
    # Keep the cursor inside a word. Consuming its last bit invokes CRC code
    # that needs a separate lookup table absent from the instruction listings.
    n = 1 + i % 31
    offset = rng.randrange(32 - n)
    block = rng.randbytes(32)
    out = rng.randbytes(48)
    result = ct.create_string_buffer(out, len(out))
    if "utf8" in name:
        # Valid one- to three-byte encodings, excluding UTF-16 surrogates.
        lo, hi = [(0, 0x80), (0x80, 0x800), (0x800, 0xd800)][i % 3]
        codepoint = rng.randrange(lo, hi) if scalar_value is None else scalar_value
        if not 0 <= codepoint < 0x10000 or 0xd800 <= codepoint < 0xe000:
            raise ValueError("expected a one- to three-byte UTF-8 scalar")
        word = chr(codepoint).encode().ljust(4, b"\0")
        block = word[::-1] + block[4:]
        offset = 0
        raw = rng.randbytes(16)
        rawlen = bytes(4)
        raw_buf = ct.create_string_buffer(raw, len(raw))
        raw_size = ct.c_uint(0)
        extra = [out, raw, rawlen]
        host_args = [result, raw_buf, ct.byref(raw_size)]
        outputs = [result, raw_buf, raw_size]
    elif "skip_bits" in name or "skip_byte" in name:
        if "skip_byte" in name:
            offset = 0
            n = i % 24
        extra = host_args = [n]
        outputs = []
    else:
        if "byte_block" in name:
            n = i % 24
            offset = 0
        extra = [out, n]
        host_args = [result, n]
        outputs = [result]
    words = ct.create_string_buffer(block, len(block))
    scalar = struct.pack("<7I", 8, 8, 0, 0, offset, 0, 0) + bytes(220)
    br = ct.create_string_buffer(struct.pack("<Q", ct.addressof(words)) + scalar, 256)
    guest = struct.pack("<Q", HEAP + 4096 * (len(outputs) + 1))
    initial = guest + scalar
    value = fn(br, *host_args)
    if struct.unpack_from("<Q", br.raw)[0] != ct.addressof(words):
        raise AssertionError(f"{name}: unexpected buffer replacement")
    expected = [guest + br.raw[8:], *[bytes(x) for x in outputs], words.raw]
    return [initial, *extra, block], (value, expected)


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
            elif name.startswith(("bitreader_read_", "bitreader_skip_")):
                args, expected = read_word(name, fn, i, rng)
            elif name == "bitmath_ilog2":
                n = (1 << (i % 32)) if i % 3 else rng.randint(1, 0xffffffff)
                args, expected = [n], (fn(ct.c_uint(n)), [])
            else:
                # The selected bitreader functions only inspect scalar fields.
                # Use no refill callback and never follow a buffer pointer.
                consumed = (i % 4) * 8 if name == "bitreader_reset_read_crc16" else i % 32
                if name.startswith("format_"):
                    state = rng.randbytes(64)
                    buf = ct.create_string_buffer(state, len(state))
                    args, expected = [state], (fn(buf), [buf.raw])
                else:
                    payload = bytes(512)
                    words = ct.create_string_buffer(payload, len(payload))
                    fields = struct.pack("<7I", 128, rng.randrange(64, 128), i % 4, rng.randrange(64),
                                         consumed, rng.getrandbits(16), 0) + rng.randbytes(220)
                    buf = ct.create_string_buffer(struct.pack("<Q", ct.addressof(words)) + fields, 256)
                    guest = struct.pack("<Q", HEAP + 4096)
                    extra = [rng.getrandbits(16)] if name == "bitreader_reset_read_crc16" else []
                    args = [guest + fields, *extra, payload]
                    value = fn(buf, *extra)
                    if struct.unpack_from("<Q", buf.raw)[0] != ct.addressof(words):
                        raise AssertionError(f"{api}: unexpected buffer replacement")
                    expected = value, [guest + buf.raw[8:], words.raw]
            invoke(machine, va, args, "int" if fn.restype else "void", expected, f"{api} case {i}")
        print(f"{va} {api}: {count} cases", flush=True)
