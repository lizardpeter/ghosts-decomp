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

// The frame's memory for GPU skinning, handed out from several threads (this project's names)
struct GfxSkinBuffer
{
	unsigned char *base;
	int size;
	volatile int used;
};
static_assert(sizeof(GfxSkinBuffer) == 0x10, "GfxSkinBuffer");

// One surface for the GPU to skin
struct GfxSkinSurface
{
	const XSurface *xsurf;
	const DObjSkelDQ *bones;
	int boneCount;
	int skinnedCachedOffset;
};
static_assert(sizeof(GfxSkinSurface) == 0x18, "GfxSkinSurface");

#define FRONTEND_SKIN_BUFFER(data) (*(GfxSkinBuffer **)((unsigned char *)(data) + 0x150C48))

void *sub_1401AC040(GfxSkinBuffer *buffer, int size);                 // memory, or null when it is used up
void *sub_1401AC080(GfxSkinBuffer *buffer, int size, int alignment);
bool sub_1401ABF80(GfxSkinBuffer *buffer, int list, GfxSkinSurface *surface);  // adds the surface to a list
int sub_1401AAE60();                                                  // the hair library is there
DObjSkelMat *sub_1401AFA60(unsigned short gfxEntIndex);               // where it wants this entity's bones, or null
void sub_1401AF310(unsigned short gfxEntIndex, int boneCount);
bool sub_14063FB50(GfxSkinBuffer *buffer, void *modelSurfs, int size, const DObjAnimMat *mat, const int *surfacePartBits,
                   unsigned short surfCount, unsigned short gfxEntIndex);

void R_MultiplySkelMat(const DObjSkelMat *mat0, const DObjSkelMat *mat1, DObjSkelMat *out);
void R_SkinXSurfaceWeightDQB(const GfxPackedVertex *inVerts, const XSurface *surf, const DObjSkelMat *boneMats,
                             const DObjSkelDQ *boneDQs, GfxPackedVertex *out);
void R_SkinXModelCmd(void *data);
