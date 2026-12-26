"""Speex line spectral pair packets. Supply upstream tables and synthetic bit cursors."""
import ctypes as ct
import struct

from speex_bits import CAPACITY, STATE
from speex_filters import vector

QUANTIZERS = {
    "14079A000": "lsp_quant_high",
    "14079A740": "lsp_quant_lbr",
    "14079AE90": "lsp_quant_nb",
    "14079B6F0": "lsp_unquant_high",
    "14079BB20": "lsp_unquant_lbr",
    "14079BFE0": "lsp_unquant_nb",
}


def tables(ref):
    # quant_lsp.c uses rounded decimal literals for these scale factors.
    # Keep their exact values, including the paired doubles used by SIMD.
    values = {
        0x14083B850: struct.pack("<2i", 0, 1),  # lane indices for LSP_LINEAR
        0x140873298: struct.pack("<d", 0.25),
        0x1408D0410: struct.pack("<3d", 0.00097656, 0.0019531, 0.0039062),  # LSP_DIV_*
        0x1408D0430: struct.pack("<2d", 0.3125, 0.75),  # LSP_LINEAR_HIGH
        0x1408D0448: struct.pack("<d", 256.0),  # LSP_SCALE
    }
    for addr, value in ((0x1408D0450, 0.00097656), (0x1408D0460, 0.0019531), (0x1408D0470, 0.25),
                        (0x1408D0480, 0.3125), (0x1408D0490, 0.75), (0x1408D04B0, 256.0)):
        values[addr] = struct.pack("<d", value) * 2
    # Each address is an operand of the corresponding lsp_quant call
    # or lsp_unquant table lookup. All bytes come from the vendored C.
    for addr, name, width in (
        (0x1408D0C80, "cdbk_nb", 10),
        (0x1408D0F00, "cdbk_nb_low1", 5),
        (0x1408D1040, "cdbk_nb_low2", 5),
        (0x1408D1180, "cdbk_nb_high1", 5),
        (0x1408D12C0, "cdbk_nb_high2", 5),
        (0x1408D1400, "high_lsp_cdbk", 8),
        (0x1408D1600, "high_lsp_cdbk2", 8),
    ):
        values[addr] = bytes((ct.c_byte * (64 * width)).in_dll(ref, name))
    return values


def bitstream(write, bits, i, rng):
    """A packet with a nonzero prefix, partial-byte cursor and a checked tail."""
    cursor = i % 24
    prefix = rng.randbytes(cursor // 8)
    if write:
        # speex_bits_pack ORs bits into the current byte.
        partial = rng.getrandbits(cursor % 8) << (8 - cursor % 8)
        data = (prefix + bytes([partial])).ljust(CAPACITY, b"\0")
        length = cursor
    else:
        data = prefix + rng.randbytes(CAPACITY - len(prefix))
        # Include short reads to check the overflow flag and retained cursor.
        length = cursor + (rng.randrange(bits) if i % 9 == 8 else bits)
    state = STATE.pack(0, length, cursor // 8, cursor % 8, 0, 0, CAPACITY, 0x1234, 0)
    return state, data + rng.randbytes(16)


def packet_args(name, i, rng, frequencies):
    band = name.rsplit("_", 1)[1]
    order = 8 if band == "high" else 10
    write = name.startswith("lsp_quant_")
    packet, data = bitstream(write, {"high": 12, "lbr": 18, "nb": 30}[band], i, rng)
    args = [rng.randbytes(order * 4 + 16), order, packet]
    if write:
        args.insert(0, frequencies(order, rng))
    return args, [(len(args) - 1, 0, data)]


SPLIT = {
    "14079EF90": "split_cb_shape_sign_unquant",
    "14079E490": "split_cb_search_shape_sign_N1",
    "14079CE40": "split_cb_search_shape_sign",
}


def split_args(name, i, rng):
    width, groups = (3, 4, 5, 8, 10, 16)[i % 6], rng.randint(1, 6)
    shape_bits = rng.randint(2, 6)
    signed = (i // 6) % 2
    n = width * groups
    book = rng.randbytes(width << shape_bits)
    # split_cb_params, including the pointer to the signed-byte book.
    params = struct.pack("<iiQii", width, groups, 0, shape_bits, signed)
    write = name != "split_cb_shape_sign_unquant"
    state, data = bitstream(write, groups * (shape_bits + signed), i, rng)
    exc = vector(rng, n + 4)
    if not write:
        args = [exc, params, n, state, rng.randbytes(8 * groups + 16)]
        return args, [(1, 8, book), (3, 0, data)], ()

    # With two and three candidates the general routine uses the scalar
    # workspace path. Larger searches depend on a runtime CPU feature flag.
    choices = 1 if name.endswith("_N1") else 2 + (i // 2) % 2
    order = rng.randint(2, 10)
    coeffs = [struct.pack(f"<{order}f", *(rng.uniform(-0.9, 0.9) / order for _ in range(order))) for _ in range(3)]
    # cb_search.c reserves response and energy arrays, current and prior
    # targets, 4 pointer arrays and candidate indices, plus filter workspace.
    words = ((1 << shape_bits) * (width + 1) + (3 + 2 * choices) * n
             + (1 + 2 * choices) * groups + 12 * choices + max(order, width))
    stack = rng.randbytes(4 * words + 16)
    args = [vector(rng, n), *coeffs, params, order, n, exc, vector(rng, n), state, stack, choices, (i // 4) % 2]
    links = [(10, 4 * choices)] if choices > 1 else []
    return args, [(4, 8, book), (9, 0, data)], links
