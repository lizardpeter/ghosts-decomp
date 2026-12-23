// gfx_d3d/r_model_skin.h: CPU skinning (Store build). Types from the PS4 server's PDB, whose renderer types match.
#pragma once

#include "gfx_d3d/r_scene.h"
#include "gfx_d3d/r_xsurface.h"
#include "universal/com_math.h"
#include "xanim/bone_matrices.h"

#define SKINNED_BONE_LIMIT 254  // both matrix arrays of R_SkinXModelCmd

struct SkinXModelCmd
{
	void *modelSurfs;
	const DObjAnimMat *mat;
	int surfacePartBits[8];
	unsigned short surfCount;
};
static_assert(__builtin_offsetof(SkinXModelCmd, surfCount) == 0x30, "SkinXModelCmd");

void R_MultiplySkelMat(const DObjSkelMat *mat0, const DObjSkelMat *mat1, DObjSkelMat *out);
void R_SkinXSurfaceWeightDQB(const GfxPackedVertex *inVerts, const XSurface *surf, const DObjSkelMat *boneMats,
                             const DObjSkelDQ *boneDQs, GfxPackedVertex *out);
void R_SkinXModelCmd(void *data);
