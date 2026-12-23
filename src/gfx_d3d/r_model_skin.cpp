// gfx_d3d/r_model_skin.cpp (Store build): CPU skinning's worker command and its matrices.
#include "gfx_d3d/r_model_skin.h"

#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"

// mat0 followed by mat1, three columns of it: out's fourth column is the caller's.
// Its callers (R_SkinXModelCmd 1406408A0 and 14063FB50) were compiled knowing which registers this function leaves
// alone: R_SkinXModelCmd goes on using r8 and r10 after the call. Installed code must keep every general register.
void R_MultiplySkelMat(const DObjSkelMat *mat0, const DObjSkelMat *mat1, DObjSkelMat *out)
{
	int row, column;

	for (row = 0; row < 3; ++row)
	{
		for (column = 0; column < 3; ++column)
		{
			out->axis[row][column] = mat0->axis[row][0] * mat1->axis[0][column] + mat0->axis[row][1] * mat1->axis[1][column] +
			                         mat0->axis[row][2] * mat1->axis[2][column];
		}
	}
	for (column = 0; column < 3; ++column)
	{
		out->origin[column] = mat0->origin[0] * mat1->axis[0][column] + mat0->origin[1] * mat1->axis[1][column] +
		                      mat0->origin[2] * mat1->axis[2][column] + mat1->origin[column];
	}
}

// A base pose turned round: model space to bone space
static inline void R_InverseSkelMat(const DObjAnimMat *mat, DObjSkelMat *out)
{
	const float x = mat->quat[0], y = mat->quat[1], z = mat->quat[2], w = mat->quat[3];
	const float xs = x * mat->transWeight, ys = y * mat->transWeight, zs = z * mat->transWeight;
	const float xx = xs * x, xy = xs * y, xz = xs * z, xw = xs * w;
	const float yy = ys * y, yz = ys * z, yw = ys * w;
	const float zz = zs * z, zw = zs * w;

	out->axis[0][0] = 1.0f - (zz + yy);
	out->axis[0][1] = xy - zw;
	out->axis[0][2] = yw + xz;
	out->axis[0][3] = 0.0f;
	out->axis[1][0] = zw + xy;
	out->axis[1][1] = 1.0f - (zz + xx);
	out->axis[1][2] = yz - xw;
	out->axis[1][3] = 0.0f;
	out->axis[2][0] = xz - yw;
	out->axis[2][1] = yz + xw;
	out->axis[2][2] = 1.0f - (yy + xx);
	out->axis[2][3] = 0.0f;
	for (int i = 0; i < 3; ++i)
		out->origin[i] = -(mat->trans[1] * out->axis[1][i] + mat->trans[0] * out->axis[0][i] + mat->trans[2] * out->axis[2][i]);
	out->origin[3] = 1.0f;
}

static inline void R_SkelMatFromAnimMat(const DObjAnimMat *mat, DObjSkelMat *out)
{
	const float x = mat->quat[0], y = mat->quat[1], z = mat->quat[2], w = mat->quat[3];
	const float xs = x * mat->transWeight, ys = y * mat->transWeight, zs = z * mat->transWeight;
	const float xx = xs * x, xy = xs * y, xz = xs * z, xw = xs * w;
	const float yy = ys * y, yz = ys * z, yw = ys * w;
	const float zz = zs * z, zw = zs * w;

	out->axis[0][0] = 1.0f - (zz + yy);
	out->axis[0][1] = zw + xy;
	out->axis[0][2] = xz - yw;
	out->axis[0][3] = 0.0f;
	out->axis[1][0] = xy - zw;
	out->axis[1][1] = 1.0f - (zz + xx);
	out->axis[1][2] = yz + xw;
	out->axis[1][3] = 0.0f;
	out->axis[2][0] = yw + xz;
	out->axis[2][1] = yz - xw;
	out->axis[2][2] = 1.0f - (yy + xx);
	out->axis[2][3] = 0.0f;
	out->origin[0] = mat->trans[0];
	out->origin[1] = mat->trans[1];
	out->origin[2] = mat->trans[2];
	out->origin[3] = 1.0f;
}

static inline void R_SkelDQFromSkelMat(const DObjSkelMat *mat, DObjSkelDQ *out)
{
	const float *t = mat->origin;
	float q[4];

	Axis4ToQuat(mat->axis, q);
	out->dq[0][0] = q[0];
	out->dq[0][1] = q[1];
	out->dq[0][2] = q[2];
	out->dq[0][3] = q[3];
	out->dq[1][0] = (t[0] * q[3] + t[1] * q[2] - q[1] * t[2]) * 0.5f;
	out->dq[1][1] = (t[1] * q[3] - t[0] * q[2] + q[0] * t[2]) * 0.5f;
	out->dq[1][2] = (t[0] * q[1] - t[1] * q[0] + q[3] * t[2]) * 0.5f;
	out->dq[1][3] = (t[0] * q[0] + t[1] * q[1] + q[2] * t[2]) * -0.5f;
}

// Store 1406408A0. Skins one model's surfaces on a worker thread. The list holds three kinds: hidden surfaces are only
// their -3, rigid ones (below -3) carry a placement for each child, and the rest say where in the skinned vertex cache
// their vertices go. The bones' matrices are kept from one surface to the next while the first bone is the same.
void R_SkinXModelCmd(void *data)
{
	const SkinXModelCmd *cmd = (const SkinXModelCmd *)data;
	DObjSkelDQ skelDQ[SKINNED_BONE_LIMIT];
	DObjSkelMat skelMat[SKINNED_BONE_LIMIT];
	DObjSkelMat inverseBase, pose;

	if (dx.deviceLost)
		return;
	const unsigned char *surfPos = (const unsigned char *)cmd->modelSurfs;
	unsigned int boneOffset = 0xFFFFFFFF;
	for (unsigned int surf = 0; surf < cmd->surfCount; ++surf)
	{
		const GfxModelSkinnedSurface *modelSurf = (const GfxModelSkinnedSurface *)surfPos;
		if (modelSurf->base.skinnedCachedOffset == -3)
		{
			surfPos += 4;
			continue;
		}
		if (boneOffset != modelSurf->base.modelBoneIndex)
		{
			boneOffset = modelSurf->base.modelBoneIndex;
			const int end = modelSurf->base.modelBoneIndex + modelSurf->base.modelBoneCount;
			for (int bone = boneOffset; bone < end; ++bone)
			{
				if (!(cmd->surfacePartBits[bone >> 5] & (0x80000000 >> (bone & 0x1F))))
					continue;
				R_InverseSkelMat(&modelSurf->base.modelBasePoseMat[bone - (int)boneOffset], &inverseBase);
				R_SkelMatFromAnimMat(&cmd->mat[bone], &pose);
				R_MultiplySkelMat(&inverseBase, &pose, &skelMat[bone]);
				skelMat[bone].axis[0][3] = 0.0f;
				skelMat[bone].axis[1][3] = 0.0f;
				skelMat[bone].axis[2][3] = 0.0f;
				skelMat[bone].origin[3] = 1.0f;
				R_SkelDQFromSkelMat(&skelMat[bone], &skelDQ[bone]);
			}
		}
		const int skinnedCachedOffset = modelSurf->base.skinnedCachedOffset;
		if (skinnedCachedOffset <= -4)
		{
			surfPos += 0x38 + 0x20 * (unsigned long long)(unsigned int)(-3 - skinnedCachedOffset);
		}
		else
		{
			surfPos += 0x38;
			R_SkinXSurfaceWeightDQB(modelSurf->xsurf->verts0.packedVerts0, modelSurf->xsurf, &skelMat[boneOffset], &skelDQ[boneOffset],
			                        (GfxPackedVertex *)&gfxBuf.skinnedCacheLockAddr[skinnedCachedOffset]);
		}
	}
}
