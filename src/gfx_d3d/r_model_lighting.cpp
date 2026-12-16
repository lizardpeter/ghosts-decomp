// gfx_d3d/r_model_lighting.cpp (Store build)
//
// Static model lighting handles (PS4 PDB gfx_d3d/r_model_lighting.cpp). A static model gets a lighting handle, a
// texel block in the model lighting image, the first time it is drawn lit; allocating one also writes the model's
// constant buffer (its world matrix and where its lighting comes from).

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_smodel_matrix.h"

#define SMODEL_LIGHTING_HANDLE_LIMIT 7168

// PS4 PDB GfxSmodelLightGlob (the same layout in the Store build)
struct GfxSmodelLightGlob
{
	unsigned short freeableHandles[SMODEL_LIGHTING_HANDLE_LIMIT];
	unsigned int lightingBits[2048];  // one bit a static model: it has lighting this frame
	struct
	{
		unsigned short smodelIndex[SMODEL_LIGHTING_HANDLE_LIMIT];     // the model each handle belongs to
		unsigned int usedFrameCount[SMODEL_LIGHTING_HANDLE_LIMIT];   // the frame each handle was last used in
		unsigned int entryLimit;
		unsigned int assignedCount;
		unsigned int freeableCount;
		unsigned int frameCount;
		int anyNewLighting;
		unsigned int pad[27];
	} local;
};
static_assert(sizeof(GfxSmodelLightGlob) == 0x10080, "GfxSmodelLightGlob");

// The start of the PS4's modelLightGlob (an unnamed type there; the type name is this project's)
struct ModelLightGlob
{
	float invImageHeight;
};

#define STATIC_MODEL_FLAG_LIGHTMAP 0x100  // the model is lit from its lightmap, not the model lighting image

extern GfxSmodelLightGlob smodelLightGlob;
extern ModelLightGlob modelLightGlob;
extern GfxWorldDpvsStatic *g_worldDpvs;  // gfx_d3d/r_init.cpp

// Store 14063E390 (PS4 R_AllocStaticModelLighting, gfx_d3d/r_model_lighting.cpp:319): gives the model a lighting
// handle if it has none (a never-used one while they last, else the last freed one not used this frame, taken from
// its old model), writing its constant buffer with UpdateSubresource under the immediate context's lock: the world
// matrix, then the handle's texel in the lighting image (or the model's lightmap scale and offset). The handle is
// marked used this frame. False when no handle is free.
bool R_AllocStaticModelLighting(GfxStaticModelDrawInst *smodelDrawInst, unsigned int smodelIndex)
{
	unsigned int handle;
	unsigned int index;
	unsigned int texel;
	struct
	{
		__m128 worldMat[4];
		float lighting[4];
	} constants;

	if (smodelDrawInst->lightingHandle)
	{
		index = smodelDrawInst->lightingHandle - 1;
	}
	else
	{
		if (smodelLightGlob.local.assignedCount < smodelLightGlob.local.entryLimit)
		{
			index = smodelLightGlob.local.assignedCount;
			handle = ++smodelLightGlob.local.assignedCount;
		}
		else
		{
			do
			{
				if (!smodelLightGlob.local.freeableCount)
					return false;
				--smodelLightGlob.local.freeableCount;
				handle = smodelLightGlob.freeableHandles[smodelLightGlob.local.freeableCount];
				index = handle - 1;
			} while (smodelLightGlob.local.frameCount == smodelLightGlob.local.usedFrameCount[index]);
			g_worldDpvs->smodelDrawInsts[smodelLightGlob.local.smodelIndex[index]].lightingHandle = 0;
		}
		smodelDrawInst->lightingHandle = (unsigned short)handle;
		R_GetStaticModelWorldMat(smodelDrawInst, constants.worldMat);
		if (smodelDrawInst->flags & STATIC_MODEL_FLAG_LIGHTMAP)
		{
			constants.lighting[0] = smodelDrawInst->modelLightmapInfo.scale[0];
			constants.lighting[1] = smodelDrawInst->modelLightmapInfo.scale[1];
			constants.lighting[2] = smodelDrawInst->modelLightmapInfo.offset[0];
			constants.lighting[3] = smodelDrawInst->modelLightmapInfo.offset[1];
		}
		else
		{
			texel = (unsigned short)handle - 1;
			constants.lighting[3] = 1.0f;
			constants.lighting[0] = ((float)((texel & 0x7F) << 2) + 2.0f) * (1.0f / 512.0f);
			constants.lighting[1] = ((float)((texel >> 5) & 0x7FFFFFC) + 2.0f) * modelLightGlob.invImageHeight;
			constants.lighting[2] = 0.5f;
		}
		R_LockImmediateContext();
		ComCall<void>(dx.immediateContext, CTX_UpdateSubresource,
		              (ID3D11Resource *)g_worldDpvs->constantBuffersLit[smodelIndex], 0u, (const void *)nullptr,
		              (const void *)&constants, 0u, 0x50u);
		R_UnlockImmediateContext();
		smodelLightGlob.local.smodelIndex[index] = (unsigned short)smodelIndex;
		smodelLightGlob.lightingBits[smodelIndex >> 5] |= 0x80000000u >> (smodelIndex & 0x1F);
		smodelLightGlob.local.anyNewLighting = 1;
	}
	smodelLightGlob.local.usedFrameCount[index] = smodelLightGlob.local.frameCount;
	return true;
}
