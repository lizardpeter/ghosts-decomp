// universal/dvar.cpp, enhanced: settings the player may change, kept in players2/config_mp.cfg (P0070), and different
// defaults (P0071).
//
// The game already saves every DVAR_ARCHIVE dvar (Com_WriteConfiguration in Com_Frame) and reads the file back at startup,
// so all a setting needs is the right flags. Every registration by the game's code comes through these two functions (the
// original's registrations all call its out-of-line Dvar_Register*), and a rule changes what it asks for:
//
//   cg_fov        40 to 120 degrees (65 to 80 in the original, B0022)
//   cg_fovScale   not a cheat, kept; default 1.6
//   com_maxfps    kept (the original forgets it at exit)
//   r_vsync       default off
//
// A dvar the config file made before the code registered it is an external string dvar without DVAR_SCRIPTINFO; the
// original stops with an error when the code then registers a script dvar (cg_fovScale) under that name, unless it throws
// the value away as it does for a cheat. The flag is added to it first here.

#include "client/client.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

const dvar_t *Dvar_RegisterNew(const char *dvarName, unsigned char type, unsigned int flags, DvarValue value,
                               DvarLimits domain, const char *description);
void Dvar_Reregister(dvar_t *dvar, const char *dvarName, unsigned char type, unsigned int flags, DvarValue resetValue,
                     DvarLimits domain, const char *description);

static const dvar_t *RegisterSetting(const char *dvarName, unsigned char type, unsigned int flags, DvarValue value,
                                     DvarLimits domain, const char *description)
{
	dvar_modifiedFlags |= flags;
	dvar_t *dvar = Dvar_FindMalleableVar(dvarName);
	if (!dvar)
		return Dvar_RegisterNew(dvarName, type, flags, value, domain, description);
	if ((dvar->flags & DVAR_EXTERNAL) && (flags & DVAR_SCRIPTINFO) && (flags & DVAR_ARCHIVE) && !(flags & DVAR_CHEAT))
		Dvar_AddFlags(dvar, DVAR_SCRIPTINFO);
	Dvar_Reregister(dvar, dvarName, type, flags, value, domain, description);
	return dvar;
}

const dvar_t *Dvar_RegisterFloat(const char *dvarName, float value, float min, float max, unsigned int flags,
                                 const char *description)
{
	if (!I_stricmp(dvarName, "cg_fov"))
	{
		min = 40.0f;
		max = 120.0f;
	}
	else if (!I_stricmp(dvarName, "cg_fovScale"))
	{
		flags = (flags & ~DVAR_CHEAT) | DVAR_ARCHIVE;
		value = 1.6f;
	}

	DvarValue dvarValue;
	DvarLimits dvarDomain;
	dvarValue.value = value;
	dvarDomain.value.min = min;
	dvarDomain.value.max = max;
	return RegisterSetting(dvarName, DVAR_TYPE_FLOAT, flags, dvarValue, dvarDomain, description);
}

const dvar_t *Dvar_RegisterInt(const char *dvarName, int value, int min, int max, unsigned int flags,
                               const char *description)
{
	if (!I_stricmp(dvarName, "r_vsync"))
		value = 0;
	else if (!I_stricmp(dvarName, "com_maxfps"))
		flags |= DVAR_ARCHIVE;

	DvarValue dvarValue;
	DvarLimits dvarDomain;
	dvarValue.integer = value;
	dvarDomain.integer.min = min;
	dvarDomain.integer.max = max;
	return RegisterSetting(dvarName, DVAR_TYPE_INT, flags, dvarValue, dvarDomain, description);
}
