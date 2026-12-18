// enhanced/gfx_vk/nvapi.cpp: NVAPI's Direct3D 11 entry points in the Vulkan build (docs/vulkan.md, "The Vulkan
// build"). The Store build links NVAPI statically; these four take the Direct3D device and resources, so with the
// renderer's objects in their places (vk_renderer.h) the driver would be handed pointers it can't use. They report
// NVAPI_NOT_SUPPORTED, which every caller already handles as "not an NVIDIA Direct3D device":
// - NvAPI_D3D_GetCurrentSLIState: R_CreateDevice's faithful SLI check (the Vulkan one sets r_multiGPU off itself);
// - NvAPI_D3D_GetObjectHandleForResource: the SLI resource hints (140631780, 1406316F0, which give up on a
//   failure before their second call, 1401569D0), the particle and TXAA copies (1401B45E0, 140674D40, 140674E50,
//   sub_14067B4D0), which skip Begin/EndResourceRendering on a failure;
// - NvAPI_D3D_BeginResourceRendering, NvAPI_D3D_EndResourceRendering: only reached after a handle was had.
// Vulkan build only.
#if defined(IW6_VULKAN)
#define NVAPI_NOT_SUPPORTED (-104)

extern "C" {
int NvAPI_D3D_GetCurrentSLIState(void *device, void *sliState)
{
	(void)device;
	(void)sliState;
	return NVAPI_NOT_SUPPORTED;
}

int NvAPI_D3D_GetObjectHandleForResource(void *device, void *resource, void **handle)
{
	(void)device;
	(void)resource;
	*handle = nullptr;
	return NVAPI_NOT_SUPPORTED;
}

int NvAPI_D3D_BeginResourceRendering(void *device, void *handle, unsigned int flags)
{
	(void)device;
	(void)handle;
	(void)flags;
	return NVAPI_NOT_SUPPORTED;
}

int NvAPI_D3D_EndResourceRendering(void *device, void *handle, unsigned int flags)
{
	(void)device;
	(void)handle;
	(void)flags;
	return NVAPI_NOT_SUPPORTED;
}
}
#endif
