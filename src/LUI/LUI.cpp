// LUI/LUI.cpp (Store build): the menus' Lua.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses; names, prototypes and the
// split into functions are the 360 client's (x360_mp_0909, PDB).
//
// How the interface starts (LUI_CoD_Init, 140222960, once for the front end and once a match): LUI_CoD_CreateVM makes the Lua
// state and puts "CoD Lua loader" (14020FFB0) into package.loaders, LUI's own ui/LUI/LUI.lua runs, the root element is made, and
// LUI_LoadLuaFile("LUI.mp_menus.main") requires every other file. A file is a luafile asset (0x36), compiled, found by the name
// require builds with package.path ("ui/?.lua; ui_mp/?.lua;"); luaL_loadfile_FastFile (140210440) gives it to hks_load, which
// takes source text as well as compiled chunks (hks::CompilerFunc looks at the first byte).

#include "LUI/lua_hks.h"
#include "qcommon/qcommon.h"
#include "qcommon/threads.h"

#include "iw6_static.h"

#include <string.h>

#define IW6_SOURCE "LUI/LUI.cpp"

extern int unk_143AF5D08;   // how deep the thread that has LUI's critical section is in it (name unknown)
extern bool unk_143BB99CA;  // that thread is the main thread, or the server's (names unknown)
extern bool unk_143BB99CB;

void Com_sprintf(char *dest, int size, const char *fmt, ...);
bool Sys_IsServerThread();
void LUI_ReportMemoryUsage();
void sub_140226040(const char *text);  // prints; empty in the Store build (name unknown)
void sub_140226050(const char *text);  // reports an error; empty in the Store build (name unknown)

// LUI/LUI.cpp on the 360 (inlined into everything that uses the Lua state in the Store build)
void LUI_EnterLua()
{
	Sys_EnterCriticalSection(CRITSECT_LUI);
	unk_143AF5D08++;
	unk_143BB99CA = Sys_IsMainThread();
	unk_143BB99CB = Sys_IsServerThread();
}

void LUI_LeaveLua()
{
	if (--unk_143AF5D08 == 0)
	{
		unk_143BB99CA = false;
		unk_143BB99CB = false;
	}
	Sys_LeaveCriticalSection(CRITSECT_LUI);
}

// LUI/LUI.cpp on the 360 (inlined in the Store build): the error on top of the stack, taken off.
void LUI_Error(const char *message, lua_State *luaVM)
{
	LUI_ReportMemoryUsage();
	HksObject *top = luaVM->top - 1;
	const char *error = top >= luaVM->base ? hks_obj_tolstring(luaVM, top, nullptr) : nullptr;
	sub_140226040(message);
	sub_140226040(":\n");
	sub_140226040(error);
	sub_140226040("\n");
	luaVM->top--;
	sub_140226050(message);
}

// Store 140218A20, LUI/LUI.cpp:2542 on the 360. Requires a Lua module: "LUI.mp_menus.main" is ui/lui/mp_menus/main.lua.
bool LUI_LoadLuaFile(const char *filename, lua_State *luaVM)
{
	char message[256];

	LUI_EnterLua();
	const HksObject globals = luaVM->globals;
	hksi_lua_pushlstring(luaVM, "require", 7);
	const HksObject require = hks_obj_getfield(luaVM, globals, luaVM->top[-1]);
	luaVM->top[-1] = require;
	if (!filename)
	{
		luaVM->top->t = 0;
		luaVM->top++;
	}
	else
	{
		hksi_lua_pushlstring(luaVM, filename, strlen(filename));
	}
	if (!lua_pcall(luaVM, 1, 0, 0))
	{
		LUI_LeaveLua();
		return true;
	}
	Com_sprintf(message, sizeof(message), "Failed to fully load and execute file %s\n", filename);
	LUI_Error(message, luaVM);
	LUI_LeaveLua();
	return false;
}
