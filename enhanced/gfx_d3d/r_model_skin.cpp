// gfx_d3d/r_model_skin.cpp (Store build), enhanced (P0096, P0097, P0098; B0180): CPU skinning's bone matrices with SSE.
//
// Once per bone per skinned model the original turns two quaternions into matrices, multiplies them and makes a dual
// quaternion of the result, one component at a time. The components go through the same operations in the same order,
// so they are done together here with the same bits.
#include <emmintrin.h>

#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_model_skin.h"
#include "gfx_d3d/r_rendercmds.h"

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

// Store 140640610 (P0096): 12 multiplications instead of 36. The fourth column stays the caller's, and so do all
// general registers (see src/gfx_d3d/r_model_skin.cpp).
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

#define SHUFFLE(v, x, y, z, w) _mm_shuffle_ps(v, v, _MM_SHUFFLE(w, z, y, x))

// The nine numbers both rotation matrices of a quaternion (it and its inverse) are made of
struct QuatTerms
{
	__m128 diagonal;  // 1 - (zz + yy), 1 - (zz + xx), 1 - (yy + xx)
	__m128 sum;       // xy + zw, yz + xw, xz + yw
	__m128 diff;      // xy - zw, yz - xw, xz - yw
};

static __forceinline QuatTerms R_QuatTerms(const DObjAnimMat *mat)
{
	const __m128 q = _mm_loadu_ps(mat->quat);
	const __m128 scaled = _mm_mul_ps(q, _mm_load1_ps(&mat->transWeight));
	const __m128 squares = _mm_mul_ps(scaled, q);
	const __m128 products = _mm_mul_ps(SHUFFLE(scaled, 0, 1, 0, 3), SHUFFLE(q, 1, 2, 2, 3));
	const __m128 turns = _mm_mul_ps(SHUFFLE(scaled, 2, 0, 1, 3), SHUFFLE(q, 3, 3, 3, 3));
	QuatTerms terms;

	terms.diagonal = _mm_sub_ps(_mm_set1_ps(1.0f), _mm_add_ps(SHUFFLE(squares, 2, 2, 1, 3), SHUFFLE(squares, 1, 0, 0, 3)));
	terms.sum = _mm_add_ps(products, turns);
	terms.diff = _mm_sub_ps(products, turns);
	return terms;
}

// Three rows of (diagonal, a, b), each number in its column, the fourth 0:
//   diagonal[0] a[0]        b[2]
//   b[0]        diagonal[1] a[1]
//   a[2]        b[1]        diagonal[2]
static __forceinline void R_RotationRows(__m128 diagonal, __m128 a, __m128 b, __m128 *rows)
{
	const __m128 xyz = _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0));
	const __m128 x = _mm_castsi128_ps(_mm_setr_epi32(-1, 0, 0, 0));
	const __m128 y = _mm_castsi128_ps(_mm_setr_epi32(0, -1, 0, 0));
	const __m128 z = _mm_castsi128_ps(_mm_setr_epi32(0, 0, -1, 0));

	diagonal = _mm_and_ps(diagonal, xyz);
	rows[0] = _mm_or_ps(_mm_and_ps(diagonal, x), _mm_or_ps(_mm_and_ps(SHUFFLE(a, 3, 0, 3, 3), y), _mm_and_ps(b, z)));
	rows[1] = _mm_or_ps(_mm_and_ps(diagonal, y), _mm_or_ps(_mm_and_ps(b, x), _mm_and_ps(SHUFFLE(a, 3, 3, 1, 3), z)));
	rows[2] = _mm_or_ps(_mm_and_ps(diagonal, z), _mm_or_ps(_mm_and_ps(SHUFFLE(a, 2, 3, 3, 3), x), _mm_and_ps(b, y)));
}

static __forceinline __m128 R_TransformRow(__m128 row, const __m128 *axis)
{
	return _mm_add_ps(_mm_add_ps(_mm_mul_ps(SHUFFLE(row, 0, 0, 0, 0), axis[0]), _mm_mul_ps(SHUFFLE(row, 1, 1, 1, 1), axis[1])),
	                  _mm_mul_ps(SHUFFLE(row, 2, 2, 2, 2), axis[2]));
}

// One bone: the inverse of the base pose, then the pose, as a matrix and as a dual quaternion. outDQ is only written:
// for the GPU it may be memory that is slow to read.
static __forceinline void R_SkinBone(const DObjAnimMat *base, const DObjAnimMat *pose, DObjSkelMat *outMat, DObjSkelDQ *outDQ)
{
	const __m128 xyz = _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0));
	const __m128 one = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f);
	const __m128 signBits = _mm_set1_ps(-0.0f);
	__m128 inverse[3], axis[3], origin, q, t, real;
	float quat[4];
	QuatTerms terms;

	terms = R_QuatTerms(base);
	R_RotationRows(terms.diagonal, terms.diff, terms.sum, inverse);
	origin = _mm_xor_ps(R_TransformRow(_mm_loadu_ps(base->trans), inverse), signBits);

	terms = R_QuatTerms(pose);
	R_RotationRows(terms.diagonal, terms.sum, terms.diff, axis);
	_mm_storeu_ps(outMat->axis[0], R_TransformRow(inverse[0], axis));
	_mm_storeu_ps(outMat->axis[1], R_TransformRow(inverse[1], axis));
	_mm_storeu_ps(outMat->axis[2], R_TransformRow(inverse[2], axis));
	for (int row = 0; row < 3; ++row)
		outMat->axis[row][3] = 0.0f;
	t = _mm_add_ps(R_TransformRow(origin, axis), _mm_loadu_ps(pose->trans));
	t = _mm_or_ps(_mm_and_ps(t, xyz), one);
	_mm_storeu_ps(outMat->origin, t);

	Axis4ToQuat(outMat->axis, quat);
	// half of: t.x * (w, -z, y, x) + t.y * (z, w, -x, y) + t.z * (-y, x, w, z), the last one negative
	real = _mm_loadu_ps(quat);
	_mm_storeu_ps(outDQ->dq[0], real);
	q = _mm_mul_ps(SHUFFLE(t, 0, 0, 0, 0), _mm_xor_ps(SHUFFLE(real, 3, 2, 1, 0), _mm_setr_ps(0.0f, -0.0f, 0.0f, 0.0f)));
	q = _mm_add_ps(q, _mm_mul_ps(SHUFFLE(t, 1, 1, 1, 1), _mm_xor_ps(SHUFFLE(real, 2, 3, 0, 1), _mm_setr_ps(0.0f, 0.0f, -0.0f, 0.0f))));
	q = _mm_add_ps(q, _mm_mul_ps(SHUFFLE(t, 2, 2, 2, 2), _mm_xor_ps(SHUFFLE(real, 1, 0, 3, 2), _mm_setr_ps(-0.0f, 0.0f, 0.0f, 0.0f))));
	_mm_storeu_ps(outDQ->dq[1], _mm_mul_ps(q, _mm_setr_ps(0.5f, 0.5f, 0.5f, -0.5f)));
}

// Store 1406408A0 (P0097): the original's walk over the surfaces (src/gfx_d3d/r_model_skin.cpp) with R_SkinBone
void R_SkinXModelCmd(void *data)
{
	const SkinXModelCmd *cmd = (const SkinXModelCmd *)data;
	DObjSkelDQ skelDQ[SKINNED_BONE_LIMIT];
	DObjSkelMat skelMat[SKINNED_BONE_LIMIT];

	if (dx.deviceLost)
		return;
	const unsigned char *surfPos = (const unsigned char *)cmd->modelSurfs;
	int firstBone = -1;
	for (unsigned int surf = 0; surf < cmd->surfCount; ++surf)
	{
		const GfxModelSkinnedSurface *modelSurf = (const GfxModelSkinnedSurface *)surfPos;
		const int skinnedCachedOffset = modelSurf->base.skinnedCachedOffset;
		if (skinnedCachedOffset == -3)
		{
			surfPos += 4;
			continue;
		}
		if (firstBone != modelSurf->base.modelBoneIndex)
		{
			firstBone = modelSurf->base.modelBoneIndex;
			const int end = firstBone + modelSurf->base.modelBoneCount;
			for (int bone = firstBone; bone < end; ++bone)
			{
				if (cmd->surfacePartBits[bone >> 5] & (0x80000000 >> (bone & 0x1F)))
					R_SkinBone(&modelSurf->base.modelBasePoseMat[bone - firstBone], &cmd->mat[bone], &skelMat[bone], &skelDQ[bone]);
			}
		}
		surfPos += 0x38;
		if (skinnedCachedOffset <= -4)
			surfPos += 0x20 * (unsigned long long)(unsigned int)(-3 - skinnedCachedOffset);
		else
			R_SkinXSurfaceWeightDQB(modelSurf->xsurf->verts0.packedVerts0, modelSurf->xsurf, &skelMat[firstBone], &skelDQ[firstBone],
			                        (GfxPackedVertex *)&gfxBuf.skinnedCacheLockAddr[skinnedCachedOffset]);
	}
}

// Store 14063FB50 (P0098): the same for the GPU's skinning (src/gfx_d3d/r_model_skin.cpp)
bool sub_14063FB50(GfxSkinBuffer *buffer, void *modelSurfs, int, const DObjAnimMat *mat, const int *surfacePartBits,
                   unsigned short surfCount, unsigned short gfxEntIndex)
{
	const unsigned char *surfPos = (const unsigned char *)modelSurfs;
	int firstBone = -1, boneCount = 0;
	DObjSkelDQ *skelDQ = nullptr;
	DObjSkelMat skelMat;

	for (unsigned int surf = 0; surf < surfCount; ++surf)
	{
		const GfxModelSkinnedSurface *modelSurf = (const GfxModelSkinnedSurface *)surfPos;
		const int skinnedCachedOffset = modelSurf->base.skinnedCachedOffset;
		if (skinnedCachedOffset == -3)
		{
			surfPos += 4;
			continue;
		}
		if (firstBone != modelSurf->base.modelBoneIndex || boneCount != modelSurf->base.modelBoneCount)
		{
			firstBone = modelSurf->base.modelBoneIndex;
			boneCount = modelSurf->base.modelBoneCount;
			skelDQ = (DObjSkelDQ *)sub_1401AC080(buffer, boneCount * (int)sizeof(DObjSkelDQ), 0x10);
			if (!skelDQ)
				return false;
			DObjSkelMat *const hairMats = sub_1401AAE60() ? sub_1401AFA60(gfxEntIndex) : nullptr;
			for (int i = 0; i < boneCount; ++i)
			{
				const int bone = firstBone + i;
				if (!(surfacePartBits[bone >> 5] & (0x80000000 >> (bone & 0x1F))))
					continue;
				R_SkinBone(&modelSurf->base.modelBasePoseMat[i], &mat[bone], &skelMat, &skelDQ[i]);
				if (hairMats)
					hairMats[i] = skelMat;
			}
			if (sub_1401AAE60())
				sub_1401AF310(gfxEntIndex, boneCount);
		}
		surfPos += 0x38;
		if (skinnedCachedOffset <= -4)
		{
			surfPos += 0x20 * (unsigned long long)(unsigned int)(-3 - skinnedCachedOffset);
			continue;
		}
		GfxSkinSurface *const surface = (GfxSkinSurface *)sub_1401AC040(FRONTEND_SKIN_BUFFER(frontEndDataOut), sizeof(GfxSkinSurface));
		if (!surface)
			return false;
		surface->xsurf = modelSurf->xsurf;
		surface->bones = skelDQ;
		surface->boneCount = boneCount;
		surface->skinnedCachedOffset = skinnedCachedOffset;
		if (!sub_1401ABF80(buffer, 0, surface))
			return false;
	}
	return true;
}
