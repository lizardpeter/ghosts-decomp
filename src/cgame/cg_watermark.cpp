// cgame/cg_watermark.cpp (Store build)
//
// The screen watermark (the servers' PDBs keep only cg_watermark.obj's inline helpers from gfx_d3d/r_globals_d3d.h
// and its statics, s_waterMark and s_waterMark_lastUpdate, with the types Watermark and WatermarkDrawState): a
// 192x16 image, "code_watermark", into which the console id and address are drawn, refreshed at most every 333 ms
// through a CPU-written staging copy of its texture.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_dxgi.h"
#include "gfx_d3d/r_image.h"
#include "qcommon/qcommon.h"

#define IW6_SOURCE "gfx_d3d/r_globals_d3d.h"
#include <iw6_static.h>

#define WATERMARK_WIDTH 192
#define WATERMARK_HEIGHT 16
#define WATERMARK_UPDATE_MSEC 333

// The values drawn when the console id can't be read (and the low half when the id is 64-bit)
#define WATERMARK_DEFAULT_IP 0xCC69DD43
#define WATERMARK_DEFAULT_ID_HIGH 0xBF4857B16BC16B3Eull
#define WATERMARK_DEFAULT_ID_LOW 0x09FD0CCA7B93D108ull

struct Watermark  // 0x20
{
	bool valid;
	bool consoleId128bit;
	unsigned long long consoleIdHigh;
	unsigned long long consoleIdLow;
	unsigned int ip;
};
static_assert(__builtin_offsetof(Watermark, ip) == 0x18, "Watermark");

struct WatermarkDrawState  // 0x20
{
	unsigned char *imagePtr;
	bool linear;
	unsigned int pitch;
	GfxImage *image;
};
static_assert(__builtin_offsetof(WatermarkDrawState, image) == 0x10, "WatermarkDrawState");

IW6_STATIC Watermark s_waterMark IW6_AT("", "s_waterMark");
IW6_STATIC int s_waterMark_lastUpdate IW6_AT("", "s_waterMark_lastUpdate");

GfxImage *Image_Register(const char *imageName, unsigned char semantic, int imageTrack);  // gfx_d3d/r_image.cpp
// Store 14054BBF0 (name unknown): the console id and address; nonzero on success
int sub_14054BBF0(int flags, unsigned int *unknown, unsigned int *ip, unsigned long long *idHigh,
                  unsigned long long *idLow, unsigned long long *unknown2);
void sub_140186050(WatermarkDrawState *state);  // Store 140186050 (name unknown): draws s_waterMark into the image

// Store 140186520 (name unknown; 1401864A7 calls it): at most every 333 ms, reads the console id and address into
// s_waterMark (or the defaults, marked invalid), and when "code_watermark" is 192x16 maps a staging copy of its
// texture (WRITE), draws the watermark into it, copies it into the image's texture and releases it; the time is only
// recorded when it drew. Otherwise it fails with "Failed to build watermark."
void sub_140186520()
{
	int now;
	unsigned int unknown;
	unsigned int ip;
	unsigned long long idHigh;
	unsigned long long idLow;
	unsigned long long unknown2;
	GfxImage *image;
	D3D11_TEXTURE2D_DESC desc;
	ID3D11Texture2D *staging;
	D3D11_MAPPED_SUBRESOURCE mapped;
	WatermarkDrawState drawState;

	now = Sys_Milliseconds();
	if (s_waterMark_lastUpdate + WATERMARK_UPDATE_MSEC > now)
		return;
	idHigh = 0;
	idLow = 0;
	unknown = 0;
	unknown2 = 0;
	ip = 0;
	if (sub_14054BBF0(1, &unknown, &ip, &idHigh, &idLow, &unknown2))
	{
		s_waterMark.ip = ip;
		s_waterMark.consoleIdHigh = idHigh;
		if (idLow)
		{
			s_waterMark.consoleId128bit = true;
			s_waterMark.valid = true;
			s_waterMark.consoleIdLow = idLow;
		}
		else
		{
			s_waterMark.consoleId128bit = false;
			s_waterMark.valid = true;
			s_waterMark.consoleIdLow = WATERMARK_DEFAULT_ID_LOW;
		}
	}
	else
	{
		s_waterMark.ip = WATERMARK_DEFAULT_IP;
		s_waterMark.consoleIdHigh = WATERMARK_DEFAULT_ID_HIGH;
		s_waterMark.valid = false;
		s_waterMark.consoleIdLow = WATERMARK_DEFAULT_ID_LOW;
	}
	image = Image_Register("code_watermark", 0, 3);
	drawState.image = image;
	if (image->width != WATERMARK_WIDTH || image->height != WATERMARK_HEIGHT)
	{
		Com_Error(ERR_DROP, "Failed to build watermark.");
		return;
	}
	R_LockImmediateContextWithPumpOnMain();
	ComCall<void>(image->texture.basemap.map, TEX2D_GetDesc, &desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	ComCall<HRESULT>(dx.d3d11device, DEV_CreateTexture2D, &desc, (const void *)nullptr, &staging);
	ComCall<HRESULT>(dx.immediateContext, CTX_Map, (ID3D11Resource *)staging, 0u, D3D11_MAP_WRITE, 0u, &mapped);
	drawState.imagePtr = (unsigned char *)mapped.pData;
	drawState.pitch = mapped.RowPitch;
	drawState.linear = true;
	sub_140186050(&drawState);
	ComCall<void>(dx.immediateContext, CTX_Unmap, (ID3D11Resource *)staging, 0u);
	ComCall<void>(dx.immediateContext, CTX_CopyResource, drawState.image->texture.basemap.resource,
	              (ID3D11Resource *)staging);
	ComCall<unsigned int>(staging, UNK_Release);
	R_UnlockImmediateContext();
	s_waterMark_lastUpdate = now;
}
