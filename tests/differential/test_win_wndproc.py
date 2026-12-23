"""Differential cases for the game window's procedure (win32/win_wndproc.cpp: MainWndProc, MapKey), what it calls to
quit and to follow the window across monitors (win32/win_main.cpp, gfx_d3d/r_init.cpp: sub_140632B70), against the
Store build.

Every message the procedure handles is sent with random parameters, and random others that must go straight to
DefWindowProcA. Windows is a model whose calls are logged (win32_display.py and the few here), the swap chain a COM
object (com.py), and the engine's functions are logged fakes (Sys_QueEvent, IN_*, Key_ClearStates, Dvar_*), so the
original and the reconstruction must make the same calls with the same arguments in the same order.
"""
import random
import struct

from com import ComModel
from syms import va
from win32_display import CURRENT, Display, Monitor, _ret, arg, logged_fake, s32, u32

STORE = "iw6mp64_MSStore_ship"
HWNDS = (0x10010, 0x10020)
DESKTOP = 0x20020
DX = "?dx@@3UDxGlobals@@A"
SWAP = "IDXGISwapChain"
MSG_WHEEL = 0xC0F1          # what RegisterWindowMessageA returned
HANDLED = [1, 2, 3, 6, 7, 8, 0x10, 0x1C, 0x7E, 0x100, 0x101, 0x102, 0x104, 0x105, 0x112, 0x20A, 0x218, 0x400,
           MSG_WHEEL]
MOUSE = [0x200, 0x201, 0x202, 0x204, 0x205, 0x207, 0x208, 0x20B, 0x20C]
OTHERS = [0, 4, 5, 9, 0xF, 0x11, 0x14, 0x1B, 0x1D, 0x7D, 0x7F, 0x103, 0x106, 0x111, 0x113, 0x1FF, 0x203, 0x206, 0x209,
          0x20D, 0x217, 0x219, 0x3FF, 0x401, 0xC0F0, 0xFFFFFFFF, MSG_WHEEL + 1]
DISPLAY_MODES = [0, 0, 0, 1, 2]


def _dvar(w, value, size=4):
    p = w.alloc(bytes(0x60))
    w.write(p + 0x10, (value & 0xFFFFFFFF).to_bytes(4, "little")[:size])
    return p


def _monitors(r):
    second = r.choice([None, (1920, 0, 4480, 1440), (-1280, -200, 0, 824)])
    out = [Monitor((0, 0, 1920, 1080), (0, 0, 1920, 1040), True)]
    if second:
        out.insert(r.choice([0, 1]), Monitor(second, second))
    return out


def _key_wparam(r):
    return r.choice([r.randint(1, 0x91), r.randint(1, 0x91), r.randint(0x60, 0x6F), 0, 0x91, 0x92, 0x93, 0xBA, 0xDE, 0xE2,
                     0xFF, 0x100000001, (1 << 64) - 1, 0x0D])


def _key_lparam(r):
    scan = r.choice([0x29, 0x1E, 0, r.getrandbits(8)])
    return (r.getrandbits(16) | scan << 16 | r.choice([0, 0, 1]) << 24 | r.getrandbits(7) << 25
            | r.choice([0, 0xFFFFFFFF << 32]))


def _wparam(r, msg):
    if msg in (0x100, 0x101, 0x104, 0x105):
        return _key_wparam(r)
    if msg == MSG_WHEEL:
        return r.choice([0, 1, 120, 0xFFFFFF88, 0x7FFFFFFF, 0x80000000, 120 << 32])
    if msg == 0x20A:
        return r.choice([0, 120, 0xFF88, 1, 0x7FFF, 0x8000]) << 16 | r.getrandbits(7) | r.choice([0, 1 << 32])
    if msg == 0x112:
        return r.choice([0xF140, 0xF140, 0xF100, 0xF020, 0x10000F140])
    if msg == 0x218:
        return r.choice([0, 1, 2, 4, 7, 1 << 32])
    if msg == 0x400:
        return r.choice([0, 0, 0, 1]) | r.choice([0, 0x10000])
    return r.choice([r.getrandbits(8), r.getrandbits(32), r.getrandbits(64)])


def _lparam(r, msg):
    if msg in (0x100, 0x101, 0x104, 0x105):
        return _key_lparam(r)
    if msg == 0x400:
        return r.choice([0, 1, 2, 4, 0x10001])
    return r.choice([r.getrandbits(32), (r.getrandbits(16) << 16) | r.getrandbits(16), r.getrandbits(64)])


def _state(r):
    """A window, its Windows and the dvars the procedure reads."""
    monitors = _monitors(r)
    mon = r.choice(monitors)
    size = (mon.rect[2] - mon.rect[0], mon.rect[3] - mon.rect[1])
    if r.random() < 0.3:
        size = (size[0], size[1] - r.choice([0, 1]))
    elif r.random() < 0.2:
        size = (size[0] - 1, size[1])
    at = r.choice([mon.rect[:2], (mon.rect[0] + 13, mon.rect[1] - 7)])
    window = (at[0], at[1], at[0] + size[0], at[1] + size[1])
    st = {
        "monitors": monitors, "window": window, "monitor": monitors.index(mon), "mode": r.choice(DISPLAY_MODES),
        "auto": r.random() < 0.6, "elevated": r.random() < 0.5, "gwv": [r.choice([0, 1, 1]) for _ in range(4)],
        "hook": r.choice([0, 0x7A7A]), "time": r.getrandbits(32), "catchers": r.choice([0, 0, 1, 0x10, 0x40, 0x50, 0x11, 8]),
        "editing": r.choice([0, 1, 1]), "waiting": r.choice([0, 0, 1]), "char": r.choice([0, 0x41, 0x7F, 0x80, 0xE4, 0xC2B5,
                                                                                         0x80000060, r.getrandbits(16)]),
        "focus": r.choice([HWNDS[0], HWNDS[0], HWNDS[1], DESKTOP, 0]), "target": r.choice([0, 0, 0, 1]),
        "show": r.choice([0, 1, 2, 3, 9]), "fullscreen": r.choice([0, 1]), "lock": r.choice([0, 0, 1, 2]),
        "owner": r.getrandbits(16), "output": r.choice([0, 0x6660]), "style": r.getrandbits(32), "waits": [0],
        # what a dvar changed under the call: SetFullscreenState switching r_displayMode away
        "switches": r.random() < 0.2, "registered": 0x500F00,
        "focus_later": r.choice([None, None, HWNDS[0], DESKTOP]),
    }
    return st


def _install(w, st):
    m = w.m
    Display(monitors=st["monitors"], wait_results=st["waits"]).install(m)

    def log(name, *args):
        m.observed.append(("import", name, *args))

    def simple(name, sig, result=0):
        def run(mu):
            log(name, *(arg(mu, i) if c == "q" else u32(arg(mu, i)) for i, c in enumerate(sig)))
            _ret(mu, result(mu) if callable(result) else result)
        return run
    focus = [st["focus"], st["focus"] if st["focus_later"] is None else st["focus_later"]]

    def get_focus(mu):
        log("GetFocus")
        _ret(mu, focus.pop(0) if len(focus) > 1 else focus[0])

    def monitor_from_window(mu):
        log("MonitorFromWindow", arg(mu, 0), u32(arg(mu, 1)))
        _ret(mu, 0x6D0000 + 0x10 * st["monitor"])

    def window_rect(mu):
        log("GetWindowRect", arg(mu, 0))
        m._emulated_write(arg(mu, 1), struct.pack("<4i", *st["window"]))
        _ret(mu, 1)

    def move_window(mu):
        log("MoveWindow", arg(mu, 0), *(s32(arg(mu, i)) for i in range(1, 6)))
        _ret(mu, 1)

    def placement(mu):
        log("GetWindowPlacement", arg(mu, 0))
        m._emulated_write(arg(mu, 1) + 4, struct.pack("<II", 0, st["show"]))
        _ret(mu, 1)

    def adjust(mu):
        p = arg(mu, 0)
        rect = struct.unpack("<4i", bytes(mu.mem_read(p, 16)))
        log("AdjustWindowRect", rect, u32(arg(mu, 1)), u32(arg(mu, 2)))
        m._emulated_write(p, struct.pack("<4i", rect[0] - 8, rect[1] - 31, rect[2] + 8, rect[3] + 8))
        _ret(mu, 1)

    def register_message(mu):
        log("RegisterWindowMessageA", m.read_cstr(arg(mu, 0)))
        _ret(mu, MSG_WHEEL)
    for name, fn in {"USER32.dll!GetFocus": get_focus, "USER32.dll!MonitorFromWindow": monitor_from_window,
                     "USER32.dll!GetWindowRect": window_rect, "USER32.dll!MoveWindow": move_window,
                     "USER32.dll!GetWindowPlacement": placement, "USER32.dll!AdjustWindowRect": adjust,
                     "USER32.dll!RegisterWindowMessageA": register_message,
                     "USER32.dll!GetWindowLongA": simple("GetWindowLongA", "qi", st["style"]),
                     "USER32.dll!MapVirtualKeyA": simple("MapVirtualKeyA", "ii", st["char"]),
                     "USER32.dll!UnhookWindowsHookEx": simple("UnhookWindowsHookEx", "q", 1),
                     "USER32.dll!DefWindowProcA": simple("DefWindowProcA", "qiqq", 0x5AFE0077),
                     "KERNEL32.dll!SetThreadExecutionState": simple("SetThreadExecutionState", "i"),
                     "KERNEL32.dll!GetCurrentProcess": simple("GetCurrentProcess", "", (1 << 64) - 1),
                     "KERNEL32.dll!SetPriorityClass": simple("SetPriorityClass", "qi", 1)}.items():
        dll, imp = name.split("!")
        m.on_import(dll.lower() + "!" + imp, fn)

    gwv = va("g_wv")
    w.u64(gwv + 0x10, HWNDS[0])
    w.write(gwv + 0x20, struct.pack("<4i", *st["gwv"]))
    w.u64(gwv + 0x38, st["hook"])
    w.u32(gwv + 0x40, st["time"])
    w.u32(va("MSH_MOUSEWHEEL"), MSG_WHEEL)
    mode = _dvar(w, st["mode"])
    w.u64(va("r_displayMode"), mode)
    w.u64(va("r_autopriority"), _dvar(w, st["auto"], 1))
    w.u64(va("r_elevatedPriority"), _dvar(w, st["elevated"], 1))
    w.u64(va("vid_xpos"), 0x501000)
    w.u64(va("vid_ypos"), 0x502000)
    w.u64(va("r_monitor"), 0x503000)
    w.u32(va("clientUIActives") + 4, st["catchers"])
    w.u32(va("g_editingField"), st["editing"])
    w.u32(va("g_waitingForKey"), st["waiting"])

    def switched(call):
        if st["switches"]:
            m._emulated_write(mode + 0x10, struct.pack("<I", 1))
        return 0
    com = ComModel({(SWAP, 8 * 8): "ii", (SWAP, 10 * 8): "iq", (SWAP, 11 * 8): "pq"},
                   {(SWAP, 11 * 8): lambda c: c.write(c.arg(0), struct.pack("<I", st["fullscreen"])) or 0,
                    (SWAP, 10 * 8): switched})
    com.install(m)
    dx = va(DX)
    w.u32(dx + 0x18, st["lock"])
    w.u32(dx + 0x1C, st["owner"])
    w.u64(dx + 0x30, st["output"])
    w.u64(dx + 0x3B68, 0x4D00)
    w.u32(dx + 0x7CCC, st["target"])
    for i, hwnd in enumerate(HWNDS):
        w.u64(dx + 0x7CD8 + 0x20 * i, hwnd)
        w.u64(dx + 0x7CD8 + 0x20 * i + 8, com.new(SWAP, m.mu))


FAKES = {
    "?Sys_QueEvent@@YAXHW4sysEventType_t@@HHHPEAX@Z": logged_fake("Sys_QueEvent", "iiiiiq"),
    "?IN_MouseEvent@@YAXH@Z": logged_fake("IN_MouseEvent", "i"),
    "?IN_Activate@@YAXH@Z": logged_fake("IN_Activate", "i"),
    "?IN_ActivateMouse@@YAXH@Z": logged_fake("IN_ActivateMouse", "i"),
    "?IN_RecenterMouse@@YAXXZ": logged_fake("IN_RecenterMouse", ""),
    "?Key_ClearStates@@YAXW4LocalClientNum_t@@@Z": logged_fake("Key_ClearStates", "i"),
    "?Dvar_SetInt@@YAXPEBUdvar_t@@H@Z": logged_fake("Dvar_SetInt", "qi"),
    "?Dvar_ClearModified@@YAXPEBUdvar_t@@@Z": logged_fake("Dvar_ClearModified", "q"),
    "?Dvar_RegisterBool@@YAPEBUdvar_t@@PEBD_NI0@Z": logged_fake("Dvar_RegisterBool", "sbis", 0x500F00),
    "?sub_140632B70@@YAHUtagPOINT@@@Z": logged_fake("sub_140632B70", "q", 0),
    "?sub_140535730@@YAXXZ": logged_fake("sub_140535730", ""),
    "?sub_14054E790@@YAXXZ": logged_fake("sub_14054E790", ""),
    "?Sys_AllowVidRestart@@YA_NXZ": logged_fake("Sys_AllowVidRestart", "", 1),
}


def _procedure_inputs(seed, per_message=60):
    r = random.Random(seed)
    out = []
    messages = [(m, per_message) for m in HANDLED if m != 0x400] + [(0x400, 400)] + [(m, 20) for m in MOUSE] \
        + [(m, 2) for m in OTHERS]
    for msg, n in messages:
        for _ in range(n):
            st = _state(r)
            out.append({"args": [r.choice(HWNDS), msg, _wparam(r, msg), _lparam(r, msg)],
                        "setup": lambda w, st=st: _install(w, st)})
    return out


def _key_inputs(seed):
    r = random.Random(seed)
    out = []
    keys = [(vk, ext) for vk in range(0, 0x93) for ext in (0, 1)] * 2 + [(_key_wparam(r), r.getrandbits(1))
                                                                           for _ in range(300)]
    for vk, ext in keys:
        st = _state(r)
        lparam = (_key_lparam(r) & ~(1 << 24)) | ext << 24
        out.append({"args": [lparam, vk], "setup": lambda w, st=st: _install(w, st)})
    return out


def _point_inputs(seed, n=120):
    r = random.Random(seed)
    out = []
    for _ in range(n):
        st = _state(r)
        x, y = r.choice([(0, 0), (1919, 1079), (1920, 0), (-1, -1), (r.randint(-3000, 6000), r.randint(-2000, 3000))])
        out.append({"args": [(x & 0xFFFFFFFF) | (y & 0xFFFFFFFF) << 32], "setup": lambda w, st=st: _install(w, st)})
    return out


QUIT = {"?Cbuf_AddText@@YAXW4LocalClientNum_t@@PEBD@Z": logged_fake("Cbuf_AddText", "is"),
        "?Cbuf_AddCall@@YAXW4LocalClientNum_t@@P6AXXZ@Z": logged_fake("Cbuf_AddCall", "iq"),
        "?sub_140345200@@YA?AW4LocalClientNum_t@@XZ": logged_fake("sub_140345200", "", 1)}


def _quit_inputs(seed, n=200):
    r = random.Random(seed)
    out = []
    for _ in range(n):
        now, requested, asked, migrating = r.getrandbits(31), r.random() < 0.8, r.choice([0, 100, 15000, 14999, 20000]), \
            r.random() < 0.3
        online, private, quitting, limit = r.random() < 0.8, r.random() < 0.2, r.random() < 0.2, r.choice([15000, 0])

        def setup(w, v=(now, requested, asked, migrating, online, private, quitting, limit)):
            CURRENT["m"] = w.m
            now, requested, asked, migrating, online, private, quitting, limit = v
            w.write(va("g_quitRequested"), bytes([requested]))
            w.u32(va("g_quitRequestTime"), (now - asked) & 0xFFFFFFFF)
            w.write(va("g_quitMigrationStarted"), bytes([migrating]))
            w.u64(va("onlinegame"), _dvar(w, online, 1))
            w.u64(va("xblive_privatematch"), _dvar(w, private, 1))
            w.u64(va("sys_quitMigrateTime"), _dvar(w, limit))
            w.u32(va("cls"), quitting)
        out.append({"args": [], "setup": setup, "fakes": {
            **QUIT, "?Sys_Milliseconds@@YAHXZ": logged_fake("Sys_Milliseconds", "", now),
            "?Sys_IsMainThread@@YA_NXZ": logged_fake("Sys_IsMainThread", "", int(r.random() < 0.9)),
            "?IsServerRunning@@YA_NXZ": logged_fake("IsServerRunning", "", int(r.random() < 0.8))}})
    return out


def _connection_inputs(seed, n=40):
    r = random.Random(seed)
    out = []
    for _ in range(n):
        state = r.choice([0, 0, 1, 10])

        def setup(w, state=state):
            CURRENT["m"] = w.m
            w.u32(va("clientUIActives") + 8, state)
        out.append({"args": [], "setup": setup, "fakes": {
            "?sub_140323150@@YA_NXZ": logged_fake("sub_140323150", "", r.choice([0, 0, 1]))}})
    return out


def _timer(w):
    CURRENT["m"] = w.m


CASES = [
    {"symbol": "?MainWndProc@@YA_JPEAUHWND__@@I_K_J@Z", "build": STORE, "ret": "int64", "fakes": FAKES,
     "inputs": _procedure_inputs(0x660)},
    {"symbol": "?MapKey@@YAE_J_K@Z", "build": STORE, "ret": "char", "inputs": _key_inputs(0xF00)},
    {"symbol": "?sub_140632B70@@YAHUtagPOINT@@@Z", "build": STORE, "ret": "int",
     "fakes": {"?Dvar_SetInt@@YAXPEBUdvar_t@@H@Z": logged_fake("Dvar_SetInt", "qi")}, "inputs": _point_inputs(0xB70)},
    {"symbol": "?sub_140535730@@YAXXZ", "build": STORE, "ret": "void",
     "fakes": {"?Sys_Milliseconds@@YAHXZ": logged_fake("Sys_Milliseconds", "", 5)},
     "inputs": [{"args": [], "setup": _timer}]},
    {"symbol": "?Sys_CheckQuitRequest@@YAXXZ", "build": STORE, "ret": "void", "inputs": _quit_inputs(0x890)},
    {"symbol": "?sub_14054E790@@YAXXZ", "build": STORE, "ret": "void", "inputs": _quit_inputs(0x790)},
    {"symbol": "?Sys_AllowVidRestart@@YA_NXZ", "build": STORE, "ret": "char", "inputs": _connection_inputs(0xD000)},
]
