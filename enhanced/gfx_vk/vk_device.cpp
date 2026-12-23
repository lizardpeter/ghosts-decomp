// The Vulkan device: start-up, device memory, frames and the swap chain (vk_device.h, docs/vulkan.md).

#include <string.h>

#include "vk_device.h"
#include "vk_platform.h"

GfxVkContext gfxVk;

// ---- small things ------------------------------------------------------------------------------------------
void GfxVkLock_Take(GfxVkLock *lock)
{
	while (__atomic_test_and_set(&lock->held, __ATOMIC_ACQUIRE))
		;
}

void GfxVkLock_Give(GfxVkLock *lock)
{
	__atomic_clear(&lock->held, __ATOMIC_RELEASE);
}

static void Lock(GfxVkLock *lock)
{
	GfxVkLock_Take(lock);
}

static void Unlock(GfxVkLock *lock)
{
	GfxVkLock_Give(lock);
}

// vkQueueSubmit2 and vkQueuePresentKHR on the one queue: the render thread's frames and other threads' one-off
// uploads (GfxVk_Submit)
static GfxVkLock s_queueLock;

void GfxVk_SetError(const char *what, int result)
{
	char *out = gfxVk.error;
	char *end = gfxVk.error + sizeof(gfxVk.error) - 16;
	while (*what && out < end)
		*out++ = *what++;
	if (result)
	{
		*out++ = ' ';
		*out++ = '(';
		unsigned int value = (unsigned int)(result < 0 ? -result : result);
		if (result < 0)
			*out++ = '-';
		char digits[12];
		int count = 0;
		do
		{
			digits[count++] = (char)('0' + value % 10);
			value /= 10;
		} while (value);
		while (count)
			*out++ = digits[--count];
		*out++ = ')';
	}
	*out = 0;
	GfxVkPlatform_Log(gfxVk.error);
}

static bool Fail(const char *what, int result = 0)
{
	GfxVk_SetError(what, result);
	return false;
}

static bool HasName(const char *name, const VkExtensionProperties *list, u32 count)
{
	for (u32 i = 0; i < count; i++)
		if (!strcmp(list[i].extensionName, name))
			return true;
	return false;
}

// ---- device memory -----------------------------------------------------------------------------------------
// Memory comes from the driver in large blocks, one list of free ranges per block, first fit. An allocation larger
// than a block gets a block of its own. A block whose last allocation is freed goes back to the driver.
struct MemoryRange
{
	VkDeviceSize offset, size;
};

struct MemoryBlock
{
	VkDeviceMemory memory;
	VkDeviceSize size;
	u32 type;
	void *mapped;
	MemoryRange *free;
	u32 freeCount, freeCapacity;
	u32 live;
};

static MemoryBlock s_blocks[GFXVK_MAX_BLOCKS];
static GfxVkLock s_memoryLock;
static u64 s_bytesInUse, s_bytesReserved;

static VkDeviceSize AlignUp(VkDeviceSize value, VkDeviceSize alignment)
{
	return (value + alignment - 1) / alignment * alignment;
}

static bool AddFree(MemoryBlock *block, VkDeviceSize offset, VkDeviceSize size)
{
	// keep the list sorted by offset and merge with the neighbours
	u32 at = 0;
	while (at < block->freeCount && block->free[at].offset < offset)
		at++;
	if (at > 0 && block->free[at - 1].offset + block->free[at - 1].size == offset)
	{
		block->free[at - 1].size += size;
		if (at < block->freeCount && block->free[at].offset == offset + size)
		{
			block->free[at - 1].size += block->free[at].size;
			memmove(&block->free[at], &block->free[at + 1], (block->freeCount - at - 1) * sizeof(MemoryRange));
			block->freeCount--;
		}
		return true;
	}
	if (at < block->freeCount && block->free[at].offset == offset + size)
	{
		block->free[at].offset = offset;
		block->free[at].size += size;
		return true;
	}
	if (block->freeCount == block->freeCapacity)
	{
		u32 capacity = block->freeCapacity ? block->freeCapacity * 2 : 16;
		MemoryRange *grown = (MemoryRange *)GfxVkPlatform_Realloc(block->free, capacity * sizeof(MemoryRange));
		if (!grown)
			return false;
		block->free = grown;
		block->freeCapacity = capacity;
	}
	memmove(&block->free[at + 1], &block->free[at], (block->freeCount - at) * sizeof(MemoryRange));
	block->free[at].offset = offset;
	block->free[at].size = size;
	block->freeCount++;
	return true;
}

static bool TakeFromBlock(MemoryBlock *block, u32 index, VkDeviceSize size, VkDeviceSize alignment,
	GfxVkAllocation *out)
{
	for (u32 i = 0; i < block->freeCount; i++)
	{
		MemoryRange range = block->free[i];
		VkDeviceSize start = AlignUp(range.offset, alignment);
		if (start + size > range.offset + range.size)
			continue;
		// the range becomes what is left before and after
		memmove(&block->free[i], &block->free[i + 1], (block->freeCount - i - 1) * sizeof(MemoryRange));
		block->freeCount--;
		if (start > range.offset && !AddFree(block, range.offset, start - range.offset))
			return false;
		VkDeviceSize end = start + size;
		if (end < range.offset + range.size && !AddFree(block, end, range.offset + range.size - end))
			return false;
		block->live++;
		out->memory = block->memory;
		out->offset = start;
		out->size = size;
		out->mapped = block->mapped ? (char *)block->mapped + start : nullptr;
		out->block = index + 1;
		s_bytesInUse += size;
		return true;
	}
	return false;
}

static bool MemoryAllocLocked(const VkMemoryRequirements *requirements, VkMemoryPropertyFlags properties,
	GfxVkAllocation *out)
{
	u32 type = VK_MAX_MEMORY_TYPES;
	for (u32 i = 0; i < gfxVk.memory.memoryTypeCount; i++)
	{
		if ((requirements->memoryTypeBits >> i & 1)
			&& (gfxVk.memory.memoryTypes[i].propertyFlags & properties) == properties)
		{
			type = i;
			break;
		}
	}
	if (type == VK_MAX_MEMORY_TYPES)
		return Fail("no memory type for an allocation");
	// buffers and images share blocks, so everything keeps the granularity the device asks between the two
	VkDeviceSize alignment = requirements->alignment;
	if (alignment < gfxVk.properties.limits.bufferImageGranularity)
		alignment = gfxVk.properties.limits.bufferImageGranularity;
	VkDeviceSize size = AlignUp(requirements->size, alignment);
	u32 empty = GFXVK_MAX_BLOCKS;
	for (u32 i = 0; i < GFXVK_MAX_BLOCKS; i++)
	{
		MemoryBlock *block = &s_blocks[i];
		if (!block->memory)
		{
			if (empty == GFXVK_MAX_BLOCKS)
				empty = i;
			continue;
		}
		if (block->type == type && TakeFromBlock(block, i, size, alignment, out))
			return true;
	}
	if (empty == GFXVK_MAX_BLOCKS)
		return Fail("out of device memory blocks");
	MemoryBlock *block = &s_blocks[empty];
	VkMemoryAllocateInfo info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	info.allocationSize = size > GFXVK_MEMORY_BLOCK ? size : (VkDeviceSize)GFXVK_MEMORY_BLOCK;
	info.memoryTypeIndex = type;
	VkResult result = vk.AllocateMemory(gfxVk.device, &info, nullptr, &block->memory);
	if (result != VK_SUCCESS)
		return Fail("vkAllocateMemory", result);
	block->size = info.allocationSize;
	block->type = type;
	block->mapped = nullptr;
	block->freeCount = 0;
	block->live = 0;
	if (gfxVk.memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
	{
		result = vk.MapMemory(gfxVk.device, block->memory, 0, VK_WHOLE_SIZE, 0, &block->mapped);
		if (result != VK_SUCCESS)
		{
			vk.FreeMemory(gfxVk.device, block->memory, nullptr);
			block->memory = VK_NULL_HANDLE;
			return Fail("vkMapMemory", result);
		}
	}
	s_bytesReserved += block->size;
	if (!AddFree(block, 0, block->size) || !TakeFromBlock(block, empty, size, alignment, out))
		return Fail("device memory bookkeeping");
	return true;
}

bool GfxVkMemory_Alloc(const VkMemoryRequirements *requirements, VkMemoryPropertyFlags properties,
	GfxVkAllocation *out)
{
	Lock(&s_memoryLock);
	bool ok = MemoryAllocLocked(requirements, properties, out);
	Unlock(&s_memoryLock);
	return ok;
}

void GfxVkMemory_Free(GfxVkAllocation *allocation)
{
	if (!allocation->block)
		return;
	Lock(&s_memoryLock);
	MemoryBlock *block = &s_blocks[allocation->block - 1];
	AddFree(block, allocation->offset, allocation->size);
	s_bytesInUse -= allocation->size;
	if (--block->live == 0)
	{
		vk.FreeMemory(gfxVk.device, block->memory, nullptr);  // unmaps it too
		s_bytesReserved -= block->size;
		GfxVkPlatform_Free(block->free);
		memset(block, 0, sizeof(*block));
	}
	Unlock(&s_memoryLock);
	memset(allocation, 0, sizeof(*allocation));
}

u64 GfxVkMemory_BytesInUse()
{
	return s_bytesInUse;
}

u64 GfxVkMemory_BytesReserved()
{
	return s_bytesReserved;
}

// ---- retiring resources ------------------------------------------------------------------------------------
// A buffer or image the engine frees may still be read by commands already recorded or queued. It is put on the
// recording frame's list and destroyed when that frame slot comes round again, after its fence. Any thread retires
// (zone loading frees a staging buffer for every upload), so the render thread never walks a list the others can
// reach: BeginFrame makes a slot current and takes its old list in one step, under the lock.
static GfxVkLock s_retireLock;
static GfxVkRetired *s_spareList;  // the list last destroyed, empty: the next slot's
static u32 s_spareCapacity;

static void Retire(const GfxVkRetired *item)
{
	Lock(&s_retireLock);
	GfxVkFrame *frame = &gfxVk.frames[gfxVk.frame];
	if (frame->retiredCount == frame->retiredCapacity)
	{
		u32 capacity = frame->retiredCapacity ? frame->retiredCapacity * 2 : 64;
		GfxVkRetired *grown = (GfxVkRetired *)GfxVkPlatform_Realloc(frame->retired, capacity * sizeof(GfxVkRetired));
		if (!grown)
		{
			Unlock(&s_retireLock);
			Fail("out of memory retiring a resource");
			return;  // leaked rather than destroyed under the GPU
		}
		frame->retired = grown;
		frame->retiredCapacity = capacity;
	}
	frame->retired[frame->retiredCount++] = *item;
	Unlock(&s_retireLock);
}

static void DestroyRetired(GfxVkRetired *list, u32 count)
{
	for (u32 i = 0; i < count; i++)
	{
		GfxVkRetired *item = &list[i];
		if (item->view)
			vk.DestroyImageView(gfxVk.device, item->view, nullptr);
		if (item->buffer)
			vk.DestroyBuffer(gfxVk.device, item->buffer, nullptr);
		if (item->image)
			vk.DestroyImage(gfxVk.device, item->image, nullptr);
		GfxVkMemory_Free(&item->allocation);
	}
}

void GfxVkBuffer_Destroy(GfxVkBuffer *buffer)
{
	if (!buffer->buffer)
		return;
	GfxVkRetired item = {};
	item.buffer = buffer->buffer;
	item.allocation = buffer->allocation;
	Retire(&item);
	memset(buffer, 0, sizeof(*buffer));
}

void GfxVkBuffer_DestroyNow(GfxVkBuffer *buffer)
{
	if (!buffer->buffer)
		return;
	vk.DestroyBuffer(gfxVk.device, buffer->buffer, nullptr);
	GfxVkMemory_Free(&buffer->allocation);
	memset(buffer, 0, sizeof(*buffer));
}

void GfxVkImage_Destroy(GfxVkImage *image)
{
	if (!image->image)
		return;
	GfxVkRetired item = {};
	item.view = image->view;
	if (image->ownsImage)
	{
		item.image = image->image;
		item.allocation = image->allocation;
	}
	Retire(&item);
	memset(image, 0, sizeof(*image));
}

// ---- the upload ring ---------------------------------------------------------------------------------------
// Taken from any thread that records for the frame (the render thread and the workers' command lists).
static GfxVkLock s_uploadLock;

bool GfxVkUpload_Alloc(VkDeviceSize size, VkDeviceSize alignment, GfxVkUpload *out)
{
	Lock(&s_uploadLock);
	GfxVkFrame *frame = &gfxVk.frames[gfxVk.frame];
	VkDeviceSize start = AlignUp(frame->uploadUsed, alignment ? alignment : 1);
	if (start + size > frame->upload.size)
	{
		Unlock(&s_uploadLock);
		return Fail("the frame's upload ring is full");
	}
	frame->uploadUsed = start + size;
	Unlock(&s_uploadLock);
	out->buffer = frame->upload.buffer;
	out->offset = start;
	out->data = (char *)frame->upload.allocation.mapped + start;
	return true;
}

// ---- waiting for the GPU in mid-frame ---------------------------------------------------------------------------
// Submits what the frame has recorded so far and waits for it, then goes on recording the same frame in the same
// command buffer (its pool reset: everything it held has finished). The frame's upload ring and descriptor sets
// are kept: commands recorded since may still use them. The first submission of a frame waits for its swap chain
// image, as the frame's own would.
VkCommandBuffer GfxVk_SubmitMidFrame()
{
	GfxVkFrame *frame = &gfxVk.frames[gfxVk.frame];
	vk.EndCommandBuffer(frame->cmd);
	VkCommandBufferSubmitInfo cmd = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
	cmd.commandBuffer = frame->cmd;
	VkSemaphoreSubmitInfo wait = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
	wait.semaphore = gfxVk.swap.acquired[gfxVk.frame];
	wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	VkSubmitInfo2 submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
	submit.commandBufferInfoCount = 1;
	submit.pCommandBufferInfos = &cmd;
	if (gfxVk.swap.imageAcquired && !frame->acquireWaited)
	{
		submit.waitSemaphoreInfoCount = 1;
		submit.pWaitSemaphoreInfos = &wait;
		frame->acquireWaited = true;
	}
	Lock(&s_queueLock);
	VkResult result = vk.QueueSubmit2(gfxVk.queue, 1, &submit, frame->fence);
	Unlock(&s_queueLock);
	if (result == VK_SUCCESS)
		vk.WaitForFences(gfxVk.device, 1, &frame->fence, VK_TRUE, ~0ull);
	else
		Fail("vkQueueSubmit2", result);
	vk.ResetFences(gfxVk.device, 1, &frame->fence);
	vk.ResetCommandPool(gfxVk.device, frame->pool, 0);
	VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vk.BeginCommandBuffer(frame->cmd, &begin);
	return frame->cmd;
}

// Waits for every frame submitted so far.
void GfxVk_WaitSubmitted()
{
	for (u32 i = 0; i < GFXVK_FRAMES; i++)
		if (gfxVk.frames[i].submitted)
			vk.WaitForFences(gfxVk.device, 1, &gfxVk.frames[i].fence, VK_TRUE, ~0ull);
}

// ---- one-off submissions -------------------------------------------------------------------------------------
// A command buffer of its own, submitted and waited for: what a resource's initial contents need when it is made,
// from whatever thread makes it (zone loading), outside the frames.
bool GfxVk_Submit(void (*record)(VkCommandBuffer cmd, void *context), void *context)
{
	VkCommandPoolCreateInfo poolInfo = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
	poolInfo.queueFamilyIndex = gfxVk.queueFamily;
	VkCommandPool pool;
	VkResult result = vk.CreateCommandPool(gfxVk.device, &poolInfo, nullptr, &pool);
	if (result != VK_SUCCESS)
		return Fail("vkCreateCommandPool", result);
	VkCommandBufferAllocateInfo alloc = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	alloc.commandPool = pool;
	alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	alloc.commandBufferCount = 1;
	VkCommandBuffer cmd;
	vk.AllocateCommandBuffers(gfxVk.device, &alloc, &cmd);
	VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vk.BeginCommandBuffer(cmd, &begin);
	record(cmd, context);
	vk.EndCommandBuffer(cmd);
	VkFenceCreateInfo fenceInfo = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	VkFence fence;
	vk.CreateFence(gfxVk.device, &fenceInfo, nullptr, &fence);
	VkCommandBufferSubmitInfo cmdInfo = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
	cmdInfo.commandBuffer = cmd;
	VkSubmitInfo2 submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
	submit.commandBufferInfoCount = 1;
	submit.pCommandBufferInfos = &cmdInfo;
	Lock(&s_queueLock);
	result = vk.QueueSubmit2(gfxVk.queue, 1, &submit, fence);
	Unlock(&s_queueLock);
	if (result == VK_SUCCESS)
		vk.WaitForFences(gfxVk.device, 1, &fence, VK_TRUE, ~0ull);
	vk.DestroyFence(gfxVk.device, fence, nullptr);
	vk.DestroyCommandPool(gfxVk.device, pool, nullptr);
	return result == VK_SUCCESS || Fail("vkQueueSubmit2", result);
}

// ---- start-up ----------------------------------------------------------------------------------------------
static bool CreateInstance(const GfxVkInitParms *parms, const char *surfaceExtension)
{
	const char *missing = GfxVk_LoadGlobalFunctions();
	if (missing)
		return Fail(missing);
	const char *extensions[3];
	u32 extensionCount = 0;
	if (surfaceExtension)
	{
		extensions[extensionCount++] = "VK_KHR_surface";
		extensions[extensionCount++] = surfaceExtension;
		VkExtensionProperties available[64];
		u32 count = 64;
		vk.EnumerateInstanceExtensionProperties(nullptr, &count, available);
		gfxVk.surfaceCapabilities2 = HasName("VK_KHR_get_surface_capabilities2", available, count);
		if (gfxVk.surfaceCapabilities2)
			extensions[extensionCount++] = "VK_KHR_get_surface_capabilities2";
	}
	const char *layers[1];
	u32 layerCount = 0;
	if (parms->validation)
	{
		VkLayerProperties available[64];
		u32 count = 64;
		vk.EnumerateInstanceLayerProperties(&count, available);
		for (u32 i = 0; i < count; i++)
			if (!strcmp(available[i].layerName, "VK_LAYER_KHRONOS_validation"))
				layers[layerCount++] = "VK_LAYER_KHRONOS_validation";
	}
	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.pApplicationName = "Call of Duty: Ghosts";
	app.pEngineName = "t7";
	app.apiVersion = VK_API_VERSION_1_3;
	VkInstanceCreateInfo info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	info.pApplicationInfo = &app;
	info.enabledExtensionCount = extensionCount;
	info.ppEnabledExtensionNames = extensions;
	info.enabledLayerCount = layerCount;
	info.ppEnabledLayerNames = layers;
	VkResult result = vk.CreateInstance(&info, nullptr, &gfxVk.instance);
	if (result != VK_SUCCESS)
		return Fail("vkCreateInstance", result);
	missing = GfxVk_LoadInstanceFunctions(gfxVk.instance, surfaceExtension != nullptr);
	return missing ? Fail(missing) : true;
}

// The first queue family that draws and computes and, with a surface, presents to it.
static bool FindQueueFamily(VkPhysicalDevice gpu, VkSurfaceKHR surface, u32 *family)
{
	VkQueueFamilyProperties families[32];
	u32 count = 32;
	vk.GetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
	for (u32 i = 0; i < count; i++)
	{
		const VkQueueFlags wanted = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
		if ((families[i].queueFlags & wanted) != wanted)
			continue;
		if (surface)
		{
			VkBool32 presents = VK_FALSE;
			vk.GetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &presents);
			if (!presents)
				continue;
		}
		*family = i;
		return true;
	}
	return false;
}

// A discrete GPU before an integrated one before anything else; each must be Vulkan 1.3 with a usable queue.
static bool PickGpu(VkSurfaceKHR surface)
{
	VkPhysicalDevice gpus[16];
	u32 count = 16;
	vk.EnumeratePhysicalDevices(gfxVk.instance, &count, gpus);
	int best = -1;
	for (u32 i = 0; i < count; i++)
	{
		VkPhysicalDeviceProperties properties;
		vk.GetPhysicalDeviceProperties(gpus[i], &properties);
		u32 family;
		if (properties.apiVersion < VK_API_VERSION_1_3 || !FindQueueFamily(gpus[i], surface, &family))
			continue;
		int score = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3
			: properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
		if (score > best)
		{
			best = score;
			gfxVk.gpu = gpus[i];
			gfxVk.properties = properties;
			gfxVk.queueFamily = family;
		}
	}
	return best >= 0 ? true : Fail("no Vulkan 1.3 GPU that can draw to the window");
}

static bool CreateDevice(bool withSwapChain)
{
	VkExtensionProperties available[512];
	u32 availableCount = 512;
	vk.EnumerateDeviceExtensionProperties(gfxVk.gpu, nullptr, &availableCount, available);
	const char *extensions[9];
	u32 extensionCount = 0;
	if (withSwapChain)
	{
		if (!HasName("VK_KHR_swapchain", available, availableCount))
			return Fail("the GPU has no VK_KHR_swapchain");
		extensions[extensionCount++] = "VK_KHR_swapchain";
	}
	// Reflex needs the swap chain it paces
	gfxVk.lowLatency2 = withSwapChain && HasName("VK_NV_low_latency2", available, availableCount);
	if (gfxVk.lowLatency2)
		extensions[extensionCount++] = "VK_NV_low_latency2";
	gfxVk.memoryBudget = HasName("VK_EXT_memory_budget", available, availableCount);
	if (gfxVk.memoryBudget)
		extensions[extensionCount++] = "VK_EXT_memory_budget";

	// Exclusive fullscreen; lists VK_KHR_win32_surface among what it needs, so only Windows drivers have it
	gfxVk.fullScreenExclusive = withSwapChain && gfxVk.surfaceCapabilities2
		&& HasName("VK_EXT_full_screen_exclusive", available, availableCount);
	if (gfxVk.fullScreenExclusive)
		extensions[extensionCount++] = "VK_EXT_full_screen_exclusive";
	// The frame waits for the display with these (GfxVk_WaitForPresent)
	const bool hasPresentWait = withSwapChain && HasName("VK_KHR_present_id", available, availableCount)
		&& HasName("VK_KHR_present_wait", available, availableCount);

	const bool hasClipControl = HasName("VK_EXT_depth_clip_enable", available, availableCount);
	VkPhysicalDeviceDepthClipEnableFeaturesEXT hasClip = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT};
	VkPhysicalDeviceVulkan12Properties properties12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
	VkPhysicalDeviceProperties2 properties2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
	properties2.pNext = &properties12;
	vk.GetPhysicalDeviceProperties2(gfxVk.gpu, &properties2);
	gfxVk.flushDenorms = properties12.shaderDenormFlushToZeroFloat32;
	const bool hasRobustness2 = HasName("VK_EXT_robustness2", available, availableCount);
	VkPhysicalDeviceRobustness2FeaturesEXT hasRobust = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
	hasClip.pNext = hasRobustness2 ? &hasRobust : nullptr;
	VkPhysicalDeviceVulkan13Features has13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	has13.pNext = hasClipControl ? (void *)&hasClip : hasRobustness2 ? (void *)&hasRobust : nullptr;
	VkPhysicalDeviceVulkan11Features has11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
	has11.pNext = &has13;
	VkPhysicalDevicePresentWaitFeaturesKHR hasWait = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR};
	hasWait.pNext = &has11;
	VkPhysicalDevicePresentIdFeaturesKHR hasId = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
	hasId.pNext = &hasWait;
	VkPhysicalDeviceFeatures2 has = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
	has.pNext = hasPresentWait ? (void *)&hasId : &has11;
	vk.GetPhysicalDeviceFeatures2(gfxVk.gpu, &has);
	if (!has13.dynamicRendering || !has13.synchronization2)
		return Fail("the GPU lacks dynamic rendering or synchronization2");
	// the converted shaders: discard demotes to a helper invocation, SV_InstanceID needs the base instance
	if (!has13.shaderDemoteToHelperInvocation || !has11.shaderDrawParameters)
		return Fail("the GPU lacks demote to helper invocation or shader draw parameters");

	// What the game's shaders and passes use (analysis/<build>/renderer): each is enabled where the GPU has it.
	// Tessellation and geometry shaders, compute with storage images and buffers, independent and dual-source blend.
	VkPhysicalDeviceFeatures *e = &gfxVk.enabled;
	const VkPhysicalDeviceFeatures *h = &has.features;
	e->geometryShader = h->geometryShader;
	e->tessellationShader = h->tessellationShader;
	e->samplerAnisotropy = h->samplerAnisotropy;
	e->textureCompressionBC = h->textureCompressionBC;
	e->independentBlend = h->independentBlend;
	e->dualSrcBlend = h->dualSrcBlend;
	e->depthClamp = h->depthClamp;
	e->depthBiasClamp = h->depthBiasClamp;
	e->fillModeNonSolid = h->fillModeNonSolid;
	e->imageCubeArray = h->imageCubeArray;
	e->multiDrawIndirect = h->multiDrawIndirect;
	e->drawIndirectFirstInstance = h->drawIndirectFirstInstance;
	e->fragmentStoresAndAtomics = h->fragmentStoresAndAtomics;
	e->vertexPipelineStoresAndAtomics = h->vertexPipelineStoresAndAtomics;
	e->shaderStorageImageExtendedFormats = h->shaderStorageImageExtendedFormats;
	e->shaderImageGatherExtended = h->shaderImageGatherExtended;
	e->shaderClipDistance = h->shaderClipDistance;
	e->shaderCullDistance = h->shaderCullDistance;
	e->sampleRateShading = h->sampleRateShading;
	e->occlusionQueryPrecise = h->occlusionQueryPrecise;

	// Direct3D clamps every pixel's depth (a pixel shader's oDepth too) to the viewport's depth range, and clips
	// primitives at the near and far planes unless the rasterizer state turns that off. Vulkan does both with depth
	// clamp on and the clip set apart (VK_EXT_depth_clip_enable); without the extension depth clamp also stops the
	// clipping, so it is only used where the state turns clipping off (vk_pipeline.cpp)
	gfxVk.depthClipControl = hasClipControl && hasClip.depthClipEnable && h->depthClamp;
	if (gfxVk.depthClipControl)
		extensions[extensionCount++] = "VK_EXT_depth_clip_enable";
	// Direct3D reads 0 past the end of a bound buffer (a shader declaring more constant rows than the buffer bound
	// holds, a raw or structured read past the end) and drops writes there; robustBufferAccess2 gives exactly that
	// (robustBufferAccess alone may return any value from the buffer)
	gfxVk.robustBuffers = hasRobustness2 && hasRobust.robustBufferAccess2 && h->robustBufferAccess;
	gfxVk.nullDescriptors = gfxVk.robustBuffers && hasRobust.nullDescriptor;
	if (gfxVk.robustBuffers)
	{
		extensions[extensionCount++] = "VK_EXT_robustness2";
		gfxVk.enabled.robustBufferAccess = VK_TRUE;
	}
	VkPhysicalDeviceRobustness2FeaturesEXT wantRobust = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
	wantRobust.robustBufferAccess2 = VK_TRUE;
	wantRobust.nullDescriptor = gfxVk.nullDescriptors;
	VkPhysicalDeviceDepthClipEnableFeaturesEXT wantClip = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT};
	wantClip.depthClipEnable = VK_TRUE;
	wantClip.pNext = gfxVk.robustBuffers ? &wantRobust : nullptr;
	VkPhysicalDeviceVulkan13Features want13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	want13.pNext = gfxVk.depthClipControl ? (void *)&wantClip : gfxVk.robustBuffers ? (void *)&wantRobust : nullptr;
	want13.dynamicRendering = VK_TRUE;
	want13.synchronization2 = VK_TRUE;
	want13.shaderDemoteToHelperInvocation = VK_TRUE;
	want13.robustImageAccess = has13.robustImageAccess;  // a texel fetch outside a texture gives 0, as in Direct3D
	VkPhysicalDeviceVulkan11Features want11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
	want11.pNext = &want13;
	want11.shaderDrawParameters = VK_TRUE;
	gfxVk.presentWait = hasPresentWait && hasId.presentId && hasWait.presentWait;
	if (gfxVk.presentWait)
	{
		extensions[extensionCount++] = "VK_KHR_present_id";
		extensions[extensionCount++] = "VK_KHR_present_wait";
	}
	VkPhysicalDevicePresentWaitFeaturesKHR wantWait = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR};
	wantWait.pNext = &want11;
	wantWait.presentWait = VK_TRUE;
	VkPhysicalDevicePresentIdFeaturesKHR wantId = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
	wantId.pNext = &wantWait;
	wantId.presentId = VK_TRUE;
	VkPhysicalDeviceFeatures2 want = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
	want.pNext = gfxVk.presentWait ? (void *)&wantId : &want11;
	want.features = gfxVk.enabled;

	float priority = 1.0f;
	VkDeviceQueueCreateInfo queue = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	queue.queueFamilyIndex = gfxVk.queueFamily;
	queue.queueCount = 1;
	queue.pQueuePriorities = &priority;
	VkDeviceCreateInfo info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	info.pNext = &want;
	info.queueCreateInfoCount = 1;
	info.pQueueCreateInfos = &queue;
	info.enabledExtensionCount = extensionCount;
	info.ppEnabledExtensionNames = extensions;
	VkResult result = vk.CreateDevice(gfxVk.gpu, &info, nullptr, &gfxVk.device);
	if (result != VK_SUCCESS)
		return Fail("vkCreateDevice", result);
	const char *missing = GfxVk_LoadDeviceFunctions(gfxVk.device, withSwapChain, gfxVk.presentWait,
		gfxVk.fullScreenExclusive);
	if (missing)
		return Fail(missing);
	vk.GetDeviceQueue(gfxVk.device, gfxVk.queueFamily, 0, &gfxVk.queue);
	vk.GetPhysicalDeviceMemoryProperties(gfxVk.gpu, &gfxVk.memory);
	return true;
}

static bool CreateFrames()
{
	for (u32 i = 0; i < GFXVK_FRAMES; i++)
	{
		GfxVkFrame *frame = &gfxVk.frames[i];
		VkCommandPoolCreateInfo pool = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		pool.queueFamilyIndex = gfxVk.queueFamily;
		VkResult result = vk.CreateCommandPool(gfxVk.device, &pool, nullptr, &frame->pool);
		if (result != VK_SUCCESS)
			return Fail("vkCreateCommandPool", result);
		VkCommandBufferAllocateInfo alloc = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		alloc.commandPool = frame->pool;
		alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		alloc.commandBufferCount = 1;
		result = vk.AllocateCommandBuffers(gfxVk.device, &alloc, &frame->cmd);
		if (result != VK_SUCCESS)
			return Fail("vkAllocateCommandBuffers", result);
		VkFenceCreateInfo fence = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		result = vk.CreateFence(gfxVk.device, &fence, nullptr, &frame->fence);
		if (result != VK_SUCCESS)
			return Fail("vkCreateFence", result);
		const VkDescriptorPoolSize sizes[] = {
			{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 16384}, {VK_DESCRIPTOR_TYPE_SAMPLER, 16384},
			{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 65536}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8192},
			{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16384},
		};
		VkDescriptorPoolCreateInfo descriptors = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
		descriptors.maxSets = 16384;
		descriptors.poolSizeCount = sizeof(sizes) / sizeof(sizes[0]);
		descriptors.pPoolSizes = sizes;
		result = vk.CreateDescriptorPool(gfxVk.device, &descriptors, nullptr, &frame->descriptors);
		if (result != VK_SUCCESS)
			return Fail("vkCreateDescriptorPool", result);
		VkQueryPoolCreateInfo queries = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
		queries.queryType = VK_QUERY_TYPE_OCCLUSION;
		queries.queryCount = GFXVK_OCCLUSION_QUERIES;
		result = vk.CreateQueryPool(gfxVk.device, &queries, nullptr, &frame->occlusion);
		if (result != VK_SUCCESS)
			return Fail("vkCreateQueryPool", result);
		const VkBufferUsageFlags usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
			| VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
			| VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		if (!GfxVkBuffer_Create(&frame->upload, GFXVK_UPLOAD_RING, usage, true))
			return false;
	}
	return true;
}

// ---- the swap chain ----------------------------------------------------------------------------------------
static void DestroySwapChainViews()
{
	for (u32 i = 0; i < gfxVk.swap.imageCount; i++)
	{
		if (gfxVk.swap.images[i].view)
			vk.DestroyImageView(gfxVk.device, gfxVk.swap.images[i].view, nullptr);
		if (gfxVk.swap.rendered[i])
			vk.DestroySemaphore(gfxVk.device, gfxVk.swap.rendered[i], nullptr);
		gfxVk.swap.rendered[i] = VK_NULL_HANDLE;
		memset(&gfxVk.swap.images[i], 0, sizeof(GfxVkImage));
	}
	gfxVk.swap.imageCount = 0;
}

// The game leaves V-Sync off: IMMEDIATE presents the moment the frame is done and may tear, which is the lowest
// latency there is. MAILBOX (no tearing, no waiting) only where IMMEDIATE is missing; FIFO is always there.
static VkPresentModeKHR PickPresentMode(bool vsync)
{
	if (vsync)
		return VK_PRESENT_MODE_FIFO_KHR;
	VkPresentModeKHR modes[16];
	u32 count = 16;
	vk.GetPhysicalDeviceSurfacePresentModesKHR(gfxVk.gpu, gfxVk.swap.surface, &count, modes);
	bool mailbox = false;
	for (u32 i = 0; i < count; i++)
	{
		if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR)
			return VK_PRESENT_MODE_IMMEDIATE_KHR;
		mailbox |= modes[i] == VK_PRESENT_MODE_MAILBOX_KHR;
	}
	return mailbox ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_FIFO_KHR;
}

void GfxVk_RequestSwapChain(u32 width, u32 height, bool vsync)
{
	gfxVk.swap.requestWidth = width;
	gfxVk.swap.requestHeight = height;
	gfxVk.swap.vsync = vsync;
	gfxVk.swap.remake = true;
}

bool GfxVk_RequestExclusive(void *monitor)
{
	GfxVkSwapChain *swap = &gfxVk.swap;
	if (!gfxVk.fullScreenExclusive)
		return false;
	swap->exclusiveMonitor = monitor;
	__atomic_store_n(&swap->exclusiveChanged, true, __ATOMIC_RELEASE);
	return true;
}

static void ReleaseExclusive()
{
	GfxVkSwapChain *swap = &gfxVk.swap;
	if (!swap->exclusiveHeld)
		return;
	swap->exclusiveHeld = false;
	if (swap->swapchain)
		vk.ReleaseFullScreenExclusiveModeEXT(gfxVk.device, swap->swapchain);
}

// Before a frame's acquire: a new request makes the swap chain again
static void UpdateExclusiveRequest()
{
	GfxVkSwapChain *swap = &gfxVk.swap;
	if (__atomic_exchange_n(&swap->exclusiveChanged, false, __ATOMIC_ACQ_REL))
	{
		swap->exclusiveRefused = false;
		swap->exclusiveTries = 0;
		swap->remake = true;
	}
}

// After it: takes the display when it was asked for and isn't held
static void TakeExclusive()
{
	GfxVkSwapChain *swap = &gfxVk.swap;
	if (!swap->exclusiveMonitor || swap->exclusiveHeld || swap->exclusiveRefused || !swap->swapchain)
		return;
	const VkResult result = vk.AcquireFullScreenExclusiveModeEXT(gfxVk.device, swap->swapchain);
	if (result == VK_SUCCESS)
	{
		swap->exclusiveHeld = true;
		swap->exclusiveTries = 0;
	}
	else if (++swap->exclusiveTries >= GFXVK_EXCLUSIVE_TRIES)
	{
		swap->exclusiveRefused = true;
	}
}

// Whether a result says that the display was taken away (another window came in front); the swap chain is made again
static bool LostExclusive(VkResult result)
{
	if (result != VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT)
		return false;
	gfxVk.swap.exclusiveHeld = false;
	gfxVk.swap.remake = true;
	return true;
}

bool GfxVk_ResizeSwapChain(u32 width, u32 height, bool vsync)
{
	GfxVkSwapChain *swap = &gfxVk.swap;
	swap->requestWidth = width;
	swap->requestHeight = height;
	swap->vsync = vsync;
	swap->remake = false;
	vk.DeviceWaitIdle(gfxVk.device);
	VkSurfaceCapabilitiesKHR caps;
	VkResult result = vk.GetPhysicalDeviceSurfaceCapabilitiesKHR(gfxVk.gpu, swap->surface, &caps);
	if (result != VK_SUCCESS)
		return Fail("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", result);
	if (caps.currentExtent.width == 0 || caps.currentExtent.height == 0)
	{
		swap->remake = true;  // minimized: there is nothing to present to until the window has a size again
		return true;
	}
	VkSurfaceFormatKHR formats[64];
	u32 formatCount = 64;
	vk.GetPhysicalDeviceSurfaceFormatsKHR(gfxVk.gpu, swap->surface, &formatCount, formats);
	if (!formatCount)
		return Fail("the surface has no formats");
	swap->format = formats[0];
	for (u32 i = 0; i < formatCount; i++)
	{
		if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM
			&& formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
			swap->format = formats[i];
	}
	swap->presentMode = PickPresentMode(vsync);
	swap->extent = caps.currentExtent;
	if (swap->extent.width == 0xFFFFFFFF)
	{
		swap->extent.width = width;
		swap->extent.height = height;
	}
	u32 imageCount = caps.minImageCount + 1;
	if (caps.maxImageCount && imageCount > caps.maxImageCount)
		imageCount = caps.maxImageCount;
	if (imageCount > GFXVK_MAX_SWAP_IMAGES)
		imageCount = GFXVK_MAX_SWAP_IMAGES;

	VkSwapchainCreateInfoKHR info = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
	info.surface = swap->surface;
	info.minImageCount = imageCount;
	info.imageFormat = swap->format.format;
	info.imageColorSpace = swap->format.colorSpace;
	info.imageExtent = swap->extent;
	info.imageArrayLayers = 1;
	info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	info.preTransform = caps.currentTransform;
	info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	info.presentMode = swap->presentMode;
	info.clipped = VK_TRUE;
	info.oldSwapchain = swap->swapchain;
	GfxVkFullScreenExclusiveMonitor monitor = {};
	monitor.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT;
	monitor.hmonitor = swap->exclusiveMonitor;
	GfxVkFullScreenExclusiveInfo exclusive = {};
	exclusive.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT;
	exclusive.pNext = &monitor;
	exclusive.fullScreenExclusive = GFXVK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED;
	if (monitor.hmonitor && !swap->exclusiveRefused)
		info.pNext = &exclusive;
	ReleaseExclusive();  // the new swap chain takes the display for itself
	VkSwapchainKHR created = VK_NULL_HANDLE;
	result = vk.CreateSwapchainKHR(gfxVk.device, &info, nullptr, &created);
	DestroySwapChainViews();
	Lock(&swap->waitLock);
	// the old one is retired whether or not the new one could be made
	if (swap->swapchain)
		vk.DestroySwapchainKHR(gfxVk.device, swap->swapchain, nullptr);
	swap->swapchain = created;
	swap->presentId = 0;
	Unlock(&swap->waitLock);
	if (result != VK_SUCCESS && info.pNext)
	{
		// the driver has the extension but won't make an exclusive swap chain for this window: an ordinary one
		swap->exclusiveRefused = true;
		info.pNext = nullptr;
		info.oldSwapchain = VK_NULL_HANDLE;
		result = vk.CreateSwapchainKHR(gfxVk.device, &info, nullptr, &created);
		if (result == VK_SUCCESS)
			swap->swapchain = created;
	}
	if (result != VK_SUCCESS)
	{
		swap->swapchain = VK_NULL_HANDLE;
		return Fail("vkCreateSwapchainKHR", result);
	}

	VkImage images[GFXVK_MAX_SWAP_IMAGES];
	u32 count = GFXVK_MAX_SWAP_IMAGES;
	result = vk.GetSwapchainImagesKHR(gfxVk.device, swap->swapchain, &count, images);
	if (result != VK_SUCCESS && result != VK_INCOMPLETE)
		return Fail("vkGetSwapchainImagesKHR", result);
	swap->imageCount = count;
	for (u32 i = 0; i < count; i++)
	{
		GfxVkImage *image = &swap->images[i];
		image->image = images[i];
		image->format = swap->format.format;
		image->extent.width = swap->extent.width;
		image->extent.height = swap->extent.height;
		image->extent.depth = 1;
		image->mipLevels = 1;
		image->arrayLayers = 1;
		image->samples = VK_SAMPLE_COUNT_1_BIT;
		image->aspect = VK_IMAGE_ASPECT_COLOR_BIT;
		image->usage = info.imageUsage;
		image->layout = VK_IMAGE_LAYOUT_UNDEFINED;
		image->ownsImage = false;
		image->view = GfxVkImage_CreateView(image, VK_IMAGE_VIEW_TYPE_2D, 0, 1, 0, 1);
		if (!image->view)
			return false;
		VkSemaphoreCreateInfo semaphore = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
		result = vk.CreateSemaphore(gfxVk.device, &semaphore, nullptr, &swap->rendered[i]);
		if (result != VK_SUCCESS)
			return Fail("vkCreateSemaphore", result);
	}
	return true;
}

static bool CreateSwapChain(const GfxVkInitParms *parms)
{
	for (u32 i = 0; i < GFXVK_FRAMES; i++)
	{
		VkSemaphoreCreateInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
		if (vk.CreateSemaphore(gfxVk.device, &info, nullptr, &gfxVk.swap.acquired[i]) != VK_SUCCESS)
			return Fail("vkCreateSemaphore");
	}
	gfxVk.hasSwapChain = true;
	return GfxVk_ResizeSwapChain(parms->width, parms->height, parms->vsync);
}

bool GfxVk_WaitForPresent(u32 behind, u64 timeoutNs)
{
	GfxVkSwapChain *swap = &gfxVk.swap;
	VkResult result = VK_SUCCESS;
	if (!gfxVk.presentWait)
		return true;
	Lock(&swap->waitLock);
	const u64 last = swap->presentId;
	if (swap->swapchain && last > behind)
		result = vk.WaitForPresentKHR(gfxVk.device, swap->swapchain, last - behind, timeoutNs);
	Unlock(&swap->waitLock);
	return result != VK_TIMEOUT;
}

GfxVkImage *GfxVk_BackBuffer()
{
	return gfxVk.swap.imageAcquired ? &gfxVk.swap.images[gfxVk.swap.current] : nullptr;
}

// ---- the null resources ------------------------------------------------------------------------------------
// Direct3D lets a shader read a slot nothing is bound to (it reads zero), and the game relies on it. Vulkan needs
// every descriptor a shader can reach to hold something: a null descriptor (gfxVk.nullDescriptors), or these on a GPU
// without them (a 2D float texture, which is only defined for shaders that declare one).
static bool CreateNullResources()
{
	GfxVkImageParms parms = {};
	parms.format = VK_FORMAT_R8G8B8A8_UNORM;
	parms.width = parms.height = parms.depth = 1;
	parms.mipLevels = parms.arrayLayers = 1;
	parms.samples = VK_SAMPLE_COUNT_1_BIT;
	parms.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	if (!GfxVkImage_Create(&gfxVk.nullImage, &parms))
		return false;
	const VkBufferUsageFlags usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
		| VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if (!GfxVkBuffer_Create(&gfxVk.nullBuffer, 65536, usage, true))
		return false;
	memset(gfxVk.nullBuffer.allocation.mapped, 0, 65536);
	VkSamplerCreateInfo sampler = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	sampler.maxLod = VK_LOD_CLAMP_NONE;
	gfxVk.nullSampler = GfxVkSampler_Create(&sampler);
	VkDescriptorSetLayoutCreateInfo layout = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	VkResult result = vk.CreateDescriptorSetLayout(gfxVk.device, &layout, nullptr, &gfxVk.emptySetLayout);
	if (result != VK_SUCCESS)
		return Fail("vkCreateDescriptorSetLayout", result);
	// clear the texel in the first frame's commands
	VkCommandBuffer cmd = GfxVk_BeginFrame();
	GfxVkImage_Transition(cmd, &gfxVk.nullImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkClearColorValue zero = {};
	VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	vk.CmdClearColorImage(cmd, gfxVk.nullImage.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
	GfxVkImage_Transition(cmd, &gfxVk.nullImage, VK_IMAGE_LAYOUT_GENERAL);
	return GfxVk_EndFrame();
}

bool GfxVk_Init(const GfxVkInitParms *parms)
{
	memset(&gfxVk, 0, sizeof(gfxVk));
	const char *surfaceExtension = parms->surfaceExtension;
	if (!surfaceExtension && parms->window)
		surfaceExtension = GfxVkPlatform_SurfaceExtension();
	if (!CreateInstance(parms, surfaceExtension))
		return false;
	if (surfaceExtension)
	{
		VkResult result = GfxVkPlatform_CreateSurface(gfxVk.instance, parms->window, &gfxVk.swap.surface);
		if (result != VK_SUCCESS)
			return Fail("creating the window's surface", result);
	}
	if (!PickGpu(gfxVk.swap.surface) || !CreateDevice(surfaceExtension != nullptr) || !CreateFrames())
		return false;
	gfxVk.frame = GFXVK_FRAMES - 1;  // the first BeginFrame moves to frame 0
	// before the swap chain exists, so the frame that sets them up presents nothing
	if (!CreateNullResources())
		return false;
	return surfaceExtension ? CreateSwapChain(parms) : true;
}

void GfxVk_Shutdown()
{
	if (!gfxVk.device)
		return;
	vk.DeviceWaitIdle(gfxVk.device);
	GfxVkImage_Destroy(&gfxVk.nullImage);
	GfxVkBuffer_Destroy(&gfxVk.nullBuffer);
	if (gfxVk.nullSampler)
		vk.DestroySampler(gfxVk.device, gfxVk.nullSampler, nullptr);
	if (gfxVk.emptySetLayout)
		vk.DestroyDescriptorSetLayout(gfxVk.device, gfxVk.emptySetLayout, nullptr);
	for (u32 i = 0; i < GFXVK_FRAMES; i++)
		GfxVkBuffer_Destroy(&gfxVk.frames[i].upload);
	for (u32 i = 0; i < GFXVK_FRAMES; i++)
	{
		GfxVkFrame *frame = &gfxVk.frames[i];
		DestroyRetired(frame->retired, frame->retiredCount);
		GfxVkPlatform_Free(frame->retired);
		vk.DestroyDescriptorPool(gfxVk.device, frame->descriptors, nullptr);
		vk.DestroyQueryPool(gfxVk.device, frame->occlusion, nullptr);
		vk.DestroyFence(gfxVk.device, frame->fence, nullptr);
		vk.DestroyCommandPool(gfxVk.device, frame->pool, nullptr);
		if (gfxVk.hasSwapChain)
			vk.DestroySemaphore(gfxVk.device, gfxVk.swap.acquired[i], nullptr);
	}
	if (gfxVk.hasSwapChain)
	{
		ReleaseExclusive();
		DestroySwapChainViews();
		vk.DestroySwapchainKHR(gfxVk.device, gfxVk.swap.swapchain, nullptr);
	}
	GfxVkPlatform_Free(s_spareList);
	s_spareList = nullptr;
	s_spareCapacity = 0;
	vk.DestroyDevice(gfxVk.device, nullptr);
	if (gfxVk.swap.surface)
		vk.DestroySurfaceKHR(gfxVk.instance, gfxVk.swap.surface, nullptr);
	vk.DestroyInstance(gfxVk.instance, nullptr);
	memset(&gfxVk, 0, sizeof(gfxVk));
}

// ---- frames ------------------------------------------------------------------------------------------------
// The frame's swap chain image, the swap chain made again first when it must be (asked for, out of date or
// suboptimal). Out of date at the acquire, it is made again and the acquire tried once more; a frame without an image
// (the window minimized, or still out of date) is drawn and submitted but not presented.
static void AcquireImage()
{
	GfxVkSwapChain *swap = &gfxVk.swap;
	UpdateExclusiveRequest();
	for (int attempt = 0; attempt < 2; attempt++)
	{
		if ((swap->remake || !swap->swapchain)
			&& !GfxVk_ResizeSwapChain(swap->requestWidth, swap->requestHeight, swap->vsync))
			return;
		if (!swap->swapchain || swap->remake)
			return;  // minimized
		TakeExclusive();
		const VkResult result = vk.AcquireNextImageKHR(gfxVk.device, swap->swapchain, ~0ull,
			swap->acquired[gfxVk.frame], VK_NULL_HANDLE, &swap->current);
		if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)
		{
			swap->imageAcquired = true;
			swap->remake = result == VK_SUBOPTIMAL_KHR;  // presented this frame, made again for the next
			// its previous contents are not kept
			swap->images[swap->current].layout = VK_IMAGE_LAYOUT_UNDEFINED;
			return;
		}
		if (result != VK_ERROR_OUT_OF_DATE_KHR && !LostExclusive(result))
		{
			GfxVk_SetError("vkAcquireNextImageKHR", result);
			return;
		}
		swap->remake = true;
	}
}

VkCommandBuffer GfxVk_BeginFrame()
{
	const u32 next = (gfxVk.frame + 1) % GFXVK_FRAMES;
	GfxVkFrame *frame = &gfxVk.frames[next];
	if (frame->submitted)
	{
		vk.WaitForFences(gfxVk.device, 1, &frame->fence, VK_TRUE, ~0ull);
		vk.ResetFences(gfxVk.device, 1, &frame->fence);
		frame->submitted = false;
	}
	// The slot is free. Making it current, emptying its upload ring and taking its retired list are one step for the
	// threads that allocate from the ring and retire resources: they see the old slot or the new one, emptied.
	Lock(&s_uploadLock);
	Lock(&s_retireLock);
	GfxVkRetired *retired = frame->retired;
	const u32 retiredCount = frame->retiredCount, retiredCapacity = frame->retiredCapacity;
	frame->retired = s_spareList;
	frame->retiredCapacity = s_spareCapacity;
	frame->retiredCount = 0;
	frame->uploadUsed = 0;
	gfxVk.frame = next;
	gfxVk.frameNumber++;
	Unlock(&s_retireLock);
	Unlock(&s_uploadLock);
	// every frame up to this slot's previous one has finished
	if (gfxVk.frameNumber > GFXVK_FRAMES)
		gfxVk.completedFrame = gfxVk.frameNumber - GFXVK_FRAMES;
	DestroyRetired(retired, retiredCount);
	s_spareList = retired;
	s_spareCapacity = retiredCapacity;
	vk.ResetCommandPool(gfxVk.device, frame->pool, 0);
	vk.ResetDescriptorPool(gfxVk.device, frame->descriptors, 0);
	frame->acquireWaited = false;
	VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vk.BeginCommandBuffer(frame->cmd, &begin);
	gfxVk.swap.imageAcquired = false;
	if (gfxVk.hasSwapChain)
		AcquireImage();
	return frame->cmd;
}

bool GfxVk_EndFrame()
{
	GfxVkFrame *frame = &gfxVk.frames[gfxVk.frame];
	const bool presenting = gfxVk.swap.imageAcquired;
	if (presenting)
		GfxVkImage_Transition(frame->cmd, GfxVk_BackBuffer(), VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
	VkResult result = vk.EndCommandBuffer(frame->cmd);
	if (result != VK_SUCCESS)
		return Fail("vkEndCommandBuffer", result);
	VkCommandBufferSubmitInfo cmd = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
	cmd.commandBuffer = frame->cmd;
	VkSemaphoreSubmitInfo wait = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
	wait.semaphore = gfxVk.swap.acquired[gfxVk.frame];
	wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	VkSemaphoreSubmitInfo signal = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
	signal.semaphore = gfxVk.swap.rendered[gfxVk.swap.current];
	signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	VkSubmitInfo2 submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
	submit.commandBufferInfoCount = 1;
	submit.pCommandBufferInfos = &cmd;
	if (presenting)
	{
		submit.waitSemaphoreInfoCount = frame->acquireWaited ? 0 : 1;
		submit.pWaitSemaphoreInfos = &wait;
		submit.signalSemaphoreInfoCount = 1;
		submit.pSignalSemaphoreInfos = &signal;
	}
	Lock(&s_queueLock);
	result = vk.QueueSubmit2(gfxVk.queue, 1, &submit, frame->fence);
	Unlock(&s_queueLock);
	if (result != VK_SUCCESS)
		return Fail("vkQueueSubmit2", result);
	frame->submitted = true;
	gfxVk.submittedFrame = gfxVk.frameNumber;
	if (presenting)
	{
		VkPresentInfoKHR present = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
		present.waitSemaphoreCount = 1;
		present.pWaitSemaphores = &gfxVk.swap.rendered[gfxVk.swap.current];
		present.swapchainCount = 1;
		present.pSwapchains = &gfxVk.swap.swapchain;
		present.pImageIndices = &gfxVk.swap.current;
		const uint64_t id = gfxVk.swap.presentId + 1;
		VkPresentIdKHR presentId = {VK_STRUCTURE_TYPE_PRESENT_ID_KHR};
		presentId.swapchainCount = 1;
		presentId.pPresentIds = &id;
		if (gfxVk.presentWait)
			present.pNext = &presentId;
		Lock(&s_queueLock);
		result = vk.QueuePresentKHR(gfxVk.queue, &present);
		Unlock(&s_queueLock);
		// a present that failed is never on screen: only one that was queued may be waited for
		if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)
			gfxVk.swap.presentId = id;
		gfxVk.swap.imageAcquired = false;
		if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
			gfxVk.swap.remake = true;  // the window changed: made again before the next acquire
		else if (LostExclusive(result))
			;
		else if (result != VK_SUCCESS)
			return Fail("vkQueuePresentKHR", result);
	}
	return true;
}
