"""Differential cases for the subdivided static model draws (gfx_d3d/r_draw_staticmodel.cpp) against the Store build:
sub_14061A050 and the kinds it calls, sub_1406185F0, sub_140618870, sub_140618AF0 and sub_140618D70.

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


FAKES = {
    "?sub_1401B60D0@@YAIPEBUXSurface@@H@Z": _max_lod,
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
        w.u64(va("unk_14A37D5B8") + 8, at["tables"])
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


SIG = "@@YAXPEAUGfxStaticModelDrawStream@@UGfxCmdBufContext@@@Z"
CASES = [
    case("?sub_14061A050" + SIG, 0xA050, n=250),
    case("?sub_1406185F0" + SIG, 0x85F0, kind=1),
    case("?sub_140618870" + SIG, 0x8870, kind=3),
    case("?sub_140618AF0" + SIG, 0x8AF0, kind=4),
    case("?sub_140618D70" + SIG, 0x8D70, kind=5),
]
