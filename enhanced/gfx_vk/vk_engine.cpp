// The engine's Direct3D pointers and descriptions for the renderer (vk_engine.h). Vulkan build only.
#if defined(IW6_VULKAN)
#include <string.h>

#include "vk_engine.h"
#include "vk_platform.h"

#define E_INVALIDARG_VK ((HRESULT)0x80070057)
#define DXGI_ERROR_INVALID_CALL_VK ((HRESULT)0x887A0001)
#define E_FAIL_VK ((HRESULT)0x80004005)

GfxVkEngineContext gfxVkImmediateContext = {{gfxVkSingletonTable, nullptr}};
GfxVkSingleton gfxVkEngineDevice = {gfxVkSingletonTable, nullptr};
GfxVkSingleton gfxVkEngineSwapChain = {gfxVkSingletonTable, nullptr};

// A worker's context, when the engine releases it (R_ReleaseForShutdownOrReset): the views it still binds, its
// command list (only recorded ops, nothing the GPU uses) and itself.
static void ReleaseDeferredContext(GfxVkSingleton *singleton)
{
	GfxVkEngineContext *context = reinterpret_cast<GfxVkEngineContext *>(singleton);
	for (int i = 0; i < 8; i++)
		VkRelease(context->boundColor[i]);
	VkRelease(context->boundDepth);
	GfxVkCmdList_Destroy(context->list);
	GfxVkPlatform_Free(context);
}

GfxVkEngineContext *GfxVk_CreateDeferredContext()
{
	GfxVkEngineContext *context = (GfxVkEngineContext *)GfxVkPlatform_Alloc(sizeof(GfxVkEngineContext));
	if (!context)
		return nullptr;
	context->head.table = gfxVkSingletonTable;
	context->head.release = ReleaseDeferredContext;
	context->list = GfxVkCmdList_Create();
	if (!context->list)
	{
		GfxVkPlatform_Free(context);
		return nullptr;
	}
	return context;
}

bool GfxVk_CreateImmediateContext()
{
	gfxVkImmediateContext.head.table = gfxVkSingletonTable;
	gfxVkImmediateContext.immediate = true;
	gfxVkImmediateContext.list = GfxVkCmdList_Create();
	if (!gfxVkImmediateContext.list)
		return false;
	GfxVkFrame_Start();
	return true;
}

// ---- descriptions -------------------------------------------------------------------------------------------------
GfxVkBufferDesc VkBufferDesc(const D3D11_BUFFER_DESC *desc)
{
	GfxVkBufferDesc d = {desc->ByteWidth, (u32)desc->Usage, desc->BindFlags, desc->CPUAccessFlags, desc->MiscFlags,
		desc->StructureByteStride};
	return d;
}

GfxVkTextureDesc VkTextureDesc(const D3D11_TEXTURE1D_DESC *desc)
{
	GfxVkTextureDesc d = {};
	d.dimension = 1;
	d.width = desc->Width;
	d.height = d.depth = 1;
	d.mipLevels = desc->MipLevels;
	d.arraySize = desc->ArraySize;
	d.format = (u32)desc->Format;
	d.samples = 1;
	d.usage = (u32)desc->Usage;
	d.bind = desc->BindFlags;
	d.cpuAccess = desc->CPUAccessFlags;
	d.misc = desc->MiscFlags;
	return d;
}

GfxVkTextureDesc VkTextureDesc(const D3D11_TEXTURE2D_DESC *desc)
{
	GfxVkTextureDesc d = {};
	d.dimension = 2;
	d.width = desc->Width;
	d.height = desc->Height;
	d.depth = 1;
	d.mipLevels = desc->MipLevels;
	d.arraySize = desc->ArraySize;
	d.format = (u32)desc->Format;
	d.samples = desc->SampleDesc.Count ? desc->SampleDesc.Count : 1;
	d.quality = desc->SampleDesc.Quality;
	d.usage = (u32)desc->Usage;
	d.bind = desc->BindFlags;
	d.cpuAccess = desc->CPUAccessFlags;
	d.misc = desc->MiscFlags;
	return d;
}

GfxVkTextureDesc VkTextureDesc(const D3D11_TEXTURE3D_DESC *desc)
{
	GfxVkTextureDesc d = {};
	d.dimension = 3;
	d.width = desc->Width;
	d.height = desc->Height;
	d.depth = desc->Depth;
	d.mipLevels = desc->MipLevels;
	d.arraySize = 1;
	d.format = (u32)desc->Format;
	d.samples = 1;
	d.usage = (u32)desc->Usage;
	d.bind = desc->BindFlags;
	d.cpuAccess = desc->CPUAccessFlags;
	d.misc = desc->MiscFlags;
	return d;
}

// D3D11_SRV_DIMENSION is the renderer's view dimension numbering; the union's words by dimension.
GfxVkViewDesc VkViewDesc(const D3D11_SHADER_RESOURCE_VIEW_DESC *desc)
{
	GfxVkViewDesc d = {};
	d.format = (u32)desc->Format;
	d.dimension = desc->ViewDimension;
	const unsigned int *w = desc->raw;
	switch (desc->ViewDimension)
	{
	case GFXVK_VIEW_BUFFER:
	case GFXVK_VIEW_RAW_BUFFER:
		d.firstElement = w[0];
		d.elementCount = w[1];
		if (desc->ViewDimension == GFXVK_VIEW_RAW_BUFFER && !(w[2] & 1))
			d.dimension = GFXVK_VIEW_BUFFER;
		break;
	case GFXVK_VIEW_1D_ARRAY:
	case GFXVK_VIEW_2D_ARRAY:
		d.firstMip = w[0];
		d.mipCount = w[1];
		d.firstSlice = w[2];
		d.sliceCount = w[3];
		break;
	case GFXVK_VIEW_2DMS:
		d.mipCount = 1;
		d.sliceCount = 1;
		break;
	case GFXVK_VIEW_2DMS_ARRAY:
		d.mipCount = 1;
		d.firstSlice = w[0];
		d.sliceCount = w[1];
		break;
	case GFXVK_VIEW_CUBE_ARRAY:
		d.firstMip = w[0];
		d.mipCount = w[1];
		d.firstSlice = w[2];
		d.sliceCount = w[3];  // cubes: the view multiplies by 6
		break;
	default:  // 1D, 2D, 3D, cube: {MostDetailedMip, MipLevels}
		d.firstMip = w[0];
		d.mipCount = w[1];
		d.sliceCount = 1;
		break;
	}
	return d;
}

// D3D11_RTV_DIMENSION: 1 buffer, 2 1D, 3 1D array, 4 2D, 5 2D array, 6 2DMS, 7 2DMS array, 8 3D (the same numbers)
GfxVkViewDesc VkViewDesc(const D3D11_RENDER_TARGET_VIEW_DESC *desc)
{
	GfxVkViewDesc d = {};
	d.format = (u32)desc->Format;
	d.dimension = desc->ViewDimension;
	d.mipCount = 1;
	d.sliceCount = 1;
	const unsigned int *w = desc->raw;
	switch (desc->ViewDimension)
	{
	case GFXVK_VIEW_1D_ARRAY:
	case GFXVK_VIEW_2D_ARRAY:
		d.firstMip = w[0];
		d.firstSlice = w[1];
		d.sliceCount = w[2];
		break;
	case GFXVK_VIEW_2DMS:
		break;
	case GFXVK_VIEW_2DMS_ARRAY:
		d.firstSlice = w[0];
		d.sliceCount = w[1];
		break;
	default:
		d.firstMip = w[0];
		break;
	}
	return d;
}

// D3D11_DSV_DIMENSION: 1 1D, 2 1D array, 3 2D, 4 2D array, 5 2DMS, 6 2DMS array: one less than the others'
GfxVkViewDesc VkViewDesc(const D3D11_DEPTH_STENCIL_VIEW_DESC *desc)
{
	GfxVkViewDesc d = {};
	d.format = (u32)desc->Format;
	d.dimension = desc->ViewDimension ? desc->ViewDimension + 1 : 0;
	d.flags = desc->Flags;
	d.mipCount = 1;
	d.sliceCount = 1;
	const unsigned int *w = desc->raw;
	switch (d.dimension)
	{
	case GFXVK_VIEW_1D_ARRAY:
	case GFXVK_VIEW_2D_ARRAY:
		d.firstMip = w[0];
		d.firstSlice = w[1];
		d.sliceCount = w[2];
		break;
	case GFXVK_VIEW_2DMS:
		break;
	case GFXVK_VIEW_2DMS_ARRAY:
		d.firstSlice = w[0];
		d.sliceCount = w[1];
		break;
	default:
		d.firstMip = w[0];
		break;
	}
	return d;
}

// D3D11_UAV_DIMENSION: 1 buffer, 2 1D, 3 1D array, 4 2D, 5 2D array, 8 3D
GfxVkViewDesc VkViewDesc(const D3D11_UNORDERED_ACCESS_VIEW_DESC *desc)
{
	GfxVkViewDesc d = {};
	d.format = (u32)desc->Format;
	d.dimension = desc->ViewDimension;
	d.mipCount = 1;
	d.sliceCount = 1;
	if (desc->ViewDimension == GFXVK_VIEW_BUFFER)
	{
		d.firstElement = desc->Buffer.FirstElement;
		d.elementCount = desc->Buffer.NumElements;
		if (desc->Buffer.Flags & 1)
			d.dimension = GFXVK_VIEW_RAW_BUFFER;
	}
	else
	{
		d.firstMip = desc->Buffer.FirstElement;  // MipSlice
	}
	return d;
}

static VkBlendFactor BlendFactor(int blend)
{
	static const VkBlendFactor table[20] = {VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE,
		VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_SRC_ALPHA,
		VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
		VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_SRC_ALPHA_SATURATE,
		VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_CONSTANT_COLOR,
		VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR, VK_BLEND_FACTOR_SRC1_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR,
		VK_BLEND_FACTOR_SRC1_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA};
	return blend >= 0 && blend < 20 ? table[blend] : VK_BLEND_FACTOR_ONE;
}

static VkBlendOp BlendOp(int op)
{
	return op >= 1 && op <= 5 ? (VkBlendOp)(op - 1) : VK_BLEND_OP_ADD;
}

GfxVkBlendState VkBlendState(const D3D11_BLEND_DESC *desc)
{
	GfxVkBlendState state = {};
	state.alphaToCoverage = desc->AlphaToCoverageEnable != 0;
	for (u32 i = 0; i < GFXVK_MAX_COLOR_TARGETS; i++)
	{
		const D3D11_RENDER_TARGET_BLEND_DESC *t = &desc->RenderTarget[desc->IndependentBlendEnable ? i : 0];
		VkPipelineColorBlendAttachmentState *s = &state.targets[i];
		s->blendEnable = t->BlendEnable ? VK_TRUE : VK_FALSE;
		s->srcColorBlendFactor = BlendFactor(t->SrcBlend);
		s->dstColorBlendFactor = BlendFactor(t->DestBlend);
		s->colorBlendOp = BlendOp(t->BlendOp);
		s->srcAlphaBlendFactor = BlendFactor(t->SrcBlendAlpha);
		s->dstAlphaBlendFactor = BlendFactor(t->DestBlendAlpha);
		s->alphaBlendOp = BlendOp(t->BlendOpAlpha);
		s->colorWriteMask = t->RenderTargetWriteMask & 0xF;  // D3D11's bits are Vulkan's: R 1, G 2, B 4, A 8
	}
	return state;
}

static VkCompareOp CompareOp(int func)
{
	return func >= 1 && func <= 8 ? (VkCompareOp)(func - 1) : VK_COMPARE_OP_ALWAYS;
}

static VkStencilOpState StencilFace(const D3D11_DEPTH_STENCILOP_DESC *face, u8 readMask, u8 writeMask)
{
	VkStencilOpState s = {};
	s.failOp = face->StencilFailOp >= 1 ? (VkStencilOp)(face->StencilFailOp - 1) : VK_STENCIL_OP_KEEP;
	s.passOp = face->StencilPassOp >= 1 ? (VkStencilOp)(face->StencilPassOp - 1) : VK_STENCIL_OP_KEEP;
	s.depthFailOp = face->StencilDepthFailOp >= 1 ? (VkStencilOp)(face->StencilDepthFailOp - 1) : VK_STENCIL_OP_KEEP;
	s.compareOp = CompareOp(face->StencilFunc);
	s.compareMask = readMask;
	s.writeMask = writeMask;
	return s;
}

GfxVkDepthStencilState VkDepthStencilState(const D3D11_DEPTH_STENCIL_DESC *desc)
{
	GfxVkDepthStencilState state = {};
	state.depthTest = desc->DepthEnable != 0;
	state.depthWrite = desc->DepthEnable && desc->DepthWriteMask;
	state.depthCompare = desc->DepthEnable ? CompareOp(desc->DepthFunc) : VK_COMPARE_OP_ALWAYS;
	state.stencilTest = desc->StencilEnable != 0;
	state.front = StencilFace(&desc->FrontFace, desc->StencilReadMask, desc->StencilWriteMask);
	state.back = StencilFace(&desc->BackFace, desc->StencilReadMask, desc->StencilWriteMask);
	return state;
}

GfxVkRasterizerState VkRasterizerState(const D3D11_RASTERIZER_DESC *desc)
{
	GfxVkRasterizerState state = {};
	state.polygonMode = desc->FillMode == 2 ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
	state.cullMode = desc->CullMode == 2 ? VK_CULL_MODE_FRONT_BIT : desc->CullMode == 3 ? VK_CULL_MODE_BACK_BIT
		: VK_CULL_MODE_NONE;
	state.frontCounterClockwise = desc->FrontCounterClockwise != 0;
	state.depthClip = desc->DepthClipEnable != 0;
	state.depthBias = (float)desc->DepthBias;
	state.depthBiasClamp = desc->DepthBiasClamp;
	state.slopeScaledDepthBias = desc->SlopeScaledDepthBias;
	state.scissorTest = desc->ScissorEnable != 0;
	return state;
}

static VkSamplerAddressMode AddressMode(int mode)
{
	switch (mode)
	{
	case 2:
		return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
	case 3:
		return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	case 4:
		return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
	case 5:
		return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
	default:
		return VK_SAMPLER_ADDRESS_MODE_REPEAT;
	}
}

// D3D11_FILTER: bit 0 linear mips, bit 2 linear magnification, bit 4 linear minification, 0x55 anisotropic, bit 7
// comparison (bits 7-8 also select minimum / maximum reduction, which the game doesn't use).
VkSamplerCreateInfo VkSamplerInfo(const D3D11_SAMPLER_DESC *desc)
{
	VkSamplerCreateInfo info = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	const int filter = desc->Filter;
	const bool anisotropic = (filter & 0x55) == 0x55 && (filter & 0x40);
	info.magFilter = (filter & 0x4) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
	info.minFilter = (filter & 0x10) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
	info.mipmapMode = (filter & 0x1) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
	if (anisotropic)
	{
		info.magFilter = info.minFilter = VK_FILTER_LINEAR;
		info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		info.anisotropyEnable = gfxVk.enabled.samplerAnisotropy ? VK_TRUE : VK_FALSE;
		const float most = gfxVk.properties.limits.maxSamplerAnisotropy;
		info.maxAnisotropy = (float)desc->MaxAnisotropy > most ? most : (float)desc->MaxAnisotropy;
		if (info.maxAnisotropy < 1)
			info.maxAnisotropy = 1;
	}
	info.addressModeU = AddressMode(desc->AddressU);
	info.addressModeV = AddressMode(desc->AddressV);
	info.addressModeW = AddressMode(desc->AddressW);
	info.mipLodBias = desc->MipLODBias;
	info.compareEnable = (filter & 0x80) ? VK_TRUE : VK_FALSE;
	info.compareOp = CompareOp(desc->ComparisonFunc);
	info.minLod = desc->MinLOD;
	info.maxLod = desc->MaxLOD;
	const float *b = desc->BorderColor;
	info.borderColor = b[3] == 0 ? VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK
		: (b[0] + b[1] + b[2] > 1.5f ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK);
	return info;
}

// ---- creation -----------------------------------------------------------------------------------------------------
template <class T> static HRESULT Store(T *object, void **out)
{
	if (out)
		*out = object;
	else
		GfxVkObject_Release(object);  // asked only whether it could be made
	return object ? 0 : E_INVALIDARG_VK;
}

HRESULT VkCreateBuffer(const D3D11_BUFFER_DESC *desc, const D3D11_SUBRESOURCE_DATA *data, ID3D11Buffer **buffer)
{
	const GfxVkBufferDesc d = VkBufferDesc(desc);
	GfxVkBufferObject *object = GfxVkBufferObject_Create(&d, data ? data->pSysMem : nullptr);
	if (!object)
	{
		if (buffer)
			*buffer = nullptr;
		return E_OUTOFMEMORY;
	}
	return Store(object, (void **)buffer);
}

static HRESULT CreateTexture(const GfxVkTextureDesc *desc, const D3D11_SUBRESOURCE_DATA *data, void **texture)
{
	GfxVkSubresourceData *initial = nullptr;
	u32 count = 0;
	if (data)
	{
		count = GfxVkTextureObject_MipCount(desc) * (desc->dimension == 3 ? 1 : (desc->arraySize ? desc->arraySize : 1));
		initial = (GfxVkSubresourceData *)GfxVkPlatform_Alloc(count * sizeof(GfxVkSubresourceData));
		if (!initial)
			return E_OUTOFMEMORY;
		for (u32 i = 0; i < count; i++)
			initial[i] = {data[i].pSysMem, data[i].SysMemPitch, data[i].SysMemSlicePitch};
	}
	GfxVkTextureObject *object = GfxVkTextureObject_Create(desc, initial);
	GfxVkPlatform_Free(initial);
	if (!object)
	{
		if (texture)
			*texture = nullptr;
		return E_OUTOFMEMORY;
	}
	return Store(object, texture);
}

HRESULT VkCreateTexture1D(const D3D11_TEXTURE1D_DESC *desc, const D3D11_SUBRESOURCE_DATA *data, void **texture)
{
	const GfxVkTextureDesc d = VkTextureDesc(desc);
	return CreateTexture(&d, data, texture);
}

HRESULT VkCreateTexture2D(const D3D11_TEXTURE2D_DESC *desc, const D3D11_SUBRESOURCE_DATA *data, void **texture)
{
	const GfxVkTextureDesc d = VkTextureDesc(desc);
	return CreateTexture(&d, data, texture);
}

HRESULT VkCreateTexture3D(const D3D11_TEXTURE3D_DESC *desc, const D3D11_SUBRESOURCE_DATA *data, void **texture)
{
	const GfxVkTextureDesc d = VkTextureDesc(desc);
	return CreateTexture(&d, data, texture);
}

static HRESULT CreateView(GfxVkViewKind kind, void *resource, const GfxVkViewDesc *desc, void **view)
{
	GfxVkObject *object = VkResource(resource);
	GfxVkViewObject *created = nullptr;
	if (object && object->type == GFXVK_OBJECT_TEXTURE)
		created = GfxVkViewObject_CreateForTexture(kind, (GfxVkTextureObject *)object, desc);
	else if (object)
		created = GfxVkViewObject_CreateForBuffer(kind, (GfxVkBufferObject *)object, desc);
	if (!created)
	{
		if (view)
			*view = nullptr;
		return E_INVALIDARG_VK;
	}
	return Store(created, view);
}

HRESULT VkCreateShaderResourceView(void *resource, const D3D11_SHADER_RESOURCE_VIEW_DESC *desc,
	ID3D11ShaderResourceView **view)
{
	GfxVkViewDesc d;
	if (desc)
		d = VkViewDesc(desc);
	return CreateView(GFXVK_VIEW_SHADER_RESOURCE, resource, desc ? &d : nullptr, (void **)view);
}

HRESULT VkCreateRenderTargetView(void *resource, const D3D11_RENDER_TARGET_VIEW_DESC *desc,
	ID3D11RenderTargetView **view)
{
	GfxVkViewDesc d;
	if (desc)
		d = VkViewDesc(desc);
	return CreateView(GFXVK_VIEW_RENDER_TARGET, resource, desc ? &d : nullptr, (void **)view);
}

HRESULT VkCreateDepthStencilView(void *resource, const D3D11_DEPTH_STENCIL_VIEW_DESC *desc,
	ID3D11DepthStencilView **view)
{
	GfxVkViewDesc d;
	if (desc)
		d = VkViewDesc(desc);
	return CreateView(GFXVK_VIEW_DEPTH_STENCIL, resource, desc ? &d : nullptr, (void **)view);
}

HRESULT VkCreateUnorderedAccessView(void *resource, const D3D11_UNORDERED_ACCESS_VIEW_DESC *desc,
	ID3D11UnorderedAccessView **view)
{
	GfxVkViewDesc d;
	if (desc)
		d = VkViewDesc(desc);
	return CreateView(GFXVK_VIEW_UNORDERED_ACCESS, resource, desc ? &d : nullptr, (void **)view);
}

HRESULT VkCreateBlendState(const D3D11_BLEND_DESC *desc, ID3D11BlendState **state)
{
	const GfxVkBlendState s = VkBlendState(desc);
	return Store(GfxVkBlendObject_Create(&s), (void **)state);
}

HRESULT VkCreateDepthStencilState(const D3D11_DEPTH_STENCIL_DESC *desc, ID3D11DepthStencilState **state)
{
	const GfxVkDepthStencilState s = VkDepthStencilState(desc);
	return Store(GfxVkDepthStencilObject_Create(&s), (void **)state);
}

HRESULT VkCreateRasterizerState(const D3D11_RASTERIZER_DESC *desc, ID3D11RasterizerState **state)
{
	const GfxVkRasterizerState s = VkRasterizerState(desc);
	return Store(GfxVkRasterizerObject_Create(&s), (void **)state);
}

HRESULT VkCreateSamplerState(const D3D11_SAMPLER_DESC *desc, ID3D11SamplerState **state)
{
	const VkSamplerCreateInfo info = VkSamplerInfo(desc);
	return Store(GfxVkSamplerObject_Create(&info), (void **)state);
}

HRESULT VkCreateShader(GfxVkStage stage, const void *bytecode, unsigned long long size, void **shader)
{
	return Store(GfxVkShaderObject_Create(stage, bytecode, (u32)size), shader);
}

HRESULT VkCreateInputLayout(const D3D11_INPUT_ELEMENT_DESC *elements, unsigned int count, const void *bytecode,
	unsigned long long size, ID3D11InputLayout **layout)
{
	GfxVkInputElement list[32];
	if (count > 32)
		count = 32;
	for (unsigned int i = 0; i < count; i++)
	{
		memset(&list[i], 0, sizeof(list[i]));
		const char *name = elements[i].SemanticName ? elements[i].SemanticName : "";
		for (u32 c = 0; c + 1 < sizeof(list[i].semantic) && name[c]; c++)
			list[i].semantic[c] = name[c];
		list[i].semanticIndex = elements[i].SemanticIndex;
		list[i].format = (u32)elements[i].Format;
		list[i].slot = elements[i].InputSlot;
		list[i].offset = elements[i].AlignedByteOffset;
		list[i].perInstance = elements[i].InputSlotClass == 1;
		list[i].stepRate = elements[i].InstanceDataStepRate;
	}
	GfxVkInputLayoutObject *object = GfxVkInputLayoutObject_Create(list, count, bytecode, (u32)size);
	if (!object)
	{
		if (layout)
			*layout = nullptr;
		return E_INVALIDARG_VK;
	}
	return Store(object, (void **)layout);
}

HRESULT VkCreateQuery(const D3D11_QUERY_DESC *desc, ID3D11Query **query)
{
	return Store(GfxVkQueryObject_Create((u32)desc->Query), (void **)query);
}

// ---- context calls ------------------------------------------------------------------------------------------------
HRESULT VkMap(ID3D11DeviceContext *context, void *resource, unsigned int subresource, unsigned int type,
	D3D11_MAPPED_SUBRESOURCE *mapped)
{
	GfxVkObject *object = VkResource(resource);
	memset(mapped, 0, sizeof(*mapped));
	if (!object)
		return E_INVALIDARG_VK;
	if (object->type == GFXVK_OBJECT_BUFFER)
	{
		GfxVkBufferObject *buffer = (GfxVkBufferObject *)object;
		if (type == D3D11_MAP_READ || type == D3D11_MAP_READ_WRITE)
			GfxVkBuffer_WaitReadback(VkImmediateList(), buffer);
		mapped->pData = GfxVkBufferObject_IsRing(buffer) ? GfxVkCmd_MapConstants(VkList(context), buffer)
			: GfxVkBufferObject_Map(buffer, (u32)type);
		mapped->RowPitch = mapped->DepthPitch = buffer->desc.size;
		return mapped->pData ? 0 : E_OUTOFMEMORY;
	}
	GfxVkTextureObject *texture = (GfxVkTextureObject *)object;
	if (type == D3D11_MAP_READ || type == D3D11_MAP_READ_WRITE)
		GfxVkTexture_WaitReadback(VkImmediateList(), texture);
	u32 rowPitch = 0, slicePitch = 0;
	mapped->pData = GfxVkTextureObject_Map(texture, subresource, (u32)type, &rowPitch, &slicePitch);
	mapped->RowPitch = rowPitch;
	mapped->DepthPitch = slicePitch;
	(void)context;
	return mapped->pData ? 0 : E_INVALIDARG_VK;
}

void VkUnmap(ID3D11DeviceContext *context, void *resource, unsigned int subresource)
{
	GfxVkObject *object = VkResource(resource);
	if (!object)
		return;
	if (object->type == GFXVK_OBJECT_BUFFER)
	{
		GfxVkBufferObject *buffer = (GfxVkBufferObject *)object;
		if (GfxVkBufferObject_IsRing(buffer))
		{
			GfxVkCmd_UnmapConstants(VkList(context), buffer);
			return;
		}
		GfxVkBufferObject_Unmap(buffer);
		if (buffer->renamed)
		{
			buffer->renamed = false;
			GfxVkCmd_BufferRenamed(VkList(context), buffer);
		}
		return;
	}
	GfxVkTextureObject *texture = (GfxVkTextureObject *)object;
	GfxVkTextureObject_Unmap(texture, subresource);
	// a dynamic texture's image takes what was written; a staging texture's goes up when it is copied
	if (texture->desc.usage == GFXVK_USAGE_DYNAMIC)
		GfxVkCmd_UploadMapped(VkList(context), texture, subresource);
}

HRESULT VkGetData(ID3D11DeviceContext *context, ID3D11Query *query, void *data, unsigned int size,
	unsigned int flags)
{
	GfxVkQueryObject *q = VkObject<GfxVkQueryObject>(query, GFXVK_OBJECT_QUERY);
	if (!q)
		return E_INVALIDARG_VK;
	// a query never ended, or begun and not yet ended, has no result to wait for: Direct3D answers
	// DXGI_ERROR_INVALID_CALL, which ends the engine's fence loops (RB_SwapBuffers, 14067D210) on the 32 fences'
	// first round, before any was issued
	if (!q->endFrame)
		return DXGI_ERROR_INVALID_CALL_VK;
	u64 result = 0;
	if (!GfxVkQuery_GetData(q, &result))
	{
		if (flags & 1)  // D3D11_ASYNC_GETDATA_DONOTFLUSH
			return S_FALSE;
		GfxVkQuery_Wait(VkList(context), q);
		if (!GfxVkQuery_GetData(q, &result))
			return S_FALSE;
	}
	if (data && size)
	{
		if (q->kind == GFXVK_QUERY_EVENT)
			*(int *)data = 1;
		else if (q->kind == GFXVK_QUERY_OCCLUSION_PREDICATE)
			*(int *)data = result != 0;
		else
			memcpy(data, &result, size < sizeof(result) ? size : sizeof(result));
	}
	return 0;
}

void VkSetShaderResources(ID3D11DeviceContext *context, GfxVkStage stage, unsigned int first, unsigned int count,
	ID3D11ShaderResourceView *const *views)
{
	GfxVkCmdList *list = VkList(context);
	for (unsigned int i = 0; i < count; i++)
		GfxVkCmd_SetShaderResource(list, stage, first + i, views ? VkViewOf(views[i]) : nullptr);
}

void VkSetSamplers(ID3D11DeviceContext *context, GfxVkStage stage, unsigned int first, unsigned int count,
	ID3D11SamplerState *const *samplers)
{
	GfxVkCmdList *list = VkList(context);
	for (unsigned int i = 0; i < count; i++)
		GfxVkCmd_SetSampler(list, stage, first + i,
			samplers ? VkObject<GfxVkSamplerObject>(samplers[i], GFXVK_OBJECT_SAMPLER) : nullptr);
}

void VkSetConstantBuffers(ID3D11DeviceContext *context, GfxVkStage stage, unsigned int first, unsigned int count,
	ID3D11Buffer *const *buffers)
{
	GfxVkCmdList *list = VkList(context);
	for (unsigned int i = 0; i < count; i++)
		GfxVkCmd_SetConstantBuffer(list, stage, first + i, buffers ? VkBufferOf(buffers[i]) : nullptr);
}

void VkSetVertexBuffers(ID3D11DeviceContext *context, unsigned int first, unsigned int count,
	ID3D11Buffer *const *buffers, const unsigned int *strides, const unsigned int *offsets)
{
	GfxVkCmdList *list = VkList(context);
	for (unsigned int i = 0; i < count; i++)
		GfxVkCmd_SetVertexBuffer(list, first + i, buffers ? VkBufferOf(buffers[i]) : nullptr, strides ? strides[i] : 0,
			offsets ? offsets[i] : 0);
}

void VkSetViewports(ID3D11DeviceContext *context, unsigned int count, const D3D11_VIEWPORT *viewports)
{
	if (count && viewports)
		GfxVkCmd_SetViewport(VkList(context), viewports[0].TopLeftX, viewports[0].TopLeftY, viewports[0].Width,
			viewports[0].Height, viewports[0].MinDepth, viewports[0].MaxDepth);
}

void VkSetScissorRects(ID3D11DeviceContext *context, unsigned int count, const D3D11_RECT *rects)
{
	if (count && rects)
		GfxVkCmd_SetScissor(VkList(context), (int)rects[0].left, (int)rects[0].top, (int)rects[0].right,
			(int)rects[0].bottom);
}

void VkSetRenderTargets(ID3D11DeviceContext *context, unsigned int count, ID3D11RenderTargetView *const *views,
	ID3D11DepthStencilView *depth)
{
	GfxVkEngineContext *c = reinterpret_cast<GfxVkEngineContext *>(context);
	GfxVkViewObject *color[GFXVK_MAX_COLOR_TARGETS] = {};
	if (count > GFXVK_MAX_COLOR_TARGETS)
		count = GFXVK_MAX_COLOR_TARGETS;
	for (unsigned int i = 0; i < count; i++)
		color[i] = views ? VkViewOf(views[i]) : nullptr;
	GfxVkCmd_SetTargets(c->list, count, color, VkViewOf(depth));
	for (unsigned int i = 0; i < 8; i++)
	{
		ID3D11RenderTargetView *bound = i < count && views ? views[i] : nullptr;
		VkAddRef(bound);
		VkRelease(c->boundColor[i]);
		c->boundColor[i] = bound;
	}
	VkAddRef(depth);
	VkRelease(c->boundDepth);
	c->boundDepth = depth;
}

void VkGetRenderTargets(ID3D11DeviceContext *context, unsigned int count, ID3D11RenderTargetView **views,
	ID3D11DepthStencilView **depth)
{
	GfxVkEngineContext *c = reinterpret_cast<GfxVkEngineContext *>(context);
	for (unsigned int i = 0; views && i < count && i < 8; i++)
	{
		views[i] = c->boundColor[i];
		VkAddRef(views[i]);
	}
	if (depth)
	{
		*depth = c->boundDepth;
		VkAddRef(*depth);
	}
}

void VkUpdateSubresource(ID3D11DeviceContext *context, void *resource, unsigned int subresource, const void *box,
	const void *data, unsigned int rowPitch, unsigned int depthPitch)
{
	GfxVkObject *object = VkResource(resource);
	if (!object)
		return;
	const u32 *b = (const u32 *)box;
	if (object->type == GFXVK_OBJECT_BUFFER)
	{
		GfxVkBufferObject *buffer = (GfxVkBufferObject *)object;
		const u32 offset = b ? b[0] : 0;
		const u32 size = b ? b[3] - b[0] : buffer->desc.size;
		GfxVkCmd_UpdateBuffer(VkList(context), buffer, offset, data, size);
		return;
	}
	GfxVkCmd_UpdateTexture(VkList(context), (GfxVkTextureObject *)object, subresource, b, data, rowPitch, depthPitch);
}

// An occlusion query's Begin (vk_cmdlist.cpp); other queries have none
void VkBeginQuery(ID3D11DeviceContext *context, void *query)
{
	GfxVkCmd_BeginQuery(VkList(context), VkObject<GfxVkQueryObject>(query, GFXVK_OBJECT_QUERY));
}

// Direct3D's Flush sends what was recorded to the GPU; here the frame is submitted whole at present, or at a wait.
void VkFlush(ID3D11DeviceContext *context)
{
	(void)context;
}

void VkClearState(ID3D11DeviceContext *context)
{
	GfxVkEngineContext *c = reinterpret_cast<GfxVkEngineContext *>(context);
	GfxVkCmd_ClearState(c->list);
	for (unsigned int i = 0; i < 8; i++)
	{
		VkRelease(c->boundColor[i]);
		c->boundColor[i] = nullptr;
	}
	VkRelease(c->boundDepth);
	c->boundDepth = nullptr;
}

HRESULT VkFinishCommandList(ID3D11DeviceContext *context, int restoreState, ID3D11CommandList **list)
{
	(void)restoreState;  // the engine passes FALSE: the worker starts its next list from the default state
	GfxVkEngineContext *c = reinterpret_cast<GfxVkEngineContext *>(context);
	GfxVkCommandListObject *finished = GfxVkCommandListObject_Create();
	if (!finished)
		return E_OUTOFMEMORY;
	GfxVkCmd_Execute(finished->list, c->list);
	*list = (ID3D11CommandList *)finished;
	for (unsigned int i = 0; i < 8; i++)
	{
		VkRelease(c->boundColor[i]);
		c->boundColor[i] = nullptr;
	}
	VkRelease(c->boundDepth);
	c->boundDepth = nullptr;
	return 0;
}

void VkExecuteCommandList(ID3D11DeviceContext *context, ID3D11CommandList *list, int restoreState)
{
	(void)restoreState;
	GfxVkCommandListObject *finished = VkObject<GfxVkCommandListObject>(list, GFXVK_OBJECT_COMMAND_LIST);
	if (finished)
		GfxVkCmd_Execute(VkList(context), finished->list);
}

HRESULT VkCreateDeferredContext(unsigned int flags, ID3D11DeviceContext **context)
{
	(void)flags;
	GfxVkEngineContext *created = GfxVk_CreateDeferredContext();
	*context = (ID3D11DeviceContext *)created;
	return created ? 0 : E_OUTOFMEMORY;
}

void VkBufferGetDesc(const void *buffer, D3D11_BUFFER_DESC *desc)
{
	const GfxVkBufferObject *b = VkObject<GfxVkBufferObject>(buffer, GFXVK_OBJECT_BUFFER);
	memset(desc, 0, sizeof(*desc));
	if (!b)
		return;
	desc->ByteWidth = b->desc.size;
	desc->Usage = (D3D11_USAGE)b->desc.usage;
	desc->BindFlags = b->desc.bind;
	desc->CPUAccessFlags = b->desc.cpuAccess;
	desc->MiscFlags = b->desc.misc;
	desc->StructureByteStride = b->desc.stride;
}

void VkTexture2DGetDesc(const void *texture, D3D11_TEXTURE2D_DESC *desc)
{
	const GfxVkTextureObject *t = VkObject<GfxVkTextureObject>(texture, GFXVK_OBJECT_TEXTURE);
	memset(desc, 0, sizeof(*desc));
	if (!t)
		return;
	desc->Width = t->desc.width;
	desc->Height = t->desc.height;
	desc->MipLevels = t->image.image ? t->image.mipLevels : GfxVkTextureObject_MipCount(&t->desc);
	desc->ArraySize = t->desc.arraySize;
	desc->Format = (DXGI_FORMAT)t->desc.format;
	desc->SampleDesc.Count = t->desc.samples;
	desc->SampleDesc.Quality = t->desc.quality;
	desc->Usage = (D3D11_USAGE)t->desc.usage;
	desc->BindFlags = t->desc.bind;
	desc->CPUAccessFlags = t->desc.cpuAccess;
	desc->MiscFlags = t->desc.misc;
}

void VkTexture3DGetDesc(const void *texture, D3D11_TEXTURE3D_DESC *desc)
{
	const GfxVkTextureObject *t = VkObject<GfxVkTextureObject>(texture, GFXVK_OBJECT_TEXTURE);
	memset(desc, 0, sizeof(*desc));
	if (!t)
		return;
	desc->Width = t->desc.width;
	desc->Height = t->desc.height;
	desc->Depth = t->desc.depth;
	desc->MipLevels = GfxVkTextureObject_MipCount(&t->desc);
	desc->Format = (DXGI_FORMAT)t->desc.format;
	desc->Usage = (D3D11_USAGE)t->desc.usage;
	desc->BindFlags = t->desc.bind;
	desc->CPUAccessFlags = t->desc.cpuAccess;
	desc->MiscFlags = t->desc.misc;
}

void VkRenderTargetViewGetDesc(const void *view, D3D11_RENDER_TARGET_VIEW_DESC *desc)
{
	const GfxVkViewObject *v = VkViewOf(view);
	memset(desc, 0, sizeof(*desc));
	if (!v)
		return;
	desc->Format = (DXGI_FORMAT)(v->backBuffer ? 28 : v->desc.format);
	desc->ViewDimension = v->desc.dimension ? v->desc.dimension : GFXVK_VIEW_2D;
	desc->raw[0] = v->desc.firstMip;
}

void VkShaderResourceViewGetDesc(const void *view, D3D11_SHADER_RESOURCE_VIEW_DESC *desc)
{
	const GfxVkViewObject *v = VkViewOf(view);
	memset(desc, 0, sizeof(*desc));
	if (!v)
		return;
	desc->Format = (DXGI_FORMAT)v->desc.format;
	desc->ViewDimension = v->desc.dimension;
	desc->raw[0] = v->buffer ? v->desc.firstElement : v->desc.firstMip;
	desc->raw[1] = v->buffer ? v->desc.elementCount : v->desc.mipCount;
}

void VkViewGetResource(const void *view, void **resource)
{
	const GfxVkViewObject *v = VkViewOf(view);
	*resource = nullptr;
	if (!v)
		return;
	*resource = v->texture ? (void *)v->texture : (void *)v->buffer;
	VkAddRef(*resource);
}

unsigned int VkQueryDataSize(const void *query)
{
	const GfxVkQueryObject *q = VkObject<GfxVkQueryObject>(query, GFXVK_OBJECT_QUERY);
	return q && (q->kind == GFXVK_QUERY_EVENT || q->kind == GFXVK_QUERY_OCCLUSION_PREDICATE) ? 4 : 8;
}

// ---- the swap chain ---------------------------------------------------------------------------------------------
static GfxVkTextureObject *s_backBuffer;  // the renderer's reference; the engine holds its own through its views

static void DropBackBuffer()
{
	GfxVkFrame_SetPresentImage(nullptr);
	GfxVkObject_Release(s_backBuffer);
	s_backBuffer = nullptr;
}

HRESULT VkSwapChainGetBuffer(IDXGISwapChain *swapChain, void **texture)
{
	(void)swapChain;
	if (!s_backBuffer)
	{
		GfxVkTextureDesc desc = {};
		desc.dimension = 2;
		// the engine's size (what R_CreateDevice or the reset asked for); Present scales it to the window's
		desc.width = gfxVk.swap.requestWidth;
		desc.height = gfxVk.swap.requestHeight;
		desc.depth = 1;
		desc.mipLevels = 1;
		desc.arraySize = 1;
		desc.format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.samples = 1;
		desc.usage = GFXVK_USAGE_DEFAULT;
		desc.bind = GFXVK_BIND_RENDER_TARGET | GFXVK_BIND_SHADER_RESOURCE;
		desc.misc = GFXVK_MISC_MUTABLE_FORMAT;
		s_backBuffer = GfxVkTextureObject_Create(&desc, nullptr);
		if (!s_backBuffer)
		{
			*texture = nullptr;
			return E_OUTOFMEMORY;
		}
		GfxVkFrame_SetPresentImage(&s_backBuffer->image);
	}
	GfxVkObject_AddRef(s_backBuffer);
	*texture = s_backBuffer;
	return 0;
}

HRESULT VkSwapChainPresent(IDXGISwapChain *swapChain, unsigned int syncInterval)
{
	(void)swapChain;
	// r_vsync changed: the swap chain is made again with the other present mode before the next frame
	if ((syncInterval != 0) != gfxVk.swap.vsync)
		GfxVk_RequestSwapChain(gfxVk.swap.requestWidth, gfxVk.swap.requestHeight, syncInterval != 0);
	if (!GfxVkFrame_Present(VkImmediateList()))
		return (HRESULT)0x887A0005;  // DXGI_ERROR_DEVICE_REMOVED
	return 0;
}

HRESULT VkSwapChainRecreate(unsigned int width, unsigned int height, unsigned int syncInterval)
{
	DropBackBuffer();
	GfxVk_RequestSwapChain(width, height, syncInterval != 0);  // made at the start of the next frame
	return 0;
}

void VkSwapChainRelease(IDXGISwapChain *swapChain)
{
	(void)swapChain;
	DropBackBuffer();
}
#endif
