// gfx_vk/vk_renderer.h: the Vulkan build's renderer as the engine sees it (docs/vulkan.md, "The seam").
//
// The engine above the device layer only stores the Direct3D pointers the device layer hands it and passes them back
// down, so in the Vulkan build the renderer's own objects take their places (lineage: black-ops-2-decomp's
// engine_objects.h):
//   dx.d3d11device                        &gfxVk (the device: vk_device.h)
//   dx.immediateContext, prim.device      the GfxDevice that records on that context (gfxVkImmediate for the
//                                         render thread's)
//   dx.windows[0].swapChain               &gfxVk.swap
// A Vulkan version of a device-layer function turns them back with the functions below. For the engine-side files of
// enhanced/gfx_vk/ (IW6_VULKAN, the Vulkan build only).
#pragma once

#include "gfx_device.h"

struct ID3D11Device;
struct ID3D11DeviceContext;
struct IDXGISwapChain;

// The GfxDevice of the render thread's (immediate) context.
extern GfxDevice gfxVkImmediate;

inline GfxDevice *GfxVk_DeviceOf(ID3D11DeviceContext *context)
{
	return reinterpret_cast<GfxDevice *>(context);
}

inline ID3D11DeviceContext *GfxVk_ContextOf(GfxDevice *device)
{
	return reinterpret_cast<ID3D11DeviceContext *>(device);
}

inline ID3D11Device *GfxVk_EngineDevice()
{
	return reinterpret_cast<ID3D11Device *>(&gfxVk);
}

inline IDXGISwapChain *GfxVk_EngineSwapChain()
{
	return reinterpret_cast<IDXGISwapChain *>(&gfxVk.swap);
}
