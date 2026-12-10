"""Differential cases for a model surface's stream setup, sub_140622650 (gfx_d3d/r_draw_xmodel.cpp), against the
Store build.

The GfxCmdBufPrimState and the XSurface are passed by pointer and compared after the call; the prim state's device is
the d3dctx model context, so IASetIndexBuffer and IASetVertexBuffers are logged with their arguments. The cached
index buffer and streams start equal to the surface's, different or junk; the surface's flags and vertex count vary.
"""
import random
import struct

import d3dctx

STORE = "iw6mp64_MSStore_ship"
OBJECTS = 0x008A0000  # com.py: objects are handed out from here, 0x40 bytes each, in creation order
INDEX_BUFFER, STRIDES, BUFFERS, OFFSETS = 0x08, 0x18, 0x28, 0x40
SURF_SIZE = 0x80


def _input(r):
    objs = [OBJECTS + 0x40 * i for i in range(1, 4)]
    surf = bytearray(r.getrandbits(8) for _ in range(SURF_SIZE))
    vb, ib = r.choice(objs + [0]), r.choice(objs + [0])
    struct.pack_into("<Q", surf, 0x28, vb)
    struct.pack_into("<Q", surf, 0x38, ib)
    state = bytearray(r.getrandbits(8) for _ in range(0x60))
    struct.pack_into("<Q", state, 0, OBJECTS)
    struct.pack_into("<Q", state, INDEX_BUFFER, r.choice([ib, ib, r.choice(objs), r.getrandbits(47)]))
    for i in range(3):
        same = i == 0 and r.random() < 0.5
        clear = i and r.random() < 0.6
        b = vb if same else 0 if clear else r.choice(objs + [0, r.getrandbits(47)])
        o = 0 if same or clear else r.choice([0, r.getrandbits(32)])
        s = 0x20 if same else 0 if clear else r.choice([0x20, 0, r.getrandbits(32)])
        struct.pack_into("<I", state, STRIDES + 4 * i, s)
        struct.pack_into("<Q", state, BUFFERS + 8 * i, b)
        struct.pack_into("<I", state, OFFSETS + 4 * i, o)

    def setup(w):
        model = d3dctx.install(w)
        for _ in range(3):
            model.new(d3dctx.RES)
    return {"args": [bytes(state), bytes(surf)], "setup": setup}


def case(symbol, seed, n=300):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "inputs": [_input(r) for _ in range(n)]}


CASES = [case("?sub_140622650@@YAXPEAUGfxCmdBufPrimState@@PEBUXSurface@@@Z", 0x2650)]
