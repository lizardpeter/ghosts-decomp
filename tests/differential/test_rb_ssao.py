"""Differential cases for the HBAO+ ambient occlusion against the Store build: sub_14068E830 (gfx_d3d/rb_ssao.cpp).

The view (passed by pointer) has a random viewport, AO scale, multisample flag and render target ids and index;
those render targets' colour views are random values. The HBAO+ context is a COM model object (its two calls go
through the model's vtable): slot 0 logs the input it gets and slot 1 its device context, target and parameters,
the structures by the bytes the game fills (the holes it leaves alone are not compared), with the viewport the input
points at. The r_hbao dvars, the scene depth views and the immediate context lock's state are random;
R_ClearAllPixelTextures is faked and logged.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, SSAO = "ID3D11DeviceContext", "IUnknown"
RT_SIZE = 0x50
VIEW_SIZE = 0x1A78
DVARS = ("r_hbaoDebug", "r_hbaoRadius", "r_hbaoBias", "r_hbaoDetailAO", "r_hbaoCoarseAO", "r_hbaoPowerExponent",
         "r_hbaoBlurEnable", "r_hbaoBlurSharpness", "r_hbaoSceneScale")
# the bytes of the parameters the game writes (0x3C, 0x44 and 0x58 are holes)
PARAM_FIELDS = [(0, 0x3C), (0x40, 4), (0x48, 0x10)]
INPUT_FIELDS = [(0, 4), (8, 0x20)]
VIEWPORT_FIELDS = [(0, 0x18)]

M = {}


def _fields(mu, addr, fields):
    return b"".join(bytes(mu.mem_read(addr + o, n)) for o, n in fields)


def _f(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def _input(r):
    view = bytearray(VIEW_SIZE)
    view[0x40:0x150] = bytes(r.getrandbits(8) for _ in range(0x110))
    struct.pack_into("<4i", view, 0x150, *(r.choice([0, 0, r.randrange(-50, 2000)]) for _ in range(4)))
    struct.pack_into("<f", view, 0x184C, _f(r.choice([1.0, 0.0, 0.5, r.uniform(-2, 4)])))
    view[0x18B4] = r.choice([0, 1])
    ids = [r.randrange(0, 80) for _ in range(2)]
    struct.pack_into("<2iI", view, 0x1A6C, *ids, r.choice([0, 1]))
    dvars = [bytes([r.choice([0, 1])]) + bytes(3) if i in (0, 6) else struct.pack("<f", _f(r.uniform(-1, 8)))
             for i in range(len(DVARS))]
    colors = {i: [r.getrandbits(40) << 3 for _ in range(2)] for i in ids}
    depth = (r.getrandbits(40) << 3, r.getrandbits(40) << 3)
    lock = (r.getrandbits(64), r.choice((0, 0, 1)), r.getrandbits(32))

    def setup(w):
        M["m"] = m = w.m

        def set_input(call):
            inp = call.arg(0)
            viewport = struct.unpack("<Q", bytes(call.mu.mem_read(inp + 0x10, 8)))[0]
            m.observed.append(("setInput", _fields(call.mu, inp, INPUT_FIELDS[:1]),
                               bytes(call.mu.mem_read(inp + 8, 8)), bytes(call.mu.mem_read(inp + 0x18, 0x10)),
                               _fields(call.mu, viewport, VIEWPORT_FIELDS), call.arg(1) & 0xFFFFFFFF))
            return 0

        def render(call):
            m.observed.append(("renderAO", call.arg(0), call.arg(1), _fields(call.mu, call.arg(2), PARAM_FIELDS),
                               call.arg(3) & 0xFFFFFFFF))
            return 0

        model = ComModel({(SSAO, 0): "pi", (SSAO, 8): "pppi"}, {(SSAO, 0): set_input, (SSAO, 8): render})
        model.install(m)
        w.u64(va("unk_1430D5C68"), model.new(SSAO))
        dx = va("dx")
        w.u64(dx + 0x10, model.new(CTX))
        w.u64(dx + 0x3B68, lock[0])
        w.u32(dx + 0x18, lock[1])
        w.u32(dx + 0x1C, lock[2])
        for name, value in zip(DVARS, dvars):
            w.u64(va(name), w.alloc(bytes(0x10) + value + bytes(0x2C)))
        w.u64(va("unk_14A3852D0"), depth[0])
        w.u64(va("unk_14A3852E0"), depth[1])
        for i, (c0, c1) in colors.items():
            w.u64(va("gfxRenderTargets") + i * RT_SIZE + 0x08, c0)
            w.u64(va("gfxRenderTargets") + i * RT_SIZE + 0x28, c1)
    return {"args": [bytes(view)], "setup": setup}


def _rec_clear(mu):
    M["m"].observed.append(("R_ClearAllPixelTextures", mu.reg_read(UC_X86_REG_RCX)))
    return 0


def case(symbol, seed, make, n, ret="void", fakes=None):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": fakes or {}, "inputs": [make(r) for _ in range(n)]}


CASES = [case("?sub_14068E830@@YAXPEBUGfxSSAOView@@@Z", 0xE830, _input, 200,
              fakes={"?R_ClearAllPixelTextures@@YAXPEAUGfxCmdBufState@@@Z": _rec_clear})]
