// The developer console (enhanced/client/cl_console.cpp).
#pragma once

struct dvar_t;

// A line (or several) in the output window. Main thread.
void Con_Print(const char *text);
// The console over everything else: called at the end of each frame's 2D.
void Con_DrawConsole();
// What the code says a dvar is for; null for one only a config file or a command made (enhanced/universal/dvar.cpp).
const char *Dvar_GetDescription(const dvar_t *dvar);
// What a dvar may be set to, as "Domain is ..." (enhanced/qcommon/dvar_cmds.cpp).
void Dvar_DomainToString(const dvar_t *dvar, char *text, int size);
