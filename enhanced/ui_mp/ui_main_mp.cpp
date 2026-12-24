// ui_mp/ui_main_mp.cpp, enhanced: the build's number isn't drawn over the main menu unless ui_drawBuildNumber is 1 (P0074).

#include "client/client.h"
#include "client/screen_placement.h"
#include "gfx_d3d/r_font.h"
#include "qcommon/dvar.h"

extern const float unk_1408728E0[4];  // light grey
extern const dvar_t *ui_buildLocation;
extern const dvar_t *ui_buildSize;
extern const dvar_t *ui_smallFont;
extern const dvar_t *ui_bigFont;
extern const dvar_t *ui_extraBigFont;
extern Font_s *unk_1499EF790;  // fonts/bigfont
extern Font_s *unk_1499EF798;  // fonts/smallfont
extern Font_s *unk_1499EF7B0;  // fonts/normalfont
extern Font_s *unk_1499EF7B8;  // fonts/extrabigfont

const char *UI_FormattedBuildNumber();
float ScrPlace_HiResGetScaleY();
void UI_DrawText(const ScreenPlacement *scrPlace, const char *text, int maxChars, Font_s *font, float x, float y, int horzAlign,
                 int vertAlign, float scale, const float *const color, int style);

static const dvar_t *ui_drawBuildNumber;

// (faithful: src/ui_mp/ui_main_mp.cpp, where the Store build has it inlined into UI_RefreshViewport, 14050B110)
void UI_DrawBuildNumber(LocalClientNum_t localClientNum)
{
	if (!ui_drawBuildNumber)
		ui_drawBuildNumber = Dvar_RegisterBool("ui_drawBuildNumber", false, DVAR_ARCHIVE, "Draw the build number over the main menu");
	if (!ui_drawBuildNumber->current.enabled)
		return;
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
