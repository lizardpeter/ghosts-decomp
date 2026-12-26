"""Exercise the raw decoder on blocks emitted by the pinned zlib encoder.

The listings omit jump table bytes. Supply test dispatch for inflate_codes
and inflate_blocks only where the listing explicitly labels every switch
case. These comparisons cannot verify the original table data.
"""
import ctypes as ct
import re
import struct

import inflate
import output
from differential.harness import HEAP
from inflate import ALLOC, FREE, Word
from listings import ROOT, callback_pages
from tools.external.source_traces import BUILDS, HEADER, INSTRUCTION, read_rows
from zlib_extra_blocks import block_input
from zlib_extra_deflate import Allocate

ROUTINES = {
    "inflate_fast": ("14056CF40", "1404A5BC0", "140695430", "1405C7A40"),
    "inflate_codes": ("14056C8E0", "1404A5560", "140694DD0", "1405C7460"),
    "inflate_blocks": ("14056BD40", "1404A49C0", "140694230", "1405C6AC0"),
}
# The switch operands and code-length permutation in the listed routines.
DISPATCH = {
    "inflate_codes": (0x14056CE8C, 0x1404A5B0C, 0x14069537C, 0x1405C7A0C),
    "inflate_blocks": (0x14056C6B4, 0x1404A5334, 0x140694BA4, 0x1405C7434),
}
ORDER = (0x140874D20, 0x14074FC10, 0x1408AF260, 0x140790470)
BLOCKS, CODES, INPUT, TABLE, WORK, OUTPUT, WINDOW = 128, 256, 512, 2048, 14336, 20480, 53248


def dependencies(index):
    return {va: "zlib" for va, name in [*inflate.entries(index), *output.entries(index)]
            if name.removeprefix("db_") in ("inflate_codes_new", "inflate_codes_free", "inflate_flush")}


def configure(ref):
    p, u = ct.c_void_p, ct.c_uint
    ref.encode_payload.argtypes = [p, u, u, u]
    ref.encode_payload.restype = u
    ref.decode_data.argtypes = [p, p, ct.POINTER(Word), ct.POINTER(Word)]
    ref.decode_data.restype = None
    ref.decode_payload.argtypes = [u, p, p]
    ref.decode_payload.restype = ct.c_int


def case_targets(lines):
    """Require ten distinct numbered labels, each on an instruction boundary."""
    cases = {}
    pending = None
    for line in lines:
        if pending is not None:
            match = INSTRUCTION.match(line)
            if not match or pending in cases:
                raise ValueError("ambiguous case target")
            cases[pending] = int(match[1], 16)
            pending = None
        if line.startswith("caseD_"):
            label = re.fullmatch(r"caseD_([0-9]):", line.strip())
            if not label:
                raise ValueError("unrecognized switch label")
            pending = int(label[1])
    if pending is not None or set(cases) != set(range(10)) or len(set(cases.values())) != 10:
        raise ValueError("incomplete or shared switch labels")
    return [cases[i] for i in range(10)]


def load_dispatch(machine, index):
    folder = ROOT / "analysis" / BUILDS[index]
    selected = {ROUTINES[name][j]: group[j] for name, group in DISPATCH.items() for j in (index, index + 2)}
    paths = {folder / "disasm" / (r["source"] + ".asm") for r in read_rows(folder / "functions.tsv")
             if r["va"] in selected}
    lines = {va: [] for va in selected}
    for path in paths:
        current = None
        with path.open() as stream:
            for line in stream:
                if match := HEADER.match(line):
                    current = match[1]
                elif current in lines:
                    lines[current].append(line)
    for va, address in selected.items():
        targets = case_targets(lines[va])
        if machine.mu.mem_read(address, 40) != b"\xcc" * 40:
            raise ValueError(f"{va}: switch fixture would overlap mapped instructions")
        machine.poke(address, struct.pack("<10I", *(t - 0x140000000 for t in targets)))


def load_constants(machine, ref, index, fixed):
    masks, order = ct.create_string_buffer(68), ct.create_string_buffer(76)
    tl, td = Word(), Word()
    ref.decode_data(masks, order, ct.byref(tl), ct.byref(td))
    load_dispatch(machine, index)
    for copy in (index, index + 2):
        machine.poke(fixed[copy] + 0x1110, masks.raw)
        callback_pages(machine, [ORDER[copy]])
        machine.poke(ORDER[copy], order.raw)
    return tl.value, td.value


def compare(machine, ref, rng, va, name, i, copy, fixed, host_tables, dynamic=False):
    plain = name.removeprefix("db_")
    op = list(ROUTINES).index(plain)
    # The dynamic path has a known callback ordering difference. Exercise
    # it separately, outside the inventory of exact sampled comparisons.
    kind = (2 if dynamic else i // 2 % 2) if op == 2 else 1
    # Stored tests use literal-only tokens, so the full payload fits easily.
    block, n, raw = block_input(rng, 2 if kind == 0 else i)
    length = ref.encode_payload(block, kind, n, len(raw))
    payload = block[0x1800:0x1800 + length]
    if length > 1400 or payload[0] & 7 != (2 * kind + 1):
        raise AssertionError("unexpected reference block")
    # Include either the first byte or a longer prefix of the following raw
    # stream. The longer suffix lets the fast loop reach the end-of-block.
    suffix = (payload * 4)[:16 if i % 2 == 0 or length < 10 else 1]
    data = bytearray(WINDOW + 32768 + 16)
    data[INPUT:INPUT + length + len(suffix)] = payload + suffix
    data[TABLE:TABLE + 8 * 1440] = b"\xff" * (8 * 1440)
    data[OUTPUT:] = b"\xa5" * (len(data) - OUTPUT)
    skip = int(op != 2)
    avail = len(raw) // 2 if i % 5 == 1 else 32768
    struct.pack_into("<II", data, 8, length + len(suffix) - skip, skip)
    struct.pack_into("<I", data, 24, avail)
    struct.pack_into("<Q", data, 64, rng.getrandbits(64))
    pointers = {0: INPUT + skip, 16: OUTPUT, BLOCKS + 56: TABLE, BLOCKS + 64: WINDOW,
                BLOCKS + 72: WINDOW + 32768, BLOCKS + 80: WINDOW, BLOCKS + 88: WINDOW}
    if skip:
        struct.pack_into("<I", data, BLOCKS, 6)  # CODES after the 3-bit header
        struct.pack_into("<III", data, BLOCKS + 40, 1, 5, payload[0] >> 3)
        pointers[BLOCKS + 8] = CODES
        struct.pack_into("<BB", data, CODES + 24, 9, 5)
    host = ct.create_string_buffer(bytes(data), len(data))
    base = ct.addressof(host)
    slots = [WORK + 1536 * j for j in range(4)]
    allocations = iter(slots)
    events = []

    @Allocate
    def allocate(opaque, count, width):
        events.append((ALLOC, opaque, count, width))
        return base + next(allocations)

    @output.Release
    def release(opaque, address):
        events.append((FREE, opaque, HEAP + address - base))

    callbacks = (ct.cast(allocate, ct.c_void_p).value, ct.cast(release, ct.c_void_p).value)
    guest_tables = fixed + 16, fixed + 4112
    for buf, start, tables, hooks in ((data, HEAP, guest_tables, (ALLOC, FREE)), (host, base, host_tables, callbacks)):
        for off, target in pointers.items():
            struct.pack_into("<Q", buf, off, start + target)
        if skip:
            struct.pack_into("<QQ", buf, CODES + 32, *tables)
        struct.pack_into("<QQ", buf, 48, *hooks)
    value = ref.decode_payload(op, host, base + BLOCKS)
    if value not in (0, 1):
        raise AssertionError(f"{name} case {i}: invalid generated block ({value})")
    produced = struct.unpack_from("<Q", host, BLOCKS + 88)[0] - base - WINDOW
    if not 0 < produced <= len(raw) or host[WINDOW:WINDOW + produced] != raw[:produced]:
        raise AssertionError(f"{name} case {i}: payload round trip failed")
    if op and (produced != len(raw) or host[OUTPUT:OUTPUT + min(avail, produced)] != raw[:avail]):
        raise AssertionError(f"{name} case {i}: unexpected flushed bytes")

    expected = bytearray(host.raw)
    if struct.unpack_from("<QQ", host, 48) != callbacks:
        raise AssertionError("unexpected allocator change")
    struct.pack_into("<QQ", expected, 48, ALLOC, FREE)
    fields = set(pointers)
    if kind:
        fields.add(BLOCKS + 8)
        code = CODES if skip else slots[3 if kind == 2 else 0]
        fields.update((code + 8, code + 32, code + 40))
    if kind == 2:
        fields.update((BLOCKS + 16, BLOCKS + 32))
    for field in fields:
        ptr, = struct.unpack_from("<Q", host, field)
        if ptr in host_tables:
            addr = guest_tables[host_tables.index(ptr)]
        elif base <= ptr <= base + len(data):
            addr = HEAP + ptr - base
        else:
            continue  # Unused union fields need no translation.
        struct.pack_into("<Q", expected, field, addr)

    addresses = iter(HEAP + off for off in slots)
    fakes = {ALLOC: lambda mu: next(addresses), FREE: lambda mu: None, output.MEMCPY[copy % 2]: machine._memmove}
    args = [9, 5, *guest_tables, HEAP + BLOCKS, HEAP] if op == 0 else [HEAP + BLOCKS, HEAP, 0]
    got = machine.call(int(va, 16), [*args, data], "int", fakes=fakes, observe={ALLOC: "qii", FREE: "qq"})
    if kind == 2 and got[1]:
        for off in range(TABLE, TABLE + 8 * 1440, 8):
            if expected[off] != 255:
                expected[off + 2:off + 4] = got[1][0][off + 2:off + 4]
    return got, value, expected, events
