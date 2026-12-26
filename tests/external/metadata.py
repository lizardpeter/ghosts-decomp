"""Compare selected FLAC metadata readers with the public FLAC 1.2.1 implementation."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_READ
from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX
from listings import ROOT, callback_pages
from differential.harness import HEAP
import flac
import words

FUNCTIONS = {
    "read_metadata_cuesheet_": (3, "1406CCB00", "140653450"),
    "read_metadata_streaminfo_": (0, "1406CD050", "1406539A0"),
    "read_metadata_picture_": (1, "1406CCE20", "140653770"),
    "read_metadata_vorbiscomment_": (2, "1406CD270", "140653BC0"),
}
LENGTHS = (0x1408B2D10, 0x14079A0A0)
CALLOC = (0x1407AC846, 0x1406A6B18)
SET = (0x1407AC6DE, 0x1406A69B6)
MALLOC = (0x1407AC78C, 0x1406A6A5E)


def entries(index):
    return [(row[index + 1], name) for name, row in FUNCTIONS.items()]


def dependencies(index):
    calls = ("skip_bits_no_crc", "read_raw_uint32", "read_raw_uint64", "skip_byte_block_aligned_no_crc", "read_byte_block_aligned_no_crc")
    return {**{flac.ROUTINES["bitreader_" + f][index]: "flac" for f in calls},
            words.ROUTINES["crc16_update_word_"][index]: "flac",
            words.ROUTINES["FLAC__bitreader_read_uint32_little_endian"][index]: "flac"}


def compile_reference(out):
    lib = ROOT / "external/flac-1.2.1"
    src = lib / "src/libFLAC"
    path = out / "metadata.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-fno-strict-aliasing", "-ffunction-sections",
                    "-mms-bitfields", "-fdata-sections", "-fvisibility=hidden", "-Wl,--gc-sections,-z,defs,--wrap=malloc,--wrap=calloc",
                    "-std=gnu99", "-fgnu89-inline", '-DVERSION="1.2.1"', "-DNDEBUG", "-DFLAC__NO_ASM",
                    "-I", lib / "include", "-I", src / "include", "-I", src,
                    Path(__file__).with_name("metadata_reference.c"),
                    *(src / f"{u}.c" for u in ("bitreader", "crc", "bitmath", "format")), "-lm", "-o", path], check=True)
    fn = ct.CDLL(str(path)).metadata_reference
    fn.argtypes = [ct.c_uint, ct.c_void_p, ct.c_uint64, ct.c_uint, ct.POINTER(ct.c_uint64)]
    return fn, words.compile_reference(out, "metadata_tables.so")


def payload(op, i, rng):
    if op == 0:
        rate = rng.choice((8000, 22050, 44100, 48000, 96000))
        size = rng.choice((8, 16, 20, 24))
        info = (rate << 44) | (i % 8 << 41) | ((size - 1) << 36) | rng.getrandbits(36)
        return struct.pack(">HH6xQ16s", 256, 4096, info, rng.randbytes(16))
    if op == 1:
        desc = b"sample" * (i % 8)
        link = f"https://example.invalid/{i}".encode()
        return (struct.pack(">II3sI", 3, 3, b"-->", len(desc)) + desc
                + struct.pack(">5I", 0, 0, 0, 0, len(link)) + link)
    if op == 3:
        # One track with a single index followed by a lead-out track.
        header = struct.pack(">128sQ259xB", str(i).encode(), 0, 2)
        track = struct.pack(">QB12s14xB", 0, 1, b"", 1)
        point = struct.pack(">QB3x", 0, 1)
        leadout = struct.pack(">QB12s14xB", rng.randint(1000, 1000000), 255, b"", 0)
        return header + track + point + leadout
    vendor = (b"test" + str(i).encode()) if i % 2 else b""
    comments = [f"TRACKNUMBER={i+j}".encode() for j in range(i % 6)]
    return (struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", len(comments))
            + b"".join(struct.pack("<I", len(c)) + c for c in comments))


def compare(machine, refs, count, rng, index):
    fn, tables = refs
    alloc = MALLOC[index]
    calloc, clear = CALLOC[index], SET[index]
    callback_pages(machine, [alloc, calloc, clear])

    def zeroed(mu):
        slot = next(slots)
        length = mu.reg_read(UC_X86_REG_RCX) * mu.reg_read(UC_X86_REG_RDX)
        if length > 256:
            raise ValueError("allocation exceeds the test slot")
        mu.mem_write(slot, bytes(length))
        return slot
    # The listing omits the published bit field widths and CRC tables.
    lengths = LENGTHS[index]
    if not any(lo <= lengths <= hi for lo, hi, _ in machine.mu.mem_regions()):
        machine.mu.mem_map(lengths & ~4095, 4096, UC_PROT_READ)
    machine.poke(lengths, struct.pack("<8I", 16, 16, 24, 24, 20, 3, 5, 36))
    machine.poke(lengths + 0x128, struct.pack("<8I", *([32] * 8)))
    machine.poke(lengths + 0x44, struct.pack("<15I", 64, 8, 24, 64, 8, 96, 1, 1, 110, 8,
                                            1024, 64, 1, 2071, 8))
    words.tables(machine, tables, index)
    for va, name in entries(index):
        op = FUNCTIONS[name][0]
        for i in range(count):
            raw = payload(op, i, rng)
            data = bytearray(6144)
            struct.pack_into("<QQ", data, 0, HEAP + 64, HEAP + 128)
            struct.pack_into("<Q", data, 128 + 0x78, HEAP + 1024)
            struct.pack_into("<QII", data, 1024, HEAP + 2048, 128, 128)
            raw = raw.ljust(512, b"\0")
            data[2048:2560] = b"".join(raw[k:k+4][::-1] for k in range(0, 512, 4))
            data[4096:] = b"\x5a" * 2048
            args = [data, i % 2, 34] if op == 0 else [data, HEAP + 1536]
            host = ct.create_string_buffer(bytes(data), len(data))
            sizes = (ct.c_uint64 * 8)()
            result = fn(op, host, HEAP, i % 2, sizes)
            if result != 1:
                raise AssertionError(f"upstream rejected {name} case {i}")
            slots = iter(HEAP + 4096 + slot * 256 for slot in range(8))
            events = [(calloc, n >> 32, n & 0xffffffff) if n >> 32 else (alloc, n) for n in sizes if n]
            fakes = {alloc: lambda mu: next(slots), calloc: zeroed, clear: machine._memset}
            got = machine.call(int(va, 16), args, "int", fakes=fakes, observe={alloc: "q", calloc: "qq"})
            if got != (1, [host.raw], {}, events):
                diff = [(hex(k), a, b) for k, (a, b) in enumerate(zip(got[1][0], host.raw)) if a != b]
                raise AssertionError(f"{va} {name} case {i}: {got[0]}, {got[3]} vs {events}, {diff[:8]}")
        print(f"{va} {name}: {count} cases", flush=True)
