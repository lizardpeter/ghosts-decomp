// The engine's DXGI formats as Vulkan formats (vk_format.h).

#include "vk_format.h"

#define C(vkf, bytes) {VK_FORMAT_##vkf, VK_FORMAT_UNDEFINED, bytes, 1, GFXVK_FORMAT_COLOR, false, GFXVK_SWIZZLE_NONE}
#define T(vkf, bytes) {VK_FORMAT_##vkf, VK_FORMAT_UNDEFINED, bytes, 1, GFXVK_FORMAT_COLOR, true, GFXVK_SWIZZLE_NONE}
#define TD(vkf, depth, bytes) {VK_FORMAT_##vkf, VK_FORMAT_##depth, bytes, 1, GFXVK_FORMAT_COLOR, true, GFXVK_SWIZZLE_NONE}
#define D(vkf, bytes) {VK_FORMAT_##vkf, VK_FORMAT_##vkf, bytes, 1, GFXVK_FORMAT_DEPTH, false, GFXVK_SWIZZLE_NONE}
#define DV(vkf, bytes) {VK_FORMAT_##vkf, VK_FORMAT_##vkf, bytes, 1, GFXVK_FORMAT_DEPTH, true, GFXVK_SWIZZLE_NONE}
#define SV(vkf, bytes) {VK_FORMAT_##vkf, VK_FORMAT_##vkf, bytes, 1, GFXVK_FORMAT_STENCIL, true, GFXVK_SWIZZLE_STENCIL}
#define BC(vkf, bytes) {VK_FORMAT_##vkf, VK_FORMAT_UNDEFINED, bytes, 4, GFXVK_FORMAT_COLOR, false, GFXVK_SWIZZLE_NONE}
#define BT(vkf, bytes) {VK_FORMAT_##vkf, VK_FORMAT_UNDEFINED, bytes, 4, GFXVK_FORMAT_COLOR, true, GFXVK_SWIZZLE_NONE}
#define SW(vkf, bytes, swizzle) {VK_FORMAT_##vkf, VK_FORMAT_UNDEFINED, bytes, 1, GFXVK_FORMAT_COLOR, false, swizzle}
#define NONE {VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, 0, 0, GFXVK_FORMAT_NONE, false, GFXVK_SWIZZLE_NONE}

// Indexed by DXGI_FORMAT. A depth-stencil typeless family is a colour format of its size for views that read it as
// colour, with the depth format it becomes when bound as depth-stencil; its depth-aspect and stencil-aspect view
// formats (R24_UNORM_X8_TYPELESS, X24_TYPELESS_G8_UINT, ...) name the image's depth format and an aspect.
static const GfxVkFormatInfo s_formats[GFXVK_DXGI_FORMATS] = {
	NONE,                                            // 0 UNKNOWN
	T(R32G32B32A32_SFLOAT, 16),                      // 1 R32G32B32A32_TYPELESS
	C(R32G32B32A32_SFLOAT, 16),                      // 2 R32G32B32A32_FLOAT
	C(R32G32B32A32_UINT, 16),                        // 3
	C(R32G32B32A32_SINT, 16),                        // 4
	T(R32G32B32_SFLOAT, 12),                         // 5 R32G32B32_TYPELESS
	C(R32G32B32_SFLOAT, 12),                         // 6
	C(R32G32B32_UINT, 12),                           // 7
	C(R32G32B32_SINT, 12),                           // 8
	T(R16G16B16A16_SFLOAT, 8),                       // 9 R16G16B16A16_TYPELESS
	C(R16G16B16A16_SFLOAT, 8),                       // 10
	C(R16G16B16A16_UNORM, 8),                        // 11
	C(R16G16B16A16_UINT, 8),                         // 12
	C(R16G16B16A16_SNORM, 8),                        // 13
	C(R16G16B16A16_SINT, 8),                         // 14
	T(R32G32_SFLOAT, 8),                             // 15 R32G32_TYPELESS
	C(R32G32_SFLOAT, 8),                             // 16
	C(R32G32_UINT, 8),                               // 17
	C(R32G32_SINT, 8),                               // 18
	TD(R32G32_SFLOAT, D32_SFLOAT_S8_UINT, 8),        // 19 R32G8X24_TYPELESS
	D(D32_SFLOAT_S8_UINT, 8),                        // 20 D32_FLOAT_S8X24_UINT
	DV(D32_SFLOAT_S8_UINT, 8),                       // 21 R32_FLOAT_X8X24_TYPELESS: the depth aspect
	SV(D32_SFLOAT_S8_UINT, 8),                       // 22 X32_TYPELESS_G8X24_UINT: the stencil aspect
	T(A2B10G10R10_UNORM_PACK32, 4),                  // 23 R10G10B10A2_TYPELESS
	C(A2B10G10R10_UNORM_PACK32, 4),                  // 24
	C(A2B10G10R10_UINT_PACK32, 4),                   // 25
	C(B10G11R11_UFLOAT_PACK32, 4),                   // 26 R11G11B10_FLOAT
	T(R8G8B8A8_UNORM, 4),                            // 27 R8G8B8A8_TYPELESS
	C(R8G8B8A8_UNORM, 4),                            // 28
	C(R8G8B8A8_SRGB, 4),                             // 29
	C(R8G8B8A8_UINT, 4),                             // 30
	C(R8G8B8A8_SNORM, 4),                            // 31
	C(R8G8B8A8_SINT, 4),                             // 32
	T(R16G16_SFLOAT, 4),                             // 33 R16G16_TYPELESS
	C(R16G16_SFLOAT, 4),                             // 34
	C(R16G16_UNORM, 4),                              // 35
	C(R16G16_UINT, 4),                               // 36
	C(R16G16_SNORM, 4),                              // 37
	C(R16G16_SINT, 4),                               // 38
	TD(R32_SFLOAT, D32_SFLOAT, 4),                   // 39 R32_TYPELESS
	D(D32_SFLOAT, 4),                                // 40 D32_FLOAT
	C(R32_SFLOAT, 4),                                // 41
	C(R32_UINT, 4),                                  // 42
	C(R32_SINT, 4),                                  // 43
	TD(R32_UINT, D24_UNORM_S8_UINT, 4),              // 44 R24G8_TYPELESS
	D(D24_UNORM_S8_UINT, 4),                         // 45 D24_UNORM_S8_UINT
	DV(D24_UNORM_S8_UINT, 4),                        // 46 R24_UNORM_X8_TYPELESS: the depth aspect
	SV(D24_UNORM_S8_UINT, 4),                        // 47 X24_TYPELESS_G8_UINT: the stencil aspect
	T(R8G8_UNORM, 2),                                // 48 R8G8_TYPELESS
	C(R8G8_UNORM, 2),                                // 49
	C(R8G8_UINT, 2),                                 // 50
	C(R8G8_SNORM, 2),                                // 51
	C(R8G8_SINT, 2),                                 // 52
	TD(R16_SFLOAT, D16_UNORM, 2),                    // 53 R16_TYPELESS
	C(R16_SFLOAT, 2),                                // 54
	D(D16_UNORM, 2),                                 // 55 D16_UNORM
	C(R16_UNORM, 2),                                 // 56
	C(R16_UINT, 2),                                  // 57
	C(R16_SNORM, 2),                                 // 58
	C(R16_SINT, 2),                                  // 59
	T(R8_UNORM, 1),                                  // 60 R8_TYPELESS
	C(R8_UNORM, 1),                                  // 61
	C(R8_UINT, 1),                                   // 62
	C(R8_SNORM, 1),                                  // 63
	C(R8_SINT, 1),                                   // 64
	SW(R8_UNORM, 1, GFXVK_SWIZZLE_ALPHA),            // 65 A8_UNORM
	NONE,                                            // 66 R1_UNORM
	C(E5B9G9R9_UFLOAT_PACK32, 4),                    // 67 R9G9B9E5_SHAREDEXP
	NONE,                                            // 68 R8G8_B8G8_UNORM
	NONE,                                            // 69 G8R8_G8B8_UNORM
	BT(BC1_RGBA_UNORM_BLOCK, 8),                     // 70 BC1_TYPELESS
	BC(BC1_RGBA_UNORM_BLOCK, 8),                     // 71
	BC(BC1_RGBA_SRGB_BLOCK, 8),                      // 72
	BT(BC2_UNORM_BLOCK, 16),                         // 73 BC2_TYPELESS
	BC(BC2_UNORM_BLOCK, 16),                         // 74
	BC(BC2_SRGB_BLOCK, 16),                          // 75
	BT(BC3_UNORM_BLOCK, 16),                         // 76 BC3_TYPELESS
	BC(BC3_UNORM_BLOCK, 16),                         // 77
	BC(BC3_SRGB_BLOCK, 16),                          // 78
	BT(BC4_UNORM_BLOCK, 8),                          // 79 BC4_TYPELESS
	BC(BC4_UNORM_BLOCK, 8),                          // 80
	BC(BC4_SNORM_BLOCK, 8),                          // 81
	BT(BC5_UNORM_BLOCK, 16),                         // 82 BC5_TYPELESS
	BC(BC5_UNORM_BLOCK, 16),                         // 83
	BC(BC5_SNORM_BLOCK, 16),                         // 84
	C(R5G6B5_UNORM_PACK16, 2),                       // 85 B5G6R5_UNORM (blue in the low bits, as Vulkan's)
	C(A1R5G5B5_UNORM_PACK16, 2),                     // 86 B5G5R5A1_UNORM
	C(B8G8R8A8_UNORM, 4),                            // 87
	SW(B8G8R8A8_UNORM, 4, GFXVK_SWIZZLE_ALPHA_ONE),  // 88 B8G8R8X8_UNORM
	NONE,                                            // 89 R10G10B10_XR_BIAS_A2_UNORM
	T(B8G8R8A8_UNORM, 4),                            // 90 B8G8R8A8_TYPELESS
	C(B8G8R8A8_SRGB, 4),                             // 91
	{VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_UNDEFINED, 4, 1, GFXVK_FORMAT_COLOR, true, GFXVK_SWIZZLE_ALPHA_ONE},  // 92
	SW(B8G8R8A8_SRGB, 4, GFXVK_SWIZZLE_ALPHA_ONE),   // 93 B8G8R8X8_UNORM_SRGB
	BT(BC6H_UFLOAT_BLOCK, 16),                       // 94 BC6H_TYPELESS
	BC(BC6H_UFLOAT_BLOCK, 16),                       // 95
	BC(BC6H_SFLOAT_BLOCK, 16),                       // 96
	BT(BC7_UNORM_BLOCK, 16),                         // 97 BC7_TYPELESS
	BC(BC7_UNORM_BLOCK, 16),                         // 98
	BC(BC7_SRGB_BLOCK, 16),                          // 99
	NONE, NONE, NONE, NONE, NONE, NONE, NONE, NONE,  // 100-107: video formats
	NONE, NONE, NONE, NONE, NONE, NONE, NONE,        // 108-114
	C(A4R4G4B4_UNORM_PACK16, 2),                     // 115 B4G4R4A4_UNORM
};

static const GfxVkFormatInfo s_none = NONE;

const GfxVkFormatInfo *GfxVkFormat_Info(u32 dxgiFormat)
{
	return dxgiFormat < GFXVK_DXGI_FORMATS ? &s_formats[dxgiFormat] : &s_none;
}

VkFormat GfxVkFormat_Image(u32 dxgiFormat, bool depthStencil)
{
	const GfxVkFormatInfo *info = GfxVkFormat_Info(dxgiFormat);
	if (depthStencil && info->depthFormat != VK_FORMAT_UNDEFINED)
		return GfxVkFormat_SupportedDepth(info->depthFormat);
	if (info->kind == GFXVK_FORMAT_DEPTH || info->kind == GFXVK_FORMAT_STENCIL)
		return GfxVkFormat_SupportedDepth(info->format);
	return info->format;
}

u32 GfxVkFormat_RowPitch(u32 dxgiFormat, u32 width)
{
	const GfxVkFormatInfo *info = GfxVkFormat_Info(dxgiFormat);
	if (!info->blockSize)
		return 0;
	return (width + info->blockSize - 1) / info->blockSize * info->blockBytes;
}

u32 GfxVkFormat_Rows(u32 dxgiFormat, u32 height)
{
	const GfxVkFormatInfo *info = GfxVkFormat_Info(dxgiFormat);
	if (!info->blockSize)
		return 0;
	return (height + info->blockSize - 1) / info->blockSize;
}

VkComponentMapping GfxVkFormat_Swizzle(u32 dxgiFormat)
{
	VkComponentMapping mapping = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
		VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
	switch (GfxVkFormat_Info(dxgiFormat)->swizzle)
	{
	case GFXVK_SWIZZLE_ALPHA:
		mapping.r = mapping.g = mapping.b = VK_COMPONENT_SWIZZLE_ZERO;
		mapping.a = VK_COMPONENT_SWIZZLE_R;
		break;
	case GFXVK_SWIZZLE_ALPHA_ONE:
		mapping.a = VK_COMPONENT_SWIZZLE_ONE;
		break;
	case GFXVK_SWIZZLE_STENCIL:
		mapping.r = mapping.b = VK_COMPONENT_SWIZZLE_ZERO;
		mapping.g = VK_COMPONENT_SWIZZLE_R;
		mapping.a = VK_COMPONENT_SWIZZLE_ONE;
		break;
	default:
		break;
	}
	return mapping;
}

static bool CanDepthAttach(VkFormat format)
{
	if (!gfxVk.gpu)
		return true;  // no device yet: nothing to ask (format tables only)
	VkFormatProperties properties;
	vk.GetPhysicalDeviceFormatProperties(gfxVk.gpu, format, &properties);
	return (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
}

VkFormat GfxVkFormat_SupportedDepth(VkFormat format)
{
	if (format == VK_FORMAT_D24_UNORM_S8_UINT && !CanDepthAttach(format))
		return VK_FORMAT_D32_SFLOAT_S8_UINT;
	return format;
}
