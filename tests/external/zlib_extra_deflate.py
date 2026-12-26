"""Deflate stream setup, window filling, match selection and compression."""
import ctypes as ct
import struct

import deflate
import output
from inflate import ALLOC, FREE, Word
from listings import callback_pages
from differential.harness import HEAP
from zlib_extra_blocks import DESCRIPTORS, STATE

ROUTINES = {
    "deflate_stored": ("14056A690", "1404A3310"),
    "deflate_fast": ("14056A940", "1404A35C0"),
    "deflate_slow": ("14056ACF0", "1404A3970"),
    "deflate": ("14056B220", "1404A3EA0"),
    "fill_window": ("14056B9D0", "1404A4650"),
    "longest_match": ("14056BC10", "1404A4890"),
    "deflateInit2_": ("14056B640", "1404A42C0"),
    "deflateInit_": ("14056B990", "1404A4610"),
}
LEVELS = (0x140874C80, 0x14074FB70)
VERSION = (0x140BC7BA0, 0x140A66B08)
MEMSET = (0x1407AC6DE, 0x1406A69B6)
INPUT, OUTPUT, INTERNAL = 128, 2048, 4096
Allocate = ct.CFUNCTYPE(ct.c_void_p, Word, ct.c_uint, ct.c_uint)


def dependencies(index):
    return {deflate.ADLER[index]: "zlib",
            **{va: "zlib" for va, name in output.entries(index) if name == "flush_pending"}}


def configure(ref):
    p, i, u = ct.c_void_p, ct.c_int, ct.c_uint
    ref.compression_levels.argtypes = [p, Word, Word, Word]
    ref.compression_levels.restype = None
    ref.start_stream.argtypes = [p, i, i, i, i, i]
    ref.start_stream.restype = i
    ref.select_level.argtypes = [p, i, i]
    ref.select_level.restype = i
    ref.prepare_match.argtypes = [p, p, u]
    ref.prepare_match.restype = u
    ref.compress_stream.argtypes = [p, i, i, u]
    ref.compress_stream.restype = i


def load_constants(machine, ref, index):
    callback_pages(machine, [output.MEMCPY[index], MEMSET[index], VERSION[index], LEVELS[index]])
    levels = ct.create_string_buffer(160)
    ref.compression_levels(levels, *(int(ROUTINES[f"deflate_{key}"][index], 16)
                                     for key in ("stored", "fast", "slow")))
    machine.poke(LEVELS[index], levels.raw)
    machine.poke(VERSION[index], struct.pack("<Q", HEAP + 96))


def parameters(name, i, rng):
    level = i % 11 - 1
    window, memory = rng.randint(9, 12), rng.randint(2, 6)
    strategy = i // 3 % 3
    if name == "deflateInit_":
        return level, 15, 8, 0
    if name == "deflate_stored":
        level = 0
    if name == "deflate_fast":
        level = rng.randint(1, 3)
    if name in ("deflate_slow", "longest_match"):
        level = rng.randint(4, 9)
    if name == "longest_match":
        return level, 12, memory, 0
    return level, -window if i % 2 else window, memory, strategy


def compare(machine, ref, rng, va, name, i, index):
    level, window, memory, strategy = parameters(name, i, rng)
    init = name.startswith("deflateInit")
    basic = name == "deflateInit_"
    # Five allocations, each followed by a guard region.
    space = INTERNAL
    offsets = []
    for size in (STATE, 2 << abs(window), 2 << abs(window), 2 << (memory + 7), 4 << (memory + 6)):
        offsets.append(space)
        space += size + 32
    host = ct.create_string_buffer(space)
    for end in (*offsets[1:], space):
        host[end - 32:end] = b"\xa5" * 32
    base = ct.addressof(host)
    events = []

    @Allocate
    def allocate(opaque, n, size):
        j = len(events)
        events.append((ALLOC, opaque, n, size))
        return base + offsets[j]

    @output.Release
    def release(opaque, address):
        events.append((FREE, opaque, address - base + HEAP))

    n = rng.randint(32, 1100)
    period = rng.randint(3, min(145, n))
    src = rng.randbytes(n) if i % 3 == 0 else (rng.randbytes(period) * (n // period + 1))[:n]
    host[INPUT:INPUT + n] = src
    host[OUTPUT:INTERNAL] = rng.randbytes(INTERNAL - OUTPUT)
    host[96:102] = b"1.1.4\0"
    struct.pack_into("<QI4xQI", host, 0, base + INPUT, n, base + OUTPUT,
                     rng.randint(1, 64) if i % 4 == 0 else 2048)
    callbacks = (ct.cast(allocate, ct.c_void_p).value, ct.cast(release, ct.c_void_p).value)
    struct.pack_into("<QQQ", host, 48, *callbacks, rng.getrandbits(64))

    def snapshot(initialized):
        data = bytearray(host.raw)
        fields = [0, 16]
        if initialized:
            state = ct.create_string_buffer(STATE)
            ref.block_snapshot(state, base + INTERNAL, HEAP + INTERNAL, DESCRIPTORS[index], True, True)
            data[INTERNAL:INTERNAL + STATE] = state.raw
            fields.extend([40, *(INTERNAL + off for off in (0, 32, 72, 88, 96))])
        for off in fields:
            ptr, = struct.unpack_from("<Q", data, off)
            struct.pack_into("<Q", data, off, HEAP + ptr - base)
        if struct.unpack_from("<QQ", data, 48) != callbacks:
            raise AssertionError("unexpected allocator change")
        struct.pack_into("<QQ", data, 48, ALLOC, FREE)
        return data

    if init:
        before = snapshot(False)
    value = ref.start_stream(host, basic, level, window, memory, strategy)
    if value or len(events) != 5:
        raise AssertionError(f"{name} case {i}: unexpected reference initialization {value}, {events}")
    ret = "int"
    if init:
        # The Store stream ends before upstream's reserved word.
        args = [HEAP, level, *([] if basic else [8, window, memory, strategy]), HEAP + 96, 80]
    else:
        if name in ("deflate_stored", "deflate_slow", "deflate_fast") and ref.select_level(host, level, strategy):
            raise AssertionError("unexpected parameter change failure")
        events.clear()
        head = 0
        if name == "longest_match":
            dictionary = rng.randbytes(16) + src[:rng.randint(3, n)]
            head = ref.prepare_match(host, dictionary, len(dictionary))
            if not head:
                raise AssertionError("expected a dictionary match")
        before = snapshot(True)
        flush = i % 5
        value = ref.compress_stream(host, list(ROUTINES).index(name), flush, head)
        args = [HEAP if name == "deflate" else HEAP + INTERNAL]
        if name == "fill_window":
            value, ret = None, "void"
        else:
            args.append(head if name == "longest_match" else flush)
    addresses = iter(HEAP + off for off in offsets)
    fakes = {ALLOC: lambda mu: next(addresses), FREE: lambda mu: None,
             output.MEMCPY[index]: machine._memmove, MEMSET[index]: machine._memset}
    got = machine.call(int(va, 16), [*args, before], ret, fakes=fakes, observe={ALLOC: "qii", FREE: "qq"})
    return got, value, snapshot(True), events
