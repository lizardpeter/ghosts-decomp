"""Compare Speex 1.1.9 floating-point routines using synthetic, caller-owned buffers."""
import ctypes as ct
import math
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_READ

from listings import callback_pages
from differential.harness import CRT_IMPORTS, HEAP, _page
from speex_bits import config_header
from speex_filters import vector
import speex_extra_modes as modes
from speex_extra_packets import QUANTIZERS, SPLIT, packet_args, split_args, tables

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
CODEBOOKS = {
    "140799B40": "compute_quant_weights",
    "140799DB0": "lsp_quant",
    "14079C680": "lsp_weight_quant",
    "14079C910": "compute_weighted_codebook",
    "14079CC50": "noise_codebook_quant",
    "1407A9FF0": "cheb_poly_eva",
    "1407AA160": "lpc_to_lsp",
}
LOCAL = {"split_cb_search_shape_sign_N1", "cheb_poly_eva", "compute_quant_weights", "lsp_quant", "lsp_weight_quant", "compute_weighted_codebook"}
FLOAT = {"compute_rms", "_spx_lpc", "cheb_poly_eva"}
INT = {"lsp_quant", "lsp_weight_quant", "lpc_to_lsp"}
SET, ACOS = 0x1407AC6DE, 0x1407AC816


def entries(index):
    functions = FILTERS | PREDICTION | CODEBOOKS | QUANTIZERS | SPLIT | modes.QUERIES | modes.DESTROY | modes.PITCH
    return [] if index else list(functions.items())


def dependencies(index):
    # fir_mem2, speex_bits_pack and speex_bits_unpack_unsigned are covered separately.
    return {} if index else {va: "speex" for va in ("1407A8600", "140796A40", "140796C90")}


def compile_reference(out):
    src = config_header(out)
    path = out / "speex_extra.so"
    units = ("misc", "filters", "vq", "lpc", "bits", "lsp_tables_nb", "high_lsp_tables")
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-DFLOATING_POINT", "-DRELEASE",
                    "-ffp-contract=off", "-I", src / "include", "-I", out,
                    "-I", src / "libspeex", Path(__file__).with_name("speex_extra_reference.c"),
                    *(src / "libspeex" / f"{u}.c" for u in units), "-Wl,-z,defs", "-o", path, "-lm"], check=True)
    return ct.CDLL(str(path)), modes.compile_modes(src, out)


def constants(machine, ref):
    # The listings contain no data pages. Supply upstream constants only at
    # their RIP-relative operands. NEG32 is sign-bit XOR in floating-point mode.
    inputs = {
        0x140806C98: struct.pack("<f", 0.5),  # vq_nbest energy multiplier
        0x140806CA4: struct.pack("<f", 1.0),  # signal_div numerator
        0x140806CE4: struct.pack("<f", -1.0),  # lpc_to_lsp lower frequency bound
        0x140806D00: struct.pack("<f", -0.0),  # arch.h NEG32
        0x140806D80: struct.pack("<f", 10.0),  # _spx_autocorr zero-lag bias
        0x14080CB48: struct.pack("<f", 0.03125),  # compute_weighted_codebook
        0x14080CCA0: struct.pack("<f", 1.0) * 4,  # lsp_interpolate SIMD complement
        0x140816490: struct.pack("<Q", (1 << 63) - 1),  # lpc_to_lsp fabs
        0x14081BF90: struct.pack("<d", 0.5),  # lsp_enforce_margin
        0x1408203C0: struct.pack("<d", 1.0),  # lpc_to_lsp grid spacing
        0x140866B80: struct.pack("<d", 0.1),  # compute_rms bias
        0x140866BA0: struct.pack("<d", 10.0),  # compute_quant_weights numerator
        0x140875CD8: struct.pack("<d", 0.9),  # lpc_to_lsp grid spacing
        0x1408273F8: struct.pack("<f", 0.99),  # forced_pitch_quant clamped coefficient
        0x1408D03D0: struct.pack("<d", 0.99),  # forced_pitch_quant threshold
        0x1408D0428: struct.pack("<d", 0.04),  # compute_quant_weights denominator offset
        0x1408D0440: struct.pack("<d", math.pi),  # lsp.c M_PI
        0x1408D04A0: struct.pack("<f", 2.0) * 4,  # lpc_to_lsp SIMD polynomial scaling
        0x1408D04C0: struct.pack("<d", 0.03125),  # signed shape contribution, cb_search.c
        0x1408D07A8: struct.pack("<d", 0.2),  # lpc_to_lsp grid refinement threshold
        0x1408D1800: struct.pack("<d", 0.003),  # _spx_lpc error regularizer
        # spx_cos in lsp.c evaluates the polynomial with subtracts for the
        # two negative terms, so the operands are -C4, C3, -C2, C1.
        0x1408D1808: struct.pack("<4f", 0.0012712095, 0.0414877472, 0.4999124376, 0.9999932946),
        0x1408D1818: struct.pack("<d", 1.5707963268),  # SPX_PI_2
    }
    inputs.update(tables(ref))
    mapped = set()
    for addr, data in inputs.items():
        for page in range(addr & ~4095, addr + len(data), 4096):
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


def codebook_args(name, i, rng):
    order = 2 * (i % 16 + 1)
    if name == "compute_quant_weights":
        return [frequencies(order, rng), rng.randbytes(4 * order + 16), order]
    if name == "cheb_poly_eva":
        width = order // 2 + 1
        x = rng.choice((-1.0, 1.0, rng.uniform(-1, 1)))
        return [vector(rng, width), ("f", x), order, rng.randbytes(4 * width + 16)]
    if name == "lpc_to_lsp":
        coefficients = struct.pack(f"<{order}f", *(rng.uniform(-1, 1) / order for _ in range(order)))
        # Q, P and the Chebyshev workspace each have order/2 + 1 elements.
        return [coefficients, order, rng.randbytes(4 * order + 16), i % 6,
                ("f", rng.uniform(0.01, 0.05)), rng.randbytes(12 * (order // 2 + 1) + 16)]
    if name == "noise_codebook_quant":
        signal, ak, awk1, awk2, _, n, p, scratch = filter_args("residue_percep_zero", i, rng)
        return [signal, ak, awk1, awk2, 0, p, n, vector(rng, n + 4), 0, 0,
                rng.randbytes(4 * n) + scratch, rng.randint(1, 10), i % 2]
    n, length = rng.randint(1, 64), i % 20 + 1
    book = rng.randbytes(n * length)
    if i % 13 == 12:
        book = book[:length] * n  # equal-distance choices
    if name == "compute_weighted_codebook":
        size = 4 * n * length + 16
        return [book, vector(rng, length), rng.randbytes(size), rng.randbytes(size),
                rng.randbytes(4 * n + 16), n, length, rng.randbytes(4 * length + 16)]
    signal = vector(rng, length + 4)
    if name == "lsp_quant":
        return [signal, book, n, length]
    if name == "lsp_weight_quant":
        weights = struct.pack(f"<{length}f", *(rng.uniform(0.1, 10) for _ in range(length)))
        return [signal, weights, book, n, length]
    raise ValueError(name)


def guest_end(args):
    return HEAP + sum(_page(len(x) + 16) for x in args if isinstance(x, bytes))


def reference(fn, args, backing, scratch=()):
    """Attach caller-owned arrays to pointers in a struct for both address spaces."""
    guest = list(args)
    host = [ct.create_string_buffer(x, len(x)) if isinstance(x, bytes)
            else ct.c_float(x[1]) if isinstance(x, tuple) else ct.c_int(x) for x in args]
    links = []
    for slot, offset, data in backing:
        # Extra arguments are unused by the guest function, but their buffers
        # are compared. Use Machine's regular heap alignment and guard space.
        addr = guest_end(guest)
        payload = ct.create_string_buffer(data, len(data))
        header = bytearray(guest[slot])
        struct.pack_into("<Q", header, offset, addr)
        guest[slot] = bytes(header)
        struct.pack_into("<Q", host[slot], offset, ct.addressof(payload))
        guest.append(data)
        host.append(payload)
        links.append((slot, offset, payload, addr))
    result = fn(*host[:len(args)])
    for slot, offset, payload, addr in links:
        if struct.unpack_from("<Q", host[slot], offset)[0] != ct.addressof(payload):
            raise AssertionError("reference replaced caller-owned storage")
        struct.pack_into("<Q", host[slot], offset, addr)
    for slot, count in scratch:
        # The split search stores pointers into its own workspace. Verify each
        # address then translate it to the corresponding offset in guest RAM.
        buf = host[slot]
        addr = guest_end(guest[:slot])
        for offset in range(0, count * 8, 8):
            pos = struct.unpack_from("<Q", buf, offset)[0] - ct.addressof(buf)
            if not 0 <= pos < len(buf):
                raise AssertionError("reference pointer outside scratch storage")
            struct.pack_into("<Q", buf, offset, addr + pos)
    return guest, result, [x.raw for x in host if isinstance(x, ct.Array)]


def check(machine, va, name, fn, args, ret, i, backing=(), scratch=()):
    guest, result, buffers = reference(fn, args, backing, scratch)
    got = machine.call(int(va, 16), guest, ret, fakes={SET: machine._memset, ACOS: CRT_IMPORTS["acos"]})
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
    ref, control = ref
    constants(machine, ref)
    callback_pages(machine, [SET, ACOS])
    for va, name in entries(index):
        if va in modes.DESTROY:
            modes.destroy(machine, control, va, name, count, rng)
        elif va in modes.PITCH:
            modes.pitch(machine, control, va, name, count, rng)
        elif va in modes.QUERIES:
            fn = getattr(control, "sample_" + name)
            for i in range(count):
                args, backing = modes.query_args(name, i, rng)
                check(machine, va, name, fn, args, "int", i, backing)
        else:
            compare_vectors(machine, ref, count, rng, va, name)
        print(f"{va} {name}: {count} cases", flush=True)


def compare_vectors(machine, ref, count, rng, va, name):
    fn = getattr(ref, "sample_" + name if name in LOCAL else name)
    ret = "float" if name in FLOAT else "int" if name in INT else "void"
    fn.restype = {"float": ct.c_float, "int": ct.c_int, "void": None}[ret]
    make = filter_args if va in FILTERS else prediction_args if va in PREDICTION else codebook_args
    for i in range(count):
        scratch = ()
        if va in SPLIT:
            args, backing, scratch = split_args(name, i, rng)
        elif va in QUANTIZERS:
            args, backing = packet_args(name, i, rng, frequencies)
        else:
            args, backing = make(name, i, rng), ()
        check(machine, va, name, fn, args, ret, i, backing, scratch)
