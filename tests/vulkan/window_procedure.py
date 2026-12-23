#!/usr/bin/env python3
"""The Vulkan build's window procedure, emulated in the built DLL (enhanced/gfx_vk/win_wndproc.cpp; Win32 is
modelled).

    python3 tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced --vulkan
    python3 tests/vulkan/window_procedure.py

What must hold: WM_USER (which RB_SwapBuffers posts after an activation) tells the input code whether the window has
the focus, releases the held keys, takes exclusive fullscreen with it and gives it back without it, minimizing the
window only when it had it; it reaches no Direct3D swap chain; every other message goes to the rebuilt original window
procedure unchanged.
"""
import importlib.util
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tests" / "enhanced"), str(ROOT / "tests" / "differential"), str(ROOT / "tools")]
spec = importlib.util.spec_from_file_location("enhanced_run", ROOT / "tests" / "enhanced" / "run.py")
run = importlib.util.module_from_spec(spec)
spec.loader.exec_module(run)
from unicorn.x86_const import (UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RAX, UC_X86_REG_RCX,  # noqa: E402
                               UC_X86_REG_RDX)

PROC = "?VkMainWndProc@@YA_JPEAUHWND__@@I_K_J@Z"
ORIGINAL = "?MainWndProc@@YA_JPEAUHWND__@@I_K_J@Z"
WINDOW, OTHER = 0x10001, 0x10002
WM_USER = 0x400
SCRATCH = 0x500000
DISPLAY_MODE = SCRATCH + 0xE000


def args(mu):
    return tuple(mu.reg_read(r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9))


def message(env, msg, focus=WINDOW, mode=1, show=1, hook=0, wparam=0, lparam=0, held=0):
    calls = []
    m = env.machine
    dx, wv = env.va("?dx@@3UDxGlobals@@A"), env.va("?g_wv@@3UWinVars_t@@A")

    def setup(w):
        w.write(dx + 0x7CCC, struct.pack("<i", 0))              # targetWindowIndex
        w.write(dx + 0x7CD8, struct.pack("<QQ", WINDOW, 0))     # windows[0]: hwnd, a null swap chain
        w.write(wv + 0x20, struct.pack("<4i", 5, 5, 5, 5))
        w.write(wv + 0x38, struct.pack("<Q", hook))
        w.write(env.va("?r_displayMode@@3PEBUdvar_t@@EB"), struct.pack("<Q", DISPLAY_MODE))
        w.write(DISPLAY_MODE + 0x10, struct.pack("<i", mode))

    def imported(name, value=0, fn=None):
        def call(mu):
            calls.append((name, args(mu)[:2]))
            if fn:
                fn(mu)
            mu.reg_write(UC_X86_REG_RAX, value)
        m.on_import("user32.dll!" + name, call)
    imported("GetFocus", focus)
    imported("GetWindowPlacement", 1,
             lambda mu: mu.mem_write(mu.reg_read(UC_X86_REG_RDX) + 8, struct.pack("<I", show)))
    for name in ("ShowWindow", "UnhookWindowsHookEx"):
        imported(name, 1)
    imported("DefWindowProcA", 77)

    def fake(name, value=None):
        def call(mu):
            calls.append((name, args(mu)))
            if value is not None:
                mu.reg_write(UC_X86_REG_RAX, value)
        return call
    result = env.call(PROC, [WINDOW, msg, wparam, lparam], "int64", setup=setup, fakes={
        ORIGINAL: fake("MainWndProc", 55), "?IN_Activate@@YAXH@Z": fake("IN_Activate"),
        "?Key_ClearStates@@YAXW4LocalClientNum_t@@@Z": fake("Key_ClearStates"),
        "?R_VkEnterFullscreen@@YA_NXZ": fake("enter fullscreen", 1), "?R_VkLeaveFullscreen@@YA_NXZ": fake("leave fullscreen", held),
        "?IN_TimeMessage@@YAXI_K_J@Z": lambda mu: None,
        "?sub_140535730@@YAXXZ": fake("became active")})
    written = result[2]

    def state(at):
        old = 5
        data = [written.get(wv + at + i) for i in range(4)]
        return old if data[0] is None else struct.unpack("<i", b"".join(data))[0]
    return result[0], calls, {"active": state(0x20), "minimized": state(0x24), "focus": state(0x28)}


def names(calls):
    return [c[0] for c in calls]


def activated(calls):
    found = [c[1][0] & 0xFFFFFFFF for c in calls if c[0] == "IN_Activate"]
    assert len(found) == 1, calls
    return found[0]


def test_focus_activates_the_input(env):
    value, calls, state = message(env, WM_USER)
    assert value == 77 and activated(calls) == 1 and state["focus"] == 1 and state["minimized"] == 0
    assert "Key_ClearStates" in names(calls) and "MainWndProc" not in names(calls)
    assert "ShowWindow" not in names(calls) and "UnhookWindowsHookEx" not in names(calls)


def test_lost_focus_deactivates_it(env):
    _, calls, state = message(env, WM_USER, focus=OTHER)
    assert activated(calls) == 0 and state["focus"] == 0 and state["active"] == 0
    assert "Key_ClearStates" in names(calls)


def test_the_window_stays_where_it_is(env):
    for focus in (WINDOW, OTHER):
        for mode in (0, 1, 2):
            _, calls, _ = message(env, WM_USER, focus=focus, mode=mode)
            assert "ShowWindow" not in names(calls), calls


def test_exclusive_fullscreen(env):
    _, calls, _ = message(env, WM_USER)
    assert "enter fullscreen" in names(calls) and "leave fullscreen" not in names(calls), calls
    _, calls, _ = message(env, WM_USER, focus=OTHER)
    assert "leave fullscreen" in names(calls) and "enter fullscreen" not in names(calls), calls
    _, calls, _ = message(env, WM_USER, focus=OTHER, held=1)
    assert [c[1] for c in calls if c[0] == "ShowWindow"] == [(WINDOW, 6)], calls  # SW_MINIMIZE


def test_minimized_window(env):
    _, calls, state = message(env, WM_USER, focus=OTHER, show=2)
    assert state["minimized"] == 1 and activated(calls) == 0


def test_keyboard_hook_is_removed(env):
    _, calls, _ = message(env, WM_USER, hook=0x1234)
    assert [c[1][0] for c in calls if c[0] == "UnhookWindowsHookEx"] == [0x1234]


def test_other_messages_go_to_the_original(env):
    for msg in (1, 3, 6, 7, 0x10, 0x100, 0x200, 0x3FF, 0x401):
        value, calls, _ = message(env, msg, wparam=12, lparam=34)
        assert value == 55 and calls == [("MainWndProc", (WINDOW, msg, 12, 34))], calls


def main():
    env = run.Env("enhanced-vulkan")
    failed = 0
    for name, test in sorted(globals().items()):
        if name.startswith("test_"):
            try:
                test(env)
                print("ok  ", name)
            except Exception as e:  # noqa: BLE001
                failed += 1
                print("FAIL", name, type(e).__name__, str(e)[:300])
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
