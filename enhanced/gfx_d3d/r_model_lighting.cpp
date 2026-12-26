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

// Store 14063DCB0. Map the next staging image, then update the CPU copy and upload the rows
// touched by this and the previous successful frame. A failed map must not consume a turn:
// the next successful upload still needs that previous frame's rows to catch up.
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
	R_LockImmediateContext();
	const int next = (modelLightGlob.currentImage + 1) % 2;
	image = modelLightGlob.updateImages[next];
	D3D11_MAPPED_SUBRESOURCE mapped = {};
	if (ComCall<HRESULT>(dx.immediateContext, CTX_Map, image->texture.basemap.resource, 0u, 2u, 0u, &mapped) < 0)
	{
		R_UnlockImmediateContext();
		return;
	}
	// Each of the four slices holds 128 model blocks of 32 bytes per row.
	if (!mapped.pData || mapped.RowPitch < 128u * 32u ||
	    mapped.DepthPitch < (unsigned long long)mapped.RowPitch * modelLightGlob.imageHeight)
	{
		ComCall<void>(dx.immediateContext, CTX_Unmap, image->texture.basemap.resource, 0u);
		R_UnlockImmediateContext();
		return;
	}
	modelLightGlob.currentImage = next;
	modelLightGlob.lockedBox = mapped;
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
