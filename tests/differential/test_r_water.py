"""Differential cases for the water texture upload against the Store build: R_UploadWaterTextureInternal
(gfx_d3d/r_water.cpp).

The water_t (power-of-two M and N up to 4096 samples, random time, wTerm with zeros and negatives, H0X/H0Y) is
the setup's first allocation, passed through a WaterWorkerCmd. The sine table and the g_fltMin / g_negativeZero
vectors are random (so leaving either out shows). WaterAmplitudesFromFrequencies is faked: it logs the spectrum it
gets (HX and HY by content) and replaces it with random amplitudes (some zero, huge, negative, infinite or NaN)
that the inlined pixel pass turns into bytes. The staging image's texture and the image's view are COM model
objects; Map hands out a block with a random row pitch, which Unmap logs, and GetResource hands out a model
resource. waterGlob (the pixels included) is compared as an image global.
"""
import math
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, RES, VIEW = "ID3D11DeviceContext", "ID3D11Resource", "ID3D11View"
WATER = 0x00500000  # harness.py SCRATCH: the setup's first allocation

M = {}


def _f(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def _floats(values):
    return struct.pack("<%df" % len(values), *values)


def _amplitude(r, count):
    k = r.random()
    if k < 0.1:
        return 0.0
    if k < 0.13:
        return r.choice([math.inf, -math.inf, math.nan])
    if k < 0.2:
        return r.uniform(-1e30, 1e30)
    return r.uniform(-1.6, 1.6) * count


def _input(r):
    m_, n_ = r.choice([(4, 4), (8, 8), (16, 16), (32, 32), (64, 64), (64, 32), (16, 64), (8, 4)])
    count = m_ * n_
    time = _f(r.uniform(0, 1000))
    wterm = [0.0 if r.random() < 0.15 else _f(r.uniform(-3, 10)) for _ in range(count)]
    h0x = [_f(r.uniform(-50, 50)) for _ in range(count)]
    h0y = [_f(r.uniform(-50, 50)) for _ in range(count)]
    sin_table = [_f(r.uniform(-1, 1)) for _ in range(1024)]
    flt_min = [_f(r.uniform(0, 4)) for _ in range(4)]
    neg_zero = [_f(r.uniform(-0.3, 0.3)) for _ in range(4)]
    amplitudes = ([_amplitude(r, count) for _ in range(count)], [_amplitude(r, count) for _ in range(count)])
    width, height = r.choice([(m_, n_), (m_, n_), (n_, m_), (m_, 1), (4, 4)])
    pitch = width + r.choice([0, 3, 64, 200])

    def setup(w):
        M["m"] = m = w.m

        def log(*a):
            m.observed.append(a)

        def amplitudes_fake(mu):
            hx, hy = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX)
            log("WaterAmplitudesFromFrequencies", hx, hy, mu.reg_read(UC_X86_REG_R8),
                bytes(mu.mem_read(hx, count * 4)), bytes(mu.mem_read(hy, count * 4)))
            mu.mem_write(hx, _floats(amplitudes[0]))
            mu.mem_write(hy, _floats(amplitudes[1]))
            return 0

        M["fake"] = amplitudes_fake

        def map_(call):
            block = call.model.alloc(bytes(pitch * height), call.mu)
            M["block"] = block
            call.mu.mem_write(call.arg(4), struct.pack("<QII", block, pitch, pitch * height))
            return 0

        def unmap(call):
            log("Unmap.data", bytes(call.mu.mem_read(M["block"], pitch * height)))
            return 0

        def get_resource(call):
            call.out_object(0, RES)
            return 0

        water = bytearray(0x58)
        assert w.alloc(bytes(water)) == WATER
        model = ComModel({(CTX, 14 * 8): "piiip", (CTX, 15 * 8): "pi", (CTX, 46 * 8): "piiiipip",
                          (CTX, 54 * 8): "p", (VIEW, 7 * 8): "p", (RES, 2 * 8): ""},
                         {(CTX, 14 * 8): map_, (CTX, 15 * 8): unmap, (VIEW, 7 * 8): get_resource})
        model.install(m)
        w.u64(va("dx") + 0x10, model.new(CTX))
        staging = bytearray(0x68)
        struct.pack_into("<Q", staging, 0, model.new(RES))
        struct.pack_into("<HH", staging, 0x2C, width, height)
        image = bytearray(0x68)
        struct.pack_into("<QQ", image, 0, model.new(RES), model.new(VIEW))
        struct.pack_into("<f", water, 0, time)
        struct.pack_into("<QQQii", water, 8, w.alloc(_floats(h0x)), w.alloc(_floats(h0y)), w.alloc(_floats(wterm)),
                         m_, n_)
        struct.pack_into("<QQ", water, 0x48, w.alloc(bytes(image)), w.alloc(bytes(staging)))
        w.write(WATER, bytes(water))
        w.write(va("waterGlobStatic"), _floats(sin_table))
        w.write(va("g_fltMin"), _floats(flt_min))
        w.write(va("g_negativeZero"), _floats(neg_zero))
        M.pop("block", None)
    return {"args": [struct.pack("<Q", WATER)], "setup": setup}


def _amplitudes(mu):
    return M["fake"](mu)


def case(symbol, seed, make, n, ret="void"):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret,
            "fakes": {"?WaterAmplitudesFromFrequencies@@YAXPEIAM0PEIBUwater_t@@@Z": _amplitudes},
            "inputs": [make(r) for _ in range(n)]}


CASES = [case("?R_UploadWaterTextureInternal@@YAXPEAX@Z", 0xABE0, _input, 120)]
