"""Differential cases for R_TessXModelSkinnedDrawSurfList (Store 140692450) and its subdivided form sub_140692CA0
(gfx_d3d/rb_tess.cpp) against the Store build.

As test_rb_tess_bmodel.py: the draw list arguments and the iterator by pointer (the iterator's advance compared), the
game's gfxCmdBufSourceState and gfxCmdBufState as the context (their writes compared: object placement, render flags,
the motion blur constant and its version, the prim state's index buffer, vertex declaration and streams), the
d3dctx model context as the device (VSSetShaderResources' view compared by content), every engine call a logged fake
(R_UpdateMaterialTime's float from XMM1; it and R_UpdateGenericMaterialData return 0 or 1 by case).

The skinned surfaces are in s_backEndData's surfsBuffer (0x30 bytes each, at 4-byte offsets that are multiples of
12), their XSurfaces, gfx entities (+0x53DF00) and skinned caches (+0x150C38 last frame's, +0x150C40 this frame's,
+0x150C69 the compute skinning flag) as the game has them; R_GetMotionblurSurfaceFromOffset hands out an int by its
offset. Inputs vary: the list's cameraView; the base technique (0 depth prepass, 7 lit, 100 velocity, another);
surface flags (0x60 both or not); gfx entities zero or not, sharing or differing in render flags (only the masked bits
for velocity, or only in generic data), material time (NaN included) and generic data, with the draw surface's bit 24 set or not; runs ended
by the iterator's end, the second word, or the first word under the material mask (or the custom mask for lit);
forceNoDepthHack; the cached placement, depth range, index buffer, streams and motion blur constant.

The subdivided form's surfaces are 0x34 bytes (placed 0x40 apart) with their subdivision cache offset at +0x30; their
XSurfaces (0x100 apart) point at subdivision levels (vertOffset random). 1401B60D0 (the level to draw) and 1401B6080 (the
attribute stride) return values from the case by argument, 1401B6D80 logs its arguments and writes random draw
arguments, which R_DrawIndexedPrimitive's log then compares.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_XMM1

import d3dctx
from syms import va
from test_rb_tess_bmodel import FAKES as BMODEL_FAKES, M, _log, _regs, _ctx, _with_context

STORE = "iw6mp64_MSStore_ship"
SURFS, ENTS, PREV_CACHE, CACHE, COMPUTE = 0x1F2700, 0x53DF00, 0x150C38, 0x150C40, 0x150C69
SCR = 0x5C0000
XSURFS, INFO, DRAWS, MBSURFS, DVARS, CACHES = SCR, SCR + 0x800, SCR + 0x1000, SCR + 0x2000, SCR + 0x3000, SCR + 0x3800
SUBDIV = SCR + 0x4000


def _material_time(mu):
    source = _regs(mu, 1)[0]
    t = struct.pack("<I", mu.reg_read(UC_X86_REG_XMM1) & 0xFFFFFFFF)
    _log("R_UpdateMaterialTime", source, t)
    return M["changed"][0]


def _generic(mu):
    source, value = _regs(mu, 2)
    _log("R_UpdateGenericMaterialData", source, value & 0xFFFFFFFF)
    return M["changed"][1]


def _mb_surf(mu):
    data, offset = _regs(mu, 2)
    _log("R_GetMotionblurSurfaceFromOffset", data, offset & 0xFFFFFFFF)
    return MBSURFS + 4 * ((offset & 0xFFFFFFFF) % 0x100)


def _plain(name, n, mask32=()):
    def fake(mu):
        args = list(_regs(mu, n))
        for i in mask32:
            args[i] &= 0xFFFFFFFF
        _log(name, *args)
        return 0
    return fake


FAKES = dict(BMODEL_FAKES)
FAKES.update({
    "?R_ChangeObjectScaledPlacement@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxScaledPlacement@@@Z":
        _plain("R_ChangeObjectScaledPlacement", 2),
    "?XSurfaceGetModelSkinnedCachedVertDeclForSurfaceFlags@@YAHI@Z":
        lambda mu: (_log("XSurfaceGetModelSkinnedCachedVertDecl", _regs(mu, 1)[0] & 0xFFFFFFFF), 
                    0x10 + (_regs(mu, 1)[0] & 0x1F))[1],
    "?R_SetObjectPrevFrameScaledPlacement@@YAXPEAUGfxCmdBufSourceState@@PEIBUGfxScaledPlacement@@@Z":
        _plain("R_SetObjectPrevFrameScaledPlacement", 2),
    "?R_GetMotionblurSurfaceFromOffset@@YAPEBXPEBUGfxBackEndData@@I@Z": _mb_surf,
    "?R_UpdateMaterialTime@@YAHPEAUGfxCmdBufSourceState@@M@Z": _material_time,
    "?R_UpdateGenericMaterialData@@YAHPEAUGfxCmdBufSourceState@@I@Z": _generic,
    "?sub_14065DB20@@YAXUGfxCmdBufContext@@@Z": _with_context("sub_14065DB20"),
    "?sub_14065D1A0@@YAXUGfxCmdBufContext@@I@Z": _with_context("sub_14065D1A0", 1),
    "?R_SetModelLightingCoordsForSource@@YAXIPEAUGfxCmdBufSourceState@@@Z":
        _plain("R_SetModelLightingCoordsForSource", 2, (0,)),
    "?R_SetModelAmbientColorForSource@@YAXQEBMPEAUGfxCmdBufSourceState@@@Z":
        _plain("R_SetModelAmbientColorForSource", 2),
    "?sub_14068FA60@@YAXUGfxCmdBufContext@@PEBUGfxModelSkinnedSurface@@@Z":
        lambda mu: (_log("sub_14068FA60", _ctx(mu, _regs(mu, 1)[0]), _regs(mu, 2)[1]), 0)[1],
    "?R_SetStreamSource@@YAXPEAUGfxCmdBufPrimState@@PEAUID3D11Buffer@@III@Z":
        lambda mu: (_log("R_SetStreamSource", *_regs(mu, 2), *[x & 0xFFFFFFFF for x in _regs(mu, 4)[2:]],
                         struct.unpack("<I", bytes(mu.mem_read(mu.reg_read(
                             __import__("unicorn").x86_const.UC_X86_REG_RSP) + 0x28, 4)))[0]), 0)[1],
})


def _lod(mu):
    surf, level = _regs(mu, 2)
    _log("sub_1401B60D0", surf, level & 0xFFFFFFFF)
    return M["lods"][(surf + (level & 0xFF)) % len(M["lods"])]


def _stride(mu):
    surf, inst = _regs(mu, 2)
    _log("sub_1401B6080", surf, inst)
    return M["strides"][surf % len(M["strides"])]


def _faces(mu):
    ctx, surf, lod, offset = _regs(mu, 4)
    out = struct.unpack("<Q", bytes(mu.mem_read(mu.reg_read(__import__("unicorn").x86_const.UC_X86_REG_RSP) + 0x28, 8)))[0]
    _log("sub_1401B6D80", _ctx(mu, ctx), surf, lod & 0xFFFFFFFF, offset & 0xFFFFFFFF)
    M["faces"] += 1
    mu.mem_write(out, struct.pack("<iii", M["faces"] * 7, M["faces"], 0))
    return 0


FAKES.update({
    "?sub_1401B60D0@@YAIPEBUXSurface@@H@Z": _lod,
    "?sub_1401B6080@@YAIPEBUXSurface@@PEBUGfxStaticModelDrawInst@@@Z": _stride,
    "?sub_1401B6D80@@YAXUGfxCmdBufContext@@PEBUXSurface@@HIPEAUGfxDrawPrimArgs@@@Z": _faces,
    "?sub_14068FDF0@@YAXPEAUGfxCmdBufState@@@Z": _plain("sub_14068FDF0", 1),
})


def _f(r):
    return r.choice([0.0, 1.0, 2.5, float("nan"), r.uniform(-100, 100)])


def _input(r, subdiv=False):
    camera_view = r.choice([0, 1, 1, r.getrandbits(32)])
    tech = r.choice([0, 7, 7, 100, 100, 3])
    n_ents = 4
    ents = [struct.pack("<IfI", r.choice([0, 1, 0x200F, 0x2001, 0xE, r.getrandbits(32)]), _f(r),
                        r.choice([0, 1, r.getrandbits(32)])) for _ in range(n_ents)]
    if r.random() < 0.5:  # entities 2 and 3 copy 1 (or differ only outside the velocity mask)
        ents[2] = ents[1]
        flags1 = struct.unpack_from("<I", ents[1])[0]
        if r.random() < 0.5:  # or only in the generic data
            ents[3] = ents[1][:8] + struct.pack("<I", r.getrandbits(32))
        else:
            ents[3] = struct.pack("<I", flags1 ^ r.choice([0, 2, 0x2000, 1])) + ents[1][4:]
    n_surfs = 6
    xsurf_flags = [r.choice([0, 0x20, 0x40, 0x60, r.getrandbits(16)]) for _ in range(4)]
    surfs = []
    for i in range(n_surfs):
        surfs.append(struct.pack("<iHHQBB2x4fHBxQI", r.choice([0, 0x40, r.getrandbits(20)]), r.randrange(n_ents),
                                 r.getrandbits(16), 0, 0, 0, *[_f(r) for _ in range(4)], r.getrandbits(16),
                                 r.getrandbits(8), XSURFS + 0x100 * r.randrange(4), r.getrandbits(32)))
    spacing = 0x40 if subdiv else 0x30
    # the run: one key, then surfaces that may change entity, object, key or second word
    p0, p1 = r.getrandbits(64) & ~0xFFFF, r.getrandbits(64)
    draws = []
    for i in range(r.randrange(1, 7)):
        q0 = (p0 & ~(1 << 24)) | (r.getrandbits(1) << 24) | (spacing // 4 * r.randrange(n_surfs))
        if i and r.random() < 0.3:
            q0 ^= 1 << r.choice([16, 20])            # reflection probe / object bits only
        if i and r.random() < 0.12:
            q0 ^= 1 << r.choice([25, 28, 30, 40])   # inside the custom mask, outside the material mask, or both
        q1 = p1 if not i or r.random() > 0.08 else p1 ^ (1 << r.randrange(64))
        draws.append(struct.pack("<QQ", q0, q1))
    n_end = r.randrange(1, len(draws) + 1)
    changed = (r.getrandbits(1), r.getrandbits(1))
    force_no_hack = r.getrandbits(1)
    depth_range = r.choice([0, -1, 1])
    render_flags = r.getrandbits(32)
    compute = r.getrandbits(1)
    scales = (_f(r), _f(r))
    mb_values = [r.choice([0, 1, 0x40, -5, r.getrandbits(31)]) for _ in range(0x100)]
    placement_same = r.random() < 0.4
    consts = r.choice([None, (0.0, 0.0, 32.0, 0.0), (1.0, 0.0, 32.0, 64.0)])
    tri_counts = [r.getrandbits(16) for _ in range(4)]
    lods = [r.randrange(4) | (r.getrandbits(1) << 8) for _ in range(5)]
    strides = [r.choice([0x8, 0xC, 0x10, 0x14, 0x1C, 0x20]) for _ in range(3)]
    vert_offsets = [r.choice([0, 1, r.getrandbits(12), r.getrandbits(32)]) for _ in range(4)]
    ib_pick = r.randrange(4)
    src, st = va("gfxCmdBufSourceState"), va("gfxCmdBufState")
    args = struct.pack("<QQQi4x", src, st, INFO, tech)

    def setup(w):
        model = d3dctx.install(w)
        M["m"], M["changed"], M["lods"], M["strides"], M["faces"] = w.m, changed, lods, strides, 0
        data = va("s_backEndData")
        ibs = [model.new(d3dctx.RES) for _ in range(3)]
        bufs = [model.new(d3dctx.RES) for _ in range(2)]
        view = model.new(d3dctx.VIEW)
        for i in range(4):
            w.write(XSURFS + 0x100 * i, struct.pack("<HHH", xsurf_flags[i], tri_counts[i], 0))
            w.u64(XSURFS + 0x100 * i + 0x38, ibs[i % 3])
            w.u64(XSURFS + 0x100 * i + 0x80, SUBDIV)
        w.write(SUBDIV, struct.pack("<Q", SUBDIV + 0x40))
        for k in range(4):
            w.write(SUBDIV + 0x40 + 0xE8 * k + 0x48, struct.pack("<I", vert_offsets[k]))
        for i, s in enumerate(surfs):
            w.write(data + SURFS + spacing * i, s if subdiv else s[:0x30])
        for i, e in enumerate(ents):
            w.write(data + ENTS + 12 * i, e)
        w.write(MBSURFS, struct.pack("<256i", *mb_values))
        w.write(CACHES, struct.pack("<QQQQQ", 0, bufs[0], 0, bufs[1], view))
        w.u64(data + PREV_CACHE, CACHES)
        w.u64(data + CACHE, CACHES)
        w.write(data + COMPUTE, bytes([compute]))
        w.write(INFO + 0x20, struct.pack("<I", camera_view))
        w.write(DRAWS, b"".join(draws))
        w.u64(DVARS, 0)
        for i, name in enumerate(("r_mbModelVelocityScalar", "r_mbViewModelVelocityScalar")):
            w.write(DVARS + 0x40 * i + 0x10, struct.pack("<f", scales[i]))
            w.u64(va(name), DVARS + 0x40 * i)
        w.u64(src + 0x2698, data)
        w.u64(src + 0x2C10, src + 0x2C38 if placement_same else 0x5CD000)
        w.write(src + 0x2C30, struct.pack("<I", render_flags))
        if consts:
            w.write(src + 0x15F0, struct.pack("<4f", *consts))
        w.u64(st, model.ctx)
        w.u64(st + 8, (ibs + [0])[ib_pick])
        w.write(st + 0x1BB4, struct.pack("<i", depth_range))
        w.write(st + 0x2304, bytes([force_no_hack]))
    return {"args": [args, struct.pack("<QQ", DRAWS, DRAWS + 0x10 * n_end)], "setup": setup}


def case(symbol, seed, subdiv, n=400):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": FAKES,
            "inputs": [_input(r, subdiv) for _ in range(n)]}


CASES = [
    case("?R_TessXModelSkinnedDrawSurfList@@YAXPEIBUGfxDrawListArgs@@PEIAUGfxDrawSurfIter@@@Z", 0x92450, False),
    case("?sub_140692CA0@@YAXPEIBUGfxDrawListArgs@@PEIAUGfxDrawSurfIter@@@Z", 0x92CA0, True),
]
