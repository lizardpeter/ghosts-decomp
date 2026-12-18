"""Differential cases for R_TessTrianglesList (Store 140691A00, gfx_d3d/rb_tess.cpp) against the Store build.

As test_rb_tess_bmodel.py: the draw list arguments by pointer, the game's gfxCmdBufSourceState and gfxCmdBufState as
the context (their writes compared), the d3dctx model context as the device, every engine call a logged fake
(contexts by content). The list's iterator, list info and flags are passed through to R_DrawBspSurfs or
R_DrawBspSurfsLit and compared there. Inputs vary the base technique (7 or another), the pass's hull shader, the
technique's flag 8, cameraView against the depth range, and the cached index buffer and object placement (the
identity placement, g_drawConsts + 0x40, or another).
"""
import random
import struct

import d3dctx
from syms import va
from test_rb_tess_bmodel import FAKES as BMODEL_FAKES, M, _log, _regs, _ctx, _with_context, PASS, TECH, MAT, TSET, DRAW

STORE = "iw6mp64_MSStore_ship"


def _draw_surfs(name):
    def fake(mu):
        it, ctx, info, flags = _regs(mu, 4)
        _log(name, it, _ctx(mu, ctx), info, flags & 0xFFFFFFFF)
        return 0
    return fake


FAKES = dict(BMODEL_FAKES)
FAKES.update({
    "?R_ChangeObjectScaledPlacement@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxScaledPlacement@@@Z":
        lambda mu: (_log("R_ChangeObjectScaledPlacement", *_regs(mu, 2)), 0)[1],
    "?R_DrawBspSurfs@@YAXPEIAUGfxBspSurfIter@@UGfxCmdBufContext@@PEIBUGfxDrawListInfo@@H@Z": _draw_surfs("R_DrawBspSurfs"),
    "?R_DrawBspSurfsLit@@YAXPEIAUGfxBspSurfIter@@UGfxCmdBufContext@@PEIBUGfxDrawListInfo@@H@Z":
        _draw_surfs("R_DrawBspSurfsLit"),
})


def _input(r):
    tech = r.choice([7, 7, 0, 3, 100])
    hull = r.choice([0, 0x5C0F00])
    tflags = r.choice([0, 8, 0xFFFF, r.getrandbits(16)])
    fmt = r.getrandbits(8)
    camera_view = r.choice([0, 1, r.getrandbits(32)])
    depth_range = r.choice([0, -1, 1])
    ib_same = r.random() < 0.4
    identity = va("g_drawConsts") + 0x40
    placement = r.choice([identity, identity, 0, 0x5CD000])
    src, st = va("gfxCmdBufSourceState"), va("gfxCmdBufState")
    args = struct.pack("<QQQi4x", src, st, r.choice([0, 0x5CE000, r.getrandbits(47)]), tech)
    flags = r.choice([0, 1, 2, r.getrandbits(32)])

    def setup(w):
        model = d3dctx.install(w)
        M["m"] = w.m
        ib = model.new(d3dctx.RES)
        w.write(PASS, struct.pack("<QQQ", 0, 0, hull))
        w.write(TECH, struct.pack("<QH", 0, tflags))
        w.write(MAT + 0x1D0, struct.pack("<Q", TSET))
        w.write(TSET + 0xA, bytes([fmt]))
        w.write(DRAW + 0xA8, struct.pack("<Q", ib))
        w.u64(va("g_worldDraw"), DRAW)
        w.write(src + 0x2C80, struct.pack("<I", camera_view))
        w.u64(src + 0x2C10, placement)
        w.u64(st, model.ctx)
        w.u64(st + 8, ib if ib_same else r_other)
        w.u64(st + 0x1B90, MAT)
        w.u64(st + 0x1BA0, TECH)
        w.u64(st + 0x1BA8, PASS)
        w.write(st + 0x1BB4, struct.pack("<i", depth_range))
    r_other = r.choice([0, r.getrandbits(47)])
    return {"args": [args, r.choice([0x5CC000, r.getrandbits(47)]), flags], "setup": setup}


def case(symbol, seed, n=200):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": FAKES, "inputs": [_input(r) for _ in range(n)]}


CASES = [case("?R_TessTrianglesList@@YAXPEIBUGfxDrawListArgs@@PEIAUGfxBspSurfIter@@H@Z", 0x91A00)]
