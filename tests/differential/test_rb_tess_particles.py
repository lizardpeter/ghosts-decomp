"""Differential cases for R_TessParticleCloudList (Store 1406911B0) and R_TessSparkSurfList (Store 1406913F0)
(gfx_d3d/rb_tess.cpp) against the Store build.

As test_rb_tess_bmodel.py: the draw list arguments and the iterator by pointer (the iterator's advance compared), the
game's gfxCmdBufSourceState and gfxCmdBufState as the context (their writes compared: object placements, the prim
state's index buffer, vertex declaration and streams), the d3dctx model context as the device, every engine call a
logged fake. The clouds and sparks are in s_backEndData (cloud data at +0x540100, spark draws at +0x53E500, the spark
mesh's vertex buffer and size at +0x150A90 / +0x150AB8); g_drawConsts' cloud buffers are model objects.

Clouds: flags bits 0-1 (the count) and bit 2 (spark cloud, two more placements) vary, as do the cached index buffer
and the three cached object placements (equal to the cloud's or not). Sparks: runs whose low 16 bits match or not,
ended by the iterator's end (a different low half sometimes only in its high byte; spark indices past 255); the cached index buffer and streams equal to what the spark sets or not, so the stream
bind covers the unchanged, first-only and all-three cases.
"""
import random
import struct

import d3dctx
from syms import va
from test_rb_tess_bmodel import FAKES as BMODEL_FAKES, M, _log, _regs, _ctx

STORE = "iw6mp64_MSStore_ship"
CLOUDS, SPARKS, SPARK_VB, SPARK_SIZE = 0x540100, 0x53E500, 0x150A90, 0x150AB8
ITER = 0x5CB000
INDICES = list(range(6)) + [0x100, 0x101, 0x2FF]  # spark indices: some past 255, which a byte would wrap


def _cloud_consts(mu):
    source, cloud, index = _regs(mu, 3)
    _log("R_SetParticleCloudConstants", source, cloud, index & 0xFFFFFFFF)
    return 0


def _stream_source(mu):
    prim, vb, offset, stride = _regs(mu, 4)
    count = struct.unpack("<I", bytes(mu.mem_read(mu.reg_read(__import__("unicorn").x86_const.UC_X86_REG_RSP) + 0x28, 4)))[0]
    _log("R_SetStreamSource", prim, vb, offset & 0xFFFFFFFF, stride & 0xFFFFFFFF, count)
    return 0


FAKES = dict(BMODEL_FAKES)
FAKES.update({
    "?R_SetParticleCloudConstants@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxParticleCloud@@H@Z": _cloud_consts,
    "?R_ChangeObjectScaledPlacement@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxScaledPlacement@@@Z":
        lambda mu: (_log("R_ChangeObjectScaledPlacement", *_regs(mu, 2)), 0)[1],
    "?R_ChangeObjectScaledPlacementRemote@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxScaledPlacement@@@Z":
        lambda mu: (_log("R_ChangeObjectScaledPlacementRemote", *_regs(mu, 2)), 0)[1],
    "?R_ChangeObjectPlacementAlternate@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxScaledPlacement@@I@Z":
        lambda mu: (_log("R_ChangeObjectPlacementAlternate", *_regs(mu, 2), _regs(mu, 3)[2] & 0xFFFFFFFF), 0)[1],
    "?R_SetStreamSource@@YAXPEAUGfxCmdBufPrimState@@PEAUID3D11Buffer@@III@Z": _stream_source,
})


def _common(r, w, model, src, st):
    """The source and state fields both draws read; g_drawConsts' cloud buffers"""
    consts = va("g_drawConsts")
    bufs = [model.new(d3dctx.RES) for _ in range(4)]
    for i, b in enumerate(bufs):
        w.u64(consts + 0x68 + 8 * i, b)
    w.u64(src + 0x2698, va("s_backEndData"))
    w.write(src + 0x2C80, struct.pack("<I", M["camera_view"]))
    w.u64(st, model.ctx)
    w.write(st + 0x1BB4, struct.pack("<i", M["depth_range"]))
    return bufs


def _cloud(r):
    index = r.randrange(6)
    flags = [r.choice([0, 1, 2, 3, 4, 5, 6, 7, r.getrandbits(32)]) for _ in range(6)]
    camera_view, depth_range = r.choice([0, 1, r.getrandbits(32)]), r.choice([0, -1, 1])
    ib_pick = r.randrange(3)
    same = [r.random() < 0.4 for _ in range(3)]
    src, st = va("gfxCmdBufSourceState"), va("gfxCmdBufState")
    args = struct.pack("<QQQi4x", src, st, 0, r.choice([0, 7, 100]))
    packed = (index << 16) | r.getrandbits(16) | (r.getrandbits(8) << 24)

    def setup(w):
        model = d3dctx.install(w)
        M["m"], M["camera_view"], M["depth_range"] = w.m, camera_view, depth_range
        bufs = _common(r, w, model, src, st)
        data = va("s_backEndData")
        for i in range(6):
            w.write(data + CLOUDS + 0x50 * i + 0x48, struct.pack("<I", flags[i]))
        cloud = data + CLOUDS + 0x50 * index
        for k in range(3):
            w.u64(src + 0x2C10 + 8 * k, cloud + 0x50 * k if same[k] else 0x5CD000 + k)
        w.u64(st + 8, [bufs[1], bufs[3], 0][ib_pick])
        w.write(ITER, struct.pack("<I", packed))
    return {"args": [args, struct.pack("<QQ", ITER, ITER + 4)], "setup": setup}


def _sparks(r):
    n = r.randrange(1, 6)
    low = r.getrandbits(16)
    packed = []
    for i in range(n):
        # a different low half, sometimes only in its high byte
        lo = low if i == 0 or r.random() < 0.8 else r.choice([r.getrandbits(16), low ^ (1 << r.randrange(8, 16))])
        packed.append((r.choice(INDICES) << 16) | lo)
    n_end = r.randrange(1, n + 1)
    sparks = {i: struct.pack("<i12xi", r.choice([0, 1, 30, r.getrandbits(31)]), r.choice([0, 1, 100, r.getrandbits(20)]))
              for i in INDICES}
    vert_size = r.choice([0x14, 0x20, r.getrandbits(8)])
    camera_view, depth_range = r.choice([0, 1, r.getrandbits(32)]), r.choice([0, -1, 1])
    ib_same = r.random() < 0.5
    stream_state = r.choice(["same", "junk", "clear12"])
    first_base = struct.unpack_from("<16xi", sparks[packed[0] >> 16])[0]
    identity = va("g_drawConsts") + 0x40
    placement = r.choice([identity, identity, 0x5CD000])
    src, st = va("gfxCmdBufSourceState"), va("gfxCmdBufState")
    args = struct.pack("<QQQi4x", src, st, 0, r.choice([0, 7]))
    junk = [r.getrandbits(32) for _ in range(9)]

    def setup(w):
        model = d3dctx.install(w)
        M["m"], M["camera_view"], M["depth_range"] = w.m, camera_view, depth_range
        bufs = _common(r, w, model, src, st)
        data = va("s_backEndData")
        vb = model.new(d3dctx.RES)
        w.u64(data + SPARK_VB, vb)
        w.write(data + SPARK_SIZE, struct.pack("<I", vert_size))
        for i, s in sparks.items():
            w.write(data + SPARKS + 0x70 * i, s)
        w.u64(src + 0x2C10, placement)
        w.u64(st + 8, bufs[3] if ib_same else bufs[1])
        if stream_state == "same":
            w.write(st + 0x18, struct.pack("<III", vert_size, 0, 0))
            w.write(st + 0x28, struct.pack("<QQQ", vb, 0, 0))
            w.write(st + 0x40, struct.pack("<III", (vert_size * first_base) & 0xFFFFFFFF, 0, 0))
        elif stream_state == "junk":
            w.write(st + 0x18, struct.pack("<III", *junk[:3]))
            w.write(st + 0x28, struct.pack("<QQQ", *[j | 0x1000 for j in junk[3:6]]))
            w.write(st + 0x40, struct.pack("<III", *junk[6:9]))
        else:
            w.write(st + 0x18, struct.pack("<III", junk[0], 0, 0))
            w.write(st + 0x28, struct.pack("<QQQ", 0, 0, 0))
            w.write(st + 0x40, struct.pack("<III", 0, 0, 0))
        w.write(ITER, b"".join(struct.pack("<I", p) for p in packed))
    return {"args": [args, struct.pack("<QQ", ITER, ITER + 4 * n_end)], "setup": setup}


def case(symbol, seed, make, n=200):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": FAKES, "inputs": [make(r) for _ in range(n)]}


CASES = [
    case("?R_TessParticleCloudList@@YAXPEIBUGfxDrawListArgs@@PEIAUGfxCloudSurfIter@@@Z", 0x911B0, _cloud),
    case("?R_TessSparkSurfList@@YAXPEIBUGfxDrawListArgs@@PEIAUGfxSparkSurfIter@@@Z", 0x913F0, _sparks),
]
