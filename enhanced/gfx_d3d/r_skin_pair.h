// P0123. Each 128-bit half follows the SSE operation order for one bone.
// Compile only these helpers for AVX2. No FMA or cross-bone reductions.
#pragma once
#include <immintrin.h>
#include "xanim/bone_matrices.h"

#define SKIN_AVX2 __attribute__((target("avx2")))
#define PAIR_SHUF(v,x,y,z,w) _mm256_shuffle_ps(v,v,_MM_SHUFFLE(w,z,y,x))

static SKIN_AVX2 inline __m256 SkinLoadPair(const float *a, const float *b)
{
	return _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(a)), _mm_loadu_ps(b), 1);
}

template<bool inverse>
static SKIN_AVX2 inline void SkinAxes(const DObjAnimMat *m, __m256 *rows)
{
	const __m256 q = SkinLoadPair(m[0].quat, m[1].quat);
	const __m256 t = SkinLoadPair(m[0].trans, m[1].trans);
	const __m256 s = _mm256_mul_ps(q, PAIR_SHUF(t,3,3,3,3));
	const __m256 sq = _mm256_mul_ps(s, q);
	const __m256 p = _mm256_mul_ps(PAIR_SHUF(s,0,1,0,3), PAIR_SHUF(q,1,2,2,3));
	const __m256 r = _mm256_mul_ps(PAIR_SHUF(s,2,0,1,3), PAIR_SHUF(q,3,3,3,3));
	const __m256 d = _mm256_sub_ps(_mm256_set1_ps(1), _mm256_add_ps(PAIR_SHUF(sq,2,2,1,3), PAIR_SHUF(sq,1,0,0,3)));
	const __m256 a = inverse ? _mm256_sub_ps(p,r) : _mm256_add_ps(p,r);
	const __m256 b = inverse ? _mm256_add_ps(p,r) : _mm256_sub_ps(p,r);
	const __m256 diag = _mm256_blend_ps(d, _mm256_setzero_ps(), 0x88);
	rows[0] = _mm256_blend_ps(_mm256_blend_ps(diag, PAIR_SHUF(a,3,0,3,3), 0x22), b, 0x44);
	rows[1] = _mm256_blend_ps(_mm256_blend_ps(diag, PAIR_SHUF(a,3,3,1,3), 0x44), b, 0x11);
	rows[2] = _mm256_blend_ps(_mm256_blend_ps(diag, PAIR_SHUF(a,2,3,3,3), 0x11), b, 0x22);
}

static SKIN_AVX2 inline __m256 SkinTransform(__m256 v, const __m256 *axis)
{
	const __m256 x = _mm256_mul_ps(PAIR_SHUF(v,0,0,0,0), axis[0]);
	const __m256 y = _mm256_mul_ps(PAIR_SHUF(v,1,1,1,1), axis[1]);
	return _mm256_add_ps(_mm256_add_ps(x,y), _mm256_mul_ps(PAIR_SHUF(v,2,2,2,2), axis[2]));
}

static SKIN_AVX2 void SkinPair(const DObjAnimMat *base, const DObjAnimMat *pose, DObjSkelMat *out)
{
	__m256 inv[3], axis[3];
	SkinAxes<true>(base, inv);
	SkinAxes<false>(pose, axis);
	const __m256 offset = SkinTransform(SkinLoadPair(base[0].trans, base[1].trans), inv);
	const __m256 neg = _mm256_xor_ps(offset, _mm256_set1_ps(-0.0f));
	for (int i = 0; i < 3; ++i)
	{
		const __m256 row = _mm256_blend_ps(SkinTransform(inv[i], axis), _mm256_setzero_ps(), 0x88);
		_mm_storeu_ps(out[0].axis[i], _mm256_castps256_ps128(row));
		_mm_storeu_ps(out[1].axis[i], _mm256_extractf128_ps(row, 1));
	}
	const __m256 t = _mm256_add_ps(SkinTransform(neg, axis), SkinLoadPair(pose[0].trans, pose[1].trans));
	const __m256 origin = _mm256_blend_ps(t, _mm256_set1_ps(1), 0x88);
	_mm_storeu_ps(out[0].origin, _mm256_castps256_ps128(origin));
	_mm_storeu_ps(out[1].origin, _mm256_extractf128_ps(origin, 1));
}
#undef PAIR_SHUF
#undef SKIN_AVX2

// Freestanding DLL: no CRT feature initializer. Concurrent first calls may
// repeat the probe. No other data depends on the cache becoming visible.
static inline bool SkinProbeAVX2()
{
	unsigned a, b, c, d;
	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "0"(0u), "2"(0u));
	if (a < 7) return false;
	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "0"(1u), "2"(0u));
	if ((c & 0x1c000000u) != 0x1c000000u) return false; // XSAVE, OSXSAVE, AVX
	__asm__ volatile("xgetbv" : "=a"(a), "=d"(d) : "c"(0u));
	if ((a & 6) != 6) return false; // XMM and YMM state
	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "0"(7u), "2"(0u));
	return (b & 32) != 0;
}

static inline bool SkinHasAVX2()
{
	static int state;
	int value = __atomic_load_n(&state, __ATOMIC_RELAXED);
	if (!value)
	{
		value = SkinProbeAVX2() ? 1 : -1;
		__atomic_store_n(&state, value, __ATOMIC_RELAXED);
	}
	return value > 0;
}
