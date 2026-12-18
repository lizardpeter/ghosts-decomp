// enhanced/gfx_vk/r_init.cpp: gfx_d3d/r_init.cpp's device creation for the Vulkan renderer (docs/vulkan.md). The
// faithful versions are in src/gfx_d3d/r_init.cpp; the engine-side state each keeps is kept here line for line, and
// only the Direct3D work is replaced. Vulkan build only (IW6_VULKAN; tools/build_recon.py --vulkan).
#if defined(IW6_VULKAN)
#include <windows.h>

#include "client/client.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_init.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#include "vk_renderer.h"

extern "C" void *CreateMutexA(void *lpMutexAttributes, BOOL bInitialOwner, const char *lpName);

extern const dvar_t *r_rendererInUse;
extern const dvar_t *r_amdGPU;
extern const dvar_t *r_multiGPU;
extern bool unk_14A37D580;  // set when the device is created (name unknown)

void Dvar_SetBool(const dvar_t *dvar, bool value);
void sub_1401B0030();       // clears dx+0x7D70 (name unknown)

#define PCI_VENDOR_AMD 0x1002
#define PCI_VENDOR_AMD_ALT 0x1022
#define RENDERER_IN_USE_DX11 2

GfxDevice gfxVkImmediate;

// tests/vulkan/engine_r_init.py relies on these offsets
static_assert(__builtin_offsetof(GfxVkContext, properties) + __builtin_offsetof(VkPhysicalDeviceProperties, vendorID) ==
              0x30, "GfxVkContext::properties.vendorID");
static_assert(__builtin_offsetof(GfxVkContext, swap) == 0x758, "GfxVkContext::swap");  // the test checks the pointer

// Store 14062F420, Vulkan. The faithful one creates the Direct3D 11 device and immediate context on the chosen
// adapter, picks the MSAA sample count, makes the window's swap chain and checks for SLI / CrossFire. Here:
// - the Vulkan device and the window's swap chain (GfxVk_Init, at the display size; the game's default of no v-sync,
//   presenting immediately), stored where the engine keeps the Direct3D objects (vk_renderer.h); a device that can't
//   be made is fatal, as a missing DX11 adapter is;
// - the feature level is reported as 11_0, which the engine checks for;
// - no MSAA (dx.multiSampleType 0): GfxDevice has no multisampled targets yet;
// - r_amdGPU from the GPU's PCI vendor id as before; r_multiGPU off, since the Vulkan device uses one GPU;
// - the immediate context's mutex, the created flag and deviceLost as the faithful one sets them.
bool R_CreateDevice(const GfxWindowParms *wndParms)
{
	GfxVkInitParms parms = {};
	parms.window = wndParms->hwnd;
	parms.width = (u32)wndParms->displayWidth;
	parms.height = (u32)wndParms->displayHeight;
	parms.validation = false;
	parms.vsync = false;
	if (!GfxVk_Init(&parms))
		Com_Error(ERR_FATAL, "Couldn't start the Vulkan renderer: %s", gfxVk.error);
	dx.d3d11device = GfxVk_EngineDevice();
	dx.d3d11FeatureLevel = D3D_FEATURE_LEVEL_11_0;
	dx.immediateContext = GfxVk_ContextOf(&gfxVkImmediate);
	sub_1401B0030();
	dx.multiSampleType = 0;
	dx.windows[0].swapChain = GfxVk_EngineSwapChain();
	Dvar_SetInt(r_rendererInUse, RENDERER_IN_USE_DX11);
	Dvar_SetInt(r_rendererInUse, 0);  // as the faithful one, which sets it twice
	if (gfxVk.properties.vendorID == PCI_VENDOR_AMD || gfxVk.properties.vendorID == PCI_VENDOR_AMD_ALT)
		Dvar_SetBool(r_amdGPU, true);
	dx.immediateContextMutex = CreateMutexA(nullptr, 0, nullptr);
	unk_14A37D580 = true;
	dx.deviceLost = false;
	Dvar_SetBool(r_multiGPU, false);
	return true;
}
#endif
