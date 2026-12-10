"""Differential cases for the resolves and a deferred context's command list against the Store build: R_Resolve and
sub_14067B450 (gfx_d3d/rb_backend.cpp), sub_1406050B0.

R_Resolve: the context's state (gfxCmdBufState) has a render target id whose resolved colour view is a COM model
view; GetResource hands out a model resource and GetDesc a random format, and the image's base map is a model
resource or NULL. ResolveSubresource on dx.immediateContext and the Release of the view's resource are compared.
sub_14067B450 does the same from a target passed by pointer (its multisampled colour view) on a context passed in.
sub_1406050B0: FinishCommandList on the entry's deferred context hands out a model command list, written into the
entry, which is passed by pointer and compared after the call.
"""
import random
import struct

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, RES, VIEW, LIST = "ID3D11DeviceContext", "ID3D11Resource", "ID3D11View", "ID3D11CommandList"
TARGET_SIZE, PAIR_SIZE, COLOR = 0x50, 0x20, 0x08
RENDER_TARGET_ID = 0x2364
DX_CONTEXT = 0x10
OBJECTS = 0x008A0000  # com.py: objects are handed out from here, 0x40 bytes each, in creation order
FORMATS = (2, 10, 24, 26, 28, 29, 87, 91, 0x60)

M = {}


def _model(w, fmt):
    def get_desc(call):
        call.write(call.arg(0), struct.pack("<II", fmt, 4) + bytes(12))
        return None

    def finish(call):
        call.out_object(1, LIST)
        return 0

    sigs = {(VIEW, 7 * 8): "p", (VIEW, 8 * 8): "p", (RES, 2 * 8): "", (CTX, 57 * 8): "pipii", (CTX, 114 * 8): "ip"}
    results = {(VIEW, 7 * 8): lambda call: call.out_object(0, RES) and None, (VIEW, 8 * 8): get_desc,
               (CTX, 114 * 8): finish}
    model = ComModel(sigs, results)
    model.install(w.m)
    return model


def _image(r, first_object):
    base = r.choice([first_object, first_object, 0])
    return struct.pack("<3Q", base, r.getrandbits(48), 0) + bytes(r.getrandbits(8) for _ in range(0x68 - 0x18)), base


def _resolve_input(r):
    target = r.choice([1, 3, 6, 13, 72, r.randrange(387)])
    fmt = r.choice(FORMATS)
    image, base = _image(r, OBJECTS + 0x40 * 2)  # objects: the immediate context, the view, then the image's base map
    context = struct.pack("<QQ", va("gfxCmdBufSourceState"), va("gfxCmdBufState"))

    def setup(w):
        model = _model(w, fmt)
        w.u64(va("dx") + DX_CONTEXT, model.new(CTX))
        w.u64(va("gfxRenderTargets") + target * TARGET_SIZE + COLOR, model.new(VIEW))
        if base:
            model.new(RES)
        w.u32(va("gfxCmdBufState") + RENDER_TARGET_ID, target)
    return {"args": [context, image], "setup": setup}


def _resolve_ms_input(r):
    fmt = r.choice(FORMATS)
    image, base = _image(r, OBJECTS + 0x40 * 2)  # objects: the context, the multisampled view, the image's base map
    target = bytearray(r.getrandbits(8) for _ in range(TARGET_SIZE))
    struct.pack_into("<Q", target, PAIR_SIZE + COLOR, OBJECTS + 0x40)

    def setup(w):
        model = _model(w, fmt)
        model.new(CTX)
        model.new(VIEW)
        if base:
            model.new(RES)
    return {"args": [OBJECTS, bytes(target), image], "setup": setup}


def _finish_input(r):
    entry = struct.pack("<QQ", OBJECTS, r.choice([0, r.getrandbits(48)])) + bytes(r.getrandbits(8) for _ in range(8))

    def setup(w):
        _model(w, 0).new(CTX)
    return {"args": [entry], "setup": setup}


def case(symbol, seed, make, n):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "inputs": [make(r) for _ in range(n)]}


CASES = [
    case("?R_Resolve@@YAXUGfxCmdBufContext@@PEAUGfxImage@@@Z", 0x9260, _resolve_input, 120),
    case("?sub_14067B450@@YAXPEAUID3D11DeviceContext@@PEAUGfxRenderTarget@@PEAUGfxImage@@@Z", 0xB450,
         _resolve_ms_input, 120),
    case("?sub_1406050B0@@YAXPEAUGfxDeferredContext@@@Z", 0x50B0, _finish_input, 40),
]
