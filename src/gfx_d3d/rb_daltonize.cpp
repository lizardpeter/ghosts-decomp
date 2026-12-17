// gfx_d3d/rb_daltonize.cpp (Store build)
//
// The colour-blindness filter's lookup table (PS4 PDB gfx_d3d/rb_daltonize.cpp): a 32x32x32 volume texture whose
// texels are R_DaltonizeColor of their own colour, rebuilt when the filter's type, severity or intensity change. The
// servers' back end has the same functions; their R_UpdateDaltonizeData rounds with floorf where the Store build
// calls the CRT's floor on the widened value.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"

extern "C" double floor(double x);

#define IMAGE_PROG_DALTONIZE_CLUT 0x1A  // the servers' 0x18: the Store build has two image programs more before it
#define DALTONIZE_CLUT_SIZE 32
#define DALTONIZE_CLUT_FLAGS 0x1011033  // Image_SetupAndLoad flags of the table (a 3D texture)

extern unsigned int g_daltonizeClutImageHash;  // the type, severity and intensity the table was last built for
extern GfxImage *g_daltonizeClutImage;

void Image_Release(GfxImage *image);  // gfx_d3d/r_image.cpp

// PS4 PDB R_DaltonizeColor (rb_daltonize.cpp:62; Store 1401A9660): the colour simulated for and corrected by the
// filter's type (1-3) and severity, by intensity; type 0 leaves the corrected LMS colour uninitialized
void R_DaltonizeColor(float *color, int type, int severity, float intensity, float *outColor);

// PS4 PDB R_ShutdownDaltonize (rb_daltonize.cpp:52; Store 1401A9990)
void R_ShutdownDaltonize()
{
	if (g_daltonizeClutImage)
	{
		Image_Release(g_daltonizeClutImage);
		g_daltonizeClutImage = nullptr;
	}
}

// The byte of a filtered channel: rounded, then clamped to [0, 255]
static inline unsigned char R_DaltonizeChannel(float value)
{
	int channel;

	channel = (int)floor(value * 255.0f + 0.5f);
	if (channel >= 255)
		channel = 255;
	return channel > 0 ? (unsigned char)channel : 0;
}

// PS4 PDB R_UpdateDaltonizeData (rb_daltonize.cpp:124; Store 1401A99E0): unless the table was last built for the same
// type, severity and intensity (their hash), maps the table's texture (WRITE_DISCARD, under the immediate context
// lock) and fills each texel, red along x, green along y and blue along z in steps of 1/32, with its filtered colour
void R_UpdateDaltonizeData(int type, int severity, float intensity)
{
	unsigned int hash;
	D3D11_MAPPED_SUBRESOURCE mapped;
	float color[3];
	float filtered[4];
	unsigned char *texel;
	int x;
	int y;
	int z;

	hash = (unsigned int)(intensity * 255.0f) * 16 + type + severity;
	if (hash == g_daltonizeClutImageHash)
		return;
	g_daltonizeClutImageHash = hash;
	R_LockImmediateContext();
	ComCall<HRESULT>(dx.immediateContext, CTX_Map, g_daltonizeClutImage->texture.basemap.resource, 0u,
	                 D3D11_MAP_WRITE_DISCARD, 0u, &mapped);
	for (z = 0; z < DALTONIZE_CLUT_SIZE; ++z)
	{
		color[2] = (float)z * (1.0f / DALTONIZE_CLUT_SIZE);
		for (y = 0; y < DALTONIZE_CLUT_SIZE; ++y)
		{
			color[1] = (float)y * (1.0f / DALTONIZE_CLUT_SIZE);
			for (x = 0; x < DALTONIZE_CLUT_SIZE; ++x)
			{
				color[0] = (float)x * (1.0f / DALTONIZE_CLUT_SIZE);
				R_DaltonizeColor(color, type, severity, intensity, filtered);
				texel = (unsigned char *)mapped.pData + (unsigned int)(mapped.DepthPitch * z) +
				        (unsigned int)(mapped.RowPitch * y) + 4ull * x;
				texel[0] = R_DaltonizeChannel(filtered[0]);
				texel[1] = R_DaltonizeChannel(filtered[1]);
				texel[2] = R_DaltonizeChannel(filtered[2]);
				texel[3] = R_DaltonizeChannel(filtered[3]);
			}
		}
	}
	ComCall<void>(dx.immediateContext, CTX_Unmap, g_daltonizeClutImage->texture.basemap.resource, 0u);
	R_UnlockImmediateContext();
}

// PS4 PDB R_InitDaltonize (rb_daltonize.cpp:244; Store 1401A9920): the table's image, a 32x32x32 R8G8B8A8_UNORM volume
// texture, built for the default filter (type 1, severity 0, intensity 0.15)
void R_InitDaltonize()
{
	g_daltonizeClutImageHash = 0xFFFFFFFF;
	g_daltonizeClutImage = Image_AllocProg(IMAGE_PROG_DALTONIZE_CLUT, 4, 1);
	Image_SetupAndLoad(g_daltonizeClutImage, DALTONIZE_CLUT_SIZE, DALTONIZE_CLUT_SIZE, DALTONIZE_CLUT_SIZE,
	                   DALTONIZE_CLUT_FLAGS, DXGI_FORMAT_R8G8B8A8_UNORM, "<daltonize>");
	R_UpdateDaltonizeData(1, 0, 0.15f);
}
