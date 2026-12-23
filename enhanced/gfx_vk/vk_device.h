// gfx_vk/vk_device.h: the Vulkan device under the renderer: instance, device, memory, frames, the swap chain, and the
// objects the engine's resources become. docs/vulkan.md has the design; this is only what the code needs to share.
#pragma once

#include "vk_api.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

enum
{
	GFXVK_OCCLUSION_QUERIES = 4096,      // occlusion queries a frame may begin
	GFXVK_FRAMES = 2,                    // frames the CPU may be ahead of the GPU: one being recorded, one in flight
	GFXVK_MEMORY_BLOCK = 64 << 20,       // device memory is taken from the driver in blocks of this size
	GFXVK_MAX_BLOCKS = 512,
	GFXVK_UPLOAD_RING = 64 << 20,        // per frame: constants, and data written into resources by the frame
	GFXVK_MAX_COLOR_TARGETS = 8,
	GFXVK_MAX_SWAP_IMAGES = 8,
};

// ---- locks ------------------------------------------------------------------------------------------------------
struct GfxVkLock
{
	volatile char held;
};

void GfxVkLock_Take(GfxVkLock *lock);
void GfxVkLock_Give(GfxVkLock *lock);

// ---- memory ------------------------------------------------------------------------------------------------
struct GfxVkAllocation
{
	VkDeviceMemory memory;
	VkDeviceSize offset;
	VkDeviceSize size;
	void *mapped;      // for host-visible memory: the address of `offset`
	u32 block;         // index + 1 of the block it was cut from
};

bool GfxVkMemory_Alloc(const VkMemoryRequirements *requirements, VkMemoryPropertyFlags properties,
	GfxVkAllocation *out);
void GfxVkMemory_Free(GfxVkAllocation *allocation);
u64 GfxVkMemory_BytesInUse();
u64 GfxVkMemory_BytesReserved();

// ---- resources ---------------------------------------------------------------------------------------------
struct GfxVkBuffer
{
	VkBuffer buffer;
	VkDeviceSize size;
	VkBufferUsageFlags usage;
	GfxVkAllocation allocation;
};

struct GfxVkImage
{
	VkImage image;
	VkImageView view;              // the whole image, as shaders sample it
	VkFormat format;
	VkExtent3D extent;
	u32 mipLevels;
	u32 arrayLayers;
	VkSampleCountFlagBits samples;
	VkImageAspectFlags aspect;
	VkImageUsageFlags usage;
	VkImageLayout layout;          // what the whole image is in, as of the commands recorded so far
	GfxVkAllocation allocation;
	bool ownsImage;                // false for swap chain images
	// What the commands recorded so far last did with it, for the barrier the next use needs when the layout
	// doesn't change (an attachment image stays in GENERAL: see GfxVkImage_ReadLayout).
	bool lastWrote, lastRead;
	VkImageType type;
	VkImageCreateFlags flags;
};

struct GfxVkImageParms
{
	VkFormat format;
	u32 width, height, depth;      // depth > 1: a 3D image
	u32 mipLevels, arrayLayers;
	VkSampleCountFlagBits samples;
	VkImageUsageFlags usage;
	bool cube;
	u32 dimension;                 // 1, 2 or 3; 0: 3 when depth > 1, else 2
	bool mutableFormat;            // views may use other formats of the same size (typeless resources)
};

// What a shader slot holds: an image (and the mips and layers the view covers), or a range of a buffer.
struct GfxVkView
{
	GfxVkImage *image;
	VkImageView imageView;
	GfxVkBuffer *buffer;
	VkDeviceSize offset, range;
	VkBuffer vkBuffer;             // a buffer range by handle (a dynamic buffer's current copy)
	u32 firstMip, mipCount, firstLayer, layerCount;
};

bool GfxVkBuffer_Create(GfxVkBuffer *buffer, VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible);
void GfxVkBuffer_Destroy(GfxVkBuffer *buffer);       // deferred until the GPU is done with it
void GfxVkBuffer_DestroyNow(GfxVkBuffer *buffer);    // the GPU never used it, or its submission was waited for
bool GfxVkImage_Create(GfxVkImage *image, const GfxVkImageParms *parms);
void GfxVkImage_Destroy(GfxVkImage *image);          // deferred likewise
VkImageView GfxVkImage_CreateView(GfxVkImage *image, VkImageViewType type, u32 firstMip, u32 mipCount,
	u32 firstLayer, u32 layerCount);
// A view in another format of a mutable-format image, of some aspects, with a component mapping, for some of the image's
// usages (0: all of them, which the view's format must then support: an sRGB view of an image that is also a storage
// image can't be one itself).
VkImageView GfxVkImage_CreateViewEx(GfxVkImage *image, VkImageViewType type, VkFormat format,
	VkImageAspectFlags aspect, VkComponentMapping swizzle, u32 firstMip, u32 mipCount, u32 firstLayer,
	u32 layerCount, VkImageUsageFlags usage = 0);
// Moves the image to `layout` for the next commands, waiting for what was recorded before. The barrier is also
// recorded without a layout change when the last use wrote it or this one writes after a read.
void GfxVkImage_Access(VkCommandBuffer cmd, GfxVkImage *image, VkImageLayout layout, bool write);
void GfxVkImage_Transition(VkCommandBuffer cmd, GfxVkImage *image, VkImageLayout layout);  // a write access
// The layouts an image is read by shaders in and drawn into: an image that can be an attachment stays in GENERAL
// for both, so one mip or layer can be drawn into while shaders read another (the engine's mip chains and cube
// faces), which an image-wide layout couldn't allow.
VkImageLayout GfxVkImage_ReadLayout(const GfxVkImage *image);
VkImageLayout GfxVkImage_AttachmentLayout(const GfxVkImage *image);
VkSampler GfxVkSampler_Create(const VkSamplerCreateInfo *info);

// ---- the per-frame upload ring --------------------------------------------------------------------------------
struct GfxVkUpload
{
	VkBuffer buffer;
	VkDeviceSize offset;
	void *data;
};

// Space in the frame being recorded, valid until that frame is recorded again. Fails (false) when the ring is
// full: the caller reports it; nothing wraps into data the GPU may still read.
bool GfxVkUpload_Alloc(VkDeviceSize size, VkDeviceSize alignment, GfxVkUpload *out);

// ---- frames and the device -------------------------------------------------------------------------------------
struct GfxVkRetired
{
	VkBuffer buffer;
	VkImage image;
	VkImageView view;
	GfxVkAllocation allocation;
};

struct GfxVkFrame
{
	VkCommandPool pool;
	VkCommandBuffer cmd;
	VkFence fence;
	VkDescriptorPool descriptors;
	VkQueryPool occlusion;        // GFXVK_OCCLUSION_QUERIES occlusion queries (vk_cmdlist.cpp)
	GfxVkBuffer upload;
	VkDeviceSize uploadUsed;
	GfxVkRetired *retired;
	u32 retiredCount, retiredCapacity;
	bool submitted;
	bool acquireWaited;           // a submission in mid-frame already waited for the swap chain image
};

struct GfxVkSwapChain
{
	VkSurfaceKHR surface;
	VkSwapchainKHR swapchain;
	VkSurfaceFormatKHR format;
	VkPresentModeKHR presentMode;
	VkExtent2D extent;
	u32 imageCount;
	u32 current;
	GfxVkImage images[GFXVK_MAX_SWAP_IMAGES];
	VkSemaphore acquired[GFXVK_FRAMES];
	// One per swap chain image, not per frame: the presentation engine can hold a present's semaphore until that
	// image is acquired again, which is not when the frame slot comes round.
	VkSemaphore rendered[GFXVK_MAX_SWAP_IMAGES];
	// The swap chain's life: the size and v-sync last asked for (what it is made again with), whether this frame
	// has an image (none while the window is minimized, or when the swap chain went out of date), and whether it
	// must be made again before the next frame's acquire (asked for, out of date or suboptimal, or not made yet).
	u32 requestWidth, requestHeight;
	bool vsync;
	bool imageAcquired;
	bool remake;
	// Presents are numbered from 1 on each swap chain (VK_KHR_present_id) so that a thread can wait until one is on
	// screen (GfxVk_WaitForPresent). The lock keeps the swap chain alive during such a wait.
	volatile u64 presentId;
	GfxVkLock waitLock;
	// Exclusive fullscreen (GfxVk_RequestExclusive): the monitor asked for (null: none) and whether that changed, written
	// by the thread that asks; the rest by the thread that presents.
	void *volatile exclusiveMonitor;
	volatile bool exclusiveChanged;
	volatile bool exclusiveHeld;     // the display is the swap chain's
	volatile bool exclusiveRefused;  // the driver won't give it: this request is over
	u32 exclusiveTries;              // acquires that failed since the request
};

struct GfxVkInitParms
{
	void *window;                 // null: no surface, no swap chain (the renderer's own tests draw off screen)
	const char *surfaceExtension; // overrides the platform's (tests: VK_EXT_headless_surface), or null
	u32 width, height;
	bool validation;              // ask for the Khronos validation layer when it is installed
	bool vsync;                   // false (the default the game uses): present immediately, tearing allowed
};

struct GfxVkContext
{
	VkInstance instance;
	VkPhysicalDevice gpu;
	VkDevice device;
	VkQueue queue;
	u32 queueFamily;
	VkPhysicalDeviceProperties properties;
	VkPhysicalDeviceMemoryProperties memory;
	VkPhysicalDeviceFeatures enabled;
	bool lowLatency2;             // VK_NV_low_latency2 (Reflex) is there to use
	bool memoryBudget;            // VK_EXT_memory_budget likewise
	bool presentWait;             // VK_KHR_present_id and VK_KHR_present_wait
	bool surfaceCapabilities2;    // the instance has VK_KHR_get_surface_capabilities2, which the next one needs
	bool fullScreenExclusive;     // VK_EXT_full_screen_exclusive
	bool flushDenorms;            // shaderDenormFlushToZeroFloat32: shaders flush float32 denormals as Direct3D does
	bool robustBuffers;           // VK_EXT_robustness2's robustBufferAccess2: reads past a bound range give 0
	bool nullDescriptors;         // VK_EXT_robustness2's nullDescriptor: an unbound slot is a null descriptor, which reads
	                              // 0 whatever dimension and type the shader declares, as in Direct3D
	bool depthClipControl;        // VK_EXT_depth_clip_enable with depth clamp: Direct3D's depth handling exactly
	                              // (clamped to the viewport's range always, clipped as the rasterizer state says)
	GfxVkFrame frames[GFXVK_FRAMES];
	u32 frame;                    // the frame being recorded
	u64 frameNumber;
	u64 submittedFrame;           // the last frame submitted
	u64 completedFrame;           // every frame up to this one has finished on the GPU
	GfxVkSwapChain swap;
	bool hasSwapChain;
	GfxVkImage nullImage;         // what an unbound texture slot reads without nullDescriptors: one transparent black texel
	GfxVkBuffer nullBuffer;
	VkSampler nullSampler;
	VkDescriptorSetLayout emptySetLayout;
	char error[256];              // why the last call that failed did
};

extern GfxVkContext gfxVk;

bool GfxVk_Init(const GfxVkInitParms *parms);
void GfxVk_Shutdown();
// Starts recording a frame: waits for the GPU to finish the one recorded GFXVK_FRAMES ago, frees what that frame
// retired, and returns the command buffer. With a swap chain, also acquires the image to present.
VkCommandBuffer GfxVk_BeginFrame();
// Submits the frame; with a swap chain, presents it.
bool GfxVk_EndFrame();
// Makes the swap chain again now (between frames: nothing acquired). A minimized window (no extent) leaves it to be
// made at the next frame that has one.
bool GfxVk_ResizeSwapChain(u32 width, u32 height, bool vsync);
// Asks for the swap chain to be made again at the start of the next frame (any time, e.g. in mid-frame).
void GfxVk_RequestSwapChain(u32 width, u32 height, bool vsync);
// Waits up to timeoutNs until the present `behind` before the last one queued is on screen (0: the last one). Any
// thread, beside the one that presents. True when it is, or when there is nothing to wait for: no such present on
// this swap chain, a swap chain that is out of date, or a driver without VK_KHR_present_wait. Keep the timeout short: the
// swap chain can't be made again during a wait.
bool GfxVk_WaitForPresent(u32 behind, u64 timeoutNs);
// Exclusive fullscreen on a monitor (an HMONITOR), or null to give the display back; any thread. The window must cover the
// monitor. The thread that presents makes the swap chain again for it before its next frame and takes the display;
// swap.exclusiveHeld and swap.exclusiveRefused say how that went. While the window isn't in front the display can't
// be taken: it is tried again for GFXVK_EXCLUSIVE_TRIES frames. False without VK_EXT_full_screen_exclusive.
#define GFXVK_EXCLUSIVE_TRIES 120
bool GfxVk_RequestExclusive(void *monitor);
// The swap chain image this frame presents, or null (no swap chain, or no image this frame).
GfxVkImage *GfxVk_BackBuffer();
void GfxVk_SetError(const char *what, int result);
// Submits the frame recorded so far and waits for it; recording goes on in the returned command buffer.
VkCommandBuffer GfxVk_SubmitMidFrame();
// Waits for every frame submitted.
void GfxVk_WaitSubmitted();
// Records commands into a command buffer of their own, submits it and waits for it; any thread.
bool GfxVk_Submit(void (*record)(VkCommandBuffer cmd, void *context), void *context);
