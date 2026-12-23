// gfx_vk/vk_engine.h: for the Vulkan versions of the engine's device-layer functions (enhanced/gfx_vk/r_*.cpp,
// rb_*.cpp; IW6_VULKAN): the engine's pointers turned back into the renderer's objects, and the engine's
// D3D11 descriptions turned into the renderer's. Each such function keeps the faithful one's engine-side work line
// for line and replaces only what it asked of Direct3D (docs/vulkan.md, "The Vulkan build").
#pragma once

#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_state_d3d11.h"

#include "vk_cmdlist.h"
#include "vk_renderer.h"

struct ID3D11CommandList;
struct ID3D11RenderTargetView;
struct ID3D11DepthStencilView;

// ---- contexts -------------------------------------------------------------------------------------------------
// What an ID3D11DeviceContext pointer is in the Vulkan build: the immediate context (dx.immediateContext) or a
// worker's deferred one (dx.cmdBuf contexts), each with its command list.
struct GfxVkEngineContext
{
	GfxVkSingleton head;  // a singleton (vk_objects.h); a deferred context's Release frees it
	GfxVkCmdList *list;
	bool immediate;
	// what OMSetRenderTargets last bound, each with a reference held, for OMGetRenderTargets
	ID3D11RenderTargetView *boundColor[8];
	ID3D11DepthStencilView *boundDepth;
};

extern GfxVkEngineContext gfxVkImmediateContext;

inline GfxVkCmdList *VkList(ID3D11DeviceContext *context)
{
	return context ? reinterpret_cast<GfxVkEngineContext *>(context)->list : nullptr;
}

inline GfxVkCmdList *VkImmediateList()
{
	return gfxVkImmediateContext.list;
}

GfxVkEngineContext *GfxVk_CreateDeferredContext();
// The immediate context, once the device exists (R_CreateDevice): its command list, and the first frame begun.
bool GfxVk_CreateImmediateContext();

// ---- objects ----------------------------------------------------------------------------------------------------
template <class T> inline T *VkObject(const void *pointer, GfxVkObjectType type)
{
	return reinterpret_cast<T *>(GfxVkObject_Of(pointer, type));
}

inline GfxVkBufferObject *VkBufferOf(const ID3D11Buffer *buffer)
{
	return VkObject<GfxVkBufferObject>(buffer, GFXVK_OBJECT_BUFFER);
}

inline GfxVkViewObject *VkViewOf(const void *view)
{
	return VkObject<GfxVkViewObject>(view, GFXVK_OBJECT_VIEW);
}

inline GfxVkTextureObject *VkTextureOf(const void *texture)
{
	return VkObject<GfxVkTextureObject>(texture, GFXVK_OBJECT_TEXTURE);
}

inline GfxVkShaderObject *VkShaderOf(const void *shader)
{
	return VkObject<GfxVkShaderObject>(shader, GFXVK_OBJECT_SHADER);
}

// A resource (buffer or texture) as Direct3D's ID3D11Resource: either kind.
inline GfxVkObject *VkResource(const void *resource)
{
	if (!resource)
		return nullptr;
	const GfxVkObject *object = (const GfxVkObject *)resource;
	return object->type == GFXVK_OBJECT_BUFFER || object->type == GFXVK_OBJECT_TEXTURE
		? (GfxVkObject *)resource : GfxVkObject_Of(resource, GFXVK_OBJECT_BUFFER);
}

template <class T> inline T *VkEngine(void *object)
{
	return reinterpret_cast<T *>(object);
}

// IUnknown::Release / AddRef of any of the renderer's objects.
inline unsigned int VkRelease(const void *object)
{
	return GfxVkObject_Release(const_cast<void *>(object));
}

inline unsigned int VkAddRef(const void *object)
{
	return GfxVkObject_AddRef(const_cast<void *>(object));
}

// ---- descriptions -------------------------------------------------------------------------------------------------
GfxVkBufferDesc VkBufferDesc(const D3D11_BUFFER_DESC *desc);
GfxVkTextureDesc VkTextureDesc(const D3D11_TEXTURE1D_DESC *desc);
GfxVkTextureDesc VkTextureDesc(const D3D11_TEXTURE2D_DESC *desc);
GfxVkTextureDesc VkTextureDesc(const D3D11_TEXTURE3D_DESC *desc);
GfxVkViewDesc VkViewDesc(const D3D11_SHADER_RESOURCE_VIEW_DESC *desc);
GfxVkViewDesc VkViewDesc(const D3D11_RENDER_TARGET_VIEW_DESC *desc);
GfxVkViewDesc VkViewDesc(const D3D11_DEPTH_STENCIL_VIEW_DESC *desc);
GfxVkViewDesc VkViewDesc(const D3D11_UNORDERED_ACCESS_VIEW_DESC *desc);
GfxVkBlendState VkBlendState(const D3D11_BLEND_DESC *desc);
GfxVkDepthStencilState VkDepthStencilState(const D3D11_DEPTH_STENCIL_DESC *desc);
GfxVkRasterizerState VkRasterizerState(const D3D11_RASTERIZER_DESC *desc);
VkSamplerCreateInfo VkSamplerInfo(const D3D11_SAMPLER_DESC *desc);

// ---- what the engine's creation calls become ---------------------------------------------------------------------
// Each returns Direct3D's HRESULT (S_OK, or E_OUTOFMEMORY / E_INVALIDARG with the reason in gfxVk.error) and
// stores the object where the engine asked, as ID3D11Device's Create* do.
HRESULT VkCreateBuffer(const D3D11_BUFFER_DESC *desc, const D3D11_SUBRESOURCE_DATA *data, ID3D11Buffer **buffer);
HRESULT VkCreateTexture1D(const D3D11_TEXTURE1D_DESC *desc, const D3D11_SUBRESOURCE_DATA *data, void **texture);
HRESULT VkCreateTexture2D(const D3D11_TEXTURE2D_DESC *desc, const D3D11_SUBRESOURCE_DATA *data, void **texture);
HRESULT VkCreateTexture3D(const D3D11_TEXTURE3D_DESC *desc, const D3D11_SUBRESOURCE_DATA *data, void **texture);
HRESULT VkCreateShaderResourceView(void *resource, const D3D11_SHADER_RESOURCE_VIEW_DESC *desc,
	ID3D11ShaderResourceView **view);
HRESULT VkCreateRenderTargetView(void *resource, const D3D11_RENDER_TARGET_VIEW_DESC *desc,
	ID3D11RenderTargetView **view);
HRESULT VkCreateDepthStencilView(void *resource, const D3D11_DEPTH_STENCIL_VIEW_DESC *desc,
	ID3D11DepthStencilView **view);
HRESULT VkCreateUnorderedAccessView(void *resource, const D3D11_UNORDERED_ACCESS_VIEW_DESC *desc,
	ID3D11UnorderedAccessView **view);
HRESULT VkCreateBlendState(const D3D11_BLEND_DESC *desc, ID3D11BlendState **state);
HRESULT VkCreateDepthStencilState(const D3D11_DEPTH_STENCIL_DESC *desc, ID3D11DepthStencilState **state);
HRESULT VkCreateRasterizerState(const D3D11_RASTERIZER_DESC *desc, ID3D11RasterizerState **state);
HRESULT VkCreateSamplerState(const D3D11_SAMPLER_DESC *desc, ID3D11SamplerState **state);
HRESULT VkCreateShader(GfxVkStage stage, const void *bytecode, unsigned long long size, void **shader);
HRESULT VkCreateInputLayout(const D3D11_INPUT_ELEMENT_DESC *elements, unsigned int count, const void *bytecode,
	unsigned long long size, ID3D11InputLayout **layout);
HRESULT VkCreateQuery(const D3D11_QUERY_DESC *desc, ID3D11Query **query);

// ---- what the engine's context calls become ----------------------------------------------------------------------
// Map / Unmap of a buffer or texture on a context (type a D3D11_MAP; the mapping filled as Direct3D fills it).
HRESULT VkMap(ID3D11DeviceContext *context, void *resource, unsigned int subresource, unsigned int type,
	D3D11_MAPPED_SUBRESOURCE *mapped);
void VkUnmap(ID3D11DeviceContext *context, void *resource, unsigned int subresource);
// GetData of a query: S_OK with the result, S_FALSE while it isn't there, DXGI_ERROR_INVALID_CALL for a query never
// ended (or begun and not ended). flags 0 waits for the GPU when the
// query's frame hasn't been submitted, as the engine's loops around GetData expect of Direct3D's flush.
HRESULT VkGetData(ID3D11DeviceContext *context, ID3D11Query *query, void *data, unsigned int size,
	unsigned int flags);
// The stage a shader slot call names (VSSet*, PSSet*, HSSet*, DSSet*, CSSet*).
void VkSetShaderResources(ID3D11DeviceContext *context, GfxVkStage stage, unsigned int first, unsigned int count,
	ID3D11ShaderResourceView *const *views);
void VkSetSamplers(ID3D11DeviceContext *context, GfxVkStage stage, unsigned int first, unsigned int count,
	ID3D11SamplerState *const *samplers);
void VkSetConstantBuffers(ID3D11DeviceContext *context, GfxVkStage stage, unsigned int first, unsigned int count,
	ID3D11Buffer *const *buffers);
void VkSetVertexBuffers(ID3D11DeviceContext *context, unsigned int first, unsigned int count,
	ID3D11Buffer *const *buffers, const unsigned int *strides, const unsigned int *offsets);
void VkSetViewports(ID3D11DeviceContext *context, unsigned int count, const D3D11_VIEWPORT *viewports);
void VkSetScissorRects(ID3D11DeviceContext *context, unsigned int count, const D3D11_RECT *rects);
void VkSetRenderTargets(ID3D11DeviceContext *context, unsigned int count, ID3D11RenderTargetView *const *views,
	ID3D11DepthStencilView *depth);
// OMGetRenderTargets: the views the context last bound, each with a reference added, as Direct3D gives them.
void VkGetRenderTargets(ID3D11DeviceContext *context, unsigned int count, ID3D11RenderTargetView **views,
	ID3D11DepthStencilView **depth);

void VkUpdateSubresource(ID3D11DeviceContext *context, void *resource, unsigned int subresource, const void *box,
	const void *data, unsigned int rowPitch, unsigned int depthPitch);
void VkBeginQuery(ID3D11DeviceContext *context, void *query);
void VkFlush(ID3D11DeviceContext *context);
void VkClearState(ID3D11DeviceContext *context);
// FinishCommandList: the worker's ops move to a command list object (*list), and the worker records again at once;
// ExecuteCommandList appends that list's ops; the engine releases the object after.
HRESULT VkFinishCommandList(ID3D11DeviceContext *context, int restoreState, ID3D11CommandList **list);
void VkExecuteCommandList(ID3D11DeviceContext *context, ID3D11CommandList *list, int restoreState);
HRESULT VkCreateDeferredContext(unsigned int flags, ID3D11DeviceContext **context);
void VkBufferGetDesc(const void *buffer, D3D11_BUFFER_DESC *desc);
void VkTexture2DGetDesc(const void *texture, D3D11_TEXTURE2D_DESC *desc);
void VkTexture3DGetDesc(const void *texture, D3D11_TEXTURE3D_DESC *desc);
void VkRenderTargetViewGetDesc(const void *view, D3D11_RENDER_TARGET_VIEW_DESC *desc);
void VkShaderResourceViewGetDesc(const void *view, D3D11_SHADER_RESOURCE_VIEW_DESC *desc);
// GetResource: the view's resource with a reference added.
void VkViewGetResource(const void *view, void **resource);
unsigned int VkQueryDataSize(const void *query);

// ---- the swap chain ---------------------------------------------------------------------------------------------
// The engine draws into a back buffer of its own, an R8G8B8A8_UNORM texture at the swap chain's size whose views
// may also be sRGB (R_InitFrameBufferRenderTarget makes both); Present copies it onto the swap chain image. There is
// no exclusive fullscreen: the Vulkan build's fullscreen is the borderless window the engine sizes to the display.
// IDXGISwapChain::GetBuffer(0): the back buffer texture, with a reference for the caller.
HRESULT VkSwapChainGetBuffer(IDXGISwapChain *swapChain, void **texture);
// IDXGISwapChain::Present: submits and presents the frame, then begins the next; a sync interval other than the
// swap chain's v-sync makes it again with the other present mode. DXGI_ERROR_DEVICE_REMOVED on a device error (its
// description in gfxVk.error). A window resized, minimized or otherwise out of date is not an error: the swap chain
// is made again (vk_device.h).
HRESULT VkSwapChainPresent(IDXGISwapChain *swapChain, unsigned int syncInterval);
// A new swap chain for the window at its new size (the device reset's IDXGIFactory::CreateSwapChain), made at the
// start of the next frame: the back buffer is dropped, to be made again at that size by the next GetBuffer.
HRESULT VkSwapChainRecreate(unsigned int width, unsigned int height, unsigned int syncInterval);
// What the engine releases (window->swapChain) when it shuts the swap chain down: the renderer's own back buffer
// reference goes; the swap chain itself stays with the device.
void VkSwapChainRelease(IDXGISwapChain *swapChain);
// Gives the game window the Vulkan build's window procedure (win_wndproc.cpp)
void VkInstallWndProc(struct HWND__ *hWnd);
