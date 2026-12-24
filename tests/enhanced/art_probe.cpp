// The picture code of the enhanced build as a library of the machine the tests run on (tests/enhanced/test_vector_art.py), with room
// for any packed picture in place of hud_art_data.cpp.
#include "enhanced/block_texture.h"
#include "enhanced/vector_art.h"

#include <cstring>

ArtPicture picturesRoom[1024] __asm__("g_artPictures");
extern const int g_artPictureCount = 0;
ArtShape shapesRoom[16384] __asm__("g_artShapes");
ArtPaint paintsRoom[8192] __asm__("g_artPaints");
ArtStop stopsRoom[16384] __asm__("g_artStops");
float linesRoom[4 * 262144] __asm__("g_artLines");

extern "C" void Set(const void *shapes, int shapeBytes, const void *paints, int paintBytes, const void *stops, int stopBytes,
                    const void *lines, int lineBytes)
{
	std::memcpy(shapesRoom, shapes, shapeBytes);
	std::memcpy(paintsRoom, paints, paintBytes);
	std::memcpy(stopsRoom, stops, stopBytes);
	std::memcpy(linesRoom, lines, lineBytes);
}

extern "C" int Draw(int width, int height, int firstShape, int shapeCount, int scale, unsigned char *out)
{
	const ArtPicture art = {"", width, height, firstShape, shapeCount};
	return DrawArt(&art, scale, out);
}
