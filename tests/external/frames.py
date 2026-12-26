"""Complete synthetic FLAC mono and stereo frames with preallocated decoder buffers."""
import ctypes as ct
import struct

from unicorn import UC_PROT_READ
from listings import callback_pages
from differential.harness import HEAP
import flac
import headers
import metadata
import residual
import subframes
import words

FRAME = ("1406CB800", "140652150")
WRITE = ("1406CE030", "140654980")
CLIENT_WRITE = 0x180001000
CLIENT_ERROR = 0x180001020


def entries(index):
    return [(FRAME[index], "read_frame_"), (WRITE[index], "write_audio_frame_to_client_")]


def dependencies(index):
    routines = ("reset_read_crc16", "is_consumed_byte_aligned", "bits_left_for_byte_alignment")
    pairs = [flac.ROUTINES["bitreader_" + r] for r in routines]
    pairs += [words.ROUTINES["FLAC__bitreader_get_read_crc16"], headers.ENTRY,
              subframes.ROUTINES["read_subframe_"]]
    return {**headers.dependencies(index), **{pair[index]: "flac" for pair in pairs},
            flac.ROUTINES["bitreader_read_raw_int32"][index]: "flac"}


compile_reference = residual.compile_reference


def payload(tables, rng, i):
    # Encode constant and verbatim subframes directly from stereo PCM samples.
    assignment = (0, 1, 8, 9, 10)[i % 5]
    size = rng.randint(16, 128)
    head = bytes([255, 248, 0x69, assignment << 4 | 8, 0, size - 1])
    head += bytes([tables.FLAC__crc8(head, len(head)) & 255])
    n = 1 if (i // 5) % 2 else size
    left, right = [[rng.randint(-32768, 32767) for _ in range(n)] for _ in range(2)]
    side = [a - b for a, b in zip(left, right)]
    mid = [(a + b) >> 1 for a, b in zip(left, right)]
    channels = {0: [(16, left)], 1: [(16, left), (16, right)], 8: [(16, left), (17, side)],
                9: [(17, side), (16, right)], 10: [(16, mid), (17, side)]}[assignment]
    bits = ""
    for width, values in channels:
        bits += "00000000" if n == 1 else "00000010"
        bits += "".join(f"{v & ((1 << width) - 1):0{width}b}" for v in values)
    bits += "0" * (-len(bits) % 8)
    body = head + int(bits, 2).to_bytes(len(bits) // 8, "big")
    corrupt = (i // 10) % 3 == 1
    footer = tables.FLAC__crc16(body, len(body)) ^ corrupt
    expected = []
    for values in (left, right)[:len(channels)]:
        expected.append([0] * size if corrupt else values * (size // n))
    return body + footer.to_bytes(2, "big"), expected


def compare(machine, refs, count, rng, index):
    tables = refs.tables
    words.tables(machine, tables, index)
    headers.configure(machine, index)
    footer = residual.LENGTHS[index] + 0xb4
    if not any(lo <= footer <= hi for lo, hi, _ in machine.mu.mem_regions()):
        machine.mu.mem_map(footer & ~4095, 4096, UC_PROT_READ)
    machine.poke(footer, struct.pack("<I", 16))
    clear, copy = metadata.SET[index], subframes.COPY[index]
    observe = {CLIENT_WRITE: "qqqq", CLIENT_ERROR: "qiq"}
    callback_pages(machine, [*observe, clear, copy])
    for write_only, (va, name) in enumerate(entries(index)):
        for i in range(count):
            full = (i // 30) % 3 != 2
            status = (i // 30) % 3 == 1 if not write_only else i % 2
            events = (ct.c_int * 3)(status, 0, 0)
            data = bytearray(10496)
            struct.pack_into("<QQ", data, 0, HEAP + 64, HEAP + 128)
            struct.pack_into("<I", data, 64, 3)
            struct.pack_into("<Q", data, 128 + 0x28, CLIENT_WRITE)
            struct.pack_into("<Q", data, 128 + 0x38, CLIENT_ERROR)
            struct.pack_into("<Q", data, 128 + 0x68, HEAP + 48)
            struct.pack_into("<3Q", data, 128 + 0x78, HEAP + 7168, HEAP + 8448, HEAP + 8960)
            struct.pack_into("<2Q", data, 128 + 0xc0, HEAP + 9472, HEAP + 9984)
            struct.pack_into("<2I", data, 128 + 0x1c0, 128, 2)
            if write_only:
                data[128 + 0x1d8] = (i // 2) % 2
                data[128 + 0x1008] = 1 - data[128 + 0x1d8]
                struct.pack_into("<5I", data, 128 + 0x558, rng.randint(16, 128), 44100, 2, 0, 16)
                args = [data, HEAP + 128 + 0x558, HEAP + 128 + 0x80]
            else:
                body, expected = payload(tables, rng, i)
                data[128 + 0xfc4:128 + 0xfc6] = body[:2]
                struct.pack_into("<QII", data, 7168, HEAP + 7296, 256, 256)
                raw = body[2:].ljust(1024, b"\0")
                data[7296:8320] = b"".join(raw[k:k + 4][::-1] for k in range(0, 1024, 4))
                args = [data, HEAP + 32, full]
            data[8448:] = b"\x5a" * 2048
            host = ct.create_string_buffer(bytes(data), len(data))
            result = refs.decoder.frame_reference(host, HEAP, write_only, full, events)
            if not write_only:
                if host.raw[32] != 1 or result != int(not (full and status)):
                    raise AssertionError(f"upstream frame read failed at {i}")
                if full:
                    for ch, samples in enumerate(expected):
                        if struct.unpack_from(f"<{len(samples)}i", host, 8448 + ch * 512) != tuple(samples):
                            raise AssertionError(f"PCM round trip failed at {i}")
            trace = []
            if events[2]:
                trace.append((CLIENT_ERROR, HEAP, events[2] - 1, HEAP + 48))
            if events[1] != int(full or write_only):
                raise AssertionError(f"unexpected upstream write count at {i}")
            if events[1]:
                trace.append((CLIENT_WRITE, HEAP, HEAP + 128 + 0x558, HEAP + 128 + 0x80, HEAP + 48))
            fakes = {clear: machine._memset, copy: machine._memmove,
                     CLIENT_WRITE: lambda mu: status, CLIENT_ERROR: lambda mu: None}
            got = machine.call(int(va, 16), args, "int", fakes=fakes, observe=observe)
            if got != (result, [host.raw], {}, trace):
                if not got[1]:
                    raise AssertionError((va, i, got))
                diff = [(hex(k), a, b) for k, (a, b) in enumerate(zip(got[1][0], host.raw)) if a != b]
                raise AssertionError(f"{va} case {i}: {got[0]}, {diff[:8]}, {got[3]} vs {trace}")
        print(f"{va} {name}: {count} cases", flush=True)
