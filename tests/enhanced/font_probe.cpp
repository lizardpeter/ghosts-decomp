// The font code of the enhanced build as a library of the machine the tests run on (tests/enhanced/test_font_texture.py).
#include "enhanced/block_texture.h"
#include "enhanced/font_outlines.h"
#include "gfx_d3d/r_font.h"

static void OneByOne(void (*job)(void *, int), void *data, int count)
{
	for (int i = 0; i < count; ++i)
		job(data, i);
}

extern "C" int Draw(const unsigned char *pixels, int w, int h, const Font_s *const *fonts, int fontCount, unsigned char *out,
                    int outW, int outH, const unsigned char *file, unsigned fileSize)
{
	const FontFile f = {file, fileSize};
	return DrawFontAtlas(pixels, w, h, fonts, fontCount, out, outW, outH, OneByOne, &f, file ? 1 : 0);
}
extern "C" void Decode(const unsigned char *blocks, int w, int h, unsigned char *out) { DecodeBC3(blocks, w, h, out); }
extern "C" void Encode(const unsigned char *alpha, const unsigned char (*colours)[3], unsigned char *block) { EncodeBC3(alpha, colours, block); }
