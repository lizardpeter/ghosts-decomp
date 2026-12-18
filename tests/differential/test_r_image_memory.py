"""Differential cases for 1401AFEA0 (gfx_d3d/r_image.cpp): the size of an image's texture from its type and
description, against the Store build.

The image's basemap is null or a COM model resource whose GetType (slot 7) reports a random dimension (1D, 2D, 3D,
or a buffer or unknown value) and whose GetDesc (slot 10) fills a random description. sub_1401AFD20, the size
computation, is faked: it logs its six arguments and returns a random 64-bit value, which the function must return.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RSP

from com import ComModel

STORE = "iw6mp64_MSStore_ship"
RES = "ID3D11Resource"
M = {}


def _size(mu):
    rsp = mu.reg_read(UC_X86_REG_RSP)
    stack = struct.unpack("<II", bytes(mu.mem_read(rsp + 0x28, 4)) + bytes(mu.mem_read(rsp + 0x30, 4)))
    M["m"].observed.append(("sub_1401AFD20", mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF,
                            mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF, mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF,
                            mu.reg_read(UC_X86_REG_R9) & 0xFFFFFFFF, *stack))
    return M["ret"]


def _input(r):
    has = r.random() < 0.9
    dimension = r.choice([2, 3, 4, 2, 3, 4, 0, 1, 5, r.getrandbits(32)])
    desc = bytes(r.getrandbits(8) for _ in range(0x2C))
    ret = r.getrandbits(64)

    def get_type(call):
        call.write(call.arg(0), struct.pack("<I", dimension))
        return 0

    def get_desc(call):
        call.write(call.arg(0), desc)
        return 0

    def setup(w):
        M["m"], M["ret"] = w.m, ret
        model = ComModel({(RES, 7 * 8): "p", (RES, 10 * 8): "p"}, {(RES, 7 * 8): get_type, (RES, 10 * 8): get_desc})
        model.install(w.m)
        texture = model.new(RES)
        w.u64(0x5A0000, texture if has else 0)
        w.write(0x5A0008, bytes(0x40))
    return {"args": [0x5A0000], "setup": setup}


r = random.Random(0xAFEA0)
CASES = [{"symbol": "?sub_1401AFEA0@@YA_KPEBUGfxImage@@@Z", "build": STORE, "ret": "int",
          "fakes": {"?sub_1401AFD20@@YA_KW4DXGI_FORMAT@@IIIII@Z": _size}, "inputs": [_input(r) for _ in range(120)]}]
