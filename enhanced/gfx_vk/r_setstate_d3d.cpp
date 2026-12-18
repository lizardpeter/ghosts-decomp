// enhanced/gfx_vk/r_setstate_d3d.cpp: gfx_d3d/r_setstate_d3d.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/r_setstate_d3d.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include "gfx_d3d/r_state.h"

#include "vk_engine.h"

// Store 14065C000 (xb3 PDB gfx_d3d/r_setstate_d3d.cpp:121). Gamma writes are state bit 6 (GFXS0_GAMMAWRITE). D3D11
// has no gamma-write render state, so turning it on or off rebinds the target through its sRGB or linear colour
// view; with a suite (several targets) bound it is always off.
void R_HW_SetGammaWriteEnable(GfxCmdBufState *state, unsigned int stateBits0)
{
	if (state->renderTargetSuiteId != R_RENDERTARGET_SUITE_NONE_STORE)
	{
		state->deviceState.srgbWrite = false;
		return;
	}
	bool wasEnabled = state->deviceState.srgbWrite;
	bool enable = (stateBits0 >> 6) & 1;
	state->deviceState.srgbWrite = enable;
	if (wasEnabled != enable)
		R_HW_SetRenderTarget(state, state->renderTargetId);
}
#endif
