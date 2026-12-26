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

#include "r_skin_range.h"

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
			SkinRange<false>(modelSurf->base.modelBasePoseMat, cmd->mat, cmd->surfacePartBits, firstBone,
			                 modelSurf->base.modelBoneCount, skelMat + firstBone, skelDQ + firstBone, IW6_HasAVX2());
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
			SkinRange<true>(modelSurf->base.modelBasePoseMat, mat, surfacePartBits, firstBone, boneCount,
			                hairMats, skelDQ, IW6_HasAVX2());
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
