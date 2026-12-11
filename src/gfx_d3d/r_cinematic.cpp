// gfx_d3d/r_cinematic.cpp (Store build)
//
// The Bink cinematic's textures (the servers' PDBs list gfx_d3d/r_cinematic.cpp, all stubbed there). Its Y, cR,
// cB and alpha planes are filled to black when the device comes back (R_Cinematic_EndLostDevice, 140603660).

#include <string.h>

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"

// Store 1406033C0 (name unknown): fills a cinematic plane's texture with value, row pitch by height bytes, on the
// immediate context (the width is passed but unused). If Map fails it returns with the immediate context still
// locked (bugs.tsv)
void sub_1406033C0(ID3D11Resource *texture, int width, int height, int value)
{
	D3D11_MAPPED_SUBRESOURCE mapped;

	(void)width;
	R_LockImmediateContext();
	if (ComCall<HRESULT>(dx.immediateContext, CTX_Map, texture, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped) < 0)
		return;
	memset(mapped.pData, (unsigned char)value, mapped.RowPitch * height);
	ComCall<void>(dx.immediateContext, CTX_Unmap, texture, 0u);
	R_UnlockImmediateContext();
}

// ---- the Bink frame buffers -----------------------------------------------------------------------------------------

#include "gfx_d3d/r_image.h"

// Bink's frame buffer description (bink.h): Bink decodes into the planes' Buffer and BufferPitch, which the game points
// at its mapped textures while a frame decodes
struct BINKPLANE
{
	int Allocate;
	void *Buffer;
	unsigned int BufferPitch;
};

struct BINKFRAMEPLANESET
{
	BINKPLANE YPlane;
	BINKPLANE cRPlane;
	BINKPLANE cBPlane;
	BINKPLANE APlane;
};

struct BINKFRAMEBUFFERS
{
	int TotalFrames;
	unsigned int YABufferWidth;
	unsigned int YABufferHeight;
	unsigned int cRcBBufferWidth;
	unsigned int cRcBBufferHeight;
	unsigned int FrameNum;  // the frame being decoded into
	BINKFRAMEPLANESET Frames[2];
};
static_assert(sizeof(BINKFRAMEBUFFERS) == 0xD8, "BINKFRAMEBUFFERS");

// One Bink frame's planes as textures (name unknown): the staging copies the planes decode into
struct CinematicFrameImages
{
	GfxImage y;
	GfxImage cR;
	GfxImage cB;
	GfxImage a;
	bool hasAlpha;
};
static_assert(sizeof(CinematicFrameImages) == 0x1A8, "CinematicFrameImages");

extern BINKFRAMEBUFFERS unk_14A2C7E60;          // the cinematic's frame buffers
extern CinematicFrameImages unk_14A2C7F38[2];   // the frames' planes as textures
extern GfxImage unk_14A2C8288[4];               // the planes the cinematic shader samples: Y, cR, cB, A

// Store 140603980 (name unknown): before a frame decodes, maps every frame's plane textures (the frame being
// decoded into for writing, the others for reading), each under the immediate context lock, and points the Bink planes
// at the mapped memory; a plane whose Map fails keeps its old pointer. The alpha plane only when the frame has one
void sub_140603980()
{
	int frameNum;
	int frameIndex;
	D3D11_MAP mapType;
	D3D11_MAPPED_SUBRESOURCE mapped;
	CinematicFrameImages *images;
	BINKFRAMEPLANESET *planes;

	frameNum = unk_14A2C7E60.FrameNum;
	for (frameIndex = 0; frameIndex < unk_14A2C7E60.TotalFrames; ++frameIndex)
	{
		images = &unk_14A2C7F38[frameIndex];
		planes = &unk_14A2C7E60.Frames[frameIndex];
		mapType = (D3D11_MAP)((frameIndex == frameNum) + 1);
		R_LockImmediateContext();
		if (ComCall<HRESULT>(dx.immediateContext, CTX_Map, images->y.texture.basemap.resource, 0u, mapType, 0u, &mapped) >= 0)
		{
			planes->YPlane.Buffer = mapped.pData;
			planes->YPlane.BufferPitch = mapped.RowPitch;
		}
		if (ComCall<HRESULT>(dx.immediateContext, CTX_Map, images->cR.texture.basemap.resource, 0u, mapType, 0u, &mapped) >= 0)
		{
			planes->cRPlane.Buffer = mapped.pData;
			planes->cRPlane.BufferPitch = mapped.RowPitch;
		}
		if (ComCall<HRESULT>(dx.immediateContext, CTX_Map, images->cB.texture.basemap.resource, 0u, mapType, 0u, &mapped) >= 0)
		{
			planes->cBPlane.Buffer = mapped.pData;
			planes->cBPlane.BufferPitch = mapped.RowPitch;
		}
		if (images->hasAlpha
		    && ComCall<HRESULT>(dx.immediateContext, CTX_Map, images->a.texture.basemap.resource, 0u, mapType, 0u, &mapped) >= 0)
		{
			planes->APlane.Buffer = mapped.pData;
			planes->APlane.BufferPitch = mapped.RowPitch;
		}
		R_UnlockImmediateContext();
	}
}

// Store 1406047C0 (name unknown): after a frame decodes, under the immediate context lock, unmaps every frame's plane
// textures (clearing the Bink planes' pointers) and copies the decoded frame's planes into the ones the shader samples
void sub_1406047C0()
{
	int frameIndex;
	CinematicFrameImages *images;
	BINKFRAMEPLANESET *planes;
	unsigned int frameNum;

	R_LockImmediateContext();
	for (frameIndex = 0; frameIndex < unk_14A2C7E60.TotalFrames; ++frameIndex)
	{
		images = &unk_14A2C7F38[frameIndex];
		planes = &unk_14A2C7E60.Frames[frameIndex];
		ComCall<void>(dx.immediateContext, CTX_Unmap, images->y.texture.basemap.resource, 0u);
		planes->YPlane.Buffer = nullptr;
		ComCall<void>(dx.immediateContext, CTX_Unmap, images->cR.texture.basemap.resource, 0u);
		planes->cRPlane.Buffer = nullptr;
		ComCall<void>(dx.immediateContext, CTX_Unmap, images->cB.texture.basemap.resource, 0u);
		planes->cBPlane.Buffer = nullptr;
		if (images->hasAlpha)
		{
			ComCall<void>(dx.immediateContext, CTX_Unmap, images->a.texture.basemap.resource, 0u);
			planes->APlane.Buffer = nullptr;
		}
	}
	frameNum = unk_14A2C7E60.FrameNum;
	ComCall<void>(dx.immediateContext, CTX_CopyResource, unk_14A2C8288[0].texture.basemap.resource,
	              unk_14A2C7F38[frameNum].y.texture.basemap.resource);
	ComCall<void>(dx.immediateContext, CTX_CopyResource, unk_14A2C8288[1].texture.basemap.resource,
	              unk_14A2C7F38[frameNum].cR.texture.basemap.resource);
	ComCall<void>(dx.immediateContext, CTX_CopyResource, unk_14A2C8288[2].texture.basemap.resource,
	              unk_14A2C7F38[frameNum].cB.texture.basemap.resource);
	if (unk_14A2C7F38[frameNum].hasAlpha)
		ComCall<void>(dx.immediateContext, CTX_CopyResource, unk_14A2C8288[3].texture.basemap.resource,
		              unk_14A2C7F38[frameNum].a.texture.basemap.resource);
	R_UnlockImmediateContext();
}
