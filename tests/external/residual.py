"""Validate both FLAC Rice modes and fixed-width escape partitions on complete bit streams."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path
from typing import NamedTuple

from unicorn import UC_PROT_READ
from listings import ROOT
from differential.harness import HEAP
import flac
import words

RICE = ("1406CD410", "140653D60")
ENSURE = ("1406CF680", "140655FD0")
LENGTHS = (0x1408B2C20, 0x140799FB0)
READ = words.ROUTINES["FLAC__bitreader_read_rice_signed_block"]


def entries(index):
    return [(RICE[index], "read_residual_partitioned_rice_")]


def dependencies(index):
    return {pair[index]: "flac" for pair in (ENSURE, READ, words.ROUTINES["crc16_update_word_"],
                                            flac.ROUTINES["bitreader_read_raw_uint32"],
                                            flac.ROUTINES["bitreader_read_raw_int32"])}


class DecoderReference(NamedTuple):
    decoder: ct.CDLL
    tables: ct.CDLL


def compile_reference(out):
    lib = ROOT / "external/flac-1.2.1"
    src = lib / "src/libFLAC"
    path = out / "residual.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-fno-strict-aliasing", "-ffunction-sections",
                    "-mms-bitfields", "-fdata-sections", "-fvisibility=hidden", "-Wl,--gc-sections,-z,defs",
                    "-std=gnu99", "-fgnu89-inline", '-DVERSION="1.2.1"', "-DNDEBUG", "-DFLAC__NO_ASM",
                    "-I", lib / "include", "-I", src / "include", "-I", src,
                    Path(__file__).with_name("residual_reference.c"),
                    *(src / f"{u}.c" for u in ("bitreader", "crc", "bitmath", "format", "fixed", "lpc", "memory", "md5")), "-lm", "-o", path], check=True)
    decoder = ct.CDLL(str(path))
    fn = decoder.residual_reference
    fn.argtypes = [ct.c_void_p, ct.c_uint64, ct.c_uint, ct.c_uint, ct.c_int, ct.c_uint]
    fn.restype = ct.c_int
    subframe = decoder.subframe_reference
    subframe.argtypes = [ct.c_void_p, ct.c_uint64] + [ct.c_uint] * 5
    subframe.restype = ct.c_int
    decoder.header_reference.argtypes = [ct.c_void_p, ct.c_uint64, ct.c_uint]
    decoder.header_reference.restype = ct.c_int
    decoder.frame_reference.argtypes = [ct.c_void_p, ct.c_uint64, ct.c_int, ct.c_int, ct.POINTER(ct.c_int)]
    decoder.frame_reference.restype = ct.c_int
    decoder.sync_reference.argtypes = [ct.c_void_p, ct.c_uint64, ct.c_uint, ct.POINTER(ct.c_uint)]
    decoder.sync_reference.restype = ct.c_int
    return DecoderReference(decoder, words.compile_reference(out, "residual_tables.so"))


def encode(rng, size, prediction, partition, extended, prefix=""):
    """Return a word-aligned FLAC bitstream and the original signed samples."""
    width = 4 + extended
    fields, values = [prefix], []
    for part in range(1 << partition):
        count = (size >> partition) - (prediction if part == 0 else 0)
        if rng.randrange(3) == 0:
            fields.extend(["1" * width, "01000"])
            for _ in range(count):
                v = rng.randrange(-128, 128)
                fields.append(f"{v & 255:08b}")
                values.append(v)
        else:
            bits = rng.randrange(8)
            fields.append(f"{bits:0{width}b}")
            for _ in range(count):
                code = rng.randrange(8 << bits)
                fields.append("0" * (code >> bits) + "1")
                if bits:
                    fields.append(f"{code & ((1 << bits) - 1):0{bits}b}")
                values.append((code >> 1) ^ -(code & 1))
    return pack("".join(fields)), values


def pack(stream):
    stream += "0" * (-len(stream) % 32)
    raw = b"".join(int(stream[k:k+32], 2).to_bytes(4, "little") for k in range(0, len(stream), 32))
    return raw


def compare(machine, refs, count, rng, index):
    fn = refs.decoder.residual_reference
    words.tables(machine, refs.tables, index)
    addr = LENGTHS[index]
    if not any(lo <= addr <= hi for lo, hi, _ in machine.mu.mem_regions()):
        machine.mu.mem_map(addr & ~4095, 4096, UC_PROT_READ)
    machine.poke(addr, struct.pack("<5I", 4, 5, 5, 15, 31))
    va = RICE[index]
    for i in range(count):
        size = 16 << (i % 4)
        partition = (i // 4) % 4
        extended = (i // 16) % 2
        prediction = rng.randrange(min(12, (size >> partition) - 1) + 1)
        raw, samples = encode(rng, size, prediction, partition, extended)
        data = bytearray(7296)
        struct.pack_into("<QQ", data, 0, HEAP + 64, HEAP + 128)
        struct.pack_into("<Q", data, 128 + 0x60, int(READ[index], 16))
        struct.pack_into("<Q", data, 128 + 0x78, HEAP + 4608)
        struct.pack_into("<I", data, 128 + 0x558, size)
        struct.pack_into("<QII", data, 4608, HEAP + 4864, 256, 256)
        data[4864:4864 + len(raw)] = raw
        struct.pack_into("<QQI", data, 6016, HEAP + 6144, HEAP + 6400, 6)
        data[6144:] = b"\x5a" * 1152
        host = ct.create_string_buffer(bytes(data), len(data))
        result = fn(host, HEAP, prediction, partition, extended, size)
        if result != 1 or struct.unpack_from(f"<{len(samples)}i", host, 6656) != tuple(samples):
            raise AssertionError(f"upstream round trip failed at {i}")
        args = [data, prediction, partition, HEAP + 6016, HEAP + 6656, extended]
        got = machine.call(int(va, 16), args, "int")
        if got != (1, [host.raw], {}, []):
            diff = [(hex(k), a, b) for k, (a, b) in enumerate(zip(got[1][0], host.raw)) if a != b]
            raise AssertionError(f"{va} case {i}: {got[0]}, {diff[:8]}")
    print(f"{va} read_residual_partitioned_rice_: {count} cases", flush=True)
