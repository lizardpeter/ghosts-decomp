"""Check Speex allocator ownership, request dispatch, and overlapping buffer transfers."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from listings import callback_pages
from differential.harness import HEAP
from speex_bits import STATE, config_header

FUNCTIONS = {
    "140796A00": (0, "speex_bits_init"),
    "1407969F0": (1, "speex_bits_destroy"),
    "1407A9AE0": (2, "speex_default_user_handler"),
    "1407A9B10": (3, "speex_inband_handler"),
    "140797100": (4, "speex_memset_bytes"),
    "140797110": (5, "speex_move"),
}
ALLOC, FREE, HANDLER = 0x1407970B0, 0x1407970F0, 0x730000
SET, MOVE = 0x1407AC6DE, 0x1407AC6E4
Word = ct.c_uint64


def entries(index):
    return [] if index else [(va, name) for va, (_, name) in FUNCTIONS.items()]


def compile_reference(out):
    src = config_header(out)
    path = out / "packets.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-DFLOATING_POINT", "-DRELEASE",
                    "-ffunction-sections", "-fdata-sections", "-fvisibility=hidden",
                    "-Wl,--gc-sections,-z,defs,--wrap=speex_alloc,--wrap=speex_free",
                    "-I", src / "include", "-I", src / "libspeex", "-I", out,
                    Path(__file__).with_name("packet_reference.c"),
                    *(src / "libspeex" / f"{u}.c" for u in ("bits", "misc", "speex_callbacks")),
                    "-o", path, "-lm"], check=True)
    ref = ct.CDLL(str(path))
    ref.packet_reference.argtypes = [ct.c_int, ct.c_void_p, ct.c_void_p, ct.POINTER(Word), ct.POINTER(Word)]
    ref.transfer_reference.argtypes = [ct.c_int, ct.c_void_p, ct.c_int, ct.c_int, ct.c_int]
    ref.transfer_reference.restype = Word
    return ref


def compare(machine, ref, count, rng, index):
    callback_pages(machine, (ALLOC, FREE, HANDLER, SET, MOVE))
    observe = {ALLOC: "i", FREE: "q", HANDLER: "qqq"}
    for va, (op, name) in FUNCTIONS.items():
        for i in range(count):
            if op >= 4:
                move = op == 5
                data = rng.randbytes(544)
                dst = rng.randrange(256)
                src = rng.randrange(256)
                size = i % 257
                host = ct.create_string_buffer(data, len(data))
                value = ref.transfer_reference(move, host, dst, src, size)
                args = [HEAP + dst, HEAP + src if move else src, size, data]
                expected = (HEAP + value if move else None, [host.raw], {}, [])
                got = machine.call(int(va, 16), args, "int64" if move else "void",
                                   fakes={MOVE: machine._memmove, SET: machine._memset})
            else:
                payload = bytearray(rng.randbytes(2016 if op < 2 else 80))
                payload[0] = (i % 16) << 4 | (payload[0] & 15)
                packet = STATE.pack(HEAP + 4096, rng.randrange(4, 513), 0, 0, i % 2, 0,
                                    len(payload) - 16, rng.randrange(32768), rng.getrandbits(48))
                if op == 0:
                    packet = rng.randbytes(len(packet))
                state = ct.create_string_buffer(packet, len(packet))
                chars = ct.create_string_buffer(bytes(payload), len(payload))
                result, context = rng.getrandbits(32), rng.getrandbits(48)
                mask = (0, 65535, rng.getrandbits(16))[i // 16 % 3]
                base = rng.getrandbits(48)
                table = b"".join(struct.pack("<I4xQQQQ", k, HANDLER if mask & (1 << k) else 0,
                                             base + k, 0, 0) for k in range(16))
                log = (Word * 4)()
                value = ref.packet_reference(op, state, chars, (Word * 5)(HEAP, result, context, mask, base), log)
                events = []
                if log[0]:
                    fn = (ALLOC, FREE, HANDLER)[log[0] - 1]
                    events.append((fn, *log[1:1 + len(observe[fn])]))
                fakes = {ALLOC: lambda mu: HEAP + 4096, FREE: lambda mu: None, HANDLER: lambda mu: result}
                args = [packet, HEAP + 8192, context, payload, table] if op == 3 else [packet, context, 0, payload]
                expected = (None if op < 2 else value, [state.raw, chars.raw] + ([table] if op == 3 else []), {}, events)
                got = machine.call(int(va, 16), args, "void" if op < 2 else "int", fakes=fakes, observe=observe)
            if got != expected:
                raise AssertionError(f"{va} {name} case {i}: result {got[0]} vs {expected[0]}, "
                                     f"events {got[3]} vs {expected[3]}, globals {got[2]}")
        print(f"{va} {name}: {count} cases", flush=True)
