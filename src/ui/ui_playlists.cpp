// ui/ui_playlists.cpp (Store build)
//
// The playlist population graph (name and file unknown; next to the Store build's playlist code, which the servers'
// PDBs place in ui/ui_playlists.cpp without it). It draws the population data into the 256x256 image
// "menu_mp_playlist_population" through a CPU-writable staging copy of the image's texture.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_dxgi.h"
#include "gfx_d3d/r_image.h"

extern "C" {
float log10f(float x);
void *memset(void *dest, int value, unsigned long long size);
}

#define POPULATION_GRAPH_SIZE 256
#define POPULATION_GRAPH_SHIFT 7        // columns are drawn 7 to the left, wrapping
#define POPULATION_GRAPH_HEIGHT 35.0f   // rows of the tallest bar
#define POPULATION_COLOR_SET 0xFFFFFFFF
#define POPULATION_COLOR_CLEAR 0x00FFFFFF
#define POPULATION_COLOR_BAR 0xFEFFFFFF

GfxImage *Image_Register(const char *imageName, unsigned char semantic, int imageTrack);  // gfx_d3d/r_image.cpp
void sub_140536260(void *dest, int value, unsigned long long size);  // a memset (name unknown)

// Store 140514C10 (name unknown; 140514A70 calls it with the population data): when the image is 256x256, copies its
// texture's description as a staging texture the CPU writes, maps it (WRITE), and for each source byte (rows of the
// image's width) sets its pixel, rows flipped and columns shifted 7 to the left, opaque white when the byte is
// nonzero and transparent otherwise, summing each column. Then each column with a sum gets a bar of
// 35 * log10(sum) / log10(largest sum) pixels from the bottom. Copies the staging texture into the image's and
// releases it. Returns whether the image had the size
bool sub_140514C10(const unsigned char *population)
{
	GfxImage *image;
	D3D11_TEXTURE2D_DESC desc;
	ID3D11Texture2D *staging;
	D3D11_MAPPED_SUBRESOURCE mapped;
	int columnSums[POPULATION_GRAPH_SIZE];
	const unsigned char *src;
	unsigned int color;
	int largest;
	int row;
	int column;
	int height;
	int i;

	image = Image_Register("menu_mp_playlist_population", 0, 3);
	if (image->width != POPULATION_GRAPH_SIZE || image->height != POPULATION_GRAPH_SIZE)
		return false;
	R_LockImmediateContextWithPumpOnMain();
	ComCall<void>(image->texture.basemap.map, TEX2D_GetDesc, &desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	ComCall<HRESULT>(dx.d3d11device, DEV_CreateTexture2D, &desc, (const void *)nullptr, &staging);
	ComCall<HRESULT>(dx.immediateContext, CTX_Map, (ID3D11Resource *)staging, 0u, D3D11_MAP_WRITE, 0u, &mapped);
	largest = 0;
	sub_140536260(columnSums, 0, sizeof(columnSums));
	for (row = 0; row < image->height; ++row)
	{
		src = &population[(int)(image->width * row)];
		for (column = 0; column < image->width; ++column)
		{
			columnSums[column] += *src;
			if (columnSums[column] > largest)
				largest = columnSums[column];
			color = *src ? POPULATION_COLOR_SET : POPULATION_COLOR_CLEAR;
			++src;
			*(unsigned int *)((unsigned char *)mapped.pData +
			                  (unsigned int)((image->height - row - 1) * mapped.RowPitch +
			                                 (image->width - POPULATION_GRAPH_SHIFT + column) % image->width * 4)) =
				color;
		}
	}
	for (column = 0; column < POPULATION_GRAPH_SIZE; ++column)
	{
		if (!columnSums[column])
			continue;
		height = (int)(log10f((float)columnSums[column]) / log10f((float)largest) * POPULATION_GRAPH_HEIGHT);
		for (i = 0; i < height; ++i)
		{
			*(unsigned int *)((unsigned char *)mapped.pData +
			                  (unsigned int)((image->height - i - 1) * mapped.RowPitch +
			                                 (image->width - POPULATION_GRAPH_SHIFT + column) % image->width * 4)) =
				POPULATION_COLOR_BAR;
		}
	}
	ComCall<void>(dx.immediateContext, CTX_Unmap, (ID3D11Resource *)staging, 0u);
	ComCall<void>(dx.immediateContext, CTX_CopyResource, image->texture.basemap.resource, (ID3D11Resource *)staging);
	ComCall<unsigned int>(staging, UNK_Release);
	R_UnlockImmediateContext();
	return true;
}

// The image decoder the Store build links (name unknown; its info, scratch-buffer and decode entry points)
int sub_140699D30(const void *data, int dataSize, int *width, int *height, int *components);
void sub_14069A6E0(void *scratch, int scratchSize);  // hands the decoder a scratch buffer unless it has one
void sub_140699D10();                                // takes the scratch buffer back
void *sub_14069A620(const void *data, int dataSize, void *dest, int destWidth, int destHeight, int destX, int destY,
                    int bytesPerPixel, unsigned int destPitch, int unknown1, int unknown2, void (*callback1)(),
                    void (*callback2)());
void sub_140514F30();  // the decoder callbacks 140514F40 passes (names unknown)
void sub_140514A60();

// Store 140514F40 (name unknown; called from 1401B8C65, 1401B8E86, 140447B24, 1404494C3 and 14050A229): decodes an
// image file in memory into the named image when it fits, centred horizontally when its aspect ratio differs, through
// a cleared, CPU-written staging copy of the image's texture. Returns whether the decoder produced the image
bool sub_140514F40(const char *imageName, const void *data, int dataSize, void *scratch, int scratchSize)
{
	GfxImage *image;
	int width;
	int height;
	int components;
	D3D11_TEXTURE2D_DESC desc;
	ID3D11Texture2D *staging;
	D3D11_MAPPED_SUBRESOURCE mapped;
	int destX;
	void *decoded;

	image = Image_Register(imageName, 0, 3);
	if (!sub_140699D30(data, dataSize, &width, &height, &components) || width > image->width ||
	    height > image->height)
		return false;
	R_LockImmediateContextWithPumpOnMain();
	ComCall<void>(image->texture.basemap.map, TEX2D_GetDesc, &desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	ComCall<HRESULT>(dx.d3d11device, DEV_CreateTexture2D, &desc, (const void *)nullptr, &staging);
	ComCall<HRESULT>(dx.immediateContext, CTX_Map, (ID3D11Resource *)staging, 0u, D3D11_MAP_WRITE, 0u, &mapped);
	memset(mapped.pData, 0, image->height * mapped.RowPitch);
	sub_14069A6E0(scratch, scratchSize);
	destX = 0;
	if ((float)image->width / (float)image->height != (float)width / (float)height)
		destX = ((int)((float)height / (float)image->height * (float)image->width) - width) / 2;
	decoded = sub_14069A620(data, dataSize, mapped.pData, image->width, image->height, destX, 0, 4, mapped.RowPitch, 1,
	                        0, sub_140514F30, sub_140514A60);
	sub_140699D10();
	ComCall<void>(dx.immediateContext, CTX_Unmap, (ID3D11Resource *)staging, 0u);
	ComCall<void>(dx.immediateContext, CTX_CopyResource, image->texture.basemap.resource, (ID3D11Resource *)staging);
	ComCall<unsigned int>(staging, UNK_Release);
	R_UnlockImmediateContext();
	return decoded != nullptr;
}
