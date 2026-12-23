// tests/vulkan/shader_runner.cpp: runs the game's shaders, compiled by enhanced/gfx_vk/dxbc_spirv.cpp, on a Vulkan
// device and writes what they output, for tests/vulkan/test_shaders.py to compare with the reference interpreter
// (tools/shaders/sm4.py). Host build, any Vulkan 1.3 device (CI: Mesa lavapipe).
//
//   shader_runner <cases.bin> <results.bin> <passthrough_vs.spv>
//
// cases.bin: u32 'T6SC', u32 count, then per case
//   u32 pathLength, path, u32 bufferMask, per set bit n (constant buffer cb<n>, n < 14): u32 rows, float [rows][4];
//   float inputs[3][16][4] (the input registers' values; per pixel in x; per pixel in y), float textures[32][4],
//   u32 tessellation (1 for a hull or domain shader, then: float controlPoints[2][32][16][4] (patch, control point,
//   register), float patchConstants[2][32][4], u32 raw[4][64] (raw buffers t0..t3), and three harness module paths,
//   each u32 length + path: hull: vertex, evaluation; domain: vertex, control, the evaluation shader that captures the
//   domain points)
// A constant buffer is bound with exactly its rows, and the device reads 0 past them (robustBufferAccess2), as
// Direct3D defines out-of-range constant reads.
// results.bin: per case u32 status (0 ran, 1 not compiled, 2 not run: reason on stderr), u32 rows, float values[rows][4]
//   (32 rows for a vertex or pixel shader)
//   pixel shader: values[o * 4 + pixel] for output register o and pixels (0,0) (1,0) (0,1) (1,1) of a 4x4 target
//     cleared to -12345 (what a discarded pixel keeps); position input (x + .5, y + .5, .5, 2)
//   vertex shader: values[0] the position, values[1 + o] output register o, captured with transform feedback
//   hull shader: two patches (primitive ids 0 and 1) of the case's control points, per patch HULL_ROWS rows: [0].x 1
//     when the patch was tessellated (0: culled), [1] TessLevelOuter, [2] TessLevelInner, [3 + n] patch constant n,
//     [35 + 32 cp + n] register n of output control point cp, as the harness evaluation shader read them
//   domain shader: one patch (patch 0's control points and constants), tessellated in point mode by the harness
//     control shader's levels; per domain point DOMAIN_ROWS rows: [0] its TessCoord (from a first draw with the
//     harness evaluation shader: the same tessellation gives the points in the same order), [1] the position, [2 + o]
//     output register o
//
// Pixel shaders are drawn with a full-target triangle whose vertex shader (passthrough_vs.spv, built from
// tests/vulkan/passthrough.vert) gives every input register the case's value, changing across the target by the
// case's per-pixel steps (constant inputs: the value at pixel (0, 0)). Each texture is 4 texels a side,
// one mip (a 2D array: 4 layers), all of the case's colour; a texture the shader samples with a comparison is a depth texture holding the
// colour's first component, compared with LESS_OR_EQUAL.
#include "enhanced/gfx_vk/dxbc_spirv.h"

#include <vulkan/vulkan.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(call)                                                                  \
	do                                                                               \
	{                                                                                \
		const VkResult check_result = (call);                                        \
		if (check_result != VK_SUCCESS)                                              \
		{                                                                            \
			fprintf(stderr, "%s:%d: %s = %d\n", __FILE__, __LINE__, #call, check_result); \
			exit(3);                                                                 \
		}                                                                            \
	} while (0)

namespace {

VkInstance instance;
VkPhysicalDevice physical;
VkDevice device;
VkQueue queue;
uint32_t queueFamily;
VkCommandPool commandPool;
VkCommandBuffer cmd;
VkPhysicalDeviceMemoryProperties memoryProperties;
VkDescriptorPool descriptorPool;
VkSampler plainSampler, compareSampler;
// extension commands: not exported by the loader library
PFN_vkCmdBindTransformFeedbackBuffersEXT BindTransformFeedbackBuffers;
PFN_vkCmdBeginTransformFeedbackEXT BeginTransformFeedback;
PFN_vkCmdEndTransformFeedbackEXT EndTransformFeedback;

uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags flags)
{
	for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i)
		if ((bits & (1u << i)) && (memoryProperties.memoryTypes[i].propertyFlags & flags) == flags)
			return i;
	fprintf(stderr, "no memory type\n");
	exit(3);
}

struct Buffer
{
	VkBuffer buffer;
	VkDeviceMemory memory;
	void *mapped;
};

Buffer MakeBuffer(VkDeviceSize size, VkBufferUsageFlags usage)
{
	Buffer b = {};
	VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size = size;
	info.usage = usage;
	CHECK(vkCreateBuffer(device, &info, nullptr, &b.buffer));
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements(device, b.buffer, &req);
	VkMemoryAllocateInfo alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc.allocationSize = req.size;
	alloc.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	CHECK(vkAllocateMemory(device, &alloc, nullptr, &b.memory));
	CHECK(vkBindBufferMemory(device, b.buffer, b.memory, 0));
	CHECK(vkMapMemory(device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped));
	return b;
}

struct Image
{
	VkImage image;
	VkDeviceMemory memory;
	VkImageView view;
};

Image MakeImage(VkImageType type, VkImageViewType viewType, VkFormat format, uint32_t extent, uint32_t layers,
                VkSampleCountFlagBits samples, VkImageUsageFlags usage, VkImageCreateFlags flags, VkImageAspectFlags aspect)
{
	Image im = {};
	VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	info.flags = flags;
	info.imageType = type;
	info.format = format;
	info.extent = {extent, extent, type == VK_IMAGE_TYPE_3D ? extent : 1};
	info.mipLevels = 1;
	info.arrayLayers = layers;
	info.samples = samples;
	info.tiling = VK_IMAGE_TILING_OPTIMAL;
	info.usage = usage;
	CHECK(vkCreateImage(device, &info, nullptr, &im.image));
	VkMemoryRequirements req;
	vkGetImageMemoryRequirements(device, im.image, &req);
	VkMemoryAllocateInfo alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc.allocationSize = req.size;
	alloc.memoryTypeIndex = MemoryType(req.memoryTypeBits, 0);
	CHECK(vkAllocateMemory(device, &alloc, nullptr, &im.memory));
	CHECK(vkBindImageMemory(device, im.image, im.memory, 0));
	VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	view.image = im.image;
	view.viewType = viewType;
	view.format = format;
	view.subresourceRange = {aspect, 0, 1, 0, layers};
	CHECK(vkCreateImageView(device, &view, nullptr, &im.view));
	return im;
}

void Destroy(Image &im)
{
	vkDestroyImageView(device, im.view, nullptr);
	vkDestroyImage(device, im.image, nullptr);
	vkFreeMemory(device, im.memory, nullptr);
	im = {};
}

void Barrier(VkImage image, VkImageAspectFlags aspect, uint32_t layers, VkImageLayout from, VkImageLayout to)
{
	VkImageMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
	barrier.oldLayout = from;
	barrier.newLayout = to;
	barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange = {aspect, 0, 1, 0, layers};
	VkDependencyInfo dependency = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
	dependency.imageMemoryBarrierCount = 1;
	dependency.pImageMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2(cmd, &dependency);
}

VkShaderModule Module(const uint32_t *words, size_t count)
{
	VkShaderModuleCreateInfo info = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	info.codeSize = count * 4;
	info.pCode = words;
	VkShaderModule module;
	CHECK(vkCreateShaderModule(device, &info, nullptr, &module));
	return module;
}

void InitVulkan()
{
	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.apiVersion = VK_API_VERSION_1_3;
	VkInstanceCreateInfo instanceInfo = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	instanceInfo.pApplicationInfo = &app;
	CHECK(vkCreateInstance(&instanceInfo, nullptr, &instance));
	uint32_t count = 1;
	VkResult r = vkEnumeratePhysicalDevices(instance, &count, &physical);
	if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !count)
	{
		fprintf(stderr, "no Vulkan device\n");
		exit(3);
	}
	vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties);
	VkQueueFamilyProperties families[16];
	uint32_t familyCount = 16;
	vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families);
	for (queueFamily = 0; queueFamily < familyCount; ++queueFamily)
		if (families[queueFamily].queueFlags & VK_QUEUE_GRAPHICS_BIT)
			break;
	const float priority = 1;
	VkDeviceQueueCreateInfo queueInfo = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	queueInfo.queueFamilyIndex = queueFamily;
	queueInfo.queueCount = 1;
	queueInfo.pQueuePriorities = &priority;
	VkPhysicalDeviceTransformFeedbackFeaturesEXT feedback = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT};
	feedback.transformFeedback = VK_TRUE;
	VkPhysicalDeviceRobustness2FeaturesEXT robustness = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
	robustness.pNext = &feedback;
	robustness.robustBufferAccess2 = VK_TRUE;  // out-of-range constant reads give 0, as in Direct3D
	VkPhysicalDeviceVulkan11Features v11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
	v11.pNext = &robustness;
	v11.shaderDrawParameters = VK_TRUE;  // SV_InstanceID is InstanceIndex - BaseInstance
	VkPhysicalDeviceVulkan13Features v13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	v13.pNext = &v11;
	v13.dynamicRendering = VK_TRUE;
	v13.synchronization2 = VK_TRUE;
	v13.shaderDemoteToHelperInvocation = VK_TRUE;
	const char *extensions[] = {VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME, VK_EXT_ROBUSTNESS_2_EXTENSION_NAME};
	VkDeviceCreateInfo deviceInfo = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	deviceInfo.pNext = &v13;
	deviceInfo.queueCreateInfoCount = 1;
	deviceInfo.pQueueCreateInfos = &queueInfo;
	deviceInfo.enabledExtensionCount = 2;
	VkPhysicalDeviceFeatures base = {};
	base.robustBufferAccess = VK_TRUE;  // robustBufferAccess2 requires it
	base.tessellationShader = VK_TRUE;
	base.vertexPipelineStoresAndAtomics = VK_TRUE;  // the hull shader test's evaluation shader writes what it reads
	deviceInfo.pEnabledFeatures = &base;
	deviceInfo.ppEnabledExtensionNames = extensions;
	CHECK(vkCreateDevice(physical, &deviceInfo, nullptr, &device));
	vkGetDeviceQueue(device, queueFamily, 0, &queue);
	BindTransformFeedbackBuffers = reinterpret_cast<PFN_vkCmdBindTransformFeedbackBuffersEXT>(vkGetDeviceProcAddr(device, "vkCmdBindTransformFeedbackBuffersEXT"));
	BeginTransformFeedback = reinterpret_cast<PFN_vkCmdBeginTransformFeedbackEXT>(vkGetDeviceProcAddr(device, "vkCmdBeginTransformFeedbackEXT"));
	EndTransformFeedback = reinterpret_cast<PFN_vkCmdEndTransformFeedbackEXT>(vkGetDeviceProcAddr(device, "vkCmdEndTransformFeedbackEXT"));
	VkCommandPoolCreateInfo poolInfo = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	poolInfo.queueFamilyIndex = queueFamily;
	CHECK(vkCreateCommandPool(device, &poolInfo, nullptr, &commandPool));
	VkCommandBufferAllocateInfo cmdInfo = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	cmdInfo.commandPool = commandPool;
	cmdInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cmdInfo.commandBufferCount = 1;
	CHECK(vkAllocateCommandBuffers(device, &cmdInfo, &cmd));
	const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 32}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64},
	                                      {VK_DESCRIPTOR_TYPE_SAMPLER, 64}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16}};
	VkDescriptorPoolCreateInfo descriptorInfo = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	descriptorInfo.maxSets = 8;
	descriptorInfo.poolSizeCount = 4;
	descriptorInfo.pPoolSizes = sizes;
	CHECK(vkCreateDescriptorPool(device, &descriptorInfo, nullptr, &descriptorPool));
	VkSamplerCreateInfo sampler = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
	sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sampler.maxLod = VK_LOD_CLAMP_NONE;
	CHECK(vkCreateSampler(device, &sampler, nullptr, &plainSampler));
	sampler.compareEnable = VK_TRUE;
	sampler.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
	CHECK(vkCreateSampler(device, &sampler, nullptr, &compareSampler));
}

void Submit()
{
	CHECK(vkEndCommandBuffer(cmd));
	VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit.commandBufferCount = 1;
	submit.pCommandBuffers = &cmd;
	CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
	CHECK(vkQueueWaitIdle(queue));
}

const uint32_t HULL_ROWS = 3 + 32 + 32 * 32, FEEDBACK_ROWS = 1 + 32, DOMAIN_ROWS = 1 + FEEDBACK_ROWS, MAX_POINTS = 512;

// Marks a vertex shader's outputs for capture: the position at offset 0 and output register o at 16 * (1 + o).
std::vector<uint32_t> WithTransformFeedback(const uint32_t *words, uint32_t count)
{
	struct Var { uint32_t id; int location; bool position; bool output; };
	std::vector<Var> vars;
	uint32_t entry = 0;
	size_t decorationsAt = 0, executionModesAt = 0;
	auto find = [&](uint32_t id) -> Var & {
		for (Var &v : vars)
			if (v.id == id)
				return v;
		vars.push_back({id, -1, false, false});
		return vars.back();
	};
	for (size_t i = 5; i < count;)
	{
		const uint32_t op = words[i] & 0xFFFF, length = words[i] >> 16;
		if (op == 15)  // OpEntryPoint
		{
			entry = words[i + 2];
			executionModesAt = i + length;
		}
		if (op == 71)  // OpDecorate
		{
			if (!decorationsAt)
				decorationsAt = i;
			if (words[i + 2] == 30)
				find(words[i + 1]).location = int(words[i + 3]);
			if (words[i + 2] == 11 && words[i + 3] == 0)
				find(words[i + 1]).position = true;
		}
		if (op == 59 && words[i + 3] == 3)  // OpVariable, Output
			find(words[i + 2]).output = true;
		i += length;
	}
	std::vector<uint32_t> extra;
	for (const Var &v : vars)
	{
		if (!v.output || (!v.position && v.location < 0))
			continue;
		const uint32_t offset = v.position ? 0 : 16 * (1 + uint32_t(v.location));
		extra.insert(extra.end(), {(4u << 16) | 71, v.id, 36, 0, (4u << 16) | 71, v.id, 37, FEEDBACK_ROWS * 16, (4u << 16) | 71, v.id, 35, offset});
	}
	std::vector<uint32_t> out(words, words + 5);
	out.insert(out.end(), {(2u << 16) | 17, 53});  // OpCapability TransformFeedback
	out.insert(out.end(), words + 5, words + executionModesAt);
	out.insert(out.end(), {(3u << 16) | 16, entry, 11});  // OpExecutionMode Xfb
	out.insert(out.end(), words + executionModesAt, words + decorationsAt);
	out.insert(out.end(), extra.begin(), extra.end());
	out.insert(out.end(), words + decorationsAt, words + count);
	return out;
}

// Adds execution modes to a shader's entry point (the domain shader test's tessellator setup, which in the game comes
// from the hull shader).
std::vector<uint32_t> WithExecutionModes(const std::vector<uint32_t> &words, const std::vector<uint32_t> &modes)
{
	uint32_t entry = 0;
	size_t at = 0;
	for (size_t i = 5; i < words.size();)
	{
		const uint32_t op = words[i] & 0xFFFF, length = words[i] >> 16;
		if (op == 15)  // OpEntryPoint
		{
			entry = words[i + 2];
			at = i + length;
			break;
		}
		i += length;
	}
	std::vector<uint32_t> out(words.begin(), words.begin() + at);
	for (uint32_t mode : modes)
		out.insert(out.end(), {(3u << 16) | 16, entry, mode});
	out.insert(out.end(), words.begin() + at, words.end());
	return out;
}

std::vector<uint32_t> ReadWords(const std::string &path)
{
	FILE *f = fopen(path.c_str(), "rb");
	if (!f)
	{
		fprintf(stderr, "%s: cannot open\n", path.c_str());
		exit(2);
	}
	std::vector<uint32_t> words;
	uint32_t chunk[4096];
	for (size_t n; (n = fread(chunk, 4, 4096, f)) > 0;)
		words.insert(words.end(), chunk, chunk + n);
	fclose(f);
	return words;
}

struct Case
{
	std::string path;
	std::vector<float> constants[14];  // rows * 4 floats
	float inputs[3][16][4];
	float textures[32][4];
	uint32_t tessellation;
	struct
	{
		float controlPoints[2][32][16][4];
		float patchConstants[2][32][4];
	} tessData;
	uint32_t raw[4][64];
	std::string harness[3];
};

struct Result
{
	uint32_t status;
	std::vector<float> values;  // rows * 4
};


Image targets[8];
Buffer constantBuffers[14], inputBuffer, readback, vertexBuffer;
Buffer tessBuffer, hullResults, rawBuffers[8], coordFeedback, domainFeedback;
VkShaderModule passthrough;
std::vector<uint8_t> arenaMemory(16u << 20);

std::vector<std::pair<std::string, VkShaderModule>> harnessModules;

VkShaderModule Harness(const std::string &path, bool capture)
{
	const std::string key = path + (capture ? "#capture" : "");
	for (auto &entry : harnessModules)
		if (entry.first == key)
			return entry.second;
	std::vector<uint32_t> words = ReadWords(path);
	if (capture)
		words = WithTransformFeedback(words.data(), uint32_t(words.size()));
	const VkShaderModule module = Module(words.data(), words.size());
	harnessModules.push_back({key, module});
	return module;
}

VkPipeline TessellationPipeline(VkShaderModule vertex, VkShaderModule control, VkShaderModule evaluation,
                                uint32_t controlPoints, VkPipelineLayout layout)
{
	VkPipelineShaderStageCreateInfo stages[3] = {};
	const VkShaderStageFlagBits bits[3] = {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
	                                       VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT};
	const VkShaderModule modules[3] = {vertex, control, evaluation};
	for (uint32_t i = 0; i < 3; ++i)
	{
		stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[i].stage = bits[i];
		stages[i].module = modules[i];
		stages[i].pName = "main";
	}
	VkPipelineVertexInputStateCreateInfo vertexInput = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	VkPipelineInputAssemblyStateCreateInfo assembly = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	assembly.topology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
	VkPipelineTessellationStateCreateInfo tessellation = {VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO};
	tessellation.patchControlPoints = controlPoints;
	const VkViewport viewport = {0, 0, 4, 4, 0, 1};
	const VkRect2D scissor = {{0, 0}, {4, 4}};
	VkPipelineViewportStateCreateInfo viewportState = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
	viewportState.viewportCount = 1;
	viewportState.pViewports = &viewport;
	viewportState.scissorCount = 1;
	viewportState.pScissors = &scissor;
	VkPipelineRasterizationStateCreateInfo raster = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	raster.rasterizerDiscardEnable = VK_TRUE;
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	raster.lineWidth = 1;
	VkPipelineMultisampleStateCreateInfo multisample = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
	VkGraphicsPipelineCreateInfo info = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
	info.pNext = &rendering;
	info.stageCount = 3;
	info.pStages = stages;
	info.pVertexInputState = &vertexInput;
	info.pInputAssemblyState = &assembly;
	info.pTessellationState = &tessellation;
	info.pViewportState = &viewportState;
	info.pRasterizationState = &raster;
	info.pMultisampleState = &multisample;
	info.layout = layout;
	VkPipeline pipeline = VK_NULL_HANDLE;
	if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) != VK_SUCCESS)
		return VK_NULL_HANDLE;
	return pipeline;
}

// Hull shader: the harness vertex shader feeds two patches of the case's control points; the converted shader is the
// control shader; the harness evaluation shader writes the tessellation levels, patch constants and output control
// points it reads to hullResults. Domain shader: the harness control shader sets one patch's control points,
// constants and levels; a first draw captures the domain points (harness evaluation shader), a second the converted
// shader's outputs, both in point mode with transform feedback.
bool RunTessellation(const Case &c, const gfxvk::ShaderResult &shader, VkPipelineLayout layout, VkDescriptorSet *sets,
                     Result &result)
{
	const gfxvk::ShaderInterface &info = shader.info;
	const bool hull = info.stage == gfxvk::SHADER_STAGE_HULL;
	std::vector<uint32_t> words(shader.words, shader.words + shader.wordCount);
	if (!hull)
	{
		// the setup a hull shader would give: equal spacing, clockwise, and point mode so each domain point is
		// evaluated and captured once
		words = WithExecutionModes(words, {1, 4, 10});
		words = WithTransformFeedback(words.data(), uint32_t(words.size()));
	}
	const VkShaderModule converted = Module(words.data(), words.size());
	const uint32_t controlPoints = info.inputControlPoints;
	VkPipeline pipelines[2] = {};
	if (hull)
		pipelines[0] = TessellationPipeline(Harness(c.harness[0], false), converted, Harness(c.harness[1], false),
		                                    controlPoints, layout);
	else
	{
		pipelines[0] = TessellationPipeline(Harness(c.harness[0], false), Harness(c.harness[1], false),
		                                    Harness(c.harness[2], true), controlPoints, layout);
		pipelines[1] = TessellationPipeline(Harness(c.harness[0], false), Harness(c.harness[1], false), converted,
		                                    controlPoints, layout);
	}
	const bool ran = pipelines[0] && (hull || pipelines[1]);
	if (!ran)
		fprintf(stderr, "%s: pipeline creation failed\n", c.path.c_str());
	const VkDeviceSize feedbackSize = VkDeviceSize(MAX_POINTS) * FEEDBACK_ROWS * 16;
	if (ran)
	{
		memset(hullResults.mapped, 0, 2 * HULL_ROWS * 16);
		memset(coordFeedback.mapped, 0xFF, feedbackSize);
		memset(domainFeedback.mapped, 0xFF, feedbackSize);
		VkRenderingInfo renderingInfo = {VK_STRUCTURE_TYPE_RENDERING_INFO};
		renderingInfo.renderArea = {{0, 0}, {4, 4}};
		renderingInfo.layerCount = 1;
		vkCmdBeginRendering(cmd, &renderingInfo);
		for (uint32_t pass = 0; pass < (hull ? 1u : 2u); ++pass)
		{
			vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[pass]);
			vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 3, sets, 0, nullptr);
			vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 4, &controlPoints);
			if (hull)
				vkCmdDraw(cmd, 2 * controlPoints, 1, 0, 0);
			else
			{
				const VkDeviceSize zero = 0;
				BindTransformFeedbackBuffers(cmd, 0, 1, pass ? &domainFeedback.buffer : &coordFeedback.buffer, &zero,
				                             &feedbackSize);
				BeginTransformFeedback(cmd, 0, 0, nullptr, nullptr);
				vkCmdDraw(cmd, controlPoints, 1, 0, 0);
				EndTransformFeedback(cmd, 0, 0, nullptr, nullptr);
			}
		}
		vkCmdEndRendering(cmd);
	}
	Submit();
	result.status = ran ? 0 : 2;
	if (ran && hull)
	{
		result.values.resize(2 * HULL_ROWS * 4);
		memcpy(result.values.data(), hullResults.mapped, 2 * HULL_ROWS * 16);
	}
	else if (ran)
	{
		const float *coords = static_cast<const float *>(coordFeedback.mapped);
		const float *outputs = static_cast<const float *>(domainFeedback.mapped);
		uint32_t points = 0;
		while (points < MAX_POINTS)
		{
			uint32_t bits;
			memcpy(&bits, coords + points * FEEDBACK_ROWS * 4 + 4, 4);  // the coordinate is the harness's location 0: row 1
			if (bits == 0xFFFFFFFFu)
				break;
			++points;
		}
		result.values.resize(size_t(points) * DOMAIN_ROWS * 4);
		for (uint32_t p = 0; p < points; ++p)
		{
			memcpy(&result.values[p * DOMAIN_ROWS * 4], coords + p * FEEDBACK_ROWS * 4 + 4, 16);
			memcpy(&result.values[p * DOMAIN_ROWS * 4 + 4], outputs + p * FEEDBACK_ROWS * 4, FEEDBACK_ROWS * 16);
		}
	}
	for (VkPipeline pipeline : pipelines)
		if (pipeline)
			vkDestroyPipeline(device, pipeline, nullptr);
	vkDestroyShaderModule(device, converted, nullptr);
	return ran;
}

bool Run(const Case &c, Result &result)
{
	std::vector<uint8_t> dxbc;
	FILE *f = fopen(c.path.c_str(), "rb");
	if (!f)
	{
		fprintf(stderr, "%s: cannot open\n", c.path.c_str());
		exit(2);
	}
	uint8_t chunk[65536];
	for (size_t n; (n = fread(chunk, 1, sizeof(chunk), f)) > 0;)
		dxbc.insert(dxbc.end(), chunk, chunk + n);
	fclose(f);

	gfxvk::Arena arena = {arenaMemory.data(), arenaMemory.size(), 0};
	const gfxvk::ShaderBindings bindings = {0, 0, 1, 0, 1, 32, 1, 64};
	gfxvk::ShaderResult shader;
	if (!gfxvk::DxbcToSpirv(dxbc.data(), dxbc.size(), bindings, arena, shader))
	{
		fprintf(stderr, "%s: %s at token %u\n", c.path.c_str(), shader.error, shader.errorToken);
		result.status = 1;
		return false;
	}
	const gfxvk::ShaderInterface &info = shader.info;
	const bool vertex = info.stage == gfxvk::SHADER_STAGE_VERTEX;
	if (info.inputRegisters >> 16 || (info.stage != gfxvk::SHADER_STAGE_DOMAIN && info.outputRegisters >> (info.stage == gfxvk::SHADER_STAGE_PIXEL ? 8 : 16)))
	{
		fprintf(stderr, "%s: more registers than the runner provides\n", c.path.c_str());
		result.status = 2;
		return false;
	}
	for (uint32_t i = 0; i < 14; ++i)
		if (info.constantBufferVec4s[i] && c.constants[i].size() != info.constantBufferVec4s[i] * 4u)
		{
			fprintf(stderr, "%s: constant buffer %u: the case gives %zu rows, the shader declares %u\n", c.path.c_str(), i,
			        c.constants[i].size() / 4, info.constantBufferVec4s[i]);
			result.status = 2;
			return false;
		}

	// descriptor set layouts: 0 constant buffers, 1 textures and samplers, 2 the passthrough vertex shader's values
	std::vector<VkDescriptorSetLayoutBinding> set0, set1;
	for (uint32_t i = 0; i < 14; ++i)
		if (info.constantBufferVec4s[i])
			set0.push_back({i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr});
	for (uint32_t i = 0; i < 32; ++i)
	{
		if (info.textures & (1u << i))
			set1.push_back({i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr});
		if (info.samplers & (1u << i))
			set1.push_back({32 + i, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr});
		if (info.rawBuffers & (1u << i))
			set1.push_back({64 + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr});
	}
	if (info.rawBuffers >> (c.tessellation ? 4 : 8))
	{
		fprintf(stderr, "%s: a raw buffer past t3 (t7 without tessellation)\n", c.path.c_str());
		result.status = 2;
		return false;
	}
	const bool tess = info.stage == gfxvk::SHADER_STAGE_HULL || info.stage == gfxvk::SHADER_STAGE_DOMAIN;
	if (tess != (c.tessellation != 0))
	{
		fprintf(stderr, "%s: the case's tessellation data does not fit the shader's stage\n", c.path.c_str());
		result.status = 2;
		return false;
	}
	// set 2: 0 the passthrough vertex shader's values; 1 the tessellation harness's control points and constants,
	// 2 what the hull shader test's evaluation shader writes
	const VkDescriptorSetLayoutBinding set2[3] = {
		{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
		{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr},
		{2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr}};
	VkDescriptorSetLayout layouts[3];
	VkDescriptorSetLayoutCreateInfo layoutInfo = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	layoutInfo.bindingCount = uint32_t(set0.size());
	layoutInfo.pBindings = set0.data();
	CHECK(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layouts[0]));
	layoutInfo.bindingCount = uint32_t(set1.size());
	layoutInfo.pBindings = set1.data();
	CHECK(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layouts[1]));
	layoutInfo.bindingCount = 3;
	layoutInfo.pBindings = set2;
	CHECK(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layouts[2]));
	const VkPushConstantRange pushRange = {VK_SHADER_STAGE_VERTEX_BIT, 0, 4};  // the harness vertex shader's patch size
	VkPipelineLayoutCreateInfo pipelineLayoutInfo = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	pipelineLayoutInfo.setLayoutCount = 3;
	pipelineLayoutInfo.pSetLayouts = layouts;
	pipelineLayoutInfo.pushConstantRangeCount = 1;
	pipelineLayoutInfo.pPushConstantRanges = &pushRange;
	VkPipelineLayout pipelineLayout;
	CHECK(vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &pipelineLayout));

	// inputs
	for (uint32_t i = 0; i < 14; ++i)
		if (!c.constants[i].empty())
			memcpy(constantBuffers[i].mapped, c.constants[i].data(), c.constants[i].size() * sizeof(float));
	memcpy(inputBuffer.mapped, c.inputs, sizeof(c.inputs));
	if (tess)
		memcpy(tessBuffer.mapped, &c.tessData, sizeof(c.tessData));
	// a vertex or pixel shader's raw buffers hold the textures' words (test_shaders.py's plain_raw)
	static_assert(sizeof(c.raw) == 2 * sizeof(c.textures), "raw buffer size");
	for (uint32_t i = 0; i < 8; ++i)
		memcpy(rawBuffers[i].mapped, tess ? reinterpret_cast<const char *>(c.raw[i & 3])
			: reinterpret_cast<const char *>(c.textures) + (i & 1) * sizeof(c.raw[0]), sizeof(c.raw[0]));
	memcpy(vertexBuffer.mapped, c.inputs[0], sizeof(c.inputs[0]));

	CHECK(vkResetDescriptorPool(device, descriptorPool, 0));
	VkDescriptorSet sets[3];
	VkDescriptorSetAllocateInfo setInfo = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	setInfo.descriptorPool = descriptorPool;
	setInfo.descriptorSetCount = 3;
	setInfo.pSetLayouts = layouts;
	CHECK(vkAllocateDescriptorSets(device, &setInfo, sets));

	CHECK(vkResetCommandBuffer(cmd, 0));
	VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	CHECK(vkBeginCommandBuffer(cmd, &begin));

	// textures: one texel of the case's colour each
	Image textures[32] = {};
	std::vector<VkWriteDescriptorSet> writes;
	std::vector<VkDescriptorImageInfo> imageInfos(64);
	std::vector<VkDescriptorBufferInfo> bufferInfos(28);
	writes.reserve(80);
	for (uint32_t i = 0; i < 32; ++i)
	{
		if (info.textures & (1u << i))
		{
			const bool depth = (info.compareTextures >> i) & 1;
			const uint8_t dim = info.textureDim[i];
			const bool cube = dim == gfxvk::SHADER_TEX_CUBE, volume = dim == gfxvk::SHADER_TEX_3D;
			const bool array = dim == gfxvk::SHADER_TEX_2DARRAY;
			const bool multisampled = dim == gfxvk::SHADER_TEX_2DMS;
			const VkFormat format = depth ? VK_FORMAT_D32_SFLOAT
				: info.uintTextures & (1u << i) ? VK_FORMAT_R32G32B32A32_UINT : VK_FORMAT_R32G32B32A32_SFLOAT;
			const VkImageAspectFlags aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
			const uint32_t layers = cube ? 6 : array ? 4 : 1;
			textures[i] = MakeImage(volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D,
			                        cube ? VK_IMAGE_VIEW_TYPE_CUBE : volume ? VK_IMAGE_VIEW_TYPE_3D : array ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D,
			                        format, 4, layers, multisampled ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT,
			                        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
			                            | (multisampled ? (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) : 0),
			                        cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0, aspect);
			Barrier(textures[i].image, aspect, layers, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
			const VkImageSubresourceRange range = {aspect, 0, 1, 0, layers};
			if (depth)
			{
				const VkClearDepthStencilValue value = {c.textures[i][0], 0};
				vkCmdClearDepthStencilImage(cmd, textures[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
			}
			else
			{
				VkClearColorValue value;
				memcpy(value.float32, c.textures[i], 16);
				vkCmdClearColorImage(cmd, textures[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
			}
			Barrier(textures[i].image, aspect, layers, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			imageInfos[i] = {VK_NULL_HANDLE, textures[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
			VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			w.dstSet = sets[1];
			w.dstBinding = i;
			w.descriptorCount = 1;
			w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			w.pImageInfo = &imageInfos[i];
			writes.push_back(w);
		}
		if (info.samplers & (1u << i))
		{
			imageInfos[32 + i] = {(info.compareSamplers >> i) & 1 ? compareSampler : plainSampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
			VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			w.dstSet = sets[1];
			w.dstBinding = 32 + i;
			w.descriptorCount = 1;
			w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			w.pImageInfo = &imageInfos[32 + i];
			writes.push_back(w);
		}
	}
	for (uint32_t i = 0; i < 14; ++i)
		if (info.constantBufferVec4s[i])
		{
			bufferInfos[i] = {constantBuffers[i].buffer, 0, VkDeviceSize(info.constantBufferVec4s[i]) * 16};
			VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			w.dstSet = sets[0];
			w.dstBinding = i;
			w.descriptorCount = 1;
			w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			w.pBufferInfo = &bufferInfos[i];
			writes.push_back(w);
		}
	bufferInfos[14] = {inputBuffer.buffer, 0, sizeof(c.inputs)};
	VkWriteDescriptorSet inputWrite = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
	inputWrite.dstSet = sets[2];
	inputWrite.descriptorCount = 1;
	inputWrite.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	inputWrite.pBufferInfo = &bufferInfos[14];
	writes.push_back(inputWrite);
	bufferInfos[15] = {tessBuffer.buffer, 0, VK_WHOLE_SIZE};
	bufferInfos[16] = {hullResults.buffer, 0, VK_WHOLE_SIZE};
	for (uint32_t i = 0; i < 2; ++i)
	{
		VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		w.dstSet = sets[2];
		w.dstBinding = 1 + i;
		w.descriptorCount = 1;
		w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		w.pBufferInfo = &bufferInfos[15 + i];
		writes.push_back(w);
	}
	for (uint32_t i = 0; i < 8; ++i)
		if (info.rawBuffers & (1u << i))
		{
			bufferInfos[17 + i] = {rawBuffers[i].buffer, 0, sizeof(c.raw[0])};
			VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			w.dstSet = sets[1];
			w.dstBinding = 64 + i;
			w.descriptorCount = 1;
			w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			w.pBufferInfo = &bufferInfos[17 + i];
			writes.push_back(w);
		}
	vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);

	if (tess)
	{
		const bool ran = RunTessellation(c, shader, pipelineLayout, sets, result);
		vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
		for (VkDescriptorSetLayout layout : layouts)
			vkDestroyDescriptorSetLayout(device, layout, nullptr);
		for (Image &texture : textures)
			if (texture.image)
				Destroy(texture);
		return ran;
	}

	// pipeline
	std::vector<uint32_t> patched;
	VkShaderModule module;
	if (vertex)
	{
		patched = WithTransformFeedback(shader.words, shader.wordCount);
		module = Module(patched.data(), patched.size());
	}
	else
		module = Module(shader.words, shader.wordCount);
	VkPipelineShaderStageCreateInfo stages[2] = {};
	stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vertex ? module : passthrough;
	stages[0].pName = "main";
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = module;
	stages[1].pName = "main";
	VkVertexInputBindingDescription vertexBinding = {0, 0, VK_VERTEX_INPUT_RATE_VERTEX};  // every vertex the same
	std::vector<VkVertexInputAttributeDescription> attributes;
	if (vertex)
		for (uint32_t i = 0; i < 16; ++i)
			if (info.inputRegisters & (1u << i))
			{
				const uint8_t type = info.inputComponentType[i];
				attributes.push_back({i, 0, type == 1 ? VK_FORMAT_R32G32B32A32_UINT : type == 2 ? VK_FORMAT_R32G32B32A32_SINT
				                                                                         : VK_FORMAT_R32G32B32A32_SFLOAT, 16 * i});
			}
	VkPipelineVertexInputStateCreateInfo vertexInput = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	if (vertex)
	{
		vertexInput.vertexBindingDescriptionCount = 1;
		vertexInput.pVertexBindingDescriptions = &vertexBinding;
		vertexInput.vertexAttributeDescriptionCount = uint32_t(attributes.size());
		vertexInput.pVertexAttributeDescriptions = attributes.data();
	}
	VkPipelineInputAssemblyStateCreateInfo assembly = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	assembly.topology = vertex ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	const VkViewport viewport = {0, 0, 4, 4, 0, 1};
	const VkRect2D scissor = {{0, 0}, {4, 4}};
	VkPipelineViewportStateCreateInfo viewportState = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
	viewportState.viewportCount = 1;
	viewportState.pViewports = &viewport;
	viewportState.scissorCount = 1;
	viewportState.pScissors = &scissor;
	VkPipelineRasterizationStateCreateInfo raster = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	raster.rasterizerDiscardEnable = vertex;
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	raster.cullMode = VK_CULL_MODE_NONE;
	raster.lineWidth = 1;
	VkPipelineMultisampleStateCreateInfo multisample = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	uint32_t targetCount = 0;
	VkPipelineColorBlendAttachmentState blend[8] = {};
	VkFormat formats[8];
	if (!vertex)
		for (uint32_t i = 0; i < 8; ++i)
			if (info.outputRegisters & (1u << i))
				targetCount = i + 1;
	for (uint32_t i = 0; i < targetCount; ++i)
	{
		blend[i].colorWriteMask = (info.outputRegisters & (1u << i)) ? 0xF : 0;
		formats[i] = VK_FORMAT_R32G32B32A32_SFLOAT;
	}
	VkPipelineColorBlendStateCreateInfo blendState = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	blendState.attachmentCount = targetCount;
	blendState.pAttachments = blend;
	VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
	rendering.colorAttachmentCount = targetCount;
	rendering.pColorAttachmentFormats = formats;
	VkGraphicsPipelineCreateInfo pipelineInfo = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
	pipelineInfo.pNext = &rendering;
	pipelineInfo.stageCount = vertex ? 1 : 2;
	pipelineInfo.pStages = stages;
	pipelineInfo.pVertexInputState = &vertexInput;
	pipelineInfo.pInputAssemblyState = &assembly;
	pipelineInfo.pViewportState = &viewportState;
	pipelineInfo.pRasterizationState = &raster;
	pipelineInfo.pMultisampleState = &multisample;
	pipelineInfo.pColorBlendState = &blendState;
	pipelineInfo.layout = pipelineLayout;
	VkPipeline pipeline;
	const VkResult created = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
	bool ran = created == VK_SUCCESS;
	if (!ran)
		fprintf(stderr, "%s: pipeline creation failed (%d)\n", c.path.c_str(), created);

	if (ran)
	{
		VkRenderingAttachmentInfo attachments[8] = {};
		for (uint32_t i = 0; i < targetCount; ++i)
		{
			Barrier(targets[i].image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
			attachments[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
			attachments[i].imageView = targets[i].view;
			attachments[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			attachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
			attachments[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			for (float &v : attachments[i].clearValue.color.float32)
				v = -12345.0f;
		}
		VkRenderingInfo renderingInfo = {VK_STRUCTURE_TYPE_RENDERING_INFO};
		renderingInfo.renderArea = scissor;
		renderingInfo.layerCount = 1;
		renderingInfo.colorAttachmentCount = targetCount;
		renderingInfo.pColorAttachments = attachments;
		vkCmdBeginRendering(cmd, &renderingInfo);
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
		vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 3, sets, 0, nullptr);
		if (vertex)
		{
			const VkDeviceSize zero = 0, size = FEEDBACK_ROWS * 16;
			vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer.buffer, &zero);
			BindTransformFeedbackBuffers(cmd, 0, 1, &readback.buffer, &zero, &size);
			BeginTransformFeedback(cmd, 0, 0, nullptr, nullptr);
			// first vertex 3, instance 5: Direct3D's SV_VertexID and SV_InstanceID are still 0 (the compiled shader
			// subtracts BaseVertex and BaseInstance)
			vkCmdDraw(cmd, 1, 1, 3, 5);
			EndTransformFeedback(cmd, 0, 0, nullptr, nullptr);
		}
		else
			vkCmdDraw(cmd, 3, 1, 0, 0);
		vkCmdEndRendering(cmd);
		for (uint32_t i = 0; i < targetCount; ++i)
		{
			Barrier(targets[i].image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
			VkBufferImageCopy copy = {};
			copy.bufferOffset = 64 * i;
			copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
			copy.imageExtent = {2, 2, 1};
			vkCmdCopyImageToBuffer(cmd, targets[i].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy);
		}
	}
	memset(readback.mapped, 0, 32 * 16);
	Submit();
	result.values.assign(32 * 4, 0.0f);
	if (ran)
		memcpy(result.values.data(), readback.mapped, 32 * 16);
	result.status = ran ? 0 : 2;

	if (ran)
		vkDestroyPipeline(device, pipeline, nullptr);
	vkDestroyShaderModule(device, module, nullptr);
	vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
	for (VkDescriptorSetLayout layout : layouts)
		vkDestroyDescriptorSetLayout(device, layout, nullptr);
	for (Image &texture : textures)
		if (texture.image)
			Destroy(texture);
	return ran;
}

template <class T> bool ReadValue(FILE *f, T &value)
{
	return fread(&value, sizeof(T), 1, f) == 1;
}

}  // namespace

int main(int argc, char **argv)
{
	if (argc != 4)
	{
		fprintf(stderr, "usage: shader_runner <cases.bin> <results.bin> <passthrough_vs.spv>\n");
		return 2;
	}
	InitVulkan();
	for (Image &target : targets)
		target = MakeImage(VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R32G32B32A32_SFLOAT, 4, 1, VK_SAMPLE_COUNT_1_BIT,
		                   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT);
	for (Buffer &b : constantBuffers)
		b = MakeBuffer(4096 * 16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);  // Direct3D's limit: 4096 float4
	inputBuffer = MakeBuffer(sizeof(Case::inputs), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
	vertexBuffer = MakeBuffer(256, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
	readback = MakeBuffer(32 * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT);
	tessBuffer = MakeBuffer(sizeof(Case::tessData), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	hullResults = MakeBuffer(2 * HULL_ROWS * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	for (Buffer &b : rawBuffers)
		b = MakeBuffer(sizeof(Case::raw[0]), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	coordFeedback = MakeBuffer(MAX_POINTS * FEEDBACK_ROWS * 16, VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT);
	domainFeedback = MakeBuffer(MAX_POINTS * FEEDBACK_ROWS * 16, VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT);
	{
		FILE *f = fopen(argv[3], "rb");
		if (!f)
			return 2;
		std::vector<uint32_t> words(1 << 16);
		const size_t n = fread(words.data(), 4, words.size(), f);
		fclose(f);
		passthrough = Module(words.data(), n);
	}
	FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[2], "wb");
	uint32_t magic, count;
	if (!in || !out || !ReadValue(in, magic) || !ReadValue(in, count) || magic != 0x43533654)
		return 2;
	static Case c;
	uint32_t ran = 0;
	for (uint32_t i = 0; i < count; ++i)
	{
		uint32_t length;
		if (!ReadValue(in, length) || length > 4096)
			return 2;
		c.path.resize(length);
		uint32_t bufferMask;
		if (fread(&c.path[0], 1, length, in) != length || !ReadValue(in, bufferMask) || bufferMask >> 14)
			return 2;
		for (uint32_t b = 0; b < 14; ++b)
		{
			uint32_t rows = 0;
			if (bufferMask >> b & 1 && (!ReadValue(in, rows) || rows == 0 || rows > 4096))
				return 2;
			c.constants[b].resize(rows * 4);
			if (rows && fread(c.constants[b].data(), 16, rows, in) != rows)
				return 2;
		}
		if (!ReadValue(in, c.inputs) || !ReadValue(in, c.textures) || !ReadValue(in, c.tessellation) || c.tessellation > 1)
			return 2;
		if (c.tessellation)
		{
			if (!ReadValue(in, c.tessData) || !ReadValue(in, c.raw))
				return 2;
			for (std::string &path : c.harness)
			{
				if (!ReadValue(in, length) || length > 4096)
					return 2;
				path.resize(length);
				if (length && fread(&path[0], 1, length, in) != length)
					return 2;
			}
		}
		Result result = {};
		ran += Run(c, result);
		const uint32_t rows = uint32_t(result.values.size() / 4);
		fwrite(&result.status, 4, 1, out);
		fwrite(&rows, 4, 1, out);
		fwrite(result.values.data(), 16, rows, out);
	}
	fclose(out);
	fprintf(stderr, "%u of %u cases ran\n", ran, count);
	return 0;
}
