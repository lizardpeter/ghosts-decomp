"""Exercise the pinned zlib 1.1.4 MiniZip reader on synthetic ZIP files."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from listings import ROOT, callback_pages
from zlib_extra import check_result
import zlib_state_archive as archive

CRC, CRC_TABLE = "14056A570", 0x140874840


def entries(index):
    if index == 0:
        yield CRC, "crc32"
    for name, pair in archive.ROUTINES.items():
        yield pair[index], name


def dependencies(index):
    return {}


def compile_reference(out):
    src = ROOT / "external/zlib-1.1.4"
    path = out / "zlib_state.so"
    units = ("crc32", "adler32", "deflate", "trees", "inflate", "infcodes", "inffast", "infblock", "inftrees", "infutil", "zutil")
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fno-strict-aliasing", "-I", src,
                    "-I", src / "contrib/minizip", "-include", Path(__file__).with_name("stream_types.h"),
                    Path(__file__).with_name("zlib_state_unzip.c"), *(src / f"{unit}.c" for unit in units),
                    "-Wl,-Bsymbolic,-z,defs", "-o", path], check=True)
    ref = ct.CDLL(str(path))
    ref.crc32.argtypes = [ct.c_uint32, ct.c_void_p, ct.c_uint]
    ref.crc32.restype = ct.c_uint32
    ref.get_crc_table.argtypes = []
    ref.get_crc_table.restype = ct.c_void_p
    archive.configure(ref)
    return ref


def checksum(machine, ref, rng, i):
    # ZIP CRC-32 is a file checksum. Exercise all tails of the eight-byte
    # batching loop, including continuation from an earlier data segment.
    n = i if i < 24 else 8 * rng.randrange(256) + i % 8
    prefix = rng.randbytes(rng.randrange(128)) if i % 3 else b""
    start = ref.crc32(0, prefix, len(prefix))
    data = rng.randbytes(n + 32)
    expected = ref.crc32(0, prefix + data, len(prefix) + n)
    got = machine.call(int(CRC, 16), [start, data, n], "int")
    check_result(CRC, "crc32", i, got, ct.c_int32(expected).value, data, [])


def compare(machine, ref, count, rng, index):
    if index == 0:
        callback_pages(machine, [CRC_TABLE, CRC_TABLE + 1023])
        machine.poke(CRC_TABLE, ct.string_at(ref.get_crc_table(), 1024))
    archive.setup(machine, index)
    for va, name in entries(index):
        for i in range(count):
            if va == CRC:
                checksum(machine, ref, rng, i)
            else:
                check_result(va, name, i, *archive.compare(machine, ref, rng, va, name, i, index))
        print(f"{va} {name}: {count} cases", flush=True)
