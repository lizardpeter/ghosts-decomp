// enhanced/gfx_vk/r_draw_bsp.cpp: gfx_d3d/r_draw_bsp.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/r_draw_bsp.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_state.h"

#include "vk_engine.h"

// Store 14061B810 (PS4 PDB R_SetStreamSource(GfxCmdBufPrimState *, ID3D11Buffer *, unsigned int, unsigned int,
// unsigned int), gfx_d3d/r_state.h:1552): binds one vertex stream and unbinds streams 1 and 2, setting only the
// range of slots whose cached buffer, offset or stride changed (the vertex count is unused)
void R_SetStreamSource(GfxCmdBufPrimState *primState, ID3D11Buffer *vb, unsigned int vertexOffset,
                       unsigned int vertexStride, unsigned int vertexCount)
{
	unsigned int firstStream;
	unsigned int lastStream;

	(void)vertexCount;
	firstStream = 3;
	lastStream = 3;
	if (primState->streamBuffers[0] != vb || primState->streamOffsets[0] != vertexOffset
	    || primState->streamStrides[0] != vertexStride)
	{
		primState->streamBuffers[0] = vb;
		primState->streamOffsets[0] = vertexOffset;
		primState->streamStrides[0] = vertexStride;
		firstStream = 0;
		lastStream = 0;
	}
	if (primState->streamBuffers[1] || primState->streamOffsets[1] || primState->streamStrides[1])
	{
		lastStream = 1;
		primState->streamBuffers[1] = nullptr;
		primState->streamOffsets[1] = 0;
		primState->streamStrides[1] = 0;
		if (firstStream != 0)
			firstStream = 1;
	}
	if (primState->streamBuffers[2] || primState->streamOffsets[2] || primState->streamStrides[2])
	{
		lastStream = 2;
		primState->streamBuffers[2] = nullptr;
		primState->streamOffsets[2] = 0;
		primState->streamStrides[2] = 0;
		if (firstStream > 1)
			firstStream = 2;
	}
	if (firstStream != 3)
		VkSetVertexBuffers(primState->device, firstStream, lastStream - firstStream + 1, &primState->streamBuffers[firstStream], &primState->streamStrides[firstStream], &primState->streamOffsets[firstStream]);
}

// A world surface's triangles (PS4 PDB srfTriangles_t; GfxSurface starts with the same fields)
struct srfTriangles_t
{
	unsigned int vertexLayerData;  // byte offset of the surface's layer data in the layer vertex buffer
	unsigned int firstVertex;
	float maxEdgeLength;
	unsigned short vertexCount;
	unsigned short triCount;
	unsigned int baseIndex;
};
static_assert(sizeof(srfTriangles_t) == 0x14, "srfTriangles_t");

extern const int g_layerDataStride[];  // per MaterialVertexDeclType: 0 when the declaration has no layer
extern GfxWorldDraw *g_worldDraw;     // gfx_d3d/r_init.cpp: the drawn world's GfxWorldDraw

// PS4 PDB R_SetDoubleStreamSource (gfx_d3d/r_state.h:1591), inline in the Store build: binds two vertex streams and
// unbinds stream 2, setting only the range of slots that changed
static inline void R_SetDoubleStreamSource(GfxCmdBufPrimState *primState, ID3D11Buffer *vb0, unsigned int vertexOffset0,
                                           unsigned int vertexStride0, ID3D11Buffer *vb1, unsigned int vertexOffset1,
                                           unsigned int vertexStride1, unsigned int vertexCount)
{
	unsigned int firstStream;
	unsigned int lastStream;

	(void)vertexCount;
	firstStream = 3;
	lastStream = 3;
	if (primState->streamBuffers[0] != vb0 || primState->streamOffsets[0] != vertexOffset0
	    || primState->streamStrides[0] != vertexStride0)
	{
		primState->streamBuffers[0] = vb0;
		primState->streamOffsets[0] = vertexOffset0;
		primState->streamStrides[0] = vertexStride0;
		firstStream = 0;
		lastStream = 0;
	}
	if (primState->streamBuffers[1] != vb1 || primState->streamOffsets[1] != vertexOffset1
	    || primState->streamStrides[1] != vertexStride1)
	{
		lastStream = 1;
		primState->streamBuffers[1] = vb1;
		primState->streamOffsets[1] = vertexOffset1;
		primState->streamStrides[1] = vertexStride1;
		if (firstStream != 0)
			firstStream = 1;
	}
	if (primState->streamBuffers[2] || primState->streamOffsets[2] || primState->streamStrides[2])
	{
		lastStream = 2;
		primState->streamBuffers[2] = nullptr;
		primState->streamOffsets[2] = 0;
		primState->streamStrides[2] = 0;
		if (firstStream > 1)
			firstStream = 2;
	}
	if (firstStream != 3)
		VkSetVertexBuffers(primState->device, firstStream, lastStream - firstStream + 1, &primState->streamBuffers[firstStream], &primState->streamStrides[firstStream], &primState->streamOffsets[firstStream]);
}

// Store 1406137E0 (PS4 PDB R_SetStreamsForBspSurface(GfxCmdBufPrimState *, const srfTriangles_t *),
// gfx_d3d/r_draw_bsp.cpp:288; the stream setters inlined): the world vertex buffer at the surface's first vertex
// (0x2C bytes a vertex), with the layer buffer as a second stream when the vertex declaration has layer data
void R_SetStreamsForBspSurface(GfxCmdBufPrimState *primState, const srfTriangles_t *__restrict tris)
{
	unsigned int vertexOffset0;

	vertexOffset0 = 0x2C * tris->firstVertex;
	if (!g_layerDataStride[primState->vertDeclType])
	{
		R_SetStreamSource(primState, g_worldDraw->vd.worldVb, vertexOffset0, 0x2C, tris->vertexCount);
		return;
	}
	R_SetDoubleStreamSource(primState, g_worldDraw->vd.worldVb, vertexOffset0, 0x2C, g_worldDraw->vld.layerVb,
	                        tris->vertexLayerData, g_layerDataStride[primState->vertDeclType], tris->vertexCount);
}

// ---- lit world triangles --------------------------------------------------------------------------------------------

struct GfxBspSurfIter
{
	const unsigned int *current;
	const unsigned int *end;
	const unsigned int *mark;
};

// PS4 PDB GfxTrianglesDrawStream (the same layout in the Store build)
struct GfxTrianglesDrawStream
{
	const void *viewProjectionMatrix;
	const void *projectionMatrix;
	float viewOrigin[3];
	int needSubdomain;
	GfxBspSurfIter *bspSurfIter;
	const GfxTexture *reflectionProbeTexture;
	const GfxTexture *lightmapPrimaryTexture;
	const GfxTexture *lightmapSecondaryTexture;
	unsigned int customSamplerFlags;
};
static_assert(__builtin_offsetof(GfxTrianglesDrawStream, customSamplerFlags) == 0x40, "GfxTrianglesDrawStream");

// The draw of one run of surfaces (the PS4's R_GetDrawStreamSubdomainLevel and the indexed or instanced draw, out of
// line in the Store build)
void sub_140613320(GfxTrianglesDrawStream *drawStream, GfxCmdBufPrimState *primState, const GfxSurface *surf,
                   unsigned int count, int primCount);

extern void *unk_14A34B558;  // rgp.world

// Store 140613550 (PS4 R_DrawTrianglesLit, gfx_d3d/r_draw_bsp.cpp:701): the iterator's runs of world surfaces, each
// a header (the count of surfaces after the first, bit 16 for the list's end) and the first surface's index. Where the
// surface's lightmap and probe change, the reflection probe (slot 1, customSamplerFlags & 1), secondary (slot 3, & 4)
// and primary (slot 2, & 2) lightmaps are bound when they changed, their caches dropped when the pass samples none;
// the vertex streams are set when the first vertex changes, then the run's triangles drawn. The PS4 server binds no
// textures
void R_DrawTrianglesLit(GfxTrianglesDrawStream *__restrict drawStream, GfxCmdBufContext context)
{
	unsigned int customSamplerFlags;
	unsigned int useReflectionProbe;
	unsigned int useLightmapSecondary;
	unsigned int useLightmapPrimary;
	const GfxTexture *reflectionProbeTexture;
	const GfxTexture *lightmapPrimaryTexture;
	const GfxTexture *lightmapSecondaryTexture;
	const GfxTexture *reflectionProbeTextures;
	const GfxTexture *lightmapSecondaryTextures;
	const GfxTexture *lightmapPrimaryTextures;
	const GfxTexture *texture;
	GfxBspSurfIter *bspSurfIter;
	GfxCmdBufState *state;
	ID3D11DeviceContext *device;
	unsigned int header;
	unsigned int surfIndex;
	unsigned int count;
	unsigned short lastLaf;
	unsigned int lastFirstVertex;
	const GfxSurface *surfaces;
	const GfxSurface *surf;
	const GfxSurface *lastSurf;
	unsigned long long laf;
	int indexCount;

	customSamplerFlags = drawStream->customSamplerFlags;
	reflectionProbeTexture = drawStream->reflectionProbeTexture;
	lightmapPrimaryTexture = drawStream->lightmapPrimaryTexture;
	lightmapSecondaryTexture = drawStream->lightmapSecondaryTexture;
	useReflectionProbe = customSamplerFlags & 1;
	useLightmapPrimary = customSamplerFlags & 2;
	useLightmapSecondary = customSamplerFlags & 4;
	bspSurfIter = drawStream->bspSurfIter;
	state = context.state;
	device = state->prim.device;
	reflectionProbeTextures = g_worldDraw->reflectionProbeTextures;
	lightmapSecondaryTextures = g_worldDraw->lightmapSecondaryTextures;
	lightmapPrimaryTextures = g_worldDraw->lightmapPrimaryTextures;
	lastLaf = 0xFF20;
	lastFirstVertex = 0xFFFFFFFF;
	header = *bspSurfIter->current;
	do
	{
		count = header & 0xFFFF;
		bspSurfIter->current++;
		surfIndex = *bspSurfIter->current;
		bspSurfIter->current++;
		surfaces = ((const GfxWorld *)unk_14A34B558)->dpvs.surfaces;
		surf = &surfaces[surfIndex];
		laf = surf->laf;
		if ((unsigned short)laf != lastLaf)
		{
			lastLaf = (unsigned short)laf;
			if (!useReflectionProbe)
			{
				reflectionProbeTexture = nullptr;
			}
			else
			{
				texture = &reflectionProbeTextures[(laf >> 8) & 0xFF];
				if (reflectionProbeTexture != texture)
				{
					reflectionProbeTexture = texture;
					VkSetShaderResources(device, GFXVK_PS, 1u, 1u, &texture->shaderView);
				}
			}
			if (!useLightmapSecondary)
			{
				lightmapSecondaryTexture = nullptr;
			}
			else
			{
				texture = &lightmapSecondaryTextures[laf & 0xFF];
				if (lightmapSecondaryTexture != texture)
				{
					lightmapSecondaryTexture = texture;
					VkSetShaderResources(device, GFXVK_PS, 3u, 1u, &texture->shaderView);
				}
			}
			if (!useLightmapPrimary)
			{
				lightmapPrimaryTexture = nullptr;
			}
			else
			{
				texture = &lightmapPrimaryTextures[laf & 0xFF];
				if (lightmapPrimaryTexture != texture)
				{
					lightmapPrimaryTexture = texture;
					VkSetShaderResources(device, GFXVK_PS, 2u, 1u, &texture->shaderView);
				}
			}
		}
		lastSurf = &((const GfxWorld *)unk_14A34B558)->dpvs.surfaces[surfIndex + count];
		indexCount = (int)(3 * lastSurf->triCount - surf->baseIndex + lastSurf->baseIndex);
		if (lastFirstVertex != surf->firstVertex)
		{
			lastFirstVertex = surf->firstVertex;
			R_SetStreamsForBspSurface(&state->prim, (const srfTriangles_t *)surf);
		}
		sub_140613320(drawStream, &state->prim, surf, count, indexCount / 3);
		header = *bspSurfIter->current;
	} while (!((header >> 16) & 1));
	drawStream->reflectionProbeTexture = reflectionProbeTexture;
	drawStream->lightmapPrimaryTexture = lightmapPrimaryTexture;
	drawStream->lightmapSecondaryTexture = lightmapSecondaryTexture;
}
#endif
