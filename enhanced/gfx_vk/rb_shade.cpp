// enhanced/gfx_vk/rb_shade.cpp: gfx_d3d/rb_shade.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/rb_shade.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_state.h"

int R_SetIndexData(GfxCmdBufPrimState *primState, const unsigned short *indices, int triCount);
int R_SetVertexData(GfxCmdBufState *state, const void *data, int vertexCount, int vertexSize);
void R_SetupPass(GfxCmdBufContext context, unsigned int passIndex);
void R_UpdateVertexDecl(GfxCmdBufState *state);
void sub_14065D5A0(GfxCmdBufContext context);  // one of R_SetupPass{Vertex,Pixel,CriticalPixel}ShaderArgs
void R_SetupPassPerObjectArgs(GfxCmdBufContext context);
void R_SetupPassPerPrimArgs(GfxCmdBufContext context);
void R_DrawIndexedPrimitive(GfxCmdBufPrimState *primState, const GfxDrawPrimArgs *args);
void R_GetViewport(const GfxCmdBufSourceState *source, GfxViewport *viewport);
void R_UpdateViewport(GfxCmdBufSourceState *source, const GfxViewport *viewport);
void R_SetViewportAndScissorSeparate(GfxCmdBufState *state, const GfxViewport *viewport, const GfxViewport *scissor);

extern GfxCmdBufSourceState gfxCmdBufSourceState;
extern GfxCmdBufState gfxCmdBufState;
extern const GfxCmdBufContext gfxCmdBufContext;  // {&gfxCmdBufSourceState, &gfxCmdBufState}

#define TESS_VERTEX_SIZE 0x20  // GfxVertex

#include "vk_engine.h"

// Store 14068D420 (xb3 PDB gfx_d3d/rb_shade.cpp:321): uploads the tess vertices to the dynamic vertex buffer (from
// its start again when they don't fit) and draws them with every pass of the current technique
void R_DrawTessTechnique(GfxCmdBufContext context, const GfxDrawPrimArgs *args)
{
	GfxVertexBufferState *vb = gfxBuf.dynamicVertexBuffer;
	GfxCmdBufState *state = context.state;
	const MaterialTechnique *technique = state->technique;
	if (vb->total < (int)(vb->used + tess.vertexCount * TESS_VERTEX_SIZE))
		vb->used = 0;
	int offset = R_SetVertexData(state, &tess, tess.vertexCount, TESS_VERTEX_SIZE);
	ID3D11Buffer *buffer = vb->buffer;
	for (unsigned int passIndex = 0; passIndex < technique->passCount; passIndex++)
	{
		R_SetupPass(context, passIndex);
		R_UpdateVertexDecl(state);
		sub_14065D5A0(context);
		R_SetStreams(&state->prim, buffer, (unsigned int)offset, TESS_VERTEX_SIZE);
		R_SetupPassPerObjectArgs(context);
		R_SetupPassPerPrimArgs(context);
		R_DrawIndexedPrimitive(&state->prim, args);
	}
}
#endif
