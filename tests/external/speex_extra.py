"""Compare Speex 1.1.9 floating-point routines using synthetic, caller-owned buffers."""
import ctypes as ct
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
SET = 0x1407AC6DE


def entries(index):
    return [] if index else list(FILTERS.items())


def dependencies(index):
    return {} if index else {"1407A8600": "speex"}  # fir_mem2, called by residue_percep_zero


def compile_reference(out):
    src = config_header(out)
    path = out / "speex_extra.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-DFLOATING_POINT", "-DRELEASE",
                    "-ffp-contract=off", "-I", src / "include", "-I", out,
                    *(src / "libspeex" / f"{u}.c" for u in ("misc", "filters")), "-o", path, "-lm"], check=True)
    return ct.CDLL(str(path))


def constants(machine):
    # The listings contain no data pages. Supply upstream constants only at
    # their RIP-relative operands. NEG32 is sign-bit XOR in floating-point mode.
    inputs = {
        0x140806CA4: struct.pack("<f", 1.0),  # signal_div numerator
        0x140806D00: struct.pack("<f", -0.0),  # arch.h NEG32
        0x140866B80: struct.pack("<d", 0.1),  # compute_rms bias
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
        ret = "float" if name == "compute_rms" else "void"
        fn.restype = ct.c_float if ret == "float" else None
        for i in range(count):
            check(machine, va, name, fn, filter_args(name, i, rng), ret, i)
        print(f"{va} {name}: {count} cases", flush=True)
