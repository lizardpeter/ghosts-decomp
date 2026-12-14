"""Differential cases for the static model draws (gfx_d3d/r_draw_staticmodel.cpp) against the Store build: the
subdivided ones, sub_14061A050 and the kinds it calls, sub_1406185F0, sub_140618870, sub_140618AF0 and sub_140618D70,
their subdivision-cache forms sub_140619AC0 and sub_140617F40 (the same inputs; sub_1401B7020 and sub_1401B6050
faked and recorded), and the instanced arrays R_DrawStaticModelArray_Instanced<1>, <2> and <3> (their own notes are further down).

The stream is passed by pointer and compared after the call; the context is the game's gfxCmdBufSourceState and
gfxCmdBufState, whose prim device is the d3dctx model context (PSSetShaderResources and the VS, HS and DS constant
buffers are logged with what they bind). rgp.world's static model draw instances, g_worldDraw's reflection probe and
lightmap textures and the static models' constant buffer tables are built in scratch memory; the stream's models,
levels, sampler flags and cached textures vary. The XSurface subdivision helpers are faked: the last level and each
level's primitive count come from the case, and every call is recorded with its arguments, as are R_SetPrimType and
R_DrawIndexedPrimitive.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RSP

import d3dctx
from syms import va

STORE = "iw6mp64_MSStore_ship"
INST, TEXTURE = 0xB0, 0x18
STREAM_SIZE = 0x68
M = {}


def _arg5(mu):
    return struct.unpack("<Q", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RSP) + 0x28, 8)))[0]


def _regs(mu, n):
    return tuple(mu.reg_read(r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9)[:n])


def _rec(name, n):
    def fake(mu):
        M["m"].observed.append((name,) + _regs(mu, n))
        return 0
    return fake


def _max_lod(mu):
    level = mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF
    M["m"].observed.append(("sub_1401B60D0", mu.reg_read(UC_X86_REG_RCX), level))
    return M["max_lod"][level % len(M["max_lod"])] | 0xABCD00  # only the low byte is used


def _prim_count(mu):
    out, surf, lod = _regs(mu, 3)
    M["m"].observed.append(("sub_1401B5F70", surf, lod))
    mu.mem_write(out, struct.pack("<iii", M["counts"][lod % len(M["counts"])], 0, 0))
    return 0


def _prepare(mu):
    context = struct.unpack("<QQ", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RCX), 16)))
    _, surf, lod, max_lod = _regs(mu, 4)
    M["m"].observed.append(("sub_1401B6260", context, surf, lod, max_lod & 0xFF, _arg5(mu) & 0xFFFFFFFF))
    return 0


def _draw(mu):
    prim, args = _regs(mu, 2)
    M["m"].observed.append(("R_DrawIndexedPrimitive", prim, bytes(mu.mem_read(args, 12))))
    return 0


def _face_count(mu):
    out, surf, lod = _regs(mu, 3)
    M["m"].observed.append(("sub_1401B6050", surf, lod & 0xFFFFFFFF))
    mu.mem_write(out, struct.pack("<iii", M["counts"][(lod + 1) % len(M["counts"])], 0, 0))
    return 0


FAKES = {
    "?sub_1401B60D0@@YAIPEBUXSurface@@H@Z": _max_lod,
    "?sub_1401B7020@@YAXPEAUGfxCmdBufPrimState@@PEBUXSurface@@HPEBUGfxStaticModelDrawInst@@@Z": _rec("sub_1401B7020", 4),
    "?sub_1401B6050@@YAXPEAUGfxDrawPrimArgs@@PEBUXSurface@@H@Z": _face_count,
    "?sub_1401B6FB0@@YAXPEAUGfxCmdBufPrimState@@PEBUXSurface@@I@Z": _rec("sub_1401B6FB0", 3),
    "?sub_1401B5F70@@YAXPEAUGfxDrawPrimArgs@@PEBUXSurface@@I@Z": _prim_count,
    "?sub_1401B6EB0@@YAXPEAUGfxCmdBufPrimState@@PEBUXSurface@@IPEBUGfxStaticModelDrawInst@@@Z": _rec("sub_1401B6EB0", 4),
    "?sub_1401B6260@@YAXUGfxCmdBufContext@@PEBUXSurface@@IEH@Z": _prepare,
    "?R_SetPrimType@@YAXPEAUGfxCmdBufPrimState@@I@Z": _rec("R_SetPrimType", 2),
    "?R_DrawIndexedPrimitive@@YAXPEAUGfxCmdBufPrimState@@PEBUGfxDrawPrimArgs@@@Z": _draw,
}


def _input(r, kind=None):
    # every structure the stream reaches is placed in the image's own memory (s_backEndData), at fixed offsets
    base = va("s_backEndData") + 0x10000
    at = {"lists": base, "insts": base + 0x1000, "probes": base + 0x2000, "primary": base + 0x2400,
          "secondary": base + 0x2800, "draw": base + 0x2C00, "world": base + 0x3000, "tables": base + 0x4000,
          "cb0": base + 0x4200, "cb1": base + 0x4400}
    n_models, n_probes, n_lightmaps = r.randrange(1, 12), r.randrange(1, 4), r.randrange(1, 4)
    count = r.choice([0, 1, 2, r.randrange(1, n_models + 1)])
    smodels = [r.randrange(n_models) for _ in range(count)]
    levels = [r.randrange(0, 4) for _ in range(count)]
    insts = bytearray(r.getrandbits(8) for _ in range(INST * n_models))
    for i in range(n_models):
        insts[INST * i + 0xA6] = r.randrange(n_probes)
        struct.pack_into("<I", insts, INST * i + 0x98, r.randrange(n_lightmaps))
    max_lod = [r.randrange(0, 4) for _ in range(5)]
    counts = [r.choice([0, 0, 1, 7, r.randrange(1, 5000)]) for _ in range(4)]
    flags = r.choice([0, 1, 2, 3, 4, 5, 6, 7, r.getrandbits(32)])
    kind = kind if kind is not None else r.choice([1, 2, 3, 4, 5, 0, 6])
    junk = [r.getrandbits(47) for _ in range(3)]
    tables = (at["probes"], at["primary"], at["secondary"])
    caches = [r.choice([0, t, t + TEXTURE, junk[2]]) for t in tables]  # none, a texture, another, junk

    stream = bytearray(r.getrandbits(8) for _ in range(STREAM_SIZE))
    struct.pack_into("<I", stream, 0x08, kind)
    struct.pack_into("<QQQ", stream, 0x20, *caches)
    struct.pack_into("<I", stream, 0x38, flags)
    struct.pack_into("<Q", stream, 0x40, 0x5C0000 + 0x40 * r.randrange(16))  # the surface: only passed on
    struct.pack_into("<I", stream, 0x48, count)
    struct.pack_into("<Q", stream, 0x50, at["lists"])
    struct.pack_into("<Q", stream, 0x58, at["lists"] + 0x100)
    struct.pack_into("<i", stream, 0x60, r.getrandbits(31))

    def setup(w):
        M["m"], M["max_lod"], M["counts"] = w.m, max_lod, counts
        model = d3dctx.install(w)
        views = [model.new(d3dctx.VIEW) for _ in range(n_probes + 2 * n_lightmaps)]
        buffers = [model.new(d3dctx.RES) for _ in range(2 * n_models)]
        w.write(at["lists"], struct.pack(f"<{count}H", *smodels))
        w.write(at["lists"] + 0x100, bytes(levels))
        w.write(at["insts"], bytes(insts))
        first = 0
        for table, n in zip(tables, (n_probes, n_lightmaps, n_lightmaps)):
            w.write(table, b"".join(struct.pack("<QQQ", 0, views[first + i], 0) for i in range(n)))
            first += n
        draw = bytearray(0xB0)
        struct.pack_into("<Q", draw, 0x18, at["probes"])
        struct.pack_into("<Q", draw, 0x48, at["primary"])
        struct.pack_into("<Q", draw, 0x50, at["secondary"])
        w.write(at["draw"], bytes(draw))
        w.u64(va("g_worldDraw"), at["draw"])
        w.u64(at["world"] + 0x978, at["insts"])
        w.u64(va("unk_14A34B558"), at["world"])
        w.write(at["cb0"], struct.pack(f"<{n_models}Q", *buffers[:n_models]))
        w.write(at["cb1"], struct.pack(f"<{n_models}Q", *buffers[n_models:]))
        w.u64(at["tables"] + 0x100, at["cb0"])
        w.u64(at["tables"] + 0x108, at["cb1"])
        w.u64(va("g_worldDpvs"), at["tables"])
        state = va("gfxCmdBufState")
        w.u64(state, model.ctx)
        w.u64(state + 0xEE0, junk[0])
        w.u64(state + 0xEE8, junk[1])
    context = struct.pack("<QQ", va("gfxCmdBufSourceState"), va("gfxCmdBufState"))
    return {"args": [bytes(stream), context], "setup": setup}


def case(symbol, seed, kind=None, n=150):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": FAKES,
            "inputs": [_input(r, kind) for _ in range(n)]}


SIG = "@@YAXPEAUGfxStaticModelSubdivDrawStream@@UGfxCmdBufContext@@@Z"
CASES = [
    case("?sub_14061A050" + SIG, 0xA050, n=250),
    case("?sub_1406185F0" + SIG, 0x85F0, kind=1),
    case("?sub_140618870" + SIG, 0x8870, kind=3),
    case("?sub_140618AF0" + SIG, 0x8AF0, kind=4),
    case("?sub_140618D70" + SIG, 0x8D70, kind=5),
    case("?sub_140619AC0" + SIG, 0x9AC0, n=300),
    case("?sub_140617F40" + SIG, 0x7F40, kind=5),
]


# ---- R_DrawStaticModelArray_Instanced<1..3> ----------------------------------------------------------------------
#
# The stream (PS4 layout) is passed by pointer and compared after the call, the prim state is gfxCmdBufState's. The
# listed models' draw instances (random placements: unit axes, random floats and special values, scales) live in
# s_backEndData; g_keepXYZ is usually the real mask but sometimes random bits. Map of either constant buffer hands out
# a zeroed block and Unmap logs it, so every matrix column and lighting row written is compared; PSSetShaderResources,
# IASetIndexBuffer and DrawIndexedInstanced are logged with their arguments. R_SetModelLightingCoords is faked and
# writes values made from the handle.


def _lighting(mu):
    handle, out = _regs(mu, 2)
    handle &= 0xFFFFFFFF
    M["m"].observed.append(("R_SetModelLightingCoords", handle))
    mu.mem_write(out, struct.pack("<4f", handle * 0.25, handle + 1.5, 0.5, 1.0))
    return 0


INSTANCED_FAKES = {"?R_SetModelLightingCoords@@YAXIPEAM@Z": _lighting}


def _float(r):
    return r.choice([r.uniform(-1, 1), r.uniform(-1e4, 1e4), 0.0, -0.0, 1.0, float("inf"), float("nan"),
                     struct.unpack("<f", struct.pack("<I", r.getrandbits(32)))[0], 1e-40])


def _instanced_input(r):
    base = va("s_backEndData") + 0x10000
    at = {"lists": base, "insts": base + 0x1000, "probes": base + 0x3000, "draw": base + 0x3400,
          "world": base + 0x3800, "surf": base + 0x3C00}
    n_models, n_probes = r.randrange(1, 24), r.randrange(1, 4)
    count = r.choice([0, 1, 2, r.randrange(1, 21)])
    smodels = [r.randrange(n_models) for _ in range(count)]
    insts = bytearray(r.getrandbits(8) for _ in range(INST * n_models))
    for i in range(n_models):
        floats = [_float(r) for _ in range(13)] if r.random() < 0.3 else \
            [_float(r) for _ in range(3)] + [r.uniform(-1, 1) for _ in range(9)] + [r.choice([1.0, r.uniform(0.1, 4)])]
        struct.pack_into("<13f", insts, INST * i, *floats)
        insts[INST * i + 0xA6] = r.randrange(n_probes) if r.random() < 0.8 else 0
    mask = r.getrandbits(128) if r.random() < 0.2 else (1 << 96) - 1
    flags = r.choice([0, 1, 1, 3, r.getrandbits(32)])
    junk = r.getrandbits(47)
    cache = r.choice([0, at["probes"], at["probes"] + TEXTURE, junk])
    tri_count = r.choice([0, 1, 100, r.getrandbits(16)])
    stream = bytearray(r.getrandbits(8) for _ in range(STREAM_SIZE))
    struct.pack_into("<Q", stream, 0x28, cache)
    struct.pack_into("<I", stream, 0x40, flags)
    struct.pack_into("<Q", stream, 0x48, at["surf"])
    struct.pack_into("<I", stream, 0x50, count)
    struct.pack_into("<Q", stream, 0x58, at["lists"])
    old_ib = r.choice([0, None, junk])

    def setup(w):
        M["m"] = w.m
        model = d3dctx.install(w)
        views = [model.new(d3dctx.VIEW) for _ in range(n_probes)]
        ib = model.new(d3dctx.RES)
        w.u64(va("dx") + 0x48, model.new(d3dctx.RES))
        w.u64(va("dx") + 0x50, model.new(d3dctx.RES))
        w.write(va("g_keepXYZ"), mask.to_bytes(16, "little"))
        w.write(at["lists"], struct.pack(f"<{count}H", *smodels))
        w.write(at["insts"], bytes(insts))
        w.write(at["probes"], b"".join(struct.pack("<QQQ", 0, views[i], 0) for i in range(n_probes)))
        draw = bytearray(0xB0)
        struct.pack_into("<Q", draw, 0x18, at["probes"])
        w.write(at["draw"], bytes(draw))
        w.u64(va("g_worldDraw"), at["draw"])
        w.u64(at["world"] + 0x978, at["insts"])
        w.u64(va("unk_14A34B558"), at["world"])
        surf = bytearray(0xC0)
        struct.pack_into("<H", surf, 4, tri_count)
        struct.pack_into("<Q", surf, 0x38, ib)
        w.write(at["surf"], bytes(surf))
        state = va("gfxCmdBufState")
        w.u64(state, model.ctx)
        w.u64(state + 8, ib if old_ib is None else old_ib)
    return {"args": [bytes(stream), va("gfxCmdBufState")], "setup": setup}


def instanced_case(n, seed, count=200):
    r = random.Random(seed)
    sym = f"??$R_DrawStaticModelArray_Instanced@$0{n - 1}@@YAXPEIAUGfxStaticModelDrawStream@@PEIAUGfxCmdBufPrimState@@@Z"
    return {"symbol": sym, "build": STORE, "ret": "void", "fakes": INSTANCED_FAKES,
            "inputs": [_instanced_input(r) for _ in range(count)]}


CASES += [instanced_case(1, 0x75F0), instanced_case(2, 0x78B0), instanced_case(3, 0x7D10)]


# ---- GfxSModelArrayCallback_NoPrepass::Callback and the arrays it draws ---------------------------------------------
#
# The stream (PS4 layout) is passed by pointer and compared after the call, the prim state is gfxCmdBufState's (its
# index buffer and vertex streams seeded at random, so R_SetStreamSource's and the draws' own stream changes are
# compared). The surface, the listed models' draw instances (reactive motion flag, reflection probe, lightmap and
# vertex lighting buffer), the back end's reactive motion buffers and indices, and g_worldDpvs's constant buffer tables
# live in s_backEndData. Every bind and draw is logged; XSurfaceGetVert0Size runs as the original.

NP_SURF = 0xD0


def _noprepass_input(r, kind):
    data = va("s_backEndData")
    base = data + 0x10000
    at = {"lists": base, "insts": base + 0x1000, "probes": base + 0x2000, "primary": base + 0x2400,
          "secondary": base + 0x2800, "draw": base + 0x2C00, "world": base + 0x3000, "tables": base + 0x4000,
          "cb0": base + 0x4200, "cb1": base + 0x4400, "surf": base + 0x4800, "rmcbs": base + 0x5000}
    n_models, n_probes, n_lightmaps, n_rm = r.randrange(1, 12), r.randrange(1, 4), r.randrange(1, 4), 4
    count = r.choice([0, 1, 2, r.randrange(1, n_models + 1)])
    smodels = [r.randrange(n_models) for _ in range(count)]
    insts = bytearray(r.getrandbits(8) for _ in range(INST * n_models))
    for i in range(n_models):
        insts[INST * i + 0xA6] = r.randrange(n_probes)
        struct.pack_into("<I", insts, INST * i + 0x98, r.randrange(n_lightmaps))
        struct.pack_into("<H", insts, INST * i + 0xA0, r.getrandbits(16) | (0x400 if r.random() < 0.5 else 0))
    rm_indices = [r.randrange(n_rm) for _ in range(n_models)]
    flags = r.choice([0, 1, 2, 3, 4, 5, 6, 7, r.getrandbits(32)])
    kind = kind if kind is not None else r.choice([1, 2, 3, 4, 5, 0, 6])
    junk = r.getrandbits(47)
    tables = (at["probes"], at["primary"], at["secondary"])
    caches = [r.choice([0, t, t + TEXTURE, junk]) for t in tables]
    surf = bytearray(r.getrandbits(8) for _ in range(NP_SURF))
    struct.pack_into("<HHH", surf, 0, r.getrandbits(16), r.getrandbits(16), r.choice([0, 1, 300, r.getrandbits(16)]))
    struct.pack_into("<I", surf, 0xC0, r.getrandbits(20))
    old = [r.choice([0, None, junk]) for _ in range(2)]
    stream_state = [r.choice([0, r.getrandbits(32)]) for _ in range(9)]

    stream = bytearray(r.getrandbits(8) for _ in range(STREAM_SIZE))
    struct.pack_into("<I", stream, 0x08, kind)
    struct.pack_into("<QQQ", stream, 0x28, *caches)
    struct.pack_into("<I", stream, 0x40, flags)
    struct.pack_into("<Q", stream, 0x48, at["surf"])
    struct.pack_into("<I", stream, 0x50, count)
    struct.pack_into("<Q", stream, 0x58, at["lists"])
    struct.pack_into("<Q", stream, 0x60, data)

    def setup(w):
        M["m"] = w.m
        model = d3dctx.install(w)
        views = [model.new(d3dctx.VIEW) for _ in range(n_probes + 2 * n_lightmaps)]
        buffers = [model.new(d3dctx.RES) for _ in range(2 * n_models)]
        rm = [model.new(d3dctx.RES) for _ in range(n_rm)]
        vbs = [model.new(d3dctx.RES) for _ in range(n_models + 3)]
        s = bytearray(surf)
        struct.pack_into("<Q", s, 0x28, vbs[-1])
        struct.pack_into("<Q", s, 0x38, vbs[-2])
        struct.pack_into("<Q", s, 0x70, vbs[-3])
        w.write(at["surf"], bytes(s))
        ins = bytearray(insts)
        for i in range(n_models):
            struct.pack_into("<Q", ins, INST * i + 0x58, vbs[i])
        w.write(at["insts"], bytes(ins))
        w.write(at["lists"], struct.pack(f"<{count}H", *smodels))
        first = 0
        for table, n in zip(tables, (n_probes, n_lightmaps, n_lightmaps)):
            w.write(table, b"".join(struct.pack("<QQQ", 0, views[first + i], 0) for i in range(n)))
            first += n
        draw = bytearray(0xB0)
        struct.pack_into("<Q", draw, 0x18, at["probes"])
        struct.pack_into("<Q", draw, 0x48, at["primary"])
        struct.pack_into("<Q", draw, 0x50, at["secondary"])
        w.write(at["draw"], bytes(draw))
        w.u64(va("g_worldDraw"), at["draw"])
        w.u64(at["world"] + 0x978, at["insts"])
        w.u64(va("unk_14A34B558"), at["world"])
        w.write(at["cb0"], struct.pack(f"<{n_models}Q", *buffers[:n_models]))
        w.write(at["cb1"], struct.pack(f"<{n_models}Q", *buffers[n_models:]))
        w.u64(at["tables"] + 0x100, at["cb0"])
        w.u64(at["tables"] + 0x108, at["cb1"])
        w.u64(va("g_worldDpvs"), at["tables"])
        w.u64(data + 0x150C80, at["rmcbs"] - 0xD9000)
        w.write(at["rmcbs"], struct.pack(f"<{n_rm}Q", *rm))
        w.write(data + 0x51DB00, struct.pack(f"<{n_models}H", *rm_indices))
        state = va("gfxCmdBufState")
        w.u64(state, model.ctx)
        w.u64(state + 8, vbs[-2] if old[0] is None else old[0])
        w.write(state + 0x18, struct.pack("<3I", *stream_state[:3]))
        w.write(state + 0x28, struct.pack("<3Q", vbs[-1] if old[1] is None else old[1], 0, stream_state[3]))
        w.write(state + 0x40, struct.pack("<3I", *stream_state[6:9]))
        w.u64(state + 0xEE0, junk)
    return {"args": [bytes(stream), va("gfxCmdBufState")], "setup": setup}


def noprepass_case(symbol, seed, kind=None, n=200):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": {},
            "inputs": [_noprepass_input(r, kind) for _ in range(n)]}


NP = "@@YAXPEIAUGfxStaticModelDrawStream@@PEIAUGfxCmdBufPrimState@@@Z"
CASES += [
    noprepass_case("?Callback@GfxSModelArrayCallback_NoPrepass@@SAXPEIAUGfxStaticModelDrawStream@@PEIAUGfxCmdBufPrimState@@@Z",
                   0x9690, n=400),
    noprepass_case("?R_DrawStaticModelArray_VertexLitNoPrepass" + NP, 0xA5D0, kind=4),
    noprepass_case("?R_DrawStaticModelArray_ModelLmapNoPrepass" + NP, 0xA320, kind=5),
]
