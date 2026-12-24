"""P0075: the enhanced build's settings in the game's options menus (enhanced/LUI/LUI.cpp).

The game's own Lua runs in the emulator: LUI_CoD_CreateVM makes the state, stand-ins for what the script uses of the interface
(Engine, the button settings, both options modules) are loaded as text, and then LUI_LoadLuaFile loads "LUI.mp_menus.main" as
LUI_CoD_Init does. Checks written in Lua then look at what the menus would show and do."""
import struct

import test_dvar as td
from logfakes import begin, log, text_at
from syms import va

L = "PEAUlua_State@@"
LOAD = f"?LUI_LoadLuaFile@@YA_NPEBD{L}@Z"
RUN = f"?LUI_RunText@@YA_NPEBD0{L}@Z"
CREATE = 0x1402221F0  # LUI_CoD_CreateVM
INITIALIZE = 0x140170DF0  # the C++ initializer of the strings every state has (the types' names)
ALLOCATE = 0x140226F20  # the state's memory (name unknown)

STAND_INS = """
dvars = { com_maxfps = 85, com_menuMaxFps = 240, com_loadingMaxFps = 77, cg_fovScale = 1.6 }
Engine = {
	GetDvarInt = function(n) return dvars[n] end, GetDvarFloat = function(n) return dvars[n] end,
	SetDvarInt = function(n, v) dvars[n] = v end, SetDvarFloat = function(n, v) dvars[n] = v end,
	GetDvarBool = function(n) return dvars[n] end, GetBuildNumber = function(...) asked = { ... } return "4.00.9" end,
	MarkLocalized = function(t) return "\\31" .. t end,
	Localize = function(t) assert(t:sub(1, 1) == "\\31", "not marked") return t:sub(2) end,
}
GenericButtonSettings = { Styles = { GlassButton = { SubStyles = { SubMenu = "sub" } } }, Variants = { Select = "select" } }
LUI = { Alignment = { Left = 1 } }
MBh = { EmitEvent = function(name) return name end }
SliderBounds = { FOV = { Min = 65, Max = 80, Step = 1 } }
refreshed = 0
for _, name in ipairs({ "LUI.PCOptions", "LUI.mp_hud.inGamePCOptions" }) do
	package.preload[name] = function()
		local m = { VideoOptionsFeeder = function() return { { id = "option_ui_r_mode" }, { id = "option_advanced_video" } } end,
			OptionsWindowTriggerPartialRefresh = function(element, event) assert(element == "e" and event == "v") refreshed = refreshed + 1 end }
		setmetatable(m, { __newindex = function() error("a new module variable") end })
		package.loaded[name] = m
		return m
	end
end
package.preload["LUI.mp_menus.main"] = function() require("LUI.PCOptions") require("LUI.mp_hud.inGamePCOptions") return true end
package.preload["LUI.broken"] = function() error("on purpose") end
"""
CHECKS = """
for _, name in ipairs({ "LUI.PCOptions", "LUI.mp_hud.inGamePCOptions" }) do
	refreshed = 0
	dvars = { com_maxfps = 85, com_menuMaxFps = 240, com_loadingMaxFps = 77, cg_fovScale = 1.6 }
	local options = package.loaded[name].VideoOptionsFeeder()
	local ids = {}
	for i, option in ipairs(options) do ids[i] = option.id end
	ids = table.concat(ids, " ")
	assert(ids == "option_ui_r_mode option_com_maxfps option_com_menuMaxFps option_com_loadingMaxFps option_cg_fovScale option_advanced_video", ids)
	local function check(i, label, shown, left, right)
		local option = options[i]
		local p = option.properties
		assert(option.type == "UIGenericButton" and not option.disabledFunc())
		assert(option.handlers.element_refresh == "content_refresh")
		assert(p.style and p.substyle == "sub" and p.variant == "select" and p.text_align_with_content == 1)
		assert(p.button_text == label, p.button_text)
		assert(p.button_display_func("e", "v") == shown, p.button_display_func())
		p.button_left_func("e", "v")
		assert(p.button_display_func() == left, p.button_display_func())
		p.button_right_func("e", "v")
		p.button_right_func("e", "v")
		assert(p.button_display_func() == right, p.button_display_func())
	end
	check(2, "Max FPS", "85", "75", "90")
	check(3, "Menu FPS Limit", "240", "200", "250")
	check(4, "Loading Screen FPS Limit", "77", "75", "85")
	check(5, "Field of View Scale", "1.60", "1.55", "1.65")
	assert(dvars.com_maxfps == 90 and dvars.com_menuMaxFps == 250 and dvars.com_loadingMaxFps == 85)
	assert(math.abs(dvars.cg_fovScale - 1.65) < 0.001 and refreshed == 12)
	-- round the ends of the list
	local p = options[2].properties
	for i = 1, 40 do
		if dvars.com_maxfps == 1000 then break end
		p.button_right_func("e", "v")
	end
	assert(dvars.com_maxfps == 1000)
	p.button_right_func("e", "v")
	assert(dvars.com_maxfps == 0 and p.button_display_func() == "Unlimited")
	-- before the client game has made it: left out
	dvars.cg_fovScale = nil
	assert(#package.loaded[name].VideoOptionsFeeder() == 5)
end
assert(SliderBounds.FOV.Min == 40 and SliderBounds.FOV.Max == 120)
"""
# the version in the menus' corner (P0074)
VERSION = """
dvars = { ui_drawBuildNumber = false }
assert(Engine.GetBuildNumber() == "" and asked == nil)
dvars.ui_drawBuildNumber = true
assert(Engine.GetBuildNumber(5) == "4.00.9" and asked[1] == 5)
"""


class Lua:
    """The state between calls: what each call wrote to the game's memory is there for the next."""

    def __init__(self, env):
        from unicorn import x86_const as x
        self.env, self.memory, self.printed, self.registered, self.x = env, {}, [], [], x
        env.machine.on_import("kernel32.dll!GetSystemInfo", lambda mu: mu.mem_write(mu.reg_read(x.UC_X86_REG_RCX), struct.pack(
            "<IIQQQIIIHH", 9, 0x1000, 0x10000, 0x7FFFFFFEFFFF, 3, 2, 8664, 0x10000, 6, 0)))
        heap = (va("iw6s@gfx_d3d/r_rendercmds.cpp@@s_backEndData") + 0xFFFF) & ~0xFFFF
        self.fakes = {
            ALLOCATE: lambda mu: heap,
            "?Sys_IsMainThread@@YA_NXZ": lambda mu: 1, "?Sys_IsServerThread@@YA_NXZ": lambda mu: 0,
            "?Sys_EnterCriticalSection@@YAXW4CriticalSection@@@Z": lambda mu: None,
            "?Sys_LeaveCriticalSection@@YAXW4CriticalSection@@@Z": lambda mu: None,
            "?LUI_ReportMemoryUsage@@YAXXZ": lambda mu: None,
            "?Con_Print@@YAXPEBD@Z": lambda mu: self.printed.append(text_at(mu, mu.reg_read(x.UC_X86_REG_RCX)).decode()),
            "?Dvar_RegisterBool@@YAPEBUdvar_t@@PEBD_NI0@Z":
                lambda mu: self.registered.append(text_at(mu, mu.reg_read(x.UC_X86_REG_RCX)).decode()),
            "?Dvar_RegisterFloat@@YAPEBUdvar_t@@PEBDMMMI0@Z":
                lambda mu: self.registered.append(text_at(mu, mu.reg_read(x.UC_X86_REG_RCX)).decode()),
        }
        for at, data in ((0x14098DF64, b"\x01"),                       # the front end's
                         (0x143BBA200, struct.pack("<I", 0x700000))):  # the size of its memory
            self.memory.update((at + i, data[i:i + 1]) for i in range(len(data)))
        self.call(INITIALIZE, [], "void")
        self.state = self.call(CREATE, [], "int64")

    def call(self, symbol, args, ret):
        env = self.env

        def setup(w):
            begin(w.m)
            for start in sorted(a for a in self.memory if a - 1 not in self.memory):
                end = start
                while end in self.memory:
                    end += 1
                w.write(start, b"".join(self.memory[a] for a in range(start, end)))
        hooks = {}
        for s, fn in self.fakes.items():
            for a in ([s] if isinstance(s, int) else [env.dll.exports.get(s), env.table.get(s)]):
                if a:
                    hooks[a] = fn
        at = symbol if isinstance(symbol, int) else env.va(symbol)
        value, _, written, _ = env.machine.call(at, args, ret, setup, hooks, {}, 80_000_000)
        assert not isinstance(value, str), (symbol, value)
        self.memory.update(written)
        return value

    def run(self, name, text):
        return self.call(RUN, [name.encode() + b"\0", text.encode() + b"\0", self.state], "char")

    def load(self, name):
        return self.call(LOAD, [name.encode() + b"\0", self.state], "char")


def test_options_are_added(env):
    lua = Lua(env)
    assert lua.run("stand-ins", STAND_INS), lua.printed
    assert lua.load("LUI.mp_menus.main") and not lua.printed, lua.printed
    assert lua.registered == ["cg_fovScale", "ui_drawBuildNumber"]
    assert lua.run("checks", CHECKS), lua.printed
    assert lua.run("version", VERSION), lua.printed


def test_errors_are_printed_and_change_nothing(env):
    lua = Lua(env)
    assert lua.run("stand-ins", STAND_INS), lua.printed
    assert not lua.load("LUI.broken")
    assert lua.printed[0].startswith("Failed to fully load and execute file LUI.broken") and "on purpose" in lua.printed[1]
    assert not lua.run("bad", "this is not lua")
    assert "Lua error in bad" in lua.printed[2] and "expected near 'is'" in lua.printed[3], lua.printed
    # an interface without what the script needs: the menus load, and the console says what is missing
    lua.printed.clear()
    assert lua.run("less", "MBh = nil SliderBounds = nil")
    assert lua.load("LUI.mp_menus.main") and not lua.printed
