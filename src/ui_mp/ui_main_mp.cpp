// ui_mp/ui_main_mp.cpp (Store build): drawing the menus once a frame.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses; names, prototypes and the
// split into functions are the 360 client's (x360_mp_0909, PDB).

#include "client/client.h"
#include "client/screen_placement.h"
#include "gfx_d3d/r_font.h"
#include "qcommon/dvar.h"

struct menuDef_t;
struct Material;
struct lua_State;

struct UiContext  // 360 names; the fields after menuCount left out
{
	int localClientNum;
	float bias;
	int realTime;
	int frameTime;
	float cursorPos[2];
	int cursorUpdateTime;
	int isCursorVisible;
	unsigned char unknown20[0x38 - 0x20];
	menuDef_t *menus[640];
	int menuCount;
};
static_assert(__builtin_offsetof(UiContext, cursorPos) == 0x10, "UiContext (Store)");
static_assert(__builtin_offsetof(UiContext, isCursorVisible) == 0x1C, "UiContext (Store)");
static_assert(__builtin_offsetof(UiContext, menuCount) == 0x1438, "UiContext (Store)");

extern UiContext unk_149A9A380;       // the client's UiContext, in its uiInfo_s
extern int unk_149A9E878;             // the menu UI_SetActiveMenu last set (name unknown)
extern bool unk_149A9A375[1];         // per local client: a controller was taken out, and the menu about it is due (name unknown)
extern lua_State *unk_143AF5CF0;      // LUI's Lua state
extern const float unk_1408728E0[4];  // light grey
extern const dvar_t *ui_buildLocation;
extern const dvar_t *ui_buildSize;
extern const dvar_t *ui_smallFont;
extern const dvar_t *ui_bigFont;
extern const dvar_t *ui_extraBigFont;
extern Font_s *unk_1499EF790;         // fonts/bigfont (the fonts and the cursor: names unknown)
extern Font_s *unk_1499EF798;         // fonts/smallfont
extern Font_s *unk_1499EF7B0;         // fonts/normalfont
extern Font_s *unk_1499EF7B8;         // fonts/extrabigfont
extern Material *unk_1499EF758;       // ui_cursor

bool sub_140345280(LocalClientNum_t localClientNum);  // a controller was taken out (client/splitscreen.cpp; name unknown)
int LUI_IsMenuOpenAndVisible(LocalClientNum_t localClientNum, const char *menuName);
bool LUI_CoD_IsLUIKeyCatcherActive(LocalClientNum_t localClientNum);
void LUI_OpenModalPopup(int controllerIndex, const char *menuName, lua_State *luaVM);
menuDef_t *Menus_FindByName(const UiContext *dc, const char *p);
int Menus_MenuIsInStack(UiContext *dc, menuDef_t *menu);
int Menus_OpenByName(UiContext *dc, const char *p);
bool Menu_IsVisible(UiContext *dc, menuDef_t *menu);
int Menu_Count(UiContext *dc);
menuDef_t *Menu_GetFocused(UiContext *dc);
void Menu_PaintViewport(UiContext *dc);
bool CL_AllLocalClientsDisconnected();
void Key_AddCatcher(LocalClientNum_t localClientNum, int orMask);
const char *UI_FormattedBuildNumber();
float ScrPlace_HiResGetScaleY();
void UI_DrawText(const ScreenPlacement *scrPlace, const char *text, int maxChars, Font_s *font, float x, float y, int horzAlign,
                 int vertAlign, float scale, const float *const color, int style);
void UI_DrawHandlePic(const ScreenPlacement *scrPlace, float x, float y, float w, float h, int horzAlign, int vertAlign,
                      const float *const color, Material *material);

// ui_mp/ui_main_mp.cpp:1160 on the 360 (inlined into UI_RefreshViewport in the Store build): the build's number over the main
// menu, at ui_buildLocation from the right edge.
void UI_DrawBuildNumber(LocalClientNum_t localClientNum)
{
	const float scale = ui_buildSize->current.value;
	const float y = ui_buildLocation->current.vector[1];
	const float x = ui_buildLocation->current.vector[0];
	// (UI_GetFontHandle, with the font's number 0)
	const ScreenPlacement *scrPlace = ScrPlace_GetActivePlacement(localClientNum);
	const float realScale = ScrPlace_HiResGetScaleY() * scale * scrPlace->scaleVirtualToReal[1];
	Font_s *font;
	if (ui_smallFont->current.value >= realScale)
		font = unk_1499EF798;
	else if (realScale >= ui_extraBigFont->current.value)
		font = unk_1499EF7B8;
	else if (realScale >= ui_bigFont->current.value)
		font = unk_1499EF790;
	else
		font = unk_1499EF7B0;
	const char *text = UI_FormattedBuildNumber();
	UI_DrawText(ScrPlace_GetActivePlacement(localClientNum), text, 64, font, x, y, 3, 0, scale, unk_1408728E0, 0);
}

// Store 14050B110, ui_mp/ui_main_mp.cpp:1171 on the 360
void UI_RefreshViewport(LocalClientNum_t localClientNum)
{
	static const char popup[] = "controllerremoved_popmenu";

	if (sub_140345280(localClientNum) && unk_149A9A375[localClientNum] && !LUI_IsMenuOpenAndVisible(localClientNum, popup))
	{
		menuDef_t *menu = Menus_FindByName(&unk_149A9A380, popup);
		if (!menu || !Menus_MenuIsInStack(&unk_149A9A380, menu) || !Menu_IsVisible(&unk_149A9A380, menu))
		{
			unk_149A9A375[localClientNum] = true;
			// opened for LUI, whoever has the keys; they are given back
			const bool hadLui = Key_IsCatcherActive(localClientNum, KEYCATCH_UNKNOWN_40);
			const bool hadUi = Key_IsCatcherActive(localClientNum, KEYCATCH_UI);
			Key_AddCatcher(localClientNum, KEYCATCH_UNKNOWN_40);
			const int controllerIndex = CL_ControllerIndexFromClientNum(localClientNum);
			if (LUI_CoD_IsLUIKeyCatcherActive(localClientNum))
				LUI_OpenModalPopup(controllerIndex, popup, unk_143AF5CF0);
			else
				Menus_OpenByName(&unk_149A9A380, popup);
			if (hadLui)
				Key_AddCatcher(localClientNum, KEYCATCH_UNKNOWN_40);
			else
				Key_RemoveCatcher(localClientNum, ~KEYCATCH_UNKNOWN_40);
			if (hadUi)
				Key_AddCatcher(localClientNum, KEYCATCH_UI);
			else
				Key_RemoveCatcher(localClientNum, ~KEYCATCH_UI);
		}
	}

	if (Menu_Count(&unk_149A9A380) > 0)
	{
		Menu_PaintViewport(&unk_149A9A380);
		if (CL_AllLocalClientsDisconnected() && clientUIActives[0].connectionState == CA_DISCONNECTED)
			UI_DrawBuildNumber(localClientNum);
		if (unk_149A9A380.isCursorVisible && !Dvar_GetBool("cl_bypassMouseInput") && unk_149A9E878 != UIMENU_SCOREBOARD
		    && Key_IsCatcherActive(localClientNum, KEYCATCH_UI))
		{
			const ScreenPlacement *scrPlace = ScrPlace_GetActivePlacement(localClientNum);
			const float h = scrPlace->scaleVirtualToReal[1] * 32.0f / scrPlace->scaleVirtualToFull[1];
			const float w = scrPlace->scaleVirtualToReal[0] * 32.0f / scrPlace->scaleVirtualToFull[0];
			UI_DrawHandlePic(scrPlace, unk_149A9A380.cursorPos[0] - w * 0.5f, unk_149A9A380.cursorPos[1] - h * 0.5f, w, h, 4, 4,
			                 nullptr, unk_1499EF758);
		}
	}
	if (!Menu_GetFocused(&unk_149A9A380) && Key_IsCatcherActive(localClientNum, KEYCATCH_UI))
		Key_RemoveCatcher(localClientNum, ~KEYCATCH_UI);
}
