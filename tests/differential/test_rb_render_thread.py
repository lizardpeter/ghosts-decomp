"""Differential cases for the render thread's loop and its frame (gfx_d3d/rb_backend.cpp: RB_RenderThread, 140674970,
1406700E0) against the Store build.

RB_RenderThread never returns: after a random number of passes the fake of its wait sends it back to the harness instead
of into the loop. What it calls is faked and logged. The fakes change what the loop reads as other threads would: a
frame handed over, the main thread asking for the device, a loading screen's nesting counted down, the renderer
starting; setjmp returns a second time on some inputs, with the immediate context's lock held by the thread or not.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RSP

from harness import SENTINEL
from syms import va
from win32_display import CURRENT, THREAD_ID, Display, _ret, arg, logged_fake

STORE = "iw6mp64_MSStore_ship"
DATA = 0x14A3AE200  # a GfxBackEndData in s_backEndData
ISSUE = 0x151448
GLOB = "?r_glob@@3UGfxGlobals@@A"
STARTED, U4, U8, REMOTE, NOTIFY, NESTING, COUNT = 1, 4, 8, 0xC, 0x10, 0x14, 0x18


def _dvar(w, value):
    p = w.alloc(bytes(0x60))
    w.write(p + 0x10, struct.pack("<I", value))
    return p


def _leave(mu):
    mu.mem_write(mu.reg_read(UC_X86_REG_RSP), struct.pack("<Q", SENTINEL))


def _count_down(name, address, sig="", when=lambda v: True):
    """A logged fake that also counts an int of the program down to 0, as another thread would."""
    log = logged_fake(name, sig)

    def run(mu):
        log(mu)
        v = struct.unpack("<i", bytes(mu.mem_read(address(), 4)))[0]
        if v > 0 and when(v):
            CURRENT["m"]._emulated_write(address(), struct.pack("<i", v - 1))
    return run


def _thread_inputs(seed, n=300):
    r = random.Random(seed)
    out = []
    for _ in range(n):
        s = {
            "jumps": r.choice([0, 0, 0, 1, 2]), "passes": r.randint(1, 5), "smp": r.random() < 0.7,
            "backend": r.random() < 0.7, "started": r.choice([0, 1, 1, 1]), "nesting": r.choice([0, 0, 1, 2, 3]),
            "remote": r.choice([0, 0, 1]), "inFrame": r.choice([0, 1]), "lock": r.choice([0, 1, 2]),
            "mine": r.random() < 0.5, "frames": [r.choice([0, DATA, DATA + 0x645080]) for _ in range(30)],
            "finish": [r.choice([0, 0, 1]) for _ in range(12)], "u4": r.choice([0, 1, 5]),
        }
        left = {}

        def setup(w, s=s, left=left):
            Display().install(w.m)
            left.update(jumps=s["jumps"], passes=s["passes"], frames=list(s["frames"]), finish=list(s["finish"]))

            def setjmp(mu):
                w.m.observed.append(("import", "setjmp"))
                left["jumps"] -= 1
                _ret(mu, 1 if left["jumps"] >= 0 else 0)
            w.m.on_import("vcruntime140.dll!__intrinsic_setjmp", setjmp)
            glob = va(GLOB)
            w.write(glob + STARTED, bytes([s["started"]]))
            w.u32(glob + U4, s["u4"])
            w.write(glob + REMOTE, bytes([s["remote"]]))
            w.u32(glob + NESTING, s["nesting"])
            w.u32(va("unk_14BACB584"), s["inFrame"])
            w.u64(va("sys_smp_allowed"), _dvar(w, s["smp"]))
            w.u64(va("r_smp_backend"), _dvar(w, s["backend"]))
            dx = va("dx")
            held = s["mine"] and s["lock"]
            w.u32(dx + 0x18, s["lock"])
            w.u32(dx + 0x1C, THREAD_ID if held else 0xFFFFFFFF)
            w.u64(dx + 0x3B68, 0x4D00)

        def passed(mu, left=left):
            left["passes"] -= 1
            if left["passes"] < 0:
                _leave(mu)

        def workers(mu, passed=passed):
            wait = arg(mu, 0)
            CURRENT["m"].observed.append(("call", "R_ProcessWorkerCmdsWithTimeout", wait, arg(mu, 1) & 0xFFFFFFFF))
            paused = va("sub_14046F570")
            if wait != paused and CURRENT["m"].observed[-2:-1] != [("call", "sub_14046FB80")]:
                passed(mu)

        def idle(mu, passed=passed):
            CURRENT["m"].observed.append(("call", "sub_14046FF50"))
            passed(mu)

        def sleep(mu, left=left):
            CURRENT["m"].observed.append(("call", "Sys_Sleep", arg(mu, 0) & 0xFFFFFFFF))
            left["sleeps"] = left.get("sleeps", 0) + 1
            if left["sleeps"] % 3 == 0:
                CURRENT["m"]._emulated_write(va(GLOB) + STARTED, b"\1")
        nesting = lambda: va(GLOB) + NESTING
        out.append({"args": [1], "setup": setup, "fakes": {
            "?R_ProcessWorkerCmdsWithTimeout@@YAXP6AHXZH@Z": workers, "?sub_14046FF50@@YAXXZ": idle,
            "?Sys_Sleep@@YAXH@Z": sleep,
            "?Sys_GetValue@@YAPEAXH@Z": logged_fake("Sys_GetValue", "i", 0x500E00),
            "?Sys_CheckSuspendThread@@YAXXZ": logged_fake("Sys_CheckSuspendThread", ""),
            "?sub_14046F660@@YAXXZ": logged_fake("sub_14046F660", ""),
            "?sub_14046F720@@YAXXZ": logged_fake("sub_14046F720", ""),
            "?DB_StreamKickoff@@YAXXZ": _count_down("DB_StreamKickoff", nesting),
            "?SCR_UpdateScreen@@YAXXZ": lambda mu: CURRENT["m"].observed.append(
                ("call", "SCR_UpdateScreen", bytes(mu.mem_read(va(GLOB) + REMOTE, 8)))),
            "?sub_14046F320@@YAHXZ": logged_fake("sub_14046F320", "", lambda mu, left=left: left["finish"].pop(0)
                                                if left["finish"] else 0),
            "?sub_14046FB70@@YAXXZ": logged_fake("sub_14046FB70", ""),
            "?sub_14046FB80@@YAXXZ": logged_fake("sub_14046FB80", ""),
            "?sub_14046FFD0@@YAXXZ": logged_fake("sub_14046FFD0", ""),
            "?Sys_RenderCompleted@@YAXXZ": logged_fake("Sys_RenderCompleted", ""),
            "?Sys_RendererSleep@@YAPEAXXZ": logged_fake("Sys_RendererSleep", "", lambda mu, left=left: left["frames"].pop(0)
                                                       if left["frames"] else 0),
            "?sub_140674970@@YAXPEAUGfxBackEndData@@@Z": logged_fake("sub_140674970", "q"),
        }})
    return out


def _frame_inputs(seed, n=200):
    r = random.Random(seed)
    out = []
    for _ in range(n):
        s = {"type": r.randint(0, 3), "finish": r.choice([0, 1]), "lost": r.random() < 0.15, "deviceLost": r.random() < 0.2,
             "skip": r.random() < 0.2, "count": r.getrandbits(31), "scale": struct.pack("<f", r.choice([1.0, 0.5, 0.0]))}

        def setup(w, s=s):
            CURRENT["m"] = w.m
            w.u32(DATA + ISSUE, s["type"])
            w.u32(DATA + ISSUE + 0x18, s["finish"])
            w.u32(va("unk_14A37D568"), s["skip"])
            w.u32(va(GLOB) + COUNT, s["count"])
            w.write(va("dx") + 0x7CC8, bytes([s["deviceLost"]]))
            dvar = w.alloc(bytes(0x60))
            w.write(dvar + 0x10, s["scale"])
            w.u64(va("r_scaleViewport"), dvar)
            w.u64(va("unk_14BACB0C8"), 0x1111111122222222)
            w.u64(va("backEndData"), DATA + 0x645080)
        out.append({"args": [DATA], "setup": setup, "fakes": {
            name: logged_fake(name[1:].split("@")[0], sig, result) for name, sig, result in (
                ("?R_CheckLostDevice@@YA_NXZ", "", 0 if s["lost"] else 1), ("?sub_140693FC0@@YAHXZ", "", 0),
                ("?sub_1406029C0@@YAXH@Z", "i", None), ("?sub_140670A10@@YAXXZ", "", None),
                ("?sub_140670450@@YAXXZ", "", None), ("?Sys_RenderCompleted@@YAXXZ", "", None),
                ("?R_ProcessWorkerCmdsWithTimeout@@YAXP6AHXZH@Z", "qi", None), ("?sub_140632160@@YAXXZ", "", None),
                ("?RB_SwapBuffers@@YAXXZ", "", None), ("?sub_140632190@@YAXXZ", "", None))}})
    return out


CASES = [
    {"symbol": "?RB_RenderThread@@YAXI@Z", "build": STORE, "ret": "void", "inputs": _thread_inputs(0xA80)},
    {"symbol": "?sub_140674970@@YAXPEAUGfxBackEndData@@@Z", "build": STORE, "ret": "void", "inputs": _frame_inputs(0x970)},
    {"symbol": "?sub_1406700E0@@YAXPEAUGfxBackEndData@@@Z", "build": STORE, "ret": "void", "inputs": _frame_inputs(0x0E0)},
    {"symbol": "?sub_1406700D0@@YAHXZ", "build": STORE, "ret": "int", "inputs": [[]]},
]
