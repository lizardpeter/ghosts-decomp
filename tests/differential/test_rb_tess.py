"""Differential cases for the skinned model surface draw sub_14068FA60 (gfx_d3d/rb_tess.cpp) against the Store build.

The context is the game's own gfxCmdBufSourceState and gfxCmdBufState; the state's prim device is the d3dctx model
context (IASetIndexBuffer, IASetVertexBuffers and DrawIndexed are logged with their arguments). The source's back
end data is one of s_backEndData's buffers, whose skinned cache buffer state (buffer and raw buffer model objects)
and compute skinning flag vary; the surface's offset, model surface and triangle count, and the cached index
buffer, streams and primitive type vary.
"""
import random
import struct

import d3dctx
from syms import va

STORE = "iw6mp64_MSStore_ship"
OBJECTS = 0x008A0000  # com.py: objects are handed out from here, 0x40 bytes each, in creation order
DATA_SIZE, INPUT_DATA = 0x645080, 0x2698
SKINNED_CACHE_VB, COMPUTE_SKINNING = 0x150C40, 0x150C69
INDEX_BUFFER, PRIM_TYPE, STRIDES, BUFFERS, OFFSETS = 0x08, 0x14, 0x18, 0x28, 0x40


def _input(r):
    objs = [OBJECTS + 0x40 * i for i in range(1, 5)]  # index buffers 1-2, cache buffer 3, raw buffer 4
    frame = r.randrange(2)
    data = va("s_backEndData") + frame * DATA_SIZE
    compute = r.choice([0, 1])
    offset = r.choice([0, 0x20 * r.randrange(1, 5000), r.getrandbits(32)])
    tri_count = r.choice([0, 1, r.randrange(1, 0x10000)])
    ib = r.choice(objs[:2] + [0])
    cached_ib = r.choice([ib, ib, r.choice(objs[:2]), 0])
    prim_type = r.choice([4, 4, 2, 0x23, 0x30, 5])
    vb = objs[3] if compute else objs[2]
    stream0 = r.choice([(vb, offset, 0x20), (vb, offset + 0x20, 0x20), (objs[2], offset, 0x20), (0, 0, 0)])
    others = [r.choice([(0, 0, 0), (0, 0, 0), (r.getrandbits(47), r.getrandbits(32), r.getrandbits(32))]) for _ in range(2)]
    junk = bytes(r.getrandbits(8) for _ in range(0x30))
    surf_at = va("s_backEndData") + 0x3000  # the XSurface and the cache's buffer state, in the image's memory
    vbstate_at = surf_at + 0x100
    model_surf = struct.pack("<I", offset) + junk[:0x24] + struct.pack("<Q", surf_at)

    def setup(w):
        model = d3dctx.install(w)
        for _ in range(4):
            model.new(d3dctx.RES)
        xsurf = bytearray(junk + junk)
        struct.pack_into("<H", xsurf, 4, tri_count)
        struct.pack_into("<Q", xsurf, 0x38, ib)
        w.write(surf_at, bytes(xsurf))
        w.write(vbstate_at, junk)
        w.u64(vbstate_at + 0x08, objs[2])
        w.u64(vbstate_at + 0x18, objs[3])
        w.u64(va("gfxCmdBufSourceState") + INPUT_DATA, data)
        w.u64(data + SKINNED_CACHE_VB, vbstate_at)
        w.write(data + COMPUTE_SKINNING, bytes([compute]))
        state = va("gfxCmdBufState")
        w.u64(state, model.ctx)
        w.u64(state + INDEX_BUFFER, cached_ib)
        w.u32(state + PRIM_TYPE, prim_type)
        for i, (b, o, s) in enumerate([stream0] + others):
            w.u32(state + STRIDES + 4 * i, s)
            w.u64(state + BUFFERS + 8 * i, b)
            w.u32(state + OFFSETS + 4 * i, o)
    context = struct.pack("<QQ", va("gfxCmdBufSourceState"), va("gfxCmdBufState"))
    return {"args": [context, model_surf], "setup": setup}


def case(symbol, seed, n=300):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "inputs": [_input(r) for _ in range(n)]}


CASES = [case("?sub_14068FA60@@YAXUGfxCmdBufContext@@PEBUGfxModelSkinnedSurface@@@Z", 0xFA60)]
