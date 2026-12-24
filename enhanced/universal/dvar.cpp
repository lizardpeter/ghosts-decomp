// universal/dvar.cpp, enhanced: settings the player may change, kept in players2/config_mp.cfg (P0070), and different
// defaults (P0071); the server's cg_fovScale kept apart from the player's (P0076); and what the code says each dvar is for, which the original throws away, for the console (P0073).
//
// The game already saves every DVAR_ARCHIVE dvar (Com_WriteConfiguration in Com_Frame) and reads the file back at startup,
// so all a setting needs is the right flags. Every registration by the game's code comes through one of the twelve
// Dvar_Register* functions (the original's code all calls them out of line), and with those of src/ in place of the original's
// through Dvar_RegisterVariant here, where a rule changes what it asks for:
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
#include "enhanced/console.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#include <stdlib.h>
#include <string.h>

#include "iw6_static.h"
#define IW6_SOURCE "universal/dvar.cpp"

// What the server's scripts last asked cg_fovScale to be (P0076); the view is scaled by it and by the player's setting.
static float s_serverFovScale = 1.0f;

float Dvar_GetServerFovScale()
{
	return s_serverFovScale;
}

#define MAX_DVARS 4352
IW6_STATIC dvar_t dvarPool[MAX_DVARS] IW6_AT("", "dvarPool");

const dvar_t *Dvar_RegisterNew(const char *dvarName, unsigned char type, unsigned int flags, DvarValue value,
                               DvarLimits domain, const char *description);
void Dvar_Reregister(dvar_t *dvar, const char *dvarName, unsigned char type, unsigned int flags, DvarValue resetValue,
                     DvarLimits domain, const char *description);

// The descriptions, copied (some may be made in a buffer), by the dvar's place in the pool; 0 is none.
static char s_descriptionText[512 * 1024];
static int s_descriptionTextUsed = 1;
static int s_descriptions[MAX_DVARS];

const char *Dvar_GetDescription(const dvar_t *dvar)
{
	const long long index = dvar - dvarPool;
	if (index < 0 || index >= MAX_DVARS || !s_descriptions[index])
		return nullptr;
	return &s_descriptionText[s_descriptions[index]];
}

static void KeepDescription(const dvar_t *dvar, const char *description)
{
	const long long index = dvar - dvarPool;
	if (!description || !*description || index < 0 || index >= MAX_DVARS || s_descriptions[index])
		return;
	const int size = (int)strlen(description) + 1;
	if (size > (int)sizeof(s_descriptionText) - s_descriptionTextUsed)
		return;
	memcpy(&s_descriptionText[s_descriptionTextUsed], description, size);
	s_descriptions[index] = s_descriptionTextUsed;
	s_descriptionTextUsed += size;
}

// universal/dvar.cpp:2883 on the 360 (faithful: src/universal/dvar.cpp; inlined into every Dvar_Register* in the Store build)
const dvar_t *Dvar_RegisterVariant(const char *dvarName, unsigned char type, unsigned int flags, DvarValue value,
                                   DvarLimits domain, const char *description)
{
	if (type == DVAR_TYPE_FLOAT && !I_stricmp(dvarName, "cg_fov"))
	{
		domain.value.min = 40.0f;
		domain.value.max = 120.0f;
	}
	else if (type == DVAR_TYPE_FLOAT && !I_stricmp(dvarName, "cg_fovScale"))
	{
		flags = (flags & ~DVAR_CHEAT) | DVAR_ARCHIVE;
		value.value = 1.6f;
		s_serverFovScale = 1.0f;  // the client game registers it at each map's start
	}
	else if (type == DVAR_TYPE_INT && !I_stricmp(dvarName, "com_maxfps"))
	{
		flags |= DVAR_ARCHIVE;
	}
	else if (type == DVAR_TYPE_INT && !I_stricmp(dvarName, "r_vsync"))
	{
		value.integer = 0;
	}

	dvar_modifiedFlags |= flags;
	const dvar_t *registered;
	dvar_t *dvar = Dvar_FindMalleableVar(dvarName);
	if (!dvar)
	{
		registered = Dvar_RegisterNew(dvarName, type, flags, value, domain, description);
	}
	else
	{
		if ((dvar->flags & DVAR_EXTERNAL) && (flags & DVAR_SCRIPTINFO) && (flags & DVAR_ARCHIVE) && !(flags & DVAR_CHEAT))
			Dvar_AddFlags(dvar, DVAR_SCRIPTINFO);
		Dvar_Reregister(dvar, dvarName, type, flags, value, domain, description);
		registered = dvar;
	}
	KeepDescription(registered, description);
	return registered;
}

// Store 14053EF60, universal/dvar.cpp:3455 on the 360. The original's, but cg_fovScale from the server is kept apart from
// the player's setting (P0076), within the limits the dvar has.
const dvar_t *Dvar_SetFromStringByNameFromSource(const char *dvarName, const char *string, DvarSetSource source)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (!dvar)
		return Dvar_RegisterString(dvarName, string, DVAR_EXTERNAL, "External Dvar");
	if (source == DVAR_SOURCE_SERVERCMD && dvar->type == DVAR_TYPE_FLOAT && !I_stricmp(dvarName, "cg_fovScale"))
	{
		const float scale = (float)atof(string);
		if (scale >= dvar->domain.value.min && scale <= dvar->domain.value.max)
			s_serverFovScale = scale;
		return dvar;
	}
	Dvar_SetFromStringFromSource(dvar, string, source);
	return dvar;
}
