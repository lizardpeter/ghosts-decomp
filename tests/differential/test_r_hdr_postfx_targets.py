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


# ---- R_InitRenderTargets_PC: every render target, then the driver hints ---------------------------------------------

HINT_END = 75


def _rec_simple(name, sig, result=0):
    """A fake logging its integer arguments (i 32-bit, w 16-bit, q 64-bit, r render target) and returning result."""
    def run(mu):
        regs = [mu.reg_read(r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9)]
        vals = []
        for i, c in enumerate(sig):
            v = regs[i] if i < 4 else _stack(mu, i)
            vals.append(v & 0xFFFFFFFF if c == "i" else v & 0xFFFF if c == "w" else _rt(v) if c == "r" else v)
        M["m"].observed.append((name, *vals))
        return result() if callable(result) else result
    return run


def _pc_input(r):
    minimal = r.random() < 0.15
    width = r.choice([1920, 1280, 1366, 3840, 1, 0, 19, 39, 41, r.randrange(1, 5000)])
    height = r.choice([1080, 720, 768, 2160, 1, 0, 19, 21, r.randrange(1, 5000)])
    display = (r.choice([1920, 1, 0, 2560]), r.choice([1080, 1, 0, 1440]))
    omit = r.choice([0, 0, 4, 8, 1, 9, 0xF, 0xFF])
    tiles = (r.choice([256, 512, 1024, 0x8001]), r.choice([128, 256, 0x4001]))
    msaa = r.choice([0, 0, 2, 4])
    depth = r.random() < 0.4
    hinted = {i: (r.random() < 0.7, r.random() < 0.8, r.random() < 0.8) for i in range(HINT_END + 2)
              for _ in [0] if r.random() < 0.6}
    images = {i: r.getrandbits(40) << 4 for i in hinted}

    def setup(w):
        M["m"] = w.m
        model = ComModel({(VIEW, 1 * 8): "", (VIEW, 2 * 8): ""}, {})
        model.install(w.m)
        vc = va("vidConfig")
        w.u32(vc, width)
        w.u32(vc + 4, height)
        w.u32(vc + 8, display[0])
        w.u32(vc + 0xC, display[1])
        w.write(vc + 0x10, bytes([omit]))
        w.write(vc + 0x12, struct.pack("<HH", tiles[1], tiles[0]))
        w.write(va("g_allocateMinimalResources"), bytes([minimal]))
        w.u32(va("unk_14A3852BC"), msaa)
        w.u64(va("unk_14A3852C8"), model.new(VIEW) if depth else 0)
        rts = va("gfxRenderTargets")
        for i, (color, image, resource) in hinted.items():
            for state in range(2):
                img = w.alloc(struct.pack("<Q", (images[i] + state * 0x40) if resource else 0) + bytes(0x60))
                w.u64(rts + i * RT_SIZE + state * 0x20, img if image else 0)
                w.u64(rts + i * RT_SIZE + state * 0x20 + 8, 0x7700 + i if color else 0)
    return {"args": [], "setup": setup}


_counter = {"n": 0}


def _next_image():
    _counter["n"] += 1
    return 0x6600_0000 + 0x100 * _counter["n"]


def _reset_counter(fn):
    def run(mu):
        _counter["n"] = 0
        return fn(mu)
    return run


CASES += [case("?R_InitRenderTargets_PC@@YAXXZ", 0x509D0, _pc_input, 120, fakes={
    "?R_InitFrameBufferRenderTarget@@YA?AW4DXGI_FORMAT@@XZ": _reset_counter(_rec_simple("R_InitFrameBufferRenderTarget", "", 87)),
    "?R_InitRenderTargetImage@@YAXHGG_KW4DXGI_FORMAT@@W4RenderTargetUsage@@PEAUGfxRenderTarget@@@Z":
        _rec("R_InitRenderTargetImage"),
    "?R_InitFullscreenRenderTargetImage@@YAXHW4FullscreenType@@H_KW4DXGI_FORMAT@@W4RenderTargetUsage@@PEAUGfxRenderTarget@@@Z":
        _rec("R_InitFullscreenRenderTargetImage"),
    "?R_InitDepthOrStencilViewImage@@YAPEAUGfxImage@@HPEAUGfxRenderTarget@@W4DXGI_FORMAT@@W4GfxMSAAState@@@Z":
        _rec_simple("R_InitDepthOrStencilViewImage", "irii", _next_image),
    "?R_InitHDRPostFXRenderTargets@@YAXXZ": _rec_simple("R_InitHDRPostFXRenderTargets", ""),
    "?R_InitPIPRenderTargets@@YAXGG@Z": _rec_simple("R_InitPIPRenderTargets", "ww"),
    "?R_CreateDepthStencilSurface@@YAPEAUID3D11DepthStencilView@@IPEAPEAUID3D11ShaderResourceView@@@Z":
        _rec_simple("R_CreateDepthStencilSurface", "iq", 0x5D5D0),
    "?sub_140631780@@YA_NPEAUID3D11Device@@PEAUID3D11Buffer@@@Z": _rec_simple("sub_140631780", "qq", 1),
    "?sub_1406316F0@@YA_NPEAUID3D11Device@@PEAUID3D11Resource@@@Z": _rec_simple("sub_1406316F0", "qq", 1),
})]
