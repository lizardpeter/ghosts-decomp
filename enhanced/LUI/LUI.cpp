// LUI/LUI.cpp, enhanced: the enhanced build's settings in the game's own options menus (P0075), and Lua errors in the console.
//
// The menus are Lua modules the game requires from its fastfiles: LUI.PCOptions (the main menu's options) and
// LUI.mp_hud.inGamePCOptions (a match's), whose VideoOptionsFeeder makes the Video page's list of options, and the advanced
// pages, whose field of view option runs from SliderBounds.FOV.Min to Max. Once LUI.mp_menus.main has required them all, the
// script below, given to the Lua compiler as text, puts itself in front of both feeders and widens the bounds. Nothing of the
// game's is replaced or changed on disk. The script also empties the version number the menus show in their corner (P0074). If the script fails the menus are the original's and the console says why.

#include "LUI/lua_hks.h"
#include "client/client.h"
#include "enhanced/console.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#include <string.h>

void Com_sprintf(char *dest, int size, const char *fmt, ...);
void LUI_EnterLua();
void LUI_LeaveLua();

const char lui_enhancedOptions[] = R"lua(
-- An option with a list of values, as LUI.PCOptions' own OptionFactory makes them, for int and float dvars. A value set
-- elsewhere that isn't in the list is added where it belongs.
local function Option(module, dvar, label, kind, list, text)
	local get, set = Engine["GetDvar" .. kind], Engine["SetDvar" .. kind]
	local now = get(dvar)
	if now == nil then
		return nil
	end
	local values, index = {}, nil
	for _, value in ipairs(list) do
		if not index then
			if math.abs(value - now) < 0.001 then
				index = #values + 1
			elseif value > now and value ~= 0 and now ~= 0 then
				values[#values + 1] = now
				index = #values
			end
		end
		values[#values + 1] = value
	end
	if not index then
		values[#values + 1] = now
		index = #values
	end
	local function Step(by)
		return function(element, event)
			index = (index - 1 + by) % #values + 1
			set(dvar, values[index])
			module.OptionsWindowTriggerPartialRefresh(element, event)
		end
	end
	return {
		type = "UIGenericButton",
		id = "option_" .. dvar,
		disabledFunc = function() return false end,
		properties = {
			style = GenericButtonSettings.Styles.GlassButton,
			substyle = GenericButtonSettings.Styles.GlassButton.SubStyles.SubMenu,
			variant = GenericButtonSettings.Variants.Select,
			button_text = Engine.Localize(Engine.MarkLocalized(label)),
			text_padding_with_content = 10,
			text_align_with_content = LUI.Alignment.Left,
			button_display_func = function() return text(values[index]) end,
			button_left_func = Step(-1),
			button_right_func = Step(1),
		},
		handlers = { element_refresh = MBh.EmitEvent("content_refresh") },
	}
end

local function Fps(value)
	return value == 0 and "Unlimited" or string.format("%d", value)
end

local rates = { 0, 30, 60, 75, 85, 90, 100, 120, 125, 144, 165, 180, 200, 240, 250, 300, 333, 360, 400, 480, 500, 1000 }
local scales = {}
for i = 4, 40 do
	scales[#scales + 1] = i / 20
end

local function Extend(name)
	local module = package.loaded[name]
	if type(module) ~= "table" or type(module.VideoOptionsFeeder) ~= "function" then
		return
	end
	local original = module.VideoOptionsFeeder
	module.VideoOptionsFeeder = function(...)
		local options = original(...)
		-- before the last one, which opens the advanced page
		local function Add(option)
			if option then
				table.insert(options, #options, option)
			end
		end
		Add(Option(module, "com_maxfps", "Max FPS", "Int", rates, Fps))
		Add(Option(module, "com_menuMaxFps", "Menu FPS Limit", "Int", rates, Fps))
		Add(Option(module, "com_loadingMaxFps", "Loading Screen FPS Limit", "Int", rates, Fps))
		Add(Option(module, "cg_fovScale", "Field of View Scale", "Float", scales,
			function(value) return string.format("%.2f", value) end))
		return options
	end
end

Extend("LUI.PCOptions")
Extend("LUI.mp_hud.inGamePCOptions")
if SliderBounds and SliderBounds.FOV then
	SliderBounds.FOV.Min = 40
	SliderBounds.FOV.Max = 120
end

-- The version in the menus' corner (LUI.ButtonHelperText asks for it when it makes a menu): empty unless ui_drawBuildNumber
if type(Engine) == "table" and type(Engine.GetBuildNumber) == "function" then
	local original = Engine.GetBuildNumber
	Engine.GetBuildNumber = function(...)
		if Engine.GetDvarBool("ui_drawBuildNumber") then
			return original(...)
		end
		return ""
	end
end
)lua";

struct LuaText
{
	const char *text;
	unsigned long long size;
};

static const char *LUI_ReadText(lua_State *luaVM, void *data, unsigned long long *size)
{
	LuaText *source = (LuaText *)data;
	const char *text = source->text;
	*size = source->size;
	source->text = nullptr;
	source->size = 0;
	return *size ? text : nullptr;
}

// (faithful: src/LUI/LUI.cpp) The original's prints are empty; these go to the console.
void LUI_Error(const char *message, lua_State *luaVM)
{
	HksObject *top = luaVM->top - 1;
	const char *error = top >= luaVM->base ? hks_obj_tolstring(luaVM, top, nullptr) : nullptr;
	Con_Print(message);
	if (error)
		Con_Print(error);
	luaVM->top--;
}

bool LUI_RunText(const char *name, const char *text, lua_State *luaVM)
{
	LUI_EnterLua();
	LuaText source = {text, strlen(text)};
	const bool ran = !hks_load(luaVM, hks_CompilerSettings(luaVM), LUI_ReadText, &source, name) && !lua_pcall(luaVM, 0, 0, 0);
	if (!ran)
	{
		char message[256];
		Com_sprintf(message, sizeof(message), "Lua error in %s:\n", name);
		LUI_Error(message, luaVM);
	}
	LUI_LeaveLua();
	return ran;
}

// Store 140218A20 (faithful: src/LUI/LUI.cpp)
bool LUI_LoadLuaFile(const char *filename, lua_State *luaVM)
{
	LUI_EnterLua();
	const HksObject globals = luaVM->globals;
	hksi_lua_pushlstring(luaVM, "require", 7);
	luaVM->top[-1] = hks_obj_getfield(luaVM, globals, luaVM->top[-1]);
	hksi_lua_pushlstring(luaVM, filename, strlen(filename));
	const bool loaded = !lua_pcall(luaVM, 1, 0, 0);
	if (!loaded)
	{
		char message[256];
		Com_sprintf(message, sizeof(message), "Failed to fully load and execute file %s\n", filename);
		LUI_Error(message, luaVM);
	}
	LUI_LeaveLua();
	if (loaded && !I_stricmp(filename, "LUI.mp_menus.main"))
	{
		// cg_fovScale is the client game's and only there once a match has started; the menu needs it before
		Dvar_RegisterFloat("cg_fovScale", 1.0f, 0.2f, 2.0f, DVAR_CHEAT | DVAR_SCRIPTINFO, "Scale applied to the field of view");
		Dvar_RegisterBool("ui_drawBuildNumber", false, DVAR_ARCHIVE, "Draw the build number over the main menu");
		LUI_RunText("enhanced options", lui_enhancedOptions, luaVM);
	}
	return loaded;
}
