// gfx_d3d/rb_tess.cpp (Store build)
//
// Drawing tessellated surface lists (PS4 PDB gfx_d3d/rb_tess.cpp). The Store build keeps the skinned model draw's
// per-surface body out of line.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_xsurface.h"

void R_SetStreamSource(GfxCmdBufPrimState *primState, ID3D11Buffer *vb, unsigned int vertexOffset,
                       unsigned int vertexStride, unsigned int vertexCount);  // gfx_d3d/r_draw_bsp.cpp
void R_DrawIndexedPrimitive(GfxCmdBufPrimState *primState, const GfxDrawPrimArgs *args);

struct DObjAnimMat;

// A model surface skinned into the frame's skinned vertex cache (PS4 PDB GfxModelBaseSurface and
// GfxModelSkinnedSurface; the Store build's xsurf is at the same +0x28)
struct GfxModelBaseSurface
{
	int skinnedCachedOffset;  // byte offset of the surface's vertices in the skinned cache
	unsigned short gfxEntIndex;
	unsigned short lightingHandle;
	DObjAnimMat *modelBasePoseMat;
	unsigned char modelBoneIndex;
	unsigned char modelBoneCount;
	float ambientColor[4];
	unsigned short motionblurSurf;
};

struct GfxModelSkinnedSurface
{
	GfxModelBaseSurface base;
	const XSurface *xsurf;
};
static_assert(__builtin_offsetof(GfxModelSkinnedSurface, xsurf) == 0x28, "GfxModelSkinnedSurface");

// The back end data's skinned cache vertex buffer (R_ToggleSmpFrame points it at this frame's pool entry), and
// whether the frame skins with compute shaders (r_useComputeSkinning, or r_subdiv with async compute), which fill the
// buffer's raw twin
#define BACKEND_SKINNED_CACHE_VB(data) (*(GfxVertexBufferState *const *)((const char *)(data) + 0x150C40))
#define BACKEND_COMPUTE_SKINNING(data) (*((const bool *)(data) + 0x150C69))

// Store 14068FA60 (name unknown): draws one skinned model surface from the skinned cache, as the PS4's
// R_TessXModelSkinnedDrawSurfList (rb_tess.cpp:1921) does inline: the surface's index buffer if it changed, the
// cache (its raw buffer when the frame skins with compute shaders) as the only stream at the surface's offset, then its
// triangles
void sub_14068FA60(GfxCmdBufContext context, const GfxModelSkinnedSurface *modelSurf)
{
	GfxCmdBufPrimState *primState;
	ID3D11Buffer *indexBuffer;
	const GfxVertexBufferState *skinnedCacheVb;
	GfxDrawPrimArgs args;
	int skinnedCachedOffset;

	primState = &context.state->prim;
	skinnedCachedOffset = modelSurf->base.skinnedCachedOffset;
	indexBuffer = modelSurf->xsurf->indexBuffer;
	args.primCount = modelSurf->xsurf->triCount;
	args.baseIndex = 0;
	args.vertIndexBase = 0;
	if (primState->indexBuffer != indexBuffer)
	{
		primState->indexBuffer = indexBuffer;
		ComCall<void>(primState->device, CTX_IASetIndexBuffer, indexBuffer, (unsigned int)DXGI_FORMAT_R16_UINT_VALUE,
		              0u);
	}
	skinnedCacheVb = BACKEND_SKINNED_CACHE_VB(context.source->input.data);
	R_SetStreamSource(primState,
	                  BACKEND_COMPUTE_SKINNING(context.source->input.data) ? skinnedCacheVb->rawBuffer
	                                                                        : skinnedCacheVb->buffer,
	                  skinnedCachedOffset, 0x20, 0xFFFF);
	R_DrawIndexedPrimitive(primState, &args);
}
