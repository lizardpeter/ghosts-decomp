// P0130. CPU work on either side of the inverse FFT in R_UploadWaterTextureInternal.
#pragma once
#include <immintrin.h>
#include "simd/cpu.h"

static inline void WaterSpectrumScalar(float *x, float *y, const water_t *water, const float *table,
                                       float time, int count)
{
	for (int i = 0; i < count; ++i)
	{
		const float w = water->wTerm[i];
		if (w == 0.0f)
		{
			x[i] = y[i] = 0.0f;
			continue;
		}
		// Truncate toward zero before masking. This also defines negative phases.
		const unsigned j = (unsigned)_mm_cvttss_si64(_mm_set_ss(time * w)) & (WATER_SIN_TABLE_SIZE - 1);
		x[i] = table[(j + WATER_COS_OFFSET) & (WATER_SIN_TABLE_SIZE - 1)] * water->H0X[i];
		y[i] = table[j] * water->H0Y[i];
	}
}

__attribute__((target("avx2")))
static void WaterSpectrumAVX2(float *x, float *y, const water_t *water, const float *table, float time, int count)
{
	const __m256 t = _mm256_set1_ps(time);
	const __m256i wrap = _mm256_set1_epi32(WATER_SIN_TABLE_SIZE - 1);
	const __m256i offset = _mm256_set1_epi32(WATER_COS_OFFSET); // preserve the original +255
	for (int i = 0; i < count; i += 8)
	{
		const __m256 w = _mm256_loadu_ps(water->wTerm + i);
		const __m256 live = _mm256_cmp_ps(w, _mm256_setzero_ps(), _CMP_NEQ_UQ);
		if (!_mm256_movemask_ps(live))
		{
			_mm256_storeu_ps(x + i, _mm256_setzero_ps());
			_mm256_storeu_ps(y + i, _mm256_setzero_ps());
			continue;
		}
		__m256 phase = _mm256_mul_ps(_mm256_and_ps(live, t), w);
		// CVTTPS2DQ saturates to the indefinite integer outside signed 32-bit range.
		// Remove whole turns only there. Multiples of 1024 are exactly representable.
		const __m256 magnitude = _mm256_andnot_ps(_mm256_set1_ps(-0.0f), phase);
		if (_mm256_movemask_ps(_mm256_cmp_ps(magnitude, _mm256_set1_ps(2147483648.0f), _CMP_GE_OQ)))
		{
			const __m256 turns = _mm256_round_ps(_mm256_mul_ps(phase, _mm256_set1_ps(1.0f / WATER_SIN_TABLE_SIZE)),
			                                       _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
			phase = _mm256_sub_ps(phase, _mm256_mul_ps(turns, _mm256_set1_ps(WATER_SIN_TABLE_SIZE)));
		}
		const __m256i j = _mm256_and_si256(_mm256_cvttps_epi32(phase), wrap);
		const __m256i k = _mm256_and_si256(_mm256_add_epi32(j, offset), wrap);
		const __m256 cosines = _mm256_mask_i32gather_ps(_mm256_setzero_ps(), table, k, live, 4);
		const __m256 sines = _mm256_mask_i32gather_ps(_mm256_setzero_ps(), table, j, live, 4);
		const __m256 h0x = _mm256_maskload_ps(water->H0X + i, _mm256_castps_si256(live));
		const __m256 h0y = _mm256_maskload_ps(water->H0Y + i, _mm256_castps_si256(live));
		_mm256_storeu_ps(x + i, _mm256_mul_ps(cosines, h0x));
		_mm256_storeu_ps(y + i, _mm256_mul_ps(sines, h0y));
	}
}

__attribute__((target("avx2")))
static void WaterPixelsAVX2(unsigned char *pixels, const float *x, const float *y, unsigned count)
{
	const __m256 invCount = _mm256_set1_ps(1.0f / (float)count);
	const __m256 byteScale = _mm256_set1_ps(255.999f);
	const __m256 tiny = _mm256_broadcast_ps(&g_fltMin);
	const __m256 negativeZero = _mm256_broadcast_ps(&g_negativeZero);
	const __m256 one = _mm256_broadcast_ps(&g_one);
	for (unsigned i = 0; i < count; i += 16)
	{
		__m256i ints[2];
		for (unsigned half = 0; half < 2; ++half)
		{
			const unsigned at = i + half * 8;
			const __m256 a = _mm256_loadu_ps(x + at), b = _mm256_loadu_ps(y + at);
			const __m256 xx = _mm256_add_ps(_mm256_mul_ps(a, a), tiny);
			const __m256 mag = _mm256_sqrt_ps(_mm256_add_ps(xx, _mm256_mul_ps(b, b)));
			const __m256 value = _mm256_min_ps(one, _mm256_mul_ps(_mm256_add_ps(mag, negativeZero), invCount));
			ints[half] = _mm256_cvttps_epi32(_mm256_max_ps(_mm256_mul_ps(value, byteScale), _mm256_setzero_ps()));
		}
		// The 128-bit halves pack independently. Restore the order of the middle two groups of four.
		const __m256i words = _mm256_permute4x64_epi64(_mm256_packs_epi32(ints[0], ints[1]), _MM_SHUFFLE(3,1,2,0));
		_mm_storeu_si128((__m128i *)(pixels + i), _mm_packus_epi16(_mm256_castsi256_si128(words),
		                                                            _mm256_extracti128_si256(words, 1)));
	}
}

// PS4 1402FFF40 (inlined in the Store build): each sample's magnitude, sqrt(x^2 + FLT_MIN + y^2), over the sample
// count, clamped to [0, 1] and scaled to a byte, sixteen at a time
static inline void WaterPixelsFromAmplitudes(unsigned char *__restrict pixels, const float *__restrict HX,
                                             const float *__restrict HY, const water_t *__restrict water)
{
	const __m128 byteScale = _mm_set1_ps(255.999f);
	unsigned int count = water->N * water->M;
	__m128 invCount = _mm_set1_ps(1.0f / (float)count);

	for (unsigned int i = 0; i < count; i += 16)
	{
		__m128i words[2];
		for (int half = 0; half < 2; ++half)
		{
			__m128i ints[2];
			for (int quarter = 0; quarter < 2; ++quarter)
			{
				unsigned int at = i + half * 8 + quarter * 4;
				__m128 x = _mm_loadu_ps(&HX[at]);
				__m128 y = _mm_loadu_ps(&HY[at]);
				__m128 magnitude = _mm_sqrt_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(x, x), g_fltMin), _mm_mul_ps(y, y)));
				__m128 value = _mm_min_ps(g_one, _mm_mul_ps(_mm_add_ps(magnitude, g_negativeZero), invCount));
				ints[quarter] = _mm_cvttps_epi32(_mm_max_ps(_mm_mul_ps(value, byteScale), _mm_setzero_ps()));
			}
			words[half] = _mm_packs_epi32(ints[0], ints[1]);
		}
		_mm_storeu_si128((__m128i *)&pixels[i], _mm_packus_epi16(words[0], words[1]));
	}
}
