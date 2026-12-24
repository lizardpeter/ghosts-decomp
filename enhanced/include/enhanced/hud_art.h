// enhanced/gfx_d3d/hud_art.cpp: the menus' and the HUD's plain pictures drawn from shapes (P0122).
#pragma once

struct GfxImage;

// The image's texture, drawn for the screen's size, if art/hud has it. False: the game's own is to be made.
bool R_MakeHudArt(GfxImage *image);
