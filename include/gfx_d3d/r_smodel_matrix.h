// gfx_d3d/r_smodel_matrix.h (Store build)
//
// A static model's world matrix as the shaders take it, shared by the instanced static model draws
// (r_draw_staticmodel.cpp) and the static model lighting allocator that fills each model's constant buffer
// (r_model_lighting.cpp). Both build it inline with the same SSE sequence; the helper's name is this project's.
#pragma once

#include <xmmintrin.h>

#include "gfx_d3d/r_gfx_world.h"

extern const __m128 g_keepXYZ;  // universal/com_vector4_const.cpp

static const __m128 g_unit = {0.0f, 0.0f, 0.0f, 1.0f};

// The instance's world matrix, as columns: the placement's axes times its scale, its origin as the last row,
// transposed
static inline void R_GetStaticModelWorldMat(const GfxStaticModelDrawInst *smodelDrawInst, __m128 *columns)
{
	const float *placement;
	__m128 scale, axis0, axis1, axis2, origin, t0, t1, t2, t3;

	placement = smodelDrawInst->placement;  // origin, axis[3][3], scale
	scale = _mm_set1_ps(placement[12]);
	axis0 = _mm_mul_ps(_mm_and_ps(_mm_loadu_ps(placement + 3), g_keepXYZ), scale);
	axis1 = _mm_mul_ps(_mm_and_ps(_mm_loadu_ps(placement + 6), g_keepXYZ), scale);
	axis2 = _mm_mul_ps(_mm_and_ps(_mm_loadu_ps(placement + 9), g_keepXYZ), scale);
	origin = _mm_add_ps(_mm_and_ps(_mm_loadu_ps(placement), g_keepXYZ), g_unit);
	t0 = _mm_shuffle_ps(axis0, axis1, _MM_SHUFFLE(1, 0, 1, 0));
	t1 = _mm_shuffle_ps(axis2, origin, _MM_SHUFFLE(1, 0, 1, 0));
	t2 = _mm_shuffle_ps(axis0, axis1, _MM_SHUFFLE(3, 2, 3, 2));
	t3 = _mm_shuffle_ps(axis2, origin, _MM_SHUFFLE(3, 2, 3, 2));
	_mm_storeu_ps((float *)&columns[0], _mm_shuffle_ps(t0, t1, _MM_SHUFFLE(2, 0, 2, 0)));
	_mm_storeu_ps((float *)&columns[1], _mm_shuffle_ps(t0, t1, _MM_SHUFFLE(3, 1, 3, 1)));
	_mm_storeu_ps((float *)&columns[2], _mm_shuffle_ps(t2, t3, _MM_SHUFFLE(2, 0, 2, 0)));
	_mm_storeu_ps((float *)&columns[3], _mm_shuffle_ps(t2, t3, _MM_SHUFFLE(3, 1, 3, 1)));
}
