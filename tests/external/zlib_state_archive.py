"""Stored and deflated members, optional data descriptors and variable-size directory fields."""
import ctypes as ct
import struct

from listings import callback_pages
import zlib_state_stream as streams
from differential.harness import HEAP
from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8

ROUTINES = {
    "unzlocal_GetCurrentFileInfoInternal": ("140570BE0", "1404A9800"),
    "unzlocal_CheckCurrentFileCoherencyHeader": ("1405709E0", "1404A9600"),
    "unzOpenCurrentFile": ("140570560", "1404A9200"),
    "unzReadCurrentFile": ("140570750", "1404A93D0"),
    "unzCloseCurrentFile": ("1405704C0", "1404A9180"),
    "unzClose": ("140570480", "1404A9100"),
}
# Replace only the file boundary and the C allocator. No file-system code
# is loaded. The Store read API takes a byte count and returns bytes read.
SEEK = (0x140447D40, 0x1403FF450)
READ = (0x140447D20, 0x1403FF430)
CLOSE = (0x140447C80, 0x1403FF370)
FREE_SLOT = (0x140804DE8, 0x1406F5D40)
MALLOC_SLOT = (0x140804DF0, 0x1406F5D50)
MALLOC, FREE = 0x710000, 0x710010
READER, SIZES, INFO, OFFSET, NAME, EXTRA, COMMENT = 160, 320, 352, 432, 448, 576, 704
HANDLE, BUFFER, OUTPUT, SPACE = 832, 1024, 17408, 35840
Word = ct.c_uint64


def configure(ref):
    streams.configure(ref)
    ref.zip_case.argtypes = [ct.c_uint, ct.c_void_p, ct.c_void_p, ct.c_void_p, ct.c_void_p,
                             ct.POINTER(Word), ct.POINTER(Word)]
    ref.zip_case.restype = ct.c_int


def setup(machine, index):
    callback_pages(machine, (SEEK[index], READ[index], CLOSE[index], FREE_SLOT[index], MALLOC_SLOT[index],
                             MALLOC, FREE, streams.INFLATE[index]))
    machine.poke(FREE_SLOT[index], struct.pack("<Q", FREE))
    machine.poke(MALLOC_SLOT[index], struct.pack("<Q", MALLOC))


def archive(rng, i, payload, crc, encoded=None):
    """Return a complete single-member ZIP and the location of its directory."""
    name = b"data/" + rng.randbytes(rng.randint(1, 35)).hex().encode() + b".bin"
    extra = struct.pack("<HHBI", 0x5455, 5, 1, rng.randint(900000000, 1700000000)) if i % 3 else b""
    comment = rng.randbytes(rng.randrange(32)).hex().encode()
    prefix = b" " * rng.randrange(32) if i % 2 else b""
    flags = 8 if i // 2 % 2 else 0
    date = (rng.randint(10, 40) << 9) | (rng.randint(1, 12) << 5) | rng.randint(1, 28)
    time = (rng.randrange(24) << 11) | (rng.randrange(60) << 5) | rng.randrange(30)
    method = 0 if encoded is None else 8
    body_data = payload if encoded is None else encoded
    sizes = (crc, len(body_data), len(payload))
    local = struct.pack("<I5H3I2H", 0x04034B50, 20, flags, method, time, date,
                        *((0, 0, 0) if flags else sizes), len(name), len(extra))
    descriptor = struct.pack("<4I", 0x08074B50, *sizes) if flags else b""
    body = local + name + extra + body_data + descriptor
    entry = struct.pack("<I6H3I5H2I", 0x02014B50, 20, 20, flags, method, time, date, *sizes,
                        len(name), len(extra), len(comment), 0, 0, 0x20, 0)
    directory = entry + name + extra + comment
    end = struct.pack("<I4H2IH", 0x06054B50, 0, 0, 1, 1, len(directory), len(body), 0)
    return prefix + body + directory + end, len(prefix), len(body)


class MemoryFile:
    def __init__(self, content, cursor, index):
        self.content, self.cursor, self.events = content, cursor, []
        self.fakes = {SEEK[index]: self.seek, READ[index]: self.read, CLOSE[index]: self.close,
                      MALLOC: self.allocate, FREE: self.release}
        self.sizes = {136 if index else 144: READER, 16384: BUFFER}

    def seek(self, mu):
        delta = mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF
        mode = mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF
        if mu.reg_read(UC_X86_REG_RCX) != HEAP + HANDLE or mode not in (0, 2):
            raise AssertionError("unexpected seek")
        self.events.append((1, self.cursor, delta, mode))
        self.cursor = delta + (self.cursor if mode == 0 else 0)
        if self.cursor > len(self.content):
            raise AssertionError("seek outside archive")
        return 0

    def read(self, mu):
        size = mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF
        chunk = self.content[self.cursor:self.cursor + size]
        if mu.reg_read(UC_X86_REG_R8) != HEAP + HANDLE or len(chunk) != size:
            raise AssertionError("unexpected read")
        if size:
            mu.mem_write(mu.reg_read(UC_X86_REG_RCX), chunk)
        self.cursor += size
        return size

    def close(self, mu):
        self.events.append((2, mu.reg_read(UC_X86_REG_RCX), 0, 0))
        return 0

    def allocate(self, mu):
        size = mu.reg_read(UC_X86_REG_RCX)
        ptr = HEAP + self.sizes[size]
        self.events.append((3, size, ptr, 0))
        return ptr

    def release(self, mu):
        self.events.append((4, mu.reg_read(UC_X86_REG_RCX), 0, 0))


def compare(machine, ref, rng, va, name, i, index):
    op = list(ROUTINES).index(name)
    size = rng.randint(1, 1800)
    if i % 16 < 4:
        size = (0, 1, 16384, 16385)[i % 16]
    payload = rng.randbytes(size)
    # Alternate formats across repetitions of the size schedule. Both
    # readers cross a 16 KiB refill on an incompressible 16,385-byte member.
    compressed_case = i % 4 in (0, 3) if i // 16 % 2 == 0 else i % 4 in (1, 2)
    deflated = op == 3 and compressed_case
    if deflated and i % 2 == 0:
        payload = (payload[:17] * (size // 17 + 1))[:size]
    encoded = streams.encode(ref, payload, i % 10) if deflated else None
    content, prefix, directory = archive(rng, i, payload, ref.crc32(0, payload, size), encoded)
    active = op in (3, 4) or op in (2, 5) and i % 2
    consumed = (0, size // 2, size, 0)[i // 4 % 4] if active and not deflated else 0
    requested = (1, 64, 16384, 17000, 0)[i % 5]
    mask = (31, 7, 25, 30, 3, 19, 15, 0)[i % 8]
    capacities = [rng.choice((0, 3, 12, 90)) for _ in range(3)]
    params = (Word * 12)(HEAP, index, len(content), prefix, directory, active, consumed, requested, mask, *capacities)
    host, before, after = [ct.create_string_buffer(SPACE) for _ in range(3)]
    host[SIZES:] = rng.randbytes(SPACE - SIZES)
    log = (Word * 64)()
    value = ref.zip_case(op, host, before, after, content, params, log)
    if value < 0:
        raise AssertionError(f"{va} {name} case {i}: upstream failed ({value})")
    if op == 3:
        want = payload[consumed:consumed + requested]
        if value != len(want) or after[OUTPUT:OUTPUT + value] != want:
            raise AssertionError("archive member did not round trip")
    events = [tuple(log[j:j + 4]) for j in range(2, 62, 4) if log[j]]
    file = MemoryFile(content, log[0], index)
    args = [before.raw]
    if op == 0:
        fields = [HEAP + off if mask & (1 << bit) else 0
                  for bit, off in enumerate((INFO, OFFSET, NAME, EXTRA, COMMENT))]
        args.extend([fields[0], fields[1], fields[2], capacities[0], fields[3], capacities[1],
                     fields[4], capacities[2]])
    elif op == 1:
        args.extend(HEAP + SIZES + j for j in (0, 4, 8))
    elif op == 2 and index == 0:
        # The MP prototype adds a second argument. Request ZIP checksum
        # tracking, which is the behavior of the vendored MiniZip code.
        args.append(1)
    elif op == 3:
        args.extend([HEAP + OUTPUT, requested])
    inflater = None
    if deflated:
        inflater = streams.Inflater(ref, file, HEAP + READER + 8, HEAP + BUFFER, HEAP + OUTPUT, HEAP + SPACE)
        file.fakes[streams.INFLATE[index]] = inflater
    try:
        result, buffers, writes, _ = machine.call(int(va, 16), args, "int", fakes=file.fakes)
    finally:
        if inflater:
            inflater.close()
    if file.cursor != log[1]:
        raise AssertionError(f"{va} {name} case {i}: position {file.cursor} vs {log[1]}, "
                             f"calls {file.events} vs {events}, result {result}")
    return (result, buffers, writes, file.events), value, after.raw, events
