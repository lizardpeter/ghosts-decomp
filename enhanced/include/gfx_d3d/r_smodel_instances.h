// P0126, P0129. Visible static instances: lit (1), unlit (2), ambient (3).
#pragma once
#include <immintrin.h>
#include "gfx_d3d/r_smodel_matrix.h"
#include "simd/cpu.h"

void R_SetModelLightingCoords(unsigned int handle, float *out);

// A probe index occupies one byte. A pass without a probe can draw all indices.
static constexpr unsigned int SMODEL_ANY_PROBE = 256;

template<int N>
static __attribute__((target("avx2"))) unsigned int R_SModelAVX2(const GfxStaticModelDrawInst *models,
	const unsigned short *list, unsigned int count, float *world, float *light, unsigned int probe)
{
	unsigned int i;
	for (i = 0; i < count; ++i)
	{
		const GfxStaticModelDrawInst &model = models[list[i]];
		if (N == 1 && probe != SMODEL_ANY_PROBE && model.reflectionProbeIndex != probe)
			break;
		const float *p = model.placement;
		const __m256 scale = _mm256_set1_ps(p[12]);
		// x, y: three consecutive axes packed in nine floats. Both unaligned reads
		// stay within placement[0..12], including on the last instance.
		const __m256 axes = _mm256_mul_ps(_mm256_loadu_ps(p + 3), scale);
		const __m256 xy = _mm256_permutevar8x32_ps(axes, _mm256_setr_epi32(0,3,6,0,1,4,7,1));
		const __m128 origin = _mm_add_ps(_mm_and_ps(_mm_loadu_ps(p), g_keepXYZ), g_unit);
		// z, w: mask before scaling so negative scales still produce -0 in w.
		const __m256 zAxis = _mm256_mul_ps(_mm256_blend_ps(_mm256_setzero_ps(), _mm256_loadu_ps(p + 5), 0x49), scale);
		const __m256 zw = _mm256_permutevar8x32_ps(zAxis, _mm256_setr_epi32(0,3,6,1,1,1,1,1));
		// Insert origin.xyz and 1 at the end of each column pair. Only the low
		// four lanes are selected from t.
		const __m256 t = _mm256_castps128_ps256(origin);
		const __m256 tx = _mm256_permutevar8x32_ps(t, _mm256_setr_epi32(0,0,0,0,0,0,0,1));
		const __m256 tz = _mm256_permutevar8x32_ps(t, _mm256_setr_epi32(0,0,0,2,0,0,0,3));
		_mm256_storeu_ps(world + i * 16, _mm256_blend_ps(xy, tx, 0x88));
		_mm256_storeu_ps(world + i * 16 + 8, _mm256_blend_ps(zw, tz, 0x88));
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
