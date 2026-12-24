// enhanced/gfx_d3d/font_outlines.cpp: the game's letters drawn again at another size (P0120).
#pragma once

struct Font_s;

const int MAX_ATLAS_FONTS = 32, MAX_FONT_FILES = 16;

struct FontFile  // a typeface's own file (TrueType), whole in memory
{
	const unsigned char *bytes;
	unsigned size;
};

// Runs job(data, 0 .. count - 1), in any order and on any threads, and returns when all are done.
typedef void (*FontParallelFor)(void (*job)(void *data, int index), void *data, int count);

// Draws every glyph of `fonts` (all in the one-channel texture `pixels`, width x height) into `out`, outWidth x
// outHeight, at the same texture coordinates. The rest of the texture is copied as it is. False without memory or fonts.
// A file is used for the fonts whose letters it has.
bool DrawFontAtlas(const unsigned char *pixels, int width, int height, const Font_s *const *fonts, int fontCount,
                   unsigned char *out, int outWidth, int outHeight, FontParallelFor parallelFor,
                   const FontFile *files, int fileCount);
