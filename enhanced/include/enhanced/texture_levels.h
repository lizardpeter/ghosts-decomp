// Smaller levels of a picture made on the processor (P0120, P0122).
#pragma once

// Half of an RGBA level (w x h), each texel the average of the four it stands for. Colours count by their alpha, so the colour
// under an empty texel doesn't show at an edge.
inline void HalveColours(const unsigned char *from, int w, int h, unsigned char *to)
{
	const int hw = w > 1 ? w / 2 : 1, hh = h > 1 ? h / 2 : 1;
	for (int y = 0; y < hh; ++y)
		for (int x = 0; x < hw; ++x)
		{
			const int x0 = w > 1 ? 2 * x : 0, x1 = w > 1 ? 2 * x + 1 : 0, y0 = h > 1 ? 2 * y : 0, y1 = h > 1 ? 2 * y + 1 : 0;
			const unsigned char *const t[4] = {from + 4 * (y0 * w + x0), from + 4 * (y0 * w + x1), from + 4 * (y1 * w + x0),
			                                   from + 4 * (y1 * w + x1)};
			unsigned char *const out = to + 4 * (y * hw + x);
			const int alpha = t[0][3] + t[1][3] + t[2][3] + t[3][3];
			out[3] = (unsigned char)((alpha + 2) >> 2);
			for (int c = 0; c < 3; ++c)
				out[c] = (unsigned char)(alpha ? (t[0][c] * t[0][3] + t[1][c] * t[1][3] + t[2][c] * t[2][3] + t[3][c] * t[3][3] + alpha / 2) / alpha
				                               : (t[0][c] + t[1][c] + t[2][c] + t[3][c] + 2) >> 2);
		}
}
