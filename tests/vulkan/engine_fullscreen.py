"""Exclusive fullscreen and refresh rates over Vulkan (enhanced/gfx_vk/r_fullscreen.cpp, records/patches.tsv P0082,
P0083), with Windows' monitors and modes modelled.

What must hold: r_displayMode fullscreen sets the monitor to the chosen resolution at the highest rate it lists there, or
r_refreshRate's when it lists that one, puts the window over it and asks for the display; losing it undoes all of that;
a driver without the extension, a window mode, or two refusals leave the monitor alone and the window borderless; the
rates are listed for the menus.
"""
import struct

from syms import va
from win32_display import CURRENT, STACK_HI, STACK_LO, Display, Monitor, _ret, arg, logged_fake, s32, u32

REGISTER = "?R_VkRegisterRefreshRates@@YAXPEAUGfxWindowParms@@@Z"
ENTER, LEAVE, UPDATE = "?R_VkEnterFullscreen@@YA_NXZ", "?R_VkLeaveFullscreen@@YA_NXZ", "?R_VkUpdateFullscreen@@YAXXZ"
HWND = 0x10010
DVAR = {"r_refreshRate": 0x506000, "r_displayRefreshRate": 0x506100, "r_monitor": 0x506200}
MODES = [(1920, 1080, 60, 0, 32), (1920, 1080, 144, 0, 32), (1920, 1080, 240, 0, 32), (1920, 1080, 144, 0, 32),
         (1920, 1080, 360, 2, 32), (1920, 1080, 300, 0, 16), (1280, 720, 60, 0, 32), (1280, 720, 75, 0, 32),
         (2560, 1440, 165, 0, 32)]


class Game:
    """The functions one after another, with Windows' state and the globals kept."""

    def __init__(self, env, mode=0, size=(1920, 1080), wanted=0, monitor=0, extension=True, desktop=(1920, 1080, 60),
                 change=0):
        self.env, self.log, self.change = env, [], change
        self.monitors = [Monitor((0, 0, 1920, 1080), (0, 0, 1920, 1040), True),
                         Monitor((1920, 0, 3840, 1080), (1920, 0, 3840, 1080))]
        self.desktop, self.current = desktop, desktop
        offsets = env.data("gfxVk_testOffsets")
        flags = struct.unpack("<6i", bytes(env.machine.mu.mem_read(offsets, 24)))
        gfx = env.data("gfxVk")
        self.refused, self.changed = gfx + flags[3], gfx + flags[4]
        vid = va("vidConfig")
        self.vid = vid
        self.mem = {gfx + flags[1]: bytes([extension]), vid + 8: struct.pack("<2i", *size),
                    vid + flags[5]: struct.pack("<i", mode), va("dx") + 0x7CD8: struct.pack("<Q", HWND)}
        self.dvars = {"r_refreshRate": wanted, "r_displayRefreshRate": 0, "r_monitor": monitor}
        self.modified = False
        self.mem.update({env.data(n): struct.pack("<Q", DVAR[n]) for n in ("r_refreshRate", "r_displayRefreshRate")})
        self.mem[va("r_monitor")] = struct.pack("<Q", DVAR["r_monitor"])

    def call(self, symbol, args=(), ret="char"):
        env = self.env
        self.log = log = []

        def setup(w):
            m = w.m
            Display(monitors=self.monitors).install(m)
            for a, b in self.mem.items():
                w.write(a, b)
            for name, value in self.dvars.items():
                m.mu.mem_write(DVAR[name] + 0x10, struct.pack("<i", value))
            m.mu.mem_write(DVAR["r_refreshRate"] + 0xD, bytes([self.modified]))

            def info(mu):
                i, p = (arg(mu, 0) - 0x6D0000) // 0x10, arg(mu, 1)
                assert struct.unpack("<I", bytes(mu.mem_read(p, 4)))[0] == 0x48
                mon = self.monitors[i]
                m._emulated_write(p + 4, struct.pack("<4i4iI32s", *mon.rect, *mon.work, mon.primary,
                                                     b"\\\\.\\DISPLAY%d" % (i + 1)))
                _ret(mu, 1)

            def settings(mu):
                name, index, p = m.read_cstr(arg(mu, 0)), u32(arg(mu, 1)), arg(mu, 2)
                assert name.startswith(b"\\\\.\\DISPLAY")
                if index == 0xFFFFFFFF:
                    mode = (*self.current, 0, 32)
                elif index < len(MODES):
                    mode = MODES[index]
                else:
                    _ret(mu, 0)
                    return
                m._emulated_write(p + 0x68, struct.pack("<5I", mode[4], mode[0], mode[1], mode[3], mode[2]))
                _ret(mu, 1)

            def change(mu):
                name, p, flags = m.read_cstr(arg(mu, 0)), arg(mu, 1), u32(arg(mu, 3))
                if p:
                    size, = struct.unpack("<H", bytes(mu.mem_read(p + 0x24, 2)))
                    fields, = struct.unpack("<I", bytes(mu.mem_read(p + 0x28, 4)))
                    bits, width, height, _, rate = struct.unpack("<5I", bytes(mu.mem_read(p + 0x68, 20)))
                    assert size == 0x9C and fields == 0x5C0000 and bits == 32, (size, hex(fields), bits)
                    log.append(("mode", name, width, height, rate, flags))
                    if self.change == 0:
                        self._set((width, height, rate))
                    _ret(mu, self.change & 0xFFFFFFFF)
                    return
                log.append(("mode", name, None, flags))
                self._set(self.desktop)
                _ret(mu, 0)

            def position(mu):
                log.append(("window", arg(mu, 0), *(s32(arg(mu, i)) for i in range(2, 6))))
                _ret(mu, 1)
            for name, fn in {"GetMonitorInfoA": info, "EnumDisplaySettingsExA": settings,
                             "ChangeDisplaySettingsExA": change, "SetWindowPos": position,
                             "ShowWindow": lambda mu: log.append(("show", arg(mu, 0), u32(arg(mu, 1))))}.items():
                m.on_import("user32.dll!" + name, fn)

        def set_int(mu):
            name = next(n for n, a in DVAR.items() if a == arg(mu, 0))
            self.dvars[name] = s32(arg(mu, 1))

        def clear(mu):
            assert arg(mu, 0) == DVAR["r_refreshRate"]
            self.modified = False

        def register(mu):
            name = env.machine.read_cstr(arg(mu, 0)).decode()
            log.append(("register", name))
            return DVAR[name]

        def set_string(mu):
            log.append((env.machine.read_cstr(arg(mu, 0)), env.machine.read_cstr(arg(mu, 1))))

        value, bufs, written, _ = env.call(symbol, list(args), ret, setup, {
            "?Dvar_SetInt@@YAXPEBUdvar_t@@H@Z": set_int, "?Dvar_ClearModified@@YAXPEBUdvar_t@@@Z": clear,
            "?Dvar_RegisterInt@@YAPEBUdvar_t@@PEBDHHHI0@Z": register,
            "?Dvar_RegisterString@@YAPEBUdvar_t@@PEBD0I0@Z": lambda mu: 0,
            "?Dvar_SetStringByName@@YAXPEBD0@Z": set_string,
            "?GfxVkPlatform_Log@@YAXPEBD@Z": lambda mu: None,
            "?GfxVk_RequestExclusive@@YA_NPEAX@Z": lambda mu: log.append(("exclusive", arg(mu, 0))) or 1})
        assert not isinstance(value, str), value
        self.mem.update(written)
        self.buffers = bufs
        return value

    def _set(self, mode):
        self.current = mode
        rect = self.monitors[0].rect
        if self.dvars["r_monitor"] == 0:
            self.monitors[0].rect = (rect[0], rect[1], rect[0] + mode[0], rect[1] + mode[1])

    def int_at(self, a):
        return struct.unpack("<i", b"".join(self.mem.get(a + i, b"\0")[:1] for i in range(4)))[0]


D1, D2 = b"\\\\.\\DISPLAY1", b"\\\\.\\DISPLAY2"


def test_enter_and_leave(env):
    g = Game(env)
    assert g.call(ENTER) & 1
    assert g.log == [("mode", D1, 1920, 1080, 240, 4), ("show", HWND, 9), ("window", HWND, 0, 0, 1920, 1080),
                     ("exclusive", 0x6D0000)], g.log
    assert g.dvars["r_displayRefreshRate"] == 240
    assert g.call(ENTER) & 1 and g.log == []        # already taken
    assert g.call(LEAVE) & 1
    assert g.log == [("exclusive", 0), ("mode", D1, None, 0)], g.log
    assert not g.call(LEAVE) & 1 and g.log == []


def test_refresh_rate(env):
    for wanted, rate in ((144, 144), (60, 60), (100, 240), (360, 240), (300, 240), (0, 240)):
        g = Game(env, wanted=wanted, desktop=(1920, 1080, 75))
        g.call(ENTER)
        assert g.log[0] == ("mode", D1, 1920, 1080, rate, 4), (wanted, g.log)
    g = Game(env, wanted=60)  # the desktop's own mode: nothing to set, nothing to undo
    g.call(ENTER)
    assert [e[0] for e in g.log] == ["show", "window", "exclusive"], g.log
    g.call(LEAVE)
    assert g.log == [("exclusive", 0)]


def test_other_resolutions(env):
    g = Game(env, size=(1280, 720))
    g.call(ENTER)
    assert g.log[0] == ("mode", D1, 1280, 720, 75, 4) and ("window", HWND, 0, 0, 1280, 720) in g.log, g.log
    g = Game(env, size=(1000, 700))  # not one the monitor has: scaled to the desktop
    g.call(ENTER)
    assert [e[0] for e in g.log] == ["show", "window", "exclusive"] and g.log[1][2:] == (0, 0, 1920, 1080), g.log
    g = Game(env, change=-2)         # the mode refused: the same
    g.call(ENTER)
    assert [e[0] for e in g.log] == ["mode", "show", "window", "exclusive"]
    g.call(LEAVE)
    assert g.log == [("exclusive", 0)]


def test_second_monitor(env):
    g = Game(env, monitor=1)
    g.call(ENTER)
    assert g.log[0][1] == D2 and ("window", HWND, 1920, 0, 1920, 1080) in g.log and g.log[-1] == ("exclusive", 0x6D0010)


def test_nothing_to_take(env):
    for kwargs in ({"mode": 1}, {"mode": 2}, {"extension": False}):
        g = Game(env, **kwargs)
        assert not g.call(ENTER) & 1 and g.log == [], (kwargs, g.log)


def test_refused_by_the_driver(env):
    g = Game(env, size=(1280, 720))
    for attempt in range(2):
        assert g.call(ENTER) & 1
        g.call(UPDATE)
        assert g.log == []                  # not refused yet
        g.mem[g.refused], g.mem[g.changed] = b"\1", b"\1"
        g.call(UPDATE)
        assert g.log == []                  # the refusal is of an older request
        g.mem[g.changed] = b"\0"
        g.call(UPDATE)
        assert g.log == [("exclusive", 0), ("mode", D1, None, 0), ("window", HWND, 0, 0, 1920, 1080)], g.log
        g.mem[g.refused] = b"\0"
    assert not g.call(ENTER) & 1 and g.log == []  # borderless from now on
    g.call(UPDATE)
    assert g.log == []


def test_new_rate_is_set_at_once(env):
    g = Game(env)
    g.call(ENTER)
    g.dvars["r_refreshRate"], g.modified = 144, True
    g.call(UPDATE)
    assert ("mode", D1, 1920, 1080, 144, 4) in g.log and g.log[-1][0] == "exclusive" and not g.modified, g.log
    g.call(UPDATE)
    assert g.log == []


def test_rates_listed(env):
    parms = bytearray(0x60)
    offsets = struct.unpack("<9i", bytes(env.machine.mu.mem_read(env.data("gfxVk_testOffsets"), 36)))
    hz, width, height = offsets[6:9]
    struct.pack_into("<2I", parms, hz, 60, 1)
    struct.pack_into("<i", parms, width, 1920)
    struct.pack_into("<i", parms, height, 1080)
    g = Game(env, desktop=(1920, 1080, 165))
    g.call(REGISTER, [bytes(parms)], "void")
    assert (b"r_refreshRates", b"240 144 60") in g.log, g.log
    assert ("register", "r_refreshRate") in g.log and g.dvars["r_displayRefreshRate"] == 165
    assert struct.unpack_from("<2I", g.buffers[0], hz) == (165, 1)
