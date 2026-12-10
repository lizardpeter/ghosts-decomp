// gfx_d3d/rb_backend.cpp (Store build)
//
// The back end's fence for a flush and its resolves (PS4 PDB gfx_d3d/rb_backend.cpp). The deferred context's command
// list finish is here by address; its original file is unknown.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_state.h"
#include "qcommon/dvar.h"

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
extern const dvar_t *r_flushAfterExecute;  // gfx_d3d/r_dvars.cpp: "Whether to Flush after ExecuteCommandList."

void sub_14066C9C0(GfxBackEndData *data, unsigned int index);  // points the thread's draw state at the list's

// The back end data's dynamic part (unk_14A4FEAE0 is s_backEndData's, R_InitRenderBuffers' GfxBackEndDynamicData)
// holds a recorded command count and a deferred context for each of the frame's command lists
#define BACKEND_DYNAMIC(data) ((char *)(data) + 0x1508E0)
#define BACKEND_LIST_COUNT(data, index) (((int *)(BACKEND_DYNAMIC(data) + 0x448))[index])
#define BACKEND_LIST(data, index) (&((GfxDeferredContext *)(BACKEND_DYNAMIC(data) + 0x550))[index])

// Store 1406050B0 (name unknown): finishes the deferred context's command list, without restoring its state
void sub_1406050B0(GfxDeferredContext *deferredContext)
{
	ComCall<long>(deferredContext->context, CTX_FinishCommandList, 0, &deferredContext->commandList);
}

// Store 14067D8B0 (name unknown): runs a command list a worker recorded on the immediate context (flushing after it
// when r_flushAfterExecute is set) and releases it. Returns true, doing nothing, when nothing was recorded into it:
// the caller then draws that list itself
bool sub_14067D8B0(GfxBackEndData *data, unsigned int index)
{
	GfxDeferredContext *list;

	if (!BACKEND_LIST_COUNT(data, index))
		return true;
	sub_14066C9C0(data, index);
	list = BACKEND_LIST(data, index);
	R_LockImmediateContext();
	ComCall<void>(dx.immediateContext, CTX_ExecuteCommandList, list->commandList, 0);
	if (r_flushAfterExecute->current.enabled)
		ComCall<void>(dx.immediateContext, CTX_Flush);
	ComCall<unsigned int>(list->commandList, UNK_Release);
	list->commandList = nullptr;
	R_UnlockImmediateContext();
	return false;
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
