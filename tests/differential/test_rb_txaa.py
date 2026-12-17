"""Differential cases for the TXAA resolve against the Store build: sub_14067B4D0 (gfx_d3d/rb_txaa.cpp).

The view (passed by pointer) has random rotation rows, projection and origin; MatrixMultiply44, MatrixTranspose44
and sub_140661F50 run as the original's. The render target id is random; that target's and target 74's images and
views are random values or model resources. The TXAA library's resolve is a stub at a fixed address (the function
pointer is set to it) whose hook logs all fifteen arguments, the two matrices by content; it may overwrite the
matrix it is given, which the function then keeps as the previous one. sub_140623CF0 is faked (a mode), and the
r_txaa dvars, r_multiGPU, the vendor check (R_IsReallyNvidiaGPU, faked) and the NVAPI calls (faked, the handle
lookup succeeding or not) are random. CopyResource and R_ClearAllPixelTextures are compared.
"""
import random
import struct

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import (UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9,
                               UC_X86_REG_RSP)

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, DEVICE, RES = "ID3D11DeviceContext", "ID3D11Device", "ID3D11Resource"
RT_SIZE, RT74 = 0x50, 74
RESOLVE_STUB = 0x003F0000  # in the harness's HEAP, past any buffer argument

M = {}


def _f(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def _on_resolve(mu, address, size, m):
    if address != RESOLVE_STUB or "resolve" not in M:
        return
    M["resolve"](mu)


def _input(r):
    view = bytearray(0x110)
    struct.pack_into("<32f", view, 0, *(_f(r.uniform(-2, 2)) for _ in range(32)))
    struct.pack_into("<3f", view, 0x100, *(_f(r.uniform(-5000, 5000)) for _ in range(3)))
    rt = r.choice([3, 4, 5, 6, 20, 27, 74])
    mode = r.choice([0, 1, 2, 3, 5, 5])
    dvars = (r.choice([0, 1]), _f(r.uniform(0, 1)), _f(r.uniform(0, 64)), _f(r.uniform(0, 64)), r.choice([0, 1]))
    nvidia = r.choice([0, 1])
    handle_ok = r.choice([0, 0, 0xFFFFFFFB])
    overwrite = r.random() < 0.3
    size = (r.choice([1920, 1280, 0x80000001]), r.choice([1080, 720]))
    previous = struct.pack("<16f", *(_f(r.uniform(-3, 3)) for _ in range(16)))
    shader_views = [r.getrandbits(40) << 3 for _ in range(2)]

    def setup(w):
        M["m"] = m = w.m

        def log(*a):
            m.observed.append(a)

        def resolve(mu):
            sp = mu.reg_read(UC_X86_REG_RSP)
            stack = struct.unpack("<11Q", bytes(mu.mem_read(sp + 0x28, 0x58)))
            floats = [struct.unpack("<f", struct.pack("<I", s & 0xFFFFFFFF))[0] for s in stack[3:9]]
            log("resolve", mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX), mu.reg_read(UC_X86_REG_R8),
                mu.reg_read(UC_X86_REG_R9), stack[0], stack[1], stack[2] & 0xFFFFFFFF, *floats,
                bytes(mu.mem_read(stack[9], 64)), stack[10], bytes(mu.mem_read(stack[10], 64)))
            if overwrite:
                mu.mem_write(stack[9], bytes(range(64)))
            mu.reg_write(UC_X86_REG_RAX, 0)

        M["resolve"] = resolve
        if not getattr(m, "_txaa_hook", False):
            m.mu.hook_add(UC_HOOK_CODE, _on_resolve, user_data=m, begin=RESOLVE_STUB, end=RESOLVE_STUB)
            m._txaa_hook = True
        m.mu.mem_write(RESOLVE_STUB, b"\xc3")

        def simple(name, ret, n=0):
            def run(mu):
                regs = [mu.reg_read(x) for x in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8)][:n]
                log(name, *regs)
                return ret
            return run

        def get_handle(mu):
            log("NvAPI_D3D_GetObjectHandleForResource", mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX))
            mu.mem_write(mu.reg_read(UC_X86_REG_R8), struct.pack("<Q", 0x4A4A0000))
            return handle_ok

        FAKES_NOW.update({
            "?sub_140623CF0@@YAHXZ": simple("sub_140623CF0", mode),
            "?R_IsReallyNvidiaGPU@@YA_NXZ": simple("R_IsReallyNvidiaGPU", nvidia),
            "NvAPI_D3D_GetObjectHandleForResource": get_handle,
            "NvAPI_D3D_BeginResourceRendering": simple("NvAPI_D3D_BeginResourceRendering", 0, 3),
            "NvAPI_D3D_EndResourceRendering": simple("NvAPI_D3D_EndResourceRendering", 0, 3),
            "?R_ClearAllPixelTextures@@YAXPEAUGfxCmdBufState@@@Z": simple("R_ClearAllPixelTextures", 0, 1),
        })
        model = ComModel({(CTX, 47 * 8): "pp"}, {})
        model.install(m)
        w.u64(va("dx") + 0x08, model.new(DEVICE))
        w.u64(va("dx") + 0x10, model.new(CTX))
        w.u64(va("unk_140CFC920"), RESOLVE_STUB)
        w.write(va("unk_14BACB5A0"), previous)
        w.u64(va("unk_14A3852E0"), 0x5E5E0000)
        for name, value in zip(("r_txaaDebug", "r_txaaDepthRange", "r_txaaLimitPixels1", "r_txaaLimitPixels2",
                                "r_multiGPU"), dvars):
            data = bytes([value]) + bytes(3) if isinstance(value, int) else struct.pack("<f", value)
            w.u64(va(name), w.alloc(bytes(0x10) + data + bytes(0x2C)))
        rts = va("gfxRenderTargets")
        for i, views in ((rt, shader_views), (RT74, shader_views[::-1])):
            images = [w.alloc(struct.pack("<QQ", model.new(RES), v) + bytes(0x58)) for v in views]
            w.u64(rts + i * RT_SIZE, images[0])
            w.u64(rts + i * RT_SIZE + 0x08, 0x6100 + i)
            w.u64(rts + i * RT_SIZE + 0x20, images[1])
        w.u32(rts + rt * RT_SIZE + 0x40, size[0])
        w.u32(rts + rt * RT_SIZE + 0x44, size[1])
    return {"args": [0x1234, bytes(view), rt], "setup": setup}


FAKES_NOW = {}
FAKE_NAMES = ("?sub_140623CF0@@YAHXZ", "?R_IsReallyNvidiaGPU@@YA_NXZ", "NvAPI_D3D_GetObjectHandleForResource",
              "NvAPI_D3D_BeginResourceRendering", "NvAPI_D3D_EndResourceRendering",
              "?R_ClearAllPixelTextures@@YAXPEAUGfxCmdBufState@@@Z")


def _dispatch(name):
    def run(mu):
        return FAKES_NOW[name](mu)
    return run


def case(symbol, seed, make, n, ret="void"):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": {n_: _dispatch(n_) for n_ in FAKE_NAMES},
            "inputs": [make(r) for _ in range(n)]}


CASES = [case("?sub_14067B4D0@@YAXPEAXPEBUGfxTXAAView@@H@Z", 0xB4D0, _input, 200)]
