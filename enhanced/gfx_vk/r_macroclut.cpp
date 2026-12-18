// enhanced/gfx_vk/r_macroclut.cpp: gfx_d3d/r_macroclut.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/r_macroclut.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"

#define IW6_SOURCE "gfx_d3d/r_macroclut.cpp"
#include <iw6_static.h>

#define MACROCLUT_SIZE 16
#define MACROCLUT_TEXELS (MACROCLUT_SIZE * MACROCLUT_SIZE * MACROCLUT_SIZE)
#define MACROCLUT_CACHE_COUNT 6

struct GfxColorizationSet  // 0x100 (PS4 PDB): end points, the alternate mask and five colorizations, then flags
{
	unsigned char data[0x100];
};

struct R_Macroclut_SrcColor  // 0xC
{
	float r;
	float g;
	float b;
};

struct R_Macroclut_Cache  // 0x110
{
	unsigned int lastUsedFrameIndex;
	GfxImage *image;
	GfxColorizationSet colorizationSet;
};
static_assert(sizeof(R_Macroclut_Cache) == 0x110, "R_Macroclut_Cache");

struct R_Macroclut_GenerateCmd
{
	unsigned char cacheIndex;
};

struct R_Macroclut_Internal  // 0x10668
{
	unsigned int frameIndex;
	R_Macroclut_Cache caches[MACROCLUT_CACHE_COUNT];
	R_Macroclut_SrcColor srcTexels[MACROCLUT_TEXELS];
	unsigned int intermediateBuffer[MACROCLUT_TEXELS];
};
static_assert(__builtin_offsetof(R_Macroclut_Internal, srcTexels) == 0x668, "R_Macroclut_Internal");
static_assert(__builtin_offsetof(R_Macroclut_Internal, intermediateBuffer) == 0xC668, "R_Macroclut_Internal");

IW6_STATIC R_Macroclut_Internal s_Macroclut IW6_AT("", "s_Macroclut");

// PS4 PDB R_Macroclut_Gen_LowMidHighColorize (r_macroclut.cpp; Store 1401B0700): colorizes count source colours into
// packed texels
void R_Macroclut_Gen_LowMidHighColorize(unsigned int *outTexels, const R_Macroclut_SrcColor *srcTexels,
                                        unsigned int count, const GfxColorizationSet *colorizationSet);

#include "vk_engine.h"

// PS4 PDB R_Macroclut_Generate (r_macroclut.cpp:700; Store 1401B0F00): maps the cache's texture (WRITE_DISCARD) and
// colorizes straight into it when its pitches are the packed 16 texels per row and 256 per slice, otherwise into the
// intermediate buffer and then row by row into the mapping. The lock is only held around Map and Unmap
const GfxImage *R_Macroclut_Generate(const R_Macroclut_Cache *cache)
{
	GfxImage *image;
	D3D11_MAPPED_SUBRESOURCE mapped;
	unsigned int *dest;
	unsigned int *src;
	bool repack;
	int slice;
	int row;

	image = cache->image;
	R_LockImmediateContext();
	VkMap(dx.immediateContext, image->texture.basemap.resource, 0u, D3D11_MAP_WRITE_DISCARD, &mapped);
	R_UnlockImmediateContext();
	mapped.RowPitch >>= 2;
	repack = !(mapped.RowPitch == MACROCLUT_SIZE && mapped.DepthPitch >> 2 == MACROCLUT_SIZE * MACROCLUT_SIZE);
	src = repack ? s_Macroclut.intermediateBuffer : (unsigned int *)mapped.pData;
	R_Macroclut_Gen_LowMidHighColorize(src, s_Macroclut.srcTexels, MACROCLUT_TEXELS, &cache->colorizationSet);
	if (repack)
	{
		dest = (unsigned int *)mapped.pData;
		for (slice = MACROCLUT_SIZE; slice; --slice)
		{
			for (row = MACROCLUT_SIZE; row; --row)
			{
				for (int texel = 0; texel < MACROCLUT_SIZE; ++texel)
					dest[texel] = src[texel];
				src += MACROCLUT_SIZE;
				dest += mapped.RowPitch;
			}
			dest += (mapped.DepthPitch >> 2) - mapped.RowPitch * MACROCLUT_SIZE;
		}
	}
	R_LockImmediateContext();
	VkUnmap(dx.immediateContext, image->texture.basemap.resource, 0u);
	R_UnlockImmediateContext();
	return image;
}

// PS4 PDB R_Macroclut_ExecuteGenerateCmd (r_macroclut.cpp:883; Store 1401B06E0): the worker command that builds a cache
void R_Macroclut_ExecuteGenerateCmd(const R_Macroclut_GenerateCmd *cmd)
{
	R_Macroclut_Generate(&s_Macroclut.caches[cmd->cacheIndex]);
}
#endif
