// The HUD's pictures drawn from shapes (P0122): art/hud/*.svg, packed by tools/art/pack.py into
// enhanced/gfx_d3d/hud_art_data.cpp and drawn by enhanced/gfx_d3d/vector_art.cpp.
#pragma once

struct ArtStop { float at, r, g, b, a; };
struct ArtPaint  // the colour at (x, y): that of its stops at u = a x + c y + e (straight), or at |(u, b x + d y + f)|
{
	int round, firstStop, stopCount;
	float a, b, c, d, e, f;
};
struct ArtShape  // drawn over the ones before it
{
	int firstLine, lineCount;
	int paint, masks[3];  // indices; -1: no mask. A mask's alpha multiplies the shape's.
	float blur;           // the standard deviation
};
struct ArtPicture
{
	const char *name;     // the game's image
	int width, height;    // its size there, and the shapes' units
	int firstShape, shapeCount;
};
extern const ArtPicture g_artPictures[];
extern const int g_artPictureCount;
extern const ArtShape g_artShapes[];
extern const ArtPaint g_artPaints[];
extern const ArtStop g_artStops[];
extern const float g_artLines[];

const ArtPicture *FindArt(const char *imageName);

// The picture `scale` times its size as RGBA bytes, rows top down; `out` holds 4 * width * height * scale * scale.
// Where nothing is drawn the colour is the first shape's, so a filter at an edge doesn't darken it. False without memory.
bool DrawArt(const ArtPicture *art, int scale, unsigned char *out);
