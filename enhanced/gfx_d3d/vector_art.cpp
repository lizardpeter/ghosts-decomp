// Draws the HUD's pictures from their shapes at any size (P0122). Each shape's coverage (coverage.cpp), softened if it
// is a glow, is painted with its colour over the shapes before it.
#include "enhanced/coverage.h"
#include "enhanced/vector_art.h"

#include <stdlib.h>
#include <string.h>

namespace {
inline float Clamp(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

void PaintAt(const ArtPaint &p, float x, float y, float *rgba)
{
	const float u = p.a * x + p.c * y + p.e, v = p.b * x + p.d * y + p.f;
	const float at = p.round ? __builtin_sqrtf(u * u + v * v) : u;
	const ArtStop *const s = g_artStops + p.firstStop;
	int i = 0;
	while (i < p.stopCount && s[i].at <= at)
		++i;
	const ArtStop &low = s[i ? i - 1 : 0], &high = s[i < p.stopCount ? i : p.stopCount - 1];
	const float f = high.at > low.at ? Clamp((at - low.at) / (high.at - low.at)) : 0.0f;
	const float *const l = &low.r, *const h = &high.r;
	for (int k = 0; k < 4; ++k)
		rgba[k] = l[k] + (h[k] - l[k]) * f;
}

// One pass of a box `radius` (whole and part) to each side, along lines of n values `step` apart
void BoxPass(float *values, int n, int step, float radius, float *line)
{
	const int whole = (int)radius;
	const float part = radius - (float)whole, per = 1.0f / (2.0f * radius + 1.0f);
	for (int i = 0; i < n; ++i)
		line[i] = values[i * step];
	const auto at = [&](int i) { return i < 0 || i >= n ? 0.0f : line[i]; };
	float sum = 0.0f;
	for (int i = -whole; i <= whole; ++i)
		sum += at(i);
	for (int i = 0; i < n; ++i)
	{
		values[i * step] = (sum + part * (at(i - whole - 1) + at(i + whole + 1))) * per;
		sum += at(i + whole + 1) - at(i - whole);
	}
}

// Three boxes: a bell curve of standard deviation `sigma`, near enough
void Blur(float *cover, int w, int h, int stride, float sigma, float *line)
{
	const float radius = 0.5f * (__builtin_sqrtf(4.0f * sigma * sigma + 1.0f) - 1.0f);
	for (int pass = 0; pass < 3; ++pass)
	{
		for (int y = 0; y < h; ++y)
			BoxPass(cover + y * stride, w, 1, radius, line);
		for (int x = 0; x < w; ++x)
			BoxPass(cover + x, h, stride, radius, line);
	}
}
}

const ArtPicture *FindArt(const char *imageName)
{
	for (int i = 0; imageName && i < g_artPictureCount; ++i)
		if (!strcmp(g_artPictures[i].name, imageName))
			return &g_artPictures[i];
	return nullptr;
}

bool DrawArt(const ArtPicture *art, int scale, unsigned char *out)
{
	float widest = 0.0f;
	for (int i = 0; i < art->shapeCount; ++i)
		if (g_artShapes[art->firstShape + i].blur > widest)
			widest = g_artShapes[art->firstShape + i].blur;
	// a glow also comes from what is past the edge
	const int most = (int)(3.0f * widest * (float)scale) + 1;
	const int w = art->width * scale, h = art->height * scale;
	const int fullWide = w + 2 * most, fullHigh = h + 2 * most;
	const __SIZE_TYPE__ covers = (__SIZE_TYPE__)(fullWide + 2) * (__SIZE_TYPE__)fullHigh, texels = (__SIZE_TYPE__)w * (__SIZE_TYPE__)h;
	float *const work = (float *)malloc(sizeof(float) * (covers + 4 * texels + (__SIZE_TYPE__)(fullWide + fullHigh)));
	if (!work)
		return false;
	float *const cover = work, *const picture = cover + covers, *const line = picture + 4 * texels;
	memset(picture, 0, sizeof(float) * 4 * texels);
	for (int i = 0; i < art->shapeCount; ++i)
	{
		const ArtShape &shape = g_artShapes[art->firstShape + i];
		const int edge = shape.blur > 0.0f ? most : 0, wide = w + 2 * edge, high = h + 2 * edge, stride = wide + 2;
		const CoverMove move = {(float)scale, 0.0f, (float)edge, (float)scale, (float)edge};
		CoverLines(g_artLines + 4 * shape.firstLine, shape.lineCount, move, wide, high, cover);
		if (shape.blur > 0.0f)
			Blur(cover, wide, high, stride, shape.blur * (float)scale, line);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const float px = ((float)x + 0.5f) / (float)scale, py = ((float)y + 0.5f) / (float)scale;
				float *const to = picture + 4 * (y * w + x);
				float amount = cover[(y + edge) * stride + x + edge], rgba[4], mask[4];
				if (amount <= 0.0f && (i || to[3] > 0.0f))
					continue;
				PaintAt(g_artPaints[shape.paint], px, py, rgba);
				if (!i)  // what stays empty has the first shape's colour
					memcpy(to, rgba, 3 * sizeof(float));
				for (int k = 0; k < 3 && shape.masks[k] >= 0; ++k)
				{
					PaintAt(g_artPaints[shape.masks[k]], px, py, mask);
					amount *= mask[3];
				}
				amount *= rgba[3];
				const float all = amount + to[3] * (1.0f - amount);
				if (all <= 0.0f)
					continue;
				for (int k = 0; k < 3; ++k)
					to[k] = (rgba[k] * amount + to[k] * to[3] * (1.0f - amount)) / all;
				to[3] = all;
			}
	}
	for (__SIZE_TYPE__ i = 0; i < 4 * texels; ++i)
		out[i] = (unsigned char)(Clamp(picture[i]) * 255.0f + 0.5f);
	free(work);
	return true;
}
