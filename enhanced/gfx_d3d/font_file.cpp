// Letter outlines from a TrueType font file (P0121): the character map, the glyph's contours and its quadratic curves.
// Hinting is left out: it moves outlines to whole pixels at one size, and these are drawn at any. Every offset in the
// file is checked against its size.

#include "enhanced/font_file.h"

#include <stdlib.h>
#include <string.h>

namespace {
const int CURVE_LINES = 12, MOST_LINES = 8192, MOST_POINTS = 1024, MOST_NESTED = 4, MOST_PARTS = 64;

struct File
{
	const unsigned char *data;
	unsigned size;
	bool Has(unsigned at, unsigned bytes) const { return at <= size && bytes <= size - at; }
	unsigned U8(unsigned at) const { return Has(at, 1) ? data[at] : 0; }
	unsigned U16(unsigned at) const { return Has(at, 2) ? (unsigned)(data[at] << 8 | data[at + 1]) : 0; }
	int S16(unsigned at) const { return (short)U16(at); }
	unsigned U32(unsigned at) const { return U16(at) << 16 | U16(at + 2); }
	// a table's place, 0 if there is none or it runs past the file
	unsigned Table(const char *tag, unsigned *length) const
	{
		const unsigned count = U16(4);
		for (unsigned i = 0; i < count && Has(12 + 16 * i, 16); ++i)
			if (!memcmp(data + 12 + 16 * i, tag, 4))
			{
				const unsigned at = U32(12 + 16 * i + 8);
				*length = U32(12 + 16 * i + 12);
				return Has(at, *length) ? at : 0;
			}
		return 0;
	}
};

struct Lines
{
	float *xy;
	int count, parts;
	void Add(float x0, float y0, float x1, float y1)
	{
		if (count >= MOST_LINES || y0 == y1)  // a level line has no part in the coverage
			return;
		float *const to = xy + 4 * count++;
		to[0] = x0;
		to[1] = y0;
		to[2] = x1;
		to[3] = y1;
	}
	void Curve(float x0, float y0, float cx, float cy, float x1, float y1)
	{
		float px = x0, py = y0;
		for (int i = 1; i <= CURVE_LINES; ++i)
		{
			const float t = (float)i / (float)CURVE_LINES, s = 1.0f - t;
			const float x = s * s * x0 + 2.0f * s * t * cx + t * t * x1, y = s * s * y0 + 2.0f * s * t * cy + t * t * y1;
			Add(px, py, x, y);
			px = x;
			py = y;
		}
	}
};

// The glyph of a character, from the map for Unicode's first 65536 (format 4)
unsigned GlyphOf(const File &f, unsigned letter)
{
	unsigned length;
	const unsigned cmap = f.Table("cmap", &length);
	if (!cmap || letter > 0xFFFF)
		return 0;
	for (unsigned i = 0, n = f.U16(cmap + 2); i < n; ++i)
	{
		const unsigned entry = cmap + 4 + 8 * i, platform = f.U16(entry), encoding = f.U16(entry + 2);
		const unsigned map = cmap + f.U32(entry + 4);
		if (!((platform == 3 && encoding == 1) || platform == 0) || map < cmap || f.U16(map) != 4)
			continue;
		const unsigned doubled = f.U16(map + 6), ends = map + 14, starts = ends + doubled + 2;
		for (unsigned k = 0; k < doubled; k += 2)
		{
			if (letter > f.U16(ends + k))
				continue;
			const unsigned start = f.U16(starts + k), delta = f.U16(starts + doubled + k);
			const unsigned rangeAt = starts + 2 * doubled + k, range = f.U16(rangeAt);
			if (letter < start)
				return 0;
			if (!range)
				return (letter + delta) & 0xFFFF;
			const unsigned glyph = f.U16(rangeAt + range + 2 * (letter - start));
			return glyph ? (glyph + delta) & 0xFFFF : 0;
		}
	}
	return 0;
}

struct Move { float xx, xy, yx, yy, dx, dy; };  // x' = xx x + yx y + dx, y' = xy x + yy y + dy

void AddGlyph(const File &f, unsigned glyph, const Move &m, int depth, Lines *lines);

void AddParts(const File &f, unsigned at, const Move &m, int depth, Lines *lines)
{
	unsigned flags;
	do
	{
		flags = f.U16(at);
		const unsigned part = f.U16(at + 2);
		Move p = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
		at += 4;
		if (flags & 1)  // words
		{
			p.dx = (float)f.S16(at);
			p.dy = (float)f.S16(at + 2);
			at += 4;
		}
		else
		{
			p.dx = (float)(signed char)f.U8(at);
			p.dy = (float)(signed char)f.U8(at + 1);
			at += 2;
		}
		if (!(flags & 2))  // placed by matching points, which no letter here needs
			p.dx = p.dy = 0.0f;
		const float unit = 1.0f / 16384.0f;
		if (flags & 8)
		{
			p.xx = p.yy = (float)f.S16(at) * unit;
			at += 2;
		}
		else if (flags & 0x40)
		{
			p.xx = (float)f.S16(at) * unit;
			p.yy = (float)f.S16(at + 2) * unit;
			at += 4;
		}
		else if (flags & 0x80)
		{
			p.xx = (float)f.S16(at) * unit;
			p.xy = (float)f.S16(at + 2) * unit;
			p.yx = (float)f.S16(at + 4) * unit;
			p.yy = (float)f.S16(at + 6) * unit;
			at += 8;
		}
		const Move both = {m.xx * p.xx + m.yx * p.xy, m.xy * p.xx + m.yy * p.xy, m.xx * p.yx + m.yx * p.yy,
		                   m.xy * p.yx + m.yy * p.yy, m.xx * p.dx + m.yx * p.dy + m.dx, m.xy * p.dx + m.yy * p.dy + m.dy};
		AddGlyph(f, part, both, depth + 1, lines);
	} while ((flags & 0x20) && f.Has(at, 6) && lines->parts <= MOST_PARTS);
}

void AddGlyph(const File &f, unsigned glyph, const Move &m, int depth, Lines *lines)
{
	unsigned locaLength, glyfLength, headLength;
	const unsigned loca = f.Table("loca", &locaLength), glyf = f.Table("glyf", &glyfLength);
	const unsigned head = f.Table("head", &headLength);
	if (!loca || !glyf || !head || depth > MOST_NESTED || ++lines->parts > MOST_PARTS)
		return;
	const bool wide = f.U16(head + 50) != 0;
	if ((wide ? 4u : 2u) * (glyph + 2) > locaLength)
		return;
	const unsigned from = wide ? f.U32(loca + 4 * glyph) : 2 * f.U16(loca + 2 * glyph);
	const unsigned to = wide ? f.U32(loca + 4 * glyph + 4) : 2 * f.U16(loca + 2 * glyph + 2);
	if (to > glyfLength || from + 10 > to || from > to)
		return;
	const unsigned at = glyf + from;
	const int contours = f.S16(at);
	if (contours < 0)
	{
		AddParts(f, at + 10, m, depth, lines);
		return;
	}
	if (!contours)
		return;
	const unsigned ends = at + 10, points = f.U16(ends + 2 * (unsigned)(contours - 1)) + 1u;
	if (points > MOST_POINTS)
		return;
	unsigned char flag[MOST_POINTS];
	float x[MOST_POINTS], y[MOST_POINTS];
	unsigned p = ends + 2 * (unsigned)contours;
	p += 2 + f.U16(p);  // past the hinting program
	for (unsigned i = 0; i < points;)
	{
		if (!f.Has(p, 1))
			return;
		const unsigned char v = (unsigned char)f.U8(p++);
		unsigned repeat = v & 8 ? f.U8(p++) + 1 : 1;
		while (repeat-- && i < points)
			flag[i++] = v;
	}
	for (int axis = 0; axis < 2; ++axis)
	{
		const unsigned char small = axis ? 4 : 2, same = axis ? 0x20 : 0x10;
		int value = 0;
		for (unsigned i = 0; i < points; ++i)
		{
			if (flag[i] & small)
			{
				const int step = (int)f.U8(p++);
				value += flag[i] & same ? step : -step;
			}
			else if (!(flag[i] & same))
			{
				value += f.S16(p);
				p += 2;
			}
			(axis ? y : x)[i] = (float)value;
		}
	}
	for (unsigned i = 0; i < points; ++i)
	{
		const float px = x[i], py = y[i];
		x[i] = m.xx * px + m.yx * py + m.dx;
		y[i] = -(m.xy * px + m.yy * py + m.dy);
	}
	unsigned first = 0;
	for (int c = 0; c < contours; ++c)
	{
		const unsigned last = f.U16(ends + 2 * (unsigned)c);
		if (last < first || last >= points)
			return;
		const unsigned n = last - first + 1;
		// from a point on the curve: one given, or halfway between two control points
		unsigned begin = 0;
		while (begin < n && !(flag[first + begin] & 1))
			++begin;
		float sx, sy;
		if (begin < n)
		{
			sx = x[first + begin];
			sy = y[first + begin];
		}
		else
		{
			begin = 0;
			sx = 0.5f * (x[first] + x[last]);
			sy = 0.5f * (y[first] + y[last]);
			--begin;  // the first point is a control point still to come
		}
		float px = sx, py = sy, cx = 0.0f, cy = 0.0f;
		bool control = false;
		for (unsigned i = 1; i <= n; ++i)
		{
			const unsigned k = first + (begin + i + n) % n;
			const bool closing = i == n && (flag[k] & 1);
			if (flag[k] & 1)
			{
				const float ex = closing ? sx : x[k], ey = closing ? sy : y[k];
				if (control)
					lines->Curve(px, py, cx, cy, ex, ey);
				else
					lines->Add(px, py, ex, ey);
				px = ex;
				py = ey;
				control = false;
			}
			else
			{
				if (control)
				{
					const float hx = 0.5f * (cx + x[k]), hy = 0.5f * (cy + y[k]);
					lines->Curve(px, py, cx, cy, hx, hy);
					px = hx;
					py = hy;
				}
				cx = x[k];
				cy = y[k];
				control = true;
			}
		}
		if (control)
			lines->Curve(px, py, cx, cy, sx, sy);
		else
			lines->Add(px, py, sx, sy);
		first = last + 1;
	}
}
}

float *FontFileOutline(const unsigned char *file, unsigned size, unsigned letter, int *lineCount)
{
	*lineCount = 0;
	const File f = {file, size};
	if (!file || !f.Has(0, 12) || (f.U32(0) != 0x00010000 && f.U32(0) != 0x74727565))
		return nullptr;
	const unsigned glyph = GlyphOf(f, letter);
	if (!glyph)
		return nullptr;
	Lines lines = {(float *)malloc(sizeof(float) * 4 * MOST_LINES), 0, 0};
	if (!lines.xy)
		return nullptr;
	const Move still = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
	AddGlyph(f, glyph, still, 0, &lines);
	if (!lines.count || lines.count == MOST_LINES)
	{
		free(lines.xy);
		return nullptr;
	}
	*lineCount = lines.count;
	return lines.xy;
}

