// enhanced/gfx_vk/r_draw_xmodel.cpp: gfx_d3d/r_draw_xmodel.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/r_draw_xmodel.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_scene.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_xsurface.h"

void R_SetStreamSource(GfxCmdBufPrimState *primState, ID3D11Buffer *vb, unsigned int vertexOffset,
                       unsigned int vertexStride, unsigned int vertexCount);  // gfx_d3d/r_draw_bsp.cpp

#include "vk_engine.h"

// Store 140622650 (name unknown): binds a model surface's index buffer (16-bit indices) if it changed and its vertex
// buffer as the only stream, as the PS4's R_DrawXModelRigidSurfInternal (r_draw_xmodel.cpp:602) does inline
void sub_140622650(GfxCmdBufPrimState *primState, const XSurface *surf)
{
	if (primState->indexBuffer != surf->indexBuffer)
	{
		primState->indexBuffer = surf->indexBuffer;
		GfxVkCmd_SetIndexBuffer(VkList(primState->device), VkBufferOf(surf->indexBuffer), DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
	R_SetStreamSource(primState, surf->vb0, 0, XSurfaceGetVert0Size(surf), surf->vertCount);
}

// ---- the rigid model draws ----------------------------------------------------------------------------------------
//
// A rigid model surface is drawn piece by piece, each piece's world matrix in dx.precompiledConstantBuffer, over a run
// of draw surfaces that share the material inputs. The PC build has three forms of each of the PS4's
// R_DrawXModel{Unlit,UnlitNoGfxEnt,Lit,Ambient}NoPrepass (r_draw_xmodel.cpp): the pieces' triangles (the PS4 names),
// the faces of a subdivision level from the subdivision cache, and every subdivision level's regular patches
// tessellated on the hull and domain stages (the last two Store only, names unknown).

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
enum RigidDraw
{
	RIGID_DRAW_UNLIT,          // the group may span entities with the same material inputs
	RIGID_DRAW_UNLIT_NO_ENT,   // the group is one material: entities are not looked at
	RIGID_DRAW_LIT,            // and the reflection probe (slot 1) and the model's lighting coordinates
	RIGID_DRAW_AMBIENT,        // and the model's ambient colour
};

// Where a piece's primitives come from in the triangle and subdivision-cache draws
enum RigidPieces
{
	RIGID_PIECES_TRIANGLES,    // the surface's triangles: the piece's rigid vertex list's
	RIGID_PIECES_SUBDIV_FACES,  // the last subdivision level's faces (2 triangles each): the piece's list's in it
};

void sub_1401B7020(GfxCmdBufPrimState *primState, const XSurface *surf, int lod,
                   const GfxStaticModelDrawInst *smodelDrawInst);  // binds a subdivision level's faces and vertices

// The triangle and subdivision-cache draws' shared body: the PC build has one copy for each. groupMask is the part of
// a draw surface's first word the group shares; clearUnusedProbe drops the cached reflection probe when the pass
// samples none (the triangle draw only)
static inline void R_DrawXModelRigidPieces(GfxXModelDrawStream *drawStream, GfxCmdBufState *state, RigidDraw draw,
                                           RigidPieces pieces, unsigned long long groupMask, bool clearUnusedProbe)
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
	unsigned int childCount;
	const GfxModelRigidChildSurface *child;
	const XRigidVertList *rigidVertList;
	const XSurfaceSubdivLevel *level;
	const XSurfaceSubdivRigidVertList *list;
	GfxDrawPrimArgs args;
	ID3D11Buffer *constantBuffer;
	D3D11_MAPPED_SUBRESOURCE mapped;
	GfxPrecompiledConstants constants;  // the lighting is left as it was unless the draw sets it (bug B0087)

	drawSurfIter = drawStream->drawSurfIter;
	data = drawStream->data;
	primState = &state->prim;
	reflectionProbeTexture = nullptr;
	reflectionProbeTextures = nullptr;
	probeDevice = nullptr;
	if (draw == RIGID_DRAW_LIT)
	{
		reflectionProbeTexture = drawStream->reflectionProbeTexture;
		probeDevice = primState->device;
		reflectionProbeTextures = g_worldDraw->reflectionProbeTextures;
	}
	drawSurf = *drawSurfIter->current;
	firstSecondWord = drawSurf.packed[1];
	firstMasked = drawSurf.packed[0] & groupMask;
	modelSurf = (const GfxModelRigidSurface *)(BACKEND_SURFS_BUFFER(data) + 4 * DRAWSURF_OBJECT_ID(drawSurf));
	gfxEntIndex = renderFlags = genericMaterialData = 0;
	materialTime = 0.0f;
	if (draw != RIGID_DRAW_UNLIT_NO_ENT)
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
		maxLod = 0;
		if (pieces == RIGID_PIECES_TRIANGLES)
		{
			sub_140622650(primState, surf);
		}
		else
		{
			maxLod = (unsigned char)sub_1401B60D0(surf, modelSurf->base.subdivLevel);
			sub_1401B7020(primState, surf, maxLod, nullptr);
		}
		scale = _mm_set1_ps(modelSurf->scale);
		if (draw == RIGID_DRAW_LIT)
		{
			if (drawStream->customSamplerFlags & 1)
			{
				texture = &reflectionProbeTextures[DRAWSURF_REFLECTION_PROBE_INDEX(drawSurf)];
				if (reflectionProbeTexture != texture)
				{
					VkSetShaderResources(probeDevice, GFXVK_PS, 1u, 1u, &texture->shaderView);
					reflectionProbeTexture = texture;
				}
			}
			else if (clearUnusedProbe)
			{
				reflectionProbeTexture = nullptr;
			}
			R_SetModelLightingCoords(modelSurf->base.lightingHandle, (float *)&constants.lighting);
		}
		if (draw == RIGID_DRAW_AMBIENT)
			constants.lighting = _mm_loadu_ps(modelSurf->base.ambientColor);
		childCount = -3 - modelSurf->base.skinnedCachedOffset;
		for (child = modelSurf->children; childCount; ++child, --childCount)
		{
			constantBuffer = dx.precompiledConstantBuffer;
			device = primState->device;
			R_GetScaledPlacementWorldMat(&child->placement, scale, &constants.worldMat);
			if (primState->perPrimVSPSConstantBuffer != constantBuffer)
			{
				primState->perPrimVSPSConstantBuffer = constantBuffer;
				VkSetConstantBuffers(device, GFXVK_VS, 0u, 1u, &constantBuffer);
			}
			VkMap(device, (ID3D11Resource *)constantBuffer, 0u, D3D11_MAP_WRITE_DISCARD, &mapped);
			*(GfxPrecompiledConstants *)mapped.pData = constants;
			VkUnmap(device, (ID3D11Resource *)constantBuffer, 0u);
			if (pieces == RIGID_PIECES_TRIANGLES)
			{
				if (child->rigidVertList == -1)
				{
					args.primCount = surf->triCount;
					args.baseIndex = 0;
				}
				else
				{
					rigidVertList = &surf->rigidVertLists[child->rigidVertList];
					args.baseIndex = 3 * rigidVertList->triOffset;
					args.primCount = rigidVertList->triCount;
				}
			}
			else
			{
				level = &surf->subdiv->levels[maxLod];
				if (child->rigidVertList == -1)
				{
					args.primCount = (int)level->faceCount;
					args.baseIndex = 0;
				}
				else
				{
					list = &((const XSurfaceSubdivRigidVertList *)level->rigidVertLists)[child->rigidVertList];
					args.primCount = list->faceCount;
					args.baseIndex = 6 * list->faceOffset;
				}
				args.primCount *= 2;
			}
			args.vertIndexBase = 0;
			R_DrawIndexedPrimitive(primState, &args);
		}
		++drawSurfIter->current;
		if (drawSurfIter->current == drawSurfIter->end)
			break;
		drawSurf = *drawSurfIter->current;
		if (drawSurf.packed[1] != firstSecondWord || (drawSurf.packed[0] & groupMask) != firstMasked)
			break;
		modelSurf = (const GfxModelRigidSurface *)(BACKEND_SURFS_BUFFER(data) + 4 * DRAWSURF_OBJECT_ID(drawSurf));
		if (draw != RIGID_DRAW_UNLIT_NO_ENT && DRAWSURF_HAS_GFX_ENT_INDEX(drawSurf)
		    && modelSurf->base.gfxEntIndex != gfxEntIndex)
		{
			gfxEnt = &BACKEND_GFX_ENTS(data)[modelSurf->base.gfxEntIndex];
			if ((gfxEnt->renderFlags & 0x200F) != renderFlags || gfxEnt->materialTime != materialTime
			    || gfxEnt->genericMaterialData != genericMaterialData)
				break;
		}
	}
	if (draw == RIGID_DRAW_LIT)
		drawStream->reflectionProbeTexture = reflectionProbeTexture;
}

#define RIGID_GROUP_MATERIAL 0xFFFFFFFFC1000000ull  // the material and gfx entity bit: objectId, probe, custom free
#define RIGID_GROUP_CUSTOM 0xFFFFFFFFFF000000ull    // and the custom index too: only objectId and the probe free

// Store 140621E70 (PS4 R_DrawXModelUnlitNoPrepass, r_draw_xmodel.cpp:1753)
void R_DrawXModelUnlitNoPrepass(GfxXModelDrawStream *__restrict drawStream, GfxCmdBufState *__restrict state)
{
	R_DrawXModelRigidPieces(drawStream, state, RIGID_DRAW_UNLIT, RIGID_PIECES_TRIANGLES, RIGID_GROUP_CUSTOM, true);
}

// Store 140622250 (PS4 R_DrawXModelUnlitNoPrepassNoGfxEnt, r_draw_xmodel.cpp:2079)
void R_DrawXModelUnlitNoPrepassNoGfxEnt(GfxXModelDrawStream *__restrict drawStream, GfxCmdBufState *__restrict state)
{
	R_DrawXModelRigidPieces(drawStream, state, RIGID_DRAW_UNLIT_NO_ENT, RIGID_PIECES_TRIANGLES, RIGID_GROUP_MATERIAL,
	                        true);
}

// Store 1406207A0 (PS4 R_DrawXModelLitNoPrepass, r_draw_xmodel.cpp:2463)
void R_DrawXModelLitNoPrepass(GfxXModelDrawStream *__restrict drawStream, GfxCmdBufState *__restrict state)
{
	R_DrawXModelRigidPieces(drawStream, state, RIGID_DRAW_LIT, RIGID_PIECES_TRIANGLES, RIGID_GROUP_CUSTOM, true);
}

// Store 1406203E0 (PS4 R_DrawXModelAmbientNoPrepass, r_draw_xmodel.cpp:2922)
void R_DrawXModelAmbientNoPrepass(GfxXModelDrawStream *__restrict drawStream, GfxCmdBufState *__restrict state)
{
	R_DrawXModelRigidPieces(drawStream, state, RIGID_DRAW_AMBIENT, RIGID_PIECES_TRIANGLES, RIGID_GROUP_CUSTOM, true);
}

// Store 14061C750 (name unknown): R_DrawXModelUnlitNoPrepass from the subdivision cache
void sub_14061C750(GfxXModelDrawStream *drawStream, GfxCmdBufState *state)
{
	R_DrawXModelRigidPieces(drawStream, state, RIGID_DRAW_UNLIT, RIGID_PIECES_SUBDIV_FACES, RIGID_GROUP_MATERIAL,
	                        false);
}

// Store 14061CB60 (name unknown): R_DrawXModelUnlitNoPrepassNoGfxEnt from the subdivision cache
void sub_14061CB60(GfxXModelDrawStream *drawStream, GfxCmdBufState *state)
{
	R_DrawXModelRigidPieces(drawStream, state, RIGID_DRAW_UNLIT_NO_ENT, RIGID_PIECES_SUBDIV_FACES,
	                        RIGID_GROUP_MATERIAL, false);
}

// Store 14061C2B0 (name unknown): R_DrawXModelLitNoPrepass from the subdivision cache
void sub_14061C2B0(GfxXModelDrawStream *drawStream, GfxCmdBufState *state)
{
	R_DrawXModelRigidPieces(drawStream, state, RIGID_DRAW_LIT, RIGID_PIECES_SUBDIV_FACES, RIGID_GROUP_CUSTOM, false);
}

// Store 14061CE90 (name unknown): R_DrawXModelAmbientNoPrepass from the subdivision cache
void sub_14061CE90(GfxXModelDrawStream *drawStream, GfxCmdBufState *state)
{
	R_DrawXModelRigidPieces(drawStream, state, RIGID_DRAW_AMBIENT, RIGID_PIECES_SUBDIV_FACES, RIGID_GROUP_MATERIAL,
	                        false);
}

// The tessellated draws' shared body: the PC build has one copy for each
static inline void R_DrawXModelRigidSubdiv(GfxXModelDrawStream *drawStream, GfxCmdBufContext context,
                                           RigidDraw draw)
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
	if (draw == RIGID_DRAW_LIT)
	{
		reflectionProbeTexture = drawStream->reflectionProbeTexture;
		probeDevice = primState->device;
		reflectionProbeTextures = g_worldDraw->reflectionProbeTextures;
	}
	drawSurf = *drawSurfIter->current;
	firstSecondWord = drawSurf.packed[1];
	groupMask = draw == RIGID_DRAW_LIT ? RIGID_GROUP_CUSTOM : RIGID_GROUP_MATERIAL;
	firstMasked = drawSurf.packed[0] & groupMask;
	modelSurf = (const GfxModelRigidSurface *)(BACKEND_SURFS_BUFFER(data) + 4 * DRAWSURF_OBJECT_ID(drawSurf));
	gfxEntIndex = renderFlags = genericMaterialData = 0;
	materialTime = 0.0f;
	if (draw != RIGID_DRAW_UNLIT_NO_ENT)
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
				if (draw == RIGID_DRAW_LIT)
				{
					if (drawStream->customSamplerFlags & 1)
					{
						texture = &reflectionProbeTextures[DRAWSURF_REFLECTION_PROBE_INDEX(drawSurf)];
						if (reflectionProbeTexture != texture)
						{
							reflectionProbeTexture = texture;
							VkSetShaderResources(probeDevice, GFXVK_PS, 1u, 1u, &texture->shaderView);
						}
					}
					R_SetModelLightingCoords(modelSurf->base.lightingHandle, (float *)&constants.lighting);
				}
				if (draw == RIGID_DRAW_AMBIENT)
					constants.lighting = _mm_loadu_ps(modelSurf->base.ambientColor);
				childCount = -3 - modelSurf->base.skinnedCachedOffset;
				for (child = modelSurf->children; childCount; ++child, --childCount)
				{
					level = &surf->subdiv->levels[lod];
					if (child->rigidVertList == -1)
					{
						patchCount = (int)level->regularPatchCount;
						args.baseIndex = 0;
					}
					else
					{
						list = &((const XSurfaceSubdivRigidVertList *)level->rigidVertLists)[child->rigidVertList];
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
						VkSetConstantBuffers(device, GFXVK_VS, 0u, 1u, &constantBuffer);
					}
					if (primState->perPrimHSDSConstantBuffer != constantBuffer)
					{
						primState->perPrimHSDSConstantBuffer = constantBuffer;
						VkSetConstantBuffers(device, GFXVK_HS, 0u, 1u, &constantBuffer);
						VkSetConstantBuffers(device, GFXVK_DS, 0u, 1u, &constantBuffer);
					}
					VkMap(device, (ID3D11Resource *)constantBuffer, 0u, D3D11_MAP_WRITE_DISCARD, &mapped);
					*(GfxPrecompiledConstants *)mapped.pData = constants;
					VkUnmap(device, (ID3D11Resource *)constantBuffer, 0u);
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
		if (draw != RIGID_DRAW_UNLIT_NO_ENT && DRAWSURF_HAS_GFX_ENT_INDEX(drawSurf)
		    && modelSurf->base.gfxEntIndex != gfxEntIndex)
		{
			gfxEnt = &BACKEND_GFX_ENTS(data)[modelSurf->base.gfxEntIndex];
			if ((gfxEnt->renderFlags & 0x200F) != renderFlags || gfxEnt->materialTime != materialTime
			    || gfxEnt->genericMaterialData != genericMaterialData)
				break;
		}
	}
	if (draw == RIGID_DRAW_LIT)
		drawStream->reflectionProbeTexture = reflectionProbeTexture;
}

// Store 14061D820 (name unknown): the subdivided R_DrawXModelUnlitNoPrepass
void sub_14061D820(GfxXModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawXModelRigidSubdiv(drawStream, context, RIGID_DRAW_UNLIT);
}

// Store 14061DCE0 (name unknown): the subdivided R_DrawXModelUnlitNoPrepassNoGfxEnt
void sub_14061DCE0(GfxXModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawXModelRigidSubdiv(drawStream, context, RIGID_DRAW_UNLIT_NO_ENT);
}

// Store 14061D2B0 (name unknown): the subdivided R_DrawXModelLitNoPrepass
void sub_14061D2B0(GfxXModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawXModelRigidSubdiv(drawStream, context, RIGID_DRAW_LIT);
}

// Store 14061E0D0 (name unknown): the subdivided R_DrawXModelAmbientNoPrepass
void sub_14061E0D0(GfxXModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawXModelRigidSubdiv(drawStream, context, RIGID_DRAW_AMBIENT);
}
#endif
