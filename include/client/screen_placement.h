// client/screen_placement.cpp: where the 2D things that use the 640x480 virtual screen land in the window.
#pragma once

#include "client/client.h"

// A placement's scales, position and the edges things are aligned to (the offsets are the Store
// build's; the members' names are the older games').
struct ScreenPlacement  // 0x70
{
	float scaleVirtualToReal[2];
	float scaleVirtualToFull[2];
	float scaleRealToVirtual[2];
	float realViewportPosition[2];
	float realViewportSize[2];
	float virtualViewableMin[2];
	float virtualViewableMax[2];
	float realViewableMin[2];
	float realViewableMax[2];
	float virtualAdjustableMin[2];
	float virtualAdjustableMax[2];
	float realAdjustableMin[2];
	float realAdjustableMax[2];
	float subScreenLeft;
};
static_assert(__builtin_offsetof(ScreenPlacement, realViewableMin) == 0x38, "ScreenPlacement");
static_assert(__builtin_offsetof(ScreenPlacement, realAdjustableMin) == 0x58, "ScreenPlacement");
static_assert(__builtin_offsetof(ScreenPlacement, subScreenLeft) == 0x68, "ScreenPlacement");

const ScreenPlacement *ScrPlace_GetFullPlacement();
const ScreenPlacement *ScrPlace_GetActivePlacement(LocalClientNum_t localClientNum);
float ScrPlace_ApplyX(const ScreenPlacement *scrPlace, float x, int horzAlign);
float ScrPlace_ApplyY(const ScreenPlacement *scrPlace, float y, int vertAlign);
void ScrPlace_ApplyRect(const ScreenPlacement *scrPlace, float *x, float *y, float *w, float *h, int horzAlign, int vertAlign);
