"""Deflate tree construction, bit emission and whole-block selection."""
import ctypes as ct
import struct

import deflate
from listings import callback_pages
from differential.harness import HEAP

ROUTINES = {
    "_tr_init": ("14056E850", "1404A74D0"),
    "_tr_align": ("14056E250", "1404A6ED0"),
    "build_tree": ("14056EB20", "1404A77A0"),
    "pqdownheap": ("14056F730", "1404A83B0"),
    "gen_bitlen": ("14056F350", "1404A7FD0"),
    "scan_tree": ("14056F820", "1404A84A0"),
    "send_tree": ("14056FBE0", "1404A8860"),
    "send_all_trees": ("14056F930", "1404A85B0"),
    "compress_block": ("14056EEB0", "1404A7B30"),
    "_tr_flush_block": ("14056E460", "1404A70E0"),
}
# Data references in compress_block, send_all_trees, _tr_flush_block and _tr_init.
CODES = (0x1408751B0, 0x140750090)
DESCRIPTORS = (0x140BC8D08, 0x140A67C68)
STATE, RAW = 0x1710, 0x3400


def dependencies(index):
    return {pair[index]: "zlib" for pair in deflate.BLOCKS.values()}


def configure(ref):
    u, p, i = ct.c_uint, ct.c_void_p, ct.c_int
    ref.encoder_data.argtypes = [u, p]
    ref.encoder_data.restype = ct.c_size_t
    ref.prepare_block.argtypes = [p, i, u, i]
    ref.prepare_block.restype = u
    ref.emit_block.argtypes = [p, i, u, u, i]
    ref.emit_block.restype = None
    ref.block_snapshot.argtypes = [p, p, ct.c_uint64, ct.c_uint64, i, i]
    ref.block_snapshot.restype = None


def load_constants(machine, ref, index):
    # Supply the vendor's code tables. Only the pointers within the three
    # static tree descriptors need translating from host to guest addresses.
    base, desc = CODES[index], DESCRIPTORS[index]
    offsets = (0, 0x100, 0x300, 0x380, 0x400, 0x450, 0x8D0, 0x948, 0x960, 0x9E0)
    addresses = [*(base + off for off in offsets), desc, desc + 32, desc + 64]
    buffer = ct.create_string_buffer(2048)
    for i, address in enumerate(addresses):
        size = ref.encoder_data(i, buffer)
        if i >= 10:
            tree = addresses[i - 5] if i < 12 else 0
            struct.pack_into("<QQ", buffer, 0, tree, addresses[i - 8])
        callback_pages(machine, [address, address + size - 1])
        machine.poke(address, buffer[:size])


def tokens(rng, i):
    """Literals plus length/distance pairs and the bytes they expand to."""
    n = rng.randint(5, 30) if i % 4 == 0 else rng.randint(80, 340)
    alphabet = (256, 3, 256, 20)[i % 4]
    distances, symbols, raw = [], bytearray(), bytearray()
    for _ in range(n):
        if 0 < len(raw) < 32000 and i % 4 == 3 and rng.randrange(7) == 0:
            distance = rng.randint(1, len(raw))
            symbol = rng.randrange(256)
            for _ in range(symbol + 3):
                raw.append(raw[-distance])
        else:
            distance = 0
            symbol = rng.randrange(alphabet)
            raw.append(symbol)
        distances.append(distance)
        symbols.append(symbol)
    return distances, symbols, raw


def block_input(rng, i):
    distances, symbols, raw = tokens(rng, i)
    n = len(symbols)
    data = bytearray(rng.randbytes(RAW) + raw + rng.randbytes(16))
    struct.pack_into(f"<{n}H", data, 0x2800, *distances)
    data[0x3000:0x3000 + n] = symbols
    host = ct.create_string_buffer(bytes(data), len(data))
    return host, n, raw


def compare(machine, ref, rng, va, name, i, index):
    op = list(ROUTINES).index(name)
    init = name == "_tr_init"
    host, n, raw = block_input(rng, i)
    blcodes = ref.prepare_block(host, op, n, 0 if i % 8 == 2 else 6)
    if not init:
        valid = i % 17
        struct.pack_into("<IH2xI", host, 0x1704, rng.randint(1, 15), rng.getrandbits(valid), valid)

    def snapshot(initialized):
        state = ct.create_string_buffer(STATE)
        ref.block_snapshot(state, host, HEAP, DESCRIPTORS[index], initialized, not init)
        return state.raw + host[STATE:]

    before = snapshot(not init)
    lit, dist, desc = HEAP + 0xB4, HEAP + 0x9A8, HEAP + 0xB38
    lmax = struct.unpack_from("<I", before, 0xB40)[0]
    dmax = struct.unpack_from("<I", before, 0xB58)[0]
    last = (i // 4) % 2
    args = ([], [], [desc], [lit, 1], [desc], [lit, lmax], [lit, lmax],
            [lmax + 1, dmax + 1, blcodes], [lit, dist], [HEAP + RAW, len(raw), last])[op]
    ref.emit_block(host, op, blcodes, len(raw), last)
    got = machine.call(int(va, 16), [before, *args], "void")
    return got, None, snapshot(True), []
