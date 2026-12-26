// P0125. Store 14063DCB0 uses the same ordered writer, image rotation and copies as the faithful path.
#if !defined(IW6_VULKAN)
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"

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

extern ModelLightGlob modelLightGlob;

#include "gfx_d3d/r_lighting_updates.h"

extern "C" void *memcpy(void *dst, const void *src, unsigned long long n);

void sub_140685880(int rowPitch, int depthPitch);  // the pitches sub_140680790 writes with

// Store 14063DCB0 (name unknown; called from the back end's frame end with the frame's updates): writes the frame's
// model lighting into the CPU copy of the lighting image (4 slices, 0x20 bytes a model in a row of 128), then Maps the
// next of the two update images, copies into it the rows this frame or the last one wrote, and copies that image
// over the lighting image, all under the immediate context's lock. Nothing happens for no updates
void sub_14063DCB0(const GfxModelLightingUpdate *updates, unsigned int updateCount)
{
	GfxImage *image;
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
	R_WriteLights(updates, updateCount, modelLightGlob.updateBuffer, modelLightGlob.lockedBox.RowPitch, rowStart, rowEnd);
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

#endif
