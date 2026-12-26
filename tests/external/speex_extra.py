"""Compare Speex 1.1.9 floating-point routines using synthetic, caller-owned buffers."""
import ctypes as ct
import math
import struct
import subprocess

from unicorn import UC_PROT_READ

from listings import callback_pages
from speex_bits import config_header
from speex_filters import vector

FILTERS = {
    "1407A7D20": "compute_impulse_response",
    "1407A81D0": "compute_rms",
    "1407A82D0": "filter_mem2",
    "1407A8810": "fir_mem_up",
    "1407A8AF0": "iir_mem2",
    "1407A8D20": "qmf_decomp",
    "1407A90B0": "residue_percep_zero",
    "1407A9190": "signal_div",
    "1407A9430": "syn_percep_zero",
}
PREDICTION = {
    "1407A9590": "vq_nbest",
    "1407A9820": "vq_nbest_sign",
    "1407A9BC0": "_spx_autocorr",
    "1407A9D00": "_spx_lpc",
    "1407AA790": "lsp_enforce_margin",
    "1407AA9E0": "lsp_interpolate",
    "1407AAC30": "lsp_to_lpc",
}
SET = 0x1407AC6DE


def entries(index):
    return [] if index else list((FILTERS | PREDICTION).items())


def dependencies(index):
    return {} if index else {"1407A8600": "speex"}  # fir_mem2, called by residue_percep_zero


def compile_reference(out):
    src = config_header(out)
    path = out / "speex_extra.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-DFLOATING_POINT", "-DRELEASE",
                    "-ffp-contract=off", "-I", src / "include", "-I", out,
                    *(src / "libspeex" / f"{u}.c" for u in ("misc", "filters", "vq", "lpc", "lsp")), "-o", path, "-lm"], check=True)
    return ct.CDLL(str(path))


def constants(machine):
    # The listings contain no data pages. Supply upstream constants only at
    # their RIP-relative operands. NEG32 is sign-bit XOR in floating-point mode.
    inputs = {
        0x140806C98: struct.pack("<f", 0.5),  # vq_nbest energy multiplier
        0x140806CA4: struct.pack("<f", 1.0),  # signal_div numerator
        0x140806D00: struct.pack("<f", -0.0),  # arch.h NEG32
        0x140806D80: struct.pack("<f", 10.0),  # _spx_autocorr zero-lag bias
        0x14080CCA0: struct.pack("<f", 1.0) * 4,  # lsp_interpolate SIMD complement
        0x14081BF90: struct.pack("<d", 0.5),  # lsp_enforce_margin
        0x140866B80: struct.pack("<d", 0.1),  # compute_rms bias
        0x1408D0440: struct.pack("<d", math.pi),  # lsp.c M_PI
        0x1408D1800: struct.pack("<d", 0.003),  # _spx_lpc error regularizer
        # spx_cos in lsp.c evaluates the polynomial with subtracts for the
        # two negative terms, so the operands are -C4, C3, -C2, C1.
        0x1408D1808: struct.pack("<4f", 0.0012712095, 0.0414877472, 0.4999124376, 0.9999932946),
        0x1408D1818: struct.pack("<d", 1.5707963268),  # SPX_PI_2
    }
    mapped = set()
    for addr, data in inputs.items():
        page = addr & ~4095
        if page not in mapped:
            machine.mu.mem_map(page, 4096, UC_PROT_READ)
            mapped.add(page)
        machine.poke(addr, data)


def filter_args(name, i, rng):
    order = 1 + i % 16
    length = order + 1 + (i * 37) % 145
    if name in ("fir_mem_up", "qmf_decomp"):
        # The polyphase filter needs multiples of four. The next frame's
        # delay line is copied from the end of the current input.
        taps = 4 * order
        length = taps + 4 * ((i * 17) % 33)
        kernel = vector(rng, taps)
        delay = vector(rng, taps + 4)
        scratch = rng.randbytes(4 * (length + 2 * taps) + 16)
        if name == "fir_mem_up":
            return [vector(rng, length // 2), kernel, rng.randbytes(4 * length + 16),
                    length, taps, delay, scratch]
        return [vector(rng, length), kernel, rng.randbytes(2 * length + 16),
                rng.randbytes(2 * length + 16), length, taps, delay, scratch]

    signal = bytes(4 * length) if i % 13 == 12 else vector(rng, length)
    if name == "compute_rms":
        return [signal, length]
    dest = rng.randbytes(4 * length + 16)
    if name == "signal_div":
        scale = rng.choice((-1, 1)) * rng.uniform(0.25, 4)
        return [signal, dest, ("f", scale), length]

    def coefficients():
        # Small feedback coefficients keep the recurrence stable.
        return struct.pack(f"<{order}f", *(rng.uniform(-0.9, 0.9) / order for _ in range(order)))

    if name == "filter_mem2":
        return [signal, coefficients(), coefficients(), dest, length, order, vector(rng, order + 4)]
    if name == "iir_mem2":
        return [signal, coefficients(), dest, length, order, vector(rng, order + 4)]
    filters = [coefficients(), coefficients(), coefficients(), dest, length, order, rng.randbytes(8 * order + 16)]
    if name == "compute_impulse_response":
        return filters
    if name in ("residue_percep_zero", "syn_percep_zero"):
        return [signal, *filters]
    raise ValueError(name)


def frequencies(order, rng):
    # Ordered angles in (0, pi) for the prediction routines.
    return struct.pack(f"<{order}f", *((j + rng.uniform(0.1, 0.9)) * math.pi / order for j in range(order)))


def prediction_args(name, i, rng):
    length = 1 + i % 32
    if name in ("vq_nbest", "vq_nbest_sign"):
        rows = rng.randint(1, 32)
        keep = (1, rows, rng.randint(1, rows))[i % 3]
        codebook = vector(rng, length * rows)
        if i % 11 == 10:
            codebook = codebook[:4 * length] * rows  # tied distances
        energies = [sum(x * x for x in row) for row in struct.iter_unpack(f"<{length}f", codebook)]
        return [vector(rng, length), codebook, length, rows, struct.pack(f"<{rows}f", *energies),
                keep, rng.randbytes(4 * keep + 16), vector(rng, keep + 4), rng.randbytes(16)]
    if name == "_spx_autocorr":
        n = length + rng.randrange(160)
        return [vector(rng, n), rng.randbytes(4 * length + 16), length, n]
    if name == "_spx_lpc":
        # Diagonally dominant autocorrelations keep the recurrence stable.
        ac = struct.pack("<f", 256.0) + vector(rng, length)
        if i % 7 == 6:
            ac = bytes(len(ac))
        return [rng.randbytes(4 * length + 16), ac, length]
    if name == "lsp_enforce_margin":
        n = length + 1
        return [frequencies(n, rng) + rng.randbytes(16), n, ("f", rng.uniform(0, 0.25))]
    if name == "lsp_interpolate":
        frames = 1 + (i * 3) % 7
        return [frequencies(length, rng), frequencies(length, rng), rng.randbytes(4 * length + 16),
                length, rng.randrange(frames), frames]
    if name == "lsp_to_lpc":
        order = 2 * (1 + i % 16)
        return [frequencies(order, rng), rng.randbytes(4 * order + 16), order, rng.randbytes(12 * order + 24)]
    raise ValueError(name)


def check(machine, va, name, fn, args, ret, i):
    host = [ct.create_string_buffer(x, len(x)) if isinstance(x, bytes)
            else ct.c_float(x[1]) if isinstance(x, tuple) else ct.c_int(x) for x in args]
    result = fn(*host)
    buffers = [x.raw for x in host if isinstance(x, ct.Array)]
    got = machine.call(int(va, 16), args, ret, fakes={SET: machine._memset})
    if ret == "float":
        same = isinstance(got[0], float) and struct.pack("<f", got[0]) == struct.pack("<f", result)
    else:
        same = got[0] == result
    if not same or got[1:] != (buffers, {}, []):
        diff = [(j, next((k for k, (x, y) in enumerate(zip(a, b)) if x != y), None))
                for j, (a, b) in enumerate(zip(got[1], buffers)) if a != b]
        raise AssertionError(f"{va} {name} case {i}: {got[0]} vs {result}, differing buffers and offsets {diff}, "
                             f"global writes {len(got[2])}, observed calls {len(got[3])}")


def compare(machine, ref, count, rng, index):
    if index:
        return
    constants(machine)
    callback_pages(machine, [SET])
    for va, name in entries(index):
        fn = getattr(ref, name)
        ret = "float" if name in ("compute_rms", "_spx_lpc") else "void"
        fn.restype = ct.c_float if ret == "float" else None
        make = filter_args if va in FILTERS else prediction_args
        for i in range(count):
            check(machine, va, name, fn, make(name, i, rng), ret, i)
        print(f"{va} {name}: {count} cases", flush=True)
