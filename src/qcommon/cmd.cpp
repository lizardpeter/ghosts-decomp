// qcommon/cmd.cpp: the command buffer and the console commands' dispatcher.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses, with the PS4
// server's names, prototypes and line numbers (iw6_ds_ps4, PDB). The two builds have the same code but for what is said
// at each function: the Store build's Cmd_ExecuteSingleCommand sends what nobody handles to the server, and its
// Cmd_ExecuteSingleCommandFromDisk has only the list of commands a config file may use.
//
// Text comes in through Cbuf_AddText (keys, menus, the console), runs once a frame in Cbuf_Execute, one command at a time
// (split at ';' outside quotes and at line ends), and every command goes through Cmd_ExecuteSingleCommand: a registered
// command, then a dvar (Dvar_Command), then the local server's game commands, then the server.

#include <stdlib.h>
#include <string.h>

#include <iw6_static.h>

#include "client/client.h"
#include "qcommon/cmd.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#define IW6_SOURCE "qcommon/cmd.cpp"

#define MAX_CMD_LINE 4096
#define CMD_TEXT_SIZE 0x10000

extern int cmd_wait;                  // frames the command buffer still waits
extern const dvar_t *com_sv_running;  // qcommon/common.cpp

IW6_STATIC cmd_function_s *cmd_functions IW6_AT("", "cmd_functions");  // the last command used first
IW6_STATIC cmd_function_s *sv_cmd_functions IW6_AT("", "sv_cmd_functions");
IW6_STATIC CmdArgsPrivate cmd_argsPrivate IW6_AT("", "cmd_argsPrivate");
IW6_STATIC CmdArgsPrivate sv_cmd_argsPrivate IW6_AT("", "sv_cmd_argsPrivate");
IW6_STATIC CmdText cmd_textArray[1] IW6_AT("", "cmd_textArray");
IW6_STATIC unsigned int cmd_funcCount[1] IW6_AT("", "cmd_funcCount");
IW6_STATIC unsigned char cmd_text_buf[1][CMD_TEXT_SIZE] IW6_AT("", "cmd_text_buf");
IW6_STATIC void (*cmd_funcArray[1][32])(LocalClientNum_t) IW6_AT("", "cmd_funcArray");

// What a config file on disk may contain (compared with the start of each line)
IW6_STATIC const char *DISKCMD_WL[3] IW6_AT("", "DISKCMD_WL") IW6_INIT(= { "unbindall", "bind ", "seta " });

void SV_WaitServer();                     // server_mp/sv_main_pc_mp.cpp
int SV_GameCommand();                     // server_mp/sv_game_mp.cpp
void Com_CheckError();                    // qcommon/common.cpp
void Com_DefaultExtension(char *path, int maxSize, const char *extension);
const char *Com_GetFilenameSubString(const char *pathname);
void UI_IncExpressionExecuteTime();       // ui/ui_expressions.cpp
int Dvar_Command();                       // qcommon/dvar_cmds.cpp
extern "C" int FS_ReadFile(const char *qpath, void **buffer);
extern "C" void FS_FreeFile(void *buffer);
char *DB_ReadRawFile(const char *filename, char *buf, int size);
bool Key_IsValidGamePadChar(const char key);
void CL_ForwardCommandToServer(LocalClientNum_t localClientNum, const char *string);  // client_mp/cl_main_mp.cpp

// Store 1404443D0, an empty function (the PS4 server has it folded with the others; name from the 360 client). It marks a
// command the client only passes on: Cmd_ExecuteSingleCommand compares with its address and gives the line to the local
// server. Commands the original registers hold the original's address, so it is named here, not defined.
IW6_STATIC void Cbuf_AddServerText_f() IW6_AT("", "Cbuf_AddServerText_f");

// Store 140445B10, qcommon/cmd.cpp:159. "wait [frames]": the rest of the command buffer runs that much later.
void Cmd_Wait_f()
{
	if (Cmd_Argc() == 2)
		cmd_wait = atoi(Cmd_Argv(1));
	else
		cmd_wait = 1;
}

// Store 1404447D0, qcommon/cmd.cpp:180
void Cbuf_Init()
{
	Sys_EnterCriticalSection(CRITSECT_CBUF);
	cmd_textArray[0].data = cmd_text_buf[0];
	cmd_textArray[0].maxsize = CMD_TEXT_SIZE;
	cmd_textArray[0].cmdsize = 0;
	cmd_funcCount[0] = 0;
	Sys_LeaveCriticalSection(CRITSECT_CBUF);
}

// Store 1404443E0, qcommon/cmd.cpp:247. Text that doesn't fit is dropped whole, without a word.
void Cbuf_AddText(LocalClientNum_t localClientNum, const char *text)
{
	Sys_EnterCriticalSection(CRITSECT_CBUF);
	if ((text[0] == 'p' || text[0] == 'P') && text[1] == '0')
	{
		// "p0 command": the first local client's
		text += 2;
		localClientNum = LOCAL_CLIENT_0;
		while (*text == ' ')
			text++;
	}

	int l = 0;
	while (text[l])
		l++;

	CmdText *cmd_text = &cmd_textArray[localClientNum];
	if (cmd_text->cmdsize + l < cmd_text->maxsize)
	{
		memcpy(&cmd_text->data[cmd_text->cmdsize], text, l + 1);
		cmd_text->cmdsize += l;
	}
	Sys_LeaveCriticalSection(CRITSECT_CBUF);
}

// Store 140444360, qcommon/cmd.cpp:287. A function to call before the buffer's text; a 33rd is dropped.
void Cbuf_AddCall(LocalClientNum_t localClientNum, void (*function)(LocalClientNum_t))
{
	Sys_EnterCriticalSection(CRITSECT_CBUF);
	const unsigned int count = cmd_funcCount[localClientNum];
	if (count < 32)
	{
		cmd_funcCount[localClientNum] = count + 1;
		cmd_funcArray[localClientNum][count] = function;
	}
	Sys_LeaveCriticalSection(CRITSECT_CBUF);
}

// Store 140444810, qcommon/cmd.cpp:320. Text to run before what is already in the buffer; a line end is added.
void Cbuf_InsertText(LocalClientNum_t localClientNum, const char *text)
{
	Sys_EnterCriticalSection(CRITSECT_CBUF);
	CmdText *cmd_text = &cmd_textArray[localClientNum];
	const int len = (int)strlen(text) + 1;
	if (cmd_text->cmdsize + len <= cmd_text->maxsize)
	{
		for (int i = cmd_text->cmdsize - 1; i >= 0; i--)
			cmd_text->data[i + len] = cmd_text->data[i];
		memcpy(cmd_text->data, text, len - 1);
		cmd_text->data[len - 1] = '\n';
		cmd_text->cmdsize += len;
	}
	Sys_LeaveCriticalSection(CRITSECT_CBUF);
}

// qcommon/cmd.cpp:381 (inlined into Cmd_ExecuteSingleCommand in the Store build)
void Cmd_ExecuteServerString(const char *text)
{
	SV_Cmd_TokenizeString(text);
	if (sv_cmd_args.argc[sv_cmd_args.nesting])
	{
		const char *arg0 = SV_Cmd_Argv(0);
		for (cmd_function_s **prev = &sv_cmd_functions; *prev; prev = &(*prev)->next)
		{
			cmd_function_s *cmd = *prev;
			if (I_stricmp(arg0, cmd->name))
				continue;
			*prev = cmd->next;
			cmd->next = sv_cmd_functions;
			sv_cmd_functions = cmd;
			if (cmd->function)
				cmd->function();
			break;
		}
	}
	SV_Cmd_EndTokenizedString();
}

// Store 140444940, qcommon/cmd.cpp:427
void Cmd_AddServerCommandInternal(const char *cmdName, void (*function)(), cmd_function_s *allocedCmd)
{
	for (cmd_function_s *cmd = sv_cmd_functions; cmd; cmd = cmd->next)
	{
		if (!strcmp(cmdName, cmd->name))
			return;
	}
	allocedCmd->name = cmdName;
	allocedCmd->function = function;
	allocedCmd->next = sv_cmd_functions;
	sv_cmd_functions = allocedCmd;
}

// Store 1404446D0, qcommon/cmd.cpp:481. Runs a whole text at once, not through the buffer. A line of 4095 characters or
// more is cut there and its rest runs as the next command.
void Cbuf_ExecuteBufferInternal(LocalClientNum_t localClientNum, int controllerIndex, const char *buffer,
                                void (*singleCmdExecFunc)(LocalClientNum_t, int, const char *))
{
	char line[MAX_CMD_LINE];

	int size = (int)strlen(buffer);
	while (size)
	{
		bool inQuotes = false;
		int i = 0;
		for (; i < size; i++)
		{
			if (buffer[i] == '"')
				inQuotes = !inQuotes;
			if ((!inQuotes && buffer[i] == ';') || buffer[i] == '\n' || buffer[i] == '\r')
				break;
		}
		if (i >= MAX_CMD_LINE - 1)
			i = MAX_CMD_LINE - 1;
		memcpy(line, buffer, i);
		line[i] = 0;
		if (i != size)
			i++;
		size -= i;
		buffer += i;
		singleCmdExecFunc(localClientNum, controllerIndex, line);
	}
	UI_IncExpressionExecuteTime();
}

// Store 1404446C0, qcommon/cmd.cpp:527
void Cbuf_ExecuteBuffer(LocalClientNum_t localClientNum, int controllerIndex, const char *buffer)
{
	Cbuf_ExecuteBufferInternal(localClientNum, controllerIndex, buffer, Cmd_ExecuteSingleCommand);
}

// qcommon/cmd.cpp:545 (inlined into Cbuf_Execute in the Store build). A command may add to the buffer it came from, so its
// text leaves the buffer first, and the critical section is left while it runs.
void Cbuf_ExecuteInternal(LocalClientNum_t localClientNum, int controllerIndex)
{
	char line[MAX_CMD_LINE];

	CmdText *cmd_text = &cmd_textArray[localClientNum];
	while (cmd_text->cmdsize)
	{
		if (cmd_wait)
		{
			// skip out while text still remains in the buffer, leaving it for the next frame
			cmd_wait--;
			break;
		}

		const char *text = (const char *)cmd_text->data;
		bool inQuotes = false;
		int i = 0;
		for (; i < cmd_text->cmdsize; i++)
		{
			if (text[i] == '"')
				inQuotes = !inQuotes;
			if ((!inQuotes && text[i] == ';') || text[i] == '\n' || text[i] == '\r')
				break;
		}
		if (i >= MAX_CMD_LINE - 1)
			i = MAX_CMD_LINE - 1;
		memcpy(line, text, i);
		line[i] = 0;

		if (i == cmd_text->cmdsize)
		{
			cmd_text->cmdsize = 0;
		}
		else
		{
			i++;
			cmd_text->cmdsize -= i;
			memmove(cmd_text->data, cmd_text->data + i, cmd_text->cmdsize);
		}
		Sys_LeaveCriticalSection(CRITSECT_CBUF);
		Cmd_ExecuteSingleCommand(localClientNum, controllerIndex, line);
		Sys_EnterCriticalSection(CRITSECT_CBUF);
	}
}

// qcommon/cmd.cpp:613 (inlined into Cbuf_Execute in the Store build)
void Cbuf_FuncExecute(LocalClientNum_t localClientNum)
{
	while (cmd_funcCount[localClientNum])
	{
		cmd_funcCount[localClientNum]--;
		void (*function)(LocalClientNum_t) = cmd_funcArray[localClientNum][0];
		memcpy(&cmd_funcArray[localClientNum][0], &cmd_funcArray[localClientNum][1],
		       8ull * cmd_funcCount[localClientNum]);
		Sys_LeaveCriticalSection(CRITSECT_CBUF);
		SV_WaitServer();
		function(localClientNum);
		Sys_EnterCriticalSection(CRITSECT_CBUF);
	}
}

// Store 1404444C0, qcommon/cmd.cpp:637
void Cbuf_Execute(LocalClientNum_t localClientNum, int controllerIndex)
{
	Sys_EnterCriticalSection(CRITSECT_CBUF);
	Cbuf_FuncExecute(localClientNum);
	Cbuf_ExecuteInternal(localClientNum, controllerIndex);
	Sys_LeaveCriticalSection(CRITSECT_CBUF);
}

// Store 140444C30, qcommon/cmd.cpp:679. A config file outside the fastfiles: only what DISKCMD_WL allows, and cheat dvars
// keep their protection while it runs.
bool Cmd_ExecFromDisk(LocalClientNum_t localClientNum, int controllerIndex, const char *filename)
{
	char *f;

	FS_ReadFile(filename, (void **)&f);
	if (!f)
		return false;
	Dvar_OverrideCheatProtection(false);
	Cbuf_ExecuteBufferInternal(localClientNum, controllerIndex, f, Cmd_ExecuteSingleCommandFromDisk);
	Dvar_OverrideCheatProtection(true);
	FS_FreeFile(f);
	return true;
}

// Store 140444CA0, qcommon/cmd.cpp:754. The player's two config files come from the disk, everything else from a rawfile in
// a fastfile. (The PS4 server passes controller 0 where the client passes the command's.)
void Cmd_Exec_f()
{
	char filename[64];

	if (Cmd_Argc() != 2)
		return;
	I_strncpyz(filename, Cmd_Argv(1), sizeof(filename));
	Com_DefaultExtension(filename, sizeof(filename), ".cfg");

	const bool isConfig = !I_stricmp(Com_GetFilenameSubString(filename), "config_mp.cfg");
	const bool isKeys = !isConfig && !I_stricmp(Com_GetFilenameSubString(filename), "keys_mp.cfg");
	const int controllerIndex = cmd_args.controllerIndex[cmd_args.nesting];
	if (isConfig || isKeys)
	{
		if (!Cmd_ExecFromDisk(LOCAL_CLIENT_0, controllerIndex, filename) && isKeys)
			Cmd_ExecFromDisk(LOCAL_CLIENT_0, cmd_args.controllerIndex[cmd_args.nesting], "keys.cfg");
		return;
	}

	LargeLocal textBuf(0x18000);
	const char *text = DB_ReadRawFile(filename, (char *)textBuf.GetBuf(), 0x18000);
	if (text)
		Cbuf_ExecuteBufferInternal(LOCAL_CLIENT_0, controllerIndex, text, Cmd_ExecuteSingleCommand);
}

// Store 1404449B0 (Black Ops' Cmd_ArgsBuffer, qcommon/cmd.cpp: lineage; not in the PS4 server). The arguments from `start`
// on, with a space between.
void Cmd_ArgsBuffer(int start, char *buffer, int bufLength)
{
	bufLength--;
	const int argc = Cmd_Argc();
	const char **argv = cmd_args.argv[cmd_args.nesting];
	for (int i = start; i < argc; i++)
	{
		for (const char *s = argv[i]; *s; s++)
		{
			*buffer++ = *s;
			if (!--bufLength)
			{
				*buffer = 0;
				return;
			}
		}
		if (bufLength == 1)
			break;
		if (i != argc - 1)
		{
			*buffer++ = ' ';
			bufLength--;
		}
	}
	*buffer = 0;
}

// Store 140445B60, qcommon/cmd.cpp:893
void SV_Cmd_ArgvBuffer(int arg, char *buffer, int bufferLength)
{
	I_strncpyz(buffer, SV_Cmd_Argv(arg), bufferLength);
}

static void Cmd_AddTextToPool(CmdArgsPrivate *args, char c)
{
	args->textPool[args->totalUsedTextPool] = c;
	const int used = args->totalUsedTextPool + 1;
	args->totalUsedTextPool = used < 0x1FFE ? used : 0x1FFE;
}

// Printable characters, the two icon escapes (0x16, 0x1E) and the gamepad button glyphs make up a token
static bool Cmd_IsTokenChar(char c)
{
	const unsigned char u = (unsigned char)c;
	if (((u - 0x16) & 0xF6) == 0 && u != 0x17)
		return true;
	return u > ' ' || Key_IsValidGamePadChar(c);
}

// Store 140445770, qcommon/cmd.cpp:987. The last token allowed takes the rest of the line. The Store build unescapes \"
// inside quotes; so does the PS4 server.
int Cmd_TokenizeStringInternal(const char *text_in, int max_tokens, const char **const argv,
                               CmdArgsPrivate *argsPriv)
{
	int argc = 0;

	while (true)
	{
		while (true)
		{
			// skip whitespace and comments
			if (!*text_in)
				return argc;
			if (!Cmd_IsTokenChar(*text_in))
			{
				text_in++;
				continue;
			}
			if (text_in[0] != '/')
				break;
			if (text_in[1] == '/')
				return argc;
			if (text_in[1] != '*')
				break;
			text_in += 2;
			while (*text_in && (text_in[0] != '*' || text_in[1] != '/'))
				text_in++;
			if (!*text_in)
				return argc;
			text_in += 2;
		}

		argv[argc++] = &argsPriv->textPool[argsPriv->totalUsedTextPool];
		if (--max_tokens == 0)
		{
			Cmd_AddTextToPool(argsPriv, *text_in);
			while (*text_in)
				Cmd_AddTextToPool(argsPriv, *++text_in);
			return argc;
		}

		if (*text_in == '"')
		{
			text_in++;
			while (*text_in && *text_in != '"')
			{
				if (text_in[0] == '\\' && text_in[1] == '"')
					text_in++;
				Cmd_AddTextToPool(argsPriv, *text_in);
				text_in++;
			}
			Cmd_AddTextToPool(argsPriv, 0);
			if (!*text_in)
				return argc;
			text_in++;
			if (!*text_in)
				return argc;
			continue;
		}

		do
		{
			Cmd_AddTextToPool(argsPriv, *text_in);
			text_in++;
			if (!*text_in)
			{
				Cmd_AddTextToPool(argsPriv, 0);
				return argc;
			}
		} while (Cmd_IsTokenChar(*text_in) && !(text_in[0] == '/' && (text_in[1] == '/' || text_in[1] == '*')));
		Cmd_AddTextToPool(argsPriv, 0);
	}
}

// qcommon/cmd.cpp (inlined into its three callers in both builds)
static void Cmd_TokenizeStringKernel(const char *text_in, int max_tokens, CmdArgs *args, CmdArgsPrivate *argsPriv)
{
	args->nesting++;
	args->localClientNum[args->nesting] = LOCAL_CLIENT_INVALID;
	argsPriv->usedTextPool[args->nesting] = -argsPriv->totalUsedTextPool;
	args->controllerIndex[args->nesting] = 0;
	args->argv[args->nesting] = &argsPriv->argvPool[argsPriv->totalUsedArgvPool];
	args->argc[args->nesting] = Cmd_TokenizeStringInternal(text_in, max_tokens, args->argv[args->nesting], argsPriv);
	argsPriv->totalUsedArgvPool += args->argc[args->nesting];
	argsPriv->usedTextPool[args->nesting] += argsPriv->totalUsedTextPool;
}

static void Cmd_EndTokenizedStringKernel(CmdArgs *args, CmdArgsPrivate *argsPriv)
{
	argsPriv->totalUsedArgvPool -= args->argc[args->nesting];
	argsPriv->totalUsedTextPool -= argsPriv->usedTextPool[args->nesting];
	args->nesting--;
}

// Store 1404459D0, qcommon/cmd.cpp:1167
void Cmd_TokenizeStringWithLimit(const char *text_in, int max_tokens)
{
	Cmd_TokenizeStringKernel(text_in, max_tokens, &cmd_args, &cmd_argsPrivate);
}

// Store 140445690, qcommon/cmd.cpp:1173
void Cmd_TokenizeString(const char *text_in)
{
	Cmd_TokenizeStringWithLimit(text_in, 512 - cmd_argsPrivate.totalUsedArgvPool);
}

// Store 140444BF0, qcommon/cmd.cpp:1179
void Cmd_EndTokenizedString()
{
	Cmd_EndTokenizedStringKernel(&cmd_args, &cmd_argsPrivate);
}

// Store 140445BE0, qcommon/cmd.cpp:1185
void SV_Cmd_TokenizeString(const char *text_in)
{
	Cmd_TokenizeStringKernel(text_in, 512 - sv_cmd_argsPrivate.totalUsedArgvPool, &sv_cmd_args, &sv_cmd_argsPrivate);
}

// Store 140445BA0, qcommon/cmd.cpp:1191
void SV_Cmd_EndTokenizedString()
{
	Cmd_EndTokenizedStringKernel(&sv_cmd_args, &sv_cmd_argsPrivate);
}

// Store 1404448D0, qcommon/cmd.cpp:1210. A name registered twice keeps its first function (compared with case).
void Cmd_AddCommandInternal(const char *cmdName, void (*function)(), cmd_function_s *allocedCmd)
{
	for (cmd_function_s *cmd = cmd_functions; cmd; cmd = cmd->next)
	{
		if (!strcmp(cmdName, cmd->name))
			return;
	}
	allocedCmd->name = cmdName;
	allocedCmd->function = function;
	allocedCmd->next = cmd_functions;
	cmd_functions = allocedCmd;
}

// Store 140445560, qcommon/cmd.cpp:1235
void Cmd_RemoveCommand(const char *cmdName)
{
	for (cmd_function_s **back = &cmd_functions; *back; back = &(*back)->next)
	{
		if (!strcmp(cmdName, (*back)->name))
		{
			*back = (*back)->next;
			return;
		}
	}
}

// Store 140445670, qcommon/cmd.cpp:1284
void Cmd_Shutdown()
{
	cmd_functions = 0;
	sv_cmd_functions = 0;
}

// Store 140444E50, qcommon/cmd.cpp:1502. A command that is found moves to the front of the list. The Store build ends with
// what the server's stripped build can't do: a line nobody handled goes to the server the client is connected to.
void Cmd_ExecuteSingleCommand(LocalClientNum_t localClientNum, int controllerIndex, const char *text)
{
	Cmd_TokenizeString(text);
	if (Cmd_Argc())
	{
		cmd_args.localClientNum[cmd_args.nesting] = localClientNum;
		cmd_args.controllerIndex[cmd_args.nesting] = controllerIndex;

		const char *arg0 = Cmd_Argv(0);
		cmd_function_s **prev = &cmd_functions;
		cmd_function_s *cmd = 0;
		for (; *prev; prev = &(*prev)->next)
		{
			if (I_stricmp(arg0, (*prev)->name))
				continue;
			cmd = *prev;
			*prev = cmd->next;
			cmd->next = cmd_functions;
			cmd_functions = cmd;
			break;
		}

		if (cmd && cmd->function)
		{
			if (cmd->function == Cbuf_AddServerText_f)
			{
				SV_WaitServer();
				Com_CheckError();
				Cmd_ExecuteServerString(text);
			}
			else
			{
				cmd->function();
			}
		}
		else if (!Dvar_Command())
		{
			if (!com_sv_running || !com_sv_running->current.enabled || !SV_GameCommand())
				CL_ForwardCommandToServer(localClientNum, text);
		}
	}
	Cmd_EndTokenizedString();
}

// Store 1404451F0, qcommon/cmd.cpp:1612. The PS4 server also runs a line whose first word is a dvar with flag 0x10000; the
// Store build drops every line that doesn't start with a command of DISKCMD_WL.
void Cmd_ExecuteSingleCommandFromDisk(LocalClientNum_t localClientNum, int controllerIndex, const char *text)
{
	for (int i = 0; i < 3; i++)
	{
		if (!I_strnicmp(text, DISKCMD_WL[i], (int)strlen(DISKCMD_WL[i])))
		{
			Cmd_ExecuteSingleCommand(localClientNum, controllerIndex, text);
			return;
		}
	}
}

// Store 140445280, qcommon/cmd.cpp:1708
void Cmd_Init()
{
	IW6_STATIC cmd_function_s Cmd_Exec_f_VAR IW6_AT("Cmd_Init", "Cmd_Exec_f_VAR");
	IW6_STATIC cmd_function_s Cmd_Wait_f_VAR IW6_AT("Cmd_Init", "Cmd_Wait_f_VAR");

	cmd_args.nesting = -1;
	cmd_argsPrivate.totalUsedArgvPool = 0;
	cmd_argsPrivate.totalUsedTextPool = 0;
	sv_cmd_args.nesting = -1;
	sv_cmd_argsPrivate.totalUsedArgvPool = 0;
	sv_cmd_argsPrivate.totalUsedTextPool = 0;
	Cmd_AddCommand("exec", Cmd_Exec_f, Cmd_Exec_f_VAR);
	Cmd_AddCommand("wait", Cmd_Wait_f, Cmd_Wait_f_VAR);
}
