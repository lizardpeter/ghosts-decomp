"""Differential cases for the cinematic plane fill sub_1406033C0 (gfx_d3d/r_cinematic.cpp) against the Store build.

The texture is a COM model resource; Map hands out a pointer into the image's own memory (s_backEndData, so the fill
is journaled and compared) with a random row pitch, or fails (then the lock is left held, B0086). Width, height,
fill value and the immediate context lock's state vary.
"""
import random
import struct

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, RES = "ID3D11DeviceContext", "ID3D11Resource"
DX_CONTEXT = 0x10
OBJECTS = 0x008A0000  # com.py: objects are handed out from here, 0x40 bytes each, in creation order


def _input(r):
    height = r.choice([0, 1, 2, 9, r.randrange(1, 64)])
    width = r.randrange(0, 2048)
    pitch = r.choice([4, 64, 256, r.randrange(1, 300)])
    value = r.choice([0, 0x80, 0xFF, 0x1234, r.getrandbits(32) - (1 << 31)])
    fails = r.random() < 0.15
    lock = (r.getrandbits(64), r.choice((0, 0, 1, 2)), r.getrandbits(32))
    target = va("s_backEndData") + 0x1000 + 16 * r.randrange(64)

    def map_result(call):
        if fails:
            return 0x80070057
        call.write(call.arg(4), struct.pack("<QII", target, pitch, pitch * height))
        return 0

    def setup(w):
        model = ComModel({(CTX, 14 * 8): "piiip", (CTX, 15 * 8): "pi"}, {(CTX, 14 * 8): map_result})
        model.install(w.m)
        w.u64(va("dx") + DX_CONTEXT, model.new(CTX))
        model.new(RES)
        dx = va("dx")
        w.u64(dx + 0x3B68, lock[0])  # immediateContextMutex
        w.u32(dx + 0x18, lock[1])    # immediateContextLockCount
        w.u32(dx + 0x1C, lock[2])    # immediateContextThreadId
        w.write(target, bytes(r2 & 0xFF for r2 in range(pitch * height)))
    return {"args": [OBJECTS + 0x40, width, height, value], "setup": setup}


def case(symbol, seed, n=150):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "inputs": [_input(r) for _ in range(n)]}


CASES = [case("?sub_1406033C0@@YAXPEAUID3D11Resource@@HHH@Z", 0x33C0)]


# ---- sub_140603980 and sub_1406047C0: the Bink frames' planes mapped and unmapped -------------------------------------

FRAME_BUFFERS, FRAME_IMAGES, SAMPLED = "unk_14A2C7E60", "unk_14A2C7F38", "unk_14A2C8288"
IMAGE, FRAME_SIZE = 0x68, 0x1A8


def _frames_input(r):
    import d3dctx
    total = r.choice([0, 1, 2, 2, 2])
    frame_num = r.choice([0, 1, 1])
    alpha = [r.choice([0, 1]) for _ in range(2)]
    map_fails = r.random() < 0.15
    lock = (r.getrandbits(64), r.choice((0, 0, 1, 2)), r.getrandbits(32))
    planes = bytes(r.getrandbits(8) for _ in range(0xC0))
    sizes = struct.pack("<5I", *(r.getrandbits(12) for _ in range(5)))

    def setup(w):
        model = d3dctx.install(w)
        model.map_result = 0x80070057 if map_fails else 0
        w.u64(va("dx") + DX_CONTEXT, model.ctx)
        dx = va("dx")
        w.u64(dx + 0x3B68, lock[0])
        w.u32(dx + 0x18, lock[1])
        w.u32(dx + 0x1C, lock[2])
        fb = va(FRAME_BUFFERS)
        w.write(fb, struct.pack("<i", total) + sizes[:16] + struct.pack("<I", frame_num) + planes)
        for f in range(2):
            base = va(FRAME_IMAGES) + f * FRAME_SIZE
            for p in range(4):
                w.u64(base + p * IMAGE, model.new(d3dctx.RES))
            w.write(base + 4 * IMAGE, bytes([alpha[f]]))
        for p in range(4):
            w.u64(va(SAMPLED) + p * IMAGE, model.new(d3dctx.RES))
    return {"args": [], "setup": setup}


def _frames_case(symbol, seed, n=150):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "inputs": [_frames_input(r) for _ in range(n)]}


CASES += [_frames_case("?sub_140603980@@YAXXZ", 0x3980), _frames_case("?sub_1406047C0@@YAXXZ", 0x47C0)]
