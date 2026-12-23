// The Vulkan build's renderer as the engine's device-layer functions use it (enhanced/gfx_vk/vk_engine.h), on a real
// Vulkan implementation: tests/vulkan/run.py builds it with the renderer and runs it under the Khronos validation
// layer, failing on any validation message.
//
// Everything goes through what the engine calls: Direct3D 11 descriptions, shader model 5 bytecode
// (tests/vulkan/engine_shaders.py), the context calls on the immediate context and on a worker's deferred one, Map
// with WRITE_DISCARD on a dynamic constant buffer from both, a staging copy mapped for reading, an event query, the
// frame's present. Each frame draws a full-screen triangle on the immediate context and, from a deferred context
// whose list is executed after it, the same triangle with other constants on the right half (the scissor rectangle);
// the result is read back and checked pixel by pixel. Then: the renderer's objects answer Direct3D's AddRef and
// Release through their tables and report any other call, a foreign pointer handed to Release is reported, a
// released deferred context is freed, and everything released is destroyed: objects, memory, and the pipelines
// built for the released shaders.
#include <thread>
#include <atomic>
#include <stdio.h>
#include <string.h>

#include "vk_engine.h"

#include "engine_shaders.h"

struct ComputeBuffer
{
	const u32 *words;
	u32 count, stride;  // stride 0: raw
};
struct ComputeUav
{
	const u32 *words;
	u32 count, stride;
	const u32 *expected;
	bool sorted;  // filled in an order the device chooses (imm_atomic_ results): compared sorted
};
struct ComputeCase
{
	const char *name;
	const unsigned char *code;
	u32 codeSize;
	u32 groups[3];
	u32 srvCount;
	ComputeBuffer srvs[2];
	u32 uavCount;
	ComputeUav uavs[2];
	u32 constants[4];
};
#include "compute_shaders.h"

static int s_failures;

#define CHECK(condition, ...) \
	do \
	{ \
		if (!(condition)) \
		{ \
			s_failures++; \
			printf("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf(__VA_ARGS__); \
			printf("\n"); \
		} \
	} while (0)

enum
{
	SIZE = 64,
	// Direct3D 11's values, as the engine passes them
	FORMAT_R32G32B32A32_FLOAT = 2,
	FORMAT_R8G8B8A8_UNORM = 28,
	FORMAT_R24G8_TYPELESS = 44,
	FORMAT_D24_UNORM_S8_UINT = 45,
	USAGE_DEFAULT = 0,
	USAGE_IMMUTABLE = 1,
	USAGE_DYNAMIC = 2,
	USAGE_STAGING = 3,
	BIND_VERTEX_BUFFER = 0x1,
	BIND_CONSTANT_BUFFER = 0x4,
	BIND_SHADER_RESOURCE = 0x8,
	BIND_RENDER_TARGET = 0x20,
	BIND_DEPTH_STENCIL = 0x40,
	CPU_ACCESS_WRITE = 0x10000,
	CPU_ACCESS_READ = 0x20000,
	MAP_READ = 1,
	MAP_WRITE_DISCARD = 4,
	DSV_DIMENSION_TEXTURE2D = 3,
	TOPOLOGY_TRIANGLELIST = 4,
	FILL_SOLID = 3,
	CULL_NONE = 1,
	COMPARISON_NEVER = 1,
	ADDRESS_CLAMP = 3,
	QUERY_EVENT = 0,
};

struct Vertex
{
	float position[4];
	float color[4];
};

static u32 s_strays;
static u32 s_straySlot;

static void CountStray(u32 slot, const void *object, const void *caller)
{
	(void)object;
	(void)caller;
	s_strays++;
	s_straySlot = slot;
}

struct Scene
{
	void *target, *depth, *texture, *staging;
	ID3D11RenderTargetView *targetView;
	ID3D11DepthStencilView *depthView;
	ID3D11ShaderResourceView *textureView;
	ID3D11Buffer *vertices, *constants;
	void *vs, *ps;
	ID3D11InputLayout *layout;
	ID3D11RasterizerState *solid, *scissored;
	ID3D11BlendState *blend;
	ID3D11DepthStencilState *noDepth;
	ID3D11SamplerState *sampler;
	ID3D11Query *event;
};

static bool Create(Scene *s)
{
	bool ok = true;
	D3D11_TEXTURE2D_DESC t = {};
	t.Width = t.Height = SIZE;
	t.MipLevels = t.ArraySize = 1;
	t.Format = (DXGI_FORMAT)FORMAT_R8G8B8A8_UNORM;
	t.SampleDesc.Count = 1;
	t.Usage = (D3D11_USAGE)USAGE_DEFAULT;
	t.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
	ok &= VkCreateTexture2D(&t, nullptr, &s->target) >= 0;
	ok &= VkCreateRenderTargetView(s->target, nullptr, &s->targetView) >= 0;

	t.Format = (DXGI_FORMAT)FORMAT_R24G8_TYPELESS;
	t.BindFlags = BIND_DEPTH_STENCIL | BIND_SHADER_RESOURCE;
	ok &= VkCreateTexture2D(&t, nullptr, &s->depth) >= 0;
	D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
	dv.Format = (DXGI_FORMAT)FORMAT_D24_UNORM_S8_UINT;
	dv.ViewDimension = DSV_DIMENSION_TEXTURE2D;
	ok &= VkCreateDepthStencilView(s->depth, &dv, &s->depthView) >= 0;

	t.Format = (DXGI_FORMAT)FORMAT_R8G8B8A8_UNORM;
	t.Usage = (D3D11_USAGE)USAGE_STAGING;
	t.BindFlags = 0;
	t.CPUAccessFlags = CPU_ACCESS_READ;
	ok &= VkCreateTexture2D(&t, nullptr, &s->staging) >= 0;

	// a 2x2 texture of (0, 0, 64, 0): the pixel shader adds it, so its blue shows sampling worked
	u8 texels[2 * 2 * 4] = {};
	for (int i = 0; i < 4; i++)
		texels[i * 4 + 2] = 64;
	D3D11_SUBRESOURCE_DATA data = {texels, 2 * 4, 0};
	t.Width = t.Height = 2;
	t.Usage = (D3D11_USAGE)USAGE_IMMUTABLE;
	t.BindFlags = BIND_SHADER_RESOURCE;
	t.CPUAccessFlags = 0;
	ok &= VkCreateTexture2D(&t, &data, &s->texture) >= 0;
	ok &= VkCreateShaderResourceView(s->texture, nullptr, &s->textureView) >= 0;

	// a triangle over the whole target, white
	const Vertex vertices[3] = {
		{{-1, -1, 0, 1}, {1, 1, 1, 1}}, {{-1, 3, 0, 1}, {1, 1, 1, 1}}, {{3, -1, 0, 1}, {1, 1, 1, 1}}};
	D3D11_BUFFER_DESC b = {sizeof(vertices), (D3D11_USAGE)USAGE_IMMUTABLE, BIND_VERTEX_BUFFER, 0, 0, 0};
	D3D11_SUBRESOURCE_DATA vdata = {vertices, 0, 0};
	ok &= VkCreateBuffer(&b, &vdata, &s->vertices) >= 0;
	D3D11_BUFFER_DESC c = {16, (D3D11_USAGE)USAGE_DYNAMIC, BIND_CONSTANT_BUFFER, CPU_ACCESS_WRITE, 0, 0};
	ok &= VkCreateBuffer(&c, nullptr, &s->constants) >= 0;

	ok &= VkCreateShader(GFXVK_VS, engineVertexShader, sizeof(engineVertexShader), &s->vs) >= 0;
	ok &= VkCreateShader(GFXVK_PS, enginePixelShader, sizeof(enginePixelShader), &s->ps) >= 0;
	const D3D11_INPUT_ELEMENT_DESC elements[2] = {
		{"POSITION", 0, FORMAT_R32G32B32A32_FLOAT, 0, 0, 0, 0}, {"COLOR", 0, FORMAT_R32G32B32A32_FLOAT, 0, 16, 0, 0}};
	ok &= VkCreateInputLayout(elements, 2, engineVertexShader, sizeof(engineVertexShader), &s->layout) >= 0;

	D3D11_RASTERIZER_DESC r = {};
	r.FillMode = FILL_SOLID;
	r.CullMode = CULL_NONE;
	r.DepthClipEnable = 1;
	ok &= VkCreateRasterizerState(&r, &s->solid) >= 0;
	r.ScissorEnable = 1;
	ok &= VkCreateRasterizerState(&r, &s->scissored) >= 0;
	D3D11_BLEND_DESC bl = {};
	bl.RenderTarget[0].SrcBlend = bl.RenderTarget[0].SrcBlendAlpha = 2;    // ONE
	bl.RenderTarget[0].DestBlend = bl.RenderTarget[0].DestBlendAlpha = 1;  // ZERO
	bl.RenderTarget[0].BlendOp = bl.RenderTarget[0].BlendOpAlpha = 1;      // ADD
	bl.RenderTarget[0].RenderTargetWriteMask = 0xF;
	ok &= VkCreateBlendState(&bl, &s->blend) >= 0;
	D3D11_DEPTH_STENCIL_DESC d = {};
	d.DepthFunc = 8;  // ALWAYS
	ok &= VkCreateDepthStencilState(&d, &s->noDepth) >= 0;
	D3D11_SAMPLER_DESC sm = {};
	sm.AddressU = sm.AddressV = sm.AddressW = ADDRESS_CLAMP;
	sm.ComparisonFunc = COMPARISON_NEVER;
	sm.MaxLOD = 1000.0f;
	ok &= VkCreateSamplerState(&sm, &s->sampler) >= 0;
	D3D11_QUERY_DESC q = {QUERY_EVENT, 0};
	ok &= VkCreateQuery(&q, &s->event) >= 0;
	return ok;
}

// Each the engine's last reference. Released objects are destroyed a frame's worth later (the GPU may still read
// them): main checks every object is gone after that.
static void Release(Scene *s)
{
	void *all[] = {s->targetView, s->depthView, s->textureView, s->target, s->depth, s->texture, s->staging,
		s->vertices, s->constants, s->vs, s->ps, s->layout, s->solid, s->scissored, s->blend, s->noDepth, s->sampler,
		s->event};
	for (u32 i = 0; i < sizeof(all) / sizeof(all[0]); i++)
		VkRelease(all[i]);
}

static void Constants(ID3D11DeviceContext *context, Scene *s, float r, float g)
{
	D3D11_MAPPED_SUBRESOURCE mapped = {};
	CHECK(VkMap(context, s->constants, 0, MAP_WRITE_DISCARD, &mapped) >= 0 && mapped.pData, "Map WRITE_DISCARD");
	const float values[4] = {r, g, 0, 1};
	if (mapped.pData)
		memcpy(mapped.pData, values, sizeof(values));
	VkUnmap(context, s->constants, 0);
}

// What the engine binds for a draw, through the same calls its device-layer functions make.
static void Bind(ID3D11DeviceContext *context, Scene *s, bool scissored, ID3D11DepthStencilState *depth = nullptr)
{
	GfxVkCmdList *list = VkList(context);
	VkSetRenderTargets(context, 1, &s->targetView, s->depthView);
	const D3D11_VIEWPORT viewport = {0, 0, SIZE, SIZE, 0, 1};
	VkSetViewports(context, 1, &viewport);
	const D3D11_RECT rect = {SIZE / 2, 0, SIZE, SIZE};
	VkSetScissorRects(context, 1, &rect);
	GfxVkCmd_SetRasterizer(list, VkObject<GfxVkRasterizerObject>(scissored ? s->scissored : s->solid,
		GFXVK_OBJECT_RASTERIZER));
	GfxVkCmd_SetBlend(list, VkObject<GfxVkBlendObject>(s->blend, GFXVK_OBJECT_BLEND));
	GfxVkCmd_SetDepthStencil(list, VkObject<GfxVkDepthStencilObject>(depth ? depth : s->noDepth,
		GFXVK_OBJECT_DEPTH_STENCIL), 0);
	GfxVkCmd_SetShader(list, GFXVK_VS, VkShaderOf(s->vs));
	GfxVkCmd_SetShader(list, GFXVK_PS, VkShaderOf(s->ps));
	GfxVkCmd_SetInputLayout(list, VkObject<GfxVkInputLayoutObject>(s->layout, GFXVK_OBJECT_INPUT_LAYOUT));
	GfxVkCmd_SetTopology(list, TOPOLOGY_TRIANGLELIST);
	const unsigned int stride = sizeof(Vertex), offset = 0;
	VkSetVertexBuffers(context, 0, 1, &s->vertices, &stride, &offset);
	VkSetConstantBuffers(context, GFXVK_PS, 0, 1, &s->constants);
	VkSetShaderResources(context, GFXVK_PS, 0, 1, &s->textureView);
	VkSetSamplers(context, GFXVK_PS, 0, 1, &s->sampler);
}

static void Draw(ID3D11DeviceContext *context, Scene *s, bool scissored, ID3D11DepthStencilState *depth = nullptr)
{
	Bind(context, s, scissored, depth);
	GfxVkCmd_Draw(VkList(context), 3, 1, 0, 0);
}

static void CheckPixel(const u8 *row0, u32 pitch, u32 x, u32 y, u8 r, u8 g, u8 b, u8 a, const char *what)
{
	const u8 *p = row0 + y * pitch + x * 4;
	CHECK(p[0] == r && p[1] == g && p[2] == b && p[3] == a, "%s at (%u, %u): got %u %u %u %u, expected %u %u %u %u",
		what, x, y, p[0], p[1], p[2], p[3], r, g, b, a);
}

static void Frame(Scene *s, ID3D11DeviceContext *deferred, u32 frame)
{
	ID3D11DeviceContext *immediate = reinterpret_cast<ID3D11DeviceContext *>(&gfxVkImmediateContext);
	const float clear[4] = {0, 0, 0, 0};
	GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(s->targetView), clear);
	GfxVkCmd_ClearDepthStencil(VkImmediateList(), VkViewOf(s->depthView), 3, 1.0f, 0);

	// the immediate context: red
	Constants(immediate, s, 1, 0);
	Draw(immediate, s, false);

	// a worker: green on the right half, its own constants in the same dynamic buffer
	Constants(deferred, s, 0, 1);
	Draw(deferred, s, true);
	ID3D11CommandList *list = nullptr;
	CHECK(VkFinishCommandList(deferred, 0, &list) >= 0 && list, "FinishCommandList");
	VkExecuteCommandList(immediate, list, 0);
	CHECK(VkRelease(list) == 0, "the finished list still referenced");

	// read back mid-frame, after an event query
	GfxVkCmd_CopyResource(VkImmediateList(), VkResource(s->staging), VkResource(s->target));
	GfxVkCmd_EndQuery(VkImmediateList(), VkObject<GfxVkQueryObject>(s->event, GFXVK_OBJECT_QUERY));
	int done = 0;
	CHECK(VkGetData(immediate, s->event, &done, sizeof(done), 0) == 0 && done, "the event query once waited for");
	D3D11_MAPPED_SUBRESOURCE mapped = {};
	CHECK(VkMap(immediate, s->staging, 0, MAP_READ, &mapped) >= 0 && mapped.pData, "Map READ of the staging copy");
	if (mapped.pData)
	{
		char what[32];
		snprintf(what, sizeof(what), "frame %u", frame);
		const u8 *pixels = (const u8 *)mapped.pData;
		CheckPixel(pixels, mapped.RowPitch, 5, 5, 255, 0, 64, 255, what);
		CheckPixel(pixels, mapped.RowPitch, SIZE / 2 - 1, SIZE - 1, 255, 0, 64, 255, what);
		CheckPixel(pixels, mapped.RowPitch, SIZE / 2, 0, 0, 255, 64, 255, what);
		CheckPixel(pixels, mapped.RowPitch, SIZE - 1, SIZE - 1, 0, 255, 64, 255, what);
	}
	VkUnmap(immediate, s->staging, 0);

	// what the engine reads back of its targets: the views it bound, each with a reference
	ID3D11RenderTargetView *color = nullptr;
	ID3D11DepthStencilView *depth = nullptr;
	VkGetRenderTargets(immediate, 1, &color, &depth);
	CHECK(color == s->targetView && depth == s->depthView, "OMGetRenderTargets");
	VkRelease(color);
	VkRelease(depth);

	CHECK(VkSwapChainPresent(GfxVk_EngineSwapChain(), 0) == 0, "present: %s", gfxVk.error);
}

// The engine's back buffer on a swap chain (a headless surface): the engine draws into the renderer's back buffer,
// Present blits it onto the swap chain image; r_vsync changing the sync interval, and a device reset asking for a
// new size, make the swap chain again at the next frame (and the back buffer at the new size).
static int SwapChain()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	parms.surfaceExtension = "VK_EXT_headless_surface";
	parms.width = 640;
	parms.height = 360;
	if (!GfxVk_Init(&parms) || !GfxVk_CreateImmediateContext())
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	IDXGISwapChain *swapChain = GfxVk_EngineSwapChain();
	for (u32 round = 0; round < 3; round++)
	{
		void *backBuffer = nullptr;
		CHECK(VkSwapChainGetBuffer(swapChain, &backBuffer) == 0 && backBuffer, "GetBuffer");
		D3D11_TEXTURE2D_DESC desc = {};
		VkTexture2DGetDesc(backBuffer, &desc);
		const u32 width = round == 2 ? 800 : 640, height = round == 2 ? 450 : 360;
		CHECK(desc.Width == width && desc.Height == height && desc.Format == FORMAT_R8G8B8A8_UNORM,
			"round %u: the back buffer is %ux%u format %d", round, desc.Width, desc.Height, (int)desc.Format);
		// the engine's two views of it (R_InitFrameBufferRenderTarget): as it is, and sRGB
		ID3D11RenderTargetView *color = nullptr, *gamma = nullptr;
		CHECK(VkCreateRenderTargetView(backBuffer, nullptr, &color) >= 0, "the back buffer's view");
		D3D11_RENDER_TARGET_VIEW_DESC srgb = {};
		VkRenderTargetViewGetDesc(color, &srgb);
		CHECK(srgb.Format == FORMAT_R8G8B8A8_UNORM, "the back buffer view's format %d", (int)srgb.Format);
		srgb.Format = (DXGI_FORMAT)(FORMAT_R8G8B8A8_UNORM + 1);  // R8G8B8A8_UNORM_SRGB
		CHECK(VkCreateRenderTargetView(backBuffer, &srgb, &gamma) >= 0, "the back buffer's sRGB view");
		for (u32 frame = 0; frame < 2 * GFXVK_FRAMES; frame++)
		{
			const float clear[4] = {0.25f, 0.5f, 0.75f, 1};
			GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(frame & 1 ? gamma : color), clear);
			// round 1 turns v-sync on with the sync interval, as RB_SwapBuffers passes r_vsync
			CHECK(VkSwapChainPresent(swapChain, round == 1 ? 1 : 0) == 0, "present: %s", gfxVk.error);
			CHECK(GfxVk_BackBuffer(), "no swap chain image after present %u", frame);
		}
		if (round == 1)
			CHECK(gfxVk.swap.presentMode == VK_PRESENT_MODE_FIFO_KHR, "a sync interval of 1 did not make a FIFO swap chain");
		// what R_ReleaseForShutdownOrReset and R_ResetDevice do
		VkRelease(color);
		VkRelease(gamma);
		VkRelease(backBuffer);
		VkSwapChainRelease(swapChain);
		if (round == 1)
		{
			CHECK(VkSwapChainRecreate(800, 450, 1) == 0, "the reset's swap chain");
			CHECK(VkSwapChainPresent(swapChain, 1) == 0, "present: %s", gfxVk.error);
			CHECK(gfxVk.swap.extent.width == 800 && gfxVk.swap.extent.height == 450, "the reset's size: %ux%u",
				gfxVk.swap.extent.width, gfxVk.swap.extent.height);
		}
	}
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		VkSwapChainPresent(swapChain, 0);
	for (u32 type = 0; type < GFXVK_OBJECT_TYPES; type++)
		CHECK(GfxVkObjects_Live((GfxVkObjectType)type) == 0, "%u objects of type %u still live",
			GfxVkObjects_Live((GfxVkObjectType)type), type);
	GfxVk_Shutdown();
	printf(s_failures ? "%d failure(s)\n" : "engine swapchain: ok\n", s_failures);
	return s_failures ? 1 : 0;
}

// Compute shaders converted from shader model 5 bytecode (tests/vulkan/compute_shaders.py), run the way the engine
// runs its GPU skinning and subdivision: buffers with raw and structured views (D3D11 descriptions), unordered access
// views, a constant buffer, the shader and its slots set on the immediate context, Dispatch; then each UAV is copied
// to a staging buffer, read back and compared with what Direct3D defines.
static void SortWords(u32 *words, u32 count)
{
	for (u32 i = 1; i < count; i++)
		for (u32 j = i; j > 0 && words[j - 1] > words[j]; j--)
		{
			const u32 swap = words[j];
			words[j] = words[j - 1];
			words[j - 1] = swap;
		}
}

static ID3D11Buffer *WordBuffer(const u32 *words, u32 count, u32 stride, u32 bind)
{
	D3D11_BUFFER_DESC desc = {count * 4, (D3D11_USAGE)USAGE_DEFAULT, bind, 0,
		stride ? 0x40u : 0x20u,  // D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : _ALLOW_RAW_VIEWS
		stride};
	D3D11_SUBRESOURCE_DATA data = {words, 0, 0};
	ID3D11Buffer *buffer = nullptr;
	CHECK(VkCreateBuffer(&desc, words ? &data : nullptr, &buffer) >= 0, "a buffer: %s", gfxVk.error);
	return buffer;
}

static int Compute()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	if (!GfxVk_Init(&parms) || !GfxVk_CreateImmediateContext())
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	ID3D11DeviceContext *immediate = reinterpret_cast<ID3D11DeviceContext *>(&gfxVkImmediateContext);
	enum { BIND_UNORDERED_ACCESS = 0x80, FORMAT_R32_TYPELESS = 39, SRV_BUFFER = 1, SRV_BUFFEREX = 11, UAV_BUFFER = 1 };
	for (const ComputeCase &c : computeCases)
	{
		void *shader = nullptr;
		const int failuresBefore = s_failures;
		CHECK(VkCreateShader(GFXVK_CS, c.code, c.codeSize, &shader) >= 0 && VkShaderOf(shader)->shader,
			"%s: the compute shader: %s", c.name, gfxVk.error);
		if (s_failures != failuresBefore)
		{
			VkRelease(shader);
			continue;
		}
		GfxVkCmdList *list = VkList(immediate);
		GfxVkCmd_SetShader(list, GFXVK_CS, VkShaderOf(shader));
		ID3D11Buffer *constants = WordBuffer(c.constants, 4, 0, BIND_CONSTANT_BUFFER);
		VkSetConstantBuffers(immediate, GFXVK_CS, 0, 1, &constants);
		ID3D11Buffer *srvBuffers[2] = {};
		ID3D11ShaderResourceView *srvs[2] = {};
		for (u32 i = 0; i < c.srvCount; i++)
		{
			const ComputeBuffer &b = c.srvs[i];
			if (!b.count)
				continue;
			srvBuffers[i] = WordBuffer(b.words, b.count, b.stride, BIND_SHADER_RESOURCE);
			D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
			view.Format = (DXGI_FORMAT)(b.stride ? 0 : FORMAT_R32_TYPELESS);
			view.ViewDimension = b.stride ? SRV_BUFFER : SRV_BUFFEREX;
			view.BufferEx.NumElements = b.stride ? b.count * 4 / b.stride : b.count;
			view.BufferEx.Flags = b.stride ? 0 : 1;  // D3D11_BUFFEREX_SRV_FLAG_RAW
			CHECK(VkCreateShaderResourceView(srvBuffers[i], &view, &srvs[i]) >= 0, "%s: t%u's view", c.name, i);
		}
		VkSetShaderResources(immediate, GFXVK_CS, 0, 2, srvs);
		ID3D11Buffer *uavBuffers[2] = {}, *staging[2] = {};
		ID3D11UnorderedAccessView *uavs[2] = {};
		for (u32 i = 0; i < c.uavCount; i++)
		{
			const ComputeUav &b = c.uavs[i];
			if (!b.count)
				continue;
			uavBuffers[i] = WordBuffer(b.words, b.count, b.stride, BIND_UNORDERED_ACCESS);
			D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
			view.Format = (DXGI_FORMAT)(b.stride ? 0 : FORMAT_R32_TYPELESS);
			view.ViewDimension = UAV_BUFFER;
			view.Buffer.NumElements = b.stride ? b.count * 4 / b.stride : b.count;
			view.Buffer.Flags = b.stride ? 0 : 1;  // D3D11_BUFFER_UAV_FLAG_RAW
			CHECK(VkCreateUnorderedAccessView(uavBuffers[i], &view, &uavs[i]) >= 0, "%s: u%u's view", c.name, i);
			GfxVkCmd_SetUnorderedAccess(list, GFXVK_CS, i, VkViewOf(uavs[i]));
			D3D11_BUFFER_DESC read = {b.count * 4, (D3D11_USAGE)USAGE_STAGING, 0, CPU_ACCESS_READ, 0, 0};
			CHECK(VkCreateBuffer(&read, nullptr, &staging[i]) >= 0, "%s: a staging buffer", c.name);
		}
		GfxVkCmd_Dispatch(list, c.groups[0], c.groups[1], c.groups[2]);
		for (u32 i = 0; i < c.uavCount; i++)
		{
			const ComputeUav &b = c.uavs[i];
			if (!b.count)
				continue;
			GfxVkCmd_CopyResource(list, VkResource(staging[i]), VkResource(uavBuffers[i]));
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			CHECK(VkMap(immediate, staging[i], 0, MAP_READ, &mapped) >= 0 && mapped.pData, "%s: Map READ", c.name);
			if (mapped.pData)
			{
				u32 got[128], want[128];
				memcpy(got, mapped.pData, b.count * 4);
				memcpy(want, b.expected, b.count * 4);
				if (b.sorted)
				{
					SortWords(got, b.count);
					SortWords(want, b.count);
				}
				for (u32 w = 0; w < b.count; w++)
					CHECK(got[w] == want[w], "%s: u%u word %u%s: 0x%x, expected 0x%x", c.name, i, w,
						b.sorted ? " (sorted)" : "", got[w], want[w]);
			}
			VkUnmap(immediate, staging[i], 0);
		}
		// the slots emptied, as the engine does after its compute commands
		GfxVkCmd_SetShader(list, GFXVK_CS, nullptr);
		for (u32 i = 0; i < 2; i++)
			GfxVkCmd_SetUnorderedAccess(list, GFXVK_CS, i, nullptr);
		ID3D11ShaderResourceView *none[2] = {};
		VkSetShaderResources(immediate, GFXVK_CS, 0, 2, none);
		for (u32 i = 0; i < 2; i++)
		{
			VkRelease(srvs[i]);
			VkRelease(srvBuffers[i]);
			VkRelease(uavs[i]);
			VkRelease(uavBuffers[i]);
			VkRelease(staging[i]);
		}
		VkRelease(constants);
		VkRelease(shader);
		CHECK(VkSwapChainPresent(GfxVk_EngineSwapChain(), 0) == 0, "present: %s", gfxVk.error);
		if (s_failures == failuresBefore)
			printf("compute %s: ok\n", c.name);
	}
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		VkSwapChainPresent(GfxVk_EngineSwapChain(), 0);
	for (u32 type = 0; type < GFXVK_OBJECT_TYPES; type++)
		CHECK(GfxVkObjects_Live((GfxVkObjectType)type) == 0, "%u objects of type %u still live",
			GfxVkObjects_Live((GfxVkObjectType)type), type);
	GfxVk_Shutdown();
	printf(s_failures ? "%d failure(s)\n" : "engine compute: ok\n", s_failures);
	return s_failures ? 1 : 0;
}

// Tessellation through all four graphics stages, as the game's subdivision and displacement draws do it: a patch
// list of three control points, a hull shader taking its factors from its own constant buffer 0, a domain shader
// placing each point by its domain coordinate plus an offset from its constant buffer 0 and passing the coordinate
// on as a colour. Culling is Direct3D's default (back faces, clockwise front). The triangle is clockwise on screen,
// and an output_triangle_cw hull shader with that placement keeps its facing (Direct3D's samples tessellate their
// clockwise meshes this way), so the cw draw must show and the ccw one be culled; the plain draw of the same triangle
// is the control. Read back: the domain shader's offset moved the drawn triangle; inside it every pixel's colour is
// its barycentric coordinate (the interpolation is linear however finely it was tessellated); a factor of 0 culls
// the patch, as Direct3D does.
struct Barycentric
{
	float u, v, w;
};

static Barycentric PixelBarycentric(float x, float y, const float (*p)[2])
{
	const float d = (p[1][1] - p[2][1]) * (p[0][0] - p[2][0]) + (p[2][0] - p[1][0]) * (p[0][1] - p[2][1]);
	const float u = ((p[1][1] - p[2][1]) * (x - p[2][0]) + (p[2][0] - p[1][0]) * (y - p[2][1])) / d;
	const float v = ((p[2][1] - p[0][1]) * (x - p[2][0]) + (p[0][0] - p[2][0]) * (y - p[2][1])) / d;
	return {u, v, 1 - u - v};
}

static int Tessellation()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	if (!GfxVk_Init(&parms) || !GfxVk_CreateImmediateContext())
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	ID3D11DeviceContext *immediate = reinterpret_cast<ID3D11DeviceContext *>(&gfxVkImmediateContext);
	enum { CULL_BACK = 3, TOPOLOGY_3_CONTROL_POINT_PATCHLIST = 35 };
	bool ok = true;
	void *target = nullptr, *staging = nullptr;
	ID3D11RenderTargetView *targetView = nullptr;
	D3D11_TEXTURE2D_DESC t = {};
	t.Width = t.Height = SIZE;
	t.MipLevels = t.ArraySize = 1;
	t.Format = (DXGI_FORMAT)FORMAT_R8G8B8A8_UNORM;
	t.SampleDesc.Count = 1;
	t.Usage = (D3D11_USAGE)USAGE_DEFAULT;
	t.BindFlags = BIND_RENDER_TARGET;
	ok &= VkCreateTexture2D(&t, nullptr, &target) >= 0;
	ok &= VkCreateRenderTargetView(target, nullptr, &targetView) >= 0;
	t.Usage = (D3D11_USAGE)USAGE_STAGING;
	t.BindFlags = 0;
	t.CPUAccessFlags = CPU_ACCESS_READ;
	ok &= VkCreateTexture2D(&t, nullptr, &staging) >= 0;

	// the control points, clockwise on screen in Direct3D's clip space (y up): bottom left, top, bottom right
	const float points[3][4] = {{-0.5f, -0.5f, 0, 1}, {0, 0.5f, 0, 1}, {0.5f, -0.5f, 0, 1}};
	D3D11_BUFFER_DESC b = {sizeof(points), (D3D11_USAGE)USAGE_IMMUTABLE, BIND_VERTEX_BUFFER, 0, 0, 0};
	D3D11_SUBRESOURCE_DATA data = {points, 0, 0};
	ID3D11Buffer *vertices = nullptr, *hullConstants = nullptr, *domainConstants = nullptr;
	ok &= VkCreateBuffer(&b, &data, &vertices) >= 0;
	D3D11_BUFFER_DESC c = {16, (D3D11_USAGE)USAGE_DYNAMIC, BIND_CONSTANT_BUFFER, CPU_ACCESS_WRITE, 0, 0};
	ok &= VkCreateBuffer(&c, nullptr, &hullConstants) >= 0;
	ok &= VkCreateBuffer(&c, nullptr, &domainConstants) >= 0;

	void *vs = nullptr, *plain = nullptr, *hsCw = nullptr, *hsCcw = nullptr, *ds = nullptr, *ps = nullptr;
	ok &= VkCreateShader(GFXVK_VS, tessVertexShader, sizeof(tessVertexShader), &vs) >= 0;
	ok &= VkCreateShader(GFXVK_VS, plainVertexShader, sizeof(plainVertexShader), &plain) >= 0;
	ok &= VkCreateShader(GFXVK_HS, tessHullShaderCw, sizeof(tessHullShaderCw), &hsCw) >= 0;
	ok &= VkCreateShader(GFXVK_HS, tessHullShaderCcw, sizeof(tessHullShaderCcw), &hsCcw) >= 0;
	ok &= VkCreateShader(GFXVK_DS, tessDomainShader, sizeof(tessDomainShader), &ds) >= 0;
	ok &= VkCreateShader(GFXVK_PS, tessPixelShader, sizeof(tessPixelShader), &ps) >= 0;
	ID3D11InputLayout *layout = nullptr;
	const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, FORMAT_R32G32B32A32_FLOAT, 0, 0, 0, 0};
	ok &= VkCreateInputLayout(&element, 1, tessVertexShader, sizeof(tessVertexShader), &layout) >= 0;

	D3D11_RASTERIZER_DESC r = {};
	r.FillMode = FILL_SOLID;
	r.CullMode = CULL_BACK;
	r.DepthClipEnable = 1;
	ID3D11RasterizerState *culling = nullptr;
	ok &= VkCreateRasterizerState(&r, &culling) >= 0;
	D3D11_BLEND_DESC bl = {};
	bl.RenderTarget[0].SrcBlend = bl.RenderTarget[0].SrcBlendAlpha = 2;
	bl.RenderTarget[0].DestBlend = bl.RenderTarget[0].DestBlendAlpha = 1;
	bl.RenderTarget[0].BlendOp = bl.RenderTarget[0].BlendOpAlpha = 1;
	bl.RenderTarget[0].RenderTargetWriteMask = 0xF;
	ID3D11BlendState *blend = nullptr;
	ok &= VkCreateBlendState(&bl, &blend) >= 0;
	D3D11_DEPTH_STENCIL_DESC d = {};
	d.DepthFunc = 8;
	ID3D11DepthStencilState *noDepth = nullptr;
	ok &= VkCreateDepthStencilState(&d, &noDepth) >= 0;
	CHECK(ok, "creating the tessellation scene: %s", gfxVk.error);
	if (!ok)
		return 1;

	struct Case
	{
		const char *name;
		void *hull;     // null: the plain draw, no tessellation
		float factor;
		float offset;   // clip-space x the domain shader adds
		bool drawn;
	};
	const Case cases[] = {
		{"plain", nullptr, 0, 0, true},
		{"triangle_cw, factor 4", hsCw, 4, 0.25f, true},
		{"triangle_cw, factor 1", hsCw, 1, -0.25f, true},
		{"triangle_cw, factor 7", hsCw, 7, 0, true},
		{"triangle_ccw", hsCcw, 4, 0.25f, false},
		{"triangle_cw, factor 0", hsCw, 0, 0.25f, false},
	};
	for (const Case &k : cases)
	{
		const int failuresBefore = s_failures;
		GfxVkCmdList *list = VkList(immediate);
		const float clear[4] = {0, 0, 0, 0};
		GfxVkCmd_ClearColor(list, VkViewOf(targetView), clear);
		const float hullValues[4] = {k.factor, k.factor, k.factor, k.factor};
		const float domainValues[4] = {k.offset, 0, 0, 0};
		D3D11_MAPPED_SUBRESOURCE mapped = {};
		CHECK(VkMap(immediate, hullConstants, 0, MAP_WRITE_DISCARD, &mapped) >= 0, "Map");
		memcpy(mapped.pData, hullValues, sizeof(hullValues));
		VkUnmap(immediate, hullConstants, 0);
		CHECK(VkMap(immediate, domainConstants, 0, MAP_WRITE_DISCARD, &mapped) >= 0, "Map");
		memcpy(mapped.pData, domainValues, sizeof(domainValues));
		VkUnmap(immediate, domainConstants, 0);

		VkSetRenderTargets(immediate, 1, &targetView, nullptr);
		const D3D11_VIEWPORT viewport = {0, 0, SIZE, SIZE, 0, 1};
		VkSetViewports(immediate, 1, &viewport);
		GfxVkCmd_SetRasterizer(list, VkObject<GfxVkRasterizerObject>(culling, GFXVK_OBJECT_RASTERIZER));
		GfxVkCmd_SetBlend(list, VkObject<GfxVkBlendObject>(blend, GFXVK_OBJECT_BLEND));
		GfxVkCmd_SetDepthStencil(list, VkObject<GfxVkDepthStencilObject>(noDepth, GFXVK_OBJECT_DEPTH_STENCIL), 0);
		GfxVkCmd_SetShader(list, GFXVK_VS, VkShaderOf(k.hull ? vs : plain));
		GfxVkCmd_SetShader(list, GFXVK_HS, k.hull ? VkShaderOf(k.hull) : nullptr);
		GfxVkCmd_SetShader(list, GFXVK_DS, k.hull ? VkShaderOf(ds) : nullptr);
		GfxVkCmd_SetShader(list, GFXVK_PS, VkShaderOf(ps));
		GfxVkCmd_SetInputLayout(list, VkObject<GfxVkInputLayoutObject>(layout, GFXVK_OBJECT_INPUT_LAYOUT));
		GfxVkCmd_SetTopology(list, k.hull ? TOPOLOGY_3_CONTROL_POINT_PATCHLIST : TOPOLOGY_TRIANGLELIST);
		const unsigned int stride = sizeof(points[0]), offset = 0;
		VkSetVertexBuffers(immediate, 0, 1, &vertices, &stride, &offset);
		VkSetConstantBuffers(immediate, GFXVK_HS, 0, 1, &hullConstants);
		VkSetConstantBuffers(immediate, GFXVK_DS, 0, 1, &domainConstants);
		GfxVkCmd_Draw(list, 3, 1, 0, 0);

		GfxVkCmd_CopyResource(VkImmediateList(), VkResource(staging), VkResource(target));
		CHECK(VkMap(immediate, staging, 0, MAP_READ, &mapped) >= 0 && mapped.pData, "Map READ");
		if (mapped.pData)
		{
			// the triangle in pixels (Direct3D's viewport: y down from the top), moved by the offset
			float corners[3][2];
			for (u32 i = 0; i < 3; i++)
			{
				corners[i][0] = (points[i][0] + k.offset + 1) * 0.5f * SIZE;
				corners[i][1] = (1 - points[i][1]) * 0.5f * SIZE;
			}
			u32 drawn = 0, wrong = 0, inside = 0;
			for (u32 y = 0; y < SIZE; y++)
				for (u32 x = 0; x < SIZE; x++)
				{
					const u8 *p = (const u8 *)mapped.pData + y * mapped.RowPitch + x * 4;
					const Barycentric at = PixelBarycentric(x + 0.5f, y + 0.5f, corners);
					// a pixel well inside or well outside the triangle (half a pixel of the edges left out)
					const float margin = 0.04f;
					const bool in = at.u > margin && at.v > margin && at.w > margin;
					const bool out = at.u < -margin || at.v < -margin || at.w < -margin;
					drawn += p[3] != 0;
					if (in)
						inside++;
					if (!k.drawn || out)
					{
						if (p[3] != 0 && (out || !k.drawn))
							wrong++;
						continue;
					}
					if (!in)
						continue;
					const float want[3] = {k.hull ? at.u : 1, k.hull ? at.v : 1, k.hull ? at.w : 1};
					for (u32 ch = 0; ch < 3; ch++)
						if (p[ch] < want[ch] * 255 - 3 || p[ch] > want[ch] * 255 + 3 || p[3] != 255)
						{
							if (wrong++ < 4)
								printf("  %s: (%u, %u) is %u %u %u %u, expected %.0f %.0f %.0f 255\n", k.name, x, y,
									p[0], p[1], p[2], p[3], want[0] * 255, want[1] * 255, want[2] * 255);
							break;
						}
				}
			CHECK(wrong == 0, "%s: %u pixel(s) wrong (%u drawn, %u inside)", k.name, wrong, drawn, inside);
			CHECK(k.drawn ? drawn >= inside && inside > 100 : drawn == 0, "%s: %u pixel(s) drawn, %s", k.name,
				drawn, k.drawn ? "expected the triangle" : "expected none");
		}
		VkUnmap(immediate, staging, 0);
		CHECK(VkSwapChainPresent(GfxVk_EngineSwapChain(), 0) == 0, "present: %s", gfxVk.error);
		if (s_failures == failuresBefore)
			printf("tessellation %s: ok\n", k.name);
	}
	GfxVkCmdList *list = VkImmediateList();
	GfxVkCmd_SetShader(list, GFXVK_HS, nullptr);
	GfxVkCmd_SetShader(list, GFXVK_DS, nullptr);
	VkSetRenderTargets(immediate, 0, nullptr, nullptr);
	void *all[] = {targetView, target, staging, vertices, hullConstants, domainConstants, vs, plain, hsCw, hsCcw, ds,
		ps, layout, culling, blend, noDepth};
	for (void *object : all)
		VkRelease(object);
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		VkSwapChainPresent(GfxVk_EngineSwapChain(), 0);
	for (u32 type = 0; type < GFXVK_OBJECT_TYPES; type++)
		CHECK(GfxVkObjects_Live((GfxVkObjectType)type) == 0, "%u objects of type %u still live",
			GfxVkObjects_Live((GfxVkObjectType)type), type);
	CHECK(GfxVkPipelines_Count() == 0, "pipelines left after their shaders: %u", GfxVkPipelines_Count());
	GfxVk_Shutdown();
	printf(s_failures ? "%d failure(s)\n" : "engine tessellation: ok\n", s_failures);
	return s_failures ? 1 : 0;
}

// Occlusion queries, as RB_OcclusionQuery... uses them (enhanced/gfx_vk/rb_query.cpp): Begin, a draw, End, then
// GetData, waiting (flags 0) or not (DONOTFLUSH) for the count. The draw covers the right half of the target (the
// scissor rectangle): 32 x 64 = 2048 samples when it passes, none behind the depth buffer. Also: an occlusion
// predicate's boolean; a count read only after its frame slot was reused (kept in the query when the pool was reset);
// a query whose commands were submitted in mid-frame between its Begin and End (it ends there with what it counted);
// a query begun again (its new count replaces the old); a query released with its count unread.
static u64 QueryCount(ID3D11DeviceContext *context, ID3D11Query *query, unsigned int flags, const char *what)
{
	u64 count = ~0ull;
	const HRESULT hr = VkGetData(context, query, &count, sizeof(count), flags);
	CHECK(hr == 0, "%s: GetData returned %d", what, (int)hr);
	return count;
}

static int Occlusion()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	if (!GfxVk_Init(&parms) || !GfxVk_CreateImmediateContext())
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	ID3D11DeviceContext *immediate = reinterpret_cast<ID3D11DeviceContext *>(&gfxVkImmediateContext);
	Scene scene = {};
	CHECK(Create(&scene), "creating the scene: %s", gfxVk.error);
	enum { QUERY_OCCLUSION = 1, QUERY_OCCLUSION_PREDICATE = 5, COMPARISON_LESS = 2, DONOTFLUSH = 1 };
	D3D11_DEPTH_STENCIL_DESC d = {};
	d.DepthEnable = 1;
	d.DepthFunc = COMPARISON_LESS;
	ID3D11DepthStencilState *depthTest = nullptr;
	CHECK(VkCreateDepthStencilState(&d, &depthTest) >= 0, "the depth test state");
	ID3D11Query *queries[6] = {};
	const u32 kinds[6] = {QUERY_OCCLUSION, QUERY_OCCLUSION, QUERY_OCCLUSION_PREDICATE, QUERY_OCCLUSION_PREDICATE,
		QUERY_OCCLUSION, QUERY_OCCLUSION};
	for (u32 i = 0; i < 6; i++)
	{
		D3D11_QUERY_DESC q = {(int)kinds[i], 0};
		CHECK(VkCreateQuery(&q, &queries[i]) >= 0, "query %u", i);
	}
	const bool precise = gfxVk.enabled.occlusionQueryPrecise;
	const u64 full = 32 * 64;
	auto visible = [&](u64 count, const char *what) {
		CHECK(precise ? count == full : count > 0, "%s: %llu samples, expected %llu", what, (unsigned long long)count,
			(unsigned long long)full);
	};
	// the right half drawn with the depth test (clear depth 0: nothing passes LESS) or without one
	auto draw = [&](bool occluded) { Draw(immediate, &scene, true, occluded ? depthTest : nullptr); };
	auto query = [&](u32 i, bool occluded) {
		VkBeginQuery(immediate, queries[i]);
		draw(occluded);
		GfxVkCmd_EndQuery(VkList(immediate), VkObject<GfxVkQueryObject>(queries[i], GFXVK_OBJECT_QUERY));
	};
	const float clear[4] = {0, 0, 0, 0};
	GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(scene.targetView), clear);
	GfxVkCmd_ClearDepthStencil(VkImmediateList(), VkViewOf(scene.depthView), 1, 0.0f, 0);
	Constants(immediate, &scene, 1, 0);

	query(0, false);
	query(1, true);
	query(2, false);
	query(3, true);
	query(4, false);
	// never issued: Direct3D's DXGI_ERROR_INVALID_CALL, not S_FALSE (the engine's fence loops wait while S_FALSE)
	D3D11_QUERY_DESC fresh = {QUERY_EVENT, 0};
	ID3D11Query *unissued = nullptr;
	CHECK(VkCreateQuery(&fresh, &unissued) >= 0, "an event query");
	CHECK(VkGetData(immediate, unissued, nullptr, 0, 0) == (HRESULT)0x887A0001, "an event query never issued");
	VkRelease(unissued);
	VkBeginQuery(immediate, queries[5]);
	CHECK(VkGetData(immediate, queries[5], nullptr, 0, 0) == (HRESULT)0x887A0001, "a query begun, not ended");
	GfxVkCmd_EndQuery(VkList(immediate), VkObject<GfxVkQueryObject>(queries[5], GFXVK_OBJECT_QUERY));
	// not finished yet: DONOTFLUSH answers S_FALSE
	u64 early = 0;
	CHECK(VkGetData(immediate, queries[0], &early, sizeof(early), DONOTFLUSH) == 1, "an unfinished query's GetData");
	visible(QueryCount(immediate, queries[0], 0, "visible"), "visible");
	CHECK(QueryCount(immediate, queries[1], 0, "occluded") == 0, "occluded: samples passed the depth test");
	int predicate = -1;
	CHECK(VkGetData(immediate, queries[2], &predicate, sizeof(predicate), 0) == 0 && predicate == 1,
		"the visible predicate: %d", predicate);
	predicate = -1;
	CHECK(VkGetData(immediate, queries[3], &predicate, sizeof(predicate), 0) == 0 && predicate == 0,
		"the occluded predicate: %d", predicate);

	// split by a submission in mid-frame: query 5 counts the first draw, a wait submits, the second draw is after it
	VkBeginQuery(immediate, queries[5]);
	draw(false);
	GfxVkCmd_EndQuery(VkImmediateList(), VkObject<GfxVkQueryObject>(scene.event, GFXVK_OBJECT_QUERY));
	int done = 0;
	CHECK(VkGetData(immediate, scene.event, &done, sizeof(done), 0) == 0 && done, "the event in between");
	draw(false);
	GfxVkCmd_EndQuery(VkList(immediate), VkObject<GfxVkQueryObject>(queries[5], GFXVK_OBJECT_QUERY));
	visible(QueryCount(immediate, queries[5], 0, "split"), "the split query's first part");

	// query 0 again, occluded this time: its new count replaces the old
	query(0, true);
	CHECK(QueryCount(immediate, queries[0], 0, "begun again") == 0, "begun again: the old count stayed");
	query(1, false);  // released below with its count unread

	// query 4 is read only after its slot's pool was reset: the count was kept in it
	for (u32 frame = 0; frame < 2 * GFXVK_FRAMES + 1; frame++)
		CHECK(VkSwapChainPresent(GfxVk_EngineSwapChain(), 0) == 0, "present: %s", gfxVk.error);
	visible(QueryCount(immediate, queries[4], DONOTFLUSH, "read after its pool was reset"),
		"read after its pool was reset");
	query(4, false);
	VkRelease(queries[1]);
	queries[1] = nullptr;
	for (u32 frame = 0; frame < 2 * GFXVK_FRAMES + 1; frame++)
		CHECK(VkSwapChainPresent(GfxVk_EngineSwapChain(), 0) == 0, "present: %s", gfxVk.error);
	visible(QueryCount(immediate, queries[4], DONOTFLUSH, "again after reset"), "again after reset");

	VkSetRenderTargets(immediate, 0, nullptr, nullptr);
	for (ID3D11Query *q : queries)
		if (q)
			VkRelease(q);
	VkRelease(depthTest);
	Release(&scene);
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		VkSwapChainPresent(GfxVk_EngineSwapChain(), 0);
	for (u32 type = 0; type < GFXVK_OBJECT_TYPES; type++)
		CHECK(GfxVkObjects_Live((GfxVkObjectType)type) == 0, "%u objects of type %u still live",
			GfxVkObjects_Live((GfxVkObjectType)type), type);
	GfxVk_Shutdown();
	if (s_failures)
		printf("%d failure(s)\n", s_failures);
	else
		printf("engine occlusion: ok%s\n", precise ? "" : " (counts not precise on this device: checked > 0)");
	return s_failures ? 1 : 0;
}

// A dynamic buffer given new memory by Map(WRITE_DISCARD) while it is bound: Direct3D's draws after it see the new
// contents through the same binding (the engine binds dx.precompiledConstantBuffer once and maps it for every model
// piece). Then a constant buffer left bound, not mapped again, over frames: its contents stay. And a dynamic vertex
// buffer discarded while bound: the draw after it uses the new vertices.
static void ReadBack(ID3D11DeviceContext *immediate, Scene *s, void (*check)(const u8 *, u32, void *), void *user)
{
	GfxVkCmd_CopyResource(VkImmediateList(), VkResource(s->staging), VkResource(s->target));
	D3D11_MAPPED_SUBRESOURCE mapped = {};
	CHECK(VkMap(immediate, s->staging, 0, MAP_READ, &mapped) >= 0 && mapped.pData, "Map READ");
	if (mapped.pData)
		check((const u8 *)mapped.pData, mapped.RowPitch, user);
	VkUnmap(immediate, s->staging, 0);
}

static int Rename()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	if (!GfxVk_Init(&parms) || !GfxVk_CreateImmediateContext())
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	ID3D11DeviceContext *immediate = reinterpret_cast<ID3D11DeviceContext *>(&gfxVkImmediateContext);
	Scene scene = {};
	CHECK(Create(&scene), "creating the scene: %s", gfxVk.error);
	const float clear[4] = {0, 0, 0, 0};
	const D3D11_RECT left = {0, 0, SIZE / 2, SIZE}, right = {SIZE / 2, 0, SIZE, SIZE};

	// bound first, then mapped twice with a draw after each
	GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(scene.targetView), clear);
	Bind(immediate, &scene, true);
	Constants(immediate, &scene, 1, 0);
	VkSetScissorRects(immediate, 1, &left);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	Constants(immediate, &scene, 0, 1);
	VkSetScissorRects(immediate, 1, &right);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	ReadBack(immediate, &scene, [](const u8 *p, u32 pitch, void *) {
		CheckPixel(p, pitch, 5, 5, 255, 0, 64, 255, "the first map's draw");
		CheckPixel(p, pitch, SIZE - 5, 5, 0, 255, 64, 255, "the second map's draw");
	}, nullptr);

	// mapped once, then drawn in later frames without another map or bind; meanwhile another constant buffer is
	// mapped every frame, so the frames' upload memory where the first one's contents were is written over
	D3D11_BUFFER_DESC c = {16, (D3D11_USAGE)USAGE_DYNAMIC, BIND_CONSTANT_BUFFER, CPU_ACCESS_WRITE, 0, 0};
	ID3D11Buffer *other = nullptr;
	CHECK(VkCreateBuffer(&c, nullptr, &other) >= 0, "another constant buffer");
	auto scribble = [&]() {
		for (u32 i = 0; i < 8; i++)
		{
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (VkMap(immediate, other, 0, MAP_WRITE_DISCARD, &mapped) >= 0 && mapped.pData)
				memset(mapped.pData, 0, 16);
			VkUnmap(immediate, other, 0);
		}
	};
	Constants(immediate, &scene, 1, 1);
	for (u32 frame = 0; frame < 2 * GFXVK_FRAMES + 1; frame++)
	{
		CHECK(VkSwapChainPresent(GfxVk_EngineSwapChain(), 0) == 0, "present: %s", gfxVk.error);
		scribble();
	}
	GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(scene.targetView), clear);
	VkSetScissorRects(immediate, 1, &left);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	ReadBack(immediate, &scene, [](const u8 *p, u32 pitch, void *) {
		CheckPixel(p, pitch, 5, 5, 255, 255, 64, 255, "frames after its map, still bound");
	}, nullptr);
	// bound again in a later frame (its contents from the shadow)
	for (u32 frame = 0; frame < 2 * GFXVK_FRAMES + 1; frame++)
	{
		CHECK(VkSwapChainPresent(GfxVk_EngineSwapChain(), 0) == 0, "present: %s", gfxVk.error);
		scribble();
	}
	VkSetConstantBuffers(immediate, GFXVK_PS, 0, 1, nullptr);
	ID3D11Buffer *none = nullptr;
	VkSetConstantBuffers(immediate, GFXVK_PS, 0, 1, &none);
	VkSetConstantBuffers(immediate, GFXVK_PS, 0, 1, &scene.constants);
	GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(scene.targetView), clear);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	ReadBack(immediate, &scene, [](const u8 *p, u32 pitch, void *) {
		CheckPixel(p, pitch, 5, 5, 255, 255, 64, 255, "bound again frames after its map");
	}, nullptr);

	// two contexts mapping the same constant buffer at once (the engine's workers map the shared constant buffers on
	// their own deferred contexts): each draws with its own contents. The worker's map is open while the immediate
	// context maps and unmaps the buffer, and the immediate context binds it after the worker's unmap.
	ID3D11DeviceContext *worker = nullptr;
	CHECK(VkCreateDeferredContext(0, &worker) >= 0 && worker, "a deferred context");
	GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(scene.targetView), clear);
	Bind(worker, &scene, true);
	D3D11_MAPPED_SUBRESOURCE workerMap = {};
	CHECK(VkMap(worker, scene.constants, 0, MAP_WRITE_DISCARD, &workerMap) >= 0 && workerMap.pData, "the worker's map");
	const float green[4] = {0, 1, 0, 1};
	if (workerMap.pData)
		memcpy(workerMap.pData, green, sizeof(green));
	Constants(immediate, &scene, 1, 0);
	VkUnmap(worker, scene.constants, 0);
	Bind(immediate, &scene, true);  // bound after the worker's map: the immediate context's own contents still
	VkSetScissorRects(worker, 1, &right);
	GfxVkCmd_Draw(VkList(worker), 3, 1, 0, 0);
	VkSetScissorRects(immediate, 1, &left);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	ID3D11CommandList *workerList = nullptr;
	CHECK(VkFinishCommandList(worker, 0, &workerList) >= 0 && workerList, "FinishCommandList");
	VkExecuteCommandList(immediate, workerList, 0);
	VkRelease(workerList);
	ReadBack(immediate, &scene, [](const u8 *p, u32 pitch, void *) {
		CheckPixel(p, pitch, 5, 5, 255, 0, 64, 255, "the immediate context's contents");
		CheckPixel(p, pitch, SIZE - 5, 5, 0, 255, 64, 255, "the worker's contents");
	}, nullptr);
	VkRelease(worker);
	Bind(immediate, &scene, true);  // the executed list left the immediate context's state cleared

	// a dynamic vertex buffer: the full-screen triangle, then one off screen, discarded while bound
	D3D11_BUFFER_DESC b = {3 * sizeof(Vertex), (D3D11_USAGE)USAGE_DYNAMIC, BIND_VERTEX_BUFFER, CPU_ACCESS_WRITE, 0, 0};
	ID3D11Buffer *dynamic = nullptr;
	CHECK(VkCreateBuffer(&b, nullptr, &dynamic) >= 0, "a dynamic vertex buffer");
	const Vertex onScreen[3] = {{{-1, -1, 0, 1}, {1, 1, 1, 1}}, {{-1, 3, 0, 1}, {1, 1, 1, 1}}, {{3, -1, 0, 1}, {1, 1, 1, 1}}};
	const Vertex offScreen[3] = {{{2, 2, 0, 1}, {1, 1, 1, 1}}, {{2, 3, 0, 1}, {1, 1, 1, 1}}, {{3, 2, 0, 1}, {1, 1, 1, 1}}};
	auto fill = [&](const Vertex *v) {
		D3D11_MAPPED_SUBRESOURCE mapped = {};
		CHECK(VkMap(immediate, dynamic, 0, MAP_WRITE_DISCARD, &mapped) >= 0 && mapped.pData, "Map of the vertices");
		if (mapped.pData)
			memcpy(mapped.pData, v, 3 * sizeof(Vertex));
		VkUnmap(immediate, dynamic, 0);
	};
	fill(offScreen);
	GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(scene.targetView), clear);
	Constants(immediate, &scene, 1, 0);
	const unsigned int stride = sizeof(Vertex), offset = 0;
	VkSetVertexBuffers(immediate, 0, 1, &dynamic, &stride, &offset);
	VkSetScissorRects(immediate, 1, &left);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	fill(onScreen);
	VkSetScissorRects(immediate, 1, &right);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	ReadBack(immediate, &scene, [](const u8 *p, u32 pitch, void *) {
		CheckPixel(p, pitch, 5, 5, 0, 0, 0, 0, "the off-screen vertices");
		CheckPixel(p, pitch, SIZE - 5, 5, 255, 0, 64, 255, "the vertices of the second map");
	}, nullptr);

	VkSetRenderTargets(immediate, 0, nullptr, nullptr);
	VkSetVertexBuffers(immediate, 0, 1, &none, &stride, &offset);
	VkRelease(dynamic);
	VkRelease(other);
	Release(&scene);
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		VkSwapChainPresent(GfxVk_EngineSwapChain(), 0);
	for (u32 type = 0; type < GFXVK_OBJECT_TYPES; type++)
		CHECK(GfxVkObjects_Live((GfxVkObjectType)type) == 0, "%u objects of type %u still live",
			GfxVkObjects_Live((GfxVkObjectType)type), type);
	GfxVk_Shutdown();
	printf(s_failures ? "%d failure(s)\n" : "engine rename: ok\n", s_failures);
	return s_failures ? 1 : 0;
}

// A pixel shader's depth, as Direct3D treats it: oDepth clamped to the viewport's depth range; oDepthLE / oDepthGE
// clamped to the interpolated depth when on the wrong side of it; and primitives still clipped at the far plane while
// the rasterizer state's DepthClipEnable is on (not when it is off: clamped instead). Each draw covers the right
// half under an occlusion query and a depth test against a cleared depth, so its count says which depth it had. The
// viewport's depth range is [0.2, 0.6]; the triangle's z is 0 (interpolated depth 0.2), 0.5 (0.4) or 1.5 (past the
// far plane).
static int Depth()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	if (!GfxVk_Init(&parms) || !GfxVk_CreateImmediateContext())
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	ID3D11DeviceContext *immediate = reinterpret_cast<ID3D11DeviceContext *>(&gfxVkImmediateContext);
	Scene scene = {};
	CHECK(Create(&scene), "creating the scene: %s", gfxVk.error);
	enum { QUERY_OCCLUSION = 1, COMPARISON_LESS = 2, COMPARISON_GREATER = 5 };
	ID3D11DepthStencilState *less = nullptr, *greater = nullptr;
	D3D11_DEPTH_STENCIL_DESC d = {};
	d.DepthEnable = 1;
	d.DepthFunc = COMPARISON_LESS;
	CHECK(VkCreateDepthStencilState(&d, &less) >= 0, "the LESS state");
	d.DepthFunc = COMPARISON_GREATER;
	CHECK(VkCreateDepthStencilState(&d, &greater) >= 0, "the GREATER state");
	D3D11_RASTERIZER_DESC r = {};
	r.FillMode = FILL_SOLID;
	r.CullMode = CULL_NONE;
	r.ScissorEnable = 1;
	ID3D11RasterizerState *unclipped = nullptr;
	CHECK(VkCreateRasterizerState(&r, &unclipped) >= 0, "the rasterizer state without depth clip");
	void *shaders[3] = {};
	CHECK(VkCreateShader(GFXVK_PS, depthPixelShader, sizeof(depthPixelShader), &shaders[0]) >= 0, "oDepth");
	CHECK(VkCreateShader(GFXVK_PS, depthGreaterPixelShader, sizeof(depthGreaterPixelShader), &shaders[1]) >= 0,
		"oDepthGE");
	CHECK(VkCreateShader(GFXVK_PS, depthLessPixelShader, sizeof(depthLessPixelShader), &shaders[2]) >= 0, "oDepthLE");
	ID3D11Buffer *triangles[2] = {};  // z 0.5, z 1.5
	for (u32 i = 0; i < 2; i++)
	{
		const float z = i ? 1.5f : 0.5f;
		const Vertex vertices[3] = {
			{{-1, -1, z, 1}, {1, 1, 1, 1}}, {{-1, 3, z, 1}, {1, 1, 1, 1}}, {{3, -1, z, 1}, {1, 1, 1, 1}}};
		D3D11_BUFFER_DESC b = {sizeof(vertices), (D3D11_USAGE)USAGE_IMMUTABLE, BIND_VERTEX_BUFFER, 0, 0, 0};
		D3D11_SUBRESOURCE_DATA data = {vertices, 0, 0};
		CHECK(VkCreateBuffer(&b, &data, &triangles[i]) >= 0, "a triangle at z %g", z);
	}
	D3D11_QUERY_DESC q = {QUERY_OCCLUSION, 0};
	ID3D11Query *query = nullptr;
	CHECK(VkCreateQuery(&q, &query) >= 0, "the occlusion query");

	const bool precise = gfxVk.enabled.occlusionQueryPrecise;
	// shader: 0..2 one of the depth shaders, -1 the scene's (interpolated depth); clear: the depth tested against;
	// triangle: -1 the scene's (z 0), 0 z 0.5, 1 z 1.5
	auto count = [&](int shader, float depth, float clear, ID3D11DepthStencilState *test, int triangle, bool clip) {
		GfxVkCmd_ClearDepthStencil(VkImmediateList(), VkViewOf(scene.depthView), 1, clear, 0);
		Constants(immediate, &scene, depth, 0);
		Bind(immediate, &scene, true, test);
		const D3D11_VIEWPORT viewport = {0, 0, SIZE, SIZE, 0.2f, 0.6f};
		VkSetViewports(immediate, 1, &viewport);
		if (!clip)
			GfxVkCmd_SetRasterizer(VkList(immediate), VkObject<GfxVkRasterizerObject>(unclipped,
				GFXVK_OBJECT_RASTERIZER));
		if (shader >= 0)
			GfxVkCmd_SetShader(VkList(immediate), GFXVK_PS, VkShaderOf(shaders[shader]));
		if (triangle >= 0)
		{
			const unsigned int stride = sizeof(Vertex), offset = 0;
			VkSetVertexBuffers(immediate, 0, 1, &triangles[triangle], &stride, &offset);
		}
		VkBeginQuery(immediate, query);
		GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
		GfxVkCmd_EndQuery(VkList(immediate), VkObject<GfxVkQueryObject>(query, GFXVK_OBJECT_QUERY));
		u64 samples = ~0ull;
		CHECK(VkGetData(immediate, query, &samples, sizeof(samples), 0) == 0, "GetData");
		return samples;
	};
	const u64 full = 32 * 64;
	auto expect = [&](u64 samples, bool visible, const char *what) {
		CHECK(visible ? (precise ? samples == full : samples > 0) : samples == 0, "%s: %llu samples, expected %s",
			what, (unsigned long long)samples, visible ? "all" : "none");
	};
	// oDepth 0.9 is clamped to 0.6: in front of 0.7; -0.5 to 0.2: behind 0.1 (GREATER passes), not in front of it
	expect(count(0, 0.9f, 0.7f, less, -1, true), true, "oDepth 0.9 against LESS 0.7 (clamped to 0.6)");
	expect(count(0, 0.5f, 0.45f, less, -1, true), false, "oDepth 0.5 against LESS 0.45 (inside the range)");
	expect(count(0, -0.5f, 0.1f, greater, -1, true), true, "oDepth -0.5 against GREATER 0.1 (clamped to 0.2)");
	// at an interpolated 0.4: oDepthLE 0.5 becomes 0.4, in front of 0.45; 0.3 stays 0.3, not GREATER than 0.35
	expect(count(2, 0.5f, 0.45f, less, 0, true), true, "oDepthLE 0.5 against LESS 0.45 (clamped to 0.4)");
	expect(count(2, 0.3f, 0.35f, greater, 0, true), false, "oDepthLE 0.3 against GREATER 0.35");
	// oDepthGE 0.3 becomes 0.4, past 0.35; 0.5 stays 0.5, not in front of 0.45
	expect(count(1, 0.3f, 0.35f, greater, 0, true), true, "oDepthGE 0.3 against GREATER 0.35 (clamped to 0.4)");
	expect(count(1, 0.5f, 0.45f, less, 0, true), false, "oDepthGE 0.5 against LESS 0.45");
	// past the far plane: clipped with DepthClipEnable, else clamped to 0.6 (in front of 0.7)
	expect(count(-1, 1, 0.7f, less, 1, true), false, "a triangle past the far plane, clipped");
	expect(count(-1, 1, 0.7f, less, 1, false), true, "a triangle past the far plane, depth clip off");

	VkSetRenderTargets(immediate, 0, nullptr, nullptr);
	VkRelease(query);
	for (ID3D11Buffer *triangle : triangles)
		VkRelease(triangle);
	for (void *shader : shaders)
		VkRelease(shader);
	VkRelease(unclipped);
	VkRelease(less);
	VkRelease(greater);
	Release(&scene);
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		VkSwapChainPresent(GfxVk_EngineSwapChain(), 0);
	for (u32 type = 0; type < GFXVK_OBJECT_TYPES; type++)
		CHECK(GfxVkObjects_Live((GfxVkObjectType)type) == 0, "%u objects of type %u still live",
			GfxVkObjects_Live((GfxVkObjectType)type), type);
	const bool clipControl = gfxVk.depthClipControl;
	GfxVk_Shutdown();
	if (s_failures)
		printf("%d failure(s)\n", s_failures);
	else
		printf("engine depth: ok%s\n", clipControl ? "" : " (no VK_EXT_depth_clip_enable on this device)");
	return s_failures ? 1 : 0;
}

// Zone loading: threads that make and free buffers with initial data (each upload retires a staging buffer) while the
// render thread draws and presents. A frame's retired list and upload ring are shared by them all.
static int Loading()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	if (!GfxVk_Init(&parms) || !GfxVk_CreateImmediateContext())
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	ID3D11DeviceContext *immediate = reinterpret_cast<ID3D11DeviceContext *>(&gfxVkImmediateContext);
	Scene scene = {};
	CHECK(Create(&scene), "creating the scene: %s", gfxVk.error);
	// an upload keeps no memory but the buffer's own, without a frame to free its staging copy
	{
		static u8 contents[1 << 20];
		D3D11_BUFFER_DESC b = {sizeof(contents), (D3D11_USAGE)USAGE_IMMUTABLE, BIND_VERTEX_BUFFER, 0, 0, 0};
		D3D11_SUBRESOURCE_DATA data = {contents, 0, 0};
		const u64 before = GfxVkMemory_BytesInUse();
		ID3D11Buffer *buffer = nullptr;
		CHECK(VkCreateBuffer(&b, &data, &buffer) >= 0, "a buffer of 1 MB");
		const u64 used = GfxVkMemory_BytesInUse() - before;
		CHECK(used < sizeof(contents) * 3 / 2, "a buffer of 1 MB keeps %llu bytes", (unsigned long long)used);
		VkRelease(buffer);
	}
	std::atomic<bool> stop{false};
	std::atomic<int> made{0}, failed{0};
	auto load = [&] {
		Vertex vertices[3] = {};
		D3D11_BUFFER_DESC b = {sizeof(vertices), (D3D11_USAGE)USAGE_IMMUTABLE, BIND_VERTEX_BUFFER, 0, 0, 0};
		D3D11_SUBRESOURCE_DATA data = {vertices, 0, 0};
		while (!stop)
		{
			ID3D11Buffer *buffers[100] = {};
			for (ID3D11Buffer *&buffer : buffers)
				failed += VkCreateBuffer(&b, &data, &buffer) < 0;
			for (ID3D11Buffer *buffer : buffers)
				if (buffer)
					VkRelease(buffer);
			made += 100;
		}
	};
	std::thread threads[2] = {std::thread(load), std::thread(load)};
	int frames = 0;
	for (; frames < 200 || (made < 20000 && frames < 20000); frames++)
	{
		Constants(immediate, &scene, 1, 0);
		Bind(immediate, &scene, true, nullptr);
		GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
		VkSwapChainPresent(GfxVk_EngineSwapChain(), 0);
	}
	stop = true;
	for (std::thread &thread : threads)
		thread.join();
	CHECK(failed == 0, "%d buffers not made: %s", failed.load(), gfxVk.error);
	VkSetRenderTargets(immediate, 0, nullptr, nullptr);
	Release(&scene);
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		VkSwapChainPresent(GfxVk_EngineSwapChain(), 0);
	for (u32 type = 0; type < GFXVK_OBJECT_TYPES; type++)
		CHECK(GfxVkObjects_Live((GfxVkObjectType)type) == 0, "%u objects of type %u still live",
			GfxVkObjects_Live((GfxVkObjectType)type), type);
	GfxVk_Shutdown();
	if (s_failures)
		printf("%d failure(s)\n", s_failures);
	else
		printf("engine loading: ok (%d buffers over %d frames)\n", made.load(), frames);
	return s_failures ? 1 : 0;
}

// Render targets as Direct3D treats them: a clear converts its colour to the view's format (an sRGB view of a
// typeless texture: 0.5 is stored as 188), a slot left unbound below a bound one drops what the shader writes there
// without moving the others, and a bound target the pixel shader has no output for keeps its contents. And an unbound texture slot
// reads 0 whatever kind of texture the shader declares there.
static int Targets()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	if (!GfxVk_Init(&parms) || !GfxVk_CreateImmediateContext())
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	ID3D11DeviceContext *immediate = reinterpret_cast<ID3D11DeviceContext *>(&gfxVkImmediateContext);
	Scene scene = {};
	CHECK(Create(&scene), "creating the scene: %s", gfxVk.error);
	D3D11_TEXTURE2D_DESC t = {};
	t.Width = t.Height = SIZE;
	t.MipLevels = t.ArraySize = 1;
	t.Format = (DXGI_FORMAT)(FORMAT_R8G8B8A8_UNORM - 1);  // R8G8B8A8_TYPELESS
	t.SampleDesc.Count = 1;
	t.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
	void *typeless = nullptr;
	CHECK(VkCreateTexture2D(&t, nullptr, &typeless) >= 0, "a typeless target");
	ID3D11RenderTargetView *srgb = nullptr;
	D3D11_RENDER_TARGET_VIEW_DESC rv = {};
	rv.Format = (DXGI_FORMAT)(FORMAT_R8G8B8A8_UNORM + 1);  // R8G8B8A8_UNORM_SRGB
	rv.ViewDimension = 4;  // D3D11_RTV_DIMENSION_TEXTURE2D
	CHECK(VkCreateRenderTargetView(typeless, &rv, &srgb) >= 0, "its sRGB view");

	const float half[4] = {0.5f, 0, 1, 0.5f}, black[4] = {0, 0, 0, 0};
	void *target = scene.target;
	auto check = [&](void *texture, u8 r, u8 g, u8 b, u8 a, const char *what) {
		scene.target = texture;
		struct { u8 rgba[4]; const char *what; } expected = {{r, g, b, a}, what};
		ReadBack(immediate, &scene, [](const u8 *p, u32 pitch, void *user) {
			const auto *e = (const decltype(expected) *)user;
			CheckPixel(p, pitch, 5, 5, e->rgba[0], e->rgba[1], e->rgba[2], e->rgba[3], e->what);
			CheckPixel(p, pitch, SIZE - 1, SIZE - 1, e->rgba[0], e->rgba[1], e->rgba[2], e->rgba[3], e->what);
		}, &expected);
		scene.target = target;
	};
	GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(srgb), half);
	check(typeless, 188, 0, 255, 128, "an sRGB view's clear");

	// slot 0 unbound, slot 1 bound: the shader's one output goes nowhere
	GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(scene.targetView), black);
	Constants(immediate, &scene, 1, 0);
	Bind(immediate, &scene, false);
	ID3D11RenderTargetView *hole[2] = {nullptr, scene.targetView};
	VkSetRenderTargets(immediate, 2, hole, scene.depthView);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	check(target, 0, 0, 0, 0, "the target after an unbound slot");

	// both bound: slot 0 drawn, slot 1 kept
	Bind(immediate, &scene, false);
	ID3D11RenderTargetView *both[2] = {scene.targetView, srgb};
	VkSetRenderTargets(immediate, 2, both, scene.depthView);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	check(target, 255, 0, 64, 255, "the target the shader writes");
	check(typeless, 188, 0, 255, 128, "the target the shader has no output for");

	// a shader that declares a cube texture, with nothing bound in its slot, reads 0 there
	void *cubeShader = nullptr;
	CHECK(VkCreateShader(GFXVK_PS, cubePixelShader, sizeof(cubePixelShader), &cubeShader) >= 0, "the cube shader");
	Bind(immediate, &scene, false);
	GfxVkCmd_SetShader(VkImmediateList(), GFXVK_PS, VkShaderOf(cubeShader));
	ID3D11ShaderResourceView *noTexture = nullptr;
	VkSetShaderResources(immediate, GFXVK_PS, 0, 1, &noTexture);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	check(target, 255, 0, 0, 255, "an unbound cube texture");

	// SV_InstanceID counts from 0 whatever the first instance, and a discarded pixel is not drawn
	void *instanceShader = nullptr, *discardShader = nullptr;
	CHECK(VkCreateShader(GFXVK_VS, instanceVertexShader, sizeof(instanceVertexShader), &instanceShader) >= 0
		&& VkCreateShader(GFXVK_PS, discardPixelShader, sizeof(discardPixelShader), &discardShader) >= 0, "shaders");
	Constants(immediate, &scene, 1, 0);
	Bind(immediate, &scene, false);
	GfxVkCmd_SetShader(VkImmediateList(), GFXVK_VS, VkShaderOf(instanceShader));
	GfxVkCmd_SetShader(VkImmediateList(), GFXVK_PS, VkShaderOf(discardShader));
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 5);
	check(target, 0, 255, 255, 255, "instance 0 of a draw from instance 5");
	GfxVkCmd_ClearColor(VkImmediateList(), VkViewOf(scene.targetView), black);
	Constants(immediate, &scene, 1, 1);
	GfxVkCmd_Draw(VkList(immediate), 3, 2, 0, 0);
	check(target, 0, 0, 0, 0, "a discarded draw");

	// a typeless texture with an unordered access view and an sRGB view of it
	enum { BIND_UNORDERED_ACCESS = 0x80, FORMAT_R32G8X24_TYPELESS = 19, FORMAT_D32_FLOAT_S8X24_UINT = 20,
		FORMAT_R32_FLOAT_X8X24_TYPELESS = 21, SRV_DIMENSION_TEXTURE2D = 4 };
	void *storage = nullptr;
	t.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
	CHECK(VkCreateTexture2D(&t, nullptr, &storage) >= 0, "a typeless storage texture");
	D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
	sv.Format = (DXGI_FORMAT)(FORMAT_R8G8B8A8_UNORM + 1);
	sv.ViewDimension = SRV_DIMENSION_TEXTURE2D;
	sv.raw[1] = 1;
	ID3D11ShaderResourceView *srgbRead = nullptr;
	CHECK(VkCreateShaderResourceView(storage, &sv, &srgbRead) >= 0, "its sRGB view");

	// Release answers what Direct3D's does: a view keeps its buffer alive without counting, so the buffer's last
	// release answers 0 (R_ReleaseBuffer takes the buffer off the tracked memory only then) and the view still works
	enum { BIND_INDEX_BUFFER = 2, SRV_DIMENSION_BUFFEREX = 11 };
	const u32 words[4] = {};
	D3D11_BUFFER_DESC rawDesc = {sizeof(words), (D3D11_USAGE)USAGE_IMMUTABLE, BIND_INDEX_BUFFER | BIND_SHADER_RESOURCE, 0,
		0x20, 0};
	D3D11_SUBRESOURCE_DATA rawData = {words, 0, 0};
	ID3D11Buffer *raw = nullptr;
	ID3D11ShaderResourceView *rawView = nullptr;
	CHECK(VkCreateBuffer(&rawDesc, &rawData, &raw) >= 0, "a raw buffer");
	D3D11_SHADER_RESOURCE_VIEW_DESC rawViewDesc = {};
	rawViewDesc.Format = (DXGI_FORMAT)39;  // R32_TYPELESS
	rawViewDesc.ViewDimension = SRV_DIMENSION_BUFFEREX;
	rawViewDesc.raw[1] = 4;
	rawViewDesc.raw[2] = 1;
	CHECK(VkCreateShaderResourceView(raw, &rawViewDesc, &rawView) >= 0, "its view");
	const u32 buffersLive = GfxVkObjects_Live(GFXVK_OBJECT_BUFFER);
	CHECK(VkRelease(raw) == 0, "a buffer's last release with a view of it left");
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		VkSwapChainPresent(GfxVk_EngineSwapChain(), 0);
	CHECK(GfxVkObjects_Live(GFXVK_OBJECT_BUFFER) == buffersLive, "the buffer went before its view");
	CHECK(VkRelease(rawView) == 0, "the view's release");
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		VkSwapChainPresent(GfxVk_EngineSwapChain(), 0);
	CHECK(GfxVkObjects_Live(GFXVK_OBJECT_BUFFER) == buffersLive - 1, "the buffer outlived its view");

	// a depth buffer copied into a texture that is never a depth target, and read there
	void *depthSource = nullptr, *depthCopy = nullptr;
	t.Format = (DXGI_FORMAT)FORMAT_R32G8X24_TYPELESS;
	t.BindFlags = BIND_DEPTH_STENCIL;
	CHECK(VkCreateTexture2D(&t, nullptr, &depthSource) >= 0, "a depth buffer");
	t.BindFlags = BIND_SHADER_RESOURCE;
	CHECK(VkCreateTexture2D(&t, nullptr, &depthCopy) >= 0, "its copy");
	D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
	dv.Format = (DXGI_FORMAT)FORMAT_D32_FLOAT_S8X24_UINT;
	dv.ViewDimension = DSV_DIMENSION_TEXTURE2D;
	ID3D11DepthStencilView *depthView = nullptr;
	CHECK(VkCreateDepthStencilView(depthSource, &dv, &depthView) >= 0, "its view");
	sv.Format = (DXGI_FORMAT)FORMAT_R32_FLOAT_X8X24_TYPELESS;
	ID3D11ShaderResourceView *depthRead = nullptr;
	CHECK(VkCreateShaderResourceView(depthCopy, &sv, &depthRead) >= 0, "the copy's view");
	GfxVkCmd_ClearDepthStencil(VkImmediateList(), VkViewOf(depthView), 3, 0.25f, 7);
	GfxVkCmd_CopyResource(VkImmediateList(), VkResource(depthCopy), VkResource(depthSource));
	Constants(immediate, &scene, 0, 0);
	Bind(immediate, &scene, false);
	VkSetShaderResources(immediate, GFXVK_PS, 0, 1, &depthRead);
	GfxVkCmd_Draw(VkList(immediate), 3, 1, 0, 0);
	check(target, 64, 0, 0, 255, "a copied depth buffer read");
	Bind(immediate, &scene, false);

	VkSetRenderTargets(immediate, 0, nullptr, nullptr);
	void *made[] = {instanceShader, discardShader, srgbRead, storage, depthRead, depthView, depthCopy, depthSource};
	for (void *object : made)
		VkRelease(object);
	VkRelease(cubeShader);
	VkRelease(srgb);
	VkRelease(typeless);
	Release(&scene);
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		VkSwapChainPresent(GfxVk_EngineSwapChain(), 0);
	GfxVk_Shutdown();
	printf(s_failures ? "%d failure(s)\n" : "engine targets: ok\n", s_failures);
	return s_failures ? 1 : 0;
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "targets"))
		return Targets();
	if (argc > 1 && !strcmp(argv[1], "loading"))
		return Loading();
	if (argc > 1 && !strcmp(argv[1], "depth"))
		return Depth();
	if (argc > 1 && !strcmp(argv[1], "rename"))
		return Rename();
	if (argc > 1 && !strcmp(argv[1], "occlusion"))
		return Occlusion();
	if (argc > 1 && !strcmp(argv[1], "tessellation"))
		return Tessellation();
	if (argc > 1 && !strcmp(argv[1], "compute"))
		return Compute();
	if (argc > 1 && !strcmp(argv[1], "swapchain"))
		return SwapChain();
	GfxVkInitParms parms = {};
	parms.validation = true;
	if (!GfxVk_Init(&parms) || !GfxVk_CreateImmediateContext())
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	gfxVkStrayCall = CountStray;
	const u64 baseline = GfxVkMemory_BytesInUse();

	Scene scene = {};
	CHECK(Create(&scene), "creating the scene: %s", gfxVk.error);
	ID3D11DeviceContext *deferred = nullptr;
	CHECK(VkCreateDeferredContext(0, &deferred) >= 0 && deferred, "CreateDeferredContext");
	if (s_failures)
	{
		printf("%d failure(s)\n", s_failures);
		return 1;
	}
	for (u32 frame = 0; frame < 3 * GFXVK_FRAMES; frame++)
		Frame(&scene, deferred, frame);

	// Direct3D's IUnknown through an object's table: AddRef and Release count, anything else is reported
	typedef unsigned long (*Counting)(void *);
	void *const *table = *(void *const *const *)scene.vertices;
	CHECK(((Counting)table[1])(scene.vertices) == 2, "AddRef through the table");
	CHECK(((Counting)table[2])(scene.vertices) == 1, "Release through the table");
	typedef long (*Call)(void *);
	CHECK(((Call)table[7])(scene.vertices) == (long)(int)0x80004001 && s_strays == 1 && s_straySlot == 7,
		"a Direct3D call through the table reported (%u, slot %u)", s_strays, s_straySlot);
	// a pointer that isn't the renderer's
	void *const foreignTable[3] = {};
	const void *foreign = foreignTable;
	CHECK(VkRelease(&foreign) == 0 && s_strays == 2 && s_straySlot == 2, "Release of a foreign pointer reported");
	// the singletons aren't counted; a deferred context is freed by its Release
	CHECK(VkAddRef(GfxVk_EngineDevice()) == 1 && VkRelease(GfxVk_EngineDevice()) == 1, "the device is not counted");
	CHECK(VkRelease(deferred) == 0, "the deferred context's Release");

	// one pipeline per rasterizer state; they go with their shaders
	CHECK(GfxVkPipelines_Count() == 2, "pipelines: %u, expected 2", GfxVkPipelines_Count());
	VkSetRenderTargets(reinterpret_cast<ID3D11DeviceContext *>(&gfxVkImmediateContext), 0, nullptr, nullptr);
	Release(&scene);
	// a view's texture is released when the view is destroyed, a frame's worth later: two rounds
	for (u32 frame = 0; frame < 4 * GFXVK_FRAMES; frame++)
		CHECK(VkSwapChainPresent(GfxVk_EngineSwapChain(), 0) == 0, "present: %s", gfxVk.error);
	for (u32 type = 0; type < GFXVK_OBJECT_TYPES; type++)
		CHECK(GfxVkObjects_Live((GfxVkObjectType)type) == 0, "%u objects of type %u still live",
			GfxVkObjects_Live((GfxVkObjectType)type), type);
	CHECK(GfxVkPipelines_Count() == 0, "pipelines left after their shaders: %u", GfxVkPipelines_Count());
	const u64 after = GfxVkMemory_BytesInUse();
	CHECK(after == baseline, "memory in use after everything was released: %llu, at the start %llu",
		(unsigned long long)after, (unsigned long long)baseline);

	GfxVk_Shutdown();
	printf(s_failures ? "%d failure(s)\n" : "engine: ok\n", s_failures);
	return s_failures ? 1 : 0;
}
