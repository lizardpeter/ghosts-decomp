// client/cl_console.cpp: what is left of the console in the Store build: the game's message windows and the chat line.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses; names, prototypes and order
// are the 360 client's and the PS4 server's (PDBs). The Store build has no developer console: no input line, no output window
// (nothing prints to it either: Com_Printf is compiled out), no key that opens it. enhanced/client/cl_console.cpp has one.

#include "client/client.h"
#include "client/screen_placement.h"
#include "gfx_d3d/r_font.h"
#include "qcommon/dvar.h"

#include "iw6_static.h"
#define IW6_SOURCE "client/cl_console.cpp"

extern "C" float floorf(float x);
extern const dvar_t *cl_modifiedDebugPlacement;  // qcommon/common.cpp

struct Console  // the server's without its output window
{
	char textTempLine[512];  // the line being put together
	unsigned int lineOffset;
	int prevChannel;
	int fontHeight;
	int visibleLineCount;
	int visiblePixelWidth;
	float screenMin[2];
	float screenMax[2];
	// the message windows follow
};
static_assert(__builtin_offsetof(Console, fontHeight) == 0x208, "Console (Store)");
static_assert(__builtin_offsetof(Console, screenMin) == 0x214, "Console (Store)");
IW6_STATIC Console con IW6_AT("", "con");

// Store 1403094E0, client/cl_console.cpp:633 on the 360. The console's rectangle in the window, and how much text fits.
void Con_CheckResize()
{
	const ScreenPlacement *scrPlace = ScrPlace_GetFullPlacement();
	const float border = cl_modifiedDebugPlacement->current.enabled ? -20.0f : 4.0f;
	con.screenMin[0] = floorf(ScrPlace_ApplyX(scrPlace, border, 1));
	con.screenMin[1] = floorf(ScrPlace_ApplyY(scrPlace, border, 1));
	con.screenMax[0] = floorf(ScrPlace_ApplyX(scrPlace, -border, 3));
	con.screenMax[1] = floorf(ScrPlace_ApplyY(scrPlace, -border, 3));
	if (!cls.consoleFont)
	{
		con.fontHeight = 0;
		con.visibleLineCount = 0;
		con.visiblePixelWidth = 0;
		return;
	}
	con.fontHeight = R_TextHeight(cls.consoleFont);
	con.visibleLineCount = (int)(con.screenMax[1] - con.screenMin[1] - (float)(2 * con.fontHeight) - 24.0f) / con.fontHeight;
	con.visiblePixelWidth = (int)(con.screenMax[0] - con.screenMin[0] - 10.0f - 18.0f);
}
