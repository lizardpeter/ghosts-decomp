// gfx_d3d/r_subdiv.cpp (Store build; the file name is a guess): GPU buffers of subdivision surfaces.
//
// Store only: no server has subdivision surfaces. Load_XSurface (14035EAF0) calls these after loading an XSurface's
// subdivision data (sub_14035F3A0, sub_14035F430): one scratch buffer per surface for the subdivided vertices, and
// per subdivision level the index buffers and raw compute buffers the tessellation shaders read. Names unknown
// (sub_<VA>); what each buffer is named comes from the debug names passed to the buffer creators. Layouts:
// include/gfx_d3d/r_xsurface.h, docs/assets/models.md.

#include "gfx_d3d/r_xsurface.h"
#include "qcommon/dvar.h"

extern const dvar_t *r_loadForRenderer;

HRESULT R_ReleaseBuffer(ID3D11Buffer *buffer);  // gfx_d3d/r_buffers.cpp
void sub_1401AC0E0(ID3D11ShaderResourceView **view);
void sub_1401AC310(unsigned int bytes, unsigned int bindFlags, D3D11_USAGE usage, const void *data, const char *name,
                   ID3D11Buffer **buffer);
void sub_1401AC380(ID3D11Buffer *buffer, const char *name, ID3D11UnorderedAccessView **view);
void sub_1401AC3F0(ID3D11Buffer *buffer, const char *name, ID3D11ShaderResourceView **view);
// Store 140601970: an immutable index buffer that is also a raw shader resource. Callers here pass a debug name
// as a fourth argument, which the function never reads (src/gfx_d3d/r_buffers.cpp gives it three parameters).
void sub_140601970(ID3D11Buffer **ib, int sizeInBytes, const void *bufferData);
typedef void (*IndexBufferWithName)(ID3D11Buffer **ib, int sizeInBytes, const void *bufferData, const char *name);

// Store 1401AC5B0 (gfx_d3d/r_compute.cpp's neighbourhood; name unknown): release a buffer and clear the pointer
void sub_1401AC5B0(ID3D11Buffer **buffer)
{
	if (*buffer)
		R_ReleaseBuffer(*buffer);
	*buffer = nullptr;
}

// Store 1401B3D60 (name unknown): the subdivision cache, a GPU-written vertex buffer with a UAV
void sub_1401B3D60(GfxSubdivCache *cache)
{
	if (!cache->size)
		return;
	sub_1401AC310(cache->size, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS,
	              D3D11_USAGE_DEFAULT, nullptr, "subdivCache", &cache->subdivCacheBuffer);
	sub_1401AC380(cache->subdivCacheBuffer, "subdivCacheView", &cache->subdivCacheView);
}

// Store 1401B3DC0 (name unknown): its first argument (&surf->subdiv) is unused
void sub_1401B3DC0(XSurfaceSubdivInfo **subdiv, XSurface *surf)
{
	sub_1401B4100(surf);
}

// Store 1401B4100 (name unknown): per subdivision level, with r_loadForRenderer on, the patch flags are converted
// once (flag 4 of the info) and every array becomes a GPU buffer with a view; temporary buffer pointers are dropped
// once their view holds the resource.
void sub_1401B4100(XSurface *surf)
{
	XSurfaceSubdivInfo *info = surf->subdiv;
	XSurfaceSubdivLevel *level = info->levels;
	for (unsigned int levelIndex = 0; levelIndex < surf->subdivLevelCount; levelIndex++, level++)
	{
		if (!r_loadForRenderer->current.enabled)
			continue;
		if (!(info->flags & 4))
		{
			for (unsigned int i = 0; i < level->regularPatchCount; i++)
			{
				unsigned int flags = level->regularPatchFlags[i];
				unsigned int converted = flags & 0x3FF;
				if (flags & 0x100)
					converted |= 0x110000;
				if (converted & 0x200)
					converted |= 0x440000;
				level->regularPatchFlags[i] = converted;
			}
			info->flags |= 4;
		}
		if (level->regularPatchCount)
		{
			((IndexBufferWithName)sub_140601970)(&level->regularPatchIndexBuffer, level->regularPatchCount << 5,
			                                     level->regularPatchIndices, "regularPatchIndices");
			sub_1401AC3F0(level->regularPatchIndexBuffer, "regularPatchIndexBufferView",
			              &level->regularPatchIndexBufferView);
			ID3D11Buffer *flagsBuffer;
			sub_1401AC310(level->regularPatchCount << 2, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE,
			              level->regularPatchFlags, "regularPatchFlags", &flagsBuffer);
			sub_1401AC3F0(flagsBuffer, "regularPatchFlagsView", &level->regularPatchFlagsView);
			sub_1401AC5B0(&flagsBuffer);
			if (level->regularPatchCones)
			{
				ID3D11Buffer *conesBuffer;
				sub_1401AC310(level->regularPatchCount << 5, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE,
				              level->regularPatchCones, "regularPatchCones", &conesBuffer);
				sub_1401AC3F0(conesBuffer, "regularPatchConesView", &level->regularPatchConesView);
				sub_1401AC5B0(&conesBuffer);
			}
			else
			{
				sub_1401AC0E0(&level->regularPatchConesView);
			}
		}
		if (level->faceCount)
			((IndexBufferWithName)sub_140601970)(&level->faceIndexBuffer, 12 * level->faceCount, level->faceIndices,
			                                     "faceIndices");
		if (level->facePointBufferSize)
		{
			ID3D11Buffer *buffer;
			sub_1401AC310(level->facePointBufferSize, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE,
			              level->facePoints, "facePoints", &buffer);
			sub_1401AC3F0(buffer, "facePointsView", &level->facePointsView);
			sub_1401AC5B0(&buffer);
		}
		if (level->edgePointCount)
		{
			ID3D11Buffer *buffer;
			sub_1401AC310(8 * level->edgePointCount, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE,
			              level->edgePoints, "edgePoints", &buffer);
			sub_1401AC3F0(buffer, "edgePointsView", &level->edgePointsView);
			sub_1401AC5B0(&buffer);
		}
		if (level->vertexPointBufferSize)
		{
			ID3D11Buffer *buffer;
			sub_1401AC310(level->vertexPointBufferSize, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE,
			              level->vertexPoints, "vertexPoints", &buffer);
			sub_1401AC3F0(buffer, "vertexPointsView", &level->vertexPointsView);
			sub_1401AC5B0(&buffer);
		}
		if (level->normalCount)
		{
			ID3D11Buffer *buffer;
			sub_1401AC310(level->normalBufferSize, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE, level->normals,
			              "normals", &buffer);
			sub_1401AC3F0(buffer, "normalsView", &level->normalsView);
			sub_1401AC5B0(&buffer);
		}
		if (level->transitionPointCount)
		{
			ID3D11Buffer *buffer;
			sub_1401AC310(4 * level->transitionPointCount, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE,
			              level->transitionPoints, "transitionPoints", &buffer);
			sub_1401AC3F0(buffer, "transitionPointsView", &level->transitionPointsView);
			sub_1401AC5B0(&buffer);
		}
	}
}

// ==== BEGIN drawing ====
// The draw-time half (Store 1401B6170-1401B7020, names unknown): what the static model and model draws
// (gfx_d3d/r_draw_staticmodel.cpp, r_draw_xmodel.cpp) call to draw a surface's subdivision level, either as patches
// (the regular patches, through the hull and domain shaders) or as the triangles of the subdivided cache.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_state.h"

#define DXGI_FORMAT_R16_UINT_VALUE 57

// The subdivision settings the frame latched from the dvars (14064DD50, name unknown): the mode (0 off, 1 only where
// a surface allows it: subdiv flag 0x1 clear, 2 always) and the scale of the adaptive factor
extern int unk_14A37D530;
extern float unk_14A37D538;
// Hull and domain shader constant buffer 8 (name unknown): the tessellation settings 1401B6260 writes
extern ID3D11Buffer *unk_1433EE580;

// Store 1401B6170 (name unknown): streams 0 and 1 set to (buffer, offset, stride) each and stream 2 cleared, the
// changed ones (and any between them) bound in one IASetVertexBuffers call: R_SetStreams (gfx_d3d/r_state.h) with a
// second stream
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
		ComCall<void>(prim->device, CTX_IASetVertexBuffers, first, last - first + 1,
		              (ID3D11Buffer *const *)&prim->streamBuffers[first],
		              (const unsigned int *)&prim->streamStrides[first],
		              (const unsigned int *)&prim->streamOffsets[first]);
}

// The tessellation settings in hull and domain shader constant buffer 8
struct GfxSubdivTessConstants
{
	float adaptiveFactor;  // 1 / (scale * 0.001), or FLT_MAX when tessellation isn't adaptive
	float maxFactor;       // 15, or 2^levels when not adaptive
	float levelFactor;     // 2^levels
	int firstLevel;
	int indexOffset;
	unsigned int cameraViewFlag;  // 0x1000000 when the source's cameraView is set
	unsigned int unused[2];       // left as they were on the stack
};

// Store 1401B6260 (name unknown): binds hull and domain shader constant buffer 8 and writes the tessellation
// settings for the levels lod..maxLod into it: adaptive (by the latched scale) when the mode is 2, or 1 and the
// surface allows it, else fixed at 2^levels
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
	ComCall<void>(device, CTX_HSSetConstantBuffers, 8u, 1u, &unk_1433EE580);
	ComCall<long>(device, CTX_Map, unk_1433EE580, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped);
	*(GfxSubdivTessConstants *)mapped.pData = constants;
	ComCall<void>(device, CTX_Unmap, unk_1433EE580, 0u);
}

// Store 1401B6FB0 (name unknown): for a level with regular patches, the patch flags as hull shader resource 0 and the
// patch index buffer (16-bit) as the index buffer
void sub_1401B6FB0(GfxCmdBufPrimState *primState, const XSurface *surf, unsigned int lod)
{
	const XSurfaceSubdivLevel *level = &surf->subdiv->levels[(int)lod];
	if (!level->regularPatchCount)
		return;
	ComCall<void>(primState->device, CTX_HSSetShaderResources, 0u, 1u, &level->regularPatchFlagsView);
	if (primState->indexBuffer != level->regularPatchIndexBuffer)
	{
		primState->indexBuffer = level->regularPatchIndexBuffer;
		ComCall<void>(primState->device, CTX_IASetIndexBuffer, level->regularPatchIndexBuffer,
		              DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
}

// Store 1401B7020 (name unknown): for a level with faces, the face index buffer, and the subdivided vertices as two
// streams from the subdivision cache (the surface's own, or a static model instance's when its flag 0x80 is set,
// starting at the surface's offset there): positions (16 bytes each) from the level's first vertex, then the other
// attributes (a stride from the surface flags) after the level's vertCount positions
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
		ComCall<void>(primState->device, CTX_IASetIndexBuffer, level->faceIndexBuffer, DXGI_FORMAT_R16_UINT_VALUE, 0u);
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
// The GfxBackEndData members the skinned subdivision draws read (names unknown; set in gfx_d3d/r_rendercmds.cpp):
// the previous frame's and this frame's skinned vertex cache
#define BACKEND_SKINNED_CACHE_PREV 0x150C38
#define BACKEND_SKINNED_CACHE 0x150C40
#define CONST_SRC_CODE_MODEL_MOTIONBLUR_VELOCITY_PARMS 63

static inline const GfxVertexBufferState *R_BackEndSkinnedCache(const GfxBackEndData *data, unsigned int offset)
{
	return *(const GfxVertexBufferState *const *)((const char *)data + offset);
}

// The model motion blur velocity scales (registered by 140623EE0, the renderer's dvar registration)
extern const dvar_t *r_mbModelVelocityScalar;
extern const dvar_t *r_mbViewModelVelocityScalar;

// The stride of a surface's attributes after the 16-byte positions in a subdivision cache (by its flags)
static inline unsigned int R_SubdivAttributeStride(unsigned short flags)
{
	if (flags & 0x10)
		return ((~flags & 2) | 8) * 2;
	if (flags & 0x40)
		return 0xC;
	return ((~flags & 2) | 4) * 2;
}

// Store 1401B6B40 (name unknown): the regular patch draw of a skinned surface's subdivision level: the patch flags as
// hull shader resource 0, the patch index buffer, and as streams this frame's skinned cache at `cacheOffset` (for
// level 0 the surface's own vertices; for a later level the previous level's subdivided vertices): positions, then
// the other attributes after them. With motion blur, the model motion blur parameters (the view model's or a
// model's velocity scale, 0, 16, and the previous frame's offset in its cache) and the previous frame's cache as
// vertex shader resource 5.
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
	ComCall<void>(prim->device, CTX_HSSetShaderResources, 0u, 1u, &levels[lod].regularPatchFlagsView);
	if (prim->indexBuffer != levels[lod].regularPatchIndexBuffer)
	{
		prim->indexBuffer = levels[lod].regularPatchIndexBuffer;
		ComCall<void>(prim->device, CTX_IASetIndexBuffer, levels[lod].regularPatchIndexBuffer,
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
	ComCall<void>(prim->device, CTX_VSSetShaderResources, 5u, 1u, &prevView);
}

// Store 1401B6D80 (name unknown): the face draw of a skinned surface's subdivision level: the draw's primitive count
// (two triangles a face; base index and vertex 0), and if there are any, the face index buffer and as streams this
// frame's skinned cache from the level's first vertex at `cacheOffset`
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
		ComCall<void>(prim->device, CTX_IASetIndexBuffer, level->faceIndexBuffer, DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
	const unsigned int stride = R_SubdivAttributeStride(surf->flags);
	const unsigned int offset = (stride + 0x10) * level->vertOffset + cacheOffset;
	ID3D11Buffer *cache = R_BackEndSkinnedCache(data, BACKEND_SKINNED_CACHE)->rawBuffer;
	sub_1401B6170(prim, cache, offset, 0x10u, cache, level->vertCount * 0x10 + offset, stride);
}

// A set of up to 16 lights (name unknown): their indices into unk_1433E7B60
struct GfxSubdivLightSet
{
	int count;
	int indices[16];
};
static_assert(sizeof(GfxSubdivLightSet) == 0x44, "GfxSubdivLightSet");

extern GfxSubdivLightSet unk_1433EC360[];
extern float unk_1433E7B60[][12];
// Pixel shader constant buffer 10 (name unknown): 16 entries of three float4s, made by 14065FDD0
extern ID3D11Buffer *unk_14A37D660;

// Store 1401B32B0 (name unknown): fills pixel shader constant buffer 10 with set `index`'s entries (three float4s
// each), the count as a float in the first entry's .w, and binds it
void sub_1401B32B0(int index, GfxCmdBufState *state)
{
	const GfxSubdivLightSet *set = &unk_1433EC360[index];
	D3D11_MAPPED_SUBRESOURCE mapped;
	ComCall<long>(state->prim.device, CTX_Map, unk_14A37D660, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped);
	float (*out)[12] = (float (*)[12])mapped.pData;
	for (int i = 0; i < set->count; i++)
		__builtin_memcpy(out[i], unk_1433E7B60[set->indices[i]], sizeof(out[i]));
	out[0][3] = (float)set->count;
	ComCall<void>(state->prim.device, CTX_Unmap, unk_14A37D660, 0u);
	ComCall<void>(state->prim.device, CTX_PSSetConstantBuffers, 10u, 1u, &unk_14A37D660);
}
// ==== END drawing ====
