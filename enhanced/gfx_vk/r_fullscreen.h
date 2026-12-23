// enhanced/gfx_vk/r_fullscreen.h: exclusive fullscreen and refresh rates (r_fullscreen.cpp). Main thread only.
#pragma once

#include "gfx_d3d/r_init.h"

// Before the window is made: r_refreshRate and what the menus read (the rates the monitor has, the one it runs at);
// wndParms->hz gets the rate the monitor runs at.
void R_VkRegisterRefreshRates(GfxWindowParms *wndParms);
// Takes the display for the window when r_displayMode is fullscreen and the driver can: the monitor set to the chosen
// resolution and rate, the window over it, exclusive fullscreen asked for. False when there is nothing to take (another
// display mode, no VK_EXT_full_screen_exclusive, or refused before): the window stays what it is.
bool R_VkEnterFullscreen();
// Gives the display back, with its own mode. False when it wasn't taken.
bool R_VkLeaveFullscreen();
// Once a frame: a display the driver refused turns into the borderless window over the monitor, and a new r_refreshRate
// is set.
void R_VkUpdateFullscreen();
