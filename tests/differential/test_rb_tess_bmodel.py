"""Differential cases for R_TessBModel (Store 140690180, gfx_d3d/rb_tess.cpp) against the Store build.

The draw list arguments and the draw surface iterator are passed by pointer and compared after the call. The context
is the game's gfxCmdBufSourceState and gfxCmdBufState, the back end data s_backEndData (its surfsBuffer holds the
BModelSurfaces), so every write there (the object placement, the motion blur constant and its version, the prim
state's index buffer and vertex declaration) is compared. The state's device is the d3dctx model context. The pass,
technique and material it reads, the placements, surfaces and world draw / dpvs / world bounds live in scratch
memory. Every engine function it calls is a logged fake with its arguments (contexts by content, the draw arguments
by content, R_GetSubdomainLevelBModel's matrices by address and its float); R_GetPrevFrameWorldMatrix hands out a
block of the first argument's buffer, so last frame's world matrix it writes there is compared lane by lane (random
quaternions and origins, special values, g_keepXYZ the real mask or random bits). R_GetSubdomainLevelBModel returns 0
or a level from the case.

Inputs: base technique 7 (lightmap and probe per object), 100 (velocity) or another; a pass with or without a hull
shader; the technique's flag 8 (the material's world vertex format) on or off; cameraView zero or not against the
state's depth range; runs of draw surfaces that the iterator's end, the second word or the masked first word end,
with objects (bits 16 and up) that repeat or change; cached index buffer and placement equal or not.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RSP, \
    UC_X86_REG_XMM0

import d3dctx
from harness import HEAP
from syms import va

STORE = "iw6mp64_MSStore_ship"
SURFS = 0x1F2700
SCR = 0x5C0000  # scratch: pass, technique, material, technique set, placements, surfaces, world draw/dpvs/world
PASS, TECH, MAT, TSET, DRAW, DPVS, WORLD, BOUNDS, PLACES, GSURFS, DVAR = (
    SCR, SCR + 0x100, SCR + 0x200, SCR + 0x400, SCR + 0x500, SCR + 0x600, SCR + 0x700, SCR + 0x1000, SCR + 0x2000,
    SCR + 0x3000, SCR + 0x3800)
OUT_MATRIX = 0x40  # in the first argument's buffer: where R_GetPrevFrameWorldMatrix points
M = {}


def _regs(mu, n):
    return tuple(mu.reg_read(r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9)[:n])


def _stack(mu, i):
    return struct.unpack("<Q", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RSP) + 0x28 + 8 * i, 8)))[0]


def _ctx(mu, a):
    return struct.unpack("<QQ", bytes(mu.mem_read(a, 16)))


def _log(*entry):
    M["m"].observed.append(entry)


def _plain(name, n, mask32=()):
    def fake(mu):
        args = list(_regs(mu, n))
        for i in mask32:
            args[i] &= 0xFFFFFFFF
        _log(name, *args)
        return 0
    return fake


def _with_context(name, extra=0):
    def fake(mu):
        regs = _regs(mu, 1 + extra)
        _log(name, _ctx(mu, regs[0]), *[x & 0xFFFFFFFF for x in regs[1:]])
        return 0
    return fake


def _prev_matrix(mu):
    _log("R_GetPrevFrameWorldMatrix", _regs(mu, 1)[0])
    return HEAP + OUT_MATRIX


def _active_matrix(mu):
    _log("R_GetActiveWorldMatrix", _regs(mu, 1)[0])
    return 0x5CF000


def _level(mu):
    regs = _regs(mu, 4)
    edge = struct.unpack("<f", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RSP) + 0x30, 4)))[0]
    _log("R_GetSubdomainLevelBModel", *regs, _stack(mu, 0), struct.pack("<f", edge))
    M["calls"] += 1
    return M["levels"][M["calls"] % len(M["levels"])]


def _instances(mu):
    level = _regs(mu, 1)[0] & 0xFFFFFFFF
    _log("R_GetSubdomainInstanceCount", level)
    return level * 3 + 1


def _draw(name, n):
    def fake(mu):
        regs = _regs(mu, n)
        _log(name, regs[0], bytes(mu.mem_read(regs[1], 12)), *[x & 0xFFFFFFFF for x in regs[2:]])
        return 0
    return fake


FAKES = {
    "?R_ChangeDepthHackNearClip@@YAXPEAUGfxCmdBufSourceState@@I@Z": _plain("R_ChangeDepthHackNearClip", 2, (1,)),
    "?R_SetPrimType@@YAXPEAUGfxCmdBufPrimState@@I@Z": _plain("R_SetPrimType", 2, (1,)),
    "?sub_14065DA20@@YAXUGfxCmdBufContext@@@Z": _with_context("sub_14065DA20"),
    "?R_UpdateVertexDecl@@YAXPEAUGfxCmdBufState@@@Z": _plain("R_UpdateVertexDecl", 1),
    "?R_ChangeDepthRange@@YAXPEAUGfxCmdBufState@@W4GfxDepthRangeType@@@Z": _plain("R_ChangeDepthRange", 2, (1,)),
    "?R_SetupPassPerObjectArgs@@YAXUGfxCmdBufContext@@@Z": _with_context("R_SetupPassPerObjectArgs"),
    "?R_SetupPassPerPrimArgs@@YAXUGfxCmdBufContext@@@Z": _with_context("R_SetupPassPerPrimArgs"),
    "?R_SetLightmap@@YAXUGfxCmdBufContext@@I@Z": _with_context("R_SetLightmap", 1),
    "?R_SetReflectionProbe@@YAXUGfxCmdBufContext@@I@Z": _with_context("R_SetReflectionProbe", 1),
    "?R_ChangeObjectPlacementRemote@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxPlacement@@@Z":
        _plain("R_ChangeObjectPlacementRemote", 2),
    "?R_GetPrevFrameWorldMatrix@@YAPEAUGfxMatrix@@PEAUGfxCmdBufSourceState@@@Z": _prev_matrix,
    "?R_GetActiveWorldMatrix@@YAPEAUGfxMatrix@@PEAUGfxCmdBufSourceState@@@Z": _active_matrix,
    "?R_GetSubdomainLevelBModel@@YAIQEBUGfxMatrix@@00QEBMPEBUBounds@@M@Z": _level,
    "?R_GetSubdomainInstanceCount@@YAII@Z": _instances,
    "?R_SetStreamsForBspSurface@@YAXPEAUGfxCmdBufPrimState@@PEIBUsrfTriangles_t@@@Z":
        _plain("R_SetStreamsForBspSurface", 2),
    "?R_DrawIndexedPrimitive@@YAXPEAUGfxCmdBufPrimState@@PEBUGfxDrawPrimArgs@@@Z": _draw("R_DrawIndexedPrimitive", 2),
    "?R_DrawInstancedIndexedPrimitive@@YAXPEAUGfxCmdBufPrimState@@PEBUGfxDrawPrimArgs@@I@Z":
        _draw("R_DrawInstancedIndexedPrimitive", 3),
}


def _float(r):
    return r.choice([r.uniform(-1, 1), r.uniform(-1e4, 1e4), 0.0, -0.0, 1.0, float("inf"), float("nan"),
                     struct.unpack("<f", struct.pack("<I", r.getrandbits(32)))[0], 1e-40])


def _quat(r):
    if r.random() < 0.6:
        q = [r.gauss(0, 1) for _ in range(4)]
        n = sum(x * x for x in q) ** 0.5 or 1.0
        return [x / n for x in q]
    return [_float(r) for _ in range(4)]


def _input(r):
    tech = r.choice([7, 7, 100, 100, 0, 3])
    n_places, n_gsurfs = 4, 6
    # BModelSurfaces in surfsBuffer, at 4-byte offsets that are multiples of 6 (0x18 bytes)
    n_bsurfs = r.randrange(1, 6)
    bsurfs = b"".join(struct.pack("<QQQ", PLACES + 0x20 * r.randrange(n_places), GSURFS + 0x28 * r.randrange(n_gsurfs),
                                  PLACES + 0x20 * r.randrange(n_places)) for _ in range(n_bsurfs))
    places = b"".join(struct.pack("<4f3f4x", *_quat(r), *[_float(r) for _ in range(3)]) for _ in range(n_places))
    gsurfs = b"".join(struct.pack("<IIfHHIQQ", r.getrandbits(32), r.getrandbits(32), _float(r), r.getrandbits(16),
                                  r.choice([0, 1, 50, r.getrandbits(16)]), r.getrandbits(32), 0, 0)
                      for _ in range(n_gsurfs))
    # the draw surfaces: a run with one key, objects (bits 16..) repeating or not, then ones that may end it
    p0, p1 = r.getrandbits(64) & ~0xFFFF, r.getrandbits(64)
    draws = []
    for i in range(r.randrange(1, 7)):
        if i and r.random() < 0.4:
            p0 ^= 1 << r.choice([16, 20, 25, 28, 40])   # another object, same key
        q0 = p0 | 6 * r.randrange(n_bsurfs)
        q1 = p1
        if i and r.random() < 0.12:
            q0 ^= 1 << r.choice([24, 30, 50, 63])      # the key changes
        if i and r.random() < 0.08:
            q1 ^= 1 << r.randrange(64)
        draws.append(struct.pack("<QQ", q0, q1))
    n_end = r.randrange(1, len(draws) + 1)
    hull = r.choice([0, 0x5C0F00])
    tflags = r.choice([0, 8, 0xFFFF, r.getrandbits(16)])
    fmt = r.getrandbits(8)
    camera_view = r.choice([0, 1, r.getrandbits(32)])
    depth_range = r.choice([0, -1, 1])
    levels = [r.choice([0, 0, 1, 2, 5]) for _ in range(5)]
    mask = r.getrandbits(128) if r.random() < 0.2 else (1 << 96) - 1
    scale = r.choice([0.0, 1.0, _float(r)])
    consts = r.choice([(scale, 0.0, 0.0, 0.0), (scale, 0.0, 0.0, 1.0), (scale, 1.0, 0.0, 0.0), (scale, 0.0, 2.0, 0.0),
                       (_float(r), 0.0, 0.0, 0.0)])
    version = r.getrandbits(16)
    ib_same = r.random() < 0.3
    placement_same = r.random() < 0.3

    args = bytearray(0x100)  # GfxDrawListArgs at +0, the matrix block at +0x40, the iterator at +0x80
    src, st = va("gfxCmdBufSourceState"), va("gfxCmdBufState")
    struct.pack_into("<QQQi", args, 0, src, st, 0x5CE000, tech)
    struct.pack_into("<4f", args, OUT_MATRIX, *[float(i) for i in range(4)])
    iter_at = HEAP + 0x80
    draws_at = SCR + 0x4000
    struct.pack_into("<QQQ", args, 0x80, draws_at, draws_at + 0x10 * n_end, 0)

    def setup(w):
        model = d3dctx.install(w)
        M["m"], M["levels"], M["calls"] = w.m, levels, 0
        ib = model.new(d3dctx.RES)
        data = va("s_backEndData")
        w.write(va("g_keepXYZ"), mask.to_bytes(16, "little"))
        w.write(PASS, struct.pack("<QQQ", 0, 0, hull))
        w.write(TECH, struct.pack("<QH", 0, tflags))
        w.write(MAT + 0x1D0, struct.pack("<Q", TSET))
        w.write(TSET + 0xA, bytes([fmt]))
        w.write(DRAW + 0xA8, struct.pack("<Q", ib))
        w.u64(va("g_worldDraw"), DRAW)
        w.write(DPVS + 0xC8, struct.pack("<Q", GSURFS))
        w.u64(va("g_worldDpvs"), DPVS)
        w.write(WORLD + 0x970, struct.pack("<Q", BOUNDS))
        w.u64(va("unk_14A34B558"), WORLD)
        w.write(DVAR + 0x10, struct.pack("<f", scale))
        w.u64(va("r_mbModelVelocityScalar"), DVAR)
        w.write(PLACES, places)
        w.write(GSURFS, gsurfs)
        w.write(draws_at, b"".join(draws))
        w.write(data + SURFS, bsurfs)
        # the source: its data, the motion blur constant and version, cameraView, objectPlacement[0]
        w.u64(src + 0x2698, data)
        w.write(src + 0x15F0, struct.pack("<4f", *consts))
        w.write(src + 0x297E, struct.pack("<H", version))
        w.write(src + 0x2C80, struct.pack("<I", camera_view))
        w.u64(src + 0x2C10, struct.unpack_from("<Q", bsurfs, 0)[0] if placement_same else 0x5CD000)
        # the state: device, index buffer, technique, material, pass, depth range
        w.u64(st, model.ctx)
        w.u64(st + 8, ib if ib_same else 0)
        w.u64(st + 0x1B90, MAT)
        w.u64(st + 0x1BA0, TECH)
        w.u64(st + 0x1BA8, PASS)
        w.write(st + 0x1BB4, struct.pack("<i", depth_range))
        w.write(iter_at, args[0x80:0x98])
    return {"args": [bytes(args), iter_at], "setup": setup}


def case(symbol, seed, n=300):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": FAKES, "inputs": [_input(r) for _ in range(n)]}


CASES = [case("?R_TessBModel@@YAXPEIBUGfxDrawListArgs@@PEIAUGfxDrawSurfIter@@@Z", 0x90180)]
