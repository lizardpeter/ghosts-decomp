"""Compare initializer allocations, mode links, filter windows, and lower-band controls."""
import ctypes as ct
import math
import struct
import subprocess
from pathlib import Path

from unicorn.x86_const import UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8

from listings import callback_pages
from differential.harness import CRT_IMPORTS, HEAP

INIT = {"1407A3680": "nb_encoder_init", "1407A5020": "sb_decoder_init", "1407A6FC0": "sb_encoder_init"}
ALLOC, LOW_ENC, LOW_DEC = 0x1407970B0, 0x140797020, 0x140796E90
CTL_ENC, CTL_DEC = 0x140797000, 0x140796E70
COS, EXP = 0x1407AC822, 0x1407AC858
HEADER, SPACE = 1024, 65536


def compile_init(flags, src, out):
    path = out / "speex_state_init.so"
    subprocess.run([*flags, "-shared", "-ffunction-sections", "-fdata-sections", "-fvisibility=hidden",
                    Path(__file__).with_name("speex_state_init.c"),
                    *(src / "libspeex" / f"{name}.c" for name in ("nb_celp", "sb_celp", "vbr")),
                    "-Wl,--gc-sections,-z,defs", "-o", path, "-lm"], check=True)
    fn = ct.CDLL(str(path)).sample_init
    fn.argtypes = [ct.c_int, ct.c_void_p, ct.c_void_p, ct.c_size_t, ct.POINTER(ct.c_int),
                   ct.POINTER(ct.c_float), ct.POINTER(ct.c_int)]
    return fn


def constants():
    # Asymmetric window coefficients and lag window scale in nb_celp.c
    # and sb_celp.c. The -0.5 exponent multiplier is shared with comb_filter.
    return {
        0x1408D0440: ("d", math.pi), 0x1408D09A0: ("d", 0.46), 0x1408D09A8: ("d", 0.54),
        0x1408D09C0: ("d", 2 * math.pi), 0x1408D09C8: ("d", 16384.0),
    }


def callbacks(rate, fail, trace):
    position = HEADER

    def allocate(mu):
        nonlocal position
        size = mu.reg_read(UC_X86_REG_RCX) & 0xffffffff
        trace.append(size)
        if not 0 < size <= SPACE - position:
            raise AssertionError(f"invalid fixture allocation {size}")
        mu.reg_write(UC_X86_REG_RAX, 0 if fail and len(trace) == 1 else HEAP + position)
        position += (size + 15) & ~15

    def lower(mu, code):
        if mu.reg_read(UC_X86_REG_RCX) != HEAP + 512:
            raise AssertionError("unexpected lower-band mode")
        trace.append(code)
        mu.reg_write(UC_X86_REG_RAX, HEAP + 768)

    def control(mu, encoder):
        if mu.reg_read(UC_X86_REG_RCX) != HEAP + 768:
            raise AssertionError("unexpected lower-band state")
        request = mu.reg_read(UC_X86_REG_RDX) & 0xffffffff
        ptr = mu.reg_read(UC_X86_REG_R8)
        if encoder and request == 4:  # SPEEX_SET_QUALITY
            trace.extend([-3, struct.unpack("<i", mu.mem_read(ptr, 4))[0]])
        elif request == 25:  # SPEEX_GET_SAMPLING_RATE
            trace.append(-4 if encoder else -5)
            mu.mem_write(ptr, struct.pack("<i", rate))
        else:
            raise AssertionError(f"unexpected control {request}")
        mu.reg_write(UC_X86_REG_RAX, 0)

    return {
        ALLOC: allocate, LOW_ENC: lambda mu: lower(mu, -1), LOW_DEC: lambda mu: lower(mu, -2),
        CTL_ENC: lambda mu: control(mu, True), CTL_DEC: lambda mu: control(mu, False),
        COS: CRT_IMPORTS["cos"], EXP: CRT_IMPORTS["exp"],
    }


def compare(machine, fn, va, name, count, rng, vbr):
    op = ("nb_encoder_init", "sb_decoder_init", "sb_encoder_init").index(name)
    callback_pages(machine, callbacks(0, False, []))
    for i in range(count):
        rate, fail = rng.choice((8000, 16000)), i % 23 == 22
        cfg = (ct.c_int * 6)(rng.choice((10, 20, 40)), rng.choice((6, 8, 10)),
                             rng.randint(72, 144), rng.randint(1, 4), rate, fail)
        weights = (ct.c_float * 4)(rng.random(), rng.random(), rng.uniform(0.001, 0.03), rng.random())
        arena, header = ct.create_string_buffer(SPACE), ct.create_string_buffer(HEADER)
        events = (ct.c_int * 48)()
        n = fn(op, arena, header, HEAP, cfg, weights, events)
        if n < 1:
            raise AssertionError(f"{name} case {i}: invalid reference fixture")
        trace = []
        data = header.raw + bytes(SPACE - HEADER)
        fakes = callbacks(rate, fail, trace) | vbr
        got = machine.call(int(va, 16), [data], "int64", fakes=fakes)
        expected = 0 if fail else HEAP + HEADER
        if got != (expected, [arena.raw], {}, []) or trace != events[:n]:
            diff = next((j for j, (a, b) in enumerate(zip(got[1][0], arena.raw)) if a != b), None) if got[1] else None
            raise AssertionError(f"{va} {name} case {i}: {got[0]} vs {expected}, first diff {diff}, "
                                 f"trace {trace} vs {events[:n]}")
