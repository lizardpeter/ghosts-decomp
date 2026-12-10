// gfx_d3d/rb_backend.cpp (Store build)
//
// The back end's fence for a flush and its resolves (PS4 PDB gfx_d3d/rb_backend.cpp). The deferred context's command
// list finish is here by address; its original file is unknown.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_state.h"

struct ID3D11CommandList;

// A deferred context and the command list it records (name unknown; the back end data's worker contexts, 0x18
// bytes each)
struct GfxDeferredContext
{
	ID3D11DeviceContext *context;
	ID3D11CommandList *commandList;
	int unk10;                    // cleared by the caller once the list is finished
};

extern GfxRenderTarget gfxRenderTargets[];

// Store 1406050B0 (name unknown): finishes the deferred context's command list, without restoring its state
void sub_1406050B0(GfxDeferredContext *deferredContext)
{
	ComCall<long>(deferredContext->context, CTX_FinishCommandList, 0, &deferredContext->commandList);
}

// Store 140679260 (PS4 PDB R_Resolve(GfxCmdBufContext, GfxImage *), gfx_d3d/rb_backend.cpp:1978): resolves the
// bound render target's colour into the image's texture, on the immediate context
void R_Resolve(GfxCmdBufContext context, GfxImage *image)
{
	ID3D11Resource *resource;
	D3D11_RENDER_TARGET_VIEW_DESC desc;

	ComCall<void>(gfxRenderTargets[context.state->renderTargetId].imageAndSurfaces[GFX_MSAA_STATE_OFF].surface.color,
	              VIEW_GetResource, &resource);
	ComCall<void>(gfxRenderTargets[context.state->renderTargetId].imageAndSurfaces[GFX_MSAA_STATE_OFF].surface.color,
	              RTV_GetDesc, &desc);
	ComCall<void>(dx.immediateContext, CTX_ResolveSubresource, image->texture.basemap.resource, 0u, resource, 0u,
	              desc.Format);
	ComCall<unsigned int>(resource, UNK_Release);
}

// Store 14067B450 (name unknown): R_Resolve from a render target's multisampled colour, on the given context
void sub_14067B450(ID3D11DeviceContext *deviceContext, GfxRenderTarget *renderTarget, GfxImage *image)
{
	ID3D11RenderTargetView *color;
	ID3D11Resource *resource;
	D3D11_RENDER_TARGET_VIEW_DESC desc;

	color = renderTarget->imageAndSurfaces[GFX_MSAA_STATE_ON].surface.color;
	ComCall<void>(color, VIEW_GetResource, &resource);
	ComCall<void>(color, RTV_GetDesc, &desc);
	ComCall<void>(deviceContext, CTX_ResolveSubresource, image->texture.basemap.resource, 0u, resource, 0u,
	              desc.Format);
	ComCall<unsigned int>(resource, UNK_Release);
}

// Store 1406790E0 (R_InsertGpuFence): ends dx.flushGpuFence on the immediate context and marks it issued, for
// whoever waits on the flush.
void R_InsertGpuFence()
{
	ComCall<void>(dx.immediateContext, CTX_End, dx.flushGpuFence);
	dx.flushGpuFenceIssued = true;
}
