// client/screen_placement.cpp: the 640x480 virtual screen's place in the window.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses; names, prototypes and order
// are the 360 client's (x360_mp_0909, PDB). The Store build has no splitscreen: what scales for it on the 360 is gone, and
// ScrPlace_ApplyRect is a jump to ScrPlace_ApplyRectWithoutSplitScreenScaling.

#include "client/screen_placement.h"

#include "iw6_static.h"
#define IW6_SOURCE "client/screen_placement.cpp"

IW6_STATIC ScreenPlacement scrPlaceFull IW6_AT("", "scrPlaceFull");

// A screenshot made in tiles (GfxGlobals, after isRenderingTiledScreenshot)
extern int unk_14A37D568;       // on while the tiles are drawn
extern float unk_14A37D56C[2];  // how much larger the whole picture is than the window
extern float unk_14A37D574[2];  // the tile being drawn

// What aligns a thing: an edge of the viewable area, of the whole viewport or of the adjustable safe area, or how it scales.
// Store 140344570, client/screen_placement.cpp:369 on the 360
float ScrPlace_ApplyX(const ScreenPlacement *scrPlace, float x, int horzAlign)
{
	switch (horzAlign)
	{
	case 1:
		x = x * scrPlace->scaleVirtualToReal[0] + scrPlace->realViewableMin[0];
		break;
	case 2:
		x = x * scrPlace->scaleVirtualToReal[0] + scrPlace->realViewportSize[0] * 0.5f;
		break;
	case 3:
		x = x * scrPlace->scaleVirtualToReal[0] + scrPlace->realViewableMax[0];
		break;
	case 4:
		x = x * scrPlace->scaleVirtualToFull[0];
		break;
	case 5:
		break;
	case 6:
		x = x * scrPlace->scaleRealToVirtual[0];
		break;
	case 7:
		x = (scrPlace->realViewableMax[0] + scrPlace->realViewableMin[0]) * 0.5f + x * scrPlace->scaleVirtualToReal[0];
		break;
	case 8:
		x = x * scrPlace->scaleVirtualToReal[0] + scrPlace->realAdjustableMin[0];
		break;
	case 9:
		x = (scrPlace->realAdjustableMax[0] + scrPlace->realAdjustableMin[0]) * 0.5f + x * scrPlace->scaleVirtualToReal[0];
		break;
	case 10:
		x = x * scrPlace->scaleVirtualToReal[0] + scrPlace->realAdjustableMax[0];
		break;
	case 12:
		x = x * scrPlace->scaleVirtualToReal[0];
		break;
	default:
		x = x * scrPlace->scaleVirtualToReal[0] + scrPlace->subScreenLeft;
		break;
	}
	if (unk_14A37D568)
		x = x * unk_14A37D56C[0] - (float)cls.vidConfig.displayWidth * unk_14A37D574[0] * unk_14A37D56C[0];
	return x;
}

// Store 140344690
float ScrPlace_ApplyY(const ScreenPlacement *scrPlace, float y, int vertAlign)
{
	switch (vertAlign)
	{
	case 1:
		y = y * scrPlace->scaleVirtualToReal[1] + scrPlace->realViewableMin[1];
		break;
	case 2:
		y = y * scrPlace->scaleVirtualToReal[1] + scrPlace->realViewportSize[1] * 0.5f;
		break;
	case 3:
		y = y * scrPlace->scaleVirtualToReal[1] + scrPlace->realViewableMax[1];
		break;
	case 4:
		y = y * scrPlace->scaleVirtualToFull[1];
		break;
	case 5:
		break;
	case 6:
		y = y * scrPlace->scaleRealToVirtual[1];
		break;
	case 7:
		y = (scrPlace->realViewableMax[1] + scrPlace->realViewableMin[1]) * 0.5f + y * scrPlace->scaleVirtualToReal[1];
		break;
	case 8:
		y = y * scrPlace->scaleVirtualToReal[1] + scrPlace->realAdjustableMin[1];
		break;
	case 9:
		y = (scrPlace->realAdjustableMax[1] + scrPlace->realAdjustableMin[1]) * 0.5f + y * scrPlace->scaleVirtualToReal[1];
		break;
	case 10:
		y = y * scrPlace->scaleVirtualToReal[1] + scrPlace->realAdjustableMax[1];
		break;
	default:
		y = y * scrPlace->scaleVirtualToReal[1];
		break;
	}
	if (unk_14A37D568)
		y = y * unk_14A37D56C[1] - (float)cls.vidConfig.displayHeight * unk_14A37D56C[1] * unk_14A37D574[1];
	return y;
}

// Store 140344130
void ScrPlace_ApplyRectWithoutSplitScreenScaling(const ScreenPlacement *scrPlace, float *x, float *y, float *w, float *h,
                                                 int horzAlign, int vertAlign)
{
	switch (horzAlign)
	{
	case 1:
		*x = scrPlace->scaleVirtualToReal[0] * *x + scrPlace->realViewableMin[0];
		*w = scrPlace->scaleVirtualToReal[0] * *w;
		break;
	case 2:
		*x = scrPlace->scaleVirtualToReal[0] * *x + scrPlace->realViewportSize[0] * 0.5f;
		*w = scrPlace->scaleVirtualToReal[0] * *w;
		break;
	case 3:
		*x = scrPlace->scaleVirtualToReal[0] * *x + scrPlace->realViewableMax[0];
		*w = scrPlace->scaleVirtualToReal[0] * *w;
		break;
	case 4:
		*x = *x * scrPlace->scaleVirtualToFull[0];
		*w = *w * scrPlace->scaleVirtualToFull[0];
		break;
	case 5:
		break;
	case 6:
		*x = *x * scrPlace->scaleRealToVirtual[0];
		*w = *w * scrPlace->scaleRealToVirtual[0];
		break;
	case 7:
		*x = (scrPlace->realViewableMax[0] + scrPlace->realViewableMin[0]) * 0.5f + scrPlace->scaleVirtualToReal[0] * *x;
		*w = scrPlace->scaleVirtualToReal[0] * *w;
		break;
	case 8:
		*x = scrPlace->scaleVirtualToReal[0] * *x + scrPlace->realAdjustableMin[0];
		*w = scrPlace->scaleVirtualToReal[0] * *w;
		break;
	case 9:
		*x = (scrPlace->realAdjustableMax[0] + scrPlace->realAdjustableMin[0]) * 0.5f + scrPlace->scaleVirtualToReal[0] * *x;
		*w = scrPlace->scaleVirtualToReal[0] * *w;
		break;
	case 10:
		*x = scrPlace->scaleVirtualToReal[0] * *x + scrPlace->realAdjustableMax[0];
		*w = scrPlace->scaleVirtualToReal[0] * *w;
		break;
	case 11:  // scaled about its own middle
		*x = *w * 0.5f + *x;
		*w = scrPlace->scaleVirtualToReal[0] * *w;
		*x = *x - *w * 0.5f;
		break;
	case 12:
		*x = scrPlace->scaleVirtualToReal[0] * *x;
		*w = scrPlace->scaleVirtualToReal[0] * *w;
		break;
	default:
		*x = scrPlace->scaleVirtualToReal[0] * *x + scrPlace->subScreenLeft;
		*w = scrPlace->scaleVirtualToReal[0] * *w;
		break;
	}

	switch (vertAlign)
	{
	case 1:
		*y = *y * scrPlace->scaleVirtualToReal[1] + scrPlace->realViewableMin[1];
		*h = scrPlace->scaleVirtualToReal[1] * *h;
		break;
	case 2:
		*y = *y * scrPlace->scaleVirtualToReal[1] + scrPlace->realViewportSize[1] * 0.5f;
		*h = scrPlace->scaleVirtualToReal[1] * *h;
		break;
	case 3:
		*y = *y * scrPlace->scaleVirtualToReal[1] + scrPlace->realViewableMax[1];
		*h = scrPlace->scaleVirtualToReal[1] * *h;
		break;
	case 4:
		*y = *y * scrPlace->scaleVirtualToFull[1];
		*h = scrPlace->scaleVirtualToFull[1] * *h;
		break;
	case 5:
		break;
	case 6:
		*y = *y * scrPlace->scaleRealToVirtual[1];
		*h = scrPlace->scaleRealToVirtual[1] * *h;
		break;
	case 7:
		*y = *y * scrPlace->scaleVirtualToReal[1] + (scrPlace->realViewableMax[1] + scrPlace->realViewableMin[1]) * 0.5f;
		*h = scrPlace->scaleVirtualToReal[1] * *h;
		break;
	case 8:
		*y = *y * scrPlace->scaleVirtualToReal[1] + scrPlace->realAdjustableMin[1];
		*h = scrPlace->scaleVirtualToReal[1] * *h;
		break;
	case 9:
		*y = (scrPlace->realAdjustableMax[1] + scrPlace->realAdjustableMin[1]) * 0.5f + *y * scrPlace->scaleVirtualToReal[1];
		*h = scrPlace->scaleVirtualToReal[1] * *h;
		break;
	case 10:
		*y = *y * scrPlace->scaleVirtualToReal[1] + scrPlace->realAdjustableMax[1];
		*h = scrPlace->scaleVirtualToReal[1] * *h;
		break;
	case 11:
		*y = *h * 0.5f + *y;
		*h = scrPlace->scaleVirtualToReal[1] * *h;
		*y = *y - *h * 0.5f;
		break;
	default:
		*y = *y * scrPlace->scaleVirtualToReal[1];
		*h = scrPlace->scaleVirtualToReal[1] * *h;
		break;
	}

	if (unk_14A37D568)
	{
		*x = unk_14A37D56C[0] * *x;
		*y = unk_14A37D56C[1] * *y;
		*w = unk_14A37D56C[0] * *w;
		*h = unk_14A37D56C[1] * *h;
		*x = *x - (float)cls.vidConfig.displayWidth * unk_14A37D56C[0] * unk_14A37D574[0];
		*y = *y - (float)cls.vidConfig.displayHeight * unk_14A37D56C[1] * unk_14A37D574[1];
	}
}

// Store 140344000, client/screen_placement.cpp:613 on the 360
void ScrPlace_ApplyRect(const ScreenPlacement *scrPlace, float *x, float *y, float *w, float *h, int horzAlign, int vertAlign)
{
	ScrPlace_ApplyRectWithoutSplitScreenScaling(scrPlace, x, y, w, h, horzAlign, vertAlign);
}

// Store 140344A10. The whole window.
const ScreenPlacement *ScrPlace_GetFullPlacement()
{
	return &scrPlaceFull;
}
