# Settings, console, menus and text

What Black Ops II's enhanced build has here (its patch ids), which Ghosts functions that is (Store addresses), and where it stands.
Records: `records/patches.tsv` P0070-P0075, `records/bugs.tsv` B0130-B0134.

| Black Ops II | Ghosts functions | State |
|---|---|---|
| P0018 cg_fov and cg_fovScale without cheats, kept | the twelve Dvar_Register* (14053D490 to 14053E1E0) | **done** (P0070). cg_fov was already kept and no cheat, but limited to 65-80 (B0022): now 40-120. cg_fovScale was a script cheat; a config file that set it would have stopped the original with "Script dvars..." |
| P0020 r_vsync off, cg_fovScale 1.6 | the same | **done** (P0071). The match's scripts set cg_fovScale to 1 as a map starts; that is now a second factor instead of a new value (P0076) |
| P0021 frame caps of menus and loading screens | SCR_UpdateScreen 14031B6A0 | **done** (P0072): com_menuMaxFps, com_loadingMaxFps. The original has Black Ops II's limits, 16 and 33 ms (B0131) |
| P0023 archived settings that were lost | Dvar_WriteVariables 140464930, Com_Frame 140460400 | **not needed**: Ghosts writes every archived dvar to players2/config_mp.cfg and reads it back. Only a flag was missing, on com_maxfps (B0130, P0070) |
| P0017 build number in the menus | UI_RefreshViewport 14050B110 (UI_DrawBuildNumber inlined) | **done** (P0074): ui_drawBuildNumber, default 0. The number players see is the menus' own (LUI.ButtonHelperText asks Engine.GetBuildNumber, 140242D70): the options script (P0075) empties it by the same setting |
| P0024 options in the settings menu | LUI_LoadLuaFile 140218A20 | **done** (P0075) for Max FPS, Menu FPS Limit, Loading Screen FPS Limit, Field of View Scale and the range of Field of View |
| P0026, P0117 developer console | CL_KeyEvent 14030F710, CL_CharEvent 14030F4B0, SCR_UpdateScreen, Dvar_Command 140463CE0, CL_ForwardCommandToServer 140313C80 | **done** (P0073). The Store build has none of it (B0132) |
| P0120, P0121 sharp text | the font texture as it loads: R_RegisterFont 140629C70, Load_Texture 14062BA80, SCR_UpdateScreen 14031B6A0 | **done** in the Vulkan build (docs/fonts.md). The text's back end needn't be rebuilt for it |
| P0122 the HUD's and the menus' art | the images as they load: Load_Texture 14062BA80 | **started** in the Vulkan build: 152 pictures (docs/hud-art.md) |
| P0123 equipment icons from their larger pictures | the same | not looked at |

## The console

~ opens and closes it; Shift+~ opens it with its output window. `enhanced/client/cl_console.cpp` lists the keys.

- A line is a command, with or without a slash, as in the 360 client. Black Ops II says a line without one in chat while connected.
- Commands go in by Cbuf_AddText, as key bindings do. The Store build's own cheat protection (`isCheatOverride`) is on only while a
  config file runs, so cheat dvars can be set from the console.
- New: `clear`, `echo`, `dvarlist [part]`, `cmdlist [part]`.
- The output window shows what the console, Dvar_Command and the Lua loader print. The game's own Com_Printf calls are compiled out
  of the Store build and can't be brought back without rebuilding each function that made one.
- Dvar descriptions are still passed to every Dvar_Register* call and dropped; the enhanced Dvar_RegisterVariant keeps them. A dvar
  registered before the functions are installed, or by a config file, has none.
- `monkeytoy 1`, the game's own dvar, keeps the console shut.

## The menus' Lua

LUI_CoD_Init (140222960) makes the state, runs ui/LUI/LUI.lua and has LUI_LoadLuaFile require "LUI.mp_menus.main", which requires
the rest: once for the front end and once a match. The files are compiled HavokScript in patch_code_post_gfx_mp.ff, but hks_load
(1401E0800) also compiles text. The enhanced LUI_LoadLuaFile uses that to run a script of ours after main.lua:

- LUI.PCOptions (main menu) and LUI.mp_hud.inGamePCOptions (match) make the Video page's list in VideoOptionsFeeder. The modules look
  it up by name each time, so putting a function in front of it is enough.
- LUI.AdvancedVideo builds the field of view list from SliderBounds.FOV.
- LockTable forbids new names in a module, not changing one.

luaL_loadfile_FastFile (140210440) and the loader (14020FFB0) needn't change. Its other branch, "ui/lui/ffotd.lua", takes text from
the online services and is left alone.

## Not verified

Nothing here has run in the game yet. The tests run the functions in the emulator. For the options, the game's own Lua state runs
the script on stand-ins for the modules; it was also tried on the two real compiled modules, which can't be in the repository.
