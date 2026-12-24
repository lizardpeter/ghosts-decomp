// enhanced/gfx_d3d/font_file.cpp: letter outlines read from a TrueType font file (P0121).
#pragma once

// The outline of `letter` (a Unicode character) as straight lines, y down from the baseline, in the font's units:
// x0 y0 x1 y1 each. The file's curves are split finely enough for letters of a few hundred pixels. The caller frees it
// (free). Null if the file has no such letter, or is not a font this reads (TrueType outlines, a Unicode character map),
// or is damaged: nothing outside `size` bytes is ever read.
float *FontFileOutline(const unsigned char *file, unsigned size, unsigned letter, int *lineCount);
