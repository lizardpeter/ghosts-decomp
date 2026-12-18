// gfx_d3d/r_scene.h (Store build)
//
// The back end's model surfaces and the draw stream the model draws walk (PS4 PDB GfxModelBaseSurface,
// GfxModelSkinnedSurface, GfxModelRigidSurface, GfxEntity, GfxDrawSurfIter, GfxXModelDrawStream,
// GfxPrecompiledConstants). Members the servers lack are marked "Store only"; their names are this project's.
#pragma once

#include <xmmintrin.h>

#include "gfx_d3d/r_material.h"

struct DObjAnimMat;
struct GfxBackEndData;
struct GfxTexture;
struct XSurface;

struct GfxModelBaseSurface
{
	int skinnedCachedOffset;  // byte offset of the surface's vertices in the skinned cache; rigid: -3 - childCount
	unsigned short gfxEntIndex;
	unsigned short lightingHandle;
	DObjAnimMat *modelBasePoseMat;
	unsigned char modelBoneIndex;
	unsigned char modelBoneCount;
	float ambientColor[4];
	unsigned short motionblurSurf;
	unsigned char subdivLevel;  // +0x26 Store only: the subdivision level asked for (padding in the servers)
};
static_assert(__builtin_offsetof(GfxModelBaseSurface, ambientColor) == 0x14, "GfxModelBaseSurface");
static_assert(__builtin_offsetof(GfxModelBaseSurface, subdivLevel) == 0x26, "GfxModelBaseSurface");

// A model surface skinned into the frame's skinned vertex cache (the Store build's xsurf is at the same +0x28)
struct GfxModelSkinnedSurface
{
	GfxModelBaseSurface base;
	const XSurface *xsurf;
};
static_assert(__builtin_offsetof(GfxModelSkinnedSurface, xsurf) == 0x28, "GfxModelSkinnedSurface");

struct GfxPlacement
{
	float quat[4];
	float origin[3];
};

struct GfxScaledPlacement  // 0x20
{
	GfxPlacement base;
	float scale;
};

// One rigidly placed piece of a model surface. The servers have the piece's triangle range here; the Store build has
// the piece's rigid vertex list instead (in the surface's rigidVertLists, or in a subdivision level's), -1 for the
// whole surface or level
struct GfxModelRigidChildSurface
{
	GfxPlacement placement;
	short rigidVertList;     // +0x1C Store only (the servers' triOffset)
	unsigned short unk_1E;   // +0x1E not read by the draws (the servers' triCount)
};
static_assert(sizeof(GfxModelRigidChildSurface) == 0x20, "GfxModelRigidChildSurface");

// A model surface drawn rigidly in pieces. The Store build keeps a running index offset for the subdivided draws
// before the pieces, so they start at +0x38 (+0x34 in the servers)
struct GfxModelRigidSurface
{
	GfxModelBaseSurface base;
	const XSurface *xsurf;
	float scale;
	int subdivIndexOffset;  // +0x34 Store only: passed on to sub_1401B6260, advanced by 4 bytes a patch drawn
	GfxModelRigidChildSurface children[128];
};
static_assert(__builtin_offsetof(GfxModelRigidSurface, scale) == 0x30, "GfxModelRigidSurface");
static_assert(__builtin_offsetof(GfxModelRigidSurface, children) == 0x38, "GfxModelRigidSurface");

struct GfxEntity
{
	unsigned int renderFlags;
	float materialTime;
	unsigned int genericMaterialData;
};
static_assert(sizeof(GfxEntity) == 0xC, "GfxEntity");

// The back end data's surface buffer (the model surfaces a draw surface's objectId points into, in dwords) and its
// scene entities
#define BACKEND_SURFS_BUFFER(data) ((const char *)(data) + 0x1F2700)
#define BACKEND_GFX_ENTS(data) ((const GfxEntity *)((const char *)(data) + 0x53DF00))

// The draw surface's bit fields (PS4 PDB GfxDrawSurfFields, the first word)
#define DRAWSURF_OBJECT_ID(drawSurf) ((unsigned int)((drawSurf).packed[0] & 0xFFFF))
#define DRAWSURF_REFLECTION_PROBE_INDEX(drawSurf) ((unsigned int)(((drawSurf).packed[0] >> 16) & 0xFF))
#define DRAWSURF_HAS_GFX_ENT_INDEX(drawSurf) (((drawSurf).packed[0] >> 24) & 1)

struct GfxDrawSurfIter
{
	const GfxDrawSurf *current;
	const GfxDrawSurf *end;
	const GfxDrawSurf *mark;
};

struct GfxXModelDrawStream
{
	GfxDrawSurfIter *drawSurfIter;
	unsigned int precompiledIndex;
	const GfxTexture *reflectionProbeTexture;
	unsigned int customSamplerFlags;
	float eyeOffset[3];
	const GfxBackEndData *data;
	XSurface *localSurf;
};
static_assert(__builtin_offsetof(GfxXModelDrawStream, data) == 0x28, "GfxXModelDrawStream");

// The per-object constants the model draws upload to dx.precompiledConstantBuffer: the world matrix's columns, then
// the lighting (the model's lighting coordinates, its ambient colour, or nothing written)
struct vector4
{
	__m128 x;
	__m128 y;
	__m128 z;
	__m128 w;
};

struct GfxPrecompiledConstants
{
	vector4 worldMat;
	__m128 lighting;
};
static_assert(sizeof(GfxPrecompiledConstants) == 0x50, "GfxPrecompiledConstants");
