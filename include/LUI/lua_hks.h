// The Havok Script (Lua 5.1) functions the interface uses. Types and prototypes from the PS4 server PDB (iw6_ds_ps4); the
// offsets in lua_State are the Store build's.
#pragma once

struct HksObject  // 0x10
{
	unsigned int t;  // low 4 bits: the type (0 nil, 1 boolean, 3 number, 4 string, 5 table, 9 and 10 functions)
	union
	{
		void *ptr;
		float number;
		int boolean;
	} v;
};
static_assert(sizeof(HksObject) == 0x10, "HksObject");

struct HksCompilerSettings
{
	int m_emitStructCode;
	const char **m_stripNames;
	int m_emitGlobalMemoization;
	int _m_isHksGlobalMemoTestingMode;
	int m_bytecodeSharingFormat;
	void *m_enableIntLiterals;
};
static_assert(sizeof(HksCompilerSettings) == 0x28, "HksCompilerSettings");

struct HksGlobal;  // 1.5 KB; its compiler settings are at +0x560

struct lua_State
{
	unsigned char unknown00[0x10];
	HksGlobal *m_global;
	unsigned char unknown18[0x48 - 0x18];
	HksObject *top;           // of m_apistack
	HksObject *base;
	HksObject *alloc_top;
	unsigned char unknown60[0x70 - 0x60];
	HksObject globals;
};
static_assert(__builtin_offsetof(lua_State, top) == 0x48, "lua_State (Store)");
static_assert(__builtin_offsetof(lua_State, globals) == 0x70, "lua_State (Store)");

inline HksCompilerSettings &hks_CompilerSettings(lua_State *L)
{
	return *(HksCompilerSettings *)((char *)L->m_global + 0x560);
}

int hks_load(lua_State *L, const HksCompilerSettings &options, const char *(*reader)(lua_State *, void *, unsigned long long *),
             void *data, const char *chunkname);
int lua_pcall(lua_State *L, int nargs, int nresults, int errfunc);
void hksi_lua_pushlstring(lua_State *L, const char *s, unsigned long long len);
HksObject hks_obj_getfield(lua_State *L, HksObject table, HksObject key);
const char *hks_obj_tolstring(lua_State *L, HksObject *obj, unsigned long long *len);
