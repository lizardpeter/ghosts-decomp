// gfx_vk/vk_renderer.h: the Vulkan build's renderer as the engine sees it (docs/vulkan.md, "The seam").
//
// The engine above the device layer only stores the Direct3D pointers the device layer hands it and passes them back
// down, so in the Vulkan build the renderer's own objects take their places (lineage: black-ops-2-decomp's
// engine_objects.h):
//   dx.d3d11device                        &gfxVkEngineDevice
//   dx.immediateContext                   &gfxVkImmediateContext, the render thread's (vk_engine.h)
//   a worker's deferred context           a GfxVkEngineContext of its own (vk_engine.h)
//   dx.windows[0].swapChain               &gfxVkEngineSwapChain
//   buffers, textures, views, states ...  the renderer's objects (vk_objects.h)
// Each begins with a table where a Direct3D object has its interface table (vk_objects.h: a call through it is
// reported). For the engine-side files of enhanced/gfx_vk/ (IW6_VULKAN, the Vulkan build only).
#pragma once

#include "vk_objects.h"

struct ID3D11Device;
struct IDXGISwapChain;

extern GfxVkSingleton gfxVkEngineDevice;
extern GfxVkSingleton gfxVkEngineSwapChain;

inline ID3D11Device *GfxVk_EngineDevice()
{
	return reinterpret_cast<ID3D11Device *>(&gfxVkEngineDevice);
}

inline IDXGISwapChain *GfxVk_EngineSwapChain()
{
	return reinterpret_cast<IDXGISwapChain *>(&gfxVkEngineSwapChain);
}
