// client_mp/cl_main_mp.cpp, enhanced: a command nobody knows says so in the console (P0073), as on the 360, where the Store build
// has the line compiled out.

#include "client/client.h"
#include "enhanced/console.h"
#include "qcommon/cmd.h"

void CL_AddReliableCommand(LocalClientNum_t localClientNum, const char *cmd);
void Com_sprintf(char *dest, int size, const char *fmt, ...);

// Store 140313C80 (faithful: src/client_mp/cl_main_mp.cpp)
void CL_ForwardCommandToServer(LocalClientNum_t localClientNum, const char *string)
{
	const char *cmd = Cmd_Argv(0);
	if (*cmd == '-')
		return;
	if (clientUIActives[0].connectionState < CA_CONNECTED || *cmd == '+')
	{
		char text[256];
		Com_sprintf(text, sizeof(text), "Unknown command \"%s\"\n", cmd);
		Con_Print(text);
		return;
	}
	CL_AddReliableCommand(localClientNum, Cmd_Argc() < 2 ? cmd : string);
}
