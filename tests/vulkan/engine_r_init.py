"""R_CreateDevice in the Vulkan build (enhanced/gfx_vk/r_init.cpp).

What must hold:
- GfxVk_Init gets the window from the window parameters, the display size, no validation and no v-sync; then the
  immediate context is made (GfxVk_CreateImmediateContext);
- a renderer that can't start, or whose immediate context can't be made, is a fatal error (Com_Error with
  ERR_FATAL), as a missing DX11 adapter is;
- the engine's Direct3D slots hold the renderer's objects: dx.d3d11device &gfxVkEngineDevice, dx.immediateContext
  &gfxVkImmediateContext, dx.windows[0].swapChain &gfxVkEngineSwapChain (enhanced/gfx_vk/vk_renderer.h), and a
  stray Direct3D call on one of them is reported fatally (gfxVkStrayCall);
- the feature level is 11_0, there is no MSAA, r_rendererInUse is set to 2 then 0 as the faithful code does,
  r_amdGPU only for AMD's PCI vendor ids, r_multiGPU off;
- the immediate context's mutex is created, the device-created flag set and deviceLost cleared; it returns true.
"""
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX
from syms import va
from win32_display import MUTEX, Display

GFXVK_INIT = "?GfxVk_Init@@YA_NPEBUGfxVkInitParms@@@Z"
IMMEDIATE = "?GfxVk_CreateImmediateContext@@YA_NXZ"
COM_ERROR = "?Com_Error@@YAXW4errorParm_t@@PEBDZZ"
SET_INT = "?Dvar_SetInt@@YAXPEBUdvar_t@@H@Z"
SET_BOOL = "?Dvar_SetBool@@YAXPEBUdvar_t@@_N@Z"
CLEAR_7D70 = "?sub_1401B0030@@YAXXZ"
VENDOR_ID = 0x30          # GfxVkContext::properties.vendorID (static_asserts in enhanced/gfx_vk/r_init.cpp)
DX = {"device": 0x08, "context": 0x10, "featureLevel": 0x38, "mutex": 0x3B68, "multiSample": 0x7C9C,
      "lost": 0x7CC8, "swapChain": 0x7CE0}
HWND = 0x10010


def _run(env, vendor, init_ok, size=(2560, 1440), immediate_ok=True):
    calls = []
    gfxvk = env.data("gfxVk")

    def init(mu):
        parms = mu.reg_read(UC_X86_REG_RCX)
        window, extension, width, height, validation, vsync = struct.unpack("<QQII??", bytes(mu.mem_read(parms, 26)))
        calls.append(("GfxVk_Init", window, extension, width, height, validation, vsync))
        mu.mem_write(gfxvk + VENDOR_ID, struct.pack("<I", vendor))
        return 1 if init_ok else 0

    def logged(name, regs):
        def run(mu):
            calls.append((name, *(mu.reg_read(r) for r in regs)))
            return 0
        return run

    def setup(w):
        display = Display(mutex=MUTEX)
        display.install(w.m)
        for name in ("r_rendererInUse", "r_amdGPU", "r_multiGPU"):
            w.u64(va(name), {"r_rendererInUse": 0x7100, "r_amdGPU": 0x7200, "r_multiGPU": 0x7300}[name])
        w.u64(va("dx") + DX["device"], 0x1111)
        w.u32(va("dx") + DX["multiSample"], 4)
        w.write(va("dx") + DX["lost"], b"\x01")

    parms = bytearray(0x40)
    struct.pack_into("<Q", parms, 0, HWND)
    struct.pack_into("<ii", parms, 0x2C, *size)
    def immediate(mu):
        calls.append(("GfxVk_CreateImmediateContext",))
        return 1 if immediate_ok else 0

    fakes = {GFXVK_INIT: init, IMMEDIATE: immediate, COM_ERROR: logged("Com_Error", (UC_X86_REG_RCX,)),
             SET_INT: logged("Dvar_SetInt", (UC_X86_REG_RCX, UC_X86_REG_RDX)),
             SET_BOOL: logged("Dvar_SetBool", (UC_X86_REG_RCX, UC_X86_REG_RDX)),
             CLEAR_7D70: logged("sub_1401B0030", ())}
    ret, bufs, writes, observed = env.call("?R_CreateDevice@@YA_NPEBUGfxWindowParms@@@Z", [bytes(parms)], ret="char",
                                           setup=setup, fakes=fakes)
    return ret, writes, calls, observed, gfxvk


def _value(writes, addr, width):
    return int.from_bytes(b"".join(writes.get(addr + i, b"\0") for i in range(width)), "little")


def _u64(writes, addr):
    return _value(writes, addr, 8)


def _u32(writes, addr):
    return _value(writes, addr, 4)


def test_create_device(env):
    ret, writes, calls, observed, gfxvk = _run(env, 0x10DE, True)
    assert ret == 1, ret
    assert calls[0] == ("GfxVk_Init", HWND, 0, 2560, 1440, False, False), calls[0]
    assert not any(c[0] == "Com_Error" for c in calls), calls
    dx = va("dx")
    assert calls[1] == ("GfxVk_CreateImmediateContext",), calls[1]
    assert _u64(writes, dx + DX["device"]) == env.data("gfxVkEngineDevice")
    assert _u64(writes, dx + DX["context"]) == env.data("gfxVkImmediateContext")
    assert _u64(writes, dx + DX["swapChain"]) == env.data("gfxVkEngineSwapChain")
    assert _u64(writes, env.data("gfxVkStrayCall")), "the stray-call report isn't set"
    assert _u32(writes, dx + DX["featureLevel"]) == 0xB000
    assert _u32(writes, dx + DX["multiSample"]) == 0
    assert writes.get(dx + DX["lost"]) == b"\0"
    assert _u64(writes, dx + DX["mutex"]) == MUTEX
    assert writes.get(va("unk_14A37D580")) == b"\1"
    sets = [c for c in calls if c[0].startswith("Dvar_")]
    assert sets == [("Dvar_SetInt", 0x7100, 2), ("Dvar_SetInt", 0x7100, 0), ("Dvar_SetBool", 0x7300, 0)], sets
    assert ("sub_1401B0030",) in calls


def test_amd(env):
    for vendor in (0x1002, 0x1022):
        ret, writes, calls, observed, gfxvk = _run(env, vendor, True)
        sets = [c for c in calls if c[0] == "Dvar_SetBool"]
        assert sets == [("Dvar_SetBool", 0x7200, 1), ("Dvar_SetBool", 0x7300, 0)], (vendor, sets)


def test_init_failure_is_fatal(env):
    ret, writes, calls, observed, gfxvk = _run(env, 0x10DE, False)
    errors = [c for c in calls if c[0] == "Com_Error"]
    assert errors and errors[0][1] == 0, calls  # ERR_FATAL
    assert calls.index(errors[0]) == 1, calls   # before anything else is set up


def test_immediate_context_failure_is_fatal(env):
    ret, writes, calls, observed, gfxvk = _run(env, 0x10DE, True, immediate_ok=False)
    errors = [c for c in calls if c[0] == "Com_Error"]
    assert errors and errors[0][1] == 0, calls
    assert calls.index(errors[0]) == 2, calls
