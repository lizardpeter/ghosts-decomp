// qcommon/dvar.h: console variables (types from the PS4 server PDB, iw6_ds_ps4).
#pragma once

union DvarValue
{
	bool enabled;
	int integer;
	unsigned int unsignedInt;
	float value;
	float vector[4];
	const char *string;
	unsigned char color[4];
};

union DvarLimits
{
	unsigned char opaque[16];
	struct
	{
		int stringCount;
		const char *const *strings;
	} enumeration;
	struct
	{
		int min;
		int max;
	} integer;
	struct
	{
		float min;
		float max;
	} value;  // floats
	struct
	{
		float min;
		float max;
	} vector;
};

enum DvarType
{
	DVAR_TYPE_BOOL = 0x0,
	DVAR_TYPE_FLOAT = 0x1,
	DVAR_TYPE_FLOAT_2 = 0x2,
	DVAR_TYPE_FLOAT_3 = 0x3,
	DVAR_TYPE_FLOAT_4 = 0x4,
	DVAR_TYPE_INT = 0x5,
	DVAR_TYPE_ENUM = 0x6,
	DVAR_TYPE_STRING = 0x7,
	DVAR_TYPE_COLOR = 0x8,
	DVAR_TYPE_FLOAT_3_COLOR = 0x9,
};

enum DvarSetSource
{
	DVAR_SOURCE_INTERNAL = 0x0,
	DVAR_SOURCE_EXTERNAL = 0x1,
	DVAR_SOURCE_SCRIPT = 0x2,
	DVAR_SOURCE_UISCRIPT = 0x3,
	DVAR_SOURCE_SERVERCMD = 0x4,
};

struct dvar_t
{
	const char *name;
	unsigned int flags;
	unsigned char type;
	bool modified;
	DvarValue current;
	DvarValue latched;
	DvarValue reset;
	DvarLimits domain;
	bool (*domainFunc)(dvar_t *, DvarValue);
	dvar_t *hashNext;
};

// dvar_t::flags (values from the code; names from Black Ops where it has the same flag)
#define DVAR_ARCHIVE 0x1
#define DVAR_LATCH 0x2          // a change waits in `latched`
#define DVAR_CHEAT 0x4          // from outside the engine only while isCheatOverride is set
#define DVAR_CODINFO 0x8        // these two may be set by a server command
#define DVAR_SCRIPTINFO 0x10
#define DVAR_EXTERNAL 0x100     // made by a config file or the console: its name is a copy, its type string
#define DVAR_UNKNOWN_200 0x200  // these two can't be changed where dvar_allowedModifiedFlags leaves them out
#define DVAR_WRITE_PROTECTED 0x800
#define DVAR_UNKNOWN_1000 0x1000
#define DVAR_READ_ONLY 0x2000
#define DVAR_AUTOEXEC 0x8000    // set by a config file read at startup

// Flags of dvars changed since the config was last written; thread-local in IW6 (.tls in the original).
extern __declspec(thread) int dvar_modifiedFlags;
// The flags of the dvars this thread may change by itself; also thread-local.
extern __declspec(thread) int dvar_allowedModifiedFlags;

dvar_t *Dvar_FindMalleableVar(const char *dvarName);
const dvar_t *Dvar_FindVar(const char *dvarName);
void Dvar_ForEach(void (*callback)(const dvar_t *, void *), void *userData);
bool Dvar_IsValidName(const char *dvarName);
const char *Dvar_EnumToString(const dvar_t *dvar);
const char *Dvar_ValueToString(const dvar_t *dvar, DvarValue value);
const char *Dvar_DisplayableValue(const dvar_t *dvar);
const char *Dvar_DisplayableLatchedValue(const dvar_t *dvar);
int Dvar_StringToEnum(const DvarLimits *domain, const char *string);
int Dvar_ValuesEqual(unsigned char type, DvarValue val0, DvarValue val1);
bool Dvar_ValueInDomain(unsigned char type, DvarValue value, DvarLimits domain);
bool Dvar_GetBool(const char *dvarName);
float Dvar_GetFloat(const char *dvarName);
const char *Dvar_GetString(const char *dvarName);
const char *Dvar_GetVariantString(const char *dvarName);
void Dvar_ClearModified(const dvar_t *dvar);
void Dvar_SetModified(const dvar_t *dvar);
void Dvar_AddFlags(const dvar_t *dvar, int flags);
const char *Dvar_IndexStringToEnumString(const dvar_t *dvar, const char *indexString);
void Dvar_SetBoolFromSource(const dvar_t *dvar, bool value, DvarSetSource source);
void Dvar_SetIntFromSource(const dvar_t *dvar, int value, DvarSetSource source);
void Dvar_SetFloatFromSource(const dvar_t *dvar, float value, DvarSetSource source);
void Dvar_SetVariant(dvar_t *dvar, DvarValue value, DvarSetSource source);
void Dvar_SetLatchedValue(dvar_t *dvar, DvarValue value);
void Dvar_SetBool(const dvar_t *dvar, bool value);
void Dvar_SetFloat(const dvar_t *dvar, float value);
void Dvar_SetString(const dvar_t *dvar, const char *value);
void Dvar_SetFromString(const dvar_t *dvar, const char *string);
void Dvar_SetFromStringFromSource(const dvar_t *dvar, const char *string, DvarSetSource source);
const dvar_t *Dvar_SetFromStringByNameFromSource(const char *dvarName, const char *string, DvarSetSource source);
void Dvar_SetCommand(const char *dvarName, const char *string);
void Dvar_SetDomainFunc(const dvar_t *dvar, bool (*customFunc)(dvar_t *, DvarValue));
void Dvar_Reset(const dvar_t *dvar, DvarSetSource setSource);

int Dvar_GetInt(const char *dvarName);
const dvar_t *Dvar_RegisterBool(const char *dvarName, bool value, unsigned int flags, const char *description);
const dvar_t *Dvar_RegisterInt(const char *dvarName, int value, int min, int max, unsigned int flags,
                               const char *description);
const dvar_t *Dvar_RegisterString(const char *dvarName, const char *value, unsigned int flags,
                                  const char *description);
const dvar_t *Dvar_RegisterVec2(const char *dvarName, float x, float y, float min, float max, unsigned int flags,
                                const char *description);
const dvar_t *Dvar_RegisterVec3(const char *dvarName, float x, float y, float z, float min, float max,
                                unsigned int flags, const char *description);
const dvar_t *Dvar_RegisterVec3Color(const char *dvarName, float r, float g, float b, float max, unsigned int flags,
                                     const char *description);
const dvar_t *Dvar_RegisterVec4(const char *dvarName, float x, float y, float z, float w, float min, float max,
                                unsigned int flags, const char *description);
const dvar_t *Dvar_RegisterColor(const char *dvarName, float r, float g, float b, float a, unsigned int flags,
                                 const char *description);
const dvar_t *Dvar_RegisterEnum(const char *dvarName, const char *const *const valueList, int defaultIndex,
                                unsigned int flags, const char *description);
const dvar_t *Dvar_RegisterFloat(const char *dvarName, float value, float min, float max, unsigned int flags,
                                 const char *description);
void Dvar_OverrideCheatProtection(bool override);
void Dvar_SetInt(const dvar_t *dvar, int value);
