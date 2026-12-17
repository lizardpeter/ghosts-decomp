"""Differential cases for R_InitHDRPostFXRenderTargets against the Store build (gfx_d3d/r_rendertarget.cpp).

vidConfig's scene size (including sizes below 2 and odd ones, so every shift and the one-texel floor are reached),
vidConfig.omitRTFlags, r_nvidiaGPU (a dvar with the bool set or not) and the multisample count are random. The scene
target's depth-stencil view is a COM model object (its AddRef calls are compared); the HDR mip chains' base targets
hold random image pointers. R_InitRenderTargetImage, R_InitRenderTargetImageMipmap,
R_InitFullscreenRenderTargetImage and R_ShareRenderTarget are faked and record all their arguments (render targets
as ids), so the order, programs, sizes, formats, usages and targets are compared.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RSP

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
VIEW = "ID3D11View"
RT_SIZE = 0x50
SCENE, MIPMAP, R11_MIPMAP = 3, 35, 45

M = {}


def _stack(mu, i):
    return struct.unpack("<Q", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RSP) + 0x28 + 8 * (i - 4), 8)))[0]


def _rt(p):
    base = va("gfxRenderTargets")
    return ("rt", (p - base) // RT_SIZE) if base <= p < base + RT_SIZE * 400 else p


def _rec(name):
    def run(mu):
        regs = [mu.reg_read(r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9)]
        if name == "R_InitRenderTargetImage":  # (prog, width, height, flags, format, usage, target)
            entry = (regs[0] & 0xFFFFFFFF, regs[1] & 0xFFFF, regs[2] & 0xFFFF, regs[3], _stack(mu, 4) & 0xFFFFFFFF,
                     _stack(mu, 5) & 0xFFFFFFFF, _rt(_stack(mu, 6)))
        elif name == "R_InitFullscreenRenderTargetImage":  # (prog, screenType, picmip, flags, format, usage, target)
            entry = (regs[0] & 0xFFFFFFFF, regs[1] & 0xFFFFFFFF, regs[2] & 0xFFFFFFFF, regs[3],
                     _stack(mu, 4) & 0xFFFFFFFF, _stack(mu, 5) & 0xFFFFFFFF, _rt(_stack(mu, 6)))
        elif name == "R_InitRenderTargetImageMipmap":  # (prog, target, baseImage, format, mip)
            entry = (regs[0] & 0xFFFFFFFF, _rt(regs[1]), regs[2], regs[3] & 0xFFFFFFFF, _stack(mu, 4) & 0xFFFFFFFF)
        else:  # R_ShareRenderTarget(from, to)
            entry = (regs[0] & 0xFFFFFFFF, regs[1] & 0xFFFFFFFF)
        M["m"].observed.append((name, *entry))
        return 0
    return run


def _input(r):
    width = r.choice([1920, 1280, 1366, 3840, 1, 0, 2, 7, 129, 255, r.randrange(1, 5000)])
    height = r.choice([1080, 720, 768, 2160, 1, 0, 3, 9, 130, 255, r.randrange(1, 5000)])
    omit = r.choice([0, 0, 2, 1, 3, 0xFD, 0xFF])
    nvidia = r.choice([0, 1])
    msaa = r.choice([0, 0, 2, 4])
    images = (r.getrandbits(48), r.getrandbits(48))

    def setup(w):
        M["m"] = w.m
        model = ComModel({(VIEW, 1 * 8): ""}, {})
        model.install(w.m)
        w.u32(va("vidConfig"), width)
        w.u32(va("vidConfig") + 4, height)
        w.write(va("vidConfig") + 0x10, bytes([omit]))
        w.u64(va("r_nvidiaGPU"), w.alloc(bytes(0x10) + bytes([nvidia]) + bytes(0x2F)))
        w.u32(va("unk_14A3852BC"), msaa)
        rts = va("gfxRenderTargets")
        w.u64(rts + SCENE * RT_SIZE + 0x10, model.new(VIEW))
        w.u64(rts + MIPMAP * RT_SIZE, images[0])
        w.u64(rts + R11_MIPMAP * RT_SIZE, images[1])
    return {"args": [], "setup": setup}


def case(symbol, seed, make, n, ret="void", fakes=None):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": fakes or {}, "inputs": [make(r) for _ in range(n)]}


CASES = [case("?R_InitHDRPostFXRenderTargets@@YAXXZ", 0xF850, _input, 120, fakes={
    "?R_InitRenderTargetImage@@YAXHGG_KW4DXGI_FORMAT@@W4RenderTargetUsage@@PEAUGfxRenderTarget@@@Z":
        _rec("R_InitRenderTargetImage"),
    "?R_InitFullscreenRenderTargetImage@@YAXHW4FullscreenType@@H_KW4DXGI_FORMAT@@W4RenderTargetUsage@@PEAUGfxRenderTarget@@@Z":
        _rec("R_InitFullscreenRenderTargetImage"),
    "?R_InitRenderTargetImageMipmap@@YAXHPEAUGfxRenderTarget@@PEAUGfxImage@@W4DXGI_FORMAT@@H@Z":
        _rec("R_InitRenderTargetImageMipmap"),
    "?R_ShareRenderTarget@@YAXW4GfxRenderTargetId@@0@Z": _rec("R_ShareRenderTarget"),
})]
