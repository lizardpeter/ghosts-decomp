// gfx_d3d/r_model_skin.cpp (Store build), enhanced (P0096, B0180): CPU skinning's matrix product a row at a time.
//
// Once per bone per skinned model, 36 scalar multiplications and 27 additions. The three components of a row go through
// the same operations in the same order, so SSE does them together with the same bits. The fourth column stays the
// caller's, and so do all general registers (see src/gfx_d3d/r_model_skin.cpp).
#include <emmintrin.h>

#include "xanim/bone_matrices.h"

static __forceinline __m128 R_SkelMatRow(const float *row, __m128 axis0, __m128 axis1, __m128 axis2)
{
	__m128 sum;

	sum = _mm_add_ps(_mm_mul_ps(_mm_load1_ps(row + 0), axis0), _mm_mul_ps(_mm_load1_ps(row + 1), axis1));
	return _mm_add_ps(sum, _mm_mul_ps(_mm_load1_ps(row + 2), axis2));
}

static __forceinline void R_StoreSkelMatRow(float *out, __m128 row)
{
	_mm_storel_pi((__m64 *)out, row);
	_mm_store_ss(out + 2, _mm_movehl_ps(row, row));
}

void R_MultiplySkelMat(const DObjSkelMat *mat0, const DObjSkelMat *mat1, DObjSkelMat *out)
{
	__m128 axis0, axis1, axis2;

	axis0 = _mm_loadu_ps(mat1->axis[0]);
	axis1 = _mm_loadu_ps(mat1->axis[1]);
	axis2 = _mm_loadu_ps(mat1->axis[2]);
	R_StoreSkelMatRow(out->axis[0], R_SkelMatRow(mat0->axis[0], axis0, axis1, axis2));
	R_StoreSkelMatRow(out->axis[1], R_SkelMatRow(mat0->axis[1], axis0, axis1, axis2));
	R_StoreSkelMatRow(out->axis[2], R_SkelMatRow(mat0->axis[2], axis0, axis1, axis2));
	R_StoreSkelMatRow(out->origin, _mm_add_ps(R_SkelMatRow(mat0->origin, axis0, axis1, axis2), _mm_loadu_ps(mat1->origin)));
}
