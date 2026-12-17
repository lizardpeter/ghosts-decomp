"""Differential cases for decoding an image file into a named image against the Store build: sub_140514F40
(ui/ui_playlists.cpp).

The name, data and scratch buffer are passed by pointer (the data as bytes, compared after). Image_Register is faked
and hands out an image whose texture is a COM model resource, of a random size. The decoder is faked: its info call
records its arguments and reports a random width and height (fitting the image or not) or fails; the scratch calls
record theirs; the decode records all thirteen (the destination as the mapping or not) and writes a pattern into the
mapping, returning a pointer or NULL. R_LockImmediateContextWithPumpOnMain is faked. GetDesc writes a random
description, CreateTexture2D records the one it gets, Map hands out a block with a random pitch which Unmap logs
whole (so the clearing memset is compared), and CopyResource and the Release are compared.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RSP

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
DEVICE, CTX, RES = "ID3D11Device", "ID3D11DeviceContext", "ID3D11Resource"
DX_DEVICE, DX_CONTEXT = 0x08, 0x10
IMAGE = 0x00500000  # harness.py SCRATCH: the setup's first allocation
MASK32 = 0xFFFFFFFF

M = {}


def _u(mu, a, n):
    return bytes(mu.mem_read(a, n))


def _input(r):
    iw, ih = r.choice([(64, 64), (128, 64), (256, 256), (100, 75), (32, 128)])
    ok = r.random() < 0.85
    w, h = r.choice([(iw, ih), (iw // 2, ih // 2), (iw, ih // 2), (iw // 2, ih), (iw + 1, ih), (iw, ih + 1),
                     (r.randrange(1, iw + 1), r.randrange(1, ih + 1))])
    pitch = iw * 4 + r.choice([0, 0, 64])
    decoded = r.choice([0, 0x7000_0000 + r.getrandbits(20)])
    data = bytes(r.getrandbits(8) for _ in range(r.randrange(8, 64)))
    scratch_size = r.getrandbits(20)
    name = r.choice([b"emblem_0", b"motd_image", b"playercard"]) + b"\0"
    desc = struct.pack("<11I", iw, ih, 1, 1, 87, 1, 0, 0, 8, 0, r.getrandbits(4))

    def setup(w_):
        M["m"] = m = w_.m

        def log(*a):
            m.observed.append(a)

        def register(mu):
            log("Image_Register", m.read_cstr(mu.reg_read(UC_X86_REG_RCX)), mu.reg_read(UC_X86_REG_RDX) & 0xFF,
                mu.reg_read(UC_X86_REG_R8) & MASK32)
            return IMAGE

        def info(mu):
            sp = mu.reg_read(UC_X86_REG_RSP)
            comp = struct.unpack("<Q", _u(mu, sp + 0x28, 8))[0]
            log("info", _u(mu, mu.reg_read(UC_X86_REG_RCX), len(data)), mu.reg_read(UC_X86_REG_RDX) & MASK32)
            if ok:
                mu.mem_write(mu.reg_read(UC_X86_REG_R8), struct.pack("<i", w))
                mu.mem_write(mu.reg_read(UC_X86_REG_R9), struct.pack("<i", h))
                mu.mem_write(comp, struct.pack("<i", 4))
            return 1 if ok else 0

        def scratch(mu):
            log("scratch", mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & MASK32)
            return 0

        def unscratch(mu):
            log("unscratch")
            return 0

        def decode(mu):
            sp = mu.reg_read(UC_X86_REG_RSP)
            rest = struct.unpack("<7I", b"".join(_u(mu, sp + 0x28 + 8 * i, 4) for i in range(7)))
            cbs = struct.unpack("<QQ", _u(mu, sp + 0x28 + 8 * 7, 16))
            dest = mu.reg_read(UC_X86_REG_R8)
            log("decode", _u(mu, mu.reg_read(UC_X86_REG_RCX), len(data)), mu.reg_read(UC_X86_REG_RDX) & MASK32,
                dest == M.get("block"), mu.reg_read(UC_X86_REG_R9) & MASK32, rest, *cbs)  # code pointers top-level:
            # run.py maps the reconstruction's thunks to the original addresses there
            if dest == M.get("block"):
                mu.mem_write(dest, bytes((i * 13 + 5) & 0xFF for i in range(min(pitch * ih, 0x4000))))
            return decoded

        def lock(mu):
            log("R_LockImmediateContextWithPumpOnMain")
            return 0

        FAKES_NOW.update(zip(FAKE_NAMES, (register, info, scratch, unscratch, decode, lock)))

        def get_desc(call):
            call.write(call.arg(0), desc)

        def create(call):
            log("CreateTexture2D.desc", _u(call.mu, call.arg(0), 0x2C), call.arg(1))
            call.out_object(2, RES)
            return 0

        def map_(call):
            block = call.model.alloc(b"\xAB" * (pitch * ih), call.mu)
            M["block"] = block
            call.mu.mem_write(call.arg(4), struct.pack("<QII", block, pitch, pitch * ih))
            return 0

        def unmap(call):
            log("Unmap.data", _u(call.mu, M["block"], pitch * ih))
            return 0

        model = ComModel({(RES, 10 * 8): "p", (DEVICE, 5 * 8): "ppp", (CTX, 14 * 8): "piiip", (CTX, 15 * 8): "pi",
                          (CTX, 47 * 8): "pp", (RES, 2 * 8): ""},
                         {(RES, 10 * 8): get_desc, (DEVICE, 5 * 8): create, (CTX, 14 * 8): map_,
                          (CTX, 15 * 8): unmap})
        model.install(m)
        w_.u64(va("dx") + DX_DEVICE, model.new(DEVICE))
        w_.u64(va("dx") + DX_CONTEXT, model.new(CTX))
        image = bytearray(0x68)
        struct.pack_into("<Q", image, 0, model.new(RES))
        struct.pack_into("<HH", image, 0x2C, iw, ih)
        assert w_.alloc(bytes(image)) == IMAGE
        M.pop("block", None)
    return {"args": [name, data, len(data), 0x00600000 - 0x1000, scratch_size], "setup": setup}


FAKE_NAMES = ("?Image_Register@@YAPEAUGfxImage@@PEBDEH@Z", "?sub_140699D30@@YAHPEBXHPEAH11@Z",
              "?sub_14069A6E0@@YAXPEAXH@Z", "?sub_140699D10@@YAXXZ",
              "?sub_14069A620@@YAPEAXPEBXHPEAXHHHHHIHHP6AXXZ2@Z", "?R_LockImmediateContextWithPumpOnMain@@YAXXZ")
FAKES_NOW = {}


def _dispatch(name):
    def run(mu):
        return FAKES_NOW[name](mu)
    return run


def case(symbol, seed, make, n, ret="void"):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": {n_: _dispatch(n_) for n_ in FAKE_NAMES},
            "inputs": [make(r) for _ in range(n)]}


CASES = [case("?sub_140514F40@@YA_NPEBDPEBXHPEAXH@Z", 0x4F40, _input, 150, ret="char")]
