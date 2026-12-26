"""Check FLAC word boundaries using the upstream library's read-only tables as explicit inputs."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_READ

import flac
from differential.harness import HEAP
from listings import ROOT

ROUTINES = {
    "FLAC__crc8": ("1406CF4A0", "140655DF0"),
    "crc16_update_word_": ("1406CF3D0", "140655D20"),
    "FLAC__bitreader_get_read_crc16": ("1406CE330", "140654C80"),
    "FLAC__bitreader_read_uint32_little_endian": ("1406CEB00", "140655450"),
    "FLAC__bitreader_read_unary_unsigned": ("1406CEBC0", "140655510"),
    "FLAC__bitreader_read_rice_signed_block": ("1406CE7E0", "140655130"),
}
TABLES = [(0x1408B2A00, 0x1408B2B00, 0x140BDA7A0), (0x140799D90, 0x140799E90, 0x140A797D0)]


def selected(index):
    return {pair[index]: "flac" for pair in [*ROUTINES.values(), flac.ROUTINES["bitreader_read_raw_uint32"]]}


def compile_reference(out, filename="words.so"):
    lib = ROOT / "external/flac-1.2.1"
    src = lib / "src/libFLAC"
    path = out / filename
    subprocess.run(["cc", "-shared", "-fPIC", "-std=gnu99", "-fgnu89-inline", '-DVERSION="1.2.1"',
                    "-DNDEBUG", "-DFLAC__NO_ASM", "-I", lib / "include", "-I", src / "include", "-I", src,
                    "-O2", "-fwrapv", Path(__file__).with_name("words_reference.c"),
                    src / "crc.c", src / "bitmath.c", "-o", path, "-lm"], check=True)
    ref = ct.CDLL(str(path))
    ref.unary_table.restype = ct.c_void_p
    ref.FLAC__crc8.restype = ct.c_byte
    ref.FLAC__bitreader_get_read_crc16.restype = ct.c_short
    ref.update_word.restype = None
    return ref


def tables(machine, ref, index):
    # No Store data pages are present in the listings. Supply only the three
    # known upstream tables at the RIP-relative addresses used by these routines.
    payloads = (ct.string_at(ref.unary_table(), 256),
                bytes((ct.c_ubyte * 256).in_dll(ref, "FLAC__crc8_table")),
                bytes((ct.c_uint * 256).in_dll(ref, "FLAC__crc16_table")))
    mapped = {p for lo, hi, _ in machine.mu.mem_regions() for p in range(lo, hi + 1, 4096)}
    for addr, data in zip(TABLES[index], payloads, strict=True):
        for page in {addr & ~4095, (addr + len(data) - 1) & ~4095} - mapped:
            machine.mu.mem_map(page, 4096, UC_PROT_READ)
            mapped.add(page)
        machine.poke(addr, data)


def word_case(name, fn, i, rng):
    consumed = i % 32
    data = rng.randbytes(128)
    initial = rng.randbytes(80)
    dest = ct.create_string_buffer(initial, len(initial))
    args, host, outputs = [initial], [dest], [dest]
    ret = "int"
    if name == "crc16_update_word_":
        word = rng.getrandbits(32)
        args, host, outputs = [word], [ct.c_uint(word)], []
        ret = "void"
    elif name.endswith("get_read_crc16"):
        consumed = i % 4 * 8
        args, host, outputs = [], [], []
        ret = "short"
    elif name.endswith("unary_unsigned"):
        # Force the first set bit to occur after 0–159 zero bits.
        leading = i % 160 + consumed
        data = (1 << (255 - leading)).to_bytes(32, "big")
        data = b"".join(data[k:k + 4][::-1] for k in range(0, 32, 4)) + rng.randbytes(96)
    elif name.endswith("rice_signed_block"):
        # The high bit in each byte caps the unary prefix at seven bits.
        # Even 16 full (7 + 1 + 31)-bit codes fit without a refill.
        data = bytes(x | 128 for x in data)
        params = [i % 17, i % 32]
        args.extend(params)
        host.extend(params)
    align = 8 * rng.randint(0, consumed // 8)
    fields = struct.pack("<7I", 32, 32, 0, 0, consumed, rng.getrandbits(16), align) + bytes(92)
    block = ct.create_string_buffer(data, len(data))
    reader = ct.create_string_buffer(struct.pack("<Q", ct.addressof(block)) + fields, 128)
    guest = struct.pack("<Q", HEAP + 4096 * (1 + len(outputs)))
    value = fn(reader, *host)
    if struct.unpack_from("<Q", reader.raw)[0] != ct.addressof(block):
        raise AssertionError(f"{name}: unexpected buffer replacement")
    want = [guest + reader.raw[8:], *[buf.raw for buf in outputs], block.raw]
    return [guest + fields, *args, data], ret, (value, want)


def compare(machine, ref, count, rng, invoke, index):
    tables(machine, ref, index)
    for name, pair in ROUTINES.items():
        va = pair[index]
        fn = ref.update_word if name == "crc16_update_word_" else getattr(ref, name)
        for i in range(count):
            if name == "FLAC__crc8":
                length = i % 256
                payload = rng.randbytes(length + 16)
                # A seeded third argument distinguishes crc8_update_block, which
                # writes through the pointer instead of returning a byte.
                seed = b"\x55" * 16
                args = [payload, length, seed]
                ret, expected = "char", (fn(payload, length), [payload, seed])
            else:
                args, ret, expected = word_case(name, fn, i, rng)
            invoke(machine, va, args, ret, expected, f"{name} case {i}")
        print(f"{va} {name}: {count} cases", flush=True)
