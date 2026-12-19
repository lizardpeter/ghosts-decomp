// gfx_vk/vk_cmdlist.h: the commands each of the engine's device contexts records.
//
// The engine draws through one immediate context (the render thread's) and a deferred context per worker; the
// workers' lists are executed on the immediate one (ExecuteCommandList), and the frame ends with a present. In the
// Vulkan build every context is a command list: what a device-layer function does is recorded with everything it
// needs taken at that moment (a buffer's current copy, data written for an update, the view's image and range),
// and the render thread replays the immediate list into the frame's Vulkan command buffer through GfxDevice when the
// frame is presented, or earlier when the engine waits for the GPU. A worker's list is appended where it is
// executed. Recording needs no Vulkan call and no shared state but the upload ring, so any thread records into its
// own context's list, as Direct3D's deferred contexts allow.
#pragma once

#include "vk_objects.h"

struct GfxVkCmdList;

GfxVkCmdList *GfxVkCmdList_Create();
void GfxVkCmdList_Destroy(GfxVkCmdList *list);
bool GfxVkCmdList_Empty(const GfxVkCmdList *list);

// ---- what the device-layer functions record -----------------------------------------------------------------
// Render targets: views of textures (or the back buffer); null entries and a null depth view are unbound.
void GfxVkCmd_SetTargets(GfxVkCmdList *list, u32 count, GfxVkViewObject *const *color, GfxVkViewObject *depth);
void GfxVkCmd_ClearColor(GfxVkCmdList *list, GfxVkViewObject *view, const float *rgba);
void GfxVkCmd_ClearDepthStencil(GfxVkCmdList *list, GfxVkViewObject *view, u32 flags, float depth, u8 stencil);
void GfxVkCmd_SetViewport(GfxVkCmdList *list, float x, float y, float width, float height, float minDepth,
	float maxDepth);
void GfxVkCmd_SetScissor(GfxVkCmdList *list, int left, int top, int right, int bottom);
// Null objects take the default states (Direct3D's defaults when a null state object is bound).
void GfxVkCmd_SetBlend(GfxVkCmdList *list, GfxVkBlendObject *blend);
void GfxVkCmd_SetDepthStencil(GfxVkCmdList *list, GfxVkDepthStencilObject *depthStencil, u32 stencilRef);
void GfxVkCmd_SetRasterizer(GfxVkCmdList *list, GfxVkRasterizerObject *rasterizer);
void GfxVkCmd_SetShader(GfxVkCmdList *list, GfxVkStage stage, GfxVkShaderObject *shader);
void GfxVkCmd_SetInputLayout(GfxVkCmdList *list, GfxVkInputLayoutObject *layout);
// D3D11_PRIMITIVE_TOPOLOGY: 1 points, 2 lines, 3 line strip, 4 triangles, 5 triangle strip, 33-64 patch lists.
void GfxVkCmd_SetTopology(GfxVkCmdList *list, u32 topology);
void GfxVkCmd_SetVertexBuffer(GfxVkCmdList *list, u32 slot, GfxVkBufferObject *buffer, u32 stride, u32 offset);
// format: DXGI_FORMAT_R16_UINT (57) or R32_UINT (42)
void GfxVkCmd_SetIndexBuffer(GfxVkCmdList *list, GfxVkBufferObject *buffer, u32 format, u32 offset);
void GfxVkCmd_SetConstantBuffer(GfxVkCmdList *list, GfxVkStage stage, u32 slot, GfxVkBufferObject *buffer);
void GfxVkCmd_SetSampler(GfxVkCmdList *list, GfxVkStage stage, u32 slot, GfxVkSamplerObject *sampler);
void GfxVkCmd_SetShaderResource(GfxVkCmdList *list, GfxVkStage stage, u32 slot, GfxVkViewObject *view);
void GfxVkCmd_SetUnorderedAccess(GfxVkCmdList *list, GfxVkStage stage, u32 slot, GfxVkViewObject *view);
void GfxVkCmd_Draw(GfxVkCmdList *list, u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance);
void GfxVkCmd_DrawIndexed(GfxVkCmdList *list, u32 indexCount, u32 instanceCount, u32 firstIndex, int baseVertex,
	u32 firstInstance);
void GfxVkCmd_Dispatch(GfxVkCmdList *list, u32 x, u32 y, u32 z);

// Resources. An update's data is copied when it is recorded.
void GfxVkCmd_UpdateBuffer(GfxVkCmdList *list, GfxVkBufferObject *buffer, u32 offset, const void *data, u32 size);
void GfxVkCmd_UpdateTexture(GfxVkCmdList *list, GfxVkTextureObject *texture, u32 subresource, const u32 *box,
	const void *data, u32 rowPitch, u32 slicePitch);  // box: left, top, front, right, bottom, back, or null
// A dynamic texture's CPU copy (written while mapped) into its image.
void GfxVkCmd_UploadMapped(GfxVkCmdList *list, GfxVkTextureObject *texture, u32 subresource);
void GfxVkCmd_CopyResource(GfxVkCmdList *list, GfxVkObject *dst, GfxVkObject *src);
void GfxVkCmd_CopySubresourceRegion(GfxVkCmdList *list, GfxVkObject *dst, u32 dstSubresource, u32 x, u32 y, u32 z,
	GfxVkObject *src, u32 srcSubresource, const u32 *box);
void GfxVkCmd_Resolve(GfxVkCmdList *list, GfxVkTextureObject *dst, u32 dstSubresource, GfxVkTextureObject *src,
	u32 srcSubresource);
void GfxVkCmd_GenerateMips(GfxVkCmdList *list, GfxVkViewObject *view);

// Queries: an event query's End marks it with the frame it was recorded in. An occlusion query (or predicate) counts
// the samples that pass between its Begin and End, in a query of the frame slot's occlusion pool; its result is
// readable once the submission with its End has finished, and is kept in the query when the slot's pool is reused.
void GfxVkCmd_BeginQuery(GfxVkCmdList *list, GfxVkQueryObject *query);
void GfxVkCmd_EndQuery(GfxVkCmdList *list, GfxVkQueryObject *query);
// A query being destroyed: the pool forgets it.
void GfxVkQuery_Forget(GfxVkQueryObject *query);
// Whether the query's result is there (Direct3D's GetData returning S_OK), and the result.
bool GfxVkQuery_GetData(GfxVkQueryObject *query, u64 *result);
// Waits until it is: the frame recorded so far is submitted if the query's End is in it (a wait for the GPU in
// mid-frame, as the engine's fences make with GetData in a loop).
void GfxVkQuery_Wait(GfxVkCmdList *immediate, GfxVkQueryObject *query);
// Waits until the copy into a staging texture's readback buffer has been done (before a Map for reading).
void GfxVkTexture_WaitReadback(GfxVkCmdList *immediate, GfxVkTextureObject *texture);
// The same for a staging buffer: a Map that reads waits for the copies into it (Direct3D's Map(READ) does).
void GfxVkBuffer_WaitReadback(GfxVkCmdList *immediate, GfxVkBufferObject *buffer);

// Appends a worker's list (ExecuteCommandList). The worker's list is left empty, ready to record again.
void GfxVkCmd_Execute(GfxVkCmdList *list, GfxVkCmdList *worker);
// Clears the bindings a context keeps (ClearState, and FinishCommandList(FALSE) for a worker's).
void GfxVkCmd_ClearState(GfxVkCmdList *list);
// A dynamic buffer given new memory by a Map(WRITE_DISCARD), at its Unmap: the list's bindings that name it are
// recorded again, so the draws after it see the new contents through them, as Direct3D's do.
void GfxVkCmd_BufferRenamed(GfxVkCmdList *list, GfxVkBufferObject *buffer);
// A dynamic constant buffer's Map(WRITE_DISCARD) through a context: new memory in this frame's ring, the context's
// own (Direct3D renames per context); its Unmap keeps the contents as the buffer's last and records the context's
// bindings of it again.
void *GfxVkCmd_MapConstants(GfxVkCmdList *list, GfxVkBufferObject *buffer);
void GfxVkCmd_UnmapConstants(GfxVkCmdList *list, GfxVkBufferObject *buffer);
// A buffer being destroyed: no list keeps it as bound.
void GfxVkCmdList_ForgetBuffer(const GfxVkBufferObject *buffer);

// ---- the frame ----------------------------------------------------------------------------------------------
// Replays the immediate list into the frame being recorded and empties it.
void GfxVkFrame_Flush(GfxVkCmdList *immediate);
// Flushes, submits and presents the frame, then begins the next (which waits for the GPU to finish the frame
// GFXVK_FRAMES before it and destroys what was released by then). False with GfxVk_SetError on a device error.
bool GfxVkFrame_Present(GfxVkCmdList *immediate);
// The image Present copies onto the swap chain image (the engine's back buffer, vk_engine.cpp), or null for none.
void GfxVkFrame_SetPresentImage(GfxVkImage *image);
// Starts the first frame (after GfxVk_Init).
void GfxVkFrame_Start();
// The device the frame is replayed through (its statistics, and tests).
GfxDevice *GfxVkFrame_Device();
