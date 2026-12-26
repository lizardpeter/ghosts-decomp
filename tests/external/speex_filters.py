"""Compare floating-point Speex filters byte for byte, including delays and padding."""
import ctypes as ct
import struct

FUNCTIONS = {"1407A7510": "bw_lpc", "1407A7D00": "comb_filter_mem_init",
             "1407A8600": "fir_mem2", "1407A92E0": "signal_mul", "1407A9530": "scal_quant"}


def vector(rng, length):
    return struct.pack(f"<{length}f", *(rng.uniform(-2, 2) for _ in range(length)))


def inputs(name, rng, i):
    order = 1 + i % 16
    length = 1 + (i * 37) % 163
    if name == "bw_lpc":
        return [("f", rng.random()), vector(rng, order), rng.randbytes(4 * order + 16), order]
    if name == "comb_filter_mem_init":
        return [rng.randbytes(36)]
    if name == "fir_mem2":
        return [vector(rng, length), vector(rng, order), rng.randbytes(4 * length + 16),
                length, order, vector(rng, order + 4)]
    if name == "signal_mul":
        return [vector(rng, length), rng.randbytes(4 * length + 16), ("f", rng.uniform(-4, 4)), length]
    if name == "scal_quant":
        bounds = sorted(rng.uniform(-1, 1) for _ in range(order))
        value = rng.choice(bounds) if i % 2 else rng.uniform(-2, 2)
        return [("f", value), struct.pack(f"<{order}f", *bounds), order + 1]
    raise ValueError(name)


def compare(machine, ref, count, rng, invoke):
    for va, name in FUNCTIONS.items():
        fn = getattr(ref, name)
        fn.restype = ct.c_int if name == "scal_quant" else None
        for i in range(count):
            args = inputs(name, rng, i)
            host = [ct.create_string_buffer(x, len(x)) if isinstance(x, bytes)
                    else ct.c_float(x[1]) if isinstance(x, tuple) else ct.c_int(x) for x in args]
            result = fn(*host)
            buffers = [x.raw for x in host if isinstance(x, ct.Array)]
            invoke(machine, va, args, "int" if fn.restype else "void", (result, buffers), f"{name} case {i}")
        print(f"{va} {name}: {count} cases", flush=True)
