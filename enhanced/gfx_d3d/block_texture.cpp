// The BC3 texture format on the processor (P0120): 16 bytes hold 4x4 texels, eight for the coverage (two levels and
// three bits a texel to pick one of eight between them) and eight for the colours (two and two bits).
#include "enhanced/block_texture.h"

#include <string.h>

namespace {

void Colours(const unsigned char *block, unsigned char (*to)[3])
{
	for (int i = 0; i < 2; ++i)
	{
		const unsigned c = block[2 * i] | (unsigned)block[2 * i + 1] << 8, r = c >> 11, g = c >> 5 & 63, b = c & 31;
		to[i][0] = (unsigned char)(r << 3 | r >> 2);
		to[i][1] = (unsigned char)(g << 2 | g >> 4);
		to[i][2] = (unsigned char)(b << 3 | b >> 2);
	}
	for (int k = 0; k < 3; ++k)
	{
		to[2][k] = (unsigned char)((2 * to[0][k] + to[1][k]) / 3);
		to[3][k] = (unsigned char)((to[0][k] + 2 * to[1][k]) / 3);
	}
}

unsigned Pack(const unsigned char *c)
{
	return (c[0] * 31u + 127) / 255 << 11 | (c[1] * 63u + 127) / 255 << 5 | (c[2] * 31u + 127) / 255;
}

int Distance(const unsigned char *a, const unsigned char *b)
{
	const int r = a[0] - b[0], g = a[1] - b[1], u = a[2] - b[2];
	return r * r + g * g + u * u;
}

int Farthest(const unsigned char (*colours)[3], int from)
{
	int best = from;
	for (int i = 0; i < 16; ++i)
		if (Distance(colours[i], colours[from]) > Distance(colours[best], colours[from]))
			best = i;
	return best;
}
}

void DecodeBC3(const unsigned char *blocks, int w, int h, unsigned char *out)
{
	for (int y = 0; y < h; y += 4)
		for (int x = 0; x < w; x += 4, blocks += 16)
		{
			unsigned char colours[4][3];
			unsigned long long which = 0;
			const int a = blocks[0], b = blocks[1];
			for (int i = 0; i < 6; ++i)
				which |= (unsigned long long)blocks[2 + i] << (8 * i);
			Colours(blocks + 8, colours);
			for (int i = 0; i < 16; ++i)
			{
				unsigned char *const to = out + 4 * ((y + i / 4) * w + x + i % 4);
				const int k = (int)(which >> (3 * i) & 7);
				memcpy(to, colours[blocks[12 + i / 4] >> (i % 4 * 2) & 3], 3);
				to[3] = (unsigned char)(k == 0 ? a : k == 1 ? b : a > b ? ((8 - k) * a + (k - 1) * b) / 7
				                        : k < 6 ? ((6 - k) * a + (k - 1) * b) / 5 : k == 6 ? 0 : 255);
			}
		}
}

void EncodeBC3(const unsigned char *alpha, const unsigned char (*colours)[3], unsigned char *block)
{
	int most = 0, least = 255;
	for (int i = 0; i < 16; ++i)
	{
		most = alpha[i] > most ? alpha[i] : most;
		least = alpha[i] < least ? alpha[i] : least;
	}
	unsigned long long which = 0;
	const int span = most - least;
	for (int i = 0; span && i < 16; ++i)
	{
		const int step = ((most - alpha[i]) * 14 + span) / (2 * span);  // 0: most, 7: least
		which |= (unsigned long long)(step == 0 ? 0 : step == 7 ? 1 : step + 1) << (3 * i);
	}
	block[0] = (unsigned char)most;
	block[1] = (unsigned char)least;
	for (int i = 0; i < 6; ++i)
		block[2 + i] = (unsigned char)(which >> (8 * i));
	memset(block + 8, 0xFF, 4);
	memset(block + 12, 0, 4);
	if (!colours)
		return;
	const int one = Farthest(colours, 0), other = Farthest(colours, one);
	const unsigned ends[2] = {Pack(colours[one]), Pack(colours[other])};
	for (int i = 0; i < 4; ++i)
		block[8 + i] = (unsigned char)(ends[i / 2] >> (8 * (i % 2)));
	unsigned char levels[4][3];
	Colours(block + 8, levels);
	for (int i = 0; i < 16; ++i)
	{
		int best = 0, nearest = 1 << 30;
		for (int k = 0; k < 4; ++k)
		{
			const int d = Distance(colours[i], levels[k]);
			if (d < nearest)
			{
				nearest = d;
				best = k;
			}
		}
		block[12 + i / 4] |= (unsigned char)(best << (i % 4 * 2));
	}
}
