"""Differential cases for the back end's frame end against the Store build: sub_140670450 (gfx_d3d/rb_backend.cpp).

backEndData points at a block holding only the fields from +0x150C00 on: the issue state's drawType (present or
not) and finishReady, the two debug view flags and the 2D command list (none, empty, or a few RB_ClearScreenCmd /
RB_ClearScissorCmd commands, faked: they log themselves and step over their bytes). Every callee is a logged fake:
R_SetRenderTargetSize writes a random target size into the source (so pixelAspect shows), sub_140679040 takes the
lock when the state draws on the immediate context as the real one does, R_CmdBufSet2D sets the 2D view mode as the real one does, the viewports and the
stretch pic's floats are logged by value. vidConfig's letterbox flag and window aspect, the frame buffer's image and size, tess's vertex
count, the state's device (the immediate context or another) and index buffer are random; OMGetRenderTargets hands
out views or NULLs, and the clears and releases are compared. dx's lock count and the source and state globals are
compared as image globals.
"""
import random
import struct

from unicorn.x86_const import (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RSP,
                               UC_X86_REG_XMM1, UC_X86_REG_XMM2, UC_X86_REG_XMM3)

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, VIEW = "ID3D11DeviceContext", "ID3D11View"
DATA_BASE = 0x150C00
RT_SIZE = 0x50
SOURCE_RT_WIDTH, SOURCE_RT_HEIGHT = 0x2CE4, 0x2CE8
SOURCE_VIEW_MODE = 0x2C84
TESS_VERTEX_COUNT = 0x22A94C
CMD_IDS = (5, 8)  # RB_ClearScreenCmd, RB_ClearScissorCmd

M = {}


def _f(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def _bits(mu, reg):
    return mu.reg_read(reg) & 0xFFFFFFFF


def _input(r):
    draw_type = r.choice([1, 2, 3, 2])
    finish = r.choice([0, 1, 1, 1])
    debug = (r.choice([0, 0, 1]), r.choice([0, 0, 1]))
    commands = r.choice([None, [], [r.choice(CMD_IDS) for _ in range(r.randint(1, 5))]])
    letterbox = r.choice([0, 1])
    aspect = _f(r.uniform(0.5, 3))
    target_size = (r.randint(1, 4000), r.randint(1, 3000))
    rt1 = (r.getrandbits(40) << 3, r.randint(1, 4000), r.randint(1, 3000))
    vertex_count = r.choice([0, 0, r.randint(1, 100)])
    immediate = r.choice([True, True, False])
    index_buffer = r.choice([0, r.getrandbits(40) << 3])
    views = (r.choice([True, False]), r.choice([True, False]))

    def setup(w):
        M["m"] = m = w.m

        def log(*a):
            m.observed.append(a)

        def simple(name, regs=()):
            def run(mu):
                log(name, *(mu.reg_read(x) for x in regs))
                return 0
            return run

        def size(mu):
            source, target = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF
            log("R_SetRenderTargetSize", source, target)
            mu.mem_write(source + SOURCE_RT_WIDTH, struct.pack("<ii", *target_size))
            return 0

        def set_target(mu):
            log("R_SetRenderTarget", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RCX), 16)),
                mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF)
            return 0

        def begin_state(mu):
            state = mu.reg_read(UC_X86_REG_RCX)
            log("sub_140679040", state)
            device = struct.unpack("<Q", bytes(mu.mem_read(state, 8)))[0]
            if device == struct.unpack("<Q", bytes(mu.mem_read(va("dx") + 0x10, 8)))[0]:
                count = struct.unpack("<i", bytes(mu.mem_read(va("dx") + 0x18, 4)))[0]
                mu.mem_write(va("dx") + 0x18, struct.pack("<i", count + 1))
            return 0

        def game_time(mu):
            log("R_SetGameTime", mu.reg_read(UC_X86_REG_RCX), _bits(mu, UC_X86_REG_XMM1))
            return 0

        def viewport_call(name, count):
            def run(mu):
                regs = (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8)
                values = [mu.reg_read(regs[0])]
                values += [bytes(mu.mem_read(mu.reg_read(x), 16)) for x in regs[1:1 + count]]
                log(name, *values)
                return 0
            return run

        def set_2d(mu):
            source = mu.reg_read(UC_X86_REG_RCX)
            log("R_CmdBufSet2D", source, bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RDX), 16)))
            mu.mem_write(source + SOURCE_VIEW_MODE, struct.pack("<i", 2))  # VIEW_MODE_2D, as the real one sets
            return 0

        def stretch(mu):
            sp = mu.reg_read(UC_X86_REG_RSP)
            stack = struct.unpack("<7Q", bytes(mu.mem_read(sp + 0x28, 0x38)))
            log("RB_DrawStretchPic", mu.reg_read(UC_X86_REG_RCX), _bits(mu, UC_X86_REG_XMM1),
                _bits(mu, UC_X86_REG_XMM2), _bits(mu, UC_X86_REG_XMM3), *(s & 0xFFFFFFFF for s in stack))
            return 0

        def command(name):
            def run(mu):
                state = mu.reg_read(UC_X86_REG_RCX)
                cmd = struct.unpack("<Q", bytes(mu.mem_read(state, 8)))[0]
                ident, count = struct.unpack("<HH", bytes(mu.mem_read(cmd, 4)))
                log(name, cmd - M["cmds"], ident, count)
                mu.mem_write(state, struct.pack("<Q", cmd + count))
                return 0
            return run

        M["fakes_state"] = {
            "?R_ProcessWorkerCmdsWithTimeout@@YAXP6AHXZH@Z":
                simple("R_ProcessWorkerCmdsWithTimeout", (UC_X86_REG_RCX, UC_X86_REG_RDX)),
            "?sub_14067C580@@YAXXZ": simple("sub_14067C580"),
            "?R_InitCmdBufSourceState@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxCmdBufInput@@I@Z":
                simple("R_InitCmdBufSourceState", (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8)),
            "?sub_140679040@@YAXPEAUGfxCmdBufState@@@Z": begin_state,
            "?R_SetRenderTargetSize@@YAXPEAUGfxCmdBufSourceState@@W4GfxRenderTargetId@@@Z": size,
            "?R_SetRenderTarget@@YAXUGfxCmdBufContext@@W4GfxRenderTargetId@@@Z": set_target,
            "?RB_InitSceneViewport@@YAXXZ": simple("RB_InitSceneViewport"),
            "?R_SetGameTime@@YAXPEAUGfxCmdBufSourceState@@M@Z": game_time,
            "?RB_EndTessSurface@@YAXXZ": simple("RB_EndTessSurface"),
            "?R_CmdBufSet2D@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxViewport@@@Z": set_2d,
            "?R_SetViewportAndScissorSeparate@@YAXPEAUGfxCmdBufState@@PEBUGfxViewport@@1@Z":
                viewport_call("R_SetViewportAndScissorSeparate", 2),
            "?R_UpdateViewport@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxViewport@@@Z":
                viewport_call("R_UpdateViewport", 1),
            "?RB_DrawStretchPic@@YAXPEBUMaterial@@MMMMMMMMIW4GfxPrimStatsTarget@@@Z": stretch,
            "?R_ClearAllStreamSources@@YAXPEAUGfxCmdBufPrimState@@@Z":
                simple("R_ClearAllStreamSources", (UC_X86_REG_RCX,)),
            "?R_ShutdownCmdBufState@@YAXPEAUGfxCmdBufState@@@Z": simple("R_ShutdownCmdBufState", (UC_X86_REG_RCX,)),
            "?RB_ClearScreenCmd@@YAXPEAUGfxRenderCommandExecState@@@Z": command("RB_ClearScreenCmd"),
            "?RB_ClearScissorCmd@@YAXPEAUGfxRenderCommandExecState@@@Z": command("RB_ClearScissorCmd"),
        }
        FAKES_NOW.update(M["fakes_state"])

        def get_targets(call):
            rtv = call.model.new(VIEW, call.mu) if views[0] else 0
            dsv = call.model.new(VIEW, call.mu) if views[1] else 0
            call.mu.mem_write(call.arg(1), struct.pack("<Q", rtv))
            call.mu.mem_write(call.arg(2), struct.pack("<Q", dsv))
            return 0

        model = ComModel({(CTX, 89 * 8): "ipp", (CTX, 50 * 8): "pp", (CTX, 53 * 8): "pifb", (CTX, 19 * 8): "pii",
                          (VIEW, 2 * 8): ""},
                         {(CTX, 89 * 8): get_targets}, {(CTX, 50 * 8): {1: 16}})
        model.install(m)
        context = model.new(CTX)
        w.u64(va("dx") + 0x10, context)
        w.u64(va("gfxCmdBufState"), context if immediate else model.new(CTX))
        w.u64(va("gfxCmdBufState") + 8, index_buffer)

        block = bytearray(0x900)
        struct.pack_into("<I", block, 0x151448 - DATA_BASE, draw_type)
        struct.pack_into("<i", block, 0x151460 - DATA_BASE, finish)
        struct.pack_into("<ii", block, 0x150CEC - DATA_BASE, *debug)
        base = w.alloc(bytes(block))
        if commands is not None:
            data = b""
            for ident in commands:
                count = 4 + 4 * (ident % 3)
                data += struct.pack("<HH", ident, count) + bytes(count - 4)
            M["cmds"] = cmds = w.alloc(data + b"\0\0\0\0")
            w.u64(base + 0x150D10 - DATA_BASE, cmds)
        w.u64(va("backEndData"), base - DATA_BASE)
        w.write(va("vidConfig") + 0x11, bytes([letterbox]))
        w.write(va("vidConfig") + 0x2C, struct.pack("<f", aspect))
        rts = va("gfxRenderTargets") + RT_SIZE
        w.u64(rts, rt1[0])
        w.write(rts + 0x40, struct.pack("<II", rt1[1], rt1[2]))
        w.u32(va("tess") + TESS_VERTEX_COUNT, vertex_count)
        w.u64(va("unk_14A34B568"), 0x7A7A0000)
    return {"args": [], "setup": setup}


FAKE_NAMES = ("?R_ProcessWorkerCmdsWithTimeout@@YAXP6AHXZH@Z", "?sub_14067C580@@YAXXZ",
              "?R_InitCmdBufSourceState@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxCmdBufInput@@I@Z",
              "?sub_140679040@@YAXPEAUGfxCmdBufState@@@Z",
              "?R_SetRenderTargetSize@@YAXPEAUGfxCmdBufSourceState@@W4GfxRenderTargetId@@@Z",
              "?R_SetRenderTarget@@YAXUGfxCmdBufContext@@W4GfxRenderTargetId@@@Z", "?RB_InitSceneViewport@@YAXXZ",
              "?R_SetGameTime@@YAXPEAUGfxCmdBufSourceState@@M@Z", "?RB_EndTessSurface@@YAXXZ",
              "?R_CmdBufSet2D@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxViewport@@@Z",
              "?R_SetViewportAndScissorSeparate@@YAXPEAUGfxCmdBufState@@PEBUGfxViewport@@1@Z",
              "?R_UpdateViewport@@YAXPEAUGfxCmdBufSourceState@@PEBUGfxViewport@@@Z",
              "?RB_DrawStretchPic@@YAXPEBUMaterial@@MMMMMMMMIW4GfxPrimStatsTarget@@@Z",
              "?R_ClearAllStreamSources@@YAXPEAUGfxCmdBufPrimState@@@Z",
              "?R_ShutdownCmdBufState@@YAXPEAUGfxCmdBufState@@@Z",
              "?RB_ClearScreenCmd@@YAXPEAUGfxRenderCommandExecState@@@Z",
              "?RB_ClearScissorCmd@@YAXPEAUGfxRenderCommandExecState@@@Z")
FAKES_NOW = {}


def _dispatch(name):
    def run(mu):
        return FAKES_NOW[name](mu)
    return run


def case(symbol, seed, make, n, ret="void"):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": {n_: _dispatch(n_) for n_ in FAKE_NAMES},
            "inputs": [make(r) for _ in range(n)]}


CASES = [case("?sub_140670450@@YAXXZ", 0x0450, _input, 200)]
