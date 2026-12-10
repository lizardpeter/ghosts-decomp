"""Differential cases for R_SetStreamSource and R_SetStreamsForBspSurface (gfx_d3d/r_draw_bsp.cpp) against the Store
and PS4 builds (the same code).

The GfxCmdBufPrimState is passed by pointer and compared after the call; its device is the d3dctx model context
(IASetVertexBuffers logs the slot range and the buffers, strides and offsets it is given). Streams 0 to 2 start equal
to the new stream, differing in one field, cleared or holding junk, so every slot range is reached.

R_SetStreamsForBspSurface: g_worldDraw points at a GfxWorldDraw whose world and layer vertex buffers are model
objects; the prim state's vertex declaration type picks entries of the game's own g_layerDataStride table, both zero
(one stream) and not (two), and the cached streams start equal to what the surface binds, different or junk.
"""
import random
import struct

import d3dctx
from syms import va

STORE = "iw6mp64_MSStore_ship"
OBJECTS = 0x008A0000  # com.py: objects are handed out from here, 0x40 bytes each, in creation order
STRIDES, BUFFERS, OFFSETS = 0x18, 0x28, 0x40


def _input(r):
    vb = r.choice([0, OBJECTS + 0x40, OBJECTS + 0x80, r.getrandbits(47)])
    offset = r.choice([0, 0x2C * r.randrange(1000), r.getrandbits(32)])
    stride = r.choice([0x20, 0x2C, 0x10, r.getrandbits(32)])
    streams = []
    for i in range(3):
        kind = r.choice(["same", "clear", "clear", "junk", "buffer", "offset", "stride"]) if i else \
            r.choice(["same", "same", "junk", "buffer", "offset", "stride"])
        s = {"same": (vb, offset, stride), "clear": (0, 0, 0)}.get(kind)
        if s is None:
            s = [vb, offset, stride] if i == 0 else [0, 0, 0]
            if kind == "junk":
                s = [r.choice([0, r.getrandbits(47)]), r.getrandbits(32), r.getrandbits(32)]
            else:
                field = {"buffer": 0, "offset": 1, "stride": 2}[kind]
                s[field] = r.getrandbits(47) if field == 0 else (s[field] + 1 + r.randrange(100)) & 0xFFFFFFFF
        streams.append(s)
    state = bytearray(r.getrandbits(8) for _ in range(0x60))
    struct.pack_into("<Q", state, 0, OBJECTS)
    for i, (b, o, s) in enumerate(streams):
        struct.pack_into("<I", state, STRIDES + 4 * i, s)
        struct.pack_into("<Q", state, BUFFERS + 8 * i, b)
        struct.pack_into("<I", state, OFFSETS + 4 * i, o)

    def setup(w):
        model = d3dctx.install(w)
        model.new(d3dctx.RES)
        model.new(d3dctx.RES)
    return {"args": [bytes(state), vb, offset, stride, r.getrandbits(32)], "setup": setup}


def _bsp_input(r):
    world_vb, layer_vb = OBJECTS + 0x40, OBJECTS + 0x80
    decl = r.choice([0, 1, 5, 13, 14, 15, 20, 27, 33, 39, r.randrange(40)])
    first, layer_data, count = r.randrange(0, 1 << 20), r.choice([0, r.getrandbits(32)]), r.randrange(0, 0x10000)
    tris = struct.pack("<IIfHHI", layer_data, first, 1.0, count, r.randrange(0x10000), r.getrandbits(32))
    state = bytearray(r.getrandbits(8) for _ in range(0x60))
    struct.pack_into("<Q", state, 0, OBJECTS)
    struct.pack_into("<i", state, 0x10, decl)
    offset0 = (0x2C * first) & 0xFFFFFFFF
    for i in range(3):
        kind = r.choice(["same", "same", "clear", "junk"])
        if kind == "same":
            b, o, st = [(world_vb, offset0, 0x2C), (layer_vb, layer_data, r.choice([8, 12, 16, 24])), (0, 0, 0)][i]
        elif kind == "clear":
            b, o, st = 0, 0, 0
        else:
            b, o, st = r.choice([world_vb, layer_vb, r.getrandbits(47)]), r.getrandbits(32), r.getrandbits(32)
        struct.pack_into("<I", state, STRIDES + 4 * i, st)
        struct.pack_into("<Q", state, BUFFERS + 8 * i, b)
        struct.pack_into("<I", state, OFFSETS + 4 * i, o)
    draw = bytearray(r.getrandbits(8) for _ in range(0xB0))
    struct.pack_into("<Q", draw, 0x78, world_vb)
    struct.pack_into("<Q", draw, 0x90, layer_vb)

    def setup(w):
        model = d3dctx.install(w)
        model.new(d3dctx.RES)
        model.new(d3dctx.RES)
        w.u64(va("g_worldDraw"), w.alloc(bytes(draw)))
    return {"args": [bytes(state), tris], "setup": setup}


def case(symbol, seed, build, n=300, make=_input):
    r = random.Random(seed)
    return {"symbol": symbol, "build": build, "ret": "void", "inputs": [make(r) for _ in range(n)]}


SYMBOL = "?R_SetStreamSource@@YAXPEAUGfxCmdBufPrimState@@PEAUID3D11Buffer@@III@Z"
BSP = "?R_SetStreamsForBspSurface@@YAXPEAUGfxCmdBufPrimState@@PEIBUsrfTriangles_t@@@Z"
CASES = [case(SYMBOL, 0xB810, STORE), case(SYMBOL, 0xB811, "iw6_ds_ps4"),
         case(BSP, 0x37E0, STORE, make=_bsp_input), case(BSP, 0x37E1, "iw6_ds_ps4", make=_bsp_input)]
