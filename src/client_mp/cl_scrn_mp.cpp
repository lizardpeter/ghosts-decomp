// client_mp/cl_scrn_mp.cpp: the screen's update once a frame.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses; names, prototypes, order
// and the split into functions are the 360 client's (x360_mp_0909, PDB, client_mp/cl_scrn_mp.cpp), where the Store build
// inlines SCR_UpdateFrame and CL_DrawScreen into SCR_UpdateScreen. The Store build has a limit of its own the 360 client
// lacks: below CA_ACTIVE the screen is updated at most every 16 ms, from CA_LOADING on every 33.

#include "client/client.h"
#include "client_mp/client_mp.h"
#include "qcommon/qcommon.h"

#include "iw6_static.h"
#define IW6_SOURCE "client_mp/cl_scrn_mp.cpp"

extern int scr_initialized;
extern bool updateScreenCalled;
extern bool g_inFrontEnd;
IW6_STATIC int s_lastUpdateScreenTime IW6_AT("", "s_lastUpdateScreenTime");

int CL_DrawSingleFrame(LocalClientNum_t localClientNum, unsigned int type);
void SCR_DrawScreenField(LocalClientNum_t localClientNum, int refreshedUI);
void SND_InitFXSounds();
void R_BeginFrame();
void R_EndFrame();
void sub_14064D030();  // the end of a frame (R_IssueRenderCommandsEnd's place)
int R_SkinCacheReachedThreshold();
void ScrPlace_EndFrame();
void CG_FreeClientCorpse(LocalClientNum_t localClientNum);
void CG_DrawFullScreenUI(LocalClientNum_t localClientNum);
void UI_RefreshFullscreen(LocalClientNum_t localClientNum);
bool CG_CharacterSceneActive();
void R_DrawCharacterSceneDebug();
void R_DrawBlurSceneDebug();

// client_mp/cl_scrn_mp.cpp:337 on the 360 (inlined into SCR_UpdateScreen in the Store build). What is drawn over everything
// else; the 360 client draws the console here (Con_DrawConsole), the Store build has none.
void CL_DrawScreen(LocalClientNum_t localClientNum)
{
	if (!cls.rendererStarted)
		return;
	CG_DrawFullScreenUI(LOCAL_CLIENT_0);
	UI_RefreshFullscreen(LOCAL_CLIENT_0);
	if (CG_CharacterSceneActive())
		R_DrawCharacterSceneDebug();
	R_DrawBlurSceneDebug();
}

// client_mp/cl_scrn_mp.cpp:770 on the 360 (inlined into SCR_UpdateScreen in the Store build)
void SCR_UpdateFrame()
{
	R_BeginFrame();
	g_inFrontEnd = clientUIActives[0].connectionState == CA_DISCONNECTED;
	SND_InitFXSounds();
	const int refreshedUI = CL_DrawSingleFrame(LOCAL_CLIENT_0, 3);
	SCR_DrawScreenField(LOCAL_CLIENT_0, refreshedUI);
	CL_DrawScreen(LOCAL_CLIENT_0);
	ScrPlace_EndFrame();
	R_EndFrame();
	sub_14064D030();
	if (R_SkinCacheReachedThreshold())
		CG_FreeClientCorpse(LOCAL_CLIENT_0);
}

// Store 14031B6A0, client_mp/cl_scrn_mp.cpp:972 on the 360
void SCR_UpdateScreen()
{
	if (updateScreenCalled)
		return;
	const connstate_t state = clientUIActives[0].connectionState;
	int now = s_lastUpdateScreenTime;
	if (state < CA_ACTIVE)
	{
		now = Sys_Milliseconds();
		if (now - s_lastUpdateScreenTime < (state < CA_LOADING ? 16 : 33))
			return;
	}
	s_lastUpdateScreenTime = now;
	if (scr_initialized && !Com_ErrorEntered())
	{
		updateScreenCalled = true;
		SCR_UpdateFrame();
		updateScreenCalled = false;
	}
}
