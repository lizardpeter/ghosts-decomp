// client_mp/cl_scrn_mp.cpp, enhanced: the menus' and the loading screens' frame rates are settings (P0072), and the developer
// console is drawn (P0073).
//
// The original updates the screen below CA_ACTIVE at most every 16 ms (62.5 fps) in the menus and every 33 ms (30 fps) from
// CA_LOADING on, whatever com_maxfps says (B0131). Here each has a cap of its own, on the microsecond clock, so 144 is 144:
//
//   com_menuMaxFps     default 240: the menus, below CA_LOADING
//   com_loadingMaxFps  default 240: loading a map
//
// 0 is no cap of its own (com_maxfps only). A frame the cap holds back draws nothing and gives the CPU away. A cap starts a new
// cadence when it falls more than a frame behind. In a game nothing changes.

#include "client/client.h"
#include "client_mp/client_mp.h"
#include "enhanced/console.h"
#include "enhanced/font_texture.h"
#include "enhanced/render_time.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#include "iw6_static.h"
#define IW6_SOURCE "client_mp/cl_scrn_mp.cpp"

void Sys_Sleep(int msec);  // win32/win_shared.cpp
extern int scr_initialized;
extern bool updateScreenCalled;
IW6_STATIC int s_lastUpdateScreenTime IW6_AT("", "s_lastUpdateScreenTime");

void SCR_UpdateFrame();
void CG_DrawFullScreenUI(LocalClientNum_t localClientNum);
void UI_RefreshFullscreen(LocalClientNum_t localClientNum);
bool CG_CharacterSceneActive();
void R_DrawCharacterSceneDebug();
void R_DrawBlurSceneDebug();

const dvar_t *com_menuMaxFps;
const dvar_t *com_loadingMaxFps;
long long scr_nextUpdateUs;  // when the screen may next be updated below CA_ACTIVE (0: now)

static bool SCR_UpdateDue(bool loading)
{
	const int maxFps = (loading ? com_loadingMaxFps : com_menuMaxFps)->current.integer;
	if (maxFps <= 0)
	{
		scr_nextUpdateUs = 0;
		return true;
	}
	const long long now = Sys_Microseconds();
	const long long period = 1000000 / maxFps;
	if (scr_nextUpdateUs && now < scr_nextUpdateUs)
		return false;
	scr_nextUpdateUs = scr_nextUpdateUs && now - scr_nextUpdateUs < period ? scr_nextUpdateUs + period : now + period;
	return true;
}

// Store 14031B6A0 (faithful: src/client_mp/cl_scrn_mp.cpp)
void SCR_UpdateScreen()
{
	if (updateScreenCalled)
		return;
	if (!com_loadingMaxFps)
	{
		com_menuMaxFps = Dvar_RegisterInt("com_menuMaxFps", 240, 0, 1000, DVAR_ARCHIVE,
		                                  "Cap the menus' frames per second (0: com_maxfps only)");
		com_loadingMaxFps = Dvar_RegisterInt("com_loadingMaxFps", 240, 0, 1000, DVAR_ARCHIVE,
		                                     "Cap the loading screen's frames per second (0: com_maxfps only)");
	}
	const connstate_t state = clientUIActives[0].connectionState;
	if (state < CA_ACTIVE)
	{
		if (!SCR_UpdateDue(state >= CA_LOADING))
		{
			Sys_Sleep(0);
			return;
		}
		s_lastUpdateScreenTime = Sys_Milliseconds();
	}
	else
	{
		scr_nextUpdateUs = 0;
	}
	if (scr_initialized && !Com_ErrorEntered())
	{
		updateScreenCalled = true;
		R_UpdateFontTexture();  // P0120
		SCR_UpdateFrame();
		updateScreenCalled = false;
	}
}

// (faithful: src/client_mp/cl_scrn_mp.cpp) The console goes where the 360 client draws it.
void CL_DrawScreen(LocalClientNum_t localClientNum)
{
	if (!cls.rendererStarted)
		return;
	CG_DrawFullScreenUI(LOCAL_CLIENT_0);
	UI_RefreshFullscreen(LOCAL_CLIENT_0);
	if (CG_CharacterSceneActive())
		R_DrawCharacterSceneDebug();
	R_DrawBlurSceneDebug();
	Con_DrawConsole();
}
