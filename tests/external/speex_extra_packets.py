"""Speex line spectral pair packets. Supply upstream tables and synthetic bit cursors."""
import ctypes as ct
import struct

from speex_bits import CAPACITY, STATE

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
