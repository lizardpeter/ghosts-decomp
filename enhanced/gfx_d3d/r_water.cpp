#if !defined(IW6_VULKAN)
// gfx_d3d/r_water.cpp (Store build)
//
// The FFT water textures (TS_WATER_MAP): each frame the worker turns a water_t's spectrum (H0X, H0Y, wTerm) at the
// water's time into heights with an inverse FFT and uploads them as the 8-bit pixels of its image, through a
// CPU-written staging image. Names and layout from the servers' PDB (r_water.cpp: waterGlob, waterGlobStatic,
// WaterAmplitudesFromFrequencies, WaterPixelsFromAmplitudes, R_UploadWaterTextureInternal); the Store build inlines
// WaterPixelsFromAmplitudes into R_UploadWaterTextureInternal.

#include <emmintrin.h>
#include <string.h>

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_material.h"

#define IW6_SOURCE "gfx_d3d/r_water.cpp"
#include <iw6_static.h>

#define WATER_SIN_TABLE_SIZE 1024
#define WATER_MAX_SAMPLES 4096
#define WATER_SIN_TABLE_SCALE 162.97466f  // WATER_SIN_TABLE_SIZE / (2 pi)
#define WATER_COS_OFFSET 0xFF             // a quarter of the table is 256: see the bug ledger

struct complex_s
{
	float real;
	float imag;
};

struct WaterGlob  // 0x9000 (PS4 PDB)
{
	float HX[WATER_MAX_SAMPLES];
	float HY[WATER_MAX_SAMPLES];
	unsigned char pixels[WATER_MAX_SAMPLES];
};
static_assert(sizeof(WaterGlob) == 0x9000, "WaterGlob");

struct WaterGlobStatic  // 0x1C00 (PS4 PDB)
{
	float sinTable[WATER_SIN_TABLE_SIZE];
	complex_s fftTrigTable[256];
	int fftBitswap[256];
};
static_assert(sizeof(WaterGlobStatic) == 0x1C00, "WaterGlobStatic");

struct WaterWorkerCmd  // 0x8 (PS4 PDB)
{
	water_t *water;
};

IW6_STATIC WaterGlob waterGlob IW6_AT("", "waterGlob");
IW6_STATIC WaterGlobStatic waterGlobStatic IW6_AT("", "waterGlobStatic");

// universal/com_vector4_const.cpp
extern const __m128 g_one;
extern const __m128 g_fltMin;
extern const __m128 g_negativeZero;

// Store 14066B1E0: the inverse FFT of the rows, a transpose, the columns, and transposes back (FFT, TransposeArray)
void WaterAmplitudesFromFrequencies(float *__restrict HX, float *__restrict HY, const water_t *__restrict water);

#include "gfx_d3d/r_water_samples.h"

// Store 14066ABE0 (PS4 1402FF740, r_water.cpp:482): the water's spectrum at its time (H0 times the cosine and sine of
// wTerm * time, through the sine table; zero where wTerm is 0), to heights, to pixels; then, holding the immediate
// context, the pixels go row by row into the mapped staging image, which is copied into the image's texture and its
// mips regenerated
void R_UploadWaterTextureInternal(void *data)
{
	water_t *water = ((WaterWorkerCmd *)data)->water;
	// B0105: both the SSE and AVX2 workers use the same fixed-size scratch.
	if (water->N <= 0 || water->M <= 0 || water->M > WATER_MAX_SAMPLES / water->N)
		return;
	float scaledTime = water->writable.floatTime * WATER_SIN_TABLE_SCALE;
	const int count = water->N * water->M;
	const bool wide = count >= 16 && !(count & 15) && IW6_HasAVX2();
	if (wide)
		WaterSpectrumAVX2(waterGlob.HX, waterGlob.HY, water, waterGlobStatic.sinTable, scaledTime, count);
	else
		WaterSpectrumScalar(waterGlob.HX, waterGlob.HY, water, waterGlobStatic.sinTable, scaledTime, count);
	WaterAmplitudesFromFrequencies(waterGlob.HX, waterGlob.HY, water);
	if (wide)
		WaterPixelsAVX2(waterGlob.pixels, waterGlob.HX, waterGlob.HY, count);
	else
		WaterPixelsFromAmplitudes(waterGlob.pixels, waterGlob.HX, waterGlob.HY, water);

	R_LockImmediateContext();
	ID3D11Texture1D *staging = water->stagingImage->texture.basemap.linemap;
	unsigned int width = water->stagingImage->width;
	unsigned int height = water->stagingImage->height;
	if (!width || !height || width > (unsigned)count / height)
	{
		R_UnlockImmediateContext();
		return;
	}
	D3D11_MAPPED_SUBRESOURCE mapped = {};
	if (ComCall<HRESULT>(dx.immediateContext, CTX_Map, (ID3D11Resource *)staging, 0u, D3D11_MAP_WRITE, 0u, &mapped) < 0)
	{
		R_UnlockImmediateContext();
		return;
	}
	if (!mapped.pData || mapped.RowPitch < width)
	{
		ComCall<void>(dx.immediateContext, CTX_Unmap, (ID3D11Resource *)staging, 0u);
		R_UnlockImmediateContext();
		return;
	}
	for (unsigned int row = 0; row < height; ++row)
		memcpy((unsigned char *)mapped.pData + (unsigned long long)mapped.RowPitch * row, &waterGlob.pixels[row * width], width);
	ComCall<void>(dx.immediateContext, CTX_Unmap, (ID3D11Resource *)staging, 0u);
	ID3D11Resource *texture;
	ComCall<void>(water->image->texture.shaderView, VIEW_GetResource, &texture);
	ComCall<void>(dx.immediateContext, CTX_CopySubresourceRegion, texture, 0u, 0u, 0u, 0u, (ID3D11Resource *)staging,
	              0u, (const void *)nullptr);
	ComCall<unsigned int>(texture, UNK_Release);
	ComCall<void>(dx.immediateContext, CTX_GenerateMips, water->image->texture.shaderView);
	R_UnlockImmediateContext();
}
#endif
