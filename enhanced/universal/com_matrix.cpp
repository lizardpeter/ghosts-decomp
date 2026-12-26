// Store 1405316F0 and 140531BD0 (P0127). Read every input before
// writing output. Both operations allow in-place use.
#include "universal/com_math.h"
#include "simd/cpu.h"
#include <immintrin.h>

// Use the faithful expression order for baseline CPUs and for ambiguous
// NaN payloads. Optimizing compilers already vectorize its four columns.
__attribute__((noinline)) static void MatrixProductBaseline(const float (*const in1)[4], const float (*const in2)[4], float (*const out)[4])
{
	// both inputs are read in full before out is written, so out may alias either of them
	float result[4][4];
	for (int i = 0; i < 3; ++i)
	{
		for (int j = 0; j < 4; ++j)
			result[i][j] = in1[i][1] * in2[1][j] + in1[i][0] * in2[0][j] + in1[i][2] * in2[2][j]
			             + in1[i][3] * in2[3][j];
	}
	for (int j = 0; j < 4; ++j)
		result[3][j] = in1[3][0] * in2[0][j] + in1[3][1] * in2[1][j] + in1[3][2] * in2[2][j] + in1[3][3] * in2[3][j];

	for (int i = 0; i < 4; ++i)
	{
		for (int j = 0; j < 4; ++j)
			out[i][j] = result[i][j];
	}
}

// Each half computes one row, with four independent columns. Keep the
// original grouping ((x + y) + z) + w. Contraction is off in the DLL.
__attribute__((target("avx2")))
static void MatrixProductAVX2(const float (*a)[4], const float (*b)[4], float (*out)[4])
{
	// The compiler may swap commutative operands across the two rows.
	// Use the one-row implementation for NaNs to retain the payload order.
	const __m256 a0 = _mm256_loadu_ps(a[0]), a2 = _mm256_loadu_ps(a[2]);
	const __m256 b0 = _mm256_loadu_ps(b[0]), b2 = _mm256_loadu_ps(b[2]);
	const __m256 nan = _mm256_or_ps(_mm256_cmp_ps(a0, a2, _CMP_UNORD_Q), _mm256_cmp_ps(b0, b2, _CMP_UNORD_Q));
	if (_mm256_movemask_ps(nan))
		return MatrixProductBaseline(a, b, out);
	const __m256 x = _mm256_permute2f128_ps(b0, b0, 0x00);
	const __m256 y = _mm256_permute2f128_ps(b0, b0, 0x11);
	const __m256 z = _mm256_permute2f128_ps(b2, b2, 0x00);
	const __m256 w = _mm256_permute2f128_ps(b2, b2, 0x11);
	__m256 rows[2];
	for (int i = 0; i < 2; ++i)
	{
		const __m256 v = i == 0 ? a0 : a2;
		const __m256 px = _mm256_mul_ps(_mm256_permute_ps(v, 0x00), x);
		const __m256 py = _mm256_mul_ps(_mm256_permute_ps(v, 0x55), y);
		const __m256 pz = _mm256_mul_ps(_mm256_permute_ps(v, 0xaa), z);
		const __m256 pw = _mm256_mul_ps(_mm256_permute_ps(v, 0xff), w);
		rows[i] = _mm256_add_ps(_mm256_add_ps(_mm256_add_ps(py, px), pz), pw);
	}
	_mm256_storeu_ps(out[0], rows[0]);
	_mm256_storeu_ps(out[2], rows[1]);
}

void MatrixMultiply44(const float (*const in1)[4], const float (*const in2)[4], float (*const out)[4])
{
	if (IW6_HasAVX2())
		MatrixProductAVX2(in1, in2, out);
	else
		MatrixProductBaseline(in1, in2, out);
}

void MatrixTranspose44(const float *const in, float *const out)
{
	__m128 r0 = _mm_loadu_ps(in), r1 = _mm_loadu_ps(in + 4);
	__m128 r2 = _mm_loadu_ps(in + 8), r3 = _mm_loadu_ps(in + 12);
	_MM_TRANSPOSE4_PS(r0, r1, r2, r3);
	_mm_storeu_ps(out, r0);
	_mm_storeu_ps(out + 4, r1);
	_mm_storeu_ps(out + 8, r2);
	_mm_storeu_ps(out + 12, r3);
}
