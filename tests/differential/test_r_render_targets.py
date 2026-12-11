"""Differential cases for releasing render targets and images against the Store build: R_ShutdownRenderTargets
(gfx_d3d/r_rendertarget.cpp), Image_Release and sub_14062B500 (gfx_d3d/r_image.cpp).

R_ShutdownRenderTargets: some of gfxRenderTargets' image-and-surface pairs get COM model views and an image
pointer, the rest are junk-free zero, and the table's size fields junk; the shared depth views are COM model objects
or NULL, the multisample count zero or not. Image_Release is faked and records its argument, so the releases, their
order, the cleared table and the scene images released are compared.

Image_Release and sub_14062B500: an image with COM model base map and views (each possibly NULL) and junk
elsewhere; the texture memory accounting sub_1401B0060 is faked and records its argument.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
RES = "ID3D11Resource"
TARGET_SIZE, PAIR_SIZE, TARGET_COUNT = 0x50, 0x20, 387
SINGLE_DS, SINGLE_SRV, MS_DS, MS_SRV = "unk_14A3852C8", "unk_14A3852D0", "unk_14A3852D8", "unk_14A3852E0"
IMAGE_SIZE = 0x68
OBJECTS = 0x008A0000  # com.py: objects are handed out from here, 0x40 bytes each, in creation order

M = {}


def _rec(name):
    def fake(mu):
        M["m"].observed.append((name, mu.reg_read(UC_X86_REG_RCX)))
        return 0
    return fake


def _model(w):
    M["m"] = w.m
    model = ComModel({(RES, 2 * 8): ""})
    model.install(w.m)
    return model


def _targets_input(r):
    used = sorted(r.sample(range(TARGET_COUNT * 2), r.choice([0, 3, 40, 160])))
    pairs = [(p, [r.random() < 0.6 for _ in range(3)], r.choice([0, 0x5E0000 + 0x68 * p])) for p in used]
    junk = bytes(r.getrandbits(8) for _ in range(0x10))
    shared = [r.random() < 0.6 for _ in range(4)]
    msaa = r.choice([0, 0, 2, 4])
    scene = [0x5D0000 + 0x68 * i for i in range(6)]

    def setup(w):
        model = _model(w)
        base = va("gfxRenderTargets")
        for t in range(TARGET_COUNT):
            w.write(base + t * TARGET_SIZE + 0x40, junk)
        for p, views, image in pairs:
            at = base + (p // 2) * TARGET_SIZE + (p % 2) * PAIR_SIZE
            w.u64(at, image)
            for i, on in enumerate(views):
                w.u64(at + 8 + 8 * i, model.new(RES) if on else 0)
        for name, on in zip((SINGLE_DS, SINGLE_SRV, MS_DS, MS_SRV), shared):
            w.u64(va(name), model.new(RES) if on else 0)
        w.u32(va("unk_14A3852BC"), msaa)
        for i, image in enumerate(scene):
            w.u64(va("unk_14A385350") + 8 * i, image)
    return {"args": [], "setup": setup}


def _image_input(r):
    """An image passed by pointer and compared after the call; its base map and views are the first model objects."""
    present = [r.random() < 0.7 for _ in range(3)]
    texture, n = [], 0
    for on in present:
        texture.append(OBJECTS + 0x40 * n if on else 0)
        n += on
    image = struct.pack("<3Q", *texture) + bytes(r.getrandbits(8) for _ in range(IMAGE_SIZE - 0x18))

    def setup(w):
        model = _model(w)
        for _ in range(n):
            model.new(RES)
    return {"args": [image], "setup": setup}


def case(symbol, seed, make, n, fakes):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": fakes, "inputs": [make(r) for _ in range(n)]}


CASES = [
    case("?R_ShutdownRenderTargets@@YAXXZ", 0x13F0, _targets_input, 40,
         {"?Image_Release@@YAXPEAUGfxImage@@@Z": _rec("Image_Release")}),
    case("?Image_Release@@YAXPEAUGfxImage@@@Z", 0xB470, _image_input, 150,
         {"?sub_1401B0060@@YAXPEAUGfxImage@@@Z": _rec("sub_1401B0060")}),
    case("?sub_14062B500@@YAXPEAUGfxImage@@@Z", 0xB500, _image_input, 150, {}),
]


# ---- sub_14062B840: an image's sRGB or linear shader view -----------------------------------------------------------

VIEW, DEVICE = "ID3D11View", "ID3D11Device"
FORMATS = (27, 28, 29, 70, 71, 72, 73, 74, 75, 76, 77, 78, 87, 91, 10, 2, 24)


def _srgb_input(r):
    map_type = r.choice([3, 3, 4, 4, 2, 5, 0])
    format = r.choice(FORMATS)
    view_format = r.choice(FORMATS + (format, format))
    view_tail = bytes(r.getrandbits(8) for _ in range(0x24))
    alternate_on = r.random() < 0.5
    srgb = r.choice([0, 1])
    # objects: the base map, the view, then the alternate view if there is one
    image = bytearray(r.getrandbits(8) for _ in range(IMAGE_SIZE))
    struct.pack_into("<3Q", image, 0, OBJECTS, OBJECTS + 0x40, OBJECTS + 0x80 if alternate_on else 0)
    image[0x1C] = map_type

    def get_desc(call):
        # D3D11_TEXTURE2D_DESC is 0x2C bytes, D3D11_TEXTURE3D_DESC 0x24: the format is at +0x10 in both
        size = 0x2C if map_type == 3 else 0x24
        call.write(call.arg(0), (struct.pack("<4II", 64, 64, 1, 1, format) + bytes(0x1C))[:size])

    def view_desc(call):
        call.write(call.arg(0), struct.pack("<I", view_format) + view_tail)

    def create(call):
        M["m"].observed.append(("CreateShaderResourceView", call.arg(0), bytes(call.mu.mem_read(call.arg(1), 0x28))))
        call.out_object(2, VIEW)
        return 0

    def setup(w):
        M["m"] = w.m
        model = ComModel({(RES, 10 * 8): "p", (VIEW, 8 * 8): "p", (DEVICE, 7 * 8): "ppp"},
                         {(RES, 10 * 8): get_desc, (VIEW, 8 * 8): view_desc, (DEVICE, 7 * 8): create})
        model.install(w.m)
        model.new(RES)
        model.new(VIEW)
        if alternate_on:
            model.new(VIEW)
        w.u64(va("dx") + 0x08, model.new(DEVICE))
    return {"args": [bytes(image), srgb], "setup": setup}


CASES += [case("?sub_14062B840@@YAXPEAUGfxImage@@_N@Z", 0xB840, _srgb_input, 300, {})]
