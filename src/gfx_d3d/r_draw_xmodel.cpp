// gfx_d3d/r_draw_xmodel.cpp (Store build)
//
// Drawing model surfaces (PS4 PDB gfx_d3d/r_draw_xmodel.cpp). The Store build keeps the surface's stream setup out
// of line; the PS4 server inlines the same code into its R_DrawXModel* functions.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_scene.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_xsurface.h"

void R_SetStreamSource(GfxCmdBufPrimState *primState, ID3D11Buffer *vb, unsigned int vertexOffset,
                       unsigned int vertexStride, unsigned int vertexCount);  // gfx_d3d/r_draw_bsp.cpp

// Store 140622650 (name unknown): binds a model surface's index buffer (16-bit indices) if it changed and its vertex
// buffer as the only stream, as the PS4's R_DrawXModelRigidSurfInternal (r_draw_xmodel.cpp:602) does inline
void sub_140622650(GfxCmdBufPrimState *primState, const XSurface *surf)
{
	if (primState->indexBuffer != surf->indexBuffer)
	{
		primState->indexBuffer = surf->indexBuffer;
		ComCall<void>(primState->device, CTX_IASetIndexBuffer, surf->indexBuffer, DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
	R_SetStreamSource(primState, surf->vb0, 0, XSurfaceGetVert0Size(surf), surf->vertCount);
}

// ---- the subdivided rigid model draws (Store only) ------------------------------------------------------------------
//
// The PC build draws a rigid model surface's pieces subdivided: each subdivision level of the surface, then each
// piece's regular patches in that level, with the piece's world matrix in dx.precompiledConstantBuffer on the vertex,
// hull and domain stages. They follow the PS4's R_DrawXModel*NoPrepass* (r_draw_xmodel.cpp), which draw the pieces'
// triangles; their names are unknown.

extern const __m128 g_keepXYZ;  // universal/com_vector4_const.cpp
extern GfxWorldDraw *g_worldDraw;  // gfx_d3d/r_init.cpp

void R_DrawIndexedPrimitive(GfxCmdBufPrimState *primState, const GfxDrawPrimArgs *args);
void R_SetModelLightingCoords(unsigned int handle, float *out);  // gfx_d3d/r_model_lighting.cpp
unsigned int sub_1401B60D0(const XSurface *surf, int level);  // the last subdivision level to draw
void sub_1401B6FB0(GfxCmdBufPrimState *primState, const XSurface *surf, unsigned int lod);
void sub_1401B5F70(GfxDrawPrimArgs *args, const XSurface *surf, unsigned int lod);  // the level's primitive count
void sub_1401B6EB0(GfxCmdBufPrimState *primState, const XSurface *surf, unsigned int lod,
                   const GfxStaticModelDrawInst *smodelDrawInst);
void sub_1401B6260(GfxCmdBufContext context, const XSurface *surf, unsigned int lod, unsigned char maxLod,
                   int indexOffset);

static const __m128 g_one = {1.0f, 1.0f, 1.0f, 1.0f};
static const __m128 g_unit = {0.0f, 0.0f, 0.0f, 1.0f};

// The piece's world matrix, scaled, as columns: the quaternion's rotation matrix (as DirectXMath's
// XMMatrixRotationQuaternion builds it) times the scale, the origin as the last row, transposed
static inline void R_GetScaledPlacementWorldMat(const GfxPlacement *placement, __m128 scale, vector4 *worldMat)
{
	__m128 quat, quat2, quatSq, v0, v1, r0, r1, r2, axisX, axisY, axisZ, origin, t0, t1, t2, t3;

	quat = _mm_loadu_ps(placement->quat);
	quat2 = _mm_add_ps(quat, quat);
	quatSq = _mm_mul_ps(quat2, quat);
	r0 = _mm_and_ps(g_one, g_keepXYZ);
	r0 = _mm_sub_ps(r0, _mm_and_ps(_mm_shuffle_ps(quatSq, quatSq, _MM_SHUFFLE(3, 0, 0, 1)), g_keepXYZ));
	r0 = _mm_sub_ps(r0, _mm_and_ps(_mm_shuffle_ps(quatSq, quatSq, _MM_SHUFFLE(3, 1, 2, 2)), g_keepXYZ));
	v0 = _mm_mul_ps(_mm_shuffle_ps(quat2, quat2, _MM_SHUFFLE(3, 2, 1, 2)), _mm_shuffle_ps(quat, quat, _MM_SHUFFLE(3, 1, 0, 0)));
	v1 = _mm_mul_ps(_mm_shuffle_ps(quat2, quat2, _MM_SHUFFLE(3, 0, 2, 1)), _mm_shuffle_ps(quat, quat, _MM_SHUFFLE(3, 3, 3, 3)));
	r1 = _mm_add_ps(v1, v0);
	r2 = _mm_sub_ps(v0, v1);
	v0 = _mm_shuffle_ps(r1, r2, _MM_SHUFFLE(1, 0, 2, 1));
	v0 = _mm_shuffle_ps(v0, v0, _MM_SHUFFLE(1, 3, 2, 0));
	v1 = _mm_shuffle_ps(r1, r2, _MM_SHUFFLE(2, 2, 0, 0));
	v1 = _mm_shuffle_ps(v1, v1, _MM_SHUFFLE(2, 0, 2, 0));
	axisX = _mm_shuffle_ps(r0, v0, _MM_SHUFFLE(1, 0, 3, 0));
	axisX = _mm_mul_ps(_mm_shuffle_ps(axisX, axisX, _MM_SHUFFLE(1, 3, 2, 0)), scale);
	axisY = _mm_shuffle_ps(r0, v0, _MM_SHUFFLE(3, 2, 3, 1));
	axisY = _mm_mul_ps(_mm_shuffle_ps(axisY, axisY, _MM_SHUFFLE(1, 3, 0, 2)), scale);
	axisZ = _mm_mul_ps(_mm_shuffle_ps(v1, r0, _MM_SHUFFLE(3, 2, 1, 0)), scale);
	origin = _mm_add_ps(_mm_and_ps(_mm_loadu_ps(placement->origin), g_keepXYZ), g_unit);
	t0 = _mm_shuffle_ps(axisX, axisY, _MM_SHUFFLE(1, 0, 1, 0));
	t1 = _mm_shuffle_ps(axisZ, origin, _MM_SHUFFLE(1, 0, 1, 0));
	t2 = _mm_shuffle_ps(axisX, axisY, _MM_SHUFFLE(3, 2, 3, 2));
	t3 = _mm_shuffle_ps(axisZ, origin, _MM_SHUFFLE(3, 2, 3, 2));
	worldMat->x = _mm_shuffle_ps(t0, t1, _MM_SHUFFLE(2, 0, 2, 0));
	worldMat->y = _mm_shuffle_ps(t0, t1, _MM_SHUFFLE(3, 1, 3, 1));
	worldMat->z = _mm_shuffle_ps(t2, t3, _MM_SHUFFLE(2, 0, 2, 0));
	worldMat->w = _mm_shuffle_ps(t2, t3, _MM_SHUFFLE(3, 1, 3, 1));
}

// What one of the draws does besides the world matrix
enum RigidSubdivDraw
{
	RIGID_SUBDIV_UNLIT,          // the group may span entities with the same material inputs
	RIGID_SUBDIV_UNLIT_NO_ENT,   // the group is one material: entities are not looked at
	RIGID_SUBDIV_LIT,            // and the reflection probe (slot 1) and the model's lighting coordinates
	RIGID_SUBDIV_AMBIENT,        // and the model's ambient colour
};

// The shared body: the PC build has one copy for each
static inline void R_DrawXModelRigidSubdiv(GfxXModelDrawStream *drawStream, GfxCmdBufContext context,
                                           RigidSubdivDraw draw)
{
	GfxDrawSurfIter *drawSurfIter;
	const GfxBackEndData *data;
	GfxCmdBufPrimState *primState;
	ID3D11DeviceContext *device;
	ID3D11DeviceContext *probeDevice;
	const GfxTexture *reflectionProbeTextures;
	const GfxTexture *reflectionProbeTexture;
	const GfxTexture *texture;
	GfxDrawSurf drawSurf;
	unsigned long long groupMask;
	unsigned long long firstMasked;
	unsigned long long firstSecondWord;
	const GfxModelRigidSurface *modelSurf;
	unsigned int gfxEntIndex;
	unsigned int renderFlags;
	float materialTime;
	unsigned int genericMaterialData;
	const GfxEntity *gfxEnt;
	const XSurface *surf;
	__m128 scale;
	unsigned char maxLod;
	unsigned int lod;
	int indexOffset;
	unsigned int childCount;
	const GfxModelRigidChildSurface *child;
	const XSurfaceSubdivLevel *level;
	const XSurfaceSubdivRigidVertList *list;
	int patchCount;
	int remainingPatches;
	GfxDrawPrimArgs args;
	ID3D11Buffer *constantBuffer;
	D3D11_MAPPED_SUBRESOURCE mapped;
	GfxPrecompiledConstants constants;  // the lighting is left as it was unless the draw sets it (bug B0087)

	drawSurfIter = drawStream->drawSurfIter;
	data = drawStream->data;
	primState = &context.state->prim;
	reflectionProbeTexture = nullptr;
	reflectionProbeTextures = nullptr;
	probeDevice = nullptr;
	if (draw == RIGID_SUBDIV_LIT)
	{
		reflectionProbeTexture = drawStream->reflectionProbeTexture;
		probeDevice = primState->device;
		reflectionProbeTextures = g_worldDraw->reflectionProbeTextures;
	}
	drawSurf = *drawSurfIter->current;
	firstSecondWord = drawSurf.packed[1];
	groupMask = draw == RIGID_SUBDIV_LIT ? 0xFFFFFFFFFF000000ull : 0xFFFFFFFFC1000000ull;
	firstMasked = drawSurf.packed[0] & groupMask;
	modelSurf = (const GfxModelRigidSurface *)(BACKEND_SURFS_BUFFER(data) + 4 * DRAWSURF_OBJECT_ID(drawSurf));
	gfxEntIndex = renderFlags = genericMaterialData = 0;
	materialTime = 0.0f;
	if (draw != RIGID_SUBDIV_UNLIT_NO_ENT)
	{
		gfxEntIndex = modelSurf->base.gfxEntIndex;
		if (gfxEntIndex)
		{
			gfxEnt = &BACKEND_GFX_ENTS(data)[gfxEntIndex];
			materialTime = gfxEnt->materialTime;
			renderFlags = gfxEnt->renderFlags & 0x200F;
			genericMaterialData = gfxEnt->genericMaterialData;
		}
	}
	for (;;)
	{
		surf = modelSurf->xsurf;
		scale = _mm_set1_ps(modelSurf->scale);
		maxLod = (unsigned char)sub_1401B60D0(surf, modelSurf->base.subdivLevel);
		indexOffset = modelSurf->subdivIndexOffset;
		lod = 0;
		do
		{
			sub_1401B6FB0(primState, surf, lod);
			sub_1401B5F70(&args, surf, lod);
			if (args.primCount)
			{
				sub_1401B6EB0(primState, surf, lod, nullptr);
				if (draw == RIGID_SUBDIV_LIT)
				{
					if (drawStream->customSamplerFlags & 1)
					{
						texture = &reflectionProbeTextures[DRAWSURF_REFLECTION_PROBE_INDEX(drawSurf)];
						if (reflectionProbeTexture != texture)
						{
							reflectionProbeTexture = texture;
							ComCall<void>(probeDevice, CTX_PSSetShaderResources, 1u, 1u, &texture->shaderView);
						}
					}
					R_SetModelLightingCoords(modelSurf->base.lightingHandle, (float *)&constants.lighting);
				}
				if (draw == RIGID_SUBDIV_AMBIENT)
					constants.lighting = _mm_loadu_ps(modelSurf->base.ambientColor);
				childCount = -3 - modelSurf->base.skinnedCachedOffset;
				for (child = modelSurf->children; childCount; ++child, --childCount)
				{
					level = &surf->subdiv->levels[lod];
					if (child->subdivRigidVertList == -1)
					{
						patchCount = (int)level->regularPatchCount;
						args.baseIndex = 0;
					}
					else
					{
						list = &((const XSurfaceSubdivRigidVertList *)level->rigidVertLists)[child->subdivRigidVertList];
						patchCount = list->regularPatchCount;
						remainingPatches = (int)level->regularPatchCount - list->regularPatchOffset;
						args.baseIndex = 16 * list->regularPatchOffset;
						if (patchCount >= remainingPatches)
							patchCount = remainingPatches;
					}
					args.primCount = patchCount;
					args.vertIndexBase = 0;
					if (!patchCount)
						continue;
					sub_1401B6260(context, surf, lod, maxLod, indexOffset);
					constantBuffer = dx.precompiledConstantBuffer;
					indexOffset += 4 * patchCount;
					R_GetScaledPlacementWorldMat(&child->placement, scale, &constants.worldMat);
					device = primState->device;
					if (primState->perPrimVSPSConstantBuffer != constantBuffer)
					{
						primState->perPrimVSPSConstantBuffer = constantBuffer;
						ComCall<void>(device, CTX_VSSetConstantBuffers, 0u, 1u, &constantBuffer);
					}
					if (primState->perPrimHSDSConstantBuffer != constantBuffer)
					{
						primState->perPrimHSDSConstantBuffer = constantBuffer;
						ComCall<void>(device, CTX_HSSetConstantBuffers, 0u, 1u, &constantBuffer);
						ComCall<void>(device, CTX_DSSetConstantBuffers, 0u, 1u, &constantBuffer);
					}
					ComCall<HRESULT>(device, CTX_Map, (ID3D11Resource *)constantBuffer, 0u, D3D11_MAP_WRITE_DISCARD, 0u,
					                 &mapped);
					*(GfxPrecompiledConstants *)mapped.pData = constants;
					ComCall<void>(device, CTX_Unmap, (ID3D11Resource *)constantBuffer, 0u);
					R_DrawIndexedPrimitive(primState, &args);
				}
			}
			++lod;
		} while (lod <= maxLod);
		++drawSurfIter->current;
		if (drawSurfIter->current == drawSurfIter->end)
			break;
		drawSurf = *drawSurfIter->current;
		if (drawSurf.packed[1] != firstSecondWord || (drawSurf.packed[0] & groupMask) != firstMasked)
			break;
		modelSurf = (const GfxModelRigidSurface *)(BACKEND_SURFS_BUFFER(data) + 4 * DRAWSURF_OBJECT_ID(drawSurf));
		if (draw != RIGID_SUBDIV_UNLIT_NO_ENT && DRAWSURF_HAS_GFX_ENT_INDEX(drawSurf)
		    && modelSurf->base.gfxEntIndex != gfxEntIndex)
		{
			gfxEnt = &BACKEND_GFX_ENTS(data)[modelSurf->base.gfxEntIndex];
			if ((gfxEnt->renderFlags & 0x200F) != renderFlags || gfxEnt->materialTime != materialTime
			    || gfxEnt->genericMaterialData != genericMaterialData)
				break;
		}
	}
	if (draw == RIGID_SUBDIV_LIT)
		drawStream->reflectionProbeTexture = reflectionProbeTexture;
}

// Store 14061D820 (name unknown): the subdivided R_DrawXModelUnlitNoPrepass
void sub_14061D820(GfxXModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawXModelRigidSubdiv(drawStream, context, RIGID_SUBDIV_UNLIT);
}

// Store 14061DCE0 (name unknown): the subdivided R_DrawXModelUnlitNoPrepassNoGfxEnt
void sub_14061DCE0(GfxXModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawXModelRigidSubdiv(drawStream, context, RIGID_SUBDIV_UNLIT_NO_ENT);
}

// Store 14061D2B0 (name unknown): the subdivided R_DrawXModelLitNoPrepass
void sub_14061D2B0(GfxXModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawXModelRigidSubdiv(drawStream, context, RIGID_SUBDIV_LIT);
}

// Store 14061E0D0 (name unknown): the subdivided R_DrawXModelAmbientNoPrepass
void sub_14061E0D0(GfxXModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawXModelRigidSubdiv(drawStream, context, RIGID_SUBDIV_AMBIENT);
}
