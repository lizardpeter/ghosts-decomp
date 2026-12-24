// enhanced/gfx_d3d/r_font.cpp: the font texture made for the screen's size (P0120).
#pragma once

struct GfxImage;

// As an image's texture is made: the font texture's texels are kept.
void R_KeepFontImage(const GfxImage *image, const void *data);
// On the main thread, before a frame: the font texture is made again if the fonts in use or the screen's size changed.
void R_UpdateFontTexture();
