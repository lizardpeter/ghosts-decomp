// gfx_d3d/r_image.cpp (Store build)
//
// Creating the Direct3D 11 textures and views of images, from the Microsoft Store build (iw6mp64_MSStore_ship).
// Names come from the servers' PDBs (iw6_ds_xb3/iw6_ds_ps4 gfx_d3d/r_image.cpp, whose back end is stubbed) or,
// for the texture creation functions, from Black Ops' r_image.cpp (Image_Create2DTexture_PC and friends, the D3D9
// ancestors); the rest are unknown.

#include "database/db_local.h"
#include "database/xasset_type.h"
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_state_d3d11.h"
#include "qcommon/cmd.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#define IW6_SOURCE "gfx_d3d/r_image.cpp"
#include <iw6_static.h>

IW6_STATIC GfxImage g_imageProgs[] IW6_AT("", "g_imageProgs");
IW6_STATIC const char *g_imageProgNames[] IW6_AT("", "g_imageProgNames");
IW6_STATIC GfxImage *g_defaultDepthImage IW6_AT("", "g_defaultDepthImage");

extern const dvar_t *r_loadForRenderer;       // gfx_d3d/r_dvars.cpp
extern const dvar_t *r_picmip_water;          // gfx_d3d/r_dvars.cpp
extern unsigned int unk_14A3852BC;            // the multisample count (in DxGlobals, Store layout)

#define IMAGE_PROG_DEFAULT_DEPTH 0x51

// Store 14062AB40 (gfx_d3d/r_image.cpp:658)
GfxImage *Image_AllocProg(int imageProgType, unsigned char category, unsigned char semantic)
{
	GfxImage *image = &g_imageProgs[imageProgType];
	image->name = g_imageProgNames[imageProgType];
	image->category = category;
	image->semantic = semantic;
	return image;
}

// Store 14062AB70 (name unknown): copies `count` subresources of the source image's texture into `dest`, the
// streaming update's new texture
void sub_14062AB70(GfxTexture *dest, unsigned int destSubresource, GfxImage *source, unsigned int sourceSubresource,
                   int count)
{
	for (int i = 0; i < count; i++)
		ComCall<void>(dx.immediateContext, CTX_CopySubresourceRegion, dest->basemap.resource, destSubresource + i, 0u,
		              0u, 0u, source->texture.basemap.resource, sourceSubresource + i, (const void *)nullptr);
}

// Store 14062AC10 (name unknown): the 1D texture
void sub_14062AC10(GfxImage *image, unsigned short width, int mipmapCount, int imageFlags, DXGI_FORMAT imageFormat,
                   const D3D11_SUBRESOURCE_DATA *initData)
{
	D3D11_TEXTURE1D_DESC desc;

	image->width = width;
	image->height = 1;
	image->depth = 1;
	image->mapType = MAPTYPE_1D;
	desc.Width = width;
	desc.MipLevels = mipmapCount;
	desc.ArraySize = 1;
	desc.Format = imageFormat;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = 0;
	desc.MiscFlags = 0;
	sub_14062E820(imageFlags, &desc.Usage, &desc.BindFlags, &desc.CPUAccessFlags);
	ComCall<long>(dx.d3d11device, DEV_CreateTexture1D, &desc, initData, &image->texture.basemap.linemap);
	if (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)
		ComCall<long>(dx.d3d11device, DEV_CreateShaderResourceView, image->texture.basemap.resource,
		              (const D3D11_SHADER_RESOURCE_VIEW_DESC *)nullptr, &image->texture.shaderView);
	else
		image->texture.shaderView = nullptr;
	sub_1401B0040(image);
}

// Store 14062ACD0 (Black Ops' Image_Create2DTexture_PC, gfx_d3d/r_image.cpp:642, plus the initial data)
void Image_Create2DTexture_PC(GfxImage *image, unsigned short width, unsigned short height, int mipmapCount,
                              int imageFlags, DXGI_FORMAT imageFormat, const D3D11_SUBRESOURCE_DATA *initData)
{
	D3D11_TEXTURE2D_DESC desc;
	D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc;

	desc.Width = width;
	desc.Height = height;
	image->width = width;
	image->height = height;
	image->depth = 1;
	image->mapType = MAPTYPE_2D;
	desc.MipLevels = mipmapCount;
	desc.ArraySize = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = 0;
	desc.MiscFlags = 0;
	if (imageFlags & IMG_FLAG_TYPELESS)
		desc.Format = sub_14062C460(imageFormat);
	else
		desc.Format = imageFormat;
	desc.MiscFlags |= (imageFlags >> 23) & D3D11_RESOURCE_MISC_GENERATE_MIPS;
	Image_SetTextureDescMSAASettings(&desc, imageFlags);
	sub_14062E820(imageFlags, &desc.Usage, &desc.BindFlags, &desc.CPUAccessFlags);
	ComCall<long>(dx.d3d11device, DEV_CreateTexture2D, &desc, initData, &image->texture.basemap.map);
	if (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)
	{
		// a depth texture is read as a colour
		if (imageFlags & IMG_FLAG_DEPTH)
		{
			if (imageFormat == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
				viewDesc.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
			else if (imageFormat == DXGI_FORMAT_D32_FLOAT)
				viewDesc.Format = DXGI_FORMAT_R32_FLOAT;
			else if (imageFormat == DXGI_FORMAT_D16_UNORM)
				viewDesc.Format = DXGI_FORMAT_R16_UNORM;
			else
				viewDesc.Format = imageFormat;
		}
		else
		{
			viewDesc.Format = imageFormat;
		}
		if (imageFlags & IMG_FLAG_MULTISAMPLE)
		{
			viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
		}
		else
		{
			viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			viewDesc.Texture.MostDetailedMip = 0;
			viewDesc.Texture.MipLevels = 0xffffffff;
		}
		ComCall<long>(dx.d3d11device, DEV_CreateShaderResourceView, image->texture.basemap.resource, &viewDesc,
		              &image->texture.shaderView);
	}
	else
	{
		image->texture.shaderView = nullptr;
	}
	sub_1401B0040(image);
}

// Store 14062AE30 (Black Ops' Image_Create3DTexture_PC, gfx_d3d/r_image.cpp:696, plus the initial data)
void Image_Create3DTexture_PC(GfxImage *image, unsigned short width, unsigned short height, unsigned short depth,
                              int mipmapCount, int imageFlags, DXGI_FORMAT imageFormat,
                              const D3D11_SUBRESOURCE_DATA *initData)
{
	D3D11_TEXTURE3D_DESC desc;
	D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc;

	desc.Width = width;
	desc.Height = height;
	desc.Depth = depth;
	desc.MipLevels = mipmapCount;
	image->width = width;
	image->height = height;
	image->depth = depth;
	image->mapType = MAPTYPE_3D;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = 0;
	desc.MiscFlags = 0;
	if (imageFlags & IMG_FLAG_TYPELESS)
		desc.Format = sub_14062C460(imageFormat);
	else
		desc.Format = imageFormat;
	sub_14062E820(imageFlags, &desc.Usage, &desc.BindFlags, &desc.CPUAccessFlags);
	ComCall<long>(dx.d3d11device, DEV_CreateTexture3D, &desc, initData, &image->texture.basemap.volmap);
	if (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)
	{
		viewDesc.Format = imageFormat;
		viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
		viewDesc.Texture.MostDetailedMip = 0;
		viewDesc.Texture.MipLevels = 0xffffffff;
		ComCall<long>(dx.d3d11device, DEV_CreateShaderResourceView, image->texture.basemap.resource, &viewDesc,
		              &image->texture.shaderView);
	}
	else
	{
		image->texture.shaderView = nullptr;
	}
	sub_1401B0040(image);
}

// Store 14062AF40 (name unknown): the 2D texture array (one slice per element)
void sub_14062AF40(GfxImage *image, unsigned short width, unsigned short height, unsigned short numElements,
                   int mipmapCount, int imageFlags, DXGI_FORMAT imageFormat, const D3D11_SUBRESOURCE_DATA *initData)
{
	D3D11_TEXTURE2D_DESC desc;

	image->width = width;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = 0;
	desc.MiscFlags = 0;
	desc.Width = width;
	desc.Height = height;
	desc.MipLevels = mipmapCount;
	desc.ArraySize = numElements;
	desc.Format = imageFormat;
	image->height = height;
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	image->depth = 1;
	image->mapType = MAPTYPE_ARRAY;
	sub_14062E820(imageFlags, &desc.Usage, &desc.BindFlags, &desc.CPUAccessFlags);
	ComCall<long>(dx.d3d11device, DEV_CreateTexture2D, &desc, initData, &image->texture.basemap.map);
	if (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)
		ComCall<long>(dx.d3d11device, DEV_CreateShaderResourceView, image->texture.basemap.resource,
		              (const D3D11_SHADER_RESOURCE_VIEW_DESC *)nullptr, &image->texture.shaderView);
	else
		image->texture.shaderView = nullptr;
	sub_1401B0040(image);
}

// Store 14062B020 (Black Ops' Image_CreateCubeTexture_PC, gfx_d3d/r_image.cpp:738, plus flags and initial data).
// Every cube texture is made sRGB.
void Image_CreateCubeTexture_PC(GfxImage *image, unsigned short edgeLen, int mipmapCount, int imageFlags,
                                DXGI_FORMAT imageFormat, const D3D11_SUBRESOURCE_DATA *initData)
{
	D3D11_TEXTURE2D_DESC desc;

	image->width = edgeLen;
	image->height = edgeLen;
	image->depth = 1;
	image->mapType = MAPTYPE_CUBE;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = 0;
	desc.Width = edgeLen;
	desc.Height = edgeLen;
	desc.MipLevels = mipmapCount;
	desc.ArraySize = 6;
	desc.Format = sub_14062E8A0(imageFormat);
	desc.SampleDesc.Count = 1;
	desc.SampleDesc.Quality = 0;
	desc.MiscFlags = 4;  // D3D11_RESOURCE_MISC_TEXTURECUBE
	sub_14062E820(imageFlags, &desc.Usage, &desc.BindFlags, &desc.CPUAccessFlags);
	ComCall<long>(dx.d3d11device, DEV_CreateTexture2D, &desc, initData, &image->texture.basemap.cubemap);
	if (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)
		ComCall<long>(dx.d3d11device, DEV_CreateShaderResourceView, image->texture.basemap.resource,
		              (const D3D11_SHADER_RESOURCE_VIEW_DESC *)nullptr, &image->texture.shaderView);
	else
		image->texture.shaderView = nullptr;
	sub_1401B0040(image);
}

// Store 14062B110 (name unknown): creates a texture like the image's at stream level `picmip` (the image itself is
// left alone; its texture and views are returned in `outTexture`)
void sub_14062B110(GfxImage *image, unsigned int picmip, GfxTexture *outTexture)
{
	GfxImage streamed = *image;

	streamed.texture.basemap.map = nullptr;
	sub_14062DA40(&streamed, picmip);
	if (streamed.mapType == MAPTYPE_2D)
		Image_Create2DTexture_PC(&streamed, streamed.width, streamed.height, streamed.levelCount, 0, streamed.format,
		                         nullptr);
	else if (streamed.mapType == MAPTYPE_3D)
		Image_Create3DTexture_PC(&streamed, streamed.width, streamed.height, streamed.depth, streamed.levelCount, 0,
		                         streamed.format, nullptr);
	else if (streamed.mapType == MAPTYPE_ARRAY)
		sub_14062AF40(&streamed, streamed.width, streamed.height, streamed.numElements, streamed.levelCount, 0,
		              streamed.format, nullptr);
	else
		Image_CreateCubeTexture_PC(&streamed, streamed.width, streamed.levelCount, 0, streamed.format, nullptr);
	*outTexture = streamed.texture;
}

// Store 14062B310 (gfx_d3d/r_image.cpp:2731)
ID3D11RenderTargetView *Image_GetColorRenderTarget(unsigned int imageProgType, GfxImage *image, int imageFlags,
                                                   DXGI_FORMAT format)
{
	D3D11_RENDER_TARGET_VIEW_DESC viewDesc;
	ID3D11RenderTargetView *surface;

	viewDesc.Format = format;
	if (imageFlags & IMG_FLAG_MULTISAMPLE)
	{
		viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
	}
	else
	{
		viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
		viewDesc.MipSlice = 0;
	}
	ComCall<long>(dx.d3d11device, DEV_CreateRenderTargetView, image->texture.basemap.resource, &viewDesc, &surface);
	return surface;
}

// Store 14062B360 (gfx_d3d/r_image.cpp:2709)
ID3D11DepthStencilView *Image_GetDepthStencilRenderTarget(unsigned int imageProgType, GfxImage *image)
{
	D3D11_DEPTH_STENCIL_VIEW_DESC depthStencilViewDesc;
	ID3D11DepthStencilView *surface;

	if (imageProgType < 2)
		depthStencilViewDesc.Format = sub_14064F350();
	else
		depthStencilViewDesc.Format = sub_14064F310();
	depthStencilViewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
	depthStencilViewDesc.Flags = 0;
	depthStencilViewDesc.MipSlice = 0;
	ComCall<long>(dx.d3d11device, DEV_CreateDepthStencilView, image->texture.basemap.resource, &depthStencilViewDesc,
	              &surface);
	return surface;
}

// Store 1401AFD20 (name unknown): the bytes a texture of this format and size takes, every mip and array slice
unsigned long long sub_1401AFD20(DXGI_FORMAT format, unsigned int width, unsigned int height, unsigned int depth,
	unsigned int mipLevels, unsigned int arraySize);

// D3D11_RESOURCE_DIMENSION
enum
{
	D3D11_RESOURCE_DIMENSION_TEXTURE1D = 2,
	D3D11_RESOURCE_DIMENSION_TEXTURE2D = 3,
	D3D11_RESOURCE_DIMENSION_TEXTURE3D = 4,
};

// Store 1401AFEA0 (name unknown; with the GameWorks code, but called for every image: sub_1401B0040 adds what it
// returns to the tracked texture memory at 14A385390, sub_1401B0060 takes it off): the size of the image's texture in
// bytes, from its type (ID3D11Resource::GetType) and description; 0 without a texture or for a buffer
unsigned long long sub_1401AFEA0(const GfxImage *image)
{
	int dimension;
	ID3D11Resource *resource = image->texture.basemap.resource;
	if (!resource)
		return 0;
	ComCall<void>(resource, RES_GetType, &dimension);
	if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE1D)
	{
		D3D11_TEXTURE1D_DESC desc;
		ComCall<void>(image->texture.basemap.linemap, TEX1D_GetDesc, &desc);
		return sub_1401AFD20(desc.Format, desc.Width, 1u, 1u, desc.MipLevels, desc.ArraySize);
	}
	if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
	{
		D3D11_TEXTURE2D_DESC desc;
		ComCall<void>(image->texture.basemap.map, TEX2D_GetDesc, &desc);
		return sub_1401AFD20(desc.Format, desc.Width, desc.Height, 1u, desc.MipLevels, desc.ArraySize);
	}
	if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D)
	{
		D3D11_TEXTURE3D_DESC desc;
		ComCall<void>(image->texture.basemap.volmap, TEX3D_GetDesc, &desc);
		return sub_1401AFD20(desc.Format, desc.Width, desc.Height, desc.Depth, desc.MipLevels, 1u);
	}
	return 0;
}

void sub_1401B0060(GfxImage *image);  // takes the image's texture size off the tracked texture memory (14A385390)
void sub_1401AC0E0(ID3D11ShaderResourceView **view);  // *view = NULL

// Store 14062B470 (Image_Release(GfxImage *), gfx_d3d/r_image.cpp in the servers' PDBs, where it is stubbed):
// untracks the texture, clears the image's texture and views before releasing them, and zeroes its card memory
void Image_Release(GfxImage *image)
{
	ID3D11ShaderResourceView *shaderView;
	ID3D11ShaderResourceView *shaderViewAlternate;
	ID3D11Resource *basemap;

	if (image->texture.basemap.resource)
		sub_1401B0060(image);
	shaderView = image->texture.shaderView;
	shaderViewAlternate = image->texture.shaderViewAlternate;
	sub_1401AC0E0(&image->texture.shaderView);
	sub_1401AC0E0(&image->texture.shaderViewAlternate);
	basemap = image->texture.basemap.resource;
	image->texture.basemap.resource = nullptr;
	if (shaderView)
		ComCall<unsigned int>(shaderView, UNK_Release);
	if (shaderViewAlternate)
		ComCall<unsigned int>(shaderViewAlternate, UNK_Release);
	if (basemap)
		ComCall<unsigned int>(basemap, UNK_Release);
	image->cardMemory.platform[0] = 0;
	image->cardMemory.platform[1] = 0;
}

// Store 14062B500 (name unknown): Image_Release's clearing and releases alone, without the tracking or the card
// memory; the image streaming code calls it before putting the texture of another stream level in place
void sub_14062B500(GfxImage *image)
{
	ID3D11ShaderResourceView *shaderView;
	ID3D11ShaderResourceView *shaderViewAlternate;
	ID3D11Resource *basemap;

	shaderView = image->texture.shaderView;
	shaderViewAlternate = image->texture.shaderViewAlternate;
	sub_1401AC0E0(&image->texture.shaderView);
	sub_1401AC0E0(&image->texture.shaderViewAlternate);
	basemap = image->texture.basemap.resource;
	image->texture.basemap.resource = nullptr;
	if (shaderView)
		ComCall<unsigned int>(shaderView, UNK_Release);
	if (shaderViewAlternate)
		ComCall<unsigned int>(shaderViewAlternate, UNK_Release);
	if (basemap)
		ComCall<unsigned int>(basemap, UNK_Release);
}

// Store 14062B840 (name unknown): makes the image's shader view the sRGB or the linear one. The wanted view format is
// the base map's in its sRGB form (R_MakeSRGBFormat) or, for linear, its TYPELESS formats made UNORM (R8G8B8A8 and
// BC1-3: a narrower R_MakeNonTypelessFormat, inline); if the current view has another format, the alternate view
// (made on first use with the wanted format) and the current one change places. Only 2D and 3D images are handled
void sub_14062B840(GfxImage *image, bool srgb)
{
	D3D11_TEXTURE2D_DESC desc2D;
	D3D11_TEXTURE3D_DESC desc3D;
	D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc;
	DXGI_FORMAT format;
	DXGI_FORMAT viewFormat;
	ID3D11Resource *basemap;
	ID3D11ShaderResourceView *alternate;

	if (image->mapType == MAPTYPE_2D)
	{
		ComCall<void>(image->texture.basemap.resource, TEX2D_GetDesc, &desc2D);
		format = desc2D.Format;
	}
	else if (image->mapType == MAPTYPE_3D)
	{
		ComCall<void>(image->texture.basemap.resource, TEX3D_GetDesc, &desc3D);
		format = desc3D.Format;
	}
	else
	{
		return;
	}
	if (srgb)
		viewFormat = R_MakeSRGBFormat(format);
	else if (format == DXGI_FORMAT_R8G8B8A8_TYPELESS)
		viewFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
	else if (format == DXGI_FORMAT_BC1_TYPELESS)
		viewFormat = DXGI_FORMAT_BC1_UNORM;
	else if (format == DXGI_FORMAT_BC2_TYPELESS)
		viewFormat = DXGI_FORMAT_BC2_UNORM;
	else if (format == DXGI_FORMAT_BC3_TYPELESS)
		viewFormat = DXGI_FORMAT_BC3_UNORM;
	else
		viewFormat = format;
	basemap = image->texture.basemap.resource;
	ComCall<void>(image->texture.shaderView, SRV_GetDesc, &viewDesc);
	if (viewDesc.Format == viewFormat)
		return;
	alternate = image->texture.shaderViewAlternate;
	if (!alternate)
	{
		viewDesc.Format = viewFormat;
		ComCall<HRESULT>(dx.d3d11device, DEV_CreateShaderResourceView, basemap, &viewDesc,
		                 &image->texture.shaderViewAlternate);
		alternate = image->texture.shaderViewAlternate;
	}
	image->texture.shaderViewAlternate = image->texture.shaderView;
	image->texture.shaderView = alternate;
}

// Store 14062B580 (name unknown): uploads stream level `picmip` of the image from `data` into `texture`, made by
// sub_14062B110: every face and mip level when picmip is not 0 or the level has one mip, else only as many mips as
// the full image has
void sub_14062B580(GfxTexture *texture, GfxImage *image, unsigned int picmip, const unsigned char *data)
{
	D3D11_SUBRESOURCE_DATA initData[4096];
	int faceCount;
	unsigned int levelCount;
	int uploadCount;
	DXGI_FORMAT format;

	if (image->mapType == MAPTYPE_CUBE)
		faceCount = 6;
	else if (image->mapType == MAPTYPE_ARRAY)
		faceCount = image->numElements;
	else
		faceCount = 1;
	GfxImageStreamLevel *level = &image->streamLevels[picmip];
	levelCount = image->streamLevels[picmip].cardMemoryAndLevelCount >> 26;
	format = image->format;
	if (picmip == 0 && levelCount > 1)
		uploadCount = Image_CountMipmaps(0, level->width, level->height, image->depth);
	else
		uploadCount = 1;
	for (int faceIndex = 0; faceIndex < faceCount; faceIndex++)
	{
		int face;
		if (faceCount == 1)
			face = 0;
		else if (image->mapType == MAPTYPE_ARRAY)
			face = faceIndex;
		else
			face = Image_CubemapFace(faceIndex);
		D3D11_SUBRESOURCE_DATA *sub = &initData[face * levelCount];
		for (int mipLevel = 0; mipLevel < (int)levelCount; mipLevel++)
		{
			unsigned int width = level->width >> mipLevel;
			if (width <= 1)
				width = 1;
			unsigned int height = level->height >> mipLevel;
			if (height <= 1)
				height = 1;
			unsigned int depth = image->depth >> mipLevel;
			sub->pSysMem = data;
			sub->SysMemPitch = Image_GetCardMemoryAmountForMipLevel(format, width, 1, 1);
			sub->SysMemSlicePitch = Image_GetCardMemoryAmountForMipLevel(format, width, height, 1);
			if (depth <= 1)
				depth = 1;
			data += Image_GetCardMemoryAmountForMipLevel(format, width, height, depth);
			sub++;
		}
	}
	for (int faceIndex = 0; faceIndex < faceCount; faceIndex++)
	{
		int face;
		if (faceCount == 1)
			face = 0;
		else if (image->mapType == MAPTYPE_ARRAY)
			face = faceIndex;
		else
			face = Image_CubemapFace(faceIndex);
		for (int mipLevel = 0; mipLevel < uploadCount; mipLevel++)
		{
			const D3D11_SUBRESOURCE_DATA *sub = &initData[face * levelCount + mipLevel];
			ComCall<void>(dx.immediateContext, CTX_UpdateSubresource, texture->basemap.resource,
			              face * levelCount + mipLevel, (const void *)nullptr, sub->pSysMem, sub->SysMemPitch,
			              sub->SysMemSlicePitch);
		}
	}
}

// Store 14062B960 (gfx_d3d/r_image.cpp:954)
void Image_SetTextureDescMSAASettings(D3D11_TEXTURE2D_DESC *texDesc, unsigned int imageFlags)
{
	if (imageFlags & IMG_FLAG_MULTISAMPLE)
	{
		texDesc->SampleDesc.Count = unk_14A3852BC;
		texDesc->SampleDesc.Quality = D3D11_STANDARD_MULTISAMPLE_PATTERN;
	}
	else
	{
		texDesc->SampleDesc.Count = 1;
		texDesc->SampleDesc.Quality = 0;
	}
}

// Store 14062B980 (gfx_d3d/r_image.cpp:1405)
void Image_SetupRenderTarget(GfxImage *image, unsigned short width, unsigned short height, int imageFlags,
                             DXGI_FORMAT imageFormat, const char *name)
{
	Image_SetupAndLoad(image, width, height, 1, imageFlags | IMG_FLAG_RENDERTARGET | IMG_FLAG_NOMIPMAPS | 1,
	                   imageFormat, name);
}

// Store 14062B9C0 (gfx_d3d/r_image.cpp:1388)
void Image_SetupRenderTargetDepth(GfxImage *image, unsigned short width, unsigned short height, int imageFlags,
                                  DXGI_FORMAT imageFormat, const char *name)
{
	Image_SetupAndLoad(image, width, height, 1,
	                   imageFlags | IMG_FLAG_TYPELESS | IMG_FLAG_DEPTH | IMG_FLAG_RENDERTARGET | IMG_FLAG_NOMIPMAPS | 1,
	                   imageFormat, name);
}

// Store 14062BA00 (gfx_d3d/r_image.cpp:1372)
void Image_SetupRenderTargetTypeless(GfxImage *image, unsigned short width, unsigned short height, int imageFlags,
                                     DXGI_FORMAT imageFormat, const char *name)
{
	Image_SetupAndLoad(image, width, height, 1,
	                   imageFlags | IMG_FLAG_TYPELESS | IMG_FLAG_RENDERTARGET | IMG_FLAG_NOMIPMAPS | 1, imageFormat,
	                   name);
}

// Store 14062BA40 (gfx_d3d/r_image.cpp:1421)
void Image_SetupRenderTargetWithMips(GfxImage *image, unsigned short width, unsigned short height,
                                     DXGI_FORMAT imageFormat, const char *name)
{
	Image_SetupAndLoad(image, width, height, 1, IMG_FLAG_RENDERTARGET | 1, imageFormat, name);
}

// Store 14062BA80 (gfx_d3d/r_image.cpp, Black Ops' Load_Texture:930). In the Store build the load def is the
// texture data itself: every face's mip levels one after the other.
void Load_Texture(GfxImageLoadDef **remoteLoadDef, GfxImage *image)
{
	D3D11_SUBRESOURCE_DATA initData[4096];

	image->texture.basemap.map = nullptr;
	if (!r_loadForRenderer->current.enabled)
		return;
	DXGI_FORMAT imageFormat = image->format;
	if (image->category == IMG_CATEGORY_WATER)
	{
		int picmip = r_picmip_water->current.integer;
		image->cardMemory.platform[0] = 0;
		image->cardMemory.platform[1] = 0;
		unsigned int width = image->width >> picmip;
		unsigned int height = image->height >> picmip;
		Image_Create2DTexture_PC(image, width < 4 ? 4 : width, height < 4 ? 4 : height, image->levelCount,
		                         (image->flags & 0x20) ? IMG_FLAG_STAGING | IMG_FLAG_CPU_WRITE : IMG_FLAG_GENERATE_MIPS,
		                         imageFormat, nullptr);
		return;
	}
	int faceCount;
	if (image->mapType == MAPTYPE_CUBE)
		faceCount = 6;
	else if (image->mapType == MAPTYPE_ARRAY)
		faceCount = image->numElements;
	else
		faceCount = 1;
	int levelCount = image->levelCount;
	const unsigned char *data = (const unsigned char *)*remoteLoadDef;
	for (int faceIndex = 0; faceIndex < faceCount; faceIndex++)
	{
		int face;
		if (faceCount == 1)
			face = 0;
		else if (image->mapType == MAPTYPE_ARRAY)
			face = faceIndex;
		else
			face = Image_CubemapFace(faceIndex);
		D3D11_SUBRESOURCE_DATA *sub = &initData[face * levelCount];
		for (int mipLevel = 0; mipLevel < levelCount; mipLevel++)
		{
			unsigned int width = image->width >> mipLevel;
			if (width <= 1)
				width = 1;
			unsigned int height = image->height >> mipLevel;
			if (height <= 1)
				height = 1;
			unsigned int depth = image->depth >> mipLevel;
			sub->pSysMem = data;
			sub->SysMemPitch = Image_GetCardMemoryAmountForMipLevel(imageFormat, width, 1, 1);
			sub->SysMemSlicePitch = Image_GetCardMemoryAmountForMipLevel(imageFormat, width, height, 1);
			if (depth <= 1)
				depth = 1;
			data += Image_GetCardMemoryAmountForMipLevel(imageFormat, width, height, depth);
			sub++;
		}
	}
	if (image->mapType == MAPTYPE_2D)
		Image_Create2DTexture_PC(image, image->width, image->height, image->levelCount, 0, imageFormat, initData);
	else if (image->mapType == MAPTYPE_3D)
		Image_Create3DTexture_PC(image, image->width, image->height, image->depth, image->levelCount, 0, imageFormat,
		                         initData);
	else if (image->mapType == MAPTYPE_ARRAY)
		sub_14062AF40(image, image->width, image->height, image->numElements, image->levelCount, 0, imageFormat,
		              initData);
	else
		Image_CreateCubeTexture_PC(image, image->width, image->levelCount, 0, imageFormat, initData);
}

// Store 14062C040 (gfx_d3d/r_image.cpp:2828)
void R_InitDefaultDepthImage()
{
	D3D11_SUBRESOURCE_DATA data;
	unsigned int defaults[16];

	for (int i = 0; i < 16; i++)
		defaults[i] = 0;
	GfxImage *image = Image_AllocProg(IMAGE_PROG_DEFAULT_DEPTH, 4, 1);
	data.pSysMem = defaults;
	data.SysMemPitch = 16;
	data.SysMemSlicePitch = 0;
	Image_Setup(image, 4, 4, 1, 1, IMG_FLAG_TYPELESS | IMG_FLAG_DEPTH | IMG_FLAG_NOMIPMAPS | 1, sub_14064F350(),
	            "default_depth", &data);
	g_defaultDepthImage = image;
}

// Store 14062C3D0 (gfx_d3d/r_image.cpp:715)
DXGI_FORMAT R_MakeSRGBFormat(DXGI_FORMAT format)
{
	switch (format)
	{
	case DXGI_FORMAT_R8G8B8A8_TYPELESS:
	case DXGI_FORMAT_R8G8B8A8_UNORM:
	case DXGI_FORMAT_R8G8B8A8_UINT:
	case DXGI_FORMAT_R8G8B8A8_SNORM:
	case DXGI_FORMAT_R8G8B8A8_SINT:
		return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
	case DXGI_FORMAT_BC1_TYPELESS:
	case DXGI_FORMAT_BC1_UNORM:
		return DXGI_FORMAT_BC1_UNORM_SRGB;
	case DXGI_FORMAT_BC2_TYPELESS:
	case DXGI_FORMAT_BC2_UNORM:
		return DXGI_FORMAT_BC2_UNORM_SRGB;
	case DXGI_FORMAT_BC3_TYPELESS:
	case DXGI_FORMAT_BC3_UNORM:
		return DXGI_FORMAT_BC3_UNORM_SRGB;
	default:
		return format;
	}
}

// Store 14062C460 (name unknown): the typeless format of a format's family
DXGI_FORMAT sub_14062C460(DXGI_FORMAT format)
{
	switch (format)
	{
	case DXGI_FORMAT_R32G32_FLOAT:
		return DXGI_FORMAT_R32G32_TYPELESS;
	case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
	case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
		return DXGI_FORMAT_R32G8X24_TYPELESS;
	case DXGI_FORMAT_R8G8B8A8_UNORM:
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
	case DXGI_FORMAT_R8G8B8A8_UINT:
	case DXGI_FORMAT_R8G8B8A8_SNORM:
	case DXGI_FORMAT_R8G8B8A8_SINT:
		return DXGI_FORMAT_R8G8B8A8_TYPELESS;
	case DXGI_FORMAT_D32_FLOAT:
	case DXGI_FORMAT_R32_FLOAT:
		return DXGI_FORMAT_R32_TYPELESS;
	case DXGI_FORMAT_R16_FLOAT:
	case DXGI_FORMAT_D16_UNORM:
		return DXGI_FORMAT_R16_TYPELESS;
	case DXGI_FORMAT_BC1_UNORM:
	case DXGI_FORMAT_BC1_UNORM_SRGB:
		return DXGI_FORMAT_BC1_TYPELESS;
	case DXGI_FORMAT_BC2_UNORM:
	case DXGI_FORMAT_BC2_UNORM_SRGB:
		return DXGI_FORMAT_BC2_TYPELESS;
	case DXGI_FORMAT_BC3_UNORM:
	case DXGI_FORMAT_BC3_UNORM_SRGB:
		return DXGI_FORMAT_BC3_TYPELESS;
	default:
		return format;
	}
}

// Store 14062DA40 (name unknown): makes stream level `picmip` the image's current size
void sub_14062DA40(GfxImage *image, unsigned int picmip)
{
	image->levelCount = image->streamLevels[picmip].cardMemoryAndLevelCount >> 26;
	image->width = image->streamLevels[picmip].width;
	image->height = image->streamLevels[picmip].height;
	image->cardMemory.platform[0] = image->streamLevels[picmip].cardMemoryAndLevelCount & 0x3ffffff;
}

static_assert(sizeof(GfxImage) == 0x68, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, format) == 0x18, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, mapType) == 0x1c, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, semantic) == 0x1d, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, category) == 0x1e, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, flags) == 0x1f, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, cardMemory) == 0x24, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, width) == 0x2c, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, numElements) == 0x32, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, levelCount) == 0x34, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, streamLevels) == 0x40, "GfxImage (Store)");
static_assert(__builtin_offsetof(GfxImage, name) == 0x60, "GfxImage (Store)");
static_assert(sizeof(D3D11_TEXTURE1D_DESC) == 0x20, "D3D11_TEXTURE1D_DESC");
static_assert(sizeof(D3D11_TEXTURE2D_DESC) == 0x2c, "D3D11_TEXTURE2D_DESC");
static_assert(__builtin_offsetof(D3D11_TEXTURE2D_DESC, Usage) == 0x1c, "D3D11_TEXTURE2D_DESC");
static_assert(sizeof(D3D11_TEXTURE3D_DESC) == 0x24, "D3D11_TEXTURE3D_DESC");
static_assert(sizeof(D3D11_SHADER_RESOURCE_VIEW_DESC) == 0x18, "D3D11_SHADER_RESOURCE_VIEW_DESC");
static_assert(sizeof(D3D11_RENDER_TARGET_VIEW_DESC) == 0x14, "D3D11_RENDER_TARGET_VIEW_DESC");
static_assert(sizeof(D3D11_DEPTH_STENCIL_VIEW_DESC) == 0x18, "D3D11_DEPTH_STENCIL_VIEW_DESC");
static_assert(sizeof(D3D11_SUBRESOURCE_DATA) == 0x10, "D3D11_SUBRESOURCE_DATA");

IW6_STATIC int unk_14A2E2968 IW6_AT("", "unk_14A2E2968");  // picmip of colour maps (Black Ops' imageGlobals.picmip)
IW6_STATIC int unk_14A2E296C IW6_AT("", "unk_14A2E296C");  // picmip of normal maps (imageGlobals.picmipBump)
IW6_STATIC int unk_14A2E2970 IW6_AT("", "unk_14A2E2970");  // picmip of specular maps (imageGlobals.picmipSpec)

// Store 14062B3C0 (Black Ops' Image_GetPicmip, by semantic): the picmip a texture of this kind gets, 0-3; the
// second platform byte is 2. Kinds the picmip settings don't cover get 0, 0.
void Image_GetPicmip(unsigned char semantic, Picmip *picmip)
{
	int value;

	switch (semantic)
	{
	case TS_COLOR_MAP:
	case TS_DETAIL_MAP:
	case TS_OCEANFLOW_DISPLACEMENT_MAP:
	case TS_WATER_MAP:
	case TS_OCEAN_DISPLACEMENT_MAP:
	case TS_PARALLAX_MAP:
		value = unk_14A2E2968;
		break;
	case TS_NORMAL_MAP:
	case TS_DISPLACEMENT_MAP:
		value = unk_14A2E296C;
		break;
	case TS_SPECULAR_MAP:
		value = unk_14A2E2970;
		break;
	default:
		picmip->platform[0] = 0;
		picmip->platform[1] = 0;
		return;
	}
	picmip->platform[1] = 2;
	if (value < 0)
		picmip->platform[0] = 0;
	else
		picmip->platform[0] = value > 3 ? 3 : (unsigned char)value;
}

// Store 14062D6A0 (name unknown): the number of stream levels the image has (the first with width 0 ends them)
unsigned int sub_14062D6A0(const GfxImage *image)
{
	unsigned int count = 0;
	do
	{
		if (!image->streamLevels[count].width)
			return count;
		count++;
	} while (count < 4);
	return count;
}

// ==== BEGIN images ====
// The "imagelist" command (registered by 1406050D0). The Store build keeps the list's gathering, sort and the
// texture descriptions it reads, but its prints are compiled out, so nothing is shown.
#define IMAGE_PROG_COUNT 0x19E
#define IMAGE_LIST_MAX 0x2000

struct ImageList  // R_GetImageList's list in the other IW engines
{
	unsigned int count;
	GfxImage *image[IMAGE_LIST_MAX];
};

// database/db_registry.cpp (Store 14036BED0, called through the thunk 140534BB0)
void DB_EnumXAssets_FastFile(XAssetType type, void (*func)(XAssetHeader header, void *data), const void *inData,
                             bool includeOverride);
void R_AddImageToList(XAssetHeader header, void *data);  // Store 14062BEB0: list->image[list->count++] = image
bool imagesort(GfxImage *image1, GfxImage *image2);      // Store 14062C5E0: cardMemory.platform[0] ascending
// Store 14062A800: std::_Sort<GfxImage **, int, bool (*)(GfxImage *, GfxImage *)>, what std::sort(first, last,
// imagesort) calls with the element count as its ideal
void sub_14062A800(GfxImage **first, GfxImage **last, int ideal, bool (*pred)(GfxImage *, GfxImage *));

// Store 14062BED0 (the "imagelist" command): the loaded images, with the code images when its argument is "all",
// sorted; then each 2D, cube or 3D texture's description is read (and dropped with the prints)
void R_ImageList_f()
{
	ImageList imageList;
	D3D11_TEXTURE2D_DESC desc2D;
	D3D11_TEXTURE3D_DESC desc3D;
	unsigned int imageIndex;
	GfxImage *image;

	if (Cmd_Argc() == 2 && !I_stricmp(Cmd_Argv(1), "all"))
	{
		imageList.count = 0;
		DB_EnumXAssets_FastFile(ASSET_TYPE_IMAGE, R_AddImageToList, &imageList, true);
		for (imageIndex = 0; imageIndex < IMAGE_PROG_COUNT; ++imageIndex)
		{
			if (imageList.count >= IMAGE_LIST_MAX)
				break;
			if (g_imageProgs[imageIndex].mapType)
				imageList.image[imageList.count++] = &g_imageProgs[imageIndex];
		}
	}
	else
	{
		imageList.count = 0;
		DB_EnumXAssets_FastFile(ASSET_TYPE_IMAGE, R_AddImageToList, &imageList, true);
	}
	sub_14062A800(imageList.image, &imageList.image[imageList.count], imageList.count, imagesort);
	for (imageIndex = 0; imageIndex < imageList.count; ++imageIndex)
	{
		image = imageList.image[imageIndex];
		if (!image->texture.basemap.resource)
			continue;
		switch (image->mapType)
		{
		case MAPTYPE_2D:
		case MAPTYPE_CUBE:
			ComCall<void>(image->texture.basemap.map, TEX2D_GetDesc, &desc2D);
			break;
		case MAPTYPE_3D:
			ComCall<void>(image->texture.basemap.volmap, TEX3D_GetDesc, &desc3D);
			break;
		}
	}
}
// ==== END images ====

// ==== BEGIN images ====
// The image streaming update (Store build only; names unknown). The streaming code queues copies of pixel data,
// and per image a request to move to a larger (1) or smaller (2) stream level, flagging the image's pool index in a
// bit set; this runs the copies and the flagged requests on the render thread.
extern "C" void Com_Memcpy(void *dest, const void *src, const unsigned int count);  // universal/com_shared.cpp

#define STREAM_IMAGE_COUNT 0x18A0
#define STREAM_REQUEST_LOAD 1    // up to the requested level, keeping the smaller levels' mips already on the card
#define STREAM_REQUEST_DROP 2    // down to the level below the given one

struct GfxStreamCopy  // 0x18
{
	void *dest;
	const void *src;
	unsigned long long size;
};

struct GfxStreamRequest  // 0xC
{
	int type;
	unsigned int imageIndex;
	unsigned int level;
};

extern GfxStreamCopy unk_14A344280[0x100];                       // the queued copies
extern unsigned int unk_14A345A80[STREAM_IMAGE_COUNT / 32];      // images with a request, most significant bit first
extern GfxStreamRequest unk_14A345D94[];                         // the requests
extern int unk_14A346994;                                        // their count
extern unsigned int unk_14A3469A0;                               // name unknown; cleared with the copy count
extern unsigned int unk_14A3469A4;                               // the queued copies' count
extern int unk_14A3469B0;                                        // pixel memory was freed since the last fence
extern int unk_14A346A00;                                        // set while unk_14A346A08 is in flight
extern ID3D11Query *unk_14A346A08;
GfxImage *sub_14036CC40(unsigned int imageIndex);  // the image pool's entry (145A48648 + index * 0x68)
void sub_14062DCD0(GfxImage *image);               // frees the image's streamed pixel data (loadDef), sets 14A3469B0
void sub_140377580();                              // name unknown: the streaming code's next requests

// Store 14062CE00 (name unknown; called from 14062D4BA, 14062DFBB and 140670D6C): under the immediate context lock,
// runs the queued copies, then for each flagged image its request: a load creates the texture at the requested
// level (sub_14062B110), copies the mips the current texture already has into it, uploads the new level's pixels
// (sub_14062B580), releases the old texture and frees the pixel data; a drop creates the texture one level down
// and copies its mips from the current one. Each request found is removed (the last moved into its place). With
// pixel memory freed it ends the next fence query and waits for it (so the memory isn't reused before the GPU is
// done) and marks it in flight for sub_14062DFF0
void sub_14062CE00()
{
	unsigned int copyIndex;
	unsigned int wordIndex;
	unsigned int bits;
	unsigned int bit;
	unsigned int imageIndex;
	GfxImage *image;
	int requestIndex;
	unsigned int level;
	unsigned int levelCount;
	const unsigned char *data;
	GfxTexture texture;
	ID3D11Query *fence;

	R_LockImmediateContextWithPumpOnMain();
	for (copyIndex = 0; copyIndex < unk_14A3469A4; copyIndex++)
		Com_Memcpy(unk_14A344280[copyIndex].dest, unk_14A344280[copyIndex].src,
		           (unsigned int)unk_14A344280[copyIndex].size);
	for (wordIndex = 0; wordIndex < STREAM_IMAGE_COUNT; wordIndex += 32)
	{
		bits = unk_14A345A80[wordIndex / 32];
		unk_14A345A80[wordIndex / 32] = 0;
		while (bits && (bit = __builtin_clz(bits)) < 32)
		{
			bits &= ~(0x80000000u >> bit);
			imageIndex = wordIndex + bit;
			image = sub_14036CC40(imageIndex);
			for (requestIndex = 0; requestIndex < unk_14A346994; requestIndex++)
			{
				if (unk_14A345D94[requestIndex].imageIndex == imageIndex)
					break;
			}
			if (requestIndex >= unk_14A346994)
				continue;
			if (unk_14A345D94[requestIndex].type == STREAM_REQUEST_LOAD)
			{
				data = (const unsigned char *)image->loadDef;
				level = unk_14A345D94[requestIndex].level;
				if (image->texture.basemap.resource)
					sub_1401B0060(image);
				sub_14062B110(image, level, &texture);
				if (level && image->texture.basemap.resource)
					sub_14062AB70(&texture, 1, image, 0, image->levelCount - 1);
				sub_14062B580(&texture, image, level, data);
				sub_14062B500(image);
				image->texture = texture;
				sub_14062DCD0(image);
			}
			else if (unk_14A345D94[requestIndex].type == STREAM_REQUEST_DROP)
			{
				level = unk_14A345D94[requestIndex].level - 1;
				levelCount = image->streamLevels[level].cardMemoryAndLevelCount >> 26;
				sub_1401B0060(image);
				sub_14062B110(image, level, &texture);
				sub_14062AB70(&texture, 0, image, 1, levelCount);
				sub_14062B500(image);
				image->texture = texture;
			}
			if (requestIndex == unk_14A346994 - 1)
			{
				unk_14A345D94[requestIndex].type = 0;
				unk_14A345D94[requestIndex].imageIndex = 0;
				unk_14A345D94[requestIndex].level = 0;
			}
			else
			{
				unk_14A345D94[requestIndex] = unk_14A345D94[unk_14A346994 - 1];
				unk_14A345D94[unk_14A346994 - 1].type = 0;
				unk_14A345D94[unk_14A346994 - 1].imageIndex = 0;
				unk_14A345D94[unk_14A346994 - 1].level = 0;
			}
			unk_14A346994--;
		}
	}
	unk_14A3469A0 = 0;
	unk_14A3469A4 = 0;
	sub_140377580();
	if (unk_14A3469B0)
	{
		unk_14A3469B0 = 0;
		unk_14A346A00 = 1;
		R_LockImmediateContextWithPumpOnMain();
		unk_14A346A08 = dx.fencePool[dx.nextFence];
		dx.nextFence = (dx.nextFence + 1) & 31;
		do
		{
			fence = unk_14A346A08;
			ComCall<unsigned int>(fence, ASYNC_GetDataSize);
		} while (ComCall<long>(dx.immediateContext, CTX_GetData, fence, (void *)nullptr, 0u, 0u) == S_FALSE);
		ComCall<void>(dx.immediateContext, CTX_End, unk_14A346A08);
		R_UnlockImmediateContext();
	}
	R_UnlockImmediateContext();
}
// ==== END images ====
