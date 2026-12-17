"""Differential cases for the playlist population graph against the Store build: sub_140514C10 (ui/ui_playlists.cpp).

The population data (passed by pointer) is 256 rows of 256 bytes, mostly zero with a random density of nonzero
values. Image_Register is faked: it records its arguments and hands out an image whose texture is a COM model
resource and whose size is 256x256 or not. R_LockImmediateContextWithPumpOnMain is faked and records the call.
GetDesc writes a random description; CreateTexture2D records the description it gets (by content) and hands out a
model texture; Map hands out a block with a random row pitch, and Unmap logs all of it, so every pixel and bar is
compared; CopyResource and the Release are compared too. log10f is the harness's.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
DEVICE, CTX, RES = "ID3D11Device", "ID3D11DeviceContext", "ID3D11Resource"
DX_DEVICE, DX_CONTEXT = 0x08, 0x10
IMAGE = 0x00500000  # harness.py SCRATCH: the setup's first allocation
SIZE = 256

M = {}


def _rec_register(mu):
    M["m"].observed.append(("Image_Register", M["m"].read_cstr(mu.reg_read(UC_X86_REG_RCX)),
                            mu.reg_read(UC_X86_REG_RDX) & 0xFF, mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF))
    return IMAGE


def _rec_lock(mu):
    M["m"].observed.append(("R_LockImmediateContextWithPumpOnMain",))
    return 0


def _input(r):
    density = r.choice([0.0, 0.01, 0.05, 0.3, 1.0])
    data = bytes(r.randrange(1, 256) if r.random() < density else 0 for _ in range(SIZE * SIZE))
    width, height = r.choice([(256, 256)] * 5 + [(128, 256), (256, 128), (512, 512), (128, 256)])
    pitch = r.choice([1024, 1024, 1088, 2048])
    desc = struct.pack("<5I2I4I", width, height, r.choice([1, 9]), 1, r.choice([28, 87]), 1, 0, 0, 8, 0,
                       r.getrandbits(4))

    def setup(w):
        M["m"] = w.m

        def get_desc(call):
            call.write(call.arg(0), desc)

        def create(call):
            M["m"].observed.append(("CreateTexture2D.desc", bytes(call.mu.mem_read(call.arg(0), 0x2C)), call.arg(1)))
            call.out_object(2, RES)
            return 0

        def map_(call):
            block = call.model.alloc(bytes(pitch * SIZE), call.mu)
            M["block"] = block
            call.mu.mem_write(call.arg(4), struct.pack("<QII", block, pitch, pitch * SIZE))
            return 0

        def unmap(call):
            M["m"].observed.append(("Unmap.data", bytes(call.mu.mem_read(M["block"], pitch * SIZE))))
            return 0

        model = ComModel({(RES, 10 * 8): "p", (DEVICE, 5 * 8): "ppp", (CTX, 14 * 8): "piiip", (CTX, 15 * 8): "pi",
                          (CTX, 47 * 8): "pp", (RES, 2 * 8): ""},
                         {(RES, 10 * 8): get_desc, (DEVICE, 5 * 8): create, (CTX, 14 * 8): map_,
                          (CTX, 15 * 8): unmap})
        model.install(w.m)
        w.u64(va("dx") + DX_DEVICE, model.new(DEVICE))
        w.u64(va("dx") + DX_CONTEXT, model.new(CTX))
        image = bytearray(0x68)
        struct.pack_into("<Q", image, 0, model.new(RES))
        struct.pack_into("<HH", image, 0x2C, width, height)
        assert w.alloc(bytes(image)) == IMAGE
    return {"args": [data], "setup": setup}


def case(symbol, seed, make, n, ret="void", fakes=None, limit=None):
    r = random.Random(seed)
    c = {"symbol": symbol, "build": STORE, "ret": ret, "fakes": fakes or {}, "inputs": [make(r) for _ in range(n)]}
    if limit:
        c["instruction_limit"] = limit
    return c


CASES = [case("?sub_140514C10@@YA_NPEBE@Z", 0x4C10, _input, 24, ret="char", limit=20_000_000,
              fakes={"?Image_Register@@YAPEAUGfxImage@@PEBDEH@Z": _rec_register,
                     "?R_LockImmediateContextWithPumpOnMain@@YAXXZ": _rec_lock})]
