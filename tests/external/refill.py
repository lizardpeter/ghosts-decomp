"""FLAC refill checks, including short reads and partial big-endian tail words."""
import ctypes as ct
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8

from listings import callback_pages
from differential.harness import HEAP

REFILL = ("1406CF280", "140655BD0")
MOVE = (0x1407AC6E4, 0x1406A69BC)
READ = 0x710000
Callback = ct.CFUNCTYPE(ct.c_int, ct.c_void_p, ct.POINTER(ct.c_size_t), ct.c_uint64)


def compare(machine, ref, count, rng, index):
    va = REFILL[index]
    fn = ref.bitreader_read_from_client_
    callback_pages(machine, [MOVE[index], READ])

    def transfer(offset, requested, context, events):
        events.append((offset, requested, context))
        if offset < 0 or offset + requested > capacity * 4:
            raise AssertionError("read outside FLAC buffer")
        return payload[:min(requested, limit)]

    @Callback
    def native(dst, size, context):
        # ctypes cannot propagate exceptions raised inside a C callback.
        offset = dst - ct.addressof(host)
        if offset < 0 or offset + size[0] > capacity * 4:
            native_events.append(("invalid", offset, size[0]))
            return 0
        block = transfer(offset, size[0], context, native_events)
        if not success:
            return 0
        ct.memmove(dst, block, len(block))
        size[0] = len(block)
        return 1

    def guest(mu):
        dst, size, context = (mu.reg_read(r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8))
        requested = struct.unpack("<Q", mu.mem_read(size, 8))[0]
        block = transfer(dst - HEAP - 4096, requested, context, guest_events)
        if not success:
            return 0
        if block:
            mu.mem_write(dst, block)
        mu.mem_write(size, struct.pack("<Q", len(block)))
        return 1

    for i in range(count):
        capacity = 1 + i % 64
        extra = i // 64 % 4 if i >= 64 else i % 4
        words = rng.randint(0, capacity - int(extra != 0))
        consumed = rng.randint(0, words)
        if i % 11 == 0:
            words, extra, consumed = capacity, 0, 0
        data = rng.randbytes(capacity * 4 + 16)
        payload = rng.randbytes(capacity * 4)
        success = i % 7 != 1
        limit = (0, 1, 2, 3, len(payload), rng.randrange(len(payload)))[i % 6]
        context = rng.getrandbits(64)
        state = bytearray(128)
        struct.pack_into("<5I", state, 8, capacity, words, extra, consumed, 0)
        struct.pack_into("<QII", state, 48, context, 0, 2)
        host = ct.create_string_buffer(data, len(data))
        native_events, guest_events = [], []
        struct.pack_into("<Q", state, 0, ct.addressof(host))
        struct.pack_into("<Q", state, 40, ct.cast(native, ct.c_void_p).value)
        before = bytes(state)
        reader = ct.create_string_buffer(before, len(state))
        value = fn(reader)
        struct.pack_into("<Q", state, 0, HEAP + 4096)
        struct.pack_into("<Q", state, 40, READ)
        if reader.raw[:8] != before[:8] or reader.raw[40:48] != before[40:48]:
            raise AssertionError("upstream changed the refill buffers")
        expected_reader = state[:8] + reader.raw[8:40] + state[40:48] + reader.raw[48:]
        got = machine.call(int(va, 16), [state, data], "int", fakes={MOVE[index]: machine._memmove, READ: guest})
        expected = (value, [expected_reader, host.raw], {}, [])
        if got != expected or native_events != guest_events:
            raise AssertionError(f"{va} refill case {i}: result {got[0]} vs {value}, "
                                 f"callbacks {guest_events} vs {native_events}, globals {got[2]}")
    print(f"{va} bitreader_read_from_client_: {count} cases", flush=True)
