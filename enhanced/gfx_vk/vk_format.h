// gfx_vk/vk_format.h: the engine's resource formats (DXGI_FORMAT numbers, which its assets and descriptions carry)
// as Vulkan formats.
//
// The engine names formats by their DXGI numbers in image headers, render target descriptions and vertex
// declarations; the renderer keeps those numbers in its descriptions and turns them into Vulkan formats here. A
// typeless DXGI format gives the image a concrete format of the same layout, and the image is created
// mutable-format so its views can reinterpret it, as Direct3D's typed views of a typeless resource do. Depth formats
// go to the depth image formats; their typeless families (R24G8, R32G8X24, R32, R16) are depth images when the
// description binds them as depth-stencil, and their shader views read the depth or stencil aspect.
#pragma once

#include "vk_device.h"

enum GfxVkFormatKind : u8
{
	GFXVK_FORMAT_NONE,     // not a format the renderer takes
	GFXVK_FORMAT_COLOR,
	GFXVK_FORMAT_DEPTH,    // a depth (and stencil) format, or a view of one's depth aspect
	GFXVK_FORMAT_STENCIL,  // a view of a depth-stencil image's stencil aspect
};

struct GfxVkFormatInfo
{
	VkFormat format;       // as an image or view format
	VkFormat depthFormat;  // a typeless format bound as depth-stencil: the depth format it becomes
	u8 blockBytes;         // bytes per texel, or per 4x4 block for a block-compressed format
	u8 blockSize;          // 1, or 4 for a block-compressed format
	GfxVkFormatKind kind;
	bool typeless;         // a family, not a concrete format: the image is created mutable-format
	u8 swizzle;            // GFXVK_SWIZZLE_*: what a view of it must remap
};

enum
{
	GFXVK_SWIZZLE_NONE,
	GFXVK_SWIZZLE_ALPHA,      // A8_UNORM is stored as R8: views read (0, 0, 0, r)
	GFXVK_SWIZZLE_ALPHA_ONE,  // the X8 formats: views read alpha as 1
	GFXVK_SWIZZLE_STENCIL,    // X24_TYPELESS_G8_UINT, X32_TYPELESS_G8X24_UINT: views read the stencil in green, where
	                          // Vulkan's stencil aspect has it in red
};

// The component mapping a view of a format needs.
VkComponentMapping GfxVkFormat_Swizzle(u32 dxgiFormat);

enum
{
	GFXVK_DXGI_FORMATS = 116,  // DXGI_FORMAT_B4G4R4A4_UNORM + 1
};

// The format's entry; an unknown number gives the empty entry (kind GFXVK_FORMAT_NONE).
const GfxVkFormatInfo *GfxVkFormat_Info(u32 dxgiFormat);
// The Vulkan format of an image made in a DXGI format, bound as depth-stencil or not; VK_FORMAT_UNDEFINED for none.
VkFormat GfxVkFormat_Image(u32 dxgiFormat, bool depthStencil);
// The bytes of one row of blocks (a row of texels for an uncompressed format) of a mip `width` texels wide, and
// the number of such rows in a mip `height` texels high.
u32 GfxVkFormat_RowPitch(u32 dxgiFormat, u32 width);
u32 GfxVkFormat_Rows(u32 dxgiFormat, u32 height);
// A depth format the device can use as a depth-stencil attachment: `format` itself, or the nearest that is
// (D24_UNORM_S8_UINT is optional in Vulkan: AMD's drivers lack it; D32_SFLOAT_S8_UINT takes its place).
VkFormat GfxVkFormat_SupportedDepth(VkFormat format);
