"""Differential cases for the colour-blindness filter's table against the Store build (gfx_d3d/rb_daltonize.cpp).

R_UpdateDaltonizeData: a type of 1-3 (type 0 reads uninitialized stack in R_DaltonizeColor), a severity, an
intensity in and around [0, 1], and g_daltonizeClutImageHash equal to the call's hash or not. g_daltonizeClutImage
is an image whose base map is a COM model resource; Map hands out a 32x32x32 block with random row and depth
pitches (at least the packed ones) and Unmap logs all of it, so every texel is compared. R_DaltonizeColor runs as
the original's (the reconstruction calls it), floor is the harness's. The immediate context lock's state is random.
R_InitDaltonize: Image_AllocProg and Image_SetupAndLoad are faked and record their arguments (the first hands out an
image whose texture is a model resource), then R_UpdateDaltonizeData runs. R_ShutdownDaltonize: the image is set or
not; Image_Release is faked.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RSP

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, RES = "ID3D11DeviceContext", "ID3D11Resource"
DX_CONTEXT, DX_LOCK_COUNT, DX_THREAD, DX_MUTEX = 0x10, 0x18, 0x1C, 0x3B68
IMAGE_SIZE = 0x68

M = {}


def _model(w, pitches):
    row, depth = pitches

    def map_(call):
        block = call.model.alloc(bytes(depth * 32), call.mu)
        M["block"] = (block, depth * 32)
        call.mu.mem_write(call.arg(4), struct.pack("<QII", block, row, depth))
        return 0

    def unmap(call):
        block, size = M["block"]
        M["m"].observed.append(("Unmap.data", bytes(call.mu.mem_read(block, size))))
        return 0

    model = ComModel({(CTX, 14 * 8): "piiip", (CTX, 15 * 8): "pi"}, {(CTX, 14 * 8): map_, (CTX, 15 * 8): unmap})
    model.install(w.m)
    return model


def _lock(w, lock):
    dx = va("dx")
    w.u64(dx + DX_MUTEX, lock[0])
    w.u32(dx + DX_LOCK_COUNT, lock[1])
    w.u32(dx + DX_THREAD, lock[2])


def _pitches(r):
    row = r.choice([128, 128, 160, 256])
    return row, row * 32 + r.choice([0, 0, 64])


def _hash(type_, severity, intensity):
    return ((int(struct.unpack("<f", struct.pack("<f", intensity * 255.0))[0]) & 0xFFFFFFFF) * 16 + type_ +
            severity) & 0xFFFFFFFF


def _update_input(r):
    type_ = r.choice([1, 2, 3])
    severity = r.choice([0, 0, 1, 2, r.randrange(-3, 10)])
    intensity = r.choice([0.15, 0.0, 1.0, 0.5, r.random(), r.uniform(1.0, 2.0)])
    intensity = struct.unpack("<f", struct.pack("<f", intensity))[0]
    same = r.random() < 0.15
    stale = r.getrandbits(32)
    pitches = _pitches(r)
    lock = (r.getrandbits(64), r.choice((0, 0, 1, 2)), r.getrandbits(32))

    def setup(w):
        M["m"] = w.m
        model = _model(w, pitches)
        w.u64(va("dx") + DX_CONTEXT, model.new(CTX))
        image = w.alloc(struct.pack("<Q", model.new(RES)) + bytes(IMAGE_SIZE - 8))
        w.u64(va("g_daltonizeClutImage"), image)
        w.u32(va("g_daltonizeClutImageHash"), _hash(type_, severity, intensity) if same else stale)
        _lock(w, lock)
    return {"args": [type_, severity, ("f", intensity)], "setup": setup}


def _rec_alloc(mu):
    M["m"].observed.append(("Image_AllocProg", mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF,
                            mu.reg_read(UC_X86_REG_RDX) & 0xFF, mu.reg_read(UC_X86_REG_R8) & 0xFF))
    return M["image"]


def _rec_setup_and_load(mu):
    sp = mu.reg_read(UC_X86_REG_RSP)
    flags, fmt, name = struct.unpack("<IxxxxIxxxxQ", bytes(mu.mem_read(sp + 0x28, 0x18)))
    M["m"].observed.append(("Image_SetupAndLoad", mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF,
                            mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF, mu.reg_read(UC_X86_REG_R9) & 0xFFFFFFFF, flags, fmt,
                            M["m"].read_cstr(name)))
    return 0


def _init_input(r):
    pitches = _pitches(r)
    lock = (r.getrandbits(64), r.choice((0, 0, 1)), r.getrandbits(32))
    old_hash = r.choice([0xFFFFFFFF, r.getrandbits(32), _hash(1, 0, struct.unpack("<f", struct.pack("<f", 0.15))[0])])

    def setup(w):
        M["m"] = w.m
        model = _model(w, pitches)
        w.u64(va("dx") + DX_CONTEXT, model.new(CTX))
        M["image"] = w.alloc(struct.pack("<Q", model.new(RES)) + bytes(IMAGE_SIZE - 8))
        w.u32(va("g_daltonizeClutImageHash"), old_hash)
        _lock(w, lock)
    return {"args": [], "setup": setup}


def _rec_release(mu):
    M["m"].observed.append(("Image_Release", mu.reg_read(UC_X86_REG_RCX)))
    return 0


def _shutdown_input(r):
    image = r.choice([0, r.getrandbits(40) << 3])

    def setup(w):
        M["m"] = w.m
        w.u64(va("g_daltonizeClutImage"), image)
    return {"args": [], "setup": setup}


def case(symbol, seed, make, n, ret="void", fakes=None, limit=None):
    r = random.Random(seed)
    c = {"symbol": symbol, "build": STORE, "ret": ret, "fakes": fakes or {}, "inputs": [make(r) for _ in range(n)]}
    if limit:
        c["instruction_limit"] = limit
    return c


CASES = [
    case("?R_UpdateDaltonizeData@@YAXHHM@Z", 0x99E0, _update_input, 14, limit=40_000_000),
    case("?R_InitDaltonize@@YAXXZ", 0x9920, _init_input, 6, limit=40_000_000,
         fakes={"?Image_AllocProg@@YAPEAUGfxImage@@HEE@Z": _rec_alloc,
                "?Image_SetupAndLoad@@YAXPEAUGfxImage@@HHHHW4DXGI_FORMAT@@PEBD@Z": _rec_setup_and_load}),
    case("?R_ShutdownDaltonize@@YAXXZ", 0x9990, _shutdown_input, 20,
         fakes={"?Image_Release@@YAXPEAUGfxImage@@@Z": _rec_release}),
]
