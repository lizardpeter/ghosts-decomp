// universal/dvar.cpp: console variables.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses, with the PS4 server's
// names, prototypes and line numbers (iw6_ds_ps4, PDB). What the Store build has of its own: every change to a dvar is
// bracketed by the data_validation check of the pool (sub_14017AB80 before, sub_14017AAE0 after), and the messages the
// server prints for a refused value (Dvar_Printf) are gone, so a refused set is silent.
//
// A dvar's value has three copies: `current`, `latched` (what a DVAR_LATCH dvar becomes at its next registration) and
// `reset`. String values are shared between the three when equal, and freed when the last one goes.

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <iw6_static.h>

#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#define IW6_SOURCE "universal/dvar.cpp"

#define DVAR_HASH_SIZE 1024
#define MAX_DVARS 4352
#define DVAR_INVALID_ENUM_INDEX -1337

struct TempPriority
{
	void *threadHandle;
	int oldPriority;
};

struct FastCriticalSection
{
	volatile long readCount;
	volatile long writeCount;
	TempPriority tempPriority;
};

extern int dvarCount;
extern int *sv_dvar_modifiedFlags;  // the server thread's dvar_modifiedFlags

IW6_STATIC bool isCheatOverride IW6_AT("", "isCheatOverride");
IW6_STATIC bool areDvarsSorted IW6_AT("", "areDvarsSorted");
IW6_STATIC bool isLoadingAutoExecGlobalFlag IW6_AT("", "isLoadingAutoExecGlobalFlag");
IW6_STATIC dvar_t *sortedDvars[MAX_DVARS] IW6_AT("", "sortedDvars");
IW6_STATIC dvar_t dvarPool[MAX_DVARS] IW6_AT("", "dvarPool");
IW6_STATIC dvar_t *dvarHashTable[DVAR_HASH_SIZE] IW6_AT("", "dvarHashTable");
IW6_STATIC FastCriticalSection g_dvarCritSect IW6_AT("", "g_dvarCritSect");

void Dvar_Sort();  // Store 14053FB50
extern "C" char *va(const char *format, ...);
void Com_sprintf(char *dest, int size, const char *fmt, ...);
extern "C" const char *CopyStringInternal(const char *in);
extern "C" void FreeStringInternal(const char *str);
bool Com_LogFileOpen();
void Com_CheckError();
void SV_WaitServer();
bool Sys_IsMainThread();
void Sys_Sleep(int msec);
void Sys_TempPriorityAtLeastNormalBegin(TempPriority *tempPriority);
void Sys_TempPriorityEnd(TempPriority *tempPriority);
extern "C" int sscanf(const char *str, const char *format, ...);

// The Store build's tamper check (src/client_mp/cl_input.cpp)
struct DataValidation;
extern DataValidation unk_140CFC520;
void sub_14017AB80(DataValidation *validation, const void *data, int offset, int size, bool force);
void sub_14017AAE0(DataValidation *validation, const void *data, int offset, int size);

static int Dvar_PoolOffset(const dvar_t *dvar)
{
	return (int)(dvar - dvarPool) * (int)sizeof(dvar_t);
}

static void Dvar_BeginChange(const dvar_t *dvar)
{
	sub_14017AB80(&unk_140CFC520, dvarPool, Dvar_PoolOffset(dvar), sizeof(dvar_t), false);
}

static void Dvar_EndChange(const dvar_t *dvar)
{
	sub_14017AAE0(&unk_140CFC520, dvarPool, Dvar_PoolOffset(dvar), sizeof(dvar_t));
}

static void Sys_LockRead(FastCriticalSection *critSect)
{
	__atomic_add_fetch(&critSect->readCount, 1, __ATOMIC_SEQ_CST);
	while (critSect->writeCount)
		Sys_Sleep(0);
}

static void Sys_UnlockRead(FastCriticalSection *critSect)
{
	__atomic_sub_fetch(&critSect->readCount, 1, __ATOMIC_SEQ_CST);
}

static void Sys_LockWrite(FastCriticalSection *critSect)
{
	TempPriority tempPriority;
	Sys_TempPriorityAtLeastNormalBegin(&tempPriority);
	while (true)
	{
		if (!critSect->readCount)
		{
			if (__atomic_add_fetch(&critSect->writeCount, 1, __ATOMIC_SEQ_CST) == 1 && !critSect->readCount)
				break;
			__atomic_sub_fetch(&critSect->writeCount, 1, __ATOMIC_SEQ_CST);
		}
		Sys_Sleep(0);
	}
	memcpy(&critSect->tempPriority, &tempPriority, sizeof(tempPriority));
}

static void Sys_UnlockWrite(FastCriticalSection *critSect)
{
	__atomic_sub_fetch(&critSect->writeCount, 1, __ATOMIC_SEQ_CST);
	Sys_TempPriorityEnd(&critSect->tempPriority);
}

// Store 14053C420, 14053C470: empty (g_dvarRegistrationEnabled is only tested by asserts)
void Dvar_DisableRegistration()
{
}

void Dvar_EnableRegistration()
{
}

// Store 14053C400, universal/dvar.cpp:619
bool Dvar_CompareNames(const dvar_t *dvar0, const dvar_t *dvar1)
{
	return I_stricmp(dvar0->name, dvar1->name) < 0;
}

// Store 14053C510, universal/dvar.cpp:714. An error may leave the lock held.
void Dvar_ErrorCleanup()
{
	while (g_dvarCritSect.readCount > 0)
		__atomic_sub_fetch(&g_dvarCritSect.readCount, 1, __ATOMIC_SEQ_CST);
	while (g_dvarCritSect.writeCount > 0)
		__atomic_sub_fetch(&g_dvarCritSect.writeCount, 1, __ATOMIC_SEQ_CST);
}

// Store 14053C660, universal/dvar.cpp:646. In order of their names.
void Dvar_ForEach(void (*callback)(const dvar_t *, void *), void *userData)
{
	Sys_LockRead(&g_dvarCritSect);
	if (!areDvarsSorted)
		Dvar_Sort();
	for (int dvarIter = 0; dvarIter < dvarCount; dvarIter++)
		callback(sortedDvars[dvarIter], userData);
	Sys_UnlockRead(&g_dvarCritSect);
}

// Store 14053F060, universal/dvar.cpp:722
void Dvar_SetInAutoExec(bool inAutoExec)
{
	isLoadingAutoExecGlobalFlag = inAutoExec;
}

// Store 14053D480, universal/dvar.cpp:729. While it is off, a DVAR_CHEAT dvar can't be set from a command.
void Dvar_OverrideCheatProtection(bool override)
{
	isCheatOverride = override;
}

// universal/dvar.cpp:758 (inlined everywhere in the Store build)
static int generateHashValue(const char *fname)
{
	if (!fname)
		Com_Error(ERR_DROP, "\x1f" "null name in generateHashValue");
	int hash = 0;
	for (int i = 0; fname[i]; i++)
		hash += (i + 119) * tolower(fname[i]);
	return hash & (DVAR_HASH_SIZE - 1);
}

// Store 14053CD50, universal/dvar.cpp:782
bool Dvar_IsValidName(const char *dvarName)
{
	if (!dvarName)
		return false;
	for (int index = 0; dvarName[index]; index++)
	{
		if (!isalnum(dvarName[index]) && dvarName[index] != '_')
			return false;
	}
	return true;
}

// Store 14053BF30, universal/dvar.cpp:851
void Dvar_AssignCurrentStringValue(dvar_t *dvar, DvarValue *dest, const char *string)
{
	if (dvar->latched.string && (string == dvar->latched.string || !strcmp(string, dvar->latched.string)))
		dest->string = dvar->latched.string;
	else if (dvar->reset.string && (string == dvar->reset.string || !strcmp(string, dvar->reset.string)))
		dest->string = dvar->reset.string;
	else
		dest->string = CopyStringInternal(string);
}

static void Dvar_AssignLatchedStringValue(dvar_t *dvar, DvarValue *dest, const char *string)
{
	if (dvar->current.string && (string == dvar->current.string || !strcmp(string, dvar->current.string)))
		dest->string = dvar->current.string;
	else if (dvar->reset.string && (string == dvar->reset.string || !strcmp(string, dvar->reset.string)))
		dest->string = dvar->reset.string;
	else
		dest->string = CopyStringInternal(string);
}

// Store 14053BFE0, universal/dvar.cpp:875
void Dvar_AssignResetStringValue(dvar_t *dvar, DvarValue *dest, const char *string)
{
	if (dvar->current.string && (string == dvar->current.string || !strcmp(string, dvar->current.string)))
		dest->string = dvar->current.string;
	else if (dvar->latched.string && (string == dvar->latched.string || !strcmp(string, dvar->latched.string)))
		dest->string = dvar->latched.string;
	else
		dest->string = CopyStringInternal(string);
}

// Store 14053C4F0, universal/dvar.cpp:887
const char *Dvar_EnumToString(const dvar_t *dvar)
{
	if (!dvar->domain.enumeration.stringCount)
		return "";
	return dvar->domain.enumeration.strings[dvar->current.integer];
}

// Store 14053CC40, universal/dvar.cpp:900
const char *Dvar_IndexStringToEnumString(const dvar_t *dvar, const char *indexString)
{
	if (!dvar->domain.enumeration.stringCount)
		return "";
	const int len = (int)strlen(indexString);
	for (int i = 0; i < len; i++)
	{
		if (!isdigit(indexString[i]))
			return "";
	}
	const int enumIndex = atoi(indexString);
	if (enumIndex < 0 || enumIndex >= dvar->domain.enumeration.stringCount)
		return "";
	return dvar->domain.enumeration.strings[enumIndex];
}

// Store 1405401C0, universal/dvar.cpp:997
const char *Dvar_ValueToString(const dvar_t *dvar, DvarValue value)
{
	switch (dvar->type)
	{
	case DVAR_TYPE_BOOL:
		return value.enabled ? "1" : "0";
	case DVAR_TYPE_FLOAT:
		return va("%g", value.value);
	case DVAR_TYPE_FLOAT_2:
		return va("%g %g", value.vector[0], value.vector[1]);
	case DVAR_TYPE_FLOAT_3:
	case DVAR_TYPE_FLOAT_3_COLOR:
		return va("%g %g %g", value.vector[0], value.vector[1], value.vector[2]);
	case DVAR_TYPE_FLOAT_4:
		return va("%g %g %g %g", value.vector[0], value.vector[1], value.vector[2], value.vector[3]);
	case DVAR_TYPE_INT:
		return va("%i", value.integer);
	case DVAR_TYPE_ENUM:
		if (dvar->domain.enumeration.stringCount)
			return dvar->domain.enumeration.strings[value.integer];
		return "";
	case DVAR_TYPE_STRING:
		return va("%s", value.string);
	case DVAR_TYPE_COLOR:
		return va("%g %g %g %g", value.color[0] * (1.0f / 255.0f), value.color[1] * (1.0f / 255.0f),
		          value.color[2] * (1.0f / 255.0f), value.color[3] * (1.0f / 255.0f));
	default:
		return "";
	}
}

// Store 14053FCF0, universal/dvar.cpp:1150. The whole string without case, then a number, then the start of a string.
int Dvar_StringToEnum(const DvarLimits *domain, const char *string)
{
	for (int stringIndex = 0; stringIndex < domain->enumeration.stringCount; stringIndex++)
	{
		if (!I_stricmp(string, domain->enumeration.strings[stringIndex]))
			return stringIndex;
	}

	int stringIndex = 0;
	for (const char *digit = string; *digit; digit++)
	{
		if (*digit < '0' || *digit > '9')
			return DVAR_INVALID_ENUM_INDEX;
		stringIndex = stringIndex * 10 + *digit - '0';
	}
	if (stringIndex >= 0 && stringIndex < domain->enumeration.stringCount)
		return stringIndex;

	const int stringLen = (int)strlen(string);
	for (stringIndex = 0; stringIndex < domain->enumeration.stringCount; stringIndex++)
	{
		if (!I_strnicmp(string, domain->enumeration.strings[stringIndex], stringLen))
			return stringIndex;
	}
	return DVAR_INVALID_ENUM_INDEX;
}

static unsigned char Dvar_ColorByte(float c)
{
	const float clamped = c > 1.0f ? 1.0f : c;
	return (unsigned char)(int)floor(((clamped >= 0.0f ? clamped : 0.0f) * 255.0f) + 0.5f);
}

// Store 14053FBC0, universal/dvar.cpp:1185
void Dvar_StringToColor(const char *string, unsigned char *const color)
{
	float colorVec[4] = {0.0f, 0.0f, 0.0f, 0.0f};
	sscanf(string, "%g %g %g %g", &colorVec[0], &colorVec[1], &colorVec[2], &colorVec[3]);
	for (int i = 0; i < 4; i++)
		color[i] = Dvar_ColorByte(colorVec[i]);
}

// Store 14053FDF0, universal/dvar.cpp:1198
DvarValue Dvar_StringToValue(unsigned char type, DvarLimits domain, const char *string)
{
	DvarValue value;
	switch (type)
	{
	case DVAR_TYPE_BOOL:
		value.enabled = atoi(string) != 0;
		break;
	case DVAR_TYPE_FLOAT:
		value.value = (float)atof(string);
		break;
	case DVAR_TYPE_FLOAT_2:
		value.vector[0] = 0.0f;
		value.vector[1] = 0.0f;
		sscanf(string, "%g %g", &value.vector[0], &value.vector[1]);
		break;
	case DVAR_TYPE_FLOAT_3:
	case DVAR_TYPE_FLOAT_3_COLOR:
		value.vector[0] = 0.0f;
		value.vector[1] = 0.0f;
		value.vector[2] = 0.0f;
		if (string[0] == '(')
			sscanf(string, "( %g, %g, %g )", &value.vector[0], &value.vector[1], &value.vector[2]);
		else
			sscanf(string, "%g %g %g", &value.vector[0], &value.vector[1], &value.vector[2]);
		break;
	case DVAR_TYPE_FLOAT_4:
		value.vector[0] = 0.0f;
		value.vector[1] = 0.0f;
		value.vector[2] = 0.0f;
		value.vector[3] = 0.0f;
		sscanf(string, "%g %g %g %g", &value.vector[0], &value.vector[1], &value.vector[2], &value.vector[3]);
		break;
	case DVAR_TYPE_INT:
		value.integer = atoi(string);
		break;
	case DVAR_TYPE_ENUM:
		value.integer = Dvar_StringToEnum(&domain, string);
		break;
	case DVAR_TYPE_STRING:
		value.string = string;
		break;
	case DVAR_TYPE_COLOR:
		Dvar_StringToColor(string, value.color);
		break;
	default:
		value.integer = 0;
		break;
	}
	return value;
}

// Store 14053C450, universal/dvar.cpp:1254
const char *Dvar_DisplayableValue(const dvar_t *dvar)
{
	return Dvar_ValueToString(dvar, dvar->current);
}

// Store 14053C430, universal/dvar.cpp:1270
const char *Dvar_DisplayableLatchedValue(const dvar_t *dvar)
{
	return Dvar_ValueToString(dvar, dvar->latched);
}

static void Dvar_ClampVectorToDomain(float *vector, int components, float min, float max)
{
	for (int channel = 0; channel < components; channel++)
	{
		if (min > vector[channel])
			vector[channel] = min;
		else if (max < vector[channel])
			vector[channel] = max;
	}
}

// Store 14053C090, universal/dvar.cpp:1307. (A DVAR_TYPE_FLOAT_3_COLOR is held to 0..1 here, whatever its own maximum.)
// The label is the original's name: there one of the two values was const, which MSVC leaves out of a name but not out of
// its back references.
DvarValue Dvar_ClampValueToDomain(unsigned char type, DvarValue value, DvarValue resetValue, DvarLimits domain)
	__asm__("?Dvar_ClampValueToDomain@@YA?ATDvarValue@@ET1@T1@TDvarLimits@@@Z");
DvarValue Dvar_ClampValueToDomain(unsigned char type, DvarValue value, DvarValue resetValue, DvarLimits domain)
{
	switch (type)
	{
	case DVAR_TYPE_BOOL:
		value.enabled = value.enabled != 0;
		break;
	case DVAR_TYPE_FLOAT:
		Dvar_ClampVectorToDomain(&value.value, 1, domain.value.min, domain.value.max);
		break;
	case DVAR_TYPE_FLOAT_2:
		Dvar_ClampVectorToDomain(value.vector, 2, domain.vector.min, domain.vector.max);
		break;
	case DVAR_TYPE_FLOAT_3:
		Dvar_ClampVectorToDomain(value.vector, 3, domain.vector.min, domain.vector.max);
		break;
	case DVAR_TYPE_FLOAT_4:
		Dvar_ClampVectorToDomain(value.vector, 4, domain.vector.min, domain.vector.max);
		break;
	case DVAR_TYPE_INT:
		if (value.integer < domain.integer.min)
			value.integer = domain.integer.min;
		else if (value.integer > domain.integer.max)
			value.integer = domain.integer.max;
		break;
	case DVAR_TYPE_ENUM:
		if (value.integer < 0 || value.integer >= domain.enumeration.stringCount)
			value.integer = resetValue.integer;
		break;
	case DVAR_TYPE_FLOAT_3_COLOR:
		Dvar_ClampVectorToDomain(value.vector, 3, 0.0f, 1.0f);
		break;
	default:
		break;
	}
	return value;
}

static bool Dvar_VectorInDomain(const float *vector, int components, float min, float max)
{
	for (int channel = 0; channel < components; channel++)
	{
		if (vector[channel] < min || vector[channel] > max)
			return false;
	}
	return true;
}

// Store 140540080, universal/dvar.cpp:1372
bool Dvar_ValueInDomain(unsigned char type, DvarValue value, DvarLimits domain)
{
	switch (type)
	{
	case DVAR_TYPE_BOOL:
	case DVAR_TYPE_STRING:
	case DVAR_TYPE_COLOR:
		return true;
	case DVAR_TYPE_FLOAT:
		return Dvar_VectorInDomain(&value.value, 1, domain.value.min, domain.value.max);
	case DVAR_TYPE_FLOAT_2:
		return Dvar_VectorInDomain(value.vector, 2, domain.vector.min, domain.vector.max);
	case DVAR_TYPE_FLOAT_3:
		return Dvar_VectorInDomain(value.vector, 3, domain.vector.min, domain.vector.max);
	case DVAR_TYPE_FLOAT_4:
		return Dvar_VectorInDomain(value.vector, 4, domain.vector.min, domain.vector.max);
	case DVAR_TYPE_INT:
		return value.integer >= domain.integer.min && value.integer <= domain.integer.max;
	case DVAR_TYPE_ENUM:
		// an empty list still takes 0
		return (value.integer >= 0 && value.integer < domain.enumeration.stringCount) || value.integer == 0;
	case DVAR_TYPE_FLOAT_3_COLOR:
		return Dvar_VectorInDomain(value.vector, 3, 0.0f, domain.vector.max);
	default:
		return false;
	}
}

// Store 140540390, universal/dvar.cpp:1598
int Dvar_ValuesEqual(unsigned char type, DvarValue val0, DvarValue val1)
{
	switch (type)
	{
	case DVAR_TYPE_BOOL:
		return val0.enabled == val1.enabled;
	case DVAR_TYPE_FLOAT:
		return val0.value == val1.value;
	case DVAR_TYPE_FLOAT_2:
		return val0.vector[0] == val1.vector[0] && val0.vector[1] == val1.vector[1];
	case DVAR_TYPE_FLOAT_3:
	case DVAR_TYPE_FLOAT_3_COLOR:
		return val0.vector[0] == val1.vector[0] && val0.vector[1] == val1.vector[1] && val0.vector[2] == val1.vector[2];
	case DVAR_TYPE_FLOAT_4:
		return val0.vector[0] == val1.vector[0] && val0.vector[1] == val1.vector[1]
		    && val0.vector[2] == val1.vector[2] && val0.vector[3] == val1.vector[3];
	case DVAR_TYPE_INT:
	case DVAR_TYPE_ENUM:
	case DVAR_TYPE_COLOR:
		return val0.integer == val1.integer;
	case DVAR_TYPE_STRING:
		return !strcmp(val0.string, val1.string);
	default:
		return 0;
	}
}

// Copies a value into one of a dvar's three, as much of it as the type has (all but strings)
static void Dvar_CopyValue(unsigned char type, DvarValue *dest, const DvarValue *value)
{
	switch (type)
	{
	case DVAR_TYPE_FLOAT_2:
		memcpy(dest->vector, value->vector, 2 * sizeof(float));
		break;
	case DVAR_TYPE_FLOAT_3:
	case DVAR_TYPE_FLOAT_3_COLOR:
		memcpy(dest->vector, value->vector, 3 * sizeof(float));
		break;
	case DVAR_TYPE_FLOAT_4:
	default:
		memcpy(dest, value, sizeof(*dest));
		break;
	}
}

// Store 14053F2A0, universal/dvar.cpp:1640
void Dvar_SetLatchedValue(dvar_t *dvar, DvarValue value)
{
	Dvar_BeginChange(dvar);
	if (dvar->type != DVAR_TYPE_STRING)
	{
		Dvar_CopyValue(dvar->type, &dvar->latched, &value);
	}
	else if (dvar->latched.string != value.string)
	{
		const char *oldString = dvar->latched.string;
		const bool shouldFree = oldString && oldString != dvar->current.string && oldString != dvar->reset.string;
		DvarValue latchedString;
		Dvar_AssignLatchedStringValue(dvar, &latchedString, value.string);
		dvar->latched.string = latchedString.string;
		if (shouldFree)
			FreeStringInternal(oldString);
	}
	Dvar_EndChange(dvar);
}

// universal/dvar.cpp:2468 (inlined into its two callers in the Store build)
static void Dvar_UpdateValue(dvar_t *dvar, DvarValue value)
{
	if (dvar->type != DVAR_TYPE_STRING)
	{
		Dvar_CopyValue(dvar->type, &dvar->current, &value);
		Dvar_CopyValue(dvar->type, &dvar->latched, &value);
		return;
	}
	if (value.string == dvar->current.string)
		return;
	const char *oldString = dvar->current.string;
	const bool shouldFree = oldString && oldString != dvar->latched.string && oldString != dvar->reset.string;
	DvarValue currentString;
	Dvar_AssignCurrentStringValue(dvar, &currentString, value.string);
	dvar->current.string = currentString.string;
	if (dvar->latched.string && dvar->latched.string != dvar->current.string && dvar->latched.string != dvar->reset.string)
		FreeStringInternal(dvar->latched.string);
	dvar->latched.string = dvar->current.string;
	if (shouldFree)
		FreeStringInternal(oldString);
}

// Store 14053F5F0, universal/dvar.cpp:1718. An enum with no such string goes back to its reset value; any other value out of
// the domain is refused. What a source other than the engine may change depends on the dvar's flags.
void Dvar_SetVariant(dvar_t *dvar, DvarValue value, DvarSetSource source)
{
	Com_LogFileOpen();
	if (!Dvar_ValueInDomain(dvar->type, value, dvar->domain))
	{
		if (dvar->type != DVAR_TYPE_ENUM)
			return;
		value = dvar->reset;
	}
	if (dvar->domainFunc && !dvar->domainFunc(dvar, value))
		return;

	if (source == DVAR_SOURCE_SERVERCMD && !(dvar->flags & (DVAR_CODINFO | DVAR_SCRIPTINFO)))
		return;
	if (source != DVAR_SOURCE_INTERNAL)
	{
		if (dvar->flags & (DVAR_READ_ONLY | DVAR_WRITE_PROTECTED))
			return;
		if (source == DVAR_SOURCE_EXTERNAL && (dvar->flags & DVAR_CHEAT) && !isCheatOverride)
			return;
		if (source != DVAR_SOURCE_UISCRIPT && (dvar->flags & DVAR_LATCH))
		{
			Dvar_SetLatchedValue(dvar, value);
			return;
		}
	}

	if (dvar->flags & ~dvar_allowedModifiedFlags)
	{
		// not this thread's to change: the main thread waits for the server and marks the server's flags
		if (!Sys_IsMainThread())
			return;
		if (dvar->flags & (DVAR_UNKNOWN_1000 | DVAR_UNKNOWN_200))
			return;
		SV_WaitServer();
		Com_CheckError();
		*sv_dvar_modifiedFlags |= dvar->flags;
	}
	else
	{
		dvar_modifiedFlags |= dvar->flags;
	}

	if (Dvar_ValuesEqual(dvar->type, dvar->current, value))
	{
		Dvar_SetLatchedValue(dvar, dvar->current);
		return;
	}
	Dvar_BeginChange(dvar);
	Dvar_UpdateValue(dvar, value);
	dvar->modified = true;
	Dvar_EndChange(dvar);
}

// Store 14053C560, universal/dvar.cpp:1962
dvar_t *Dvar_FindMalleableVar(const char *dvarName)
{
	Sys_LockRead(&g_dvarCritSect);
	dvar_t *var = dvarHashTable[generateHashValue(dvarName)];
	while (var && I_stricmp(dvarName, var->name))
		var = var->hashNext;
	Sys_UnlockRead(&g_dvarCritSect);
	return var;
}

// Store 14053C650, universal/dvar.cpp:1995
const dvar_t *Dvar_FindVar(const char *dvarName)
{
	return Dvar_FindMalleableVar(dvarName);
}

// Store 14053C370, universal/dvar.cpp:2001
void Dvar_ClearModified(const dvar_t *dvar)
{
	Dvar_BeginChange(dvar);
	((dvar_t *)dvar)->modified = false;
	Dvar_EndChange(dvar);
}

// Store 14053F460, universal/dvar.cpp:2032
void Dvar_SetModified(const dvar_t *dvar)
{
	Dvar_BeginChange(dvar);
	((dvar_t *)dvar)->modified = true;
	Dvar_EndChange(dvar);
}

// Store 14053C700, universal/dvar.cpp:2137
bool Dvar_GetBool(const char *dvarName)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (!dvar)
		return false;
	if (dvar->type == DVAR_TYPE_BOOL)
		return dvar->current.enabled;
	return atoi(dvar->current.string) != 0;
}

// Store 14053C7E0, universal/dvar.cpp:2153
int Dvar_GetInt(const char *dvarName)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (!dvar)
		return 0;
	if (dvar->type == DVAR_TYPE_INT || dvar->type == DVAR_TYPE_ENUM)
		return dvar->current.integer;
	return atoi(dvar->current.string);
}

// Store 14053C740, universal/dvar.cpp:2169
float Dvar_GetFloat(const char *dvarName)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (!dvar)
		return 0.0f;
	if (dvar->type == DVAR_TYPE_FLOAT)
		return dvar->current.value;
	return (float)atof(dvar->current.string);
}

// Store 14053C820, universal/dvar.cpp:2201
const char *Dvar_GetString(const char *dvarName)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (!dvar)
		return "";
	if (dvar->type == DVAR_TYPE_ENUM)
		return Dvar_EnumToString(dvar);
	return dvar->current.string;
}

// Store 14053C940, universal/dvar.cpp:2216
const char *Dvar_GetVariantString(const char *dvarName)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (!dvar)
		return "";
	return Dvar_ValueToString(dvar, dvar->current);
}

// Store 14053CC00, universal/dvar.cpp:2246
const char *Dvar_GetVariantStringWithDefault(const char *dvarName, const char *defaultValue)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (!dvar)
		return defaultValue;
	return Dvar_ValueToString(dvar, dvar->current);
}

// Store 14053FF80, universal/dvar.cpp:2391
void Dvar_UpdateResetValue(dvar_t *dvar, DvarValue value)
{
	if (dvar->type != DVAR_TYPE_STRING)
	{
		Dvar_CopyValue(dvar->type, &dvar->reset, &value);
		return;
	}
	if (dvar->reset.string == value.string)
		return;
	const char *oldString = dvar->reset.string;
	const bool shouldFree = oldString && oldString != dvar->current.string && oldString != dvar->latched.string;
	DvarValue resetString;
	Dvar_AssignResetStringValue(dvar, &resetString, value.string);
	dvar->reset.string = resetString.string;
	if (shouldFree)
		FreeStringInternal(oldString);
}

// universal/dvar.cpp:2358 (inlined into Dvar_Reregister in the Store build). Turns a dvar into a string one.
static void Dvar_PerformUnregistration(dvar_t *dvar)
{
	if (dvar->type == DVAR_TYPE_STRING)
		return;
	dvar->current.string = CopyStringInternal(Dvar_DisplayableLatchedValue(dvar));
	if (dvar->latched.string && dvar->latched.string != dvar->current.string && dvar->latched.string != dvar->reset.string)
		FreeStringInternal(dvar->latched.string);
	dvar->latched.string = dvar->current.string;
	if (dvar->reset.string && dvar->reset.string != dvar->current.string)
		FreeStringInternal(dvar->reset.string);
	dvar->reset.string = 0;
	DvarValue resetString;
	Dvar_AssignResetStringValue(dvar, &resetString, Dvar_ValueToString(dvar, dvar->reset));
	dvar->reset.string = resetString.string;
	dvar->type = DVAR_TYPE_STRING;
}

// Store 14053D130, universal/dvar.cpp:2522. Gives a dvar that a config file or the console made as a string the type the code
// registers it with; its value stays, held to the domain.
void Dvar_MakeExplicitType(dvar_t *dvar, const char *dvarName, unsigned char type, unsigned int flags, DvarValue resetValue,
                           DvarLimits domain)
{
	DvarValue castValue;

	dvar->type = type;
	dvar->domain = domain;
	if (flags & DVAR_READ_ONLY)
		castValue = resetValue;
	else
		castValue = Dvar_ClampValueToDomain(type, Dvar_StringToValue(type, domain, dvar->current.string), resetValue, domain);

	const bool wasString = dvar->type == DVAR_TYPE_STRING && castValue.string;
	if (wasString)
		castValue.string = CopyStringInternal(castValue.string);

	if (dvar->type != DVAR_TYPE_STRING && dvar->current.string && dvar->current.string != dvar->latched.string
	    && dvar->current.string != dvar->reset.string)
		FreeStringInternal(dvar->current.string);
	dvar->current.string = 0;
	if (dvar->latched.string && dvar->latched.string != dvar->reset.string)
		FreeStringInternal(dvar->latched.string);
	dvar->latched.string = 0;
	if (dvar->reset.string && dvar->reset.string != dvar->current.string)
		FreeStringInternal(dvar->reset.string);
	dvar->reset.string = 0;

	Dvar_UpdateResetValue(dvar, resetValue);
	Dvar_UpdateValue(dvar, castValue);
	dvar_modifiedFlags |= flags;
	if (wasString)
		FreeStringInternal(castValue.string);
}

// Store 14053E320, universal/dvar.cpp:2636. The code registers a dvar that exists: one made outside (DVAR_EXTERNAL) takes the
// code's name, type and domain, and keeps its value unless it was archived and the code's isn't, or the code's is a cheat.
void Dvar_Reregister(dvar_t *dvar, const char *dvarName, unsigned char type, unsigned int flags, DvarValue resetValue,
                     DvarLimits domain, const char *description)
{
	bool resetDvar = false;

	Dvar_BeginChange(dvar);
	if ((dvar->flags ^ flags) & DVAR_EXTERNAL)
	{
		if ((dvar->flags & DVAR_EXTERNAL) && (dvar->flags & DVAR_ARCHIVE))
		{
			if (flags & DVAR_CHEAT)
				resetDvar = true;
			else if (!(flags & DVAR_ARCHIVE))
				resetDvar = true;
		}
		if ((dvar->flags & DVAR_EXTERNAL) && !(flags & DVAR_EXTERNAL))
		{
			Dvar_PerformUnregistration(dvar);
			FreeStringInternal(dvar->name);
			dvar->name = dvarName;
			dvar->flags &= ~DVAR_EXTERNAL;
			Dvar_MakeExplicitType(dvar, dvarName, type, flags, resetValue, domain);
		}
	}
	if (((dvar->flags ^ flags) & DVAR_SCRIPTINFO) && !resetDvar)
		Com_Error(ERR_FATAL,
		          "\x1f" "Script dvars are not allowed to be re-registered under a different permission set ( %s )\n",
		          dvar->name);
	if ((dvar->flags & DVAR_EXTERNAL) && dvar->type != type)
		Dvar_MakeExplicitType(dvar, dvarName, type, flags, resetValue, domain);

	if (resetDvar)
	{
		dvar->flags = flags;
		Dvar_EndChange(dvar);
		Dvar_SetVariant(dvar, dvar->reset, DVAR_SOURCE_INTERNAL);
		Dvar_SetLatchedValue(dvar, dvar->reset);
	}
	else
	{
		dvar->flags |= flags;
		Dvar_EndChange(dvar);
	}
	if (dvar->flags & DVAR_LATCH)
		Dvar_SetVariant(dvar, dvar->latched, DVAR_SOURCE_INTERNAL);
}

// Store 14053DA90, universal/dvar.cpp:2752
const dvar_t *Dvar_RegisterNew(const char *dvarName, unsigned char type, unsigned int flags, DvarValue value,
                               DvarLimits domain, const char *description)
{
	Sys_LockWrite(&g_dvarCritSect);
	if (dvarCount >= MAX_DVARS)
	{
		Sys_UnlockWrite(&g_dvarCritSect);
		Com_Error(ERR_FATAL, "\x1f" "Can't create dvar '%s': %i dvars already exist", dvarName, MAX_DVARS);
	}

	dvar_t *dvar = &dvarPool[dvarCount];
	sortedDvars[dvarCount] = dvar;
	dvarCount++;
	areDvarsSorted = false;

	Dvar_BeginChange(dvar);
	dvar->type = type;
	dvar->name = (flags & DVAR_EXTERNAL) ? CopyStringInternal(dvarName) : dvarName;
	if (type == DVAR_TYPE_STRING)
	{
		dvar->current.string = CopyStringInternal(value.string);
		dvar->latched.string = dvar->current.string;
		dvar->reset.string = dvar->current.string;
	}
	else
	{
		Dvar_CopyValue(type, &dvar->current, &value);
		Dvar_CopyValue(type, &dvar->latched, &value);
		Dvar_CopyValue(type, &dvar->reset, &value);
	}
	dvar->domain = domain;
	dvar->modified = false;
	dvar->domainFunc = 0;
	dvar->flags = flags;

	const int hash = generateHashValue(dvarName);
	dvar->hashNext = dvarHashTable[hash];
	dvarHashTable[hash] = dvar;
	Dvar_EndChange(dvar);
	Sys_UnlockWrite(&g_dvarCritSect);
	return dvar;
}

// universal/dvar.cpp:2883 on the 360 (inlined into every Dvar_Register* in the Store build)
const dvar_t *Dvar_RegisterVariant(const char *dvarName, unsigned char type, unsigned int flags, DvarValue value,
                                          DvarLimits domain, const char *description)
{
	dvar_modifiedFlags |= flags;
	dvar_t *dvar = Dvar_FindMalleableVar(dvarName);
	if (!dvar)
		return Dvar_RegisterNew(dvarName, type, flags, value, domain, description);
	Dvar_Reregister(dvar, dvarName, type, flags, value, domain, description);
	return dvar;
}

static DvarLimits Dvar_NoLimits()
{
	DvarLimits domain;
	memset(&domain, 0, sizeof(domain));
	return domain;
}

static DvarLimits Dvar_FloatLimits(float min, float max)
{
	DvarLimits domain;
	domain.value.min = min;
	domain.value.max = max;
	return domain;
}

// Store 14053D490, universal/dvar.cpp:2914
const dvar_t *Dvar_RegisterBool(const char *dvarName, bool value, unsigned int flags, const char *description)
{
	DvarValue dvarValue;
	dvarValue.integer = value;
	return Dvar_RegisterVariant(dvarName, DVAR_TYPE_BOOL, flags, dvarValue, Dvar_NoLimits(), description);
}

// Store 14053D9A0, universal/dvar.cpp:2926
const dvar_t *Dvar_RegisterInt(const char *dvarName, int value, int min, int max, unsigned int flags,
                               const char *description)
{
	DvarValue dvarValue;
	DvarLimits dvarDomain;
	dvarValue.integer = value;
	dvarDomain.integer.min = min;
	dvarDomain.integer.max = max;
	return Dvar_RegisterVariant(dvarName, DVAR_TYPE_INT, flags, dvarValue, dvarDomain, description);
}

// Store 14053D870, universal/dvar.cpp:2939
const dvar_t *Dvar_RegisterFloat(const char *dvarName, float value, float min, float max, unsigned int flags,
                                 const char *description)
{
	DvarValue dvarValue;
	dvarValue.value = value;
	return Dvar_RegisterVariant(dvarName, DVAR_TYPE_FLOAT, flags, dvarValue, Dvar_FloatLimits(min, max), description);
}

// Store 14053DE70, universal/dvar.cpp:2952
const dvar_t *Dvar_RegisterVec2(const char *dvarName, float x, float y, float min, float max, unsigned int flags,
                                const char *description)
{
	DvarValue dvarValue;
	dvarValue.vector[0] = x;
	dvarValue.vector[1] = y;
	return Dvar_RegisterVariant(dvarName, DVAR_TYPE_FLOAT_2, flags, dvarValue, Dvar_FloatLimits(min, max), description);
}

// Store 14053DF90, universal/dvar.cpp:2973
const dvar_t *Dvar_RegisterVec3(const char *dvarName, float x, float y, float z, float min, float max,
                                unsigned int flags, const char *description)
{
	DvarValue dvarValue;
	dvarValue.vector[0] = x;
	dvarValue.vector[1] = y;
	dvarValue.vector[2] = z;
	return Dvar_RegisterVariant(dvarName, DVAR_TYPE_FLOAT_3, flags, dvarValue, Dvar_FloatLimits(min, max), description);
}

// Store 14053E0C0, universal/dvar.cpp:2996
const dvar_t *Dvar_RegisterVec3Color(const char *dvarName, float r, float g, float b, float max, unsigned int flags,
                                     const char *description)
{
	DvarValue dvarValue;
	dvarValue.vector[0] = r;
	dvarValue.vector[1] = g;
	dvarValue.vector[2] = b;
	return Dvar_RegisterVariant(dvarName, DVAR_TYPE_FLOAT_3_COLOR, flags, dvarValue, Dvar_FloatLimits(0.0f, max),
	                            description);
}

// Store 14053E1E0, universal/dvar.cpp:3013
const dvar_t *Dvar_RegisterVec4(const char *dvarName, float x, float y, float z, float w, float min, float max,
                                unsigned int flags, const char *description)
{
	DvarValue dvarValue;
	dvarValue.vector[0] = x;
	dvarValue.vector[1] = y;
	dvarValue.vector[2] = z;
	dvarValue.vector[3] = w;
	return Dvar_RegisterVariant(dvarName, DVAR_TYPE_FLOAT_4, flags, dvarValue, Dvar_FloatLimits(min, max), description);
}

// Store 14053DDA0, universal/dvar.cpp:3037
const dvar_t *Dvar_RegisterString(const char *dvarName, const char *value, unsigned int flags, const char *description)
{
	DvarValue dvarValue;
	dvarValue.string = value;
	return Dvar_RegisterVariant(dvarName, DVAR_TYPE_STRING, flags, dvarValue, Dvar_NoLimits(), description);
}

// Store 14053D770, universal/dvar.cpp:3056
const dvar_t *Dvar_RegisterEnum(const char *dvarName, const char *const *const valueList, int defaultIndex,
                                unsigned int flags, const char *description)
{
	DvarValue dvarValue;
	DvarLimits dvarDomain;
	dvarValue.integer = defaultIndex;
	dvarDomain.enumeration.stringCount = 0;
	while (valueList[dvarDomain.enumeration.stringCount])
		dvarDomain.enumeration.stringCount++;
	dvarDomain.enumeration.strings = valueList;
	return Dvar_RegisterVariant(dvarName, DVAR_TYPE_ENUM, flags, dvarValue, dvarDomain, description);
}

static unsigned char Dvar_RegisteredColorByte(float c)
{
	const float clamped = c > 1.0f ? 1.0f : c;
	return (unsigned char)(int)floor(((clamped >= 0.0f ? clamped : 0.0f) * 255.0f + 0.001f) + 0.5f);
}

// Store 14053D570, universal/dvar.cpp:3073
const dvar_t *Dvar_RegisterColor(const char *dvarName, float r, float g, float b, float a, unsigned int flags,
                                 const char *description)
{
	DvarValue dvarValue;
	dvarValue.color[0] = Dvar_RegisteredColorByte(r);
	dvarValue.color[1] = Dvar_RegisteredColorByte(g);
	dvarValue.color[2] = Dvar_RegisteredColorByte(b);
	dvarValue.color[3] = Dvar_RegisteredColorByte(a);
	return Dvar_RegisterVariant(dvarName, DVAR_TYPE_COLOR, flags, dvarValue, Dvar_NoLimits(), description);
}

// Store 14053E8D0, universal/dvar.cpp:3089
void Dvar_SetBoolFromSource(const dvar_t *dvar, bool value, DvarSetSource source)
{
	DvarValue newValue;
	if (dvar->type == DVAR_TYPE_BOOL)
		newValue.enabled = value;
	else
		newValue.string = value ? "1" : "0";
	Dvar_SetVariant((dvar_t *)dvar, newValue, source);
}

// Store 14053F230, universal/dvar.cpp:3106
void Dvar_SetIntFromSource(const dvar_t *dvar, int value, DvarSetSource source)
{
	DvarValue newValue;
	char string[32];
	if (dvar->type == DVAR_TYPE_INT || dvar->type == DVAR_TYPE_ENUM)
	{
		newValue.integer = value;
	}
	else
	{
		Com_sprintf(string, sizeof(string), "%i", value);
		newValue.string = string;
	}
	Dvar_SetVariant((dvar_t *)dvar, newValue, source);
}

// Store 14053EED0, universal/dvar.cpp:3129
void Dvar_SetFloatFromSource(const dvar_t *dvar, float value, DvarSetSource source)
{
	DvarValue newValue;
	char string[32];
	if (dvar->type == DVAR_TYPE_FLOAT)
	{
		newValue.value = value;
	}
	else
	{
		Com_sprintf(string, sizeof(string), "%g", value);
		newValue.string = string;
	}
	Dvar_SetVariant((dvar_t *)dvar, newValue, source);
}

// universal/dvar.cpp (Dvar_SetStringFromSource, inlined in the Store build)
static void Dvar_SetStringFromSource(const dvar_t *dvar, const char *string, DvarSetSource source)
{
	DvarValue newValue;
	char stringCopy[2048];
	if (dvar->type == DVAR_TYPE_STRING)
	{
		I_strncpyz(stringCopy, string, sizeof(stringCopy));
		newValue.string = stringCopy;
	}
	else
	{
		newValue.integer = Dvar_StringToEnum(&dvar->domain, string);
	}
	Dvar_SetVariant((dvar_t *)dvar, newValue, source);
}

// Store 14053E7E0, universal/dvar.cpp:3275
void Dvar_SetBool(const dvar_t *dvar, bool value)
{
	Dvar_SetBoolFromSource(dvar, value, DVAR_SOURCE_INTERNAL);
}

// Store 14053F070, universal/dvar.cpp:3281
void Dvar_SetInt(const dvar_t *dvar, int value)
{
	Dvar_SetIntFromSource(dvar, value, DVAR_SOURCE_INTERNAL);
}

// Store 14053ED90, universal/dvar.cpp:3287
void Dvar_SetFloat(const dvar_t *dvar, float value)
{
	Dvar_SetFloatFromSource(dvar, value, DVAR_SOURCE_INTERNAL);
}

// Store 14053F4F0, universal/dvar.cpp:3311
void Dvar_SetString(const dvar_t *dvar, const char *value)
{
	Dvar_SetStringFromSource(dvar, value, DVAR_SOURCE_INTERNAL);
}

// Store 14053EFD0, universal/dvar.cpp:3323
void Dvar_SetFromStringFromSource(const dvar_t *dvar, const char *string, DvarSetSource source)
{
	char buf[1024];
	I_strncpyz(buf, string, sizeof(buf));
	DvarValue newValue = Dvar_StringToValue(dvar->type, dvar->domain, buf);
	if (dvar->type == DVAR_TYPE_ENUM && newValue.integer == DVAR_INVALID_ENUM_INDEX)
		newValue = dvar->reset;
	Dvar_SetVariant((dvar_t *)dvar, newValue, source);
}

// Store 14053EF50, universal/dvar.cpp:3346
void Dvar_SetFromString(const dvar_t *dvar, const char *string)
{
	Dvar_SetFromStringFromSource(dvar, string, DVAR_SOURCE_INTERNAL);
}

// Store 14053E830, universal/dvar.cpp:3352
void Dvar_SetBoolByName(const char *dvarName, bool value)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (dvar)
		Dvar_SetBool(dvar, value);
	else
		Dvar_RegisterString(dvarName, value ? "1" : "0", DVAR_EXTERNAL, "External Dvar");
}

// Store 14053F0D0, universal/dvar.cpp:3364
void Dvar_SetIntByName(const char *dvarName, int value)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (dvar)
	{
		Dvar_SetInt(dvar, value);
	}
	else
	{
		char string[32];
		Com_sprintf(string, sizeof(string), "%i", value);
		Dvar_RegisterString(dvarName, string, DVAR_EXTERNAL, "External Dvar");
	}
}

// Store 14053F550, universal/dvar.cpp:3431
void Dvar_SetStringByName(const char *dvarName, const char *value)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (dvar)
		Dvar_SetString(dvar, value);
	else
		Dvar_RegisterString(dvarName, value, DVAR_EXTERNAL, "External Dvar");
}

// Store 14053EF60, universal/dvar.cpp:3455
const dvar_t *Dvar_SetFromStringByNameFromSource(const char *dvarName, const char *string, DvarSetSource source)
{
	const dvar_t *dvar = Dvar_FindVar(dvarName);
	if (!dvar)
		return Dvar_RegisterString(dvarName, string, DVAR_EXTERNAL, "External Dvar");
	Dvar_SetFromStringFromSource(dvar, string, source);
	return dvar;
}

// Store 14053EAD0, universal/dvar.cpp:3473. What a "name value" line and "set" do.
void Dvar_SetCommand(const char *dvarName, const char *string)
{
	dvar_t *dvar = (dvar_t *)Dvar_SetFromStringByNameFromSource(dvarName, string, DVAR_SOURCE_EXTERNAL);
	if (dvar && isLoadingAutoExecGlobalFlag)
	{
		Dvar_AddFlags(dvar, DVAR_AUTOEXEC);
		Dvar_BeginChange(dvar);
		Dvar_UpdateResetValue(dvar, dvar->current);
		Dvar_EndChange(dvar);
	}
}

// Store 14053EC20, universal/dvar.cpp:3517
void Dvar_SetDomainFunc(const dvar_t *dvar, bool (*customFunc)(dvar_t *, DvarValue))
{
	dvar_t *malleable = (dvar_t *)dvar;
	Dvar_BeginChange(dvar);
	malleable->domainFunc = customFunc;
	Dvar_EndChange(dvar);
	if (customFunc && !malleable->domainFunc(malleable, dvar->current))
		Dvar_SetVariant(malleable, dvar->reset, DVAR_SOURCE_INTERNAL);
}

// Store 14053BDE0, universal/dvar.cpp:3554
void Dvar_AddFlags(const dvar_t *dvar, int flags)
{
	Dvar_BeginChange(dvar);
	dvar_modifiedFlags |= flags;
	((dvar_t *)dvar)->flags |= flags;
	Dvar_EndChange(dvar);
}

// Store 14053E650, universal/dvar.cpp:3586
void Dvar_Reset(const dvar_t *dvar, DvarSetSource setSource)
{
	Dvar_SetVariant((dvar_t *)dvar, dvar->reset, setSource);
}
