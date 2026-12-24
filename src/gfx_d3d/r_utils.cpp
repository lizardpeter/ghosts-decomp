// gfx_d3d/r_utils.cpp (Store build), tagged with Store addresses; the names are the 360 client's (x360_mp_0909, PDB).

#include "gfx_d3d/r_draw2d.h"

extern "C" double floor(double x);

static unsigned char ColorByte(float c)
{
	int i = (int)floor(c * 255.0f + 0.5f);
	if (i > 255)
		i = 255;
	return i > 0 ? (unsigned char)i : 0;
}

// Store 14066A490, gfx_d3d/r_utils.cpp:179 on the 360. No color is white.
void R_ConvertColorToBytes(const float *const colorFloat, unsigned char *const colorBytes)
{
	if (!colorFloat)
	{
		*(unsigned int *)colorBytes = 0xFFFFFFFF;
		return;
	}
	colorBytes[0] = ColorByte(colorFloat[0]);
	colorBytes[1] = ColorByte(colorFloat[1]);
	colorBytes[2] = ColorByte(colorFloat[2]);
	colorBytes[3] = ColorByte(colorFloat[3]);
}
