"""Generate three-tap pitch packets, synthetic gain books and signal history."""
import struct

from speex_extra_packets import bitstream
from speex_filters import vector

PITCH = {"140799300": "pitch_unquant_3tap"}


def constants():
    # ltp.c decodes gains in 1/64 steps. arch.h adds VERY_SMALL to
    # excitation samples on both the scalar and two-double SIMD paths.
    return {
        0x1408D03B8: ("d", 0.015625), 0x140808750: ("f", 0.95),
        0x1408D03B0: ("d", 1e-15), 0x1408D03F0: ("d", 1e-15), 0x1408D03F8: ("d", 1e-15),
    }


def parameters(i, rng):
    # ltp_params contains the gain book pointer, gain_bits, pitch_bits.
    # Provide two full banks so cdbk_offset may select either one.
    gain_bits = rng.randint(2, 7)
    pitch_bits = 1 + i % 7
    params = struct.pack("<Qii", 0, gain_bits, pitch_bits)
    book = rng.randbytes(6 << gain_bits)
    start = 17
    end = start + (1 << pitch_bits) - 1
    return start, end, params, book, gain_bits + pitch_bits


def unquant(i, rng):
    start, end, params, book, bits = parameters(i, rng)
    state, payload = bitstream(False, bits, i, rng)
    n = 1 + (i * 23) % 80
    history = end + 1
    signal = vector(rng, history + n + 4)
    args = [signal, start, end, ("f", rng.random()), params, n, rng.randbytes(20),
            rng.randbytes(28), state, rng.randbytes(12 * n + 16), i % 6,
            n * rng.randrange(4), ("f", rng.uniform(0, 2)), (i // 2) % 2]
    return args, [(4, 0, book), (8, 0, payload)], {0: history}
