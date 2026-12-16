// gfx_d3d/r_model_lighting.cpp (Store build)
//
// Static model lighting handles (PS4 PDB gfx_d3d/r_model_lighting.cpp). A static model gets a lighting handle, a
// texel block in the model lighting image, the first time it is drawn lit; allocating one also writes the model's
// constant buffer (its world matrix and where its lighting comes from).

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_image.h"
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

// The PS4's modelLightGlob (an unnamed type there, the same layout here; the type name is this project's)
struct ModelLightGlob
{
	float invImageHeight;
	unsigned int xmodelBaseIndex;
	unsigned int totalEntryLimit;
	unsigned int entryBitsY;
	unsigned int imageHeight;
	unsigned int modFrameCount;
	GfxImage *lightImage;
	GfxImage *updateImages[2];  // CPU-writable copies, used in turn
	int updateRowStart[2];      // the rows each copy last had written
	int updateRowEnd[2];
	unsigned char *updateBuffer;  // the whole image as the CPU keeps it
	int currentImage;
	GfxImage *image;
	unsigned int xmodelEntryLimit;
	void *lightingInfo;
	float (*lightingOrigins)[3];
	float (*ambientColor)[4];
	int allocModelFail;
	unsigned int *dynamicAmbientBits;
	unsigned int *pixelFreeBits[4];
	unsigned int *prevPrevPixelFreeBits;
	unsigned int *prevPixelFreeBits;
	unsigned int *currPixelFreeBits;
	unsigned int pixelFreeBitsSize;
	unsigned int pixelFreeBitsWordCount;
	unsigned int pixelFreeRover;
	D3D11_MAPPED_SUBRESOURCE lockedBox;
};
static_assert(__builtin_offsetof(ModelLightGlob, updateBuffer) == 0x40, "ModelLightGlob");
static_assert(__builtin_offsetof(ModelLightGlob, lockedBox) == 0xD0, "ModelLightGlob");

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

// One model's lighting to write this frame (s_backEndData +0x5CD080, 0x78 bytes each; Store layout, the name is this
// project's): its lighting handle's texel and whether it has anything to write
struct GfxModelLightingUpdate
{
	unsigned short lightingTexel;
	unsigned char kind;  // 0: nothing to write
	unsigned char rest[0x75];
};
static_assert(sizeof(GfxModelLightingUpdate) == 0x78, "GfxModelLightingUpdate");

extern "C" void *memcpy(void *dst, const void *src, unsigned long long n);

void sub_140685880(int rowPitch, int depthPitch);  // the pitches sub_140680790 writes with
void sub_140680790(const GfxModelLightingUpdate *update, unsigned char *texels);  // one model's texel block

// Store 14063DCB0 (name unknown; called from the back end's frame end with the frame's updates): writes the frame's
// model lighting into the CPU copy of the lighting image (4 slices, 0x20 bytes a model in a row of 128), then Maps the
// next of the two update images, copies into it the rows this frame or the last one wrote, and copies that image
// over the lighting image, all under the immediate context's lock. Nothing happens for no updates
void sub_14063DCB0(const GfxModelLightingUpdate *updates, unsigned int updateCount)
{
	GfxImage *image;
	unsigned int remaining;
	int row;
	int rowStart;
	int rowEnd;
	int other;
	unsigned int offset;
	unsigned int size;
	int slice;

	if (!updateCount)
		return;
	modelLightGlob.currentImage = (modelLightGlob.currentImage + 1) % 2;
	image = modelLightGlob.updateImages[modelLightGlob.currentImage];
	R_LockImmediateContext();
	ComCall<HRESULT>(dx.immediateContext, CTX_Map, image->texture.basemap.resource, 0u, 2u, 0u,
	                 &modelLightGlob.lockedBox);
	sub_140685880(modelLightGlob.lockedBox.RowPitch, modelLightGlob.lockedBox.DepthPitch);
	rowEnd = -1;
	rowStart = modelLightGlob.imageHeight;
	for (remaining = updateCount; remaining; --remaining)
	{
		row = (updates->lightingTexel >> 5) & 0x7FFFFFC;
		if (updates->kind)
		{
			sub_140680790(updates, modelLightGlob.updateBuffer
			                           + (unsigned int)(modelLightGlob.lockedBox.RowPitch * row
			                                            + 0x20 * (updates->lightingTexel & 0x7F)));
			if (row > rowEnd)
				rowEnd = row;
			if (row < rowStart)
				rowStart = row;
		}
		++updates;
	}
	modelLightGlob.updateRowStart[modelLightGlob.currentImage] = rowStart;
	modelLightGlob.updateRowEnd[modelLightGlob.currentImage] = rowEnd;
	other = modelLightGlob.currentImage ^ 1;
	if (modelLightGlob.updateRowStart[other] <= rowStart)
		rowStart = modelLightGlob.updateRowStart[other];
	if (rowEnd <= modelLightGlob.updateRowEnd[other])
		rowEnd = modelLightGlob.updateRowEnd[other];
	if (rowStart <= rowEnd)
	{
		offset = modelLightGlob.lockedBox.RowPitch * rowStart;
		size = (rowEnd + 4) * modelLightGlob.lockedBox.RowPitch - offset;
		for (slice = 0; slice < 4; ++slice)
		{
			memcpy((unsigned char *)modelLightGlob.lockedBox.pData + offset, modelLightGlob.updateBuffer + offset,
			       size);
			offset += modelLightGlob.lockedBox.DepthPitch;
		}
	}
	ComCall<void>(dx.immediateContext, CTX_Unmap, image->texture.basemap.resource, 0u);
	modelLightGlob.lockedBox.pData = nullptr;
	ComCall<void>(dx.immediateContext, CTX_CopyResource, modelLightGlob.lightImage->texture.basemap.resource,
	              image->texture.basemap.resource);
	R_UnlockImmediateContext();
}
