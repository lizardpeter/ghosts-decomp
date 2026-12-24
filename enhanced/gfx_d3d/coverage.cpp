// How much of each square an outline covers (P0120, P0122). Every line adds to each square its height in that row times
// the part of the square to its right, as a difference from the square before; the sum along the row then is the
// coverage, exactly.

#include "enhanced/coverage.h"

#include <string.h>

static inline float Min(float a, float b) { return a < b ? a : b; }
static inline float Max(float a, float b) { return a > b ? a : b; }

void CoverLines(const float *lines, int count, const CoverMove &move, int w, int h, float *cover)
{
	const int stride = w + 2;
	const float limit = (float)w;
	memset(cover, 0, sizeof(float) * (__SIZE_TYPE__)stride * (__SIZE_TYPE__)h);
	for (int i = 0; i < count; ++i)
	{
		const float *const l = lines + 4 * i;
		const float ax = move.xx * l[0] + move.xy * l[1] + move.x, ay = move.yy * l[1] + move.y;
		const float bx = move.xx * l[2] + move.xy * l[3] + move.x, by = move.yy * l[3] + move.y;
		if (ay == by)
			continue;
		const bool down = ay < by;
		const float top = down ? ay : by, bottom = down ? by : ay, topX = down ? ax : bx;
		const float slope = (bx - ax) / (by - ay);
		for (int row = top < 0.0f ? 0 : (int)Min(top, (float)h); row < h && (float)row < bottom; ++row)
		{
			const float from = Max(top, (float)row), to = Min(bottom, (float)(row + 1));
			if (to <= from)
				continue;
			const float x0 = Min(limit, Max(0.0f, topX + (from - top) * slope));
			const float x1 = Min(limit, Max(0.0f, topX + (to - top) * slope));
			const float left = Min(x0, x1), right = Max(x0, x1), height = down ? to - from : from - to;
			float *const at = cover + row * stride;
			float before = 0.0f, passed = 0.0f;  // the last square's coverage; the height of the line's part left of this one
			int c = (int)left;
			for (; (float)c < right || c == (int)left; ++c)
			{
				const float in0 = Max(left, (float)c), in1 = Min(right, (float)(c + 1));
				const float part = right > left ? height * (in1 - in0) / (right - left) : height;
				const float now = passed + part * ((float)(c + 1) - 0.5f * (in0 + in1));
				at[c] += now - before;
				before = now;
				passed += part;
			}
			at[c] += height - before;
		}
	}
	for (int row = 0; row < h; ++row)
	{
		float sum = 0.0f;
		for (int c = 0; c < stride; ++c)
		{
			sum += cover[row * stride + c];
			const float inside = sum < 0.0f ? -sum : sum;
			cover[row * stride + c] = Min(1.0f, inside);
		}
	}
}

