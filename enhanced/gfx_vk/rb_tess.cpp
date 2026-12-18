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
#endif
