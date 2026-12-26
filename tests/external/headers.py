"""FLAC frame headers using only switch cases explicitly labelled in each listing."""
import ctypes as ct
import re
import struct

from listings import ROOT
from differential.harness import HEAP
from tools.external.source_traces import BUILDS, HEADER, INSTRUCTION, read_rows
import flac
import residual
import words

ENTRY = ("1406CBD50", "1406526A0")
DISPATCH = (0x1406CC420, 0x140652D70)
LABELS = ({0, 1, 2, 6, 8}, {*range(13), 15}, set(range(7)))


def entries(index):
    return [(ENTRY[index], "read_frame_header_")]


def dependencies(index):
    return {pair[index]: "flac" for pair in (
        flac.ROUTINES["bitreader_read_raw_uint32"], flac.ROUTINES["bitreader_read_utf8_uint32"],
        flac.ROUTINES["bitreader_read_utf8_uint64"], words.ROUTINES["crc16_update_word_"],
        words.ROUTINES["FLAC__crc8"])}


compile_reference = residual.compile_reference


def targets(lines):
    groups = []
    pending = None
    for line in lines:
        if pending is not None:
            ins = INSTRUCTION.match(line)
            if not ins:
                raise ValueError("missing instruction for labelled case")
            groups[-1][pending] = int(ins[1], 16)
            pending = None
        if line.startswith("switchD:"):
            groups.append({})
        if line.startswith("caseD_"):
            label = re.fullmatch(r"caseD_([0-9a-f]):", line.strip())
            if not groups or not label or int(label[1], 16) in groups[-1]:
                raise ValueError("unexpected switch label")
            pending = int(label[1], 16)
    if pending is not None or tuple(map(set, groups)) != LABELS:
        raise ValueError("unexpected FLAC frame header switches")
    return groups


def configure(machine, index):
    folder = ROOT / "analysis" / BUILDS[index]
    source = next(r["source"] for r in read_rows(folder / "functions.tsv") if r["va"] == ENTRY[index])
    active = False
    lines = []
    with (folder / "disasm" / (source + ".asm")).open() as stream:
        for line in stream:
            if match := HEADER.match(line):
                if active:
                    break
                active = match[1] == ENTRY[index]
            elif active:
                lines.append(line)
    for table, group in enumerate(targets(lines)):
        for case, pc in group.items():
            slot = DISPATCH[index] + 64 * table + case * 4
            if machine.mu.mem_read(slot, 4) != b"\xcc" * 4:
                raise ValueError("header table overlaps code")
            machine.poke(slot, struct.pack("<I", pc - 0x140000000))


def payload(rng, i, tables):
    block = rng.choice((1, 2, 6, 8))
    rate = rng.randint(1, 12)
    channels = rng.randrange(11)
    bits = rng.choice((1, 2, 4, 5, 6))
    body = bytes((255, 248 + i % 2, block << 4 | rate, channels << 4 | bits << 1))
    number = rng.choice((0, rng.randrange(128), rng.randrange(128, 2048), rng.randrange(2048, 0xd800)))
    body += chr(number).encode()
    if block == 6:
        body += bytes([rng.randint(15, 255)])
    if rate == 12:
        body += bytes([rng.randint(1, 192)])
    body += bytes([tables.FLAC__crc8(body, len(body)) & 255])
    # Invalid checksum, unexpected frame sync, reserved rate and reserved precision.
    error = i % 16
    if error == 12:
        body = body[:-1] + bytes([body[-1] ^ 1])
    elif error == 13:
        body = body[:2] + b"\xff" + body[3:]
    elif error == 14:
        body = body[:2] + bytes([block << 4 | 15]) + body[3:]
    elif error == 15:
        body = body[:3] + bytes([channels << 4 | 6]) + body[4:-1]
        body += bytes([tables.FLAC__crc8(body, len(body)) & 255])
    return body


def compare(machine, refs, count, rng, index):
    fn = refs.decoder.header_reference
    tables = refs.tables
    words.tables(machine, tables, index)
    configure(machine, index)
    va = ENTRY[index]
    for i in range(count):
        body = payload(rng, i, tables)
        fixed = rng.choice((0, 192, 576, 4096))
        data = bytearray(7360)
        struct.pack_into("<QQ", data, 0, HEAP + 64, HEAP + 128)
        struct.pack_into("<I", data, 64, 3)
        struct.pack_into("<Q", data, 128 + 0x78, HEAP + 7168)
        struct.pack_into("<II", data, 128 + 0x1c8, fixed, 99)
        struct.pack_into("<I", data, 128 + 0x1010, 1)
        data[128 + 0xfc4:128 + 0xfc6] = body[:2]
        struct.pack_into("<QII", data, 7168, HEAP + 7296, 16, 16)
        raw = body[2:].ljust(64, b"\0")
        data[7296:] = b"".join(raw[k:k + 4][::-1] for k in range(0, 64, 4))
        host = ct.create_string_buffer(bytes(data), len(data))
        result = fn(host, HEAP, fixed)
        if result != 1 or host.raw[64] != (3 if i % 16 < 12 else 2):
            raise AssertionError(f"upstream frame state {result} {host.raw[64]} at {i}")
        got = machine.call(int(va, 16), [data], "int")
        if got != (1, [host.raw], {}, []):
            if not got[1]:
                raise AssertionError((va, i, got))
            diff = [(hex(k), a, b) for k, (a, b) in enumerate(zip(got[1][0], host.raw)) if a != b]
            raise AssertionError(f"{va} case {i}: {got[0]}, {diff[:8]}")
    print(f"{va} read_frame_header_: {count} cases", flush=True)
