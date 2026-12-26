// P0123. Each 128-bit half follows the SSE operation order for one bone.
// Compile only these helpers for AVX2. No FMA or cross-bone reductions.
#pragma once
#include <immintrin.h>
#include "simd/cpu.h"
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

// Very large or non-finite inputs can create intermediate NaNs. Their sign
// and payload depend on operand order, so leave these bones on the SSE path.
// Compare magnitudes as integers to avoid floating-point exceptions here.
template<int count>
static SKIN_AVX2 inline bool SkinInRange(const DObjAnimMat *base, const DObjAnimMat *pose)
{
	const __m256i limits = _mm256_setr_epi32(0x43800000,0x43800000,0x43800000,0x43800000,
	                                         0x4e800000,0x4e800000,0x4e800000,0x43800000);
	__m256i peak = _mm256_setzero_si256();
	for (int i = 0; i < count; ++i)
	{
		const __m256i a = _mm256_loadu_si256((const __m256i *)(base+i));
		const __m256i b = _mm256_loadu_si256((const __m256i *)(pose+i));
		const __m256i maximum = _mm256_max_epu32(_mm256_slli_epi32(a,1),_mm256_slli_epi32(b,1));
		peak = _mm256_max_epu32(peak,maximum);
	}
	return !_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpgt_epi32(_mm256_srli_epi32(peak,1),limits)));
}

static SKIN_AVX2 bool SkinPair(const DObjAnimMat *base, const DObjAnimMat *pose, DObjSkelMat *out)
{
	if (!SkinInRange<2>(base,pose)) return false;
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
	return true;
}
#undef PAIR_SHUF
#undef SKIN_AVX2
