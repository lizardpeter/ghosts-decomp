"""Compare FLAC stream synchronization and metadata dispatch from bounded buffers."""
import ctypes as ct
import struct

from unicorn import UC_PROT_READ
from unicorn.x86_const import UC_X86_REG_RDX
from listings import callback_pages
from differential.harness import HEAP
import flac
import metadata
import residual
import words

ROUTINES = {
    "find_metadata_": ("1406CB380", "140651CD0"),
    "frame_sync_": ("1406CB580", "140651ED0"),
    "FLAC__stream_decoder_get_decode_position": ("1406CA9F0", "140651340"),
    "read_metadata_": ("1406CC4C0", "140652E10"),
}
TELL = 0x180005000


def entries(index):
    return [(pair[index], name) for name, pair in ROUTINES.items()]


def dependencies(index):
    readers = ("is_consumed_byte_aligned", "get_input_bits_unconsumed", "bits_left_for_byte_alignment")
    return {**metadata.dependencies(index), metadata.FUNCTIONS["read_metadata_streaminfo_"][index + 1]: "flac",
            **{flac.ROUTINES["bitreader_" + r][index]: "flac" for r in readers}}


compile_reference = residual.compile_reference


def configure(machine, tables, index):
    words.tables(machine, tables, index)
    callback_pages(machine, [TELL])
    lengths = metadata.LENGTHS[index]
    if not any(lo <= lengths <= hi for lo, hi, _ in machine.mu.mem_regions()):
        machine.mu.mem_map(lengths & ~4095, 4096, UC_PROT_READ)
    machine.poke(lengths, struct.pack("<8I", 16, 16, 24, 24, 20, 3, 5, 36))
    machine.poke(lengths + 0x24, struct.pack("<I", 32))
    machine.poke(lengths + 0x148, struct.pack("<3I", 1, 7, 24))
    machine.poke(residual.LENGTHS[index] - 32, b"fLaC")
    machine.poke(words.TABLES[index][2] - (8 if not index else 16), b"ID3")


def payload(mode, rng, i):
    sync = bytes((255, 248 + i % 2))
    noise = b"\x11" * rng.randrange(16)
    if mode == 0:
        size = rng.randrange(32)
        id3 = b"ID3\x03\0\0\0\0\0" + bytes([size]) + rng.randbytes(size)
        return noise + (b"fLaC", sync, b"\xff" + sync, id3 + b"fLaC")[i % 4]
    if mode == 1:
        return noise + b"\xff" * (i % 3) + sync
    if mode == 2:
        return b""
    kind = (0, 1, 2, 4, 5, 6)[i // 2 % 6]
    body = metadata.payload(0, i, rng) if kind == 0 else rng.randbytes(rng.randint(4, 128))
    if not kind and i % 24 < 12:
        body = body[:-16] + bytes(16)
    return bytes([kind | (i % 2 << 7)]) + len(body).to_bytes(3, "big") + body


def compare(machine, refs, count, rng, index):
    configure(machine, refs.tables, index)
    for mode, (va, name) in enumerate(entries(index)):
        for i in range(count):
            body = payload(mode, rng, i)
            status = (i // 3) % 4
            position = rng.randrange(512, 1 << 32)
            values = (ct.c_uint * 3)(position, status, 0)
            data = bytearray(7808)
            struct.pack_into("<QQ", data, 0, HEAP + 64, HEAP + 128)
            data[64] = (0, 2, 3, 1)[mode]
            struct.pack_into("<Q", data, 128 + 0x10, TELL if status < 3 else 0)
            struct.pack_into("<Q", data, 128 + 0x68, HEAP + 48)
            struct.pack_into("<Q", data, 128 + 0x78, HEAP + 7168)
            struct.pack_into("<I", data, 128 + 0x1010, 1)
            struct.pack_into("<I", data, 128 + 0x1008, 1)
            struct.pack_into("<Q", data, 128 + 0x1ac0, 123)
            offset = 0
            if mode < 2 and i % 3 == 0:
                data[128 + 0xf88] = 1
                data[128 + 0xfc6] = body[0]
                body = body[1:]
            elif mode == 1:
                offset = rng.randint(1, 7)
                body = b"\0" + body
            elif mode == 2:
                offset = rng.randrange(32) if i % 2 else 8 * rng.randrange(4)
            struct.pack_into("<Q5I", data, 7168, HEAP + 7296, 128, 128, 0, 0, offset)
            raw = body.ljust(512, b"\0")
            data[7296:] = b"".join(raw[k:k + 4][::-1] for k in range(0, 512, 4))
            host = ct.create_string_buffer(bytes(data), len(data))
            result = refs.decoder.sync_reference(host, HEAP, mode, values)
            if mode != 2 and result != 1:
                raise AssertionError(f"upstream decoder rejected case {i}")

            def tell(mu):
                mu.mem_write(mu.reg_read(UC_X86_REG_RDX), struct.pack("<Q", position))
                return status

            dest = HEAP + (32 if mode == 2 else 128 + 0x1ac0)
            args = [data, dest] if mode == 2 else [data]
            trace = [(TELL, HEAP, dest, HEAP + 48)] * values[2]
            got = machine.call(int(va, 16), args, "int", fakes={TELL: tell}, observe={TELL: "qqq"})
            if got != (result, [host.raw], {}, trace):
                if not got[1]:
                    raise AssertionError((va, i, got))
                diff = [(hex(k), a, b) for k, (a, b) in enumerate(zip(got[1][0], host.raw)) if a != b]
                raise AssertionError(f"{va} case {i}: {got[0]}, {diff[:8]}, {got[3]} vs {trace}")
        print(f"{va} {name}: {count} cases", flush=True)
