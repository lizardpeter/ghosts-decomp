// enhanced/gfx_vk/rb_tess.cpp: gfx_d3d/rb_tess.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/rb_tess.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_material.h"
#include "gfx_d3d/r_scene.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_xsurface.h"

void R_SetStreamSource(GfxCmdBufPrimState *primState, ID3D11Buffer *vb, unsigned int vertexOffset,
                       unsigned int vertexStride, unsigned int vertexCount);  // gfx_d3d/r_draw_bsp.cpp
void R_DrawIndexedPrimitive(GfxCmdBufPrimState *primState, const GfxDrawPrimArgs *args);

// The back end data's skinned cache vertex buffer (R_ToggleSmpFrame points it at this frame's pool entry), and
// whether the frame skins with compute shaders (r_useComputeSkinning, or r_subdiv with async compute), which fill the
// buffer's raw twin
#define BACKEND_SKINNED_CACHE_VB(data) (*(GfxVertexBufferState *const *)((const char *)(data) + 0x150C40))
#define BACKEND_COMPUTE_SKINNING(data) (*((const bool *)(data) + 0x150C69))

#include "vk_engine.h"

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
		GfxVkCmd_SetIndexBuffer(VkList(primState->device), VkBufferOf(indexBuffer), (unsigned int)DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
	skinnedCacheVb = BACKEND_SKINNED_CACHE_VB(context.source->input.data);
	R_SetStreamSource(primState,
	                  BACKEND_COMPUTE_SKINNING(context.source->input.data) ? skinnedCacheVb->rawBuffer
	                                                                        : skinnedCacheVb->buffer,
	                  skinnedCachedOffset, 0x20, 0xFFFF);
	R_DrawIndexedPrimitive(primState, &args);
}

// ==== BEGIN states ====
// The domain shader's layers (name unknown): up to eight images, each with a float4 of parameters, that 140690C10's
// surface carries; a domain texture argument or a material constant is matched to a layer by its name hash. The
// names behind the hashes are unknown
#define DOMAIN_LAYER_COUNT 8
#define DOMAIN_LAYER_MODE_SET 1  // the surface's mode byte (+0xE2) for which the layers are bound

struct GfxDomainLayer  // 0x18
{
	const GfxImage *image;
	float params[4];
};

struct GfxDomainLayers
{
	GfxDomainLayer layer[DOMAIN_LAYER_COUNT];
	unsigned char unknownC0[0x22];
	unsigned char mode;
};
static_assert(__builtin_offsetof(GfxDomainLayers, mode) == 0xE2, "GfxDomainLayers");

extern "C" void *memcpy(void *dst, const void *src, unsigned long long n);
void R_ClearDomainTexture(GfxCmdBufState *state, unsigned int index);                        // gfx_d3d/r_state.cpp
void R_SetDomainTexture(GfxCmdBufState *state, unsigned int index, const GfxImage *image);  // gfx_d3d/r_state.cpp

// The layer a domain texture argument's name hash is for, or -1
static inline int R_DomainLayerForTexture(unsigned int nameHash)
{
	switch (nameHash)
	{
	case 0x62F1F09A: return 0;
	case 0x62F1F099: return 1;
	case 0x62F1F098: return 2;
	case 0x62F1F09F: return 3;
	case 0x62F1F09E: return 4;
	case 0x62F1F09D: return 5;
	case 0x62F1F09C: return 6;
	case 0x62F1F093: return 7;
	default: return -1;
	}
}

// The layer a material constant's name hash is for, or -1
static inline int R_DomainLayerForConstant(unsigned int nameHash)
{
	switch (nameHash)
	{
	case 0xB6006D1B: return 0;
	case 0xB6006D18: return 1;
	case 0xB6006D19: return 2;
	case 0xB6006D1E: return 3;
	case 0xB6006D1F: return 4;
	case 0xB6006D1C: return 5;
	case 0xB6006D1D: return 6;
	case 0xB6006D12: return 7;
	default: return -1;
	}
}

// Store 14068FEA0 (name unknown; its only caller is 140690C10): when the surface's mode is 1, binds its domain layers.
// Each of the pass's stable arguments that is a domain-stage material texture (type 5, shader bit 8) for a layer has
// its slot cleared and remembered. Then, with the technique's material constant buffer mapped (WRITE_DISCARD, the
// stored constants copied in) when it has data, each material constant for a layer binds that layer's image to the
// remembered slot and writes its parameters at the constant's offset in the buffer, or, for a layer without an image,
// binds layer 0's image there (or clears it). The remembered slot of a layer no texture argument named is read
// uninitialized, and a constant's parameters are written through a NULL mapping when the buffer has no data
void sub_14068FEA0(const GfxDomainLayers *layers, GfxCmdBufContext context)
{
	const MaterialPass *pass;
	const MaterialShaderArgument *arg;
	const Material *material;
	const MaterialConstantBufferDef *constantBuffer;
	D3D11_MAPPED_SUBRESOURCE mapped;
	unsigned int slots[DOMAIN_LAYER_COUNT];
	unsigned char *constants;
	unsigned int argIndex;
	unsigned char bufferIndex;
	unsigned char constantIndex;
	unsigned short offset;
	int layerIndex;

	if (layers->mode != DOMAIN_LAYER_MODE_SET)
		return;
	pass = context.state->pass;
	arg = &pass->args[pass->perPrimArgCount + pass->perObjArgCount];
	for (argIndex = pass->stableArgCount; argIndex; --argIndex, ++arg)
	{
		if (arg->type != MTL_ARG_MATERIAL_TEXTURE || !(arg->shader & 8))
			continue;
		layerIndex = R_DomainLayerForTexture(arg->u.nameHash);
		if (layerIndex < 0)
			continue;
		R_ClearDomainTexture(context.state, arg->dest);
		slots[layerIndex] = arg->dest;
	}
	material = context.state->material;
	bufferIndex = material->constantBufferIndex[context.state->techType];
	if (bufferIndex == 0xFF)
		return;
	constantBuffer = &material->constantBufferTable[bufferIndex];
	constants = nullptr;
	if (constantBuffer->vsDataSize)
	{
		VkMap(context.state->prim.device, (ID3D11Resource *)constantBuffer->vsConstantBuffer, 0u, D3D11_MAP_WRITE_DISCARD, &mapped);
		constants = (unsigned char *)mapped.pData;
		memcpy(constants, constantBuffer->vsData, constantBuffer->vsDataSize);
	}
	for (constantIndex = 0; constantIndex < context.state->material->constantCount; ++constantIndex)
	{
		layerIndex = R_DomainLayerForConstant(context.state->material->constantTable[constantIndex].nameHash);
		if (layerIndex < 0)
			continue;
		if (layers->layer[layerIndex].image)
		{
			R_SetDomainTexture(context.state, slots[layerIndex], layers->layer[layerIndex].image);
			offset = constantBuffer->vsOffsetData[constantIndex];
			if (offset != 0xFFFF)
			{
				((unsigned int *)(constants + offset))[0] = ((const unsigned int *)layers->layer[layerIndex].params)[0];
				((unsigned int *)(constants + offset))[1] = ((const unsigned int *)layers->layer[layerIndex].params)[1];
				((unsigned int *)(constants + offset))[2] = ((const unsigned int *)layers->layer[layerIndex].params)[2];
				((unsigned int *)(constants + offset))[3] = ((const unsigned int *)layers->layer[layerIndex].params)[3];
			}
		}
		else if (layers->layer[0].image)
		{
			R_SetDomainTexture(context.state, slots[layerIndex], layers->layer[0].image);
		}
		else
		{
			R_ClearDomainTexture(context.state, slots[layerIndex]);
		}
	}
	if (constantBuffer->vsDataSize)
		VkUnmap(context.state->prim.device, (ID3D11Resource *)constantBuffer->vsConstantBuffer, 0u);
}
// ==== END states ====

// ==== R_TessBModel ====
#include <xmmintrin.h>

#include "gfx_d3d/r_gfx_world.h"
#include "qcommon/dvar.h"

struct Bounds;
struct GfxMatrix
{
	float m[4][4];
};

// What a draw list function is handed (xb3 PDB GfxDrawListArgs)
struct GfxDrawListArgs
{
	GfxCmdBufContext context;
	const struct GfxDrawListInfo *listInfo;
	int baseTechType;  // MaterialTechniqueType
};
static_assert(sizeof(GfxDrawListArgs) == 0x20, "GfxDrawListArgs");

// A brush model surface in the back end's surfsBuffer (xb3 PDB BModelSurface); a draw surface's low 16 bits are its
// offset there in 4-byte units
struct BModelSurface
{
	const GfxPlacement *placement;
	const GfxSurface *surf;
	const GfxPlacement *prevPlacement;
};
static_assert(sizeof(BModelSurface) == 0x18, "BModelSurface");

#define TECHNIQUE_LIGHT_SPOT_SHADOW_CUCOLORIS 7   // the base technique that sets the lightmap and probe per object
#define TECHNIQUE_MOTION_BLUR_VELOCITY 100        // the velocity technique: last frame's world matrix too
#define VERTDECL_WORLD 13
#define PRIM_TRIANGLE_LIST 4
#define PRIM_PATCH_LIST_3 0x23                     // D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST
#define MOTIONBLUR_PARMS 63                        // CONST_SRC_CODE_MODEL_MOTIONBLUR_VELOCITY_PARMS

extern const __m128 g_keepXYZ;                 // universal/com_vector4_const.cpp
extern GfxWorldDraw *g_worldDraw;              // gfx_d3d/r_init.cpp
extern GfxWorldDpvsStatic *g_worldDpvs;        // gfx_d3d/r_init.cpp
extern void *unk_14A34B558;                    // rgp.world
extern const dvar_t *r_mbModelVelocityScalar;      // gfx_d3d/r_subdiv.cpp
extern const dvar_t *r_mbViewModelVelocityScalar;  // gfx_d3d/r_subdiv.cpp

void R_ChangeDepthHackNearClip(GfxCmdBufSourceState *source, unsigned int depthHackFlags);
void R_SetPrimType(GfxCmdBufPrimState *primState, unsigned int primType);
void sub_14065DA20(GfxCmdBufContext context);  // R_SetupPassCriticalPixelShaderArgs
void R_UpdateVertexDecl(GfxCmdBufState *state);
void R_ChangeDepthRange(GfxCmdBufState *state, GfxDepthRangeType depthRangeType);
void R_SetupPassPerObjectArgs(GfxCmdBufContext context);
void R_SetupPassPerPrimArgs(GfxCmdBufContext context);
void R_SetLightmap(GfxCmdBufContext context, unsigned int lmapIndex);
void R_SetReflectionProbe(GfxCmdBufContext context, unsigned int reflectionProbeIndex);
void R_ChangeObjectPlacementRemote(GfxCmdBufSourceState *source, const GfxPlacement *placement);
GfxMatrix *R_GetPrevFrameWorldMatrix(GfxCmdBufSourceState *source);
GfxMatrix *R_GetActiveWorldMatrix(GfxCmdBufSourceState *source);
unsigned int R_GetSubdomainLevelBModel(const GfxMatrix *const worldMatrix, const GfxMatrix *const viewProjectionMatrix,
	const GfxMatrix *const projectionMatrix, const float *const viewOrigin, const Bounds *bounds, float maxEdgeLength);
unsigned int R_GetSubdomainInstanceCount(unsigned int subdomainLevel);
void R_SetStreamsForBspSurface(GfxCmdBufPrimState *primState, const srfTriangles_t *__restrict tris);
void R_DrawInstancedIndexedPrimitive(GfxCmdBufPrimState *primState, const GfxDrawPrimArgs *args,
	unsigned int instanceCount);

static const __m128 s_one = {1.0f, 1.0f, 1.0f, 1.0f};
static const __m128 s_unit = {0.0f, 0.0f, 0.0f, 1.0f};

// PS4 PDB R_UpdatePrevFrameWorldMatrixFromPlacement (rb_tess.cpp), inline in the Store build: last frame's world
// matrix from its placement (the quaternion's rotation as DirectXMath's XMMatrixRotationQuaternion builds it, the
// origin as the last row)
static inline void R_UpdatePrevFrameWorldMatrixFromPlacement(GfxCmdBufSourceState *source,
	const GfxPlacement *placement)
{
	const __m128 keep = g_keepXYZ;
	const __m128 quat = _mm_loadu_ps(placement->quat);
	const __m128 origin = _mm_add_ps(_mm_and_ps(_mm_loadu_ps(placement->origin), keep), s_unit);
	const __m128 quat2 = _mm_add_ps(quat, quat);
	const __m128 quatSq = _mm_mul_ps(quat2, quat);
	__m128 r0 = _mm_sub_ps(_mm_and_ps(s_one, keep), _mm_and_ps(_mm_shuffle_ps(quatSq, quatSq, 0xC1), keep));
	r0 = _mm_sub_ps(r0, _mm_and_ps(_mm_shuffle_ps(quatSq, quatSq, 0xDA), keep));
	const __m128 v0 = _mm_mul_ps(_mm_shuffle_ps(quat2, quat2, 0xE6), _mm_shuffle_ps(quat, quat, 0xD0));
	const __m128 v1 = _mm_mul_ps(_mm_shuffle_ps(quat2, quat2, 0xC9), _mm_shuffle_ps(quat, quat, 0xFF));
	const __m128 r1 = _mm_add_ps(v1, v0);
	const __m128 r2 = _mm_sub_ps(v0, v1);
	__m128 t = _mm_shuffle_ps(r1, r2, 0x49);
	t = _mm_shuffle_ps(t, t, 0x78);
	__m128 axisX = _mm_shuffle_ps(r0, t, 0x4C);
	axisX = _mm_shuffle_ps(axisX, axisX, 0x78);
	__m128 axisY = _mm_shuffle_ps(r0, t, 0xED);
	axisY = _mm_shuffle_ps(axisY, axisY, 0x72);
	__m128 axisZ = _mm_shuffle_ps(r1, r2, 0xA0);
	axisZ = _mm_shuffle_ps(axisZ, axisZ, 0x88);
	axisZ = _mm_shuffle_ps(axisZ, r0, 0xE4);
	GfxMatrix *matrix = R_GetPrevFrameWorldMatrix(source);
	_mm_storeu_ps(matrix->m[0], axisX);
	_mm_storeu_ps(matrix->m[1], axisY);
	_mm_storeu_ps(matrix->m[2], axisZ);
	_mm_storeu_ps(matrix->m[3], origin);
}

// Store 140690180, Vulkan (src/gfx_d3d/rb_tess.cpp; PS4 PDB R_TessBModel, rb_tess.cpp:4520; rb_tessTable's SF_BMODEL): draws a run of brush model
// surfaces with the same second word and sort key bits: world vertex declaration, the world index buffer, each
// surface's placement, streams and triangles; with a hull shader, patches tessellated at the level its bounds and
// edge length give. The Store build drops the PS4's forceNoDepthHack check and for the velocity technique also sets
// the model motion blur constant (r_mbModelVelocityScalar, 0, 0, 0).
void R_TessBModel(const GfxDrawListArgs *__restrict listArgs, GfxDrawSurfIter *__restrict drawSurfIter)
{
	const int baseTechType = listArgs->baseTechType;
	const GfxCmdBufContext context = listArgs->context;
	GfxCmdBufSourceState *source = context.source;
	GfxCmdBufState *state = context.state;
	const GfxBackEndData *data = source->input.data;
	const MaterialHullShader *hullShader = state->pass->hullShader;

	R_ChangeDepthHackNearClip(source, 0);
	R_SetPrimType(&state->prim, state->pass->hullShader ? PRIM_PATCH_LIST_3 : PRIM_TRIANGLE_LIST);
	sub_14065DA20(context);
	if (state->technique->flags & 8)
		state->prim.vertDeclType = state->material->techniqueSet->worldVertFormat + VERTDECL_WORLD;
	else
		state->prim.vertDeclType = VERTDECL_WORLD;
	R_UpdateVertexDecl(state);
	const GfxDepthRangeType depthRangeType = source->cameraView ? GFX_DEPTH_RANGE_SCENE : GFX_DEPTH_RANGE_FULL;
	if (depthRangeType != state->depthRangeType)
		R_ChangeDepthRange(state, depthRangeType);
	if (baseTechType != TECHNIQUE_LIGHT_SPOT_SHADOW_CUCOLORIS)
		R_SetupPassPerObjectArgs(context);

	const GfxDrawSurf first = *drawSurfIter->current;
	unsigned long long lastP1 = ~0ull;
	unsigned long long lastObject = ~0ull;
	ID3D11Buffer *indexBuffer = g_worldDraw->indexBuffer;
	if (state->prim.indexBuffer != indexBuffer)
	{
		state->prim.indexBuffer = indexBuffer;
		GfxVkCmd_SetIndexBuffer(VkList(state->prim.device), VkBufferOf(indexBuffer), 0x39u, 0u);
	}
	const unsigned long long groupKey = first.packed[0] & 0xFFFFFFFFC1000000ull;
	unsigned long long p0 = first.packed[0];
	unsigned long long p1 = first.packed[1];
	for (;;)
	{
		if (baseTechType == TECHNIQUE_LIGHT_SPOT_SHADOW_CUCOLORIS)
		{
			const unsigned long long object = p0 & ~0xFFFFull;
			if (p1 != lastP1 || object != lastObject)
			{
				R_SetLightmap(context, (unsigned int)(p0 >> 25) & 0x1F);
				R_SetReflectionProbe(context, (unsigned char)(p0 >> 16));
				R_SetupPassPerObjectArgs(context);
				lastObject = object;
				lastP1 = p1;
			}
		}
		const BModelSurface *bmodelSurf =
			(const BModelSurface *)(BACKEND_SURFS_BUFFER(data) + (unsigned long long)(p0 & 0xFFFF) * 4);
		const GfxPlacement *placement = bmodelSurf->placement;
		if (source->objectPlacement[0] != placement)
		{
			source->objectPlacement[0] = placement;
			R_ChangeObjectPlacementRemote(source, placement);
		}
		if (baseTechType == TECHNIQUE_MOTION_BLUR_VELOCITY)
		{
			const float scale = r_mbModelVelocityScalar->current.value;
			float *parms = source->input.consts[MOTIONBLUR_PARMS];
			if (parms[0] != scale || parms[1] != 0.0f || parms[2] != 0.0f || parms[3] != 0.0f)
			{
				parms[0] = scale;
				parms[1] = 0.0f;
				parms[2] = 0.0f;
				parms[3] = 0.0f;
				++source->constVersions[MOTIONBLUR_PARMS];
			}
			R_UpdatePrevFrameWorldMatrixFromPlacement(source, bmodelSurf->prevPlacement);
		}
		const srfTriangles_t *tris = (const srfTriangles_t *)bmodelSurf->surf;
		const unsigned short triCount = tris->triCount;
		R_SetStreamsForBspSurface(&state->prim, tris);
		R_SetupPassPerPrimArgs(context);
		GfxDrawPrimArgs args;
		args.primCount = triCount;
		args.baseIndex = (int)tris->baseIndex;
		args.vertIndexBase = 0;
		if (!hullShader)
		{
			R_DrawIndexedPrimitive(&state->prim, &args);
		}
		else
		{
			const unsigned int surfIndex = (unsigned int)((const GfxSurface *)tris - g_worldDpvs->surfaces);
			const GfxSurfaceBounds *bounds = &((GfxWorld *)unk_14A34B558)->dpvs.surfacesBounds[surfIndex];
			const unsigned int level = R_GetSubdomainLevelBModel(R_GetActiveWorldMatrix(source),
				(const GfxMatrix *)source->viewProjectionMatrix, (const GfxMatrix *)source->projectionMatrix,
				source->cameraOrigin, (const Bounds *)bounds, tris->maxEdgeLength);
			if (level)
				R_DrawInstancedIndexedPrimitive(&state->prim, &args, R_GetSubdomainInstanceCount(level));
			else
				R_DrawIndexedPrimitive(&state->prim, &args);
		}
		++drawSurfIter->current;
		if (drawSurfIter->current == drawSurfIter->end)
			break;
		p0 = drawSurfIter->current->packed[0];
		p1 = drawSurfIter->current->packed[1];
		if (p1 != first.packed[1] || (p0 & 0xFFFFFFFFC1000000ull) != groupKey)
			break;
	}
	R_SetPrimType(&state->prim, PRIM_TRIANGLE_LIST);
}

// ==== R_TessTrianglesList ====
struct GfxBspSurfIter;
struct GfxDrawListInfo;

void R_ChangeObjectScaledPlacement(GfxCmdBufSourceState *source, const GfxScaledPlacement *placement);
void R_DrawBspSurfs(GfxBspSurfIter *__restrict bspSurfIter, GfxCmdBufContext context,
	const GfxDrawListInfo *__restrict listInfo, int flags);
void R_DrawBspSurfsLit(GfxBspSurfIter *__restrict bspSurfIter, GfxCmdBufContext context,
	const GfxDrawListInfo *__restrict listInfo, int flags);

// Store 140691A00, Vulkan (src/gfx_d3d/rb_tess.cpp; PS4 PDB R_TessTrianglesList, rb_tess.cpp:4420): draws a list of world surfaces: patches when the
// pass has a hull shader, the identity placement, world vertex declaration and index buffer, the pass's per-object and
// per-primitive arguments, then R_DrawBspSurfsLit for the lit technique or R_DrawBspSurfs. As in R_TessBModel the
// Store build drops the forceNoDepthHack check.
void R_TessTrianglesList(const GfxDrawListArgs *__restrict listArgs, GfxBspSurfIter *__restrict bspSurfIter,
	int flags)
{
	const GfxDrawListInfo *listInfo = listArgs->listInfo;
	const int baseTechType = listArgs->baseTechType;
	const GfxCmdBufContext context = listArgs->context;
	GfxCmdBufSourceState *source = context.source;
	GfxCmdBufState *state = context.state;
	const GfxScaledPlacement *identity = (const GfxScaledPlacement *)g_drawConsts.identityPlacement;

	R_SetPrimType(&state->prim, state->pass->hullShader ? PRIM_PATCH_LIST_3 : PRIM_TRIANGLE_LIST);
	sub_14065DA20(context);
	if (source->objectPlacement[0] != &identity->base)
	{
		source->objectPlacement[0] = &identity->base;
		R_ChangeObjectScaledPlacement(source, identity);
	}
	R_ChangeDepthHackNearClip(source, 0);
	if (state->technique->flags & 8)
		state->prim.vertDeclType = state->material->techniqueSet->worldVertFormat + VERTDECL_WORLD;
	else
		state->prim.vertDeclType = VERTDECL_WORLD;
	R_UpdateVertexDecl(state);
	const GfxDepthRangeType depthRangeType = source->cameraView ? GFX_DEPTH_RANGE_SCENE : GFX_DEPTH_RANGE_FULL;
	if (depthRangeType != state->depthRangeType)
		R_ChangeDepthRange(state, depthRangeType);
	ID3D11Buffer *indexBuffer = g_worldDraw->indexBuffer;
	if (state->prim.indexBuffer != indexBuffer)
	{
		state->prim.indexBuffer = indexBuffer;
		GfxVkCmd_SetIndexBuffer(VkList(state->prim.device), VkBufferOf(indexBuffer), 0x39u, 0u);
	}
	R_SetupPassPerObjectArgs(context);
	R_SetupPassPerPrimArgs(context);
	if (baseTechType == TECHNIQUE_LIGHT_SPOT_SHADOW_CUCOLORIS)
		R_DrawBspSurfsLit(bspSurfIter, context, listInfo, flags);
	else
		R_DrawBspSurfs(bspSurfIter, context, listInfo, flags);
	R_SetPrimType(&state->prim, PRIM_TRIANGLE_LIST);
}

// ==== R_TessParticleCloudList, R_TessSparkSurfList ====
// A particle cloud's placement and parameters (xb3 PDB GfxParticleCloud; only what the draws read): flags bits 0-1
// halve the particle count from 1024, bit 2 makes it a spark cloud with two more placements after it
struct GfxParticleCloud  // 0x50
{
	GfxScaledPlacement placement;
	unsigned char unknown20[0x28];
	unsigned int flags;  // +0x48
	unsigned int pad4C;
};
static_assert(sizeof(GfxParticleCloud) == 0x50, "GfxParticleCloud");

// A spark surface's draw (Store layout, name unknown; PS4 GfxSparkSurf...): its triangle count, first vertex in the
// spark vertex buffer and particle cloud
struct GfxSparkDraw  // 0x70
{
	int triCount;
	unsigned char unknown04[0xC];
	int baseVertex;  // +0x10
	unsigned char unknown14[4];
	GfxParticleCloud cloud;  // +0x18
	unsigned char unknown68[8];
};
static_assert(sizeof(GfxSparkDraw) == 0x70, "GfxSparkDraw");

// The cloud and spark surface iterators: four-byte draw surfaces, the cloud or spark index in bits 16 and up
struct GfxCloudSurfIter
{
	const unsigned int *current;
	const unsigned int *end;
};
struct GfxSparkSurfIter
{
	const unsigned int *current;
	const unsigned int *end;
};

#define BACKEND_CLOUD_DATA 0x540100       // GfxParticleCloud[], by a cloud surface's bits 16-23
#define BACKEND_SPARK_DATA 0x53E500       // GfxSparkDraw[], by a spark surface's bits 16-31
#define BACKEND_SPARK_VB 0x150A90         // the spark mesh's vertex buffer
#define BACKEND_SPARK_VERT_SIZE 0x150AB8  // and its vertex size
#define VERTDECL_PARTICLE_CLOUD 0xF8      // what the Store build stores (VERTDECL_POS_TEX in the PS4)

void R_SetParticleCloudConstants(GfxCmdBufSourceState *source, const GfxParticleCloud *cloud, int index);
void R_ChangeObjectScaledPlacementRemote(GfxCmdBufSourceState *source, const GfxScaledPlacement *placement);
void R_ChangeObjectPlacementAlternate(GfxCmdBufSourceState *source, const GfxScaledPlacement *placement,
	unsigned int index);

// Store 1406911B0, Vulkan (src/gfx_d3d/rb_tess.cpp; PS4 PDB R_TessParticleCloudList, rb_tess.cpp:1453): draws one particle cloud (or spark cloud,
// with its two extra placements as objects 1 and 2) as 1024 >> (flags & 3) quads (sparks: three quads each) from
// g_drawConsts' cloud buffers. The Store build drops the forceNoDepthHack check.
void R_TessParticleCloudList(const GfxDrawListArgs *__restrict listArgs, GfxCloudSurfIter *__restrict cloudSurfIter)
{
	const GfxCmdBufContext context = listArgs->context;
	GfxCmdBufSourceState *source = context.source;
	GfxCmdBufState *state = context.state;
	const unsigned int packed = *cloudSurfIter->current++;
	const GfxParticleCloud *cloud =
		(const GfxParticleCloud *)((const char *)source->input.data + BACKEND_CLOUD_DATA) + (unsigned char)(packed >> 16);

	R_SetParticleCloudConstants(source, cloud, 0);
	if (cloud->flags & 4)
	{
		R_SetParticleCloudConstants(source, cloud + 1, 1);
		R_SetParticleCloudConstants(source, cloud + 2, 2);
	}
	sub_14065DA20(context);
	R_ChangeDepthHackNearClip(source, 0);
	state->prim.vertDeclType = VERTDECL_PARTICLE_CLOUD;
	R_UpdateVertexDecl(state);
	const GfxDepthRangeType depthRangeType = source->cameraView ? GFX_DEPTH_RANGE_SCENE : GFX_DEPTH_RANGE_FULL;
	if (depthRangeType != state->depthRangeType)
		R_ChangeDepthRange(state, depthRangeType);
	const unsigned int flags = cloud->flags;
	const int particleCount = 0x400 >> (flags & 3);
	ID3D11Buffer *vertexBuffer;
	unsigned int vertexCount;
	int trianglesPerParticle;
	if (flags & 4)
	{
		if (state->prim.indexBuffer != g_drawConsts.particleCloudSparkIndexBuffer)
		{
			state->prim.indexBuffer = g_drawConsts.particleCloudSparkIndexBuffer;
			GfxVkCmd_SetIndexBuffer(VkList(state->prim.device), VkBufferOf(g_drawConsts.particleCloudSparkIndexBuffer), 0x39u, 0u);
		}
		vertexBuffer = g_drawConsts.particleCloudSparkVertexBuffer;
		vertexCount = particleCount * 8;
		trianglesPerParticle = 6;
	}
	else
	{
		if (state->prim.indexBuffer != g_drawConsts.particleCloudIndexBuffer)
		{
			state->prim.indexBuffer = g_drawConsts.particleCloudIndexBuffer;
			GfxVkCmd_SetIndexBuffer(VkList(state->prim.device), VkBufferOf(g_drawConsts.particleCloudIndexBuffer), 0x39u, 0u);
		}
		vertexBuffer = g_drawConsts.particleCloudVertexBuffer;
		vertexCount = particleCount * 4;
		trianglesPerParticle = 2;
	}
	R_SetStreamSource(&state->prim, vertexBuffer, 0, 0x14, vertexCount);
	if (source->objectPlacement[0] != &cloud->placement.base)
	{
		source->objectPlacement[0] = &cloud->placement.base;
		R_ChangeObjectScaledPlacementRemote(source, &cloud->placement);
	}
	if (cloud->flags & 4)
	{
		if (source->objectPlacement[1] != &cloud[1].placement.base)
		{
			source->objectPlacement[1] = &cloud[1].placement.base;
			R_ChangeObjectPlacementAlternate(source, &cloud[1].placement, 1);
		}
		if (source->objectPlacement[2] != &cloud[2].placement.base)
		{
			source->objectPlacement[2] = &cloud[2].placement.base;
			R_ChangeObjectPlacementAlternate(source, &cloud[2].placement, 2);
		}
	}
	R_SetupPassPerObjectArgs(context);
	R_SetupPassPerPrimArgs(context);
	GfxDrawPrimArgs args;
	args.primCount = trianglesPerParticle * particleCount;
	args.baseIndex = 0;
	args.vertIndexBase = 0;
	R_DrawIndexedPrimitive(&state->prim, &args);
}

// Store 1406913F0, Vulkan (src/gfx_d3d/rb_tess.cpp; PS4 PDB R_TessSparkSurfList, rb_tess.cpp:532): draws a run of spark surfaces with the same low 16
// bits, each from the spark mesh's vertex buffer at its first vertex with its cloud's constants. The Store build sets
// the cloud constants (R_SetParticleCloudConstants) where the PS4 builds the cloud's 2D axes, and drops the
// forceNoDepthHack check.
void R_TessSparkSurfList(const GfxDrawListArgs *__restrict listArgs, GfxSparkSurfIter *__restrict sparkSurfIter)
{
	const GfxCmdBufContext context = listArgs->context;
	GfxCmdBufSourceState *source = context.source;
	GfxCmdBufState *state = context.state;
	const GfxScaledPlacement *identity = (const GfxScaledPlacement *)g_drawConsts.identityPlacement;

	sub_14065DA20(context);
	if (source->objectPlacement[0] != &identity->base)
	{
		source->objectPlacement[0] = &identity->base;
		R_ChangeObjectScaledPlacement(source, identity);
	}
	R_ChangeDepthHackNearClip(source, 0);
	state->prim.vertDeclType = VERTDECL_PARTICLE_CLOUD;
	R_UpdateVertexDecl(state);
	const GfxDepthRangeType depthRangeType = source->cameraView ? GFX_DEPTH_RANGE_SCENE : GFX_DEPTH_RANGE_FULL;
	if (depthRangeType != state->depthRangeType)
		R_ChangeDepthRange(state, depthRangeType);
	const char *data = (const char *)source->input.data;
	const unsigned int first = *sparkSurfIter->current;
	unsigned int packed = first;
	for (;;)
	{
		const GfxSparkDraw *spark = (const GfxSparkDraw *)(data + BACKEND_SPARK_DATA) + (unsigned short)(packed >> 16);
		if (state->prim.indexBuffer != g_drawConsts.particleCloudSparkIndexBuffer)
		{
			state->prim.indexBuffer = g_drawConsts.particleCloudSparkIndexBuffer;
			GfxVkCmd_SetIndexBuffer(VkList(state->prim.device), VkBufferOf(g_drawConsts.particleCloudSparkIndexBuffer), 0x39u, 0u);
		}
		const unsigned int vertSize = *(const unsigned int *)(data + BACKEND_SPARK_VERT_SIZE);
		R_SetStreams(&state->prim, *(ID3D11Buffer *const *)(data + BACKEND_SPARK_VB), vertSize * spark->baseVertex,
		             vertSize);
		R_SetParticleCloudConstants(source, &spark->cloud, 0);
		R_SetupPassPerObjectArgs(context);
		R_SetupPassPerPrimArgs(context);
		GfxDrawPrimArgs args;
		args.primCount = spark->triCount;
		args.baseIndex = 0;
		args.vertIndexBase = 0;
		R_DrawIndexedPrimitive(&state->prim, &args);
		++sparkSurfIter->current;
		if (sparkSurfIter->current == sparkSurfIter->end)
			break;
		packed = *sparkSurfIter->current;
		if ((unsigned short)packed != (unsigned short)first)
			break;
	}
}

// ==== R_TessXModelSkinnedDrawSurfList ====
#define DRAWLISTINFO_CAMERA_VIEW(listInfo) (*(const int *)((const char *)(listInfo) + 0x20))  // GfxDrawListInfo
#define TECHNIQUE_DEPTH_PREPASS 0
#define VERTDECL_SKINNED_CACHED_PACKED 8  // what a surface with both flags 0x20 and 0x40 draws with
#define SKINNED_GROUP_MATERIAL 0xFFFFFFFFC1000000ull  // a draw surface's material and gfx entity bit
#define SKINNED_GROUP_CUSTOM 0xFFFFFFFFFF000000ull    // and its custom index: the lit draw's group

int XSurfaceGetModelSkinnedCachedVertDeclForSurfaceFlags(unsigned int flags);
void R_SetObjectPrevFrameScaledPlacement(GfxCmdBufSourceState *source,
	const GfxScaledPlacement *__restrict placement);
const void *R_GetMotionblurSurfaceFromOffset(const GfxBackEndData *data, unsigned int offset);
int R_UpdateMaterialTime(GfxCmdBufSourceState *source, float materialTime);
int R_UpdateGenericMaterialData(GfxCmdBufSourceState *source, unsigned int genericMaterialData);
void sub_14065DB20(GfxCmdBufContext context);
void sub_14065D1A0(GfxCmdBufContext context, unsigned int renderFlags);
void R_SetModelLightingCoordsForSource(unsigned int handle, GfxCmdBufSourceState *source);
void R_SetModelAmbientColorForSource(const float *const ambientColor, GfxCmdBufSourceState *source);

// 14068FA60's body, inline in the list draw: the surface's index buffer, the skinned cache as the only stream at the
// surface's offset, its triangles
static inline void R_DrawSkinnedSurface(GfxCmdBufSourceState *source, GfxCmdBufState *state,
	const GfxModelSkinnedSurface *modelSurf)
{
	const int skinnedCachedOffset = modelSurf->base.skinnedCachedOffset;
	GfxDrawPrimArgs args;
	args.primCount = modelSurf->xsurf->triCount;
	args.baseIndex = 0;
	args.vertIndexBase = 0;
	ID3D11Buffer *indexBuffer = modelSurf->xsurf->indexBuffer;
	if (state->prim.indexBuffer != indexBuffer)
	{
		state->prim.indexBuffer = indexBuffer;
		GfxVkCmd_SetIndexBuffer(VkList(state->prim.device), VkBufferOf(indexBuffer), 0x39u, 0u);
	}
	const GfxVertexBufferState *skinnedCacheVb = BACKEND_SKINNED_CACHE_VB(source->input.data);
	R_SetStreamSource(&state->prim,
	                  BACKEND_COMPUTE_SKINNING(source->input.data) ? skinnedCacheVb->rawBuffer : skinnedCacheVb->buffer,
	                  skinnedCachedOffset, 0x20, 0xFFFF);
	R_DrawIndexedPrimitive(&state->prim, &args);
}

static inline const GfxModelSkinnedSurface *R_SkinnedSurfaceForDrawSurf(const GfxBackEndData *data,
	unsigned long long p0)
{
	return (const GfxModelSkinnedSurface *)(BACKEND_SURFS_BUFFER(data) + (unsigned long long)(p0 & 0xFFFF) * 4);
}

// Store 140692450, Vulkan (src/gfx_d3d/rb_tess.cpp; PS4 PDB R_TessXModelSkinnedDrawSurfList, rb_tess.cpp:1921; rb_tessTable's SF_XMODEL_SKINNED):
// draws a run of skinned model surfaces from the skinned cache. The run shares the first surface's gfx entity
// state (render flags, material time, generic material data), checked whenever a surface's entity changes.
// Outside a camera view: full depth range, no depth hack, one pass setup. In a camera view: the entity's view model
// flag picks the depth hack and range, the Store build's render flags go to the source, and the lit technique sets
// each surface's lighting, ambient colour and reflection probe (through 14068FA60); the velocity technique gives
// each surface last frame's skinned vertices (vertex shader resource 5 and the motion blur constant: velocity scale,
// 0, 32, the surface's offset in last frame's cache).
void R_TessXModelSkinnedDrawSurfList(const GfxDrawListArgs *__restrict listArgs,
	GfxDrawSurfIter *__restrict drawSurfIter)
{
	const struct GfxDrawListInfo *listInfo = listArgs->listInfo;
	const int baseTechType = listArgs->baseTechType;
	const GfxCmdBufContext context = listArgs->context;
	GfxCmdBufSourceState *source = context.source;
	GfxCmdBufState *state = context.state;
	const GfxDrawSurf first = *drawSurfIter->current;
	const GfxBackEndData *data = source->input.data;
	const GfxModelSkinnedSurface *modelSurf = R_SkinnedSurfaceForDrawSurf(data, first.packed[0]);
	const unsigned char surfFlags = (unsigned char)modelSurf->xsurf->flags;
	const int vertDeclType = XSurfaceGetModelSkinnedCachedVertDeclForSurfaceFlags(surfFlags);

	if (source->objectPlacement[0] != &source->skinnedPlacement.base)
	{
		source->objectPlacement[0] = &source->skinnedPlacement.base;
		R_ChangeObjectScaledPlacement(source, &source->skinnedPlacement);
	}
	R_SetObjectPrevFrameScaledPlacement(source, &source->skinnedPlacementPrevFrame);
	const void *motionblurSurf = nullptr;
	if (baseTechType == TECHNIQUE_MOTION_BLUR_VELOCITY)
		motionblurSurf = R_GetMotionblurSurfaceFromOffset(data, modelSurf->base.motionblurSurf);
	const unsigned int renderFlagsMask = baseTechType == TECHNIQUE_MOTION_BLUR_VELOCITY ? 1 : 0x200F;
	if ((modelSurf->xsurf->flags & 0x60) == 0x60)
		state->prim.vertDeclType = VERTDECL_SKINNED_CACHED_PACKED;
	else
		state->prim.vertDeclType = vertDeclType;
	R_UpdateVertexDecl(state);
	const unsigned int gfxEntIndex = modelSurf->base.gfxEntIndex;

	if (!DRAWLISTINFO_CAMERA_VIEW(listInfo))
	{
		float materialTime = 0.0f;
		unsigned int genericMaterialData = 0;
		if (gfxEntIndex)
		{
			materialTime = BACKEND_GFX_ENTS(data)[gfxEntIndex].materialTime;
			genericMaterialData = BACKEND_GFX_ENTS(data)[gfxEntIndex].genericMaterialData;
		}
		const int timeChanged = R_UpdateMaterialTime(source, materialTime);
		const int dataChanged = R_UpdateGenericMaterialData(source, genericMaterialData);
		sub_14065DA20(context);
		if (timeChanged | dataChanged)
			sub_14065DB20(context);
		R_ChangeDepthHackNearClip(source, 0);
		if (state->depthRangeType != GFX_DEPTH_RANGE_FULL)
			R_ChangeDepthRange(state, GFX_DEPTH_RANGE_FULL);
		R_SetupPassPerObjectArgs(context);
		R_SetupPassPerPrimArgs(context);
		for (;;)
		{
			R_DrawSkinnedSurface(source, state, modelSurf);
			++drawSurfIter->current;
			if (drawSurfIter->current == drawSurfIter->end)
				return;
			const GfxDrawSurf drawSurf = *drawSurfIter->current;
			if (drawSurf.packed[1] != first.packed[1] ||
			    (drawSurf.packed[0] & SKINNED_GROUP_MATERIAL) != (first.packed[0] & SKINNED_GROUP_MATERIAL))
				return;
			modelSurf = R_SkinnedSurfaceForDrawSurf(data, drawSurf.packed[0]);
			if ((drawSurf.packed[0] >> 24) & 1)
			{
				const unsigned int index = modelSurf->base.gfxEntIndex;
				if (index != gfxEntIndex &&
				    (BACKEND_GFX_ENTS(data)[index].materialTime != materialTime ||
				     BACKEND_GFX_ENTS(data)[index].genericMaterialData != genericMaterialData))
					return;
			}
		}
	}

	unsigned int renderFlags = 0;
	float materialTime = 0.0f;
	unsigned int genericMaterialData = 0;
	if (gfxEntIndex)
	{
		renderFlags = BACKEND_GFX_ENTS(data)[gfxEntIndex].renderFlags & renderFlagsMask;
		materialTime = BACKEND_GFX_ENTS(data)[gfxEntIndex].materialTime;
		genericMaterialData = BACKEND_GFX_ENTS(data)[gfxEntIndex].genericMaterialData;
	}
	const int timeChanged = R_UpdateMaterialTime(source, materialTime);
	const int dataChanged = R_UpdateGenericMaterialData(source, genericMaterialData);
	sub_14065DA20(context);
	if (timeChanged | dataChanged)
		sub_14065DB20(context);
	const unsigned int viewModel = renderFlags & 1;
	R_ChangeDepthHackNearClip(source, viewModel);
	GfxDepthRangeType depthRangeType = (GfxDepthRangeType)viewModel;
	if (state->forceNoDepthHack && viewModel)
		depthRangeType = GFX_DEPTH_RANGE_SCENE;
	if (depthRangeType != state->depthRangeType)
		R_ChangeDepthRange(state, depthRangeType);
	const unsigned int sourceFlags = source->renderFlags & 0xFFFFDFF1;
	if (baseTechType == TECHNIQUE_DEPTH_PREPASS)
	{
		source->renderFlags = sourceFlags;
	}
	else
	{
		source->renderFlags = (renderFlags & 0x200E) | sourceFlags;
		if (renderFlags & 0xF)
			sub_14065D1A0(context, renderFlags);
		if (baseTechType == TECHNIQUE_LIGHT_SPOT_SHADOW_CUCOLORIS)
		{
			R_SetupPassPerObjectArgs(context);
			unsigned long long p0 = first.packed[0];
			for (;;)
			{
				R_SetModelLightingCoordsForSource(modelSurf->base.lightingHandle, source);
				R_SetModelAmbientColorForSource(modelSurf->base.ambientColor, source);
				R_SetReflectionProbe(context, (unsigned char)(p0 >> 16));
				R_SetupPassPerPrimArgs(context);
				sub_14068FA60(context, modelSurf);
				++drawSurfIter->current;
				if (drawSurfIter->current == drawSurfIter->end)
					return;
				const GfxDrawSurf drawSurf = *drawSurfIter->current;
				p0 = drawSurf.packed[0];
				if (drawSurf.packed[1] != first.packed[1] ||
				    (p0 & SKINNED_GROUP_CUSTOM) != (first.packed[0] & SKINNED_GROUP_CUSTOM))
					return;
				modelSurf = R_SkinnedSurfaceForDrawSurf(data, p0);
				if ((p0 >> 24) & 1)
				{
					const unsigned int index = modelSurf->base.gfxEntIndex;
					if (index != gfxEntIndex &&
					    ((BACKEND_GFX_ENTS(data)[index].renderFlags & renderFlagsMask) != renderFlags ||
					     BACKEND_GFX_ENTS(data)[index].materialTime != materialTime ||
					     BACKEND_GFX_ENTS(data)[index].genericMaterialData != genericMaterialData))
						return;
				}
			}
		}
	}
	R_SetupPassPerObjectArgs(context);
	if (baseTechType != TECHNIQUE_MOTION_BLUR_VELOCITY)
		R_SetupPassPerPrimArgs(context);
	for (;;)
	{
		if (baseTechType == TECHNIQUE_MOTION_BLUR_VELOCITY)
		{
			const int prevOffset = *(const int *)motionblurSurf;
			ID3D11ShaderResourceView *prevView =
				(*(const GfxVertexBufferState *const *)((const char *)source->input.data + 0x150C38))->rawView;
			VkSetShaderResources(state->prim.device, GFXVK_VS, 5u, 1u, &prevView);
			const float scale = (viewModel ? r_mbViewModelVelocityScalar : r_mbModelVelocityScalar)->current.value;
			const float w = (float)prevOffset;
			float *parms = source->input.consts[MOTIONBLUR_PARMS];
			if (parms[0] != scale || parms[1] != 0.0f || parms[2] != 32.0f || parms[3] != w)
			{
				parms[0] = scale;
				parms[1] = 0.0f;
				parms[2] = 32.0f;
				parms[3] = w;
				++source->constVersions[MOTIONBLUR_PARMS];
			}
			R_SetupPassPerPrimArgs(context);
		}
		R_DrawSkinnedSurface(source, state, modelSurf);
		++drawSurfIter->current;
		if (drawSurfIter->current == drawSurfIter->end)
			return;
		const GfxDrawSurf drawSurf = *drawSurfIter->current;
		if (drawSurf.packed[1] != first.packed[1] ||
		    (drawSurf.packed[0] & SKINNED_GROUP_MATERIAL) != (first.packed[0] & SKINNED_GROUP_MATERIAL))
			return;
		modelSurf = R_SkinnedSurfaceForDrawSurf(data, drawSurf.packed[0]);
		if (baseTechType == TECHNIQUE_MOTION_BLUR_VELOCITY)
			motionblurSurf = R_GetMotionblurSurfaceFromOffset(data, modelSurf->base.motionblurSurf);
		if ((drawSurf.packed[0] >> 24) & 1)
		{
			const unsigned int index = modelSurf->base.gfxEntIndex;
			if (index != gfxEntIndex &&
			    ((BACKEND_GFX_ENTS(data)[index].renderFlags & renderFlagsMask) != renderFlags ||
			     BACKEND_GFX_ENTS(data)[index].materialTime != materialTime ||
			     BACKEND_GFX_ENTS(data)[index].genericMaterialData != genericMaterialData))
				return;
		}
	}
}

// ==== sub_140692CA0 ====
// A skinned model surface drawn subdivided: its subdivision cache offset follows it (Store only)
struct GfxModelSkinnedSubdivSurface
{
	GfxModelSkinnedSurface base;
	unsigned int subdivCacheOffset;  // +0x30: byte offset of its subdivided vertices in the skinned cache
};

unsigned int sub_1401B60D0(const XSurface *surf, int subdivLevel);
unsigned int sub_1401B6080(const XSurface *surf, const GfxStaticModelDrawInst *smodelDrawInst);
void sub_1401B6D80(GfxCmdBufContext context, const XSurface *surf, int lod, unsigned int cacheOffset,
	GfxDrawPrimArgs *args);
void sub_14068FDF0(GfxCmdBufState *state);

// A subdivided skinned surface's draw: the level its subdivision asks for, that level's faces from the skinned cache
static inline void R_DrawSkinnedSubdivSurface(GfxCmdBufContext context, const GfxModelSkinnedSubdivSurface *modelSurf)
{
	const XSurface *surf = modelSurf->base.xsurf;
	const unsigned char lod = (unsigned char)sub_1401B60D0(surf, modelSurf->base.base.subdivLevel);
	GfxDrawPrimArgs args;
	sub_1401B6D80(context, surf, lod, modelSurf->subdivCacheOffset, &args);
	R_DrawIndexedPrimitive(&context.state->prim, &args);
}

static inline const GfxModelSkinnedSubdivSurface *R_SkinnedSubdivSurfaceForDrawSurf(const GfxBackEndData *data,
	unsigned long long p0)
{
	return (const GfxModelSkinnedSubdivSurface *)(BACKEND_SURFS_BUFFER(data) + (unsigned long long)(p0 & 0xFFFF) * 4);
}

// Store 140692CA0, Vulkan (src/gfx_d3d/rb_tess.cpp; name unknown; Store only): R_TessXModelSkinnedDrawSurfList for skinned surfaces drawn subdivided
// (each surface's subdivision level's faces through 1401B6D80; the vertex declaration from the material through
// 14068FDF0). The velocity technique's previous-frame offset is the level's first vertex in last frame's subdivided
// cache (the motion blur surface's second word), with 16 in the constant's third component.
void sub_140692CA0(const GfxDrawListArgs *__restrict listArgs, GfxDrawSurfIter *__restrict drawSurfIter)
{
	const struct GfxDrawListInfo *listInfo = listArgs->listInfo;
	const int baseTechType = listArgs->baseTechType;
	const GfxCmdBufContext context = listArgs->context;
	GfxCmdBufSourceState *source = context.source;
	GfxCmdBufState *state = context.state;
	const GfxDrawSurf first = *drawSurfIter->current;
	const GfxBackEndData *data = source->input.data;
	const GfxModelSkinnedSubdivSurface *modelSurf = R_SkinnedSubdivSurfaceForDrawSurf(data, first.packed[0]);

	if (source->objectPlacement[0] != &source->skinnedPlacement.base)
	{
		source->objectPlacement[0] = &source->skinnedPlacement.base;
		R_ChangeObjectScaledPlacement(source, &source->skinnedPlacement);
	}
	R_SetObjectPrevFrameScaledPlacement(source, &source->skinnedPlacementPrevFrame);
	const void *motionblurSurf = nullptr;
	if (baseTechType == TECHNIQUE_MOTION_BLUR_VELOCITY)
		motionblurSurf = R_GetMotionblurSurfaceFromOffset(data, modelSurf->base.base.motionblurSurf);
	const unsigned int renderFlagsMask = baseTechType == TECHNIQUE_MOTION_BLUR_VELOCITY ? 1 : 0x200F;
	sub_14068FDF0(state);
	const unsigned int gfxEntIndex = modelSurf->base.base.gfxEntIndex;

	if (!DRAWLISTINFO_CAMERA_VIEW(listInfo))
	{
		float materialTime = 0.0f;
		unsigned int genericMaterialData = 0;
		if (gfxEntIndex)
		{
			genericMaterialData = BACKEND_GFX_ENTS(data)[gfxEntIndex].genericMaterialData;
			materialTime = BACKEND_GFX_ENTS(data)[gfxEntIndex].materialTime;
		}
		const int timeChanged = R_UpdateMaterialTime(source, materialTime);
		const int dataChanged = R_UpdateGenericMaterialData(source, genericMaterialData);
		sub_14065DA20(context);
		if (timeChanged | dataChanged)
			sub_14065DB20(context);
		R_ChangeDepthHackNearClip(source, 0);
		if (state->depthRangeType != GFX_DEPTH_RANGE_FULL)
			R_ChangeDepthRange(state, GFX_DEPTH_RANGE_FULL);
		R_SetupPassPerObjectArgs(context);
		R_SetupPassPerPrimArgs(context);
		for (;;)
		{
			R_DrawSkinnedSubdivSurface(context, modelSurf);
			++drawSurfIter->current;
			if (drawSurfIter->current == drawSurfIter->end)
				return;
			const GfxDrawSurf drawSurf = *drawSurfIter->current;
			if (drawSurf.packed[1] != first.packed[1] ||
			    (drawSurf.packed[0] & SKINNED_GROUP_MATERIAL) != (first.packed[0] & SKINNED_GROUP_MATERIAL))
				return;
			modelSurf = R_SkinnedSubdivSurfaceForDrawSurf(data, drawSurf.packed[0]);
			if ((drawSurf.packed[0] >> 24) & 1)
			{
				const unsigned int index = modelSurf->base.base.gfxEntIndex;
				if (index != gfxEntIndex &&
				    (BACKEND_GFX_ENTS(data)[index].materialTime != materialTime ||
				     BACKEND_GFX_ENTS(data)[index].genericMaterialData != genericMaterialData))
					return;
			}
		}
	}

	unsigned int renderFlags = 0;
	float materialTime = 0.0f;
	unsigned int genericMaterialData = 0;
	if (gfxEntIndex)
	{
		renderFlags = BACKEND_GFX_ENTS(data)[gfxEntIndex].renderFlags & renderFlagsMask;
		materialTime = BACKEND_GFX_ENTS(data)[gfxEntIndex].materialTime;
		genericMaterialData = BACKEND_GFX_ENTS(data)[gfxEntIndex].genericMaterialData;
	}
	const int timeChanged = R_UpdateMaterialTime(source, materialTime);
	const int dataChanged = R_UpdateGenericMaterialData(source, genericMaterialData);
	sub_14065DA20(context);
	if (timeChanged | dataChanged)
		sub_14065DB20(context);
	const unsigned int viewModel = renderFlags & 1;
	R_ChangeDepthHackNearClip(source, viewModel);
	GfxDepthRangeType depthRangeType = (GfxDepthRangeType)viewModel;
	if (state->forceNoDepthHack && viewModel)
		depthRangeType = GFX_DEPTH_RANGE_SCENE;
	if (depthRangeType != state->depthRangeType)
		R_ChangeDepthRange(state, depthRangeType);
	const unsigned int sourceFlags = source->renderFlags & 0xFFFFDFF1;
	if (baseTechType == TECHNIQUE_DEPTH_PREPASS)
	{
		source->renderFlags = sourceFlags;
	}
	else
	{
		source->renderFlags = (renderFlags & 0x200E) | sourceFlags;
		if (renderFlags & 0xF)
			sub_14065D1A0(context, renderFlags);
		if (baseTechType == TECHNIQUE_LIGHT_SPOT_SHADOW_CUCOLORIS)
		{
			R_SetupPassPerObjectArgs(context);
			unsigned long long p0 = first.packed[0];
			for (;;)
			{
				R_SetModelLightingCoordsForSource(modelSurf->base.base.lightingHandle, source);
				R_SetModelAmbientColorForSource(modelSurf->base.base.ambientColor, source);
				R_SetReflectionProbe(context, (unsigned char)(p0 >> 16));
				R_SetupPassPerPrimArgs(context);
				R_DrawSkinnedSubdivSurface(context, modelSurf);
				++drawSurfIter->current;
				if (drawSurfIter->current == drawSurfIter->end)
					return;
				const GfxDrawSurf drawSurf = *drawSurfIter->current;
				p0 = drawSurf.packed[0];
				if (drawSurf.packed[1] != first.packed[1] ||
				    (p0 & SKINNED_GROUP_CUSTOM) != (first.packed[0] & SKINNED_GROUP_CUSTOM))
					return;
				modelSurf = R_SkinnedSubdivSurfaceForDrawSurf(data, p0);
				if ((p0 >> 24) & 1)
				{
					const unsigned int index = modelSurf->base.base.gfxEntIndex;
					if (index != gfxEntIndex &&
					    ((BACKEND_GFX_ENTS(data)[index].renderFlags & renderFlagsMask) != renderFlags ||
					     BACKEND_GFX_ENTS(data)[index].materialTime != materialTime ||
					     BACKEND_GFX_ENTS(data)[index].genericMaterialData != genericMaterialData))
						return;
				}
			}
		}
	}
	R_SetupPassPerObjectArgs(context);
	if (baseTechType != TECHNIQUE_MOTION_BLUR_VELOCITY)
		R_SetupPassPerPrimArgs(context);
	for (;;)
	{
		if (baseTechType == TECHNIQUE_MOTION_BLUR_VELOCITY)
		{
			const XSurface *surf = modelSurf->base.xsurf;
			const unsigned char lod = (unsigned char)sub_1401B60D0(surf, modelSurf->base.base.subdivLevel);
			const XSurfaceSubdivLevel *level = &surf->subdiv->levels[lod];
			const int prevBase = ((const int *)motionblurSurf)[1];
			const GfxVertexBufferState *prevCache =
				*(const GfxVertexBufferState *const *)((const char *)source->input.data + 0x150C38);
			const unsigned int prevOffset = (sub_1401B6080(surf, nullptr) + 0x10) * level->vertOffset + prevBase;
			ID3D11ShaderResourceView *prevView = prevCache->rawView;
			VkSetShaderResources(state->prim.device, GFXVK_VS, 5u, 1u, &prevView);
			const float scale = (viewModel ? r_mbViewModelVelocityScalar : r_mbModelVelocityScalar)->current.value;
			const float w = (float)(int)prevOffset;
			float *parms = source->input.consts[MOTIONBLUR_PARMS];
			if (parms[0] != scale || parms[1] != 0.0f || parms[2] != 16.0f || parms[3] != w)
			{
				parms[0] = scale;
				parms[1] = 0.0f;
				parms[2] = 16.0f;
				parms[3] = w;
				++source->constVersions[MOTIONBLUR_PARMS];
			}
			R_SetupPassPerPrimArgs(context);
		}
		R_DrawSkinnedSubdivSurface(context, modelSurf);
		++drawSurfIter->current;
		if (drawSurfIter->current == drawSurfIter->end)
			return;
		const GfxDrawSurf drawSurf = *drawSurfIter->current;
		if (drawSurf.packed[1] != first.packed[1] ||
		    (drawSurf.packed[0] & SKINNED_GROUP_MATERIAL) != (first.packed[0] & SKINNED_GROUP_MATERIAL))
			return;
		modelSurf = R_SkinnedSubdivSurfaceForDrawSurf(data, drawSurf.packed[0]);
		if (baseTechType == TECHNIQUE_MOTION_BLUR_VELOCITY)
			motionblurSurf = R_GetMotionblurSurfaceFromOffset(data, modelSurf->base.base.motionblurSurf);
		if ((drawSurf.packed[0] >> 24) & 1)
		{
			const unsigned int index = modelSurf->base.base.gfxEntIndex;
			if (index != gfxEntIndex &&
			    ((BACKEND_GFX_ENTS(data)[index].renderFlags & renderFlagsMask) != renderFlags ||
			     BACKEND_GFX_ENTS(data)[index].materialTime != materialTime ||
			     BACKEND_GFX_ENTS(data)[index].genericMaterialData != genericMaterialData))
				return;
		}
	}
}
#endif
