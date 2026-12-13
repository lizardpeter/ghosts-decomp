"""Differential cases for the rigid model draws (gfx_d3d/r_draw_xmodel.cpp) against the Store build, in their three
forms: the pieces' triangles (R_DrawXModelUnlitNoPrepass, R_DrawXModelUnlitNoPrepassNoGfxEnt, R_DrawXModelLitNoPrepass,
R_DrawXModelAmbientNoPrepass), the subdivision cache's faces (sub_14061C750, sub_14061CB60, sub_14061C2B0,
sub_14061CE90) and the tessellated patches (sub_14061D820, sub_14061DCE0, sub_14061D2B0, sub_14061E0D0).

The draw stream is passed by pointer and compared after the call. Its draw surface iterator, the draw surfaces, the
model surfaces in the back end's surfsBuffer, its entities and the surfaces' subdivision levels live in s_backEndData,
so every write the draws make there (the iterator's advance) is compared. The tessellated draws take the context (the
game's gfxCmdBufSourceState and gfxCmdBufState), the others gfxCmdBufState alone; its prim device is the d3dctx model
context. Map hands out a block and Unmap logs the constants written into it: the world matrix's four columns always,
and the lighting row for the draws that set it (the lit and ambient draws; the others copy it from an uninitialized
local, bug B0087, so their fifth row is not compared). Quaternions, origins and scales are random floats, unit quaternions and special values, and
g_keepXYZ is usually the real mask but sometimes random bits, so the matrix arithmetic is checked lane by lane.

Groups vary in length and in what ends them: the iterator's end, the second word, the masked first word (flipped bits
include the reflection probe and custom index, which one group mask lets vary and the other does not) and the entity
checks.
The XSurface subdivision helpers are faked: the last level and each level's primitive count come from the case, and
every call is recorded with its arguments, as are sub_140622650 (the triangle draws' stream setup),
R_DrawIndexedPrimitive and R_SetModelLightingCoords (which writes values made from its handle). The triangle draws read
the surface's triangle count and rigid vertex lists, the cache draws the last level's faces and the piece's faces in it.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RSP

import d3dctx
from syms import va

STORE = "iw6mp64_MSStore_ship"
SURFS, ENTS = 0x1F2700, 0x53DF00
LEVEL, TEXTURE = 0xE8, 0x18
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
    surf, level = _regs(mu, 2)
    M["m"].observed.append(("sub_1401B60D0", surf, level & 0xFFFFFFFF))
    return M["max_lod"][(level + surf // 0x100) % len(M["max_lod"])] | 0xABCD00  # only the low byte is used


def _prim_count(mu):
    out, surf, lod = _regs(mu, 3)
    M["m"].observed.append(("sub_1401B5F70", surf, lod))
    M["calls"] += 1
    mu.mem_write(out, struct.pack("<iii", M["counts"][(lod + M["calls"]) % len(M["counts"])], 0x1234, 0x5678))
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


def _lighting(mu):
    handle, out = _regs(mu, 2)
    handle &= 0xFFFFFFFF
    M["m"].observed.append(("R_SetModelLightingCoords", handle))
    mu.mem_write(out, struct.pack("<4f", handle * 0.25, handle + 1.5, 0.5, 1.0))
    return 0


FAKES = {
    "?sub_1401B60D0@@YAIPEBUXSurface@@H@Z": _max_lod,
    "?sub_1401B6FB0@@YAXPEAUGfxCmdBufPrimState@@PEBUXSurface@@I@Z": _rec("sub_1401B6FB0", 3),
    "?sub_1401B5F70@@YAXPEAUGfxDrawPrimArgs@@PEBUXSurface@@I@Z": _prim_count,
    "?sub_1401B6EB0@@YAXPEAUGfxCmdBufPrimState@@PEBUXSurface@@IPEBUGfxStaticModelDrawInst@@@Z": _rec("sub_1401B6EB0", 4),
    "?sub_1401B6260@@YAXUGfxCmdBufContext@@PEBUXSurface@@IEH@Z": _prepare,
    "?R_DrawIndexedPrimitive@@YAXPEAUGfxCmdBufPrimState@@PEBUGfxDrawPrimArgs@@@Z": _draw,
    "?R_SetModelLightingCoords@@YAXIPEAM@Z": _lighting,
    "?sub_140622650@@YAXPEAUGfxCmdBufPrimState@@PEBUXSurface@@@Z": _rec("sub_140622650", 2),
    "?sub_1401B7020@@YAXPEAUGfxCmdBufPrimState@@PEBUXSurface@@HPEBUGfxStaticModelDrawInst@@@Z": _rec("sub_1401B7020", 4),
}


def _float(r):
    return r.choice([r.uniform(-1, 1), r.uniform(-1e4, 1e4), 0.0, -0.0, 1.0, 0.5, float("inf"), float("nan"),
                     struct.unpack("<f", struct.pack("<I", r.getrandbits(32)))[0], 1e-40])


def _quat(r):
    if r.random() < 0.6:
        q = [r.gauss(0, 1) for _ in range(4)]
        n = sum(x * x for x in q) ** 0.5 or 1.0
        return [x / n for x in q]
    return [_float(r) for _ in range(4)]


def _input(r, form):
    data = va("s_backEndData")
    at = {"iter": data + 0x10000, "surfs": data + 0x10100, "xsurf": data + 0x11000, "subdiv": data + 0x11400,
          "levels": data + 0x11800, "lists": data + 0x12000, "probes": data + 0x12800, "draw": data + 0x12C00,
          "rigid": data + 0x12400}
    n_xsurfs, n_levels, n_probes, n_ents = 2, 4, 4, 4
    ents = []
    for i in range(n_ents):
        ents.append((r.choice([0x200F, 0x1, r.getrandbits(32)]), r.choice([0.0, 1.5, float("nan")]),
                     r.choice([0, 7])))
    if r.random() < 0.5:
        ents[2] = ents[1]  # an entity with the same material inputs as another
    # the model surfaces, packed one after another in surfsBuffer
    surfs = bytearray()
    offsets = []
    for _ in range(r.randrange(1, 6)):
        offsets.append(len(surfs) // 4)
        children = r.choice([0, 1, 1, 2, 3])
        s = bytearray(r.getrandbits(8) for _ in range(0x38 + 0x20 * children))
        struct.pack_into("<iHH", s, 0, -3 - children, r.randrange(n_ents), r.getrandbits(16))
        struct.pack_into("<4f", s, 0x14, *[_float(r) for _ in range(4)])
        s[0x26] = r.randrange(4)
        struct.pack_into("<Q", s, 0x28, at["xsurf"] + 0x100 * r.randrange(n_xsurfs))
        struct.pack_into("<f", s, 0x30, r.choice([1.0, _float(r), r.uniform(0.01, 10)]))
        struct.pack_into("<i", s, 0x34, r.getrandbits(31))
        for c in range(children):
            o = 0x38 + 0x20 * c
            struct.pack_into("<4f", s, o, *_quat(r))
            struct.pack_into("<3f", s, o + 0x10, *[_float(r) for _ in range(3)])
            struct.pack_into("<h", s, o + 0x1C, r.choice([-1, -1, 0, 1, 2, 3]))
        surfs += s
    # the draw surfaces: a group with the same key, then a few that may end it
    first = r.getrandbits(64) & ~0xFFFF
    second = r.getrandbits(64)
    draws = []
    for i, off in enumerate(offsets):
        p0, p1 = first | off, second
        if i and r.random() < 0.25:
            p0 ^= 1 << r.choice([16, 20, 24, 25, 29, 30, 40, 63])
        if i and r.random() < 0.08:
            p1 ^= 1
        draws.append(struct.pack("<QQ", p0, p1))
    end = at["iter"] + 0x100 + 0x10 * r.randrange(1, len(draws) + 1)
    max_lod = [r.randrange(0, 4) for _ in range(5)]
    counts = [r.choice([0, 0, 1, 7, r.randrange(1, 5000)]) for _ in range(5)]
    mask = (r.getrandbits(128) if r.random() < 0.2 else (1 << 96) - 1)
    flags = r.choice([0, 1, 1, 3, r.getrandbits(32)])
    cache = r.choice([0, at["probes"] + TEXTURE * r.randrange(n_probes), r.getrandbits(47)])

    stream = bytearray(r.getrandbits(8) for _ in range(0x38))
    struct.pack_into("<Q", stream, 0x00, at["iter"])
    struct.pack_into("<Q", stream, 0x10, cache)
    struct.pack_into("<I", stream, 0x18, flags)
    struct.pack_into("<Q", stream, 0x28, data)

    levels = bytearray()
    for _ in range(n_xsurfs * n_levels):
        lv = bytearray(r.getrandbits(8) for _ in range(LEVEL))
        struct.pack_into("<Q", lv, 0, at["lists"])
        struct.pack_into("<II", lv, 0x8, *[r.choice([0, 3, 40, r.getrandbits(16)]) for _ in range(2)])
        levels += lv
    rigid = b"".join(struct.pack("<HHHHQ", *[r.getrandbits(16) for _ in range(4)], 0) for _ in range(4))
    tri_counts = [r.choice([0, 1, 12, r.getrandbits(16)]) for _ in range(n_xsurfs)]
    lists = b"".join(struct.pack("<iiii", *[r.choice([0, 1, 5, 30, r.getrandbits(16)]) for _ in range(4)])
                     for _ in range(4))

    def setup(w):
        M["m"], M["max_lod"], M["counts"], M["calls"] = w.m, max_lod, counts, 0
        model = d3dctx.install(w, extra_results={(d3dctx.CTX, 15 * 8): _unmap})
        views = [model.new(d3dctx.VIEW) for _ in range(n_probes)]
        w.u64(va("dx") + 0x3360, model.new(d3dctx.RES))
        w.write(va("g_keepXYZ"), mask.to_bytes(16, "little"))
        w.write(at["iter"], struct.pack("<QQQ", at["iter"] + 0x100, end, 0))
        w.write(at["iter"] + 0x100, b"".join(draws))
        w.write(data + SURFS, bytes(surfs))
        w.write(data + ENTS, b"".join(struct.pack("<IfI", *e) for e in ents))
        for i in range(n_xsurfs):
            xs = bytearray(0x100)
            xs[7] = n_levels
            struct.pack_into("<H", xs, 4, tri_counts[i])
            struct.pack_into("<Q", xs, 0x40, at["rigid"])
            struct.pack_into("<Q", xs, 0x80, at["subdiv"] + 0x40 * i)
            w.write(at["xsurf"] + 0x100 * i, bytes(xs))
            w.write(at["subdiv"] + 0x40 * i, struct.pack("<Q", at["levels"] + LEVEL * n_levels * i))
        w.write(at["levels"], bytes(levels))
        w.write(at["lists"], lists)
        w.write(at["rigid"], rigid)
        w.write(at["probes"], b"".join(struct.pack("<QQQ", 0, views[i], 0) for i in range(n_probes)))
        draw = bytearray(0xB0)
        struct.pack_into("<Q", draw, 0x18, at["probes"])
        w.write(at["draw"], bytes(draw))
        w.u64(va("g_worldDraw"), at["draw"])
        state = va("gfxCmdBufState")
        w.u64(state, model.ctx)
        w.u64(state + 0xEE0, r_junk[0])
        w.u64(state + 0xEE8, r_junk[1])
    r_junk = [r.choice([0, r.getrandbits(47)]) for _ in range(2)]
    if form == "tess":
        second = struct.pack("<QQ", va("gfxCmdBufSourceState"), va("gfxCmdBufState"))  # the context, by value
    else:
        second = va("gfxCmdBufState")
    return {"args": [bytes(stream), second], "setup": setup}


def _unmap(call):
    """Unmap logging the bytes the draw writes from known values (all five rows, or the matrix alone) and the 16
    after them, which it must leave alone"""
    block = call.model.mapped.pop(call.arg(0), None)
    n = 0x50 if M["lighting"] else 0x40
    M["m"].observed.append(("ctx", "Unmap.data", bytes(call.mu.mem_read(block, n)) if block else None,
                            bytes(call.mu.mem_read(block + 0x50, 0x10)) if block else None))


def case(symbol, seed, form, lighting, n=200):
    r = random.Random(seed)
    inputs = [_input(r, form) for _ in range(n)]
    for inp in inputs:
        inner = inp["setup"]

        def setup(w, inner=inner):
            M["lighting"] = lighting
            inner(w)
        inp["setup"] = setup
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": FAKES, "inputs": inputs}


TESS = "@@YAXPEAUGfxXModelDrawStream@@UGfxCmdBufContext@@@Z"
CACHE = "@@YAXPEAUGfxXModelDrawStream@@PEAUGfxCmdBufState@@@Z"
NAMED = "@@YAXPEIAUGfxXModelDrawStream@@PEIAUGfxCmdBufState@@@Z"
CASES = [
    case("?R_DrawXModelUnlitNoPrepass" + NAMED, 0x1E70, "tris", lighting=False),
    case("?R_DrawXModelUnlitNoPrepassNoGfxEnt" + NAMED, 0x2250, "tris", lighting=False),
    case("?R_DrawXModelLitNoPrepass" + NAMED, 0x07A0, "tris", lighting=True),
    case("?R_DrawXModelAmbientNoPrepass" + NAMED, 0x03E0, "tris", lighting=True),
    case("?sub_14061C750" + CACHE, 0xC750, "faces", lighting=False),
    case("?sub_14061CB60" + CACHE, 0xCB60, "faces", lighting=False),
    case("?sub_14061C2B0" + CACHE, 0xC2B0, "faces", lighting=True),
    case("?sub_14061CE90" + CACHE, 0xCE90, "faces", lighting=True),
    case("?sub_14061D820" + TESS, 0xD820, "tess", lighting=False),
    case("?sub_14061DCE0" + TESS, 0xDCE0, "tess", lighting=False),
    case("?sub_14061D2B0" + TESS, 0xD2B0, "tess", lighting=True),
    case("?sub_14061E0D0" + TESS, 0xE0D0, "tess", lighting=True),
]
