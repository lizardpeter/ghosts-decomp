// P0125: process a frame's immutable model lighting update headers in submission order.
#pragma once
#include <immintrin.h>
#include "simd/cpu.h"

struct GfxModelLightingUpdate
{
	unsigned short lightingTexel;
	unsigned char kind;
	unsigned char rest[0x75];
};
static_assert(sizeof(GfxModelLightingUpdate) == 0x78, "GfxModelLightingUpdate");

void sub_140680790(const GfxModelLightingUpdate *update, unsigned char *texels);

static inline void R_WriteActiveLight(const GfxModelLightingUpdate *u, unsigned char *buffer, unsigned pitch,
                                      int &start, int &end)
{
	const unsigned texel = u->lightingTexel;
	const int row = (texel >> 7) * 4;
	sub_140680790(u, buffer + (pitch * row + 32u * (texel & 127)));
	if (row < start) start = row;
	if (row > end) end = row;
}

__attribute__((noinline))
static void R_WriteLightTail(const GfxModelLightingUpdate *u, unsigned count, unsigned char *buffer,
                                    unsigned pitch, int &start, int &end)
{
	for (unsigned i = 0; i < count; ++i)
		if (u[i].kind)
			R_WriteActiveLight(u + i, buffer, pitch, start, end);
}

// Use the scalar scan when the first 32 entries are mostly active, mostly
// empty, or arranged in long runs. Its branch is then cheap to predict.
static inline bool R_MixedLightBatch(unsigned mask)
{
	unsigned x = (mask ^ (mask >> 1)) & 0x7fffffffu;
	x -= (x >> 1) & 0x55555555u;
	x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
	x = (x + (x >> 4)) & 0x0f0f0f0fu;
	// Sum the four byte counts without requiring POPCNT on the host.
	const unsigned changes = _mm_cvtsi128_si32(_mm_sad_epu8(_mm_cvtsi32_si128(x), _mm_setzero_si128()));
	return changes >= 13 && changes <= 19;
}

__attribute__((target("avx2")))
static inline unsigned R_LightMask(const GfxModelLightingUpdate *u)
{
	// Read bytes 0..3 of each complete record. Only byte 2 determines activity.
	const __m256i offsets = _mm256_setr_epi32(0,120,240,360,480,600,720,840);
	const __m256i headers = _mm256_i32gather_epi32((const int *)u, offsets, 1);
	const __m256i kinds = _mm256_and_si256(headers, _mm256_set1_epi32(0xff0000));
	const __m256i live = _mm256_cmpgt_epi32(kinds, _mm256_setzero_si256());
	return _mm256_movemask_ps(_mm256_castsi256_ps(live));
}

__attribute__((target("avx2")))
static void R_WriteLightsAVX2(const GfxModelLightingUpdate *u, unsigned count, unsigned char *buffer,
                               unsigned pitch, int &start, int &end)
{
	const GfxModelLightingUpdate *first = u;
	for (; count >= 32; u += 32, count -= 32)
	{
		unsigned mask = R_LightMask(u) | (R_LightMask(u + 8) << 8) |
		                (R_LightMask(u + 16) << 16) | (R_LightMask(u + 24) << 24);
		if (u == first && !R_MixedLightBatch(mask))
			return R_WriteLightTail(u, count, buffer, pitch, start, end);
		while (mask)
		{
			const unsigned index = __builtin_ctz(mask);
			R_WriteActiveLight(u + index, buffer, pitch, start, end);
			mask &= mask - 1;
		}
	}
	R_WriteLightTail(u, count, buffer, pitch, start, end);
}

static inline void R_WriteLights(const GfxModelLightingUpdate *u, unsigned count, unsigned char *buffer,
                                 unsigned pitch, int &start, int &end)
{
	if (count >= 3072 && IW6_HasAVX2())
		R_WriteLightsAVX2(u, count, buffer, pitch, start, end);
	else
		R_WriteLightTail(u, count, buffer, pitch, start, end);
}
