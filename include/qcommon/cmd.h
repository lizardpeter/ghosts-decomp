// qcommon/cmd.h: console command arguments and registration, and the command buffer (types and prototypes from the PS4
// server PDB and MAP, iw6_ds_ps4).
#pragma once

#include "client/client.h"  // LocalClientNum_t

struct CmdArgs
{
	int nesting;
	LocalClientNum_t localClientNum[8];
	int controllerIndex[8];
	int argc[8];
	const char **argv[8];
};

// The storage a tokenized line's arguments live in: a stack over all nested command lines.
struct CmdArgsPrivate
{
	char textPool[8192];
	const char *argvPool[512];
	int usedTextPool[8];
	int totalUsedArgvPool;
	int totalUsedTextPool;
};

struct cmd_function_s
{
	cmd_function_s *next;
	const char *name;
	void (*function)();
};

struct CmdText
{
	unsigned char *data;
	int maxsize;
	int cmdsize;
};

// A script's notify for a player's command: clientNum -1 is every player.
struct CmdScriptNotify
{
	int clientNum;
	unsigned short cmdIndex;  // Key_GetBindingForCmd
	unsigned int notify;      // scr_string_t
};

extern CmdArgs cmd_args;
extern CmdArgs sv_cmd_args;

void Cmd_AddCommandInternal(const char *cmdName, void (*function)(), cmd_function_s *allocedCmd);
void Cmd_AddServerCommandInternal(const char *cmdName, void (*function)(), cmd_function_s *allocedCmd);
void Cmd_RemoveCommand(const char *cmdName);
void Cmd_Init();
void Cmd_Shutdown();
void Cmd_TokenizeString(const char *text_in);
void Cmd_TokenizeStringWithLimit(const char *text_in, int max_tokens);
void Cmd_EndTokenizedString();
void SV_Cmd_TokenizeString(const char *text_in);
void SV_Cmd_EndTokenizedString();
void SV_Cmd_ArgvBuffer(int arg, char *buffer, int bufferLength);
void Cmd_ExecuteSingleCommand(LocalClientNum_t localClientNum, int controllerIndex, const char *text);
void Cmd_ExecuteSingleCommandFromDisk(LocalClientNum_t localClientNum, int controllerIndex, const char *text);
void Cbuf_Init();
void Cbuf_AddText(LocalClientNum_t localClientNum, const char *text);
void Cbuf_InsertText(LocalClientNum_t localClientNum, const char *text);
void Cbuf_AddCall(LocalClientNum_t localClientNum, void (*function)(LocalClientNum_t));
void Cbuf_ExecuteBuffer(LocalClientNum_t localClientNum, int controllerIndex, const char *buffer);
void Cbuf_Execute(LocalClientNum_t localClientNum, int controllerIndex);

// Inlines from this header (qcommon/cmd.h:220 for Cmd_Argv, which the linker also kept out of line).
inline int Cmd_Argc()
{
	return cmd_args.argc[cmd_args.nesting];
}

inline const char *Cmd_Argv(int argIndex)
{
	if (argIndex >= Cmd_Argc())
		return "";
	return cmd_args.argv[cmd_args.nesting][argIndex];
}

inline const char *SV_Cmd_Argv(int argIndex)
{
	if (argIndex >= sv_cmd_args.argc[sv_cmd_args.nesting])
		return "";
	return sv_cmd_args.argv[sv_cmd_args.nesting][argIndex];
}

// Registers a command with storage for its list node: one static cmd_function_s per call site. In the
// reconstruction the static is the original's (IW6_STATIC), declared at the call site.
#define Cmd_AddCommand(name, function, var) Cmd_AddCommandInternal(name, function, &var)
