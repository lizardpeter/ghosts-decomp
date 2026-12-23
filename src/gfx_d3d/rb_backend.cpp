// gfx_d3d/rb_backend.cpp (Store build)
//
// The back end's fence for a flush and its resolves (PS4 PDB gfx_d3d/rb_backend.cpp). The deferred context's command
// list finish is here by address; its original file is unknown.

#include <string.h>

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dxgi.h"
#include "gfx_d3d/r_rendercmds.h"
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
extern GfxCmdBufSourceState gfxCmdBufSourceState;
extern GfxCmdBufState gfxCmdBufState;
void R_SetRenderTarget(GfxCmdBufContext context, GfxRenderTargetId newTargetId);  // gfx_d3d/r_state.cpp
extern "C" int SetEvent(void *event);

// The frame read back instead of presented (sub_1406967E0): the staging copy, its mapped pixels and the two events
// that hand them to the thread reading them
extern void *unk_14BAD7070;               // set when the pixels are mapped
extern void *unk_14BAD7078;               // waited on before unmapping
extern ID3D11Texture2D *unk_14BAD7080;    // the staging copy, made on first use
extern void *unk_14BAD7090;               // the mapped pixels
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

// Store 14067D9A0 (name unknown): binds a render target on the back end's own state and clears what it bound:
// the colour view when flags has 4, depth and stencil (flags & 3, D3D11_CLEAR_DEPTH and _STENCIL) when the target
// has a depth view. 14067CF90 calls it under the immediate context lock, once for each surface it clears
void sub_14067D9A0(GfxRenderTargetId renderTargetId, unsigned int flags, const float *color, float depth,
                   unsigned char stencil)
{
	GfxCmdBufContext context;
	ID3D11DeviceContext *device;
	ID3D11RenderTargetView *renderTargetView;
	ID3D11DepthStencilView *depthStencilView;

	context.source = &gfxCmdBufSourceState;
	context.state = &gfxCmdBufState;
	R_SetRenderTarget(context, renderTargetId);
	device = gfxCmdBufState.prim.device;
	ComCall<void>(device, CTX_OMGetRenderTargets, 1u, &renderTargetView, &depthStencilView);
	if ((flags & 4) && renderTargetView)
		ComCall<void>(device, CTX_ClearRenderTargetView, renderTargetView, color);
	if ((flags & 3) && depthStencilView)
		ComCall<void>(device, CTX_ClearDepthStencilView, depthStencilView, flags & 3, depth, stencil);
	if (renderTargetView)
		ComCall<unsigned int>(renderTargetView, UNK_Release);
	if (depthStencilView)
		ComCall<unsigned int>(depthStencilView, UNK_Release);
}

// Store 1406967E0 (name unknown): RB_SwapBuffers' alternative to Present when 14A37D568 is set. Copies the render
// target's texture into a CPU-readable staging copy (made on first use from the texture's description), maps it,
// hands the pixels over (unk_14BAD7090, then the event unk_14BAD7070) and waits for unk_14BAD7078 before unmapping
void sub_1406967E0(ID3D11DeviceContext *context, ID3D11RenderTargetView *renderTargetView)
{
	ID3D11Texture2D *texture;
	D3D11_MAPPED_SUBRESOURCE mapped;
	D3D11_TEXTURE2D_DESC desc;

	ComCall<void>(renderTargetView, VIEW_GetResource, &texture);
	if (!unk_14BAD7080)
	{
		ComCall<void>(texture, TEX2D_GetDesc, &desc);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComCall<HRESULT>(dx.d3d11device, DEV_CreateTexture2D, &desc, (const void *)nullptr, &unk_14BAD7080);
	}
	ComCall<void>(context, CTX_CopyResource, unk_14BAD7080, texture);
	ComCall<unsigned int>(texture, UNK_Release);
	texture = nullptr;
	ComCall<HRESULT>(context, CTX_Map, unk_14BAD7080, 0u, D3D11_MAP_READ, 0u, &mapped);
	unk_14BAD7090 = mapped.pData;
	SetEvent(unk_14BAD7070);
	WaitForSingleObject(unk_14BAD7078, 0xFFFFFFFF);
	ComCall<void>(context, CTX_Unmap, unk_14BAD7080, 0u);
}

// Store 140696900 (name unknown): what RB_SwapBuffers calls instead of presenting when the frame is no longer read
// back but sub_1406968F0 says the staging copy still exists: releases it (no null check) and clears it, so the next
// read back makes a new one. Neither argument is read.
void sub_140696900(ID3D11DeviceContext *context, ID3D11RenderTargetView *renderTargetView)
{
	(void)context;
	(void)renderTargetView;
	ComCall<unsigned long>(unk_14BAD7080, UNK_Release);
	unk_14BAD7080 = nullptr;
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

// ---- the frame's end: the 2D commands and the letterbox --------------------------------------------------------

struct Material;

struct GfxCmdHeader  // xb3 PDB
{
	unsigned short id;
	unsigned short byteCount;
};

struct GfxRenderCommandExecState  // xb3 PDB
{
	const void *cmd;
};

#define BACKEND_PRESENT_DRAW_TYPE 2       // GfxBackEndIssueState::drawType: the frame is presented
#define BACKEND_DATA(offset, type) (*(const type *)((const char *)backEndData + (offset)))
#define BACKEND_DATA_OF(data, offset, type) (*(type const *)((const char *)(data) + (offset)))
#define VIEW_MODE_NONE 0
#define VIEW_MODE_2D 2
#define CODE_TEXTURE_FRAME_BUFFER 11      // GfxCmdBufInput::codeImages[11]: the frame buffer the letterbox draws
#define LETTERBOX_TOP 0.125f              // the picture covers the middle three quarters of the letterbox target
#define LETTERBOX_BOTTOM 0.875f
#define DXGI_FORMAT_R16_UINT_VALUE 57

extern const GfxBackEndData *backEndData;  // the frame the back end is drawing (set by its render thread)
extern GfxCmdBufInput gfxCmdBufInput;
extern const GfxCmdBufContext gfxCmdBufContext;  // {&gfxCmdBufSourceState, &gfxCmdBufState}
extern void (*RB_RenderCommandTable[])(GfxRenderCommandExecState *execState);
extern const float colorBlack[4];                // universal/q_shared.cpp
extern const Material *unk_14A34B568;            // the material the letterbox draws the frame buffer with
extern materialCommands_t tess;

int sub_140674590();  // the frame was issued to its end (finishReady) or aborted; parks a waiting worker otherwise
void sub_14067C580();  // the debug views (reached through the thunk 140679ED0)
void R_InitCmdBufSourceState(GfxCmdBufSourceState *source, const GfxCmdBufInput *input, unsigned int cameraView);
void sub_140679040(GfxCmdBufState *state);  // locks the immediate context for it, R_InitCmdBufState, forgets the
                                            // constant buffer contents
void R_SetRenderTargetSize(GfxCmdBufSourceState *source, GfxRenderTargetId newTargetId);
void RB_InitSceneViewport();
void R_SetGameTime(GfxCmdBufSourceState *source, float gameTime);
void RB_EndTessSurface();
void R_CmdBufSet2D(GfxCmdBufSourceState *source, const GfxViewport *viewport);
void R_SetViewportAndScissorSeparate(GfxCmdBufState *state, const GfxViewport *viewport, const GfxViewport *scissor);
void R_UpdateViewport(GfxCmdBufSourceState *source, const GfxViewport *viewport);
void RB_DrawStretchPic(const Material *material, float x, float y, float w, float h, float s0, float t0, float s1,
                       float t1, unsigned int color, GfxPrimStatsTarget statsTarget);
void R_ClearAllStreamSources(GfxCmdBufPrimState *primState);
void R_ShutdownCmdBufState(GfxCmdBufState *state);

// Store 140670450 (name unknown; R_IssueRenderCommandsEnd and the render thread call it after sub_140670A10): when
// the frame is to be presented, waits (running worker commands) until the front end has issued all of it, then, if
// it was not aborted: the debug views when any are on, and under the immediate context lock the frame's 2D commands
// on the frame buffer with game time 0. With the 4:3 letterbox on (vidConfig.letterbox4x3) the letterbox target is
// cleared to black and the frame buffer is drawn, at the frame buffer's size, over its middle three quarters. The index buffer is unbound and the
// streams cleared before the state is let go.
void sub_140670450()
{
	if (!(BACKEND_DATA(GFX_BACKEND_ISSUE_STATE, GfxBackEndIssueState).drawType & BACKEND_PRESENT_DRAW_TYPE))
		return;
	R_ProcessWorkerCmdsWithTimeout(sub_140674590, 1);
	if (!BACKEND_DATA(GFX_BACKEND_ISSUE_STATE, GfxBackEndIssueState).finishReady)
		return;
	if (BACKEND_DATA(0x150CEC, int) || BACKEND_DATA(0x150CF0, int))
		sub_14067C580();
	R_InitCmdBufSourceState(&gfxCmdBufSourceState, &gfxCmdBufInput, 0);
	gfxCmdBufSourceState.input.data = backEndData;
	R_LockImmediateContext();
	sub_140679040(&gfxCmdBufState);
	R_SetRenderTargetSize(&gfxCmdBufSourceState, R_RENDERTARGET_FRAME_BUFFER);
	R_SetRenderTarget(gfxCmdBufContext, R_RENDERTARGET_FRAME_BUFFER);
	gfxCmdBufSourceState.pixelAspect = (float)gfxCmdBufSourceState.renderTargetHeight * vidConfig.windowAspectRatio /
	                                   (float)gfxCmdBufSourceState.renderTargetWidth;
	RB_InitSceneViewport();
	R_SetGameTime(&gfxCmdBufSourceState, 0.0f);

	const void *cmds = BACKEND_DATA(0x150D10, void *);
	if (cmds)
	{
		GfxRenderCommandExecState execState;
		execState.cmd = cmds;
		while (((const GfxCmdHeader *)execState.cmd)->id)
			RB_RenderCommandTable[((const GfxCmdHeader *)execState.cmd)->id](&execState);
		if (tess.vertexCount)
			RB_EndTessSurface();
	}

	if (vidConfig.letterbox4x3)
	{
		R_SetRenderTargetSize(&gfxCmdBufSourceState, R_RENDERTARGET_LETTERBOX_FRAME_BUFFER);
		R_SetRenderTarget(gfxCmdBufContext, R_RENDERTARGET_LETTERBOX_FRAME_BUFFER);
		ID3D11DeviceContext *device = gfxCmdBufState.prim.device;
		ID3D11RenderTargetView *renderTargetView;
		ID3D11DepthStencilView *depthStencilView;
		ComCall<void>(device, CTX_OMGetRenderTargets, 1u, &renderTargetView, &depthStencilView);
		if (renderTargetView)
			ComCall<void>(device, CTX_ClearRenderTargetView, renderTargetView, colorBlack);
		if (depthStencilView)
			ComCall<void>(device, CTX_ClearDepthStencilView, depthStencilView, 3u, 0.0f, (unsigned char)0);
		if (renderTargetView)
			ComCall<unsigned int>(renderTargetView, UNK_Release);
		if (depthStencilView)
			ComCall<unsigned int>(depthStencilView, UNK_Release);

		const Material *material = unk_14A34B568;
		gfxCmdBufSourceState.input.codeImages[CODE_TEXTURE_FRAME_BUFFER] =
		    gfxRenderTargets[R_RENDERTARGET_FRAME_BUFFER].imageAndSurfaces[GFX_MSAA_STATE_OFF].image;
		GfxViewport viewport;
		viewport.x = 0;
		viewport.y = 0;
		viewport.width = gfxRenderTargets[R_RENDERTARGET_FRAME_BUFFER].width;
		viewport.height = gfxRenderTargets[R_RENDERTARGET_FRAME_BUFFER].height;
		float width = (float)gfxRenderTargets[R_RENDERTARGET_FRAME_BUFFER].width;
		float height = (float)gfxRenderTargets[R_RENDERTARGET_FRAME_BUFFER].height;
		float top = height * LETTERBOX_TOP;
		float bottom = height * LETTERBOX_BOTTOM;
		if (tess.vertexCount)
			RB_EndTessSurface();
		R_CmdBufSet2D(&gfxCmdBufSourceState, &viewport);
		R_SetViewportAndScissorSeparate(&gfxCmdBufState, &viewport, &viewport);
		R_UpdateViewport(&gfxCmdBufSourceState, &viewport);
		RB_DrawStretchPic(material, 0.0f, top, width - 0.0f, bottom - top, 0.0f, 0.0f, 1.0f, 1.0f, 0xFFFFFFFF,
		                  GFX_PRIM_STATS_CODE);
		RB_EndTessSurface();
		gfxCmdBufSourceState.flags |= GFX_SOURCE_VIEWPORT_IS_DIRTY;
		gfxCmdBufSourceState.viewMode = VIEW_MODE_NONE;
	}

	if (gfxCmdBufState.prim.indexBuffer)
	{
		gfxCmdBufState.prim.indexBuffer = nullptr;
		ComCall<void>(gfxCmdBufState.prim.device, CTX_IASetIndexBuffer, (ID3D11Buffer *)nullptr,
		              (unsigned int)DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
	R_ClearAllStreamSources(&gfxCmdBufState.prim);
	R_ShutdownCmdBufState(&gfxCmdBufState);
	if (gfxCmdBufState.prim.device == dx.immediateContext)
		R_UnlockImmediateContext();
	R_UnlockImmediateContext();
}

// ---- the frame's command lists: buffer uploads, debug views and the frame hand-over ----------------------------

struct GfxViewInfo;  // 0x52D0 in the Store build

#define BACKEND_VIEW_INFO_SIZE 0x52D0
#define BACKEND_DEBUG_VIEW_INFO 5          // the view info the third debug view flag (+0x150CFC) draws
#define REACTIVE_MOTION_CB_SIZE 0x100      // the bytes of each reactive motion constant buffer
#define STREAM_UPDATE_QUEUED 1             // unk_14A2ED208: the image streaming update is wanted
#define STREAM_UPDATE_RUNNING 2

extern const dvar_t *r_multiGPU;
extern void *volatile unk_14A37D5A0;        // the frame whose images the streaming update may touch, or NULL
extern volatile long unk_14A37D5A8;         // a spin lock over unk_14A37D5A0
extern volatile long unk_14A2ED208;         // the image streaming update's state (STREAM_UPDATE_*)
extern volatile long unk_14BACB588;         // set while another thread holds what sub_14046F660 releases
extern int unk_140BCB000;                   // 1 once the back end has handed the frame over

extern "C" long _InterlockedCompareExchange(long volatile *destination, long exchange, long comparand);
extern "C" long _InterlockedIncrement(long volatile *addend);
extern "C" long _InterlockedDecrement(long volatile *addend);
void Sys_Sleep(int msec);  // qcommon/threads.cpp

void sub_14067BAD0(GfxViewInfo *viewInfo);  // a debug view of the view info (reached through the thunk 140679EE0)
void sub_14067CB90();   // the multi-GPU clears of the debug targets
void sub_140602980();   // when unk_14A2C8470 is set: a step of the cinematic playback (name unknown)
void sub_14062CE00();   // gfx_d3d/r_image.cpp: the image streaming update
int sub_1401AAE40();    // a GFSDK library's handle (unk_1430D5C48) is set
void sub_1401AA5E0();   // its per-frame update
int sub_1401AAE60();    // another GFSDK library's handle (unk_1430D5C60) is set
void sub_1401AEF60();   // its per-frame update
void sub_14046F660();   // gives up the 0x2B critical section the render thread holds (qcommon/threads.cpp)
void sub_14046F720();   // takes it back

// The spin lock over unk_14A37D5A0 (inlined; the name is ours), taken with a compare-exchange and a zero sleep between tries
static inline void R_LockFrameImages()
{
	while (_InterlockedCompareExchange(&unk_14A37D5A8, 1, 0))
		Sys_Sleep(0);
}

// Store 140670A10 (name unknown; R_IssueRenderCommandsEnd and the render thread call it before sub_140670450): under
// the immediate context lock uploads the frame's reactive motion constants (WRITE_DISCARD maps of each buffer), then,
// when the skinned cache was used and isn't skinned by compute, copies its used part into the raw buffer. Draws the
// debug views (the one picked by +0x150CE8 or view info 5) or, with r_multiGPU, the multi-GPU clears; steps the
// cinematic, runs the image streaming update if it was queued for the previous frame, and waits for the front end to
// finish issuing. Unless the frame was aborted, it updates the GFSDK libraries, records the frame for the streaming
// update and hands the 0x2B critical section over once when another thread is waiting for it.
void sub_140670A10()
{
	const GfxBackEndData *data = backEndData;

	R_LockImmediateContext();
	for (int i = 0; i < BACKEND_DATA_OF(data, 0x150C88, int); ++i)
	{
		GfxReactiveMotionBufferState *motion = BACKEND_DATA_OF(data, 0x150C80, GfxReactiveMotionBufferState *);
		D3D11_MAPPED_SUBRESOURCE mapped;
		ComCall<HRESULT>(dx.immediateContext, CTX_Map, (ID3D11Resource *)motion->cbs[i], 0u, D3D11_MAP_WRITE_DISCARD,
		                 0u, &mapped);
		memcpy(mapped.pData, &BACKEND_DATA_OF(data, 0x150C80, GfxReactiveMotionBufferState *)
		                          ->constants[i * REACTIVE_MOTION_CB_SIZE],
		       REACTIVE_MOTION_CB_SIZE);
		ComCall<void>(dx.immediateContext, CTX_Unmap,
		              (ID3D11Resource *)BACKEND_DATA_OF(data, 0x150C80, GfxReactiveMotionBufferState *)->cbs[i], 0u);
	}
	R_UnlockImmediateContext();

	if (BACKEND_DATA_OF(data, 0x150C40, GfxVertexBufferState *)->used)
	{
		R_LockImmediateContext();
		sub_140679040(&gfxCmdBufState);
		if (!BACKEND_DATA_OF(data, 0x150C69, bool))
		{
			const GfxVertexBufferState *skinnedCache = BACKEND_DATA_OF(data, 0x150C40, GfxVertexBufferState *);
			int used = skinnedCache->used;
			int total = skinnedCache->total;
			D3D11_BOX box;
			box.left = 0;
			box.top = 0;
			box.front = 0;
			box.right = total >= used ? used : total;
			box.bottom = 1;
			box.back = 1;
			ComCall<void>(gfxCmdBufState.prim.device, CTX_CopySubresourceRegion,
			              (ID3D11Resource *)BACKEND_DATA_OF(data, 0x150C40, GfxVertexBufferState *)->rawBuffer, 0u, 0u,
			              0u, 0u, (ID3D11Resource *)BACKEND_DATA_OF(data, 0x150C40, GfxVertexBufferState *)->buffer,
			              0u, (const D3D11_BOX *)&box);
		}
		R_ShutdownCmdBufState(&gfxCmdBufState);
		if (gfxCmdBufState.prim.device == dx.immediateContext)
			R_UnlockImmediateContext();
		R_UnlockImmediateContext();
	}

	if (BACKEND_DATA_OF(data, 0x150CEC, int))
		sub_14067BAD0((GfxViewInfo *)(BACKEND_DATA_OF(data, 0x150D08, char *) +
		                              (unsigned long long)BACKEND_DATA_OF(data, 0x150CE8, unsigned int) *
		                                  BACKEND_VIEW_INFO_SIZE));
	else if (BACKEND_DATA_OF(data, 0x150CFC, int))
		sub_14067BAD0((GfxViewInfo *)(BACKEND_DATA_OF(data, 0x150D08, char *) +
		                              BACKEND_DEBUG_VIEW_INFO * BACKEND_VIEW_INFO_SIZE));
	else if (r_multiGPU->current.enabled)
		sub_14067CB90();

	sub_140602980();
	R_LockFrameImages();
	if (unk_14A37D5A0)
	{
		if (_InterlockedCompareExchange(&unk_14A2ED208, STREAM_UPDATE_RUNNING, STREAM_UPDATE_QUEUED) ==
		    STREAM_UPDATE_QUEUED)
		{
			sub_14062CE00();
			unk_14A2ED208 = 0;
		}
		unk_14A37D5A0 = nullptr;
	}
	unk_14A37D5A8 = 0;

	R_ProcessWorkerCmdsWithTimeout(sub_140674590, 1);
	if (!BACKEND_DATA_OF(data, GFX_BACKEND_ISSUE_STATE, GfxBackEndIssueState).finishReady)
		return;
	if (sub_1401AAE40())
		sub_1401AA5E0();
	if (sub_1401AAE60())
		sub_1401AEF60();
	R_LockFrameImages();
	unk_14A37D5A0 = (void *)backEndData;
	unk_14A37D5A8 = 0;
	unk_140BCB000 = 0;
	if (unk_14BACB588)
	{
		sub_14046F660();
		while (unk_14BACB588)
			Sys_Sleep(0);
		_InterlockedIncrement(&unk_14BACB588);
		sub_14046F720();
		_InterlockedDecrement(&unk_14BACB588);
	}
	unk_140BCB000 = 1;
}

// ---- The render thread (docs/frame.md, "The render thread") -----------------------------------------------------------

extern const dvar_t *r_smp_backend;
extern const dvar_t *sys_smp_allowed;
extern const dvar_t *r_scaleViewport;
extern int unk_14A37D568;
extern int unk_14BACB584;               // the render thread is in the back end's frame (its error recovery reads it)
extern GfxBackEndData *unk_14BACB590;   // the frame the render thread took last
extern unsigned long long unk_14BACB0C8;
extern float unk_14B89E2E0;             // r_scaleViewport's value for the frame being drawn
extern __declspec(thread) int unk_1408EF0E4;  // set to 0xFFFFE977 on the render thread (name unknown)

extern "C" {
__attribute__((returns_twice)) int __intrinsic_setjmp(void *buf, void *frame);
}
void *Sys_GetValue(int valueIndex);
void Sys_CheckSuspendThread();
void DB_StreamKickoff();
int sub_14046F100();                    // the render thread's wake event is set, without waiting
void sub_14046FF50();                   // waits for it, 10 ms at a time
int sub_14046F320();                    // the main thread wants the device
void sub_14046FB70();                   // the render thread runs again
void sub_14046FB80();                   // the render thread has paused
int sub_14046F570();                    // the main thread has given the device back
void sub_14046FFD0();                   // waits for that
void Sys_RenderCompleted();
void *Sys_RendererSleep();
bool R_CheckLostDevice();
void R_ProcessWorkerCmdsWithTimeout(int (*isDone)(), int timeout);
void SCR_UpdateScreen();
int sub_140693FC0();                    // the occlusion queries of the frame (rb_query)
void sub_1406029C0(int);                // the cinematic's frame (r_cinematic)
void sub_140632160();
void sub_140632190();
void RB_SwapBuffers();
void sub_140670450();
int sub_1406700D0();

// Inlined: the render thread takes the device's critical section (0x2B) back, announcing that it waits for it
static void RB_TakeDevice()
{
	_InterlockedIncrement(&unk_14BACB588);
	sub_14046F720();
	_InterlockedDecrement(&unk_14BACB588);
}

// Store 1406700D0 (name unknown): an isDone that is always 1
int sub_1406700D0()
{
	return 1;
}

// Store 1406700E0 (name unknown; inlined into sub_140674970): the back end's frame begins
void sub_1406700E0(GfxBackEndData *data)
{
	backEndData = data;
	if (((GfxBackEndIssueState *)((char *)data + GFX_BACKEND_ISSUE_STATE))->drawType & 1)
	{
		if (!unk_14A37D568)
			++r_glob.backEndFrameCount;
		if (!dx.deviceLost)
			unk_14B89E2E0 = r_scaleViewport->current.value;
		sub_140693FC0();
		sub_1406029C0(0);
		unk_14BACB0C8 = 0;
	}
}

// Store 140674970 (XB360 PDB RB_RenderCommandFrame, gfx_d3d/rb_backend.cpp:7998): one frame on the render thread: the
// back end, the frame reported done, then the present. A frame the front end never finished isn't presented.
void sub_140674970(GfxBackEndData *data)
{
	unsigned int drawType = 0;

	unk_14BACB584 = 1;
	if (!R_CheckLostDevice())
	{
		unk_14BACB584 = 0;
		Sys_RenderCompleted();
		R_ProcessWorkerCmdsWithTimeout(sub_1406700D0, 1);
		return;
	}
	sub_1406700E0(data);
	sub_140670A10();
	sub_140670450();
	const GfxBackEndIssueState *issue = (const GfxBackEndIssueState *)((const char *)backEndData + GFX_BACKEND_ISSUE_STATE);
	if (issue->finishReady)
		drawType = issue->drawType;
	backEndData = nullptr;
	unk_14BACB584 = 0;
	Sys_RenderCompleted();
	R_ProcessWorkerCmdsWithTimeout(sub_1406700D0, 1);
	if (drawType & 2)
	{
		sub_140632160();
		RB_SwapBuffers();
		sub_140632190();
	}
}

// Inlined: the frame the front end handed over, if any
static void RB_RenderHandedFrame()
{
	unk_14BACB590 = (GfxBackEndData *)Sys_RendererSleep();
	if (unk_14BACB590)
		sub_140674970(unk_14BACB590);
}

// Store 140674A80 (XB360 PDB RB_RenderThread, gfx_d3d/rb_backend.cpp:8442): the render thread. It never polls: with
// nothing to do it waits for the wake event 10 ms at a time, or between worker commands 1 ms at a time.
void RB_RenderThread(unsigned int threadContext)
{
	RB_TakeDevice();
	while (__intrinsic_setjmp(Sys_GetValue(2), __builtin_frame_address(0)))
	{
		// Com_Error on this thread: the immediate context's lock is given up as often as it was taken
		while (dx.immediateContextThreadId == GetCurrentThreadId())
			R_UnlockImmediateContext();
		if (r_glob.isRenderingRemoteUpdate)
		{
			do
			{
				Sys_CheckSuspendThread();
				sub_14046F660();
				DB_StreamKickoff();
				RB_TakeDevice();
				Sys_Sleep(1);
			} while (r_glob.remoteScreenUpdateNesting);
			r_glob.isRenderingRemoteUpdate = false;
			r_glob.screenUpdateNotify = 1;
		}
		if (unk_14BACB584)
		{
			unk_14BACB584 = 0;
			Sys_RenderCompleted();
		}
	}
	bool started = r_glob.startedRenderThread;
	unk_1408EF0E4 = (int)0xFFFFE977;
	while (!started)
	{
		sub_14046F660();
		Sys_Sleep(1);
		RB_TakeDevice();
		started = r_glob.startedRenderThread;
	}
	for (;;)
	{
		if (sys_smp_allowed->current.enabled)
			R_ProcessWorkerCmdsWithTimeout(sub_14046F100, 1);
		else
			sub_14046FF50();
		if (sub_14046F320())
		{
			// the main thread takes the device: the frame in hand first, then paused until it gives it back
			RB_RenderHandedFrame();
			++r_glob.unknown04;
			sub_14046F660();
			sub_14046FB80();
			if (sys_smp_allowed->current.enabled && r_smp_backend->current.enabled)
				R_ProcessWorkerCmdsWithTimeout(sub_14046F570, 1);
			else
				sub_14046FFD0();
			RB_TakeDevice();
			--r_glob.unknown04;
			sub_14046FB70();
		}
		if (r_glob.remoteScreenUpdateNesting)
		{
			RB_RenderHandedFrame();
			if (r_glob.remoteScreenUpdateNesting)
			{
				// the main thread is loading: the loading screen is drawn from here
				r_glob.screenUpdateNotify = 1;
				r_glob.isRenderingRemoteUpdate = true;
				do
				{
					Sys_CheckSuspendThread();
					SCR_UpdateScreen();
					sub_14046F660();
					DB_StreamKickoff();
					RB_TakeDevice();
				} while (r_glob.remoteScreenUpdateNesting);
				r_glob.isRenderingRemoteUpdate = false;
				r_glob.screenUpdateNotify = 1;
			}
		}
		RB_RenderHandedFrame();
	}
}
