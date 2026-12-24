"""P0073: the developer console (enhanced/client/cl_console.cpp, enhanced/qcommon/dvar_cmds.cpp), and P0072: the screen's caps.

A small game: keys and characters go through CL_KeyEvent and CL_CharEvent, frames through Con_DrawConsole, commands through the
command buffer's text; dvars and commands are registered for real, and what each call writes is there for the next. The font is
made up (8 pixels a letter, 16 high) and what is drawn is recorded.
"""
import struct

import test_dvar as td
from logfakes import begin, log, text_at
from syms import va

LC = "W4LocalClientNum_t@@"
KEY, CHAR = f"?CL_KeyEvent@@YAX{LC}HHI@Z", f"?CL_CharEvent@@YAX{LC}H@Z"
TAB, ENTER, ESC = 9, 13, 27
UP, DOWN, LEFT, RIGHT, ALT, CTRL, SHIFT, INS, DEL, PGDN, PGUP, HOME, END = 0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6
FONT = 0x5F0000
CONSOLE = 1  # KEYCATCH_CONSOLE
f = td.f


class Game:
    def __init__(self, env, width=1920, height=1080, state=0):
        self.env, self.memory, self.strings, self.free = env, {}, {}, 0x580000
        self.drawn, self.typed, self.errors, self.server, self.lui, self.now = [], [], [], [], [], 0
        self.main_thread = 1
        cls = va("cls")
        self.poke(cls + 0x108, struct.pack("<i", 1))          # rendererStarted
        self.poke(cls + 0x114, struct.pack("<i", 1))          # uiStarted
        self.poke(cls + 0x178, struct.pack("<Q", FONT))       # consoleFont
        self.poke(cls + 0x168, struct.pack("<Q", 0x77777777)) # whiteMaterial
        self.poke(cls + 0x188, struct.pack("<II", width, height))
        self.poke(va("clientUIActives") + 8, struct.pack("<i", state))
        self.poke(va("sv_dvar_modifiedFlags"), struct.pack("<Q", 0x5E0000))
        self.poke(va("iw6s@client/screen_placement.cpp@@scrPlaceFull"),
                  struct.pack("<10f", 2.25, 2.25, 3, 2.25, 1 / 2.25, 1 / 2.25, 0, 0, width, height) + bytes(80))
        for name in ("monkeytoy", "sv_cheats"):
            self.dvar("bool", name, 0)

    def poke(self, at, data):
        self.memory.update((at + i, data[i:i + 1]) for i in range(len(data)))

    def peek(self, at, n):
        return b"".join(self.memory.get(at + i) or bytes(self.env.machine.mu.mem_read(at + i, 1)) for i in range(n))

    def var(self, name, fmt="<i"):
        return struct.unpack(fmt, self.peek(self.env.data(name), struct.calcsize(fmt)))[0]

    def literal(self, text):
        """A string that stays, as the code's own do."""
        at, self.free = self.free, (self.free + len(text) + 16) & ~15
        self.strings[at] = text + b"\0"
        return at

    def _copy(self, mu):
        text = text_at(mu, mu.reg_read(td._RCX))
        at = self.literal(text)
        mu.mem_write(at, text + b"\0")
        return at

    def _setup(self, w):
        begin(w.m)
        glyphs = b"".join(struct.pack("<HbbBBB x4f", c, 0, 0, 8, 8, 16, 0, 0, 1, 1) for c in range(0x20, 0x80))
        w.m.mu.mem_write(FONT + 0x100, glyphs)
        w.m.mu.mem_write(FONT, struct.pack("<QiiQQQ", 0, 16, 96, 0, 0, FONT + 0x100))
        w.m.mu.mem_write(0x410000 + 0x90, struct.pack("<Ii", 0, -1))
        for at, text in self.strings.items():
            w.m.mu.mem_write(at, text)
        for start in sorted(a for a in self.memory if a - 1 not in self.memory):
            end = start
            while end in self.memory:
                end += 1
            w.write(start, b"".join(self.memory[a] for a in range(start, end)))

    def call(self, symbol, args, ret="void", keep=True):
        text = lambda key, out: (lambda mu: out.append(text_at(mu, mu.reg_read(key)).decode()))
        font = "PEAUFont_s@@"

        def draw(kind):
            from unicorn.x86_const import UC_X86_REG_RSP, UC_X86_REG_XMM0, UC_X86_REG_XMM1, UC_X86_REG_XMM3

            def run(mu):
                sp = mu.reg_read(UC_X86_REG_RSP)
                flt = lambda i: struct.unpack("<f", bytes(mu.mem_read(sp + 8 + 8 * i, 4)))[0]
                reg = lambda r: struct.unpack("<f", struct.pack("<I", mu.reg_read(r) & 0xFFFFFFFF))[0]
                if kind == "box":
                    self.drawn.append(("box", reg(UC_X86_REG_XMM0), reg(UC_X86_REG_XMM1)))
                    return
                most = mu.reg_read(td._RDX) & 0x7FFFFFFF
                line = text_at(mu, mu.reg_read(td._RCX)).decode()[:most]
                more = (struct.unpack("<i", bytes(mu.mem_read(sp + 8 + 8 * 10, 4)))[0],) if kind == "input" else ()
                self.drawn.append((kind, line, reg(UC_X86_REG_XMM3), flt(4), flt(5)) + more)
            return run
        fakes = dict(td.FAKES)
        fakes.update({
            "CopyStringInternal": self._copy, "FreeStringInternal": lambda mu: None,
            "?sub_14017AAE0@@YAXPEAUDataValidation@@PEBXHH@Z": lambda mu: None,
            "?Com_Error@@YAXW4errorParm_t@@PEBDZZ": text(td._RDX, self.errors),
            f"?Cbuf_AddText@@YAX{LC}PEBD@Z": text(td._RDX, self.typed),
            f"?CL_AddReliableCommand@@YAX{LC}PEBD@Z": text(td._RDX, self.server),
            "?R_AddCmdProjectionSet2D@@YAXXZ": lambda mu: self.drawn.append(("2d",)),
            f"?R_AddCmdDrawText@@YAXPEBDH{font}MMMMMQEBMH@Z": draw("text"),
            f"?R_AddCmdDrawTextWithCursor@@YAXPEBDH{font}MMMMMQEBMHHD@Z": draw("input"),
            "?R_AddCmdDrawStretchPic@@YAXMMMMMMMMQEBMPEAUMaterial@@@Z": draw("box"),
            "?ScrPlace_HiResGetScaleX@@YAMXZ": self._one, "?ScrPlace_HiResGetScaleY@@YAMXZ": self._one,
            "?sub_140222E90@@YA_NXZ": lambda mu: 1,
            f"?CL_ControllerIndexFromClientNum@@YAH{LC}@Z": lambda mu: 0,
            f"?sub_140222ED0@@YAX{LC}HHHH@Z": lambda mu: self.lui.append(mu.reg_read(td.UC_X86_REG_R8) & 0xFFFFFFFF),
            f"?UI_KeyEvent@@YAX{LC}HH@Z": lambda mu: None,
            f"?CL_ExecBinding@@YAX{LC}HHH@Z": lambda mu: self.lui.append("binding"),
            "getBuildNumber": self._build, "?Sys_IsMainThread@@YA_NXZ": lambda mu: self.main_thread,
            "?Sys_Microseconds@@YA_JXZ": lambda mu: self.now, "?Sys_Milliseconds@@YAHXZ": lambda mu: self.now // 1000,
            "?Com_ErrorEntered@@YA_NXZ": lambda mu: 0,
            self.env.data("SCR_UpdateFrame"): lambda mu: self.drawn.append(("frame", self.now)),
        })
        value, _, written, _ = self.env.call(symbol, args, ret, self._setup, fakes)
        assert not (isinstance(value, str) and value.startswith("fault")), (symbol, args, value)
        assert not self.errors, self.errors
        if keep:
            self.memory.update(written)
        return value

    @staticmethod
    def _one(mu):
        from unicorn.x86_const import UC_X86_REG_XMM0
        mu.reg_write(UC_X86_REG_XMM0, 0x3F800000)

    @staticmethod
    def _build(mu):
        mu.mem_write(0x5E0100, b"9 test\0")
        return 0x5E0100

    # what a person does
    def key(self, key, down=1):
        self.call(KEY, [0, key, down, 0])

    def press(self, *keys):
        for k in keys:
            k = ord(k) if isinstance(k, str) else k
            self.key(k)
            if k < 0x80 and k != 27:
                self.call(CHAR, [0, k])
            self.key(k, 0)

    def hold(self, held, *keys):
        self.key(held)
        for k in keys:
            self.key(ord(k) if isinstance(k, str) else k)
            self.key(ord(k) if isinstance(k, str) else k, 0)
        self.key(held, 0)

    def type(self, text):
        for c in text:
            self.call(CHAR, [0, ord(c)])

    def frame(self):
        self.drawn = []
        self.call("?Con_DrawConsole@@YAXXZ", [])
        return self.drawn

    def shown(self):
        return [d[1].rstrip() for d in self.frame() if d[0] in ("text", "input")]

    def line(self):
        return self.peek(self.env.data("con_field") + 24, 256).split(b"\0")[0].decode()

    def output(self):
        n = self.var("con_lineCount")
        lines = self.env.data("con_lines")
        return [self.peek(lines + 256 * (i % 1024), 256).split(b"\0")[0].decode() for i in range(max(0, n - 1024), n)]

    def dvar(self, kind, name, *args, flags=0, about="about"):
        symbol = {"int": "?Dvar_RegisterInt@@YAPEBUdvar_t@@PEBDHHHI0@Z", "float": "?Dvar_RegisterFloat@@YAPEBUdvar_t@@PEBDMMMI0@Z",
                  "bool": "?Dvar_RegisterBool@@YAPEBUdvar_t@@PEBD_NI0@Z", "string": "?Dvar_RegisterString@@YAPEBUdvar_t@@PEBD0I0@Z"}[kind]
        self.call(symbol, [self.literal(name.encode()), *args, flags, self.literal(about.encode())])

    def command(self, text):
        """A line as Cmd_ExecuteSingleCommand runs it: a dvar, else the server's."""
        words = text.split()
        base = va("?cmd_args@@3UCmdArgs@@A")
        at = 0x5E1000
        for i, word in enumerate(words):
            self.strings[at + 0x100 * (i + 1)] = word.encode() + b"\0"
        self.strings[at] = b"".join(struct.pack("<Q", at + 0x100 * (i + 1)) for i in range(len(words)))
        self.poke(base, struct.pack("<i", 0))
        self.poke(base + 0x44, struct.pack("<i", len(words)))
        self.poke(base + 0x68, struct.pack("<Q", at))
        if not self.call("?Dvar_Command@@YAHXZ", [], "int"):
            self.call(f"?CL_ForwardCommandToServer@@YAX{LC}PEBD@Z", [0, text.encode() + b"\0"])


def _game(env, **k):
    g = Game(env, **k)
    g.frame()  # registers the console's own dvars and commands
    g.dvar("int", "com_maxfps", 85, 0, 1000, flags=1, about="Cap frames per second")
    g.dvar("float", "cg_fov", f(65.0), f(65.0), f(80.0), flags=1, about="The field of view angle in degrees")
    g.dvar("float", "cg_fovScale", f(1.0), f(0.2), f(2.0), flags=0x14, about="Scale applied to the field of view")
    g.dvar("int", "sv_secret", 3, 0, 9, flags=0x2000)
    g.dvar("int", "g_cheat", 3, 0, 9, flags=4)
    g.dvar("string", "name", b"someone\0")
    return g


def _is_open(g):
    return bool(g.peek(va("clientUIActives") + 4, 1)[0] & CONSOLE)  # keyCatchers


def test_tilde_opens_and_closes(env):
    g = _game(env)
    assert g.shown() == [] and not _is_open(g)
    g.press("`")
    assert _is_open(g) and g.line() == ""
    assert g.shown() == ["iw6mp 9 test>", ""]
    assert g.lui == [], g.lui
    g.press("`")
    assert not _is_open(g) and g.shown() == []
    # with Shift: the output window too; again closes both; Shift on an open console shows the window
    g.hold(SHIFT, "~")
    assert _is_open(g) and g.var("con_outputVisible", "<b") == 1
    g.hold(SHIFT, "~")
    assert not _is_open(g) and g.var("con_outputVisible", "<b") == 0
    g.press("`")
    g.hold(SHIFT, "~")
    assert _is_open(g) and g.var("con_outputVisible", "<b") == 1
    g.press(ESC)
    assert not _is_open(g)


def test_not_drawn_by_the_render_thread(env):
    g = _game(env)
    g.press("`")
    assert g.shown()
    g.main_thread = 0
    assert not g.frame()


def test_restricted(env):
    g = _game(env)
    g.command("monkeytoy 1")
    g.press("`")
    assert not _is_open(g)


def test_line_runs(env):
    g = _game(env)
    g.press("`")
    g.type("say `hi~ there")
    assert g.line() == "say hi there"
    g.press(ENTER)
    assert g.typed == ["say hi there", "\n"], g.typed
    assert g.output() == ["]say hi there"] and g.line() == ""
    g.type("/quit")
    g.press(ENTER)
    assert g.typed[2:] == ["quit", "\n"]
    g.press(ENTER)  # an empty line does nothing
    assert len(g.typed) == 4


def test_keys_go_nowhere_else(env):
    g = _game(env, state=10)
    g.press("`")
    g.lui.clear()
    g.key(ord("w"))
    g.key(UP)
    assert g.lui == [], g.lui
    g.press("`")
    g.key(ord("e"))
    assert g.lui, g.lui


def test_history(env):
    g = _game(env)
    g.press("`")
    for line in ("one", "two", "two", "three"):
        g.type(line)
        g.press(ENTER)
    seen = []
    for k in (UP, UP, UP, UP, DOWN, DOWN, DOWN):
        g.press(k)
        seen.append(g.line())
    assert seen == ["three", "two", "one", "one", "two", "three", ""], seen
    for i in range(40):
        g.type(f"line{i}")
        g.press(ENTER)
    for _ in range(50):
        g.press(UP)
    assert g.line() == "line8", g.line()  # the oldest of 32


def test_editing(env):
    g = _game(env)
    g.press("`")
    g.type("abc def")
    g.press(LEFT, LEFT, DEL)
    assert g.line() == "abc df"
    g.press(HOME)
    g.type("x")
    assert g.line() == "xabc df"
    g.press(END)
    g.type("\b\b")
    assert g.line() == "xabc "
    # a line longer than the window scrolls, and what is drawn fits
    g.type("y" * 249)
    assert len(g.line()) == 254
    drawn = [d for d in g.frame() if d[0] == "input"][0]
    assert drawn[2] + 8 * len(drawn[1]) <= 1920, drawn
    assert drawn[5] <= len(drawn[1]) and drawn[1].endswith("y")


def test_completion(env):
    g = _game(env)
    g.press("`")
    g.type("com_max")
    g.press(TAB)
    assert g.line() == "com_maxfps ", g.line()
    g.type("\x03cg_f")
    g.press(TAB)
    assert g.line() == "cg_fov"  # what the two have in common
    g.press(TAB)
    assert "^2cg_fov^7" in g.shown()[1] and g.line() == "cg_fov"
    g.press(TAB)
    assert "^2cg_fovScale^7" in g.shown()[1]
    g.press(TAB)
    assert "^2cg_fov^7" in g.shown()[1]
    g.hold(SHIFT, TAB)
    g.type("1")  # typing takes the one gone to
    assert g.line() == "cg_fovScale 1", g.line()
    g.type("\x03cg_fov")
    g.press(DOWN, DOWN, ESC)
    assert _is_open(g) and g.line() == "cg_fov"
    g.press(DOWN, DOWN, ENTER)
    assert g.line() == "cg_fovScale " and not g.typed
    # after set and the like: dvars only, and the rest of the line stays
    g.type("\x03seta com_m")
    g.press(TAB)
    assert g.line() == "seta com_maxfps ", g.line()
    g.type("\x03/com_maxf 60")
    g.press(HOME, TAB)
    assert g.line() == "/com_maxfps 60", g.line()
    g.type("\x03nothing_like_it")
    g.press(TAB)
    assert g.line() == "nothing_like_it"
    g.type("\x03dvarl")
    g.press(TAB)
    assert g.line() == "dvarlist "  # a command


def test_hints(env):
    g = _game(env)
    g.press("`")
    g.type("cg_fov")
    assert g.shown() == ["iw6mp 9 test>", "cg_fov", "cg_fov", "65", "cg_fovScale", "1.6"], g.shown()
    g.type(" ")
    assert g.shown()[2:] == ["cg_fov", "65", "  default", "65", "The field of view angle in degrees",
                             "Domain is any number from 40 to 120"], g.shown()
    g.type("\x03fovsc")  # inside a name
    assert g.shown()[2:4] == ["cg_fovScale", "1.6"]
    g.type("\x03reset maxfp")
    assert g.shown()[2:] == ["com_maxfps", "85", "  default", "85", "Cap frames per second",
                             "Domain is any integer from 0 to 1000"], g.shown()
    g.type("\x03clear")
    assert g.shown()[2:] == ["clear"]
    for i in range(30):
        g.dvar("int", f"zz_{i}", 0, 0, 1)
    g.type("\x03zz_")
    assert g.shown()[2:] == ["30 matches (too many to show here)"]
    g.type("1 ")
    assert g.shown()[2:4] == ["zz_1", "0"]


def test_output_window(env):
    g = _game(env)
    g.hold(SHIFT, "~")
    for i in range(100):
        g.call("?Con_Print@@YAXPEBD@Z", [f"line {i}\n".encode() + b"\0"])
    lines = [d for d in g.frame() if d[0] == "text" and d[1].startswith("line")]
    assert lines[0][1] == "line 99" and lines[0][3] <= 1080 and min(d[3] for d in lines) > 40
    assert len(lines) == g_visible(1080)
    g.press(PGUP)
    first = [d[1] for d in g.frame() if d[1:] and str(d[1]).startswith("line")][0]
    assert first != "line 99"
    g.call("?Con_Print@@YAXPEBD@Z", [b"more\n\0"])  # what is being read stays
    assert [d[1] for d in g.frame() if d[1:] and str(d[1]).startswith("line")][0] == first
    g.hold(CTRL, HOME)
    assert [d[1] for d in g.frame() if d[1:] and str(d[1]).startswith("line")][-1] == "line 0"
    g.hold(CTRL, END)
    assert [d[1] for d in g.frame() if d[0] == "text"][0] == "more"
    # long lines are broken at a space where the window ends; every word is there
    words = " ".join(f"word{i}" for i in range(60))
    n = len(g.output())
    g.call("?Con_Print@@YAXPEBD@Z", [words.encode() + b"\0"])
    broken = g.output()[n:]
    assert len(broken) > 1 and " ".join(broken) == words and all(8 * len(x) <= 1920 - 46 for x in broken), broken
    # past the ring's 1024 lines
    for _ in range(12):
        g.call("?Con_Print@@YAXPEBD@Z", [b"x\n" * 100 + b"\0"])
    assert len(g.output()) == 1024
    g.hold(CTRL, HOME)
    g.frame()


def g_visible(height):
    return int((height - (16 + 24) - 18) / 16)


def test_larger_window(env):
    g = _game(env, width=3840, height=2160)
    g.press("`")
    g.type("x" * 250)
    drawn = [d for d in g.frame() if d[0] == "input"][0]
    assert drawn[4] == 2.0 and drawn[2] + 16 * len(drawn[1]) <= 3840, drawn


def test_dvar_says_what_it_is(env):
    g = _game(env)
    g.poke(va("iw6s@universal/dvar.cpp@@isCheatOverride"), b"\0")
    g.command("com_maxfps")
    assert g.output() == ['"com_maxfps" is: "85^7" default: "85^7"', "Cap frames per second",
                          "Domain is any integer from 0 to 1000"], g.output()
    done = [("com_maxfps 120", []), ("com_maxfps 5000", ["'5000' is not a valid value for dvar 'com_maxfps'",
                                                         "Domain is any integer from 0 to 1000"]),
            ("com_maxfps 120.0", []), ("g_cheat 5", ["g_cheat is cheat protected."]), ("g_cheat 3", []),
            ("sv_secret 5", ["sv_secret is read only."]), ("name a b c", []),
            ("bogus", ['Unknown command "bogus"']), ("+bogus", ['Unknown command "+bogus"']), ("-bogus", [])]
    for line, says in done:
        n = len(g.output())
        g.command(line)
        assert g.output()[n:] == says, (line, g.output()[n:])
    g.command("com_maxfps")
    assert '"com_maxfps" is: "120^7" default: "85^7"' in g.output()
    assert not g.server


def test_connected_commands_go_to_the_server(env):
    g = _game(env, state=10)
    g.command("bogus 1 2")
    assert g.server == ["bogus 1 2"] and g.output() == []


def _times(env, state, menu, loading, step, count=2000):
    g = Game(env, state=state)
    g.poke(va("scr_initialized"), struct.pack("<i", 1))
    g.now = 5_000_000
    g.call("?SCR_UpdateScreen@@YAXXZ", [])
    g.command(f"com_menuMaxFps {menu}")
    g.command(f"com_loadingMaxFps {loading}")
    g.drawn, start = [], g.now
    for _ in range(count):
        g.now += step
        g.call("?SCR_UpdateScreen@@YAXXZ", [])
    return len(g.drawn) / ((g.now - start) / 1e6)


def test_screen_caps(env):
    for state, menu, loading, want in ((0, 144, 30, 144), (7, 144, 30, 144), (8, 144, 30, 30), (8, 144, 60, 60), (9, 30, 0, 2000),
                                       (0, 0, 30, 2000), (10, 30, 30, 2000)):
        got = _times(env, state, menu, loading, 500, 300 if want > 100 else 600)
        assert abs(got - want) <= max(want * 0.03, 8), (state, menu, loading, got)
