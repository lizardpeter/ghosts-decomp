"""Compare complete single-channel FLAC subframes, including the decoder state."""
import ctypes as ct
import struct
from unicorn import UC_PROT_READ
from listings import callback_pages
from differential.harness import HEAP
import flac
import residual
import words

ROUTINES = {
    "read_subframe_fixed_": ("1406CDA10", "140654360"),
    "read_subframe_lpc_": ("1406CDC40", "140654590"),
    "read_subframe_": ("1406CD6B0", "140654000"),
}
COPY = (0x1407AC6D8, 0x1406A69B0)


def entries(index):
    return [(pair[index], name) for name, pair in ROUTINES.items()]


def dependencies(index):
    extra = [residual.RICE, words.ROUTINES["FLAC__bitreader_read_unary_unsigned"]]
    extra.extend(flac.ROUTINES[name] for name in (
        "bitmath_ilog2", "fixed_restore_signal", "lpc_restore_signal", "lpc_restore_signal_wide"))
    return {**residual.dependencies(index), **{pair[index]: "flac" for pair in extra}}


compile_reference = residual.compile_reference


def stream(rng, mode, size, bps, i):
    kind = mode if mode < 2 else i % 4
    # Orders above twelve need a restore jump table absent from the listing.
    # Exercise those only when parsing without reconstruction.
    max_order = min(12 if (i // 4) % 2 else 32, size - 1)
    order = rng.randrange(5) if kind == 0 else rng.randint(1, max_order)
    wasted = rng.randrange(4) if mode == 2 else 0
    header = ""
    if mode == 2:
        tag = (8 + order, 31 + order, 0, 1)[kind]
        header = f"{tag << 1 | bool(wasted):08b}" + ("0" * (wasted - 1) + "1" if wasted else "")
    width = bps - wasted
    n = (order, order, 1, size)[kind]
    header += "".join(f"{rng.getrandbits(width):0{width}b}" for _ in range(n))
    if kind > 1:
        return residual.pack(header), order
    if kind == 1:
        # Small coefficients and a positive shift bound prediction growth.
        header += "0101" + "01010" + "".join(f"{rng.getrandbits(6):06b}" for _ in range(order))
    partition = rng.randrange(4)
    while (size >> partition) <= order:
        partition -= 1
    extended = rng.randrange(2)
    header += f"{extended:02b}{partition:04b}"
    return residual.encode(rng, size, order, partition, extended, header)[0], order


def compare(machine, refs, count, rng, index):
    fn = refs.decoder.subframe_reference
    callback_pages(machine, [COPY[index]])
    words.tables(machine, refs.tables, index)
    addr = residual.LENGTHS[index]
    if not any(lo <= addr <= hi for lo, hi, _ in machine.mu.mem_regions()):
        machine.mu.mem_map(addr & ~4095, 4096, UC_PROT_READ)
    machine.poke(addr, struct.pack("<6I", 4, 5, 5, 15, 31, 2))
    machine.poke(addr - 20, struct.pack("<I", 4))
    machine.poke(addr + 56, struct.pack("<II", 4, 5))
    lpc = int(flac.ROUTINES["lpc_restore_signal"][index], 16)
    wide = int(flac.ROUTINES["lpc_restore_signal_wide"][index], 16)
    for mode, (va, name) in enumerate(entries(index)):
        for i in range(count):
            size = 16 << rng.randrange(4)
            bps = rng.choice((12, 16, 20, 24))
            full = (i // 4) % 2
            raw, order = stream(rng, mode, size, bps, i)
            assert len(raw) <= 1024
            data = bytearray(7936)
            struct.pack_into("<QQ", data, 0, HEAP + 64, HEAP + 128)
            struct.pack_into("<5Q", data, 128 + 0x40, lpc, wide, lpc, lpc, int(residual.READ[index], 16))
            struct.pack_into("<QQ", data, 128 + 0x78, HEAP + 4608, HEAP + 7296)
            struct.pack_into("<Q", data, 128 + 0xc0, HEAP + 6656)
            struct.pack_into("<QQI", data, 128 + 0x100, HEAP + 6144, HEAP + 6400, 6)
            struct.pack_into("<I", data, 128 + 0x558, size)
            struct.pack_into("<QII", data, 4608, HEAP + 4864, 256, 256)
            data[4864:4864 + len(raw)] = raw
            data[6144:] = b"\x5a" * 1792
            host = ct.create_string_buffer(bytes(data), len(data))
            result = fn(host, HEAP, mode, order, bps, size, full)
            if result != 1:
                raise AssertionError(f"upstream subframe failed at {i}: {result}")
            args = [data, 0, bps] + ([order] if mode != 2 else []) + [full]
            got = machine.call(int(va, 16), args, "int", fakes={COPY[index]: machine._memmove})
            if got != (1, [host.raw], {}, []):
                if not got[1]:
                    raise AssertionError((va, i, got))
                diff = [(hex(k), a, b) for k, (a, b) in enumerate(zip(got[1][0], host.raw)) if a != b]
                raise AssertionError(f"{va} case {i}: {got[0]}, {diff[:8]}")
        print(f"{va} {name}: {count} cases", flush=True)
