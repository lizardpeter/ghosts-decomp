// enhanced/gfx_vk/r_subdiv.cpp: gfx_d3d/r_subdiv.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/r_subdiv.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_xsurface.h"
#include "qcommon/dvar.h"

#include "vk_engine.h"

#define DXGI_FORMAT_R16_UINT_VALUE 57

#define BACKEND_SKINNED_CACHE_PREV 0x150C38
#define BACKEND_SKINNED_CACHE 0x150C40
#define CONST_SRC_CODE_MODEL_MOTIONBLUR_VELOCITY_PARMS 63

static inline const GfxVertexBufferState *R_BackEndSkinnedCache(const GfxBackEndData *data, unsigned int offset)
{
	return *(const GfxVertexBufferState *const *)((const char *)data + offset);
}

static inline unsigned int R_SubdivAttributeStride(unsigned short flags)
{
	if (flags & 0x10)
		return ((~flags & 2) | 8) * 2;
	if (flags & 0x40)
		return 0xC;
	return ((~flags & 2) | 4) * 2;
}

struct GfxSubdivLightSet
{
	int count;
	int indices[16];
};

extern const dvar_t *r_mbModelVelocityScalar;
extern const dvar_t *r_mbViewModelVelocityScalar;
extern GfxSubdivLightSet unk_1433EC360[];
extern float unk_1433E7B60[][12];
extern ID3D11Buffer *unk_14A37D660;
extern int unk_14A37D530;
extern float unk_14A37D538;
extern ID3D11Buffer *unk_1433EE580;

// Store 1401B6170, Vulkan (src/gfx_d3d/r_subdiv.cpp)
void sub_1401B6170(GfxCmdBufPrimState *prim, ID3D11Buffer *buffer0, unsigned int offset0, unsigned int stride0,
	ID3D11Buffer *buffer1, unsigned int offset1, unsigned int stride1)
{
	unsigned int first = 3;
	unsigned int last = 0;
	ID3D11Buffer *const buffers[3] = {buffer0, buffer1, nullptr};
	const unsigned int offsets[3] = {offset0, offset1, 0};
	const unsigned int strides[3] = {stride0, stride1, 0};
	for (unsigned int stream = 0; stream < 3; stream++)
	{
		if (prim->streamBuffers[stream] != buffers[stream] || prim->streamOffsets[stream] != offsets[stream] ||
		    prim->streamStrides[stream] != strides[stream])
		{
			prim->streamBuffers[stream] = buffers[stream];
			prim->streamOffsets[stream] = offsets[stream];
			prim->streamStrides[stream] = strides[stream];
			last = stream;
			if (first > stream)
				first = stream;
		}
	}
	if (first != 3)
		VkSetVertexBuffers(prim->device, first, last - first + 1, (ID3D11Buffer *const *)&prim->streamBuffers[first],
		                   (const unsigned int *)&prim->streamStrides[first],
		                   (const unsigned int *)&prim->streamOffsets[first]);
}

struct GfxSubdivTessConstants
{
	float adaptiveFactor;
	float maxFactor;
	float levelFactor;
	int firstLevel;
	int indexOffset;
	unsigned int cameraViewFlag;
	unsigned int unused[2];
};

// Store 1401B6260, Vulkan (src/gfx_d3d/r_subdiv.cpp). The two words after the settings, uninitialised stack in the
// original, are written as zero.
void sub_1401B6260(GfxCmdBufContext context, const XSurface *surf, unsigned int lod, unsigned char maxLod,
	int indexOffset)
{
	ID3D11DeviceContext *device = context.state->prim.device;
	const unsigned int levels = maxLod - lod + 1;
	GfxSubdivTessConstants constants;
	D3D11_MAPPED_SUBRESOURCE mapped;
	const float levelFactor = (float)(int)(1u << levels);
	if (unk_14A37D530 == 2 || (unk_14A37D530 == 1 && !(surf->subdiv->flags & 1)))
	{
		constants.adaptiveFactor = 1.0f / (unk_14A37D538 * 0.001f);
		constants.maxFactor = 15.0f;
	}
	else
	{
		constants.adaptiveFactor = 3.4028234663852886e+38f;
		constants.maxFactor = levelFactor;
	}
	constants.levelFactor = levelFactor;
	constants.firstLevel = (int)lod;
	constants.indexOffset = indexOffset;
	constants.cameraViewFlag = context.source->cameraView ? 0x1000000u : 0u;
	constants.unused[0] = 0;
	constants.unused[1] = 0;
	VkSetConstantBuffers(device, GFXVK_HS, 8u, 1u, &unk_1433EE580);
	if (VkMap(device, unk_1433EE580, 0u, D3D11_MAP_WRITE_DISCARD, &mapped) < 0)
		return;
	*(GfxSubdivTessConstants *)mapped.pData = constants;
	VkUnmap(device, unk_1433EE580, 0u);
}

// Store 1401B6FB0, Vulkan (src/gfx_d3d/r_subdiv.cpp)
void sub_1401B6FB0(GfxCmdBufPrimState *primState, const XSurface *surf, unsigned int lod)
{
	const XSurfaceSubdivLevel *level = &surf->subdiv->levels[(int)lod];
	if (!level->regularPatchCount)
		return;
	VkSetShaderResources(primState->device, GFXVK_HS, 0u, 1u, &level->regularPatchFlagsView);
	if (primState->indexBuffer != level->regularPatchIndexBuffer)
	{
		primState->indexBuffer = level->regularPatchIndexBuffer;
		GfxVkCmd_SetIndexBuffer(VkList(primState->device), VkBufferOf(level->regularPatchIndexBuffer), DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
}

// Store 1401B7020, Vulkan (src/gfx_d3d/r_subdiv.cpp)
void sub_1401B7020(GfxCmdBufPrimState *primState, const XSurface *surf, int lod,
	const GfxStaticModelDrawInst *smodelDrawInst)
{
	const XSurfaceSubdivInfo *subdiv = surf->subdiv;
	const XSurfaceSubdivLevel *level = &subdiv->levels[lod];
	if (!level->faceCount)
		return;
	if (primState->indexBuffer != level->faceIndexBuffer)
	{
		primState->indexBuffer = level->faceIndexBuffer;
		GfxVkCmd_SetIndexBuffer(VkList(primState->device), VkBufferOf(level->faceIndexBuffer), DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
	unsigned int stride;
	unsigned int base;
	ID3D11Buffer *const *cache;
	if (smodelDrawInst && (smodelDrawInst->flags & 0x80))
	{
		stride = (surf->flags & 2) ? 0x1C : 0x20;
		base = subdiv->instanceCacheOffset;
		cache = (ID3D11Buffer *const *)&smodelDrawInst->vertexLightingInfo.subdivCache[8];
	}
	else
	{
		const unsigned short flags = surf->flags;
		if (flags & 0x10)
			stride = ((~flags & 2) | 8) * 2;
		else if (flags & 0x40)
			stride = 0xC;
		else
			stride = ((~flags & 2) | 4) * 2;
		base = 0;
		cache = &subdiv->cache.subdivCacheBuffer;
	}
	const unsigned int offset = (stride + 0x10) * level->vertOffset + base;
	sub_1401B6170(primState, *cache, offset, 0x10u, *cache, level->vertCount * 0x10 + offset, stride);
}

// Store 1401B6B40, Vulkan (src/gfx_d3d/r_subdiv.cpp)
void sub_1401B6B40(GfxCmdBufContext context, const XSurface *surf, int lod, unsigned int cacheOffset,
	unsigned int prevCacheOffset, bool motionBlur, int viewModel)
{
	GfxCmdBufSourceState *source = context.source;
	GfxCmdBufPrimState *prim = &context.state->prim;
	const GfxBackEndData *data = source->input.data;
	const XSurfaceSubdivLevel *levels = surf->subdiv->levels;
	if (!levels[lod].regularPatchCount)
		return;
	const unsigned int stride = R_SubdivAttributeStride(surf->flags);
	unsigned int offset0 = cacheOffset;
	unsigned int offset1;
	unsigned int prevOffset;
	if (lod == 0)
	{
		offset1 = surf->vertCount * 0x10 + cacheOffset;
		prevOffset = prevCacheOffset;
	}
	else
	{
		const XSurfaceSubdivLevel *previous = &levels[lod - 1];
		prevOffset = (stride + 0x10) * previous->vertOffset + prevCacheOffset;
		offset0 = (stride + 0x10) * previous->vertOffset + cacheOffset;
		offset1 = previous->vertCount * 0x10 + offset0;
	}
	VkSetShaderResources(prim->device, GFXVK_HS, 0u, 1u, &levels[lod].regularPatchFlagsView);
	if (prim->indexBuffer != levels[lod].regularPatchIndexBuffer)
	{
		prim->indexBuffer = levels[lod].regularPatchIndexBuffer;
		GfxVkCmd_SetIndexBuffer(VkList(prim->device), VkBufferOf(levels[lod].regularPatchIndexBuffer),
		                        DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
	ID3D11Buffer *cache = R_BackEndSkinnedCache(data, BACKEND_SKINNED_CACHE)->rawBuffer;
	sub_1401B6170(prim, cache, offset0, 0x10u, cache, offset1, stride);
	if (!motionBlur)
		return;
	const float scale = (viewModel ? r_mbViewModelVelocityScalar : r_mbModelVelocityScalar)->current.value;
	const float w = (float)(unsigned long long)prevOffset;
	float *parms = source->input.consts[CONST_SRC_CODE_MODEL_MOTIONBLUR_VELOCITY_PARMS];
	if (parms[0] != scale || parms[1] != 0.0f || parms[2] != 16.0f || parms[3] != w)
	{
		parms[0] = scale;
		parms[1] = 0.0f;
		parms[2] = 16.0f;
		parms[3] = w;
		++source->constVersions[CONST_SRC_CODE_MODEL_MOTIONBLUR_VELOCITY_PARMS];
	}
	ID3D11ShaderResourceView *prevView = R_BackEndSkinnedCache(data, BACKEND_SKINNED_CACHE_PREV)->rawView;
	VkSetShaderResources(prim->device, GFXVK_VS, 5u, 1u, &prevView);
}

// Store 1401B6D80, Vulkan (src/gfx_d3d/r_subdiv.cpp)
void sub_1401B6D80(GfxCmdBufContext context, const XSurface *surf, int lod, unsigned int cacheOffset,
	GfxDrawPrimArgs *args)
{
	const GfxBackEndData *data = context.source->input.data;
	GfxCmdBufPrimState *prim = &context.state->prim;
	const XSurfaceSubdivLevel *level = &surf->subdiv->levels[lod];
	args->primCount = level->faceCount * 2;
	args->baseIndex = 0;
	args->vertIndexBase = 0;
	if (!args->primCount)
		return;
	if (prim->indexBuffer != level->faceIndexBuffer)
	{
		prim->indexBuffer = level->faceIndexBuffer;
		GfxVkCmd_SetIndexBuffer(VkList(prim->device), VkBufferOf(level->faceIndexBuffer), DXGI_FORMAT_R16_UINT_VALUE,
		                        0u);
	}
	const unsigned int stride = R_SubdivAttributeStride(surf->flags);
	const unsigned int offset = (stride + 0x10) * level->vertOffset + cacheOffset;
	ID3D11Buffer *cache = R_BackEndSkinnedCache(data, BACKEND_SKINNED_CACHE)->rawBuffer;
	sub_1401B6170(prim, cache, offset, 0x10u, cache, level->vertCount * 0x10 + offset, stride);
}

// Store 1401B32B0, Vulkan (src/gfx_d3d/r_subdiv.cpp)
void sub_1401B32B0(int index, GfxCmdBufState *state)
{
	const GfxSubdivLightSet *set = &unk_1433EC360[index];
	D3D11_MAPPED_SUBRESOURCE mapped;
	if (VkMap(state->prim.device, unk_14A37D660, 0u, D3D11_MAP_WRITE_DISCARD, &mapped) < 0)
		return;
	float (*out)[12] = (float (*)[12])mapped.pData;
	for (int i = 0; i < set->count; i++)
		__builtin_memcpy(out[i], unk_1433E7B60[set->indices[i]], sizeof(out[i]));
	out[0][3] = (float)set->count;
	VkUnmap(state->prim.device, unk_14A37D660, 0u);
	VkSetConstantBuffers(state->prim.device, GFXVK_PS, 10u, 1u, &unk_14A37D660);
}
#endif
