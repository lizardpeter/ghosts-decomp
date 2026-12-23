// Tests of the enhanced build's Vulkan device layer (enhanced/gfx_vk) on a real Vulkan implementation: the software
// driver in CI, any GPU elsewhere. tests/vulkan/run.py builds and runs it under the Khronos validation layer and
// fails on any validation message.
//
//   offscreen:  a compute dispatch fills a texture and a buffer; three draws with different constants, depth and
//               blend states read that texture; the result is read back and compared pixel for pixel. It checks
//               Direct3D's conventions hold (clip-space y up, clockwise front faces), that state is taken from what
//               is bound at the draw, that a second frame builds no new pipeline, and that freed memory comes back.
//   objects:    the objects in the engine's Direct3D slots and the contexts' command lists (vk_objects.h,
//               vk_cmdlist.h): buffers created with data, copied and read back; dynamic buffers renamed on discard
//               and their copies reused once the GPU is done; constant buffers in the upload ring; textures with
//               data, updated in part, cleared through a render target view of one mip, copied into a staging texture
//               and read back after a wait in mid-frame; a worker's list executed on the immediate one; released
//               objects destroyed once their frame has finished.
//   swapchain:  a swap chain on a headless surface: frames are acquired and presented, V-Sync off picks the
//               immediate mode where the surface has it, and a resize makes a working swap chain again.
#include <stdio.h>
#include <string.h>

#include "gfx_device.h"
#include "vk_cmdlist.h"
#include "vk_platform.h"

#include "test.vert.h"
#include "test.frag.h"
#include "test.comp.h"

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

struct Vertex
{
	float position[3];
	float color[4];
};

static void CheckPixel(const u8 *pixels, u32 x, u32 y, u8 r, u8 g, u8 b, u8 a, const char *what)
{
	const u8 *p = pixels + (y * 64 + x) * 4;
	CHECK(p[0] == r && p[1] == g && p[2] == b && p[3] == a, "%s at (%u, %u): got %u %u %u %u, expected %u %u %u %u",
		what, x, y, p[0], p[1], p[2], p[3], r, g, b, a);
}

static int Offscreen()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	if (!GfxVk_Init(&parms))
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	printf("device: %s, Vulkan %u.%u.%u\n", gfxVk.properties.deviceName, VK_API_VERSION_MAJOR(gfxVk.properties.apiVersion),
		VK_API_VERSION_MINOR(gfxVk.properties.apiVersion), VK_API_VERSION_PATCH(gfxVk.properties.apiVersion));
	const u64 baseline = GfxVkMemory_BytesInUse();

	GfxVkImage target, depth, texture;
	GfxVkImageParms image = {};
	image.width = image.height = 64;
	image.depth = image.mipLevels = image.arrayLayers = 1;
	image.samples = VK_SAMPLE_COUNT_1_BIT;
	image.format = VK_FORMAT_R8G8B8A8_UNORM;
	image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
		| VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	CHECK(GfxVkImage_Create(&target, &image), "target: %s", gfxVk.error);
	image.format = VK_FORMAT_D32_SFLOAT;
	image.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	CHECK(GfxVkImage_Create(&depth, &image), "depth: %s", gfxVk.error);
	image.width = image.height = 8;
	image.format = VK_FORMAT_R8G8B8A8_UNORM;
	image.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	CHECK(GfxVkImage_Create(&texture, &image), "texture: %s", gfxVk.error);

	GfxVkBuffer input, output, readback;
	CHECK(GfxVkBuffer_Create(&input, 64 * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true), "input: %s", gfxVk.error);
	CHECK(GfxVkBuffer_Create(&output, 64 * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true), "output: %s", gfxVk.error);
	CHECK(GfxVkBuffer_Create(&readback, 64 * 64 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true), "readback: %s",
		gfxVk.error);
	for (u32 i = 0; i < 64; i++)
		((u32 *)input.allocation.mapped)[i] = i * 7;
	memset(output.allocation.mapped, 0xEE, 64 * 4);

	const GfxVkShaderBinding vsBindings[] = {{1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER}};
	const GfxVkShaderBinding psBindings[] = {{1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER},
		{GFXVK_BINDING_SAMPLER + 0, VK_DESCRIPTOR_TYPE_SAMPLER},
		{GFXVK_BINDING_RESOURCE + 100, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE}};
	const GfxVkShaderBinding csBindings[] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER},
		{GFXVK_BINDING_RESOURCE + 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
		{GFXVK_BINDING_UNORDERED + 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE},
		{GFXVK_BINDING_UNORDERED + 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER}};
	GfxVkShader *vs = GfxVkShader_Create(GFXVK_VS, test_vert, sizeof(test_vert) / 4, vsBindings, 1, 0);
	GfxVkShader *ps = GfxVkShader_Create(GFXVK_PS, test_frag, sizeof(test_frag) / 4, psBindings, 3, 0);
	GfxVkShader *cs = GfxVkShader_Create(GFXVK_CS, test_comp, sizeof(test_comp) / 4, csBindings, 4, 0);
	CHECK(vs && ps && cs, "shaders: %s", gfxVk.error);
	if (!vs || !ps || !cs)
		return 1;

	GfxVkVertexLayout layoutDesc = {};
	layoutDesc.attributeCount = 2;
	layoutDesc.attributes[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
	layoutDesc.attributes[1] = {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12};
	layoutDesc.streamCount = 1;
	layoutDesc.streamRate[0] = VK_VERTEX_INPUT_RATE_VERTEX;
	const GfxVkVertexLayout *layout = GfxVkVertexLayout_Create(&layoutDesc);

	const VkColorComponentFlags rgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT
		| VK_COLOR_COMPONENT_A_BIT;
	GfxVkBlendState blendDesc = {};
	for (u32 i = 0; i < GFXVK_MAX_COLOR_TARGETS; i++)
		blendDesc.targets[i].colorWriteMask = rgba;
	const GfxVkBlendState *opaque = GfxVkBlendState_Create(&blendDesc);
	for (u32 i = 0; i < GFXVK_MAX_COLOR_TARGETS; i++)
	{
		blendDesc.targets[i].blendEnable = VK_TRUE;
		blendDesc.targets[i].srcColorBlendFactor = blendDesc.targets[i].dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
		blendDesc.targets[i].srcAlphaBlendFactor = blendDesc.targets[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		blendDesc.targets[i].colorBlendOp = blendDesc.targets[i].alphaBlendOp = VK_BLEND_OP_ADD;
	}
	const GfxVkBlendState *additive = GfxVkBlendState_Create(&blendDesc);
	GfxVkDepthStencilState depthDesc = {};
	depthDesc.depthTest = depthDesc.depthWrite = true;
	depthDesc.depthCompare = VK_COMPARE_OP_LESS;
	const GfxVkDepthStencilState *depthLess = GfxVkDepthStencilState_Create(&depthDesc);
	depthDesc.depthTest = depthDesc.depthWrite = false;
	depthDesc.depthCompare = VK_COMPARE_OP_ALWAYS;
	const GfxVkDepthStencilState *depthOff = GfxVkDepthStencilState_Create(&depthDesc);
	GfxVkRasterizerState rasterDesc = {};
	rasterDesc.polygonMode = VK_POLYGON_MODE_FILL;
	rasterDesc.cullMode = VK_CULL_MODE_BACK_BIT;  // Direct3D's default: clockwise is the front
	rasterDesc.depthClip = true;
	const GfxVkRasterizerState *cullBack = GfxVkRasterizerState_Create(&rasterDesc);

	VkSamplerCreateInfo samplerInfo = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW =
		VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	VkSampler sampler = GfxVkSampler_Create(&samplerInfo);

	// Clockwise on screen with clip-space y up, as the game's geometry is: left half; then the upper half.
	const Vertex vertices[] = {
		{{-1, 1, 0.5f}, {1, 1, 1, 1}}, {{0, 1, 0.5f}, {1, 1, 1, 1}},
		{{0, -1, 0.5f}, {1, 1, 1, 1}}, {{-1, -1, 0.5f}, {1, 1, 1, 1}},
		{{-1, 1, 0.5f}, {1, 1, 1, 1}}, {{1, 1, 0.5f}, {1, 1, 1, 1}},
		{{1, 0, 0.5f}, {1, 1, 1, 1}}, {{-1, 0, 0.5f}, {1, 1, 1, 1}},
	};
	const u16 indices[] = {0, 1, 2, 0, 2, 3};
	const int full[4] = {0, 0, 64, 64};
	const float black[4] = {0, 0, 0, 1};
	const float fill[4] = {1.0f, 0.5f, 0.25f, 1.0f};
	const float noOffset[4] = {0, 0, 0, 0};
	const float shifted[4] = {0.5f, 0, 0.25f, 0};
	const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 0};

	u32 pipelinesAfterFirst = 0;
	for (u32 frameIndex = 0; frameIndex < 3; frameIndex++)
	{
		VkCommandBuffer cmd = GfxVk_BeginFrame();
		GfxDevice device;
		device.Begin(cmd);

		device.SetShader(GFXVK_CS, cs);
		CHECK(device.UploadConstants(1u << GFXVK_CS, 0, fill, sizeof(fill)), "constants: %s", gfxVk.error);
		device.SetBuffer(GFXVK_CS, 0, &input, 0, 0);
		device.SetUnorderedTexture(GFXVK_CS, 0, &texture, VK_NULL_HANDLE);
		device.SetUnorderedBuffer(GFXVK_CS, 1, &output, 0, 0);
		CHECK(device.Dispatch(2, 2, 1), "dispatch: %s", gfxVk.error);

		GfxVkUpload vertexData, indexData;
		CHECK(GfxVkUpload_Alloc(sizeof(vertices), 4, &vertexData) && GfxVkUpload_Alloc(sizeof(indices), 2, &indexData),
			"upload: %s", gfxVk.error);
		memcpy(vertexData.data, vertices, sizeof(vertices));
		memcpy(indexData.data, indices, sizeof(indices));

		device.ClearColor(&target, black);
		device.ClearDepthStencil(&depth, true, 1.0f, false, 0);
		GfxVkImage *targets[1] = {&target};
		device.SetRenderTargets(1, targets, &depth);
		device.SetViewport(full, 0.0f, 1.0f);
		device.SetScissor(full);
		device.SetShader(GFXVK_VS, vs);
		device.SetShader(GFXVK_PS, ps);
		device.SetVertexLayout(layout);
		device.SetTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
		device.SetVertexBuffer(0, vertexData.buffer, vertexData.offset, sizeof(Vertex));
		device.SetIndexBuffer(indexData.buffer, indexData.offset, VK_INDEX_TYPE_UINT16);
		device.SetSampler(GFXVK_PS, 0, sampler);
		device.SetTexture(GFXVK_PS, 100, &texture, VK_NULL_HANDLE);  // what the dispatch just wrote

		// 1: the left half, red, depth 0.5
		device.SetRenderStates(opaque, depthLess, cullBack, 0);
		device.UploadConstants(1u << GFXVK_VS, 1, noOffset, 16);
		device.UploadConstants(1u << GFXVK_PS, 1, red, 16);
		CHECK(device.DrawIndexed(6, 1, 0, 0, 0), "draw 1: %s", gfxVk.error);
		// 2: the same quad moved half a screen right and behind (depth 0.75), green: hidden where 1 is
		device.UploadConstants(1u << GFXVK_VS, 1, shifted, 16);
		device.UploadConstants(1u << GFXVK_PS, 1, green, 16);
		CHECK(device.DrawIndexed(6, 1, 0, 0, 0), "draw 2: %s", gfxVk.error);
		// 3: the upper half, blue added on top, no depth test
		device.SetRenderStates(additive, depthOff, cullBack, 0);
		device.UploadConstants(1u << GFXVK_VS, 1, noOffset, 16);
		device.UploadConstants(1u << GFXVK_PS, 1, blue, 16);
		CHECK(device.DrawIndexed(6, 1, 0, 4, 0), "draw 3: %s", gfxVk.error);

		device.CopyImageToBuffer(&target, &readback);
		device.End();
		CHECK(GfxVk_EndFrame(), "end frame: %s", gfxVk.error);
		vk.DeviceWaitIdle(gfxVk.device);

		const u8 *pixels = (const u8 *)readback.allocation.mapped;
		CheckPixel(pixels, 8, 8, 255, 0, 64, 255, "red + blue, top left");
		CheckPixel(pixels, 8, 56, 255, 0, 0, 255, "red, bottom left");
		CheckPixel(pixels, 40, 8, 0, 128, 64, 255, "green + blue, top middle");
		CheckPixel(pixels, 40, 56, 0, 128, 0, 255, "green, bottom middle");
		CheckPixel(pixels, 24, 56, 255, 0, 0, 255, "red in front of green");
		CheckPixel(pixels, 60, 8, 0, 0, 64, 255, "blue over the clear, top right");
		CheckPixel(pixels, 60, 56, 0, 0, 0, 255, "the clear, bottom right");
		for (u32 i = 0; i < 64; i++)
		{
			const u32 got = ((const u32 *)output.allocation.mapped)[i];
			CHECK(got == i * 7 * 3 + i, "compute output %u: got %u, expected %u", i, got, i * 22);
		}
		CHECK(device.drawCount == 3 && device.dispatchCount == 1, "counts: %u draws, %u dispatches",
			device.drawCount, device.dispatchCount);
		CHECK(device.pipelineBinds == 2, "pipeline binds: %u, expected 2", device.pipelineBinds);
		CHECK(device.renderPasses == 1, "render passes: %u, expected 1", device.renderPasses);
		if (frameIndex == 0)
			pipelinesAfterFirst = GfxVkPipelines_Count();
		memset(readback.allocation.mapped, 0, 64 * 64 * 4);
		memset(output.allocation.mapped, 0xEE, 64 * 4);
	}
	CHECK(pipelinesAfterFirst == 2, "pipelines after the first frame: %u, expected 2", pipelinesAfterFirst);
	CHECK(GfxVkPipelines_Count() == 2, "pipelines after three frames: %u, expected 2", GfxVkPipelines_Count());

	// the upload ring refuses what does not fit, and does not move
	GfxVk_BeginFrame();
	GfxVkUpload upload;
	CHECK(GfxVkUpload_Alloc(GFXVK_UPLOAD_RING - 64, 1, &upload), "a nearly full ring: %s", gfxVk.error);
	CHECK(!GfxVkUpload_Alloc(128, 1, &upload), "the ring gave out more than it has");
	CHECK(GfxVkUpload_Alloc(64, 1, &upload), "the ring's last bytes: %s", gfxVk.error);
	GfxVk_EndFrame();

	// everything freed comes back once the frames that could use it are done
	vk.DeviceWaitIdle(gfxVk.device);
	GfxVkImage_Destroy(&target);
	GfxVkImage_Destroy(&depth);
	GfxVkImage_Destroy(&texture);
	GfxVkBuffer_Destroy(&input);
	GfxVkBuffer_Destroy(&output);
	GfxVkBuffer_Destroy(&readback);
	CHECK(GfxVkMemory_BytesInUse() > baseline, "freed memory was released while a frame could still use it");
	for (u32 i = 0; i < GFXVK_FRAMES + 1; i++)
	{
		GfxVk_BeginFrame();
		GfxVk_EndFrame();
	}
	CHECK(GfxVkMemory_BytesInUse() == baseline, "memory in use: %llu, expected the %llu from before the test",
		GfxVkMemory_BytesInUse(), baseline);

	vk.DeviceWaitIdle(gfxVk.device);
	vk.DestroySampler(gfxVk.device, sampler, nullptr);
	GfxVkShader_Destroy(vs);
	GfxVkShader_Destroy(ps);
	GfxVkShader_Destroy(cs);
	GfxVkPipelines_Shutdown();
	GfxVk_Shutdown();
	return s_failures;
}

static int SwapChain()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	parms.surfaceExtension = "VK_EXT_headless_surface";
	parms.width = 640;
	parms.height = 360;
	if (!GfxVk_Init(&parms))
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	VkPresentModeKHR modes[16];
	u32 count = 16;
	vk.GetPhysicalDeviceSurfacePresentModesKHR(gfxVk.gpu, gfxVk.swap.surface, &count, modes);
	bool immediate = false;
	for (u32 i = 0; i < count; i++)
		immediate |= modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR;
	printf("present mode %d (immediate available: %d), %u images, %ux%u\n", gfxVk.swap.presentMode, immediate,
		gfxVk.swap.imageCount, gfxVk.swap.extent.width, gfxVk.swap.extent.height);
	CHECK(!immediate || gfxVk.swap.presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR,
		"V-Sync off did not pick the immediate mode: %d", gfxVk.swap.presentMode);
	CHECK(gfxVk.swap.extent.width == 640 && gfxVk.swap.extent.height == 360, "extent");
	const float colors[2][4] = {{0.1f, 0.2f, 0.3f, 1}, {0.3f, 0.2f, 0.1f, 1}};
	for (u32 i = 0; i < 12; i++)
	{
		if (i == 6)
		{
			CHECK(GfxVk_ResizeSwapChain(1280, 720, true), "resize: %s", gfxVk.error);
			CHECK(gfxVk.swap.presentMode == VK_PRESENT_MODE_FIFO_KHR, "V-Sync on did not pick FIFO");
			CHECK(gfxVk.swap.extent.width == 1280 && gfxVk.swap.extent.height == 720, "extent after the resize");
		}
		VkCommandBuffer cmd = GfxVk_BeginFrame();
		GfxDevice device;
		device.Begin(cmd);
		device.ClearColor(GfxVk_BackBuffer(), colors[i & 1]);
		device.End();
		CHECK(GfxVk_EndFrame(), "frame %u: %s", i, gfxVk.error);
		// the presents are numbered on each swap chain, and each gets on screen (where the driver can tell)
		CHECK(gfxVk.swap.presentId == i % 6 + 1, "frame %u: present id %llu", i, gfxVk.swap.presentId);
		CHECK(GfxVk_WaitForPresent(1, 1000000000ull), "frame %u: the present before isn't on screen", i);
		CHECK(GfxVk_WaitForPresent(0, 1000000000ull), "frame %u: the present isn't on screen", i);
		CHECK(GfxVk_WaitForPresent(100, 0), "frame %u: waited for a present that never was", i);
	}
	printf("present wait: %s\n", gfxVk.presentWait ? "yes" : "the driver has none");
	GfxVk_Shutdown();
	return s_failures;
}

static GfxVkTextureObject *Texture(u32 width, u32 height, u32 mips, u32 format, u32 usage, u32 bind, u32 cpu,
	const GfxVkSubresourceData *data)
{
	GfxVkTextureDesc desc = {};
	desc.dimension = 2;
	desc.width = width;
	desc.height = height;
	desc.depth = 1;
	desc.mipLevels = mips;
	desc.arraySize = 1;
	desc.format = format;
	desc.samples = 1;
	desc.usage = usage;
	desc.bind = bind;
	desc.cpuAccess = cpu;
	return GfxVkTextureObject_Create(&desc, data);
}

static int Objects()
{
	GfxVkInitParms parms = {};
	parms.validation = true;
	if (!GfxVk_Init(&parms))
	{
		printf("FAIL init: %s\n", gfxVk.error);
		return 1;
	}
	GfxVkFrame_Start();
	GfxVkCmdList *immediate = GfxVkCmdList_Create();
	GfxVkCmdList *worker = GfxVkCmdList_Create();

	// an immutable buffer made with data, copied into a staging buffer and read after the frame
	u32 words[256];
	for (u32 i = 0; i < 256; i++)
		words[i] = i * 2654435761u;
	GfxVkBufferDesc bd = {sizeof(words), GFXVK_USAGE_IMMUTABLE, GFXVK_BIND_VERTEX_BUFFER, 0, 0, 0};
	GfxVkBufferObject *immutable = GfxVkBufferObject_Create(&bd, words);
	GfxVkBufferDesc sd = {sizeof(words), GFXVK_USAGE_STAGING, 0, GFXVK_CPU_ACCESS_READ, 0, 0};
	GfxVkBufferObject *staging = GfxVkBufferObject_Create(&sd, nullptr);
	CHECK(immutable && staging, "buffers: %s", gfxVk.error);
	GfxVkCmd_CopyResource(worker, &staging->object, &immutable->object);
	GfxVkCmd_Execute(immediate, worker);
	CHECK(GfxVkCmdList_Empty(worker), "the worker's list is emptied by its execution");
	CHECK(GfxVkFrame_Present(immediate), "frame: %s", gfxVk.error);
	CHECK(GfxVkFrame_Present(immediate), "frame: %s", gfxVk.error);
	CHECK(GfxVkFrame_Present(immediate), "frame: %s", gfxVk.error);
	const u32 *read = (const u32 *)GfxVkBufferObject_Map(staging, GFXVK_MAP_READ);
	CHECK(read && !memcmp(read, words, sizeof(words)), "an immutable buffer's data copied back");

	// a dynamic vertex buffer: each discard takes a copy the GPU isn't reading; copies come back after the frames
	GfxVkBufferDesc dd = {4096, GFXVK_USAGE_DYNAMIC, GFXVK_BIND_VERTEX_BUFFER, GFXVK_CPU_ACCESS_WRITE, 0, 0};
	GfxVkBufferObject *dynamic = GfxVkBufferObject_Create(&dd, nullptr);
	VkBuffer seen[3];
	for (u32 i = 0; i < 3; i++)
	{
		u8 *p = (u8 *)GfxVkBufferObject_Map(dynamic, GFXVK_MAP_WRITE_DISCARD);
		CHECK(p != nullptr, "discard %u", i);
		if (p)
			p[0] = (u8)i;
		GfxVkBufferObject_Unmap(dynamic);
		seen[i] = GfxVkBufferObject_Location(dynamic).vkBuffer;
		GfxVkCmd_SetVertexBuffer(immediate, 0, dynamic, 16, 0);
	}
	CHECK(seen[0] != seen[1] && seen[1] != seen[2] && seen[0] != seen[2], "three discards in a frame: three copies");
	u8 *kept = (u8 *)GfxVkBufferObject_Map(dynamic, GFXVK_MAP_WRITE_NO_OVERWRITE);
	CHECK(kept && kept[0] == 2 && GfxVkBufferObject_Location(dynamic).vkBuffer == seen[2],
		"WRITE_NO_OVERWRITE stays on the current copy with its contents");

	for (u32 frame = 0; frame < 6; frame++)
	{
		for (u32 i = 0; i < 3; i++)
			GfxVkBufferObject_Map(dynamic, GFXVK_MAP_WRITE_DISCARD);
		GfxVkFrame_Present(immediate);
	}
	const u32 settled = dynamic->copyCount;
	for (u32 frame = 0; frame < 6; frame++)
	{
		for (u32 i = 0; i < 3; i++)
			GfxVkBufferObject_Map(dynamic, GFXVK_MAP_WRITE_DISCARD);
		GfxVkFrame_Present(immediate);
	}
	CHECK(dynamic->copyCount == settled && settled <= 3 * (GFXVK_FRAMES + 1),
		"copies are reused once the GPU is done: %u copies, then %u", settled, dynamic->copyCount);

	// a dynamic constant buffer lives in the frame's upload ring, each discard through a context new space there;
	// mapped without a context it is refused
	GfxVkBufferDesc cd = {256, GFXVK_USAGE_DYNAMIC, GFXVK_BIND_CONSTANT_BUFFER, GFXVK_CPU_ACCESS_WRITE, 0, 0};
	GfxVkBufferObject *constants = GfxVkBufferObject_Create(&cd, nullptr);
	u8 *c0 = (u8 *)GfxVkCmd_MapConstants(immediate, constants);
	u8 *c1 = (u8 *)GfxVkCmd_MapConstants(immediate, constants);
	const u8 *ring = (const u8 *)gfxVk.frames[gfxVk.frame].upload.allocation.mapped;
	const VkDeviceSize ringSize = gfxVk.frames[gfxVk.frame].upload.size;
	CHECK(c0 && c1 && c0 != c1 && c0 >= ring && c0 < ring + ringSize && c1 >= ring && c1 < ring + ringSize,
		"constant buffer discards are new ring space");
	if (c1)
		memset(c1, 0, 256);
	GfxVkCmd_UnmapConstants(immediate, constants);
	CHECK(!GfxVkBufferObject_Map(constants, GFXVK_MAP_WRITE_DISCARD), "a constant buffer mapped without a context");
	gfxVk.error[0] = 0;

	// a texture with data and two mips; mip 0 updated in part; mip 1 cleared through a render target view; both
	// copied into a staging texture and read back after a wait in mid-frame
	u8 texels[16 * 16 * 4], small[8 * 8 * 4];
	for (u32 i = 0; i < sizeof(texels); i++)
		texels[i] = (u8)(i * 7);
	memset(small, 0x55, sizeof(small));
	const GfxVkSubresourceData data[2] = {{texels, 16 * 4, 0}, {small, 8 * 4, 0}};
	GfxVkTextureObject *texture = Texture(16, 16, 2, 28, GFXVK_USAGE_DEFAULT,
		GFXVK_BIND_SHADER_RESOURCE | GFXVK_BIND_RENDER_TARGET, 0, data);
	GfxVkTextureObject *readback = Texture(16, 16, 2, 28, GFXVK_USAGE_STAGING, 0, GFXVK_CPU_ACCESS_READ, nullptr);
	CHECK(texture && readback, "textures: %s", gfxVk.error);
	u8 patch[4 * 2 * 4];
	memset(patch, 0xEE, sizeof(patch));
	const u32 box[6] = {2, 3, 0, 6, 5, 1};
	GfxVkCmd_UpdateTexture(immediate, texture, 0, box, patch, 16, 0);
	GfxVkViewDesc rtv = {};
	rtv.format = 28;
	rtv.dimension = GFXVK_VIEW_2D;
	rtv.firstMip = 1;
	rtv.mipCount = 1;
	rtv.sliceCount = 1;
	GfxVkViewObject *mip1 = GfxVkViewObject_CreateForTexture(GFXVK_VIEW_RENDER_TARGET, texture, &rtv);
	const float green[4] = {0, 1, 0, 1};
	GfxVkCmd_ClearColor(immediate, mip1, green);
	GfxVkCmd_CopyResource(immediate, &readback->object, &texture->object);
	GfxVkTexture_WaitReadback(immediate, readback);
	u32 rowPitch = 0, slicePitch = 0;
	const u8 *mip0 = (const u8 *)GfxVkTextureObject_Map(readback, 0, GFXVK_MAP_READ, &rowPitch, &slicePitch);
	CHECK(mip0 && rowPitch == 64, "staging mip 0 mapped with its pitch: %u", rowPitch);
	if (mip0)
	{

		CHECK(!memcmp(mip0, texels, 64), "row 0 is the texture's data");
		CHECK(mip0[3 * 64 + 2 * 4] == 0xEE && mip0[4 * 64 + 5 * 4 + 3] == 0xEE, "the updated box");
		CHECK(mip0[3 * 64 + 6 * 4] == texels[3 * 64 + 6 * 4], "outside the box is kept");
	}
	const u8 *m1 = (const u8 *)GfxVkTextureObject_Map(readback, 1, GFXVK_MAP_READ, &rowPitch, &slicePitch);
	CHECK(m1 && m1[0] == 0 && m1[1] == 255 && m1[2] == 0 && m1[3] == 255 && m1[7 * 32 + 7 * 4 + 1] == 255,
		"mip 1 cleared to green through its view");

	// released objects are destroyed once the frames that could use them have finished
	const u32 buffers = GfxVkObjects_Live(GFXVK_OBJECT_BUFFER);
	GfxVkObject_Release(mip1);
	GfxVkObject_Release(texture);
	CHECK(GfxVkObjects_Live(GFXVK_OBJECT_TEXTURE) == 2, "a texture a view holds isn't destroyed at once");
	GfxVkObject_Release(immutable);
	GfxVkObject_Release(staging);
	for (u32 frame = 0; frame < 4; frame++)
		GfxVkFrame_Present(immediate);
	CHECK(GfxVkObjects_Live(GFXVK_OBJECT_BUFFER) == buffers - 2, "released buffers destroyed");
	CHECK(GfxVkObjects_Live(GFXVK_OBJECT_TEXTURE) == 1 && GfxVkObjects_Live(GFXVK_OBJECT_VIEW) == 0,
		"the view and its texture destroyed");

	GfxVkObject_Release(readback);
	GfxVkObject_Release(dynamic);
	GfxVkObject_Release(constants);
	for (u32 frame = 0; frame < 4; frame++)
		GfxVkFrame_Present(immediate);
	CHECK(GfxVkObjects_Live(GFXVK_OBJECT_BUFFER) == 0 && GfxVkObjects_Live(GFXVK_OBJECT_TEXTURE) == 0, "all gone");
	GfxVkCmdList_Destroy(immediate);
	GfxVkCmdList_Destroy(worker);
	vk.DeviceWaitIdle(gfxVk.device);
	GfxVk_Shutdown();
	return s_failures;
}

int main(int argc, char **argv)
{
	const char *mode = argc > 1 ? argv[1] : "offscreen";
	const int failures = !strcmp(mode, "swapchain") ? SwapChain() : !strcmp(mode, "objects") ? Objects()
		: Offscreen();
	printf("%s: %s\n", mode, failures ? "FAILED" : "ok");
	return failures ? 1 : 0;
}
