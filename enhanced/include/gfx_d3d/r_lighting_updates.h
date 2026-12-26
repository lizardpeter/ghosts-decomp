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
	int lo = start, hi = end;
	for (unsigned i = 0; i < count; ++i)
		if (u[i].kind)
			R_WriteActiveLight(u + i, buffer, pitch, lo, hi);
	start = lo;
	end = hi;
}

// P0131. Load only the kind bytes. Hardware gathers fetch four bytes per
// update and can serialize the unrelated cache misses of this 120-byte stride.
__attribute__((target("avx2")))
static inline __m128i R_LightKinds16(const GfxModelLightingUpdate *u)
{
	return _mm_setr_epi8(u[0].kind, u[1].kind, u[2].kind, u[3].kind,
	                     u[4].kind, u[5].kind, u[6].kind, u[7].kind,
	                     u[8].kind, u[9].kind, u[10].kind, u[11].kind,
	                     u[12].kind, u[13].kind, u[14].kind, u[15].kind);
}

__attribute__((target("avx2")))
static inline unsigned R_LightMask32(const GfxModelLightingUpdate *u)
{
	const __m256i kinds = _mm256_set_m128i(R_LightKinds16(u + 16), R_LightKinds16(u));
	const __m256i inactive = _mm256_cmpeq_epi8(kinds, _mm256_setzero_si256());
	return ~(unsigned)_mm256_movemask_epi8(inactive);
}

__attribute__((target("avx2")))
static void R_WriteLightMasks(const GfxModelLightingUpdate *u, unsigned count, unsigned char *buffer,
                              unsigned pitch, int &start, int &end, unsigned mask)
{
	// Collect the next complete block before calling the writer. Immutable
	// headers can be read ahead, but writes must stay in submission order.
	int lo = start, hi = end;
	for (; count >= 32; u += 32, count -= 32)
	{
		const unsigned next = count >= 64 ? R_LightMask32(u + 32) : 0;
		while (mask)
		{
			const unsigned index = __builtin_ctz(mask);
			R_WriteActiveLight(u + index, buffer, pitch, lo, hi);
			mask &= mask - 1;
		}
		mask = next;
	}
	start = lo;
	end = hi;
	R_WriteLightTail(u, count, buffer, pitch, start, end);
}

// On long mixed lists, walk sequentially and prefetch two cache lines
// 64 updates ahead. Stop before either hint can leave the list, then
// process the last two blocks with the same ordered masks as shorter lists.
__attribute__((target("avx2")))
static void R_StreamLights(const GfxModelLightingUpdate *u, unsigned count, unsigned char *buffer,
                          unsigned pitch, int &start, int &end)
{
	constexpr unsigned ahead = 64;
	int lo = start, hi = end;
	for (; count > ahead; ++u, --count)
	{
		__builtin_prefetch(u + ahead);
		__builtin_prefetch(u[ahead].rest + 61);
		if (u->kind)
			R_WriteActiveLight(u, buffer, pitch, lo, hi);
	}
	start = lo;
	end = hi;
	if (count < 32)
		return R_WriteLightTail(u, count, buffer, pitch, start, end);
	R_WriteLightMasks(u, count, buffer, pitch, start, end, R_LightMask32(u));
}

__attribute__((target("avx2")))
static void R_WriteLightsAVX2(const GfxModelLightingUpdate *u, unsigned count, unsigned char *buffer,
                              unsigned pitch, int &start, int &end)
{
	if (count < 32)
		return R_WriteLightTail(u, count, buffer, pitch, start, end);
	// Predictable first blocks still favor the scalar walk.
	const unsigned mask = R_LightMask32(u);
	const unsigned changes = IW6_CountBits((mask ^ (mask >> 1)) & 0x7fffffffu);
	if (changes < 13 || changes > 19)
		return R_WriteLightTail(u, count, buffer, pitch, start, end);
	if (count >= 6144)
		return R_StreamLights(u, count, buffer, pitch, start, end);

	R_WriteLightMasks(u, count, buffer, pitch, start, end, mask);
}

static inline void R_WriteLights(const GfxModelLightingUpdate *u, unsigned count, unsigned char *buffer,
                                 unsigned pitch, int &start, int &end)
{
	if (count >= 3072 && IW6_HasAVX2())
		R_WriteLightsAVX2(u, count, buffer, pitch, start, end);
	else
		R_WriteLightTail(u, count, buffer, pitch, start, end);
}
