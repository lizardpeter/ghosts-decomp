// The menus' and the HUD's plain pictures drawn from shapes for the screen's size (P0122, B0183): art/hud/*.svg, packed by
// tools/art/pack.py. The game's are 8 to 256 texels, made for about 1080 lines, and were stretched. The texture coordinates and
// the size the game knows the picture by stay, so nothing that places it changes.
#include "enhanced/hud_art.h"
#include "enhanced/texture_levels.h"
#include "enhanced/vector_art.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_init.h"

#include <stdlib.h>

namespace {
const int MAX_LEVELS = 16, MADE_FOR = 1080, LEAST_SCALE = 2, MOST_SCALE = 8, MOST_SIDE = 2048;
}

bool R_MakeHudArt(GfxImage *image)
{
	if (image->mapType != MAPTYPE_2D)
		return false;
	const ArtPicture *const art = FindArt(image->name);
	if (!art || art->width != image->width || art->height != image->height)
		return false;
	const int w = art->width, h = art->height;
	// twice the screen's size, whose own is then the second level; the video settings aren't known yet when the first zones load
	const int lines = vidConfig.displayHeight ? (int)vidConfig.displayHeight : 2 * MADE_FOR;
	int scale = (2 * lines + MADE_FOR - 1) / MADE_FOR;
	scale = scale < LEAST_SCALE ? LEAST_SCALE : scale > MOST_SCALE ? MOST_SCALE : scale;
	while (scale > 1 && (w > h ? w : h) * scale > MOST_SIDE)
		--scale;
	const __SIZE_TYPE__ texels = (__SIZE_TYPE__)(w * scale) * (__SIZE_TYPE__)(h * scale);
	unsigned char *const pixels = (unsigned char *)malloc(4 * (2 * texels + MAX_LEVELS));
	if (!pixels)
		return false;
	const bool made = DrawArt(art, scale, pixels);
	if (made)
	{
		D3D11_SUBRESOURCE_DATA data[MAX_LEVELS];
		unsigned char *level = pixels;
		int wide = w * scale, high = h * scale, levels = 0;
		for (;;)
		{
			data[levels].pSysMem = level;
			data[levels].SysMemPitch = (unsigned)wide * 4;
			data[levels++].SysMemSlicePitch = (unsigned)(wide * high) * 4;
			if (wide == 1 && high == 1)
				break;
			unsigned char *const next = level + 4 * (__SIZE_TYPE__)wide * (__SIZE_TYPE__)high;
			HalveColours(level, wide, high, next);
			level = next;
			wide = wide > 1 ? wide / 2 : 1;
			high = high > 1 ? high / 2 : 1;
		}
		Image_Create2DTexture_PC(image, (unsigned short)(w * scale), (unsigned short)(h * scale), levels, 0, DXGI_FORMAT_R8G8B8A8_UNORM, data);
		image->width = (unsigned short)w;
		image->height = (unsigned short)h;
	}
	free(pixels);
	return made;
}
