// qcommon/dvar_cmds.cpp: the console commands that read and set dvars, and what the config file is written from.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses, with the PS4 server's
// names, prototypes and line numbers (iw6_ds_ps4, PDB); the config writer, which the server lacks, has the 360 client's names.
// The Store build prints nothing: naming a dvar alone does nothing where the server prints its value.

#include <string.h>

#include <iw6_static.h>

#include "client/client.h"
#include "qcommon/cmd.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#define IW6_SOURCE "qcommon/dvar_cmds.cpp"

IW6_STATIC bool g_setaEnabled IW6_AT("", "g_setaEnabled");
// The dvars "seta" may set and keep although the code registered them without DVAR_ARCHIVE
IW6_STATIC const char *exemptionList[6] IW6_AT("", "exemptionList") IW6_INIT(= {
	"cl_freelook", "cl_mouseAccel", "m_filter", "m_pitch", "sensitivity", "ui_mousePitch" });

void I_strncat(char *dest, int size, const char *src);
int FS_Printf(__int64 h, const char *fmt, ...);  // universal/com_files.cpp

// Store 140463DB0, qcommon/dvar_cmds.cpp:117. The command's arguments from `first` on, with a space between; what would pass
// 4094 characters is left out.
void Dvar_GetCombinedString(char *const combined, int first)
{
	const int c = Cmd_Argc();
	int l = 0;
	combined[0] = 0;
	for (int i = first; i < c; i++)
	{
		l += (int)strlen(Cmd_Argv(i)) + 1;
		if (l >= 4096 - 2)
			break;
		I_strncat(combined, 4096, Cmd_Argv(i));
		if (i != c - 1)
			I_strncat(combined, 4096, " ");
	}
}

// Store 140463CE0, qcommon/dvar_cmds.cpp:146. A line whose first word is a dvar: "name value" sets it.
int Dvar_Command()
{
	char combined[4096];

	const dvar_t *v = Dvar_FindVar(Cmd_Argv(0));
	if (!v)
		return 0;
	if (Cmd_Argc() != 1)
	{
		const char *dvarName = Cmd_Argv(0);
		Dvar_GetCombinedString(combined, 1);
		Dvar_SetCommand(dvarName, combined);
	}
	return 1;
}

// qcommon/dvar_cmds.cpp:179 (inlined into Dvar_ToggleInternal in the Store build)
static bool Dvar_ToggleSimple(const dvar_t *dvar)
{
	switch (dvar->type)
	{
	case DVAR_TYPE_BOOL:
		Dvar_SetBoolFromSource(dvar, !dvar->current.enabled, DVAR_SOURCE_EXTERNAL);
		return true;
	case DVAR_TYPE_FLOAT:
		if (dvar->domain.value.min <= 0.0f && dvar->domain.value.max >= 1.0f)
			Dvar_SetFloatFromSource(dvar, dvar->current.value == 0.0f ? 1.0f : 0.0f, DVAR_SOURCE_EXTERNAL);
		else
			Dvar_SetFloatFromSource(dvar, dvar->current.value == dvar->domain.value.min ? dvar->domain.value.max
			                                                                          : dvar->domain.value.min,
			                        DVAR_SOURCE_EXTERNAL);
		return true;
	case DVAR_TYPE_INT:
		if (dvar->domain.integer.min <= 0 && dvar->domain.integer.max >= 1)
			Dvar_SetIntFromSource(dvar, dvar->current.integer == 0, DVAR_SOURCE_EXTERNAL);
		else
			Dvar_SetIntFromSource(dvar, dvar->current.integer == dvar->domain.integer.min ? dvar->domain.integer.max
			                                                                            : dvar->domain.integer.min,
			                      DVAR_SOURCE_EXTERNAL);
		return true;
	case DVAR_TYPE_ENUM:
		if (dvar->domain.enumeration.stringCount)
			Dvar_SetIntFromSource(dvar, (dvar->current.integer + 1) % dvar->domain.enumeration.stringCount,
			                      DVAR_SOURCE_EXTERNAL);
		return true;
	default:
		return false;
	}
}

// Store 1404645B0, qcommon/dvar_cmds.cpp:245. "toggle dvar" between two values, "toggle dvar a b c" through the list: to the one
// after the current, or to the first.
bool Dvar_ToggleInternal()
{
	if (Cmd_Argc() < 2)
		return false;
	const char *dvarName = Cmd_Argv(1);
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (!dvar)
		return false;
	if (Cmd_Argc() == 2)
		return Dvar_ToggleSimple(dvar);

	const char *currentValue = Dvar_DisplayableValue(dvar);
	for (int argIndex = 2; argIndex + 1 < Cmd_Argc(); argIndex++)
	{
		const char *argString = Cmd_Argv(argIndex);
		if (dvar->type == DVAR_TYPE_ENUM)
		{
			const char *enumString = Dvar_IndexStringToEnumString(dvar, argString);
			if (strlen(enumString))
				argString = enumString;
		}
		if (!I_stricmp(currentValue, argString))
		{
			Dvar_SetCommand(dvarName, Cmd_Argv(argIndex + 1));
			return true;
		}
	}
	const char *argString = Cmd_Argv(2);
	if (dvar->type == DVAR_TYPE_ENUM)
	{
		const char *enumString = Dvar_IndexStringToEnumString(dvar, argString);
		if (strlen(enumString))
			argString = enumString;
	}
	Dvar_SetCommand(dvarName, argString);
	return true;
}

// Store 1404648E0, qcommon/dvar_cmds.cpp:313
void Dvar_Toggle_f()
{
	Dvar_ToggleInternal();
}

// Store 1404648D0, qcommon/dvar_cmds.cpp:327. The value it printed is gone.
void Dvar_TogglePrint_f()
{
	Dvar_ToggleInternal();
}

// Store 140464520, qcommon/dvar_cmds.cpp:360
void Dvar_Set_f()
{
	char combined[4096];

	if (Cmd_Argc() < 3)
		return;
	if (!Dvar_IsValidName(Cmd_Argv(1)))
		return;
	Dvar_GetCombinedString(combined, 2);
	Dvar_SetCommand(Cmd_Argv(1), combined);
}

// Store 140464330, qcommon/dvar_cmds.cpp:652. Once "seta" is enabled it sets, and marks to be kept, a dvar nobody has registered
// yet or one already kept; the code's other dvars are left alone (but exemptionList's while only a config file made them).
void Dvar_SetA_f()
{
	if (!g_setaEnabled)
	{
		Dvar_Set_f();
		return;
	}
	if (Cmd_Argc() < 3)
		return;
	const dvar_t *dvar = Dvar_FindVar(Cmd_Argv(1));
	if (dvar)
	{
		if (!(dvar->flags & (DVAR_ARCHIVE | DVAR_EXTERNAL)))
			return;
		if ((dvar->flags & (DVAR_ARCHIVE | DVAR_EXTERNAL)) == DVAR_EXTERNAL)
		{
			int i = 0;
			while (I_stricmp(dvar->name, exemptionList[i]))
			{
				if (++i >= 6)
					return;
			}
		}
	}
	Dvar_Set_f();
	dvar = Dvar_FindVar(Cmd_Argv(1));
	if (dvar)
		Dvar_AddFlags(dvar, DVAR_ARCHIVE);
}

// Store 1404644A0, qcommon/dvar_cmds.cpp:709
void Dvar_SetFromDvar_f()
{
	if (Cmd_Argc() != 3)
		return;
	const dvar_t *dvar = Dvar_FindVar(Cmd_Argv(2));
	if (dvar)
	{
		const char *value = Dvar_DisplayableValue(dvar);
		Dvar_SetCommand(Cmd_Argv(1), value);
	}
}

// Store 1404642E0, qcommon/dvar_cmds.cpp:735
void Dvar_Reset_f()
{
	if (Cmd_Argc() != 2)
		return;
	const dvar_t *dvar = Dvar_FindVar(Cmd_Argv(1));
	if (dvar)
		Dvar_Reset(dvar, DVAR_SOURCE_EXTERNAL);
}

// Store 1404648F0 (360 client). A line of config_mp.cfg: every archived dvar, whatever its value.
void Dvar_WriteSingleVariable(const dvar_t *dvar, void *userData)
{
	const __int64 *f = (const __int64 *)userData;
	if (dvar->flags & DVAR_ARCHIVE)
	{
		const __int64 file = *f;
		const char *value = Dvar_DisplayableLatchedValue(dvar);
		FS_Printf(file, "seta %s \"%s\"\n", dvar->name, value);
	}
}

// Store 140464930 (360 client)
void Dvar_WriteVariables(__int64 f)
{
	Dvar_ForEach(Dvar_WriteSingleVariable, &f);
}

// Store 140463C30, qcommon/dvar_cmds.cpp:1294
void Dvar_AddCommands()
{
	IW6_STATIC cmd_function_s Dvar_Toggle_f_VAR IW6_AT("Dvar_AddCommands", "Dvar_Toggle_f_VAR");
	IW6_STATIC cmd_function_s Dvar_TogglePrint_f_VAR IW6_AT("Dvar_AddCommands", "Dvar_TogglePrint_f_VAR");
	IW6_STATIC cmd_function_s Dvar_Set_f_VAR IW6_AT("Dvar_AddCommands", "Dvar_Set_f_VAR");
	IW6_STATIC cmd_function_s Dvar_SetA_f_VAR IW6_AT("Dvar_AddCommands", "Dvar_SetA_f_VAR");
	IW6_STATIC cmd_function_s Dvar_Reset_f_VAR IW6_AT("Dvar_AddCommands", "Dvar_Reset_f_VAR");
	IW6_STATIC cmd_function_s Dvar_SetFromDvar_f_VAR IW6_AT("Dvar_AddCommands", "Dvar_SetFromDvar_f_VAR");

	Cmd_AddCommand("toggle", Dvar_Toggle_f, Dvar_Toggle_f_VAR);
	Cmd_AddCommand("togglep", Dvar_TogglePrint_f, Dvar_TogglePrint_f_VAR);
	Cmd_AddCommand("set", Dvar_Set_f, Dvar_Set_f_VAR);
	Cmd_AddCommand("seta", Dvar_SetA_f, Dvar_SetA_f_VAR);
	Cmd_AddCommand("reset", Dvar_Reset_f, Dvar_Reset_f_VAR);
	Cmd_AddCommand("setfromdvar", Dvar_SetFromDvar_f, Dvar_SetFromDvar_f_VAR);
}
