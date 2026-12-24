// qcommon/dvar_cmds.cpp, enhanced: a dvar named alone says what it is, and one that can't be set as asked says why (P0073).
// The Store build has the 360 client's Dvar_Command with every print compiled out (B0133).

#include "enhanced/console.h"
#include "qcommon/cmd.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#include <string.h>

void Com_sprintf(char *dest, int size, const char *fmt, ...);
void Dvar_GetCombinedString(char *const combined, int first);
DvarValue Dvar_StringToValue(unsigned char type, DvarLimits domain, const char *string);

#define ANY_FLOAT 3.4028234663852886e+38f

// "from a to b", "a or bigger", "b or smaller" or nothing
static void RangeToString(char *text, int size, bool hasMin, bool hasMax, const char *min, const char *max)
{
	if (hasMin && hasMax)
		Com_sprintf(text, size, " from %s to %s", min, max);
	else if (hasMin)
		Com_sprintf(text, size, " %s or bigger", min);
	else if (hasMax)
		Com_sprintf(text, size, " %s or smaller", max);
	else
		text[0] = 0;
}

// (360 client's Dvar_DomainToString_Internal, universal/dvar.cpp:1441, in its words)
void Dvar_DomainToString(const dvar_t *dvar, char *text, int size)
{
	char range[128], min[32], max[32];
	const DvarLimits &domain = dvar->domain;
	int components = 0;
	switch (dvar->type)
	{
	case DVAR_TYPE_BOOL:
		I_strncpyz(text, "Domain is 0 or 1", size);
		return;
	case DVAR_TYPE_FLOAT:
		break;
	case DVAR_TYPE_FLOAT_2:
		components = 2;
		break;
	case DVAR_TYPE_FLOAT_3:
	case DVAR_TYPE_FLOAT_3_COLOR:
		components = 3;
		break;
	case DVAR_TYPE_FLOAT_4:
		components = 4;
		break;
	case DVAR_TYPE_INT:
		Com_sprintf(min, sizeof(min), "%i", domain.integer.min);
		Com_sprintf(max, sizeof(max), "%i", domain.integer.max);
		RangeToString(range, sizeof(range), domain.integer.min != (int)0x80000000, domain.integer.max != 0x7FFFFFFF, min, max);
		Com_sprintf(text, size, "Domain is any integer%s", range);
		return;
	case DVAR_TYPE_ENUM:
		I_strncpyz(text, "Domain is one of the following:", size);
		for (int i = 0; i < domain.enumeration.stringCount; i++)
		{
			const int used = (int)strlen(text);
			if (used + 64 > size)
				return;
			Com_sprintf(&text[used], size - used, "\n  %2i: %s", i, domain.enumeration.strings[i]);
		}
		return;
	case DVAR_TYPE_STRING:
		I_strncpyz(text, "Domain is any text", size);
		return;
	case DVAR_TYPE_COLOR:
		I_strncpyz(text, "Domain is any 4-component color, in RGBA format", size);
		return;
	default:
		text[0] = 0;
		return;
	}
	Com_sprintf(min, sizeof(min), "%g", domain.value.min);
	Com_sprintf(max, sizeof(max), "%g", domain.value.max);
	RangeToString(range, sizeof(range), domain.value.min > -ANY_FLOAT, domain.value.max < ANY_FLOAT, min, max);
	if (!components)
		Com_sprintf(text, size, "Domain is any number%s", range);
	else if (range[0])
		Com_sprintf(text, size, "Domain is any %iD vector with components%s", components, range);
	else
		Com_sprintf(text, size, "Domain is any %iD vector", components);
}

static void PrintDomain(const dvar_t *dvar)
{
	char domain[2048];
	Dvar_DomainToString(dvar, domain, sizeof(domain));
	Con_Print(domain);
}

// Why the value asked for isn't the dvar's now, nor waiting to be
static void PrintIfNotSet(const dvar_t *dvar, const char *string)
{
	const DvarValue asked = Dvar_StringToValue(dvar->type, dvar->domain, string);
	const bool valid = Dvar_ValueInDomain(dvar->type, asked, dvar->domain);
	char text[1024];
	if (!valid)
	{
		Com_sprintf(text, sizeof(text), "'%s' is not a valid value for dvar '%s'\n", string, dvar->name);
		Con_Print(text);
		PrintDomain(dvar);
		return;
	}
	if (Dvar_ValuesEqual(dvar->type, asked, dvar->current))
		return;
	if (!Dvar_ValuesEqual(dvar->type, dvar->current, dvar->latched))
	{
		Com_sprintf(text, sizeof(text), "%s will be changed upon restarting.\n", dvar->name);
		Con_Print(text);
		return;
	}
	const char *why = dvar->flags & DVAR_READ_ONLY         ? "read only"
	                  : dvar->flags & DVAR_WRITE_PROTECTED ? "write protected"
	                  : dvar->flags & DVAR_CHEAT           ? "cheat protected"
	                                                       : "not to be changed now";
	Com_sprintf(text, sizeof(text), "%s is %s.\n", dvar->name, why);
	Con_Print(text);
}

// Store 140463CE0 (faithful: src/qcommon/dvar_cmds.cpp)
int Dvar_Command()
{
	char combined[4096];

	const dvar_t *dvar = Dvar_FindVar(Cmd_Argv(0));
	if (!dvar)
		return 0;
	if (Cmd_Argc() != 1)
	{
		const char *dvarName = Cmd_Argv(0);
		Dvar_GetCombinedString(combined, 1);
		Dvar_SetCommand(dvarName, combined);
		PrintIfNotSet(dvar, combined);
		return 1;
	}

	char current[1024], text[2200];
	I_strncpyz(current, Dvar_DisplayableValue(dvar), sizeof(current));
	Com_sprintf(text, sizeof(text), "\"%s\" is: \"%s^7\" default: \"%s^7\"\n", dvar->name, current,
	            Dvar_ValueToString(dvar, dvar->reset));
	Con_Print(text);
	if (!Dvar_ValuesEqual(dvar->type, dvar->current, dvar->latched))
	{
		Com_sprintf(text, sizeof(text), "latched: \"%s^7\"\n", Dvar_DisplayableLatchedValue(dvar));
		Con_Print(text);
	}
	if (const char *description = Dvar_GetDescription(dvar))
		Con_Print(description);
	PrintDomain(dvar);
	return 1;
}
