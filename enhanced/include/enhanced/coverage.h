// enhanced/gfx_d3d/coverage.cpp: how much of each square an outline of straight lines covers (P0120, P0122).
#pragma once

struct CoverMove { float xx, xy, x, yy, y; };  // to squares: x' = xx * x + xy * y + x0, y' = yy * y + y0

// `lines` are x0 y0 x1 y1 each and make closed loops. Fills h rows of w + 2 floats with each square's coverage, 0 to 1.
// Exact for one outline; where outlines overlap the same way round, their coverages add up to at most 1.
void CoverLines(const float *lines, int count, const CoverMove &move, int w, int h, float *cover);
