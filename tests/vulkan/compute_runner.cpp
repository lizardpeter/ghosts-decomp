// tests/vulkan/compute_runner.cpp: runs the game's compute shaders, compiled by enhanced/gfx_vk/dxbc_spirv.cpp, on a
// Vulkan device and writes their unordered access views back, for tests/vulkan/test_compute_shaders.py to compare
// with the reference interpreter (tools/shaders/sm4.py). Host build, any Vulkan 1.3 device (CI: Mesa lavapipe).
//
//   compute_runner <cases.bin> <results.bin>
//
// cases.bin: u32 'T6CS', u32 count, then per case
//   u32 pathLength, path (the DXBC file), u32 groups[3] (the dispatch),
//   u32 constantMask, per set bit n (cb<n>, n < 14): u32 rows, float [rows][4];
//   u32 bufferMask, per set bit n (t<n>, n < 32): u32 words, u32 [words];
//   u32 uavMask, per set bit n (u<n>, n < 8): u32 words, u32 [words] (the contents before the dispatch)
// results.bin: per case u32 status (0 ran, 1 not compiled: reason on stderr), then per set bit of uavMask: u32 words,
//   u32 [words] after the dispatch
//
// No robust buffer access: the converter bounds every buffer access itself (a read past the end gives 0, a write
// there does nothing, as Direct3D defines), and a device that did it anyway would hide a missing check.
#include "enhanced/gfx_vk/dxbc_spirv.h"

#include <vulkan/vulkan.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(call)                                                                       \
	do                                                                                    \
	{                                                                                     \
		const VkResult check_result = (call);                                             \
		if (check_result != VK_SUCCESS)                                                   \
		{                                                                                 \
			fprintf(stderr, "%s:%d: %s = %d\n", __FILE__, __LINE__, #call, check_result); \
			exit(3);                                                                      \
		}                                                                                 \
	} while (0)

namespace {

// one descriptor set: cb<n> at n, t<n> at 16 + n, u<n> at 48 + n (textures and samplers are unused by compute code)
const gfxvk::ShaderBindings kBindings = {0, 0, 0, 100, 0, 200, 0, 16, 0, 48};

VkInstance instance;
VkPhysicalDevice physical;
VkDevice device;
VkQueue queue;
uint32_t queueFamily;
VkCommandPool commandPool;
VkCommandBuffer cmd;
VkPhysicalDeviceMemoryProperties memoryProperties;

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
	VkDeviceSize size;
};

Buffer MakeBuffer(VkDeviceSize size, VkBufferUsageFlags usage)
{
	Buffer b = {};
	b.size = size;
	VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size = size;
	info.usage = usage;
	CHECK(vkCreateBuffer(device, &info, nullptr, &b.buffer));
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements(device, b.buffer, &req);
	VkMemoryAllocateInfo alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc.allocationSize = req.size;
	alloc.memoryTypeIndex =
		MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	CHECK(vkAllocateMemory(device, &alloc, nullptr, &b.memory));
	CHECK(vkBindBufferMemory(device, b.buffer, b.memory, 0));
	CHECK(vkMapMemory(device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped));
	return b;
}

void Destroy(Buffer &b)
{
	vkDestroyBuffer(device, b.buffer, nullptr);
	vkFreeMemory(device, b.memory, nullptr);
	b = {};
}

void InitVulkan()
{
	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.apiVersion = VK_API_VERSION_1_3;
	VkInstanceCreateInfo instanceInfo = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	instanceInfo.pApplicationInfo = &app;
	CHECK(vkCreateInstance(&instanceInfo, nullptr, &instance));
	uint32_t count = 1;
	const VkResult r = vkEnumeratePhysicalDevices(instance, &count, &physical);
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
		if (families[queueFamily].queueFlags & VK_QUEUE_COMPUTE_BIT)
			break;
	const float priority = 1;
	VkDeviceQueueCreateInfo queueInfo = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	queueInfo.queueFamilyIndex = queueFamily;
	queueInfo.queueCount = 1;
	queueInfo.pQueuePriorities = &priority;
	VkDeviceCreateInfo deviceInfo = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	deviceInfo.queueCreateInfoCount = 1;
	deviceInfo.pQueueCreateInfos = &queueInfo;
	CHECK(vkCreateDevice(physical, &deviceInfo, nullptr, &device));
	vkGetDeviceQueue(device, queueFamily, 0, &queue);
	VkCommandPoolCreateInfo poolInfo = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	poolInfo.queueFamilyIndex = queueFamily;
	CHECK(vkCreateCommandPool(device, &poolInfo, nullptr, &commandPool));
	VkCommandBufferAllocateInfo cmdInfo = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	cmdInfo.commandPool = commandPool;
	cmdInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cmdInfo.commandBufferCount = 1;
	CHECK(vkAllocateCommandBuffers(device, &cmdInfo, &cmd));
}

struct Reader
{
	const std::vector<uint8_t> &data;
	size_t at;
	uint32_t U32()
	{
		uint32_t v;
		if (at + 4 > data.size())
		{
			fprintf(stderr, "cases.bin ends early\n");
			exit(3);
		}
		memcpy(&v, data.data() + at, 4);
		at += 4;
		return v;
	}
	const uint8_t *Bytes(size_t n)
	{
		if (at + n > data.size())
		{
			fprintf(stderr, "cases.bin ends early\n");
			exit(3);
		}
		const uint8_t *p = data.data() + at;
		at += n;
		return p;
	}
};

std::vector<uint8_t> ReadFile(const char *path)
{
	std::vector<uint8_t> data;
	FILE *f = fopen(path, "rb");
	if (!f)
		return data;
	uint8_t buffer[65536];
	for (size_t n; (n = fread(buffer, 1, sizeof(buffer), f)) > 0;)
		data.insert(data.end(), buffer, buffer + n);
	fclose(f);
	return data;
}

struct Binding
{
	uint32_t binding;
	VkDescriptorType type;
	Buffer buffer;
};

// One case: compile, bind everything at its binding, dispatch, read the UAVs back.
void RunCase(Reader &in, FILE *out, std::vector<uint8_t> &arena)
{
	const uint32_t pathLength = in.U32();
	const std::string path((const char *)in.Bytes(pathLength), pathLength);
	uint32_t groups[3];
	for (uint32_t &g : groups)
		g = in.U32();
	std::vector<Binding> bindings;
	std::vector<uint32_t> uavs;  // indices into bindings, in register order
	const uint32_t constantMask = in.U32();
	for (uint32_t n = 0; n < 14; ++n)
		if (constantMask & (1u << n))
		{
			const uint32_t rows = in.U32();
			Buffer b = MakeBuffer(rows ? rows * 16 : 16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
			memcpy(b.mapped, in.Bytes(rows * 16), rows * 16);
			bindings.push_back({n, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, b});
		}
	for (uint32_t kind = 0; kind < 2; ++kind)  // t registers, then u registers
	{
		const uint32_t mask = in.U32();
		for (uint32_t n = 0; n < (kind ? 8u : 32u); ++n)
			if (mask & (1u << n))
			{
				const uint32_t words = in.U32();
				Buffer b = MakeBuffer(words ? words * 4 : 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
				b.size = words * 4;
				memcpy(b.mapped, in.Bytes(words * 4), words * 4);
				if (kind)
					uavs.push_back((uint32_t)bindings.size());
				bindings.push_back({(kind ? 48u : 16u) + n, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, b});
			}
	}

	std::vector<uint8_t> dxbc = ReadFile(path.c_str());
	gfxvk::Arena a = {arena.data(), arena.size(), 0};
	gfxvk::ShaderResult result;
	const bool compiled = !dxbc.empty() && gfxvk::DxbcToSpirv(dxbc.data(), dxbc.size(), kBindings, a, result) &&
	                      result.info.stage == gfxvk::SHADER_STAGE_COMPUTE;
	const uint32_t status = compiled ? 0 : 1;
	fwrite(&status, 4, 1, out);
	if (!compiled)
	{
		fprintf(stderr, "%s: not compiled: %s\n", path.c_str(), dxbc.empty() ? "unreadable" : result.error);
		for (Binding &b : bindings)
			Destroy(b.buffer);
		return;
	}

	// the layout holds what the shader declares; the case binds what it was given
	std::vector<VkDescriptorSetLayoutBinding> layoutBindings;
	for (const Binding &b : bindings)
		layoutBindings.push_back({b.binding, b.type, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
	VkDescriptorSetLayoutCreateInfo setInfo = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	setInfo.bindingCount = (uint32_t)layoutBindings.size();
	setInfo.pBindings = layoutBindings.data();
	VkDescriptorSetLayout setLayout;
	CHECK(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout));
	VkPipelineLayoutCreateInfo layoutInfo = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	layoutInfo.setLayoutCount = 1;
	layoutInfo.pSetLayouts = &setLayout;
	VkPipelineLayout layout;
	CHECK(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout));
	VkShaderModuleCreateInfo moduleInfo = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	moduleInfo.codeSize = result.wordCount * 4;
	moduleInfo.pCode = result.words;
	VkShaderModule module;
	CHECK(vkCreateShaderModule(device, &moduleInfo, nullptr, &module));
	VkComputePipelineCreateInfo pipelineInfo = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
	pipelineInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
	pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	pipelineInfo.stage.module = module;
	pipelineInfo.stage.pName = "main";
	pipelineInfo.layout = layout;
	VkPipeline pipeline;
	CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline));

	VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 16}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 48}};
	VkDescriptorPoolCreateInfo poolInfo = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	poolInfo.maxSets = 1;
	poolInfo.poolSizeCount = 2;
	poolInfo.pPoolSizes = sizes;
	VkDescriptorPool pool;
	CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));
	VkDescriptorSetAllocateInfo allocInfo = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	allocInfo.descriptorPool = pool;
	allocInfo.descriptorSetCount = 1;
	allocInfo.pSetLayouts = &setLayout;
	VkDescriptorSet set;
	CHECK(vkAllocateDescriptorSets(device, &allocInfo, &set));
	std::vector<VkDescriptorBufferInfo> infos(bindings.size());
	std::vector<VkWriteDescriptorSet> writes(bindings.size());
	for (size_t i = 0; i < bindings.size(); ++i)
	{
		// the whole buffer: a storage buffer's OpArrayLength is its size in words
		infos[i] = {bindings[i].buffer.buffer, 0, bindings[i].buffer.size ? bindings[i].buffer.size : VK_WHOLE_SIZE};
		writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		writes[i].dstSet = set;
		writes[i].dstBinding = bindings[i].binding;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = bindings[i].type;
		writes[i].pBufferInfo = &infos[i];
	}
	vkUpdateDescriptorSets(device, (uint32_t)writes.size(), writes.data(), 0, nullptr);

	VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	CHECK(vkBeginCommandBuffer(cmd, &begin));
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
	vkCmdDispatch(cmd, groups[0], groups[1], groups[2]);
	VkMemoryBarrier barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0,
	                     nullptr, 0, nullptr);
	CHECK(vkEndCommandBuffer(cmd));
	VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit.commandBufferCount = 1;
	submit.pCommandBuffers = &cmd;
	CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
	CHECK(vkQueueWaitIdle(queue));
	CHECK(vkResetCommandBuffer(cmd, 0));

	for (uint32_t i : uavs)
	{
		const uint32_t words = (uint32_t)(bindings[i].buffer.size / 4);
		fwrite(&words, 4, 1, out);
		fwrite(bindings[i].buffer.mapped, 4, words, out);
	}
	vkDestroyDescriptorPool(device, pool, nullptr);
	vkDestroyPipeline(device, pipeline, nullptr);
	vkDestroyShaderModule(device, module, nullptr);
	vkDestroyPipelineLayout(device, layout, nullptr);
	vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
	for (Binding &b : bindings)
		Destroy(b.buffer);
}

}  // namespace

int main(int argc, char **argv)
{
	if (argc != 3)
	{
		fprintf(stderr, "usage: compute_runner <cases.bin> <results.bin>\n");
		return 2;
	}
	const std::vector<uint8_t> data = ReadFile(argv[1]);
	Reader in = {data, 0};
	if (in.U32() != 0x53433654u)  // 'T6CS'
	{
		fprintf(stderr, "%s: not a cases file\n", argv[1]);
		return 2;
	}
	const uint32_t count = in.U32();
	FILE *out = fopen(argv[2], "wb");
	if (!out)
		return 2;
	InitVulkan();
	std::vector<uint8_t> arena(16u << 20);
	for (uint32_t i = 0; i < count; ++i)
		RunCase(in, out, arena);
	fclose(out);
	vkDestroyCommandPool(device, commandPool, nullptr);
	vkDestroyDevice(device, nullptr);
	vkDestroyInstance(instance, nullptr);
	return 0;
}
