"""Generate three-tap pitch packets, synthetic gain books and signal history."""
import struct

from speex_extra_packets import bitstream
from speex_filters import vector

PITCH = {
    "140799300": "pitch_unquant_3tap",
    "140797F80": "pitch_gain_search_3tap",
    "140798DB0": "pitch_search_3tap",
}


def constants():
    # ltp.c decodes gains in 1/64 steps. arch.h adds VERY_SMALL to
    # excitation samples on both the scalar and two-double SIMD paths.
    return {
        # Pitch control uses a 32-level bias, 64-level gain normalization,
        # a 127 ceiling for the gain penalty, and two tuning factors.
        0x14082328C: ("f", 64.0), 0x140829698: ("f", 32.0), 0x1408234E0: ("f", 127.0),
        0x14081BF88: ("d", 0.01), 0x14080D770: ("d", 0.001), 0x1408D03D8: ("d", 64.0),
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


def search(i, rng, *, gains_only):
    start, end, params, book, bits = parameters(i, rng)
    n = 4 * (1 + i % 16)
    order = rng.randint(1, min(16, n - 1))
    coeffs = [struct.pack(f"<{order}f", *(rng.uniform(-0.9, 0.9) / order for _ in range(order))) for _ in range(3)]
    target = vector(rng, n)
    excitation = vector(rng, n + 4)
    impulse = vector(rng, n)
    bank, tuning = i % 2, rng.randint(0, 100)
    # Two sets of three subframes plus syn_percep_zero's filter state.
    gain_words = 6 * n + order
    if gains_only:
        delay = rng.randint(start, end)
        history = vector(rng, delay + 1)
        stack = rng.randbytes(4 * gain_words + 16)
        args = [target, *coeffs, excitation, params, delay, order, n, 0, stack, history,
                impulse, vector(rng, n + 4), rng.randbytes(20), bank, tuning]
        return args, [(5, 0, book)], {11: delay + 1}

    # Invalid bounds select the empty-search path and two zero packet fields.
    if i % 17 == 16:
        end = start - 1
    weighted = vector(rng, n + end + 1)
    history = vector(rng, end + 1)
    state, payload = bitstream(True, bits, i, rng)
    complexity = (0, 1, 2, 5, 10, 11)[i % 6]
    keep = max(1, min(10, complexity))
    # The open-loop and gain searches share the same scratch tail.
    open_words = keep + 3 * (end - start + 1) + 1
    words = keep + 3 * n + max(open_words, gain_words)
    stack = rng.randbytes(4 * words + 16)
    args = [target, weighted, *coeffs, excitation, params, start, end, ("f", rng.random()),
            order, n, state, stack, history, impulse, complexity, bank, tuning]
    return args, [(6, 0, book), (12, 0, payload)], {1: end + 1, 14: end + 1}
