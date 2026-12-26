// P0126, P0129, P0132. Visible static instances: lit (1), unlit (2), ambient (3).
#pragma once
#include <immintrin.h>
#include "gfx_d3d/r_smodel_matrix.h"
#include "simd/cpu.h"

void R_SetModelLightingCoords(unsigned int handle, float *out);

// A probe index occupies one byte. A pass without a probe can draw all indices.
static constexpr unsigned int SMODEL_ANY_PROBE = 256;

static inline __attribute__((target("avx2"), always_inline)) void R_StoreStaticMatrixAVX2(
	const GfxStaticModelDrawInst &model, float *world)
{
	const float *p = model.placement;
	const __m256 scale = _mm256_set1_ps(p[12]);
	// x, y: three consecutive axes packed in nine floats. Both unaligned reads
	// stay within placement[0..12], including on the last instance.
	const __m256 axes = _mm256_mul_ps(_mm256_loadu_ps(p + 3), scale);
	// Route the origin once into spare lanes of the two scaled vectors.
	// x and y occupy lanes 2 and 5 of axes. z and 1 occupy lanes 4 and 7
	// of zAxis. Lane 7 of origin is a guaranteed +0 for the homogeneous 1.
	// Add +0 to xyz as the SSE helper does, including for a signed zero.
	const __m256 origin = _mm256_zextps128_ps256(_mm_loadu_ps(p));
	// Copy xyz into unused lanes too so Clang can select one full-width permute.
	const __m256 placed = _mm256_permutevar8x32_ps(origin, _mm256_setr_epi32(0,1,0,2,2,1,0,7));
	const __m256 t = _mm256_add_ps(placed, _mm256_setr_ps(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f));
	// Mask before scaling so the w column keeps the scale's sign on zero.
	const __m256 zAxis = _mm256_mul_ps(_mm256_blend_ps(_mm256_setzero_ps(), _mm256_loadu_ps(p + 5), 0x49), scale);
	const __m256 xy = _mm256_permutevar8x32_ps(_mm256_blend_ps(axes, t, 0x24),
	                                           _mm256_setr_epi32(0,3,6,2,1,4,7,5));
	const __m256 zw = _mm256_permutevar8x32_ps(_mm256_blend_ps(zAxis, t, 0x90),
	                                           _mm256_setr_epi32(0,3,6,4,1,1,1,7));
	_mm256_storeu_ps(world, xy);
	_mm256_storeu_ps(world + 8, zw);
}

template<int N>
static __attribute__((target("avx2"))) unsigned int R_SModelAVX2(const GfxStaticModelDrawInst *models,
	const unsigned short *list, unsigned int count, float *world, float *light, unsigned int probe)
{
	unsigned int i = 0;
	if (N == 2)
	{
		// Resolve four independent placements before transforming them. Unlit draws
		// have no probe boundaries, callbacks or secondary output stream.
		const unsigned int end = count & ~3u;
		for (; i < end; i += 4, world += 64)
		{
			const auto &m0 = models[list[i]];
			const auto &m1 = models[list[i + 1]];
			const auto &m2 = models[list[i + 2]];
			const auto &m3 = models[list[i + 3]];
			R_StoreStaticMatrixAVX2(m0, world);
			R_StoreStaticMatrixAVX2(m1, world + 16);
			R_StoreStaticMatrixAVX2(m2, world + 32);
			R_StoreStaticMatrixAVX2(m3, world + 48);
		}
	}
	for (; i < count; ++i, world += 16)
	{
		const GfxStaticModelDrawInst &model = models[list[i]];
		if (N == 1 && probe != SMODEL_ANY_PROBE && model.reflectionProbeIndex != probe)
			break;
		R_StoreStaticMatrixAVX2(model, world);
		if (N == 3)
			_mm_storeu_ps(light + i * 4, _mm_loadu_ps(model.groundLighting));
		if (N == 1)
			R_SetModelLightingCoords(model.lightingHandle, light + i * 4);
	}
	return i;
}

// B0088: the world and ambient buffers hold 0x2000 / 64 and 0x800 / 16 entries.
static inline unsigned int R_StaticInstanceBatch(unsigned int count)
{
	return count > 128 ? 128 : count;
}

template<int N>
static inline unsigned int R_FillStaticInstances(const GfxStaticModelDrawInst *models, const unsigned short *list,
                                                unsigned int count, float *world, float *light,
                                                unsigned int probe = SMODEL_ANY_PROBE)
{
	// The AVX2 shuffle assumes the ordinary XYZ mask. Keep the general SSE
	// helper for short runs, older CPUs and alternative masks.
	const __m128i xyz = _mm_set_epi32(0, -1, -1, -1);
	if (count >= (N == 1 ? 16u : 8u)
	    && (N != 1 || probe == SMODEL_ANY_PROBE || models[list[1]].reflectionProbeIndex == probe)
	    && IW6_HasAVX2()
	    && _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_castps_si128(g_keepXYZ), xyz)) == 0xffff)
		return R_SModelAVX2<N>(models, list, count, world, light, probe);

	unsigned int i;
	for (i = 0; i < count; ++i)
	{
		const GfxStaticModelDrawInst &model = models[list[i]];
		if (N == 1 && probe != SMODEL_ANY_PROBE && model.reflectionProbeIndex != probe)
			break;
		R_GetStaticModelWorldMat(&model, (__m128 *)(world + 16 * i));
		if (N == 3)
			_mm_storeu_ps(light + i * 4, _mm_loadu_ps(model.groundLighting));
		if (N == 1)
			R_SetModelLightingCoords(model.lightingHandle, light + i * 4);
	}
	return i;
}
