// enhanced/gfx_d3d/block_texture.cpp: the BC3 texture format, read and written on the processor (P0120).
#pragma once

// `blocks` (w x h, whole blocks) to RGBA, four bytes a texel
void DecodeBC3(const unsigned char *blocks, int w, int h, unsigned char *out);

// One block of 16 bytes from a 4x4 square: its coverage, and its colours (RGB) or null for white
void EncodeBC3(const unsigned char *alpha, const unsigned char (*colours)[3], unsigned char *block);
