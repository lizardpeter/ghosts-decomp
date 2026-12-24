// The game's letters drawn again at another size (P0120, B0182).
//
// All the fonts are in one texture, made for a screen of about 1080 lines, and stretched to the screen's. They are one
// family of typefaces, Eurostile, in several weights and widths, at several sizes. Every font's letters are drawn from
// outlines, the best there are for it:
//
// 1. a typeface's own file (font_file.cpp, P0121), if one of the files at hand has this font's letters: which one is
//    measured, each letter put where the game's is;
//    The seven-segment digits of the HUD's digital fonts are in no such file; they are drawn here (SegmentOutline);
// 2. the outlines of a larger font of the same typeface;
// 3. outlines recovered from its own texels. Each texel holds how much of it the letter covers; the outline is the 0.5
//    level of a finer field, corrected until what it covers in each texel is what the texel says. A light smoothing
//    keeps it from following the texel grid.
//
// Each letter is placed on its own extent in the texture, so the text's layout doesn't change. A font too small for an
// outline (the console's, whose strokes are a texel) is only enlarged smoothly.
#include "enhanced/coverage.h"
#include "enhanced/font_file.h"
#include "enhanced/font_outlines.h"
#include "gfx_d3d/r_font.h"

#include <stdlib.h>
#include <string.h>

namespace {

const int FINE = 6;          // the field's samples per texel, on each axis
const int BORDER = 2;        // empty texels around a glyph
const int STEPS = 12;
const float SPECK_HEIGHT = 28.0f;  // a font this high has specks of a texel; they grow as its square
const float SMOOTHING = 0.1f;
const float SAME_FONT = 0.12f;  // how far (root mean square) a font's glyphs may be from the outlines, the middle one
const float SAME_GLYPH = 0.25f;  // and how far one glyph the font file has
const float SAME_DIGITS = 0.24f;  // a font's digits from seven-segment ones, the middle one
const int PLACE_STEPS = 3;

inline float Abs(float v) { return v < 0.0f ? -v : v; }
inline float Min(float a, float b) { return a < b ? a : b; }
inline float Max(float a, float b) { return a > b ? a : b; }
inline float Sqrt(float v) { return __builtin_sqrtf(v); }
inline int Floor(float v) { const int i = (int)v; return (float)i > v ? i - 1 : i; }

struct Outline  // one glyph's: lines from the font file, or its coverage at FINE times its size
{
	float *lines;        // x0 y0 x1 y1 each, in the file's units with y 0 the baseline; null: `cover`
	int lineCount;
	float *cover;        // wide x high, without the border
	int wide, high;
	float left, right, top, bottom;  // the extent
};

// Catmull-Rom weights at f past the second of four samples
void CubicWeights(float f, float *w)
{
	w[0] = ((-0.5f * f + 1.0f) * f - 0.5f) * f;
	w[1] = (1.5f * f - 2.5f) * f * f + 1.0f;
	w[2] = ((-1.5f * f + 2.0f) * f + 0.5f) * f;
	w[3] = (0.5f * f - 0.5f) * f * f;
}

// Adds scale * `in` (w x h) enlarged FINE times to `out`; `row` holds w * FINE floats * h
void AddEnlarged(const float *in, int w, int h, float scale, float *out, float *across)
{
	const int wide = w * FINE;
	float weight[FINE][4];
	int start[FINE];
	for (int i = 0; i < FINE; ++i)
	{
		const float s = ((float)i + 0.5f) / (float)FINE - 0.5f;
		start[i] = Floor(s) - 1;
		CubicWeights(s - (float)Floor(s), weight[i]);
	}
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
			for (int i = 0; i < FINE; ++i)
			{
				float v = 0.0f;
				for (int k = 0; k < 4; ++k)
				{
					const int at = x + start[i] + k;
					if (at >= 0 && at < w)
						v += weight[i][k] * in[y * w + at];
				}
				across[y * wide + x * FINE + i] = v * scale;
			}
	for (int y = 0; y < h; ++y)
		for (int j = 0; j < FINE; ++j)
			for (int k = 0; k < 4; ++k)
			{
				const int at = y + start[j] + k;
				if (at < 0 || at >= h)
					continue;
				const float f = weight[j][k];
				const float *from = across + at * wide;
				float *to = out + (y * FINE + j) * wide;
				for (int x = 0; x < wide; ++x)
					to[x] += f * from[x];
			}
}

// How much of each fine sample is inside the field's 0.5 level, from its distance to it along the slope
void Coverage(const float *field, int wide, int high, float *cover)
{
	memset(cover, 0, sizeof(float) * (__SIZE_TYPE__)(wide * high));
	for (int y = 1; y < high - 1; ++y)
	{
		const float *f = field + y * wide;
		float *c = cover + y * wide;
		for (int x = 1; x < wide - 1; ++x)
		{
			const float dx = (f[x + 1] - f[x - 1]) * 0.5f, dy = (f[x + wide] - f[x - wide]) * 0.5f;
			const float slope = Sqrt(dx * dx + dy * dy);
			c[x] = Min(1.0f, Max(0.0f, (f[x] - 0.5f) / Max(slope, 1e-3f) + 0.5f));
		}
	}
}

void Smooth(float *field, int wide, int high, float *spare)
{
	const float side = SMOOTHING, middle = 1.0f - 2.0f * SMOOTHING;
	memcpy(spare, field, sizeof(float) * (__SIZE_TYPE__)(wide * high));
	for (int y = 0; y < high; ++y)
		for (int x = 1; x < wide - 1; ++x)
			spare[y * wide + x] = middle * field[y * wide + x] + side * (field[y * wide + x - 1] + field[y * wide + x + 1]);
	for (int y = 1; y < high - 1; ++y)
		for (int x = 0; x < wide; ++x)
			field[y * wide + x] = middle * spare[y * wide + x] + side * (spare[(y - 1) * wide + x] + spare[(y + 1) * wide + x]);
}

// Where two strokes meet in a gap narrower than a texel, the outline breaks up into specks. Each patch of ink or of
// background under `least` samples takes the colour around it. `patch` and `stack` hold an int per sample.
void RemoveSpecks(float *cover, int wide, int high, int least, int *patch, int *stack)
{
	const int count = wide * high;
	for (int i = 0; i < count; ++i)
		patch[i] = 0;
	for (int first = 0; first < count; ++first)
	{
		if (patch[first])
			continue;
		const bool ink = cover[first] >= 0.5f;
		int size = 0, done = 0;
		stack[size++] = first;
		patch[first] = 1;
		while (done < size)
		{
			const int at = stack[done++], x = at % wide, y = at / wide;
			const int next[4] = {x > 0 ? at - 1 : -1, x < wide - 1 ? at + 1 : -1, y > 0 ? at - wide : -1,
			                     y < high - 1 ? at + wide : -1};
			for (int k = 0; k < 4; ++k)
				if (next[k] >= 0 && !patch[next[k]] && (cover[next[k]] >= 0.5f) == ink)
				{
					patch[next[k]] = 1;
					stack[size++] = next[k];
				}
		}
		if (size >= least)
			continue;
		for (int k = 0; k < size; ++k)
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int x = stack[k] % wide + dx, y = stack[k] / wide + dy;
					if (x >= 0 && x < wide && y >= 0 && y < high)
						cover[y * wide + x] = ink ? 0.0f : 1.0f;
				}
	}
}

struct Rect { int x, y, w, h; };

int Round(float v) { return Floor(v + 0.5f); }

Rect GlyphRect(const Glyph *glyph, int width, int height)
{
	Rect r = {Round(glyph->s0 * (float)width), Round(glyph->t0 * (float)height), 0, 0};
	r.w = Round(glyph->s1 * (float)width) - r.x;
	r.h = Round(glyph->t1 * (float)height) - r.y;
	if (glyph->pixelWidth == 0 || glyph->pixelHeight == 0 || r.w <= 0 || r.h <= 0 || r.x < 0 || r.y < 0 ||
	    r.x + r.w > width || r.y + r.h > height)
		r.w = r.h = 0;
	return r;
}

// Where the covered part begins and ends
void Extent(Outline *o)
{
	float left = 1e9f, right = -1e9f, top = 1e9f, bottom = -1e9f;
	for (int y = 0; y < o->high; ++y)
	{
		const float *row = o->cover + y * o->wide;
		int a = 0, b = o->wide - 1;
		while (a < o->wide && row[a] < 0.5f)
			++a;
		if (a == o->wide)
			continue;
		while (row[b] < 0.5f)
			--b;
		left = Min(left, (float)a);
		right = Max(right, (float)(b + 1));
		top = Min(top, (float)y);
		bottom = Max(bottom, (float)(y + 1));
	}
	o->left = left;
	o->right = right;
	o->top = top;
	o->bottom = bottom;
}

bool Trace(const unsigned char *pixels, int width, const Rect &r, int fontHeight, Outline *o)
{
	const int w = r.w + 2 * BORDER, h = r.h + 2 * BORDER, wide = w * FINE, high = h * FINE;
	const __SIZE_TYPE__ coarse = (__SIZE_TYPE__)(w * h), fine = (__SIZE_TYPE__)(wide * high);
	o->wide = r.w * FINE;
	o->high = r.h * FINE;
	o->cover = (float *)malloc(sizeof(float) * (__SIZE_TYPE__)(o->wide * o->high));
	float *work = (float *)malloc(sizeof(float) * (2 * coarse + 3 * fine));
	if (!o->cover || !work)
	{
		free(o->cover);
		free(work);
		o->cover = nullptr;
		return false;
	}
	float *want = work, *miss = want + coarse, *field = miss + coarse, *cover = field + fine, *spare = cover + fine;
	memset(want, 0, sizeof(float) * coarse);
	memset(field, 0, sizeof(float) * fine);
	for (int y = 0; y < r.h; ++y)
		for (int x = 0; x < r.w; ++x)
			want[(y + BORDER) * w + x + BORDER] = (float)pixels[(r.y + y) * width + r.x + x] * (1.0f / 255.0f);
	AddEnlarged(want, w, h, 1.0f, field, spare);
	for (int step = 0; step < STEPS; ++step)
	{
		Coverage(field, wide, high, cover);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				float sum = 0.0f;
				for (int j = 0; j < FINE; ++j)
				{
					const float *row = cover + (y * FINE + j) * wide + x * FINE;
					for (int i = 0; i < FINE; ++i)
						sum += row[i];
				}
				miss[y * w + x] = want[y * w + x] - sum * (1.0f / (float)(FINE * FINE));
			}
		AddEnlarged(miss, w, h, 1.0f, field, spare);
		Smooth(field, wide, high, spare);
	}
	Coverage(field, wide, high, cover);
	static_assert(sizeof(int) == sizeof(float), "the field's and the spare samples hold the patches");
	const float speck = (float)(fontHeight * FINE) / SPECK_HEIGHT;
	RemoveSpecks(cover, wide, high, (int)(speck * speck), (int *)field, (int *)spare);
	for (int y = 0; y < o->high; ++y)
		memcpy(o->cover + y * o->wide, cover + (y + BORDER * FINE) * wide + BORDER * FINE, sizeof(float) * (__SIZE_TYPE__)o->wide);
	free(work);
	Extent(o);
	return o->right > o->left;
}

// The glyph's own texels, enlarged smoothly
bool Enlarge(const unsigned char *pixels, int width, const Rect &r, Outline *o)
{
	o->wide = r.w * FINE;
	o->high = r.h * FINE;
	const __SIZE_TYPE__ coarse = (__SIZE_TYPE__)(r.w * r.h), fine = coarse * FINE * FINE;
	o->cover = (float *)malloc(sizeof(float) * fine);
	float *work = (float *)malloc(sizeof(float) * (coarse + fine));
	if (o->cover && work)
	{
		for (int y = 0; y < r.h; ++y)
			for (int x = 0; x < r.w; ++x)
				work[y * r.w + x] = (float)pixels[(r.y + y) * width + r.x + x] * (1.0f / 255.0f);
		memset(o->cover, 0, sizeof(float) * fine);
		AddEnlarged(work, r.w, r.h, 1.0f, o->cover, work + coarse);
		for (__SIZE_TYPE__ i = 0; i < fine; ++i)
			o->cover[i] = Min(1.0f, Max(0.0f, o->cover[i]));
		free(work);
		return true;
	}
	free(o->cover);
	free(work);
	o->cover = nullptr;
	return false;
}

// The outline's average coverage over a box centred on (x, y), in its own samples; the box is at most a few wide
float Sample(const Outline *o, float x, float y)
{
	x -= 0.5f;
	y -= 0.5f;
	const int ix = Floor(x), iy = Floor(y);
	const float fx = x - (float)ix, fy = y - (float)iy;
	float v[2][2];
	for (int j = 0; j < 2; ++j)
		for (int i = 0; i < 2; ++i)
		{
			const int sx = ix + i, sy = iy + j;
			v[j][i] = sx < 0 || sy < 0 || sx >= o->wide || sy >= o->high ? 0.0f : o->cover[sy * o->wide + sx];
		}
	return (v[0][0] * (1.0f - fx) + v[0][1] * fx) * (1.0f - fy) + (v[1][0] * (1.0f - fx) + v[1][1] * fx) * fy;
}

struct Placement  // outline position = scale * texel position + offset
{
	float scaleX, offsetX, scaleY, offsetY;
};

// The coverage of w x h squares by the outline's lines, a row of `cover` after another, each w + 2 long. The square
// (0, 0) begins at (x, y) and each is sizeX x sizeY, in the glyph's texels.
void DrawLines(const Outline *o, const Placement *p, float x, float y, float sizeX, float sizeY, int w, int h, float *cover)
{
	const float perX = 1.0f / (p->scaleX * sizeX), perY = 1.0f / (p->scaleY * sizeY);
	const CoverMove move = {perX, 0.0f, -p->offsetX * perX - x / sizeX, perY, -p->offsetY * perY - y / sizeY};
	CoverLines(o->lines, o->lineCount, move, w, h, cover);
}

struct Edges { float left, right, top, bottom; };

// Where a picture's covered part begins and ends, from the most covered square of each column and row
bool FindEdges(const float *cover, int stride, int w, int h, Edges *e)
{
	e->left = e->top = -1.0f;
	for (int across = 0; across < 2; ++across)
		for (int i = 0; i < (across ? h : w); ++i)
		{
			float most = 0.0f;
			for (int k = 0; k < (across ? w : h); ++k)
				most = Max(most, across ? cover[i * stride + k] : cover[k * stride + i]);
			if (most < 1.0f / 16.0f)
				continue;
			float *const first = across ? &e->top : &e->left;
			if (*first < 0.0f)
				*first = (float)(i + 1) - most;
			*(across ? &e->bottom : &e->right) = (float)i + most;
		}
	return e->left >= 0.0f && e->right - e->left >= 0.25f && e->bottom - e->top >= 0.25f;
}

// The outline's extent put on that of the glyph's own texels. A round edge seems to begin later than it
// does; a font file's outline is drawn and put where its edges seem to be where the texels' do.
bool Place(const unsigned char *pixels, int width, const Rect &r, const Outline *o, Placement *p)
{
	const int stride = r.w + 2;
	float *const cover = (float *)malloc(sizeof(float) * (__SIZE_TYPE__)(stride * r.h));
	if (!cover)
		return false;
	for (int y = 0; y < r.h; ++y)
		for (int x = 0; x < r.w; ++x)
			cover[y * stride + x] = (float)pixels[(r.y + y) * width + r.x + x] * (1.0f / 255.0f);
	Edges want, at;
	const bool found = FindEdges(cover, stride, r.w, r.h, &want);
	if (found)
	{
		at = want;
		for (int step = 0;; ++step)
		{
			p->scaleX = (o->right - o->left) / (at.right - at.left);
			p->offsetX = o->left - at.left * p->scaleX;
			p->scaleY = (o->bottom - o->top) / (at.bottom - at.top);
			p->offsetY = o->top - at.top * p->scaleY;
			Edges seen;
			if (!o->lines || step == PLACE_STEPS)
				break;
			DrawLines(o, p, 0.0f, 0.0f, 1.0f, 1.0f, r.w, r.h, cover);
			if (!FindEdges(cover, stride, r.w, r.h, &seen))
				break;
			const Edges next = {at.left + want.left - seen.left, at.right + want.right - seen.right,
			                    at.top + want.top - seen.top, at.bottom + want.bottom - seen.bottom};
			// never by more than the texel an edge is in
			if (Abs(next.left - want.left) > 1.0f || Abs(next.right - want.right) > 1.0f || Abs(next.top - want.top) > 1.0f ||
			    Abs(next.bottom - want.bottom) > 1.0f || next.right - next.left < 0.25f || next.bottom - next.top < 0.25f)
				break;
			at = next;
		}
	}
	free(cover);
	return found;
}

// The outline's coverage of one square: (x, y) its middle and size its sides, in the glyph's texels
float Draw(const Outline *o, const Placement *p, float x, float y, float sizeX, float sizeY)
{
	int across = (int)(sizeX * p->scaleX) + 1, down = (int)(sizeY * p->scaleY) + 1;
	across = across < 2 ? 2 : across > 32 ? 32 : across;
	down = down < 2 ? 2 : down > 32 ? 32 : down;
	float sum = 0.0f;
	for (int j = 0; j < down; ++j)
	{
		const float sy = (y + (((float)j + 0.5f) / (float)down - 0.5f) * sizeY) * p->scaleY + p->offsetY;
		for (int i = 0; i < across; ++i)
			sum += Sample(o, (x + (((float)i + 0.5f) / (float)across - 0.5f) * sizeX) * p->scaleX + p->offsetX, sy);
	}
	return sum / (float)(across * down);
}

// The extent of a font file's outline, as Extent's
bool LinesExtent(Outline *o)
{
	o->left = o->top = 1e9f;
	o->right = o->bottom = -1e9f;
	for (int i = 0; i < 2 * o->lineCount; ++i)
	{
		o->left = Min(o->left, o->lines[2 * i]);
		o->right = Max(o->right, o->lines[2 * i]);
		o->top = Min(o->top, o->lines[2 * i + 1]);
		o->bottom = Max(o->bottom, o->lines[2 * i + 1]);
	}
	return o->right > o->left && o->bottom > o->top;
}

float Difference(const unsigned char *pixels, int width, const Rect &r, const Outline *o, const Placement *p)
{
	float sum = 0.0f, *cover = nullptr;
	if (o->lines)
	{
		cover = (float *)malloc(sizeof(float) * (__SIZE_TYPE__)((r.w + 2) * r.h));
		if (!cover)
			return 1.0f;
		DrawLines(o, p, 0.0f, 0.0f, 1.0f, 1.0f, r.w, r.h, cover);
	}
	for (int y = 0; y < r.h; ++y)
		for (int x = 0; x < r.w; ++x)
		{
			const float d = (cover ? cover[y * (r.w + 2) + x] : Draw(o, p, (float)x + 0.5f, (float)y + 0.5f, 1.0f, 1.0f)) -
			                (float)pixels[(r.y + y) * width + r.x + x] * (1.0f / 255.0f);
			sum += d * d;
		}
	free(cover);
	return Sqrt(sum / (float)(r.w * r.h));
}

const int LEAST_TRACED = 20;  // the least size (Font_s::pixelHeight) with strokes wide enough to have an outline

struct Source  // a font and the outlines of its glyphs, null where it has none of its own
{
	const Font_s *font;
	Outline *outlines;
	int like;       // the larger font (an index) it is drawn from, or -1
	bool segments;  // its digits are seven-segment ones
};

struct Atlas
{
	const unsigned char *pixels;
	int width, height;
	unsigned char *out;
	int outWidth, outHeight;
	const FontFile *files;
	int fileCount;
	Source *sources;
	int current;       // the font at work
};

bool IsLetter(unsigned c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

void AddInOrder(float *seen, int count, float value)
{
	for (; count > 0 && seen[count - 1] > value; --count)
		seen[count] = seen[count - 1];
	seen[count] = value;
}

bool Usable(const Outline *o) { return (o->lines || o->cover) && o->right > o->left; }

// How far `o` is from a glyph with its extent put on the glyph's; 1 if it can't be
float Compare(const Atlas *a, const Rect &r, const Outline *o, Placement *p)
{
	return Usable(o) && Place(a->pixels, a->width, r, o, p) ? Difference(a->pixels, a->width, r, o, p) : 1.0f;
}

const Outline *OutlineOf(const Source *s, unsigned short letter)
{
	for (int i = 0; i < s->font->glyphCount; ++i)
		if (s->font->glyphs[i].letter == letter)
			return Usable(&s->outlines[i]) ? &s->outlines[i] : nullptr;
	return nullptr;
}

bool FileOutline(const FontFile *file, unsigned letter, Outline *o)
{
	*o = {};
	o->lines = FontFileOutline(file->bytes, file->size, letter, &o->lineCount);
	return o->lines && LinesExtent(o);
}

// A seven-segment digit, y down in a 20 x 23 cell. Each side is a column of three: the two uprights, their ends cut
// slantwise at the middle, and the arrowhead between the cuts, which every lit upright has. The bars lie between the
// columns, and where a bar ends without an upright its corner is lit alone.
bool SegmentOutline(unsigned letter, Outline *o)
{
	const float W = 20.0f, H = 23.0f, T = 4.0f, GAP = 0.75f, CUT = 0.35f, ROUND = 0.6f, MID = 0.5f * H, TIP = 2.0f;
	//                         top, middle, bottom, left up, left down, right up, right down
	static const unsigned char LIT[10] = {0x7D, 0x60, 0x37, 0x67, 0x6A, 0x4F, 0x5F, 0x61, 0x7F, 0x6F};
	*o = {};
	if (letter < '0' || letter > '9')
		return false;
	const unsigned lit = LIT[letter - '0'];
	const bool bar[3] = {(lit & 1) != 0, (lit & 2) != 0, (lit & 4) != 0};
	const bool up[2] = {(lit & 8) != 0, (lit & 0x20) != 0}, down[2] = {(lit & 0x10) != 0, (lit & 0x40) != 0};
	float *const lines = (float *)malloc(sizeof(float) * 4 * 64);
	if (!lines)
		return false;
	int count = 0;
	const auto shape = [&](const float *xy, int points, bool mirrorX, bool mirrorY) {
		for (int i = 0; i < points; ++i)
		{
			// a mirrored shape is walked backwards, so that all go the same way round
			const bool back = mirrorX != mirrorY;
			const int from = back ? points - 1 - i : i, to = back ? (2 * points - 2 - i) % points : (i + 1) % points;
			float *const l = lines + 4 * count++;
			for (int end = 0; end < 2; ++end)
			{
				const float x = xy[2 * (end ? to : from)], y = xy[2 * (end ? to : from) + 1];
				l[2 * end] = mirrorX ? W - x : x;
				l[2 * end + 1] = mirrorY ? H - y : y;
			}
		}
	};
	const float barY[3] = {0.0f, MID - 0.5f * T, H - T};
	for (int i = 0; i < 3; ++i)
		if (bar[i])
		{
			const float x0 = T + GAP, x1 = W - T - GAP, y = barY[i];
			const float box[] = {x0, y, x1, y, x1, y + T, x0, y + T};
			shape(box, 4, false, false);
		}
	const float upright[] = {ROUND, 0.0f, T, 0.0f, T, MID - TIP - CUT, 0.0f, MID - CUT, 0.0f, ROUND};
	const float corner[] = {ROUND, 0.0f, T, 0.0f, T, T, ROUND, T, 0.0f, T - ROUND, 0.0f, ROUND};
	const float head[] = {0.0f, MID, T, MID - TIP, T, MID + TIP};
	for (int side = 0; side < 2; ++side)
	{
		if (up[side])
			shape(upright, 5, side == 1, false);
		else if (bar[0])
			shape(corner, 6, side == 1, false);
		if (down[side])
			shape(upright, 5, side == 1, true);
		else if (bar[2])
			shape(corner, 6, side == 1, true);
		if (up[side] || down[side])
			shape(head, 3, side == 1, false);
	}
	o->lines = lines;
	o->lineCount = count;
	return LinesExtent(o);
}

// The middle difference of a font's letters and digits from a file's or another font's
float FontDifference(const Atlas *a, const Font_s *font, const FontFile *file, const Source *other)
{
	float seen[64];
	int count = 0;
	for (int i = 0; i < font->glyphCount && count < 64; ++i)
	{
		const Glyph *const glyph = &font->glyphs[i];
		const Rect r = GlyphRect(glyph, a->width, a->height);
		if (!IsLetter(glyph->letter) || !r.w)
			continue;
		Placement p;
		Outline own = {};
		const Outline *o = other ? OutlineOf(other, glyph->letter) : FileOutline(file, glyph->letter, &own) ? &own : nullptr;
		AddInOrder(seen, count++, o ? Compare(a, r, o, &p) : 1.0f);
		free(own.lines);
	}
	return count ? seen[count / 2] : 1.0f;
}

// Whether a font's digits are seven-segment ones, all in all
bool HasSegments(const Atlas *a, const Font_s *font)
{
	float seen[10];
	int count = 0;
	for (int i = 0; i < font->glyphCount && count < 10; ++i)
	{
		const Rect r = GlyphRect(&font->glyphs[i], a->width, a->height);
		Outline o;
		Placement p;
		if (font->glyphs[i].letter < '0' || font->glyphs[i].letter > '9' || !r.w)
			continue;
		AddInOrder(seen, count++, SegmentOutline(font->glyphs[i].letter, &o) ? Compare(a, r, &o, &p) : 1.0f);
		free(o.lines);
	}
	return count == 10 && seen[5] < SAME_DIGITS;
}

struct FileSearch
{
	const Atlas *a;
	float difference[MAX_FONT_FILES];
};

void CompareFile(void *data, int index)
{
	FileSearch *const s = (FileSearch *)data;
	s->difference[index] = FontDifference(s->a, s->a->sources[s->a->current].font, &s->a->files[index], nullptr);
}

// The current font's outlines from the file that has its letters, for the glyphs that are the same there
void ReadFiles(Atlas *a, FontParallelFor parallelFor)
{
	FileSearch search;
	search.a = a;
	parallelFor(CompareFile, &search, a->fileCount);
	int best = -1;
	for (int i = 0; i < a->fileCount; ++i)
		if (search.difference[i] < (best < 0 ? SAME_FONT : search.difference[best]))
			best = i;
	if (best < 0)
		return;
	Source *const s = &a->sources[a->current];
	for (int i = 0; i < s->font->glyphCount; ++i)
	{
		const Rect r = GlyphRect(&s->font->glyphs[i], a->width, a->height);
		Outline o;
		Placement p;
		if (r.w && FileOutline(&a->files[best], s->font->glyphs[i].letter, &o) && Compare(a, r, &o, &p) <= SAME_GLYPH)
			s->outlines[i] = o;
		else if (r.w)
			free(o.lines);
	}
}

// An outline of the glyph's own, unless the larger font has the same one
void TraceGlyph(void *data, int index)
{
	Atlas *const a = (Atlas *)data;
	Source *const s = &a->sources[a->current];
	const Glyph *const glyph = &s->font->glyphs[index];
	const Rect r = GlyphRect(glyph, a->width, a->height);
	if (!r.w || s->outlines[index].lines)
		return;
	if (s->segments && SegmentOutline(glyph->letter, &s->outlines[index]))
		return;
	if (s->like >= 0)
	{
		const Outline *const o = OutlineOf(&a->sources[s->like], glyph->letter);
		Placement p;
		if (o && Compare(a, r, o, &p) <= SAME_GLYPH)
			return;
	}
	if (s->font->pixelHeight >= LEAST_TRACED)
		Trace(a->pixels, a->width, r, s->font->pixelHeight, &s->outlines[index]);
}

void DrawGlyph(void *data, int index)
{
	const Atlas *const a = (const Atlas *)data;
	const Source *const s = &a->sources[a->current];
	const Glyph *const glyph = &s->font->glyphs[index];
	const Rect r = GlyphRect(glyph, a->width, a->height);
	if (!r.w)
		return;
	const Outline *o = &s->outlines[index];
	Placement p = {(float)FINE, 0.0f, (float)FINE, 0.0f};
	Outline own = {};
	const bool traced = o->cover && Usable(o);
	if (!Usable(o))
		o = s->like >= 0 ? OutlineOf(&a->sources[s->like], glyph->letter) : nullptr;
	if (!traced && (!o || !Place(a->pixels, a->width, r, o, &p)))
	{
		if (!Enlarge(a->pixels, a->width, r, &own))
			return;
		o = &own;
		p = {(float)FINE, 0.0f, (float)FINE, 0.0f};
	}
	const float stepX = (float)a->width / (float)a->outWidth, stepY = (float)a->height / (float)a->outHeight;
	const int x0 = Floor((float)r.x / stepX + 0.001f), x1 = -Floor(-(float)(r.x + r.w) / stepX + 0.001f);
	const int y0 = Floor((float)r.y / stepY + 0.001f), y1 = -Floor(-(float)(r.y + r.h) / stepY + 0.001f);
	const int inside0 = -Floor(-(float)r.x / stepX + 0.001f), inside1 = Floor((float)(r.x + r.w) / stepX + 0.001f);
	for (int y = -Floor(-(float)r.y / stepY + 0.001f); y < Floor((float)(r.y + r.h) / stepY + 0.001f); ++y)
		if (inside1 > inside0)
			memset(&a->out[y * a->outWidth + inside0], 0, (__SIZE_TYPE__)(inside1 - inside0));
	float *cover = nullptr;
	if (o->lines)
	{
		cover = (float *)malloc(sizeof(float) * (__SIZE_TYPE__)((x1 - x0 + 2) * (y1 - y0)));
		if (!cover)
			return;
		DrawLines(o, &p, (float)x0 * stepX - (float)r.x, (float)y0 * stepY - (float)r.y, stepX, stepY, x1 - x0, y1 - y0, cover);
	}
	for (int y = y0; y < y1 && y < a->outHeight; ++y)
		for (int x = x0; x < x1 && x < a->outWidth; ++x)
		{
			const float v = cover ? cover[(y - y0) * (x1 - x0 + 2) + x - x0] : Draw(o, &p, ((float)x + 0.5f) * stepX - (float)r.x, ((float)y + 0.5f) * stepY - (float)r.y, stepX, stepY);
			const int level = (int)(v * 255.0f + 0.5f);
			unsigned char *at = &a->out[y * a->outWidth + x];
			if (level > *at)
				*at = (unsigned char)(level > 255 ? 255 : level);
		}
	free(own.cover);
	free(cover);
}
}

bool DrawFontAtlas(const unsigned char *pixels, int width, int height, const Font_s *const *fonts, int fontCount,
                   unsigned char *out, int outWidth, int outHeight, FontParallelFor parallelFor,
                   const FontFile *files, int fileCount)
{
	if (fontCount <= 0 || fontCount > MAX_ATLAS_FONTS || fileCount > MAX_FONT_FILES)
		return false;
	Source sources[MAX_ATLAS_FONTS];
	__SIZE_TYPE__ glyphs = 0;
	for (int i = 0; i < fontCount; ++i)  // the largest first
	{
		int at = i;
		for (; at > 0 && sources[at - 1].font->pixelHeight < fonts[i]->pixelHeight; --at)
			sources[at] = sources[at - 1];
		sources[at] = {fonts[i], nullptr, -1, false};
		glyphs += (__SIZE_TYPE__)(fonts[i]->glyphCount > 0 ? fonts[i]->glyphCount : 0);
	}
	Outline *const outlines = (Outline *)malloc((glyphs + 1) * sizeof(Outline));
	if (!outlines)
		return false;
	memset(outlines, 0, glyphs * sizeof(Outline));
	Atlas a = {pixels, width, height, out, outWidth, outHeight, files, fileCount, sources, 0};
	// what no font given here uses keeps its texels
	for (int y = 0; y < outHeight; ++y)
	{
		const unsigned char *const row = pixels + (int)((long long)(2 * y + 1) * height / (2 * outHeight)) * width;
		for (int x = 0; x < outWidth; ++x)
			out[y * outWidth + x] = row[(int)((long long)(2 * x + 1) * width / (2 * outWidth))];
	}
	Outline *next = outlines;
	for (a.current = 0; a.current < fontCount; ++a.current)
	{
		Source *const s = &sources[a.current];
		s->outlines = next;
		next += s->font->glyphCount > 0 ? s->font->glyphCount : 0;
		s->segments = HasSegments(&a, s->font);
		if (fileCount)
			ReadFiles(&a, parallelFor);
		float least = SAME_FONT;
		for (int i = 0; i < a.current; ++i)
		{
			const float d = sources[i].like < 0 ? FontDifference(&a, s->font, nullptr, &sources[i]) : 1.0f;
			if (d < least)
			{
				least = d;
				s->like = i;
			}
		}
		parallelFor(TraceGlyph, &a, s->font->glyphCount);
		parallelFor(DrawGlyph, &a, s->font->glyphCount);
	}
	for (__SIZE_TYPE__ i = 0; i < glyphs; ++i)
	{
		free(outlines[i].cover);
		free(outlines[i].lines);
	}
	free(outlines);
	return true;
}
