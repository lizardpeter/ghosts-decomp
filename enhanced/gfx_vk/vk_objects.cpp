// The renderer's objects in the engine's Direct3D slots (vk_objects.h).

#include <string.h>

#include "enhanced/gfx_vk/dxbc_spirv.h"
#include "vk_cmdlist.h"
#include "vk_objects.h"
#include "vk_platform.h"

// ---- objects ----------------------------------------------------------------------------------------------------
static const u32 OBJECT_SIZE[GFXVK_OBJECT_TYPES] = {
	0,
	sizeof(GfxVkBufferObject),
	sizeof(GfxVkTextureObject),
	sizeof(GfxVkViewObject),
	sizeof(GfxVkSamplerObject),
	sizeof(GfxVkBlendObject),
	sizeof(GfxVkDepthStencilObject),
	sizeof(GfxVkRasterizerObject),
	sizeof(GfxVkShaderObject),
	sizeof(GfxVkInputLayoutObject),
	sizeof(GfxVkQueryObject),
	sizeof(GfxVkCommandListObject),
};

static volatile u32 s_live[GFXVK_OBJECT_TYPES];
static GfxVkLock s_deadLock;
static GfxVkObject *s_dead;          // released, newest first

// ---- stray calls ------------------------------------------------------------------------------------------------
static void DefaultStrayCall(u32 slot, const void *object, const void *caller)
{
	(void)object;
	(void)caller;
	GfxVk_SetError("a Direct3D call on a renderer object", (int)slot);
}

void (*gfxVkStrayCall)(u32 slot, const void *object, const void *caller) = DefaultStrayCall;

template <u32 Slot, bool Counted> static long long Stray(void *self)
{
	(void)Counted;  // the two tables differ only in what they tell GfxVkObject_AddRef and _Release
	if (Slot == 1)
		return GfxVkObject_AddRef(self);
	if (Slot == 2)
		return GfxVkObject_Release(self);
	gfxVkStrayCall(Slot, self, __builtin_return_address(0));
	return (long long)(int)0x80004001;  // E_NOTIMPL
}

#define STRAY4(c, n) (void *)&Stray<(n), c>, (void *)&Stray<(n) + 1, c>, (void *)&Stray<(n) + 2, c>, \
	(void *)&Stray<(n) + 3, c>
#define STRAY16(c, n) STRAY4(c, n), STRAY4(c, (n) + 4), STRAY4(c, (n) + 8), STRAY4(c, (n) + 12)
#define STRAY128(c) STRAY16(c, 0), STRAY16(c, 16), STRAY16(c, 32), STRAY16(c, 48), STRAY16(c, 64), \
	STRAY16(c, 80), STRAY16(c, 96), STRAY16(c, 112)
void *const gfxVkObjectTable[GFXVK_STRAY_SLOTS] = {STRAY128(true)};
void *const gfxVkSingletonTable[GFXVK_STRAY_SLOTS] = {STRAY128(false)};
#undef STRAY128
#undef STRAY16
#undef STRAY4

static void *NewObject(GfxVkObjectType type)
{
	GfxVkObject *object = (GfxVkObject *)GfxVkPlatform_Alloc(OBJECT_SIZE[type]);
	if (!object)
	{
		GfxVk_SetError("out of memory for a renderer object", (int)type);
		return nullptr;
	}
	object->table = gfxVkObjectTable;
	object->type = type;
	object->refs = 1;
	__atomic_add_fetch(&s_live[type], 1, __ATOMIC_RELAXED);
	return object;
}

GfxVkObject *GfxVkObject_Of(const void *pointer, GfxVkObjectType type)
{
	if (!pointer)
		return nullptr;
	GfxVkObject *object = (GfxVkObject *)pointer;
	if (object->type != type)
	{
		GfxVk_SetError("an engine pointer that is not the renderer object it should be", (int)type);
		return nullptr;
	}
	return object;
}

// What a pointer handed back to the renderer is, by its table: 1 an object, 2 a singleton, 0 neither (reported).
static int Kind(void *pointer, u32 slot, const void *caller)
{
	void *const *table = *(void *const *const *)pointer;
	if (table == gfxVkObjectTable)
		return 1;
	if (table == gfxVkSingletonTable)
		return 2;
	gfxVkStrayCall(slot, pointer, caller);
	return 0;
}

u32 GfxVkObject_AddRef(void *pointer)
{
	if (!pointer)
		return 0;
	switch (Kind(pointer, 1, __builtin_return_address(0)))
	{
	case 1:
		return __atomic_add_fetch(&((GfxVkObject *)pointer)->refs, 1, __ATOMIC_ACQ_REL)
			- __atomic_load_n(&((GfxVkObject *)pointer)->holds, __ATOMIC_ACQUIRE);
	case 2:
		return 1;
	default:
		return 0;
	}
}

// A view keeps its resource alive, as in Direct3D, without showing in the count the engine gets: it releases model
// buffers before (or without waiting for) their views and counts the memory as freed only when Release answers 0
// (R_ReleaseBuffer, 140602800).
static void Hold(void *pointer)
{
	GfxVkObject *resource = (GfxVkObject *)pointer;
	__atomic_add_fetch(&resource->holds, 1, __ATOMIC_ACQ_REL);
	__atomic_add_fetch(&resource->refs, 1, __ATOMIC_ACQ_REL);
}

static void DropHold(void *pointer)
{
	GfxVkObject *resource = (GfxVkObject *)pointer;
	if (!resource)
		return;
	__atomic_sub_fetch(&resource->holds, 1, __ATOMIC_ACQ_REL);
	GfxVkObject_Release(resource);
}

// The frame each released object waits for is kept in its `refs` field once the count is zero: no reference
// remains to change it.
u32 GfxVkObject_Release(void *pointer)
{
	if (!pointer)
		return 0;
	switch (Kind(pointer, 2, __builtin_return_address(0)))
	{
	case 1:
		break;
	case 2:
	{
		GfxVkSingleton *singleton = (GfxVkSingleton *)pointer;
		if (!singleton->release)
			return 1;
		singleton->release(singleton);
		return 0;
	}
	default:
		return 0;
	}
	GfxVkObject *object = (GfxVkObject *)pointer;
	const u32 refs = __atomic_sub_fetch(&object->refs, 1, __ATOMIC_ACQ_REL);
	if (refs)
		return refs - __atomic_load_n(&object->holds, __ATOMIC_ACQUIRE);
	// The view's hold ends now, not when the view is destroyed frames later. It can still be read through until then:
	// the resource's own destruction waits for the frame the same way, and its Vulkan image is retired for
	// GFXVK_FRAMES more.
	if (object->type == GFXVK_OBJECT_VIEW)
	{
		DropHold(((GfxVkViewObject *)object)->texture);
		DropHold(((GfxVkViewObject *)object)->buffer);
	}
	GfxVkLock_Take(&s_deadLock);
	object->refs = (u32)gfxVk.frameNumber;
	object->nextDead = s_dead;
	s_dead = object;
	GfxVkLock_Give(&s_deadLock);
	return 0;
}

static void DestroyObject(GfxVkObject *object);

// At the start of a frame, after its slot's fence: an object released while frame D was recorded is destroyed once
// D has finished. Objects released since stay listed.
void GfxVkObjects_CollectReleased()
{
	GfxVkLock_Take(&s_deadLock);
	GfxVkObject *list = s_dead;
	s_dead = nullptr;
	GfxVkLock_Give(&s_deadLock);
	GfxVkObject *keep = nullptr;
	while (list)
	{
		GfxVkObject *next = list->nextDead;
		if ((u64)list->refs <= gfxVk.completedFrame || !gfxVk.device)
			DestroyObject(list);
		else
		{
			list->nextDead = keep;
			keep = list;
		}
		list = next;
	}
	if (keep)
	{
		GfxVkLock_Take(&s_deadLock);
		GfxVkObject *tail = keep;
		while (tail->nextDead)
			tail = tail->nextDead;
		tail->nextDead = s_dead;
		s_dead = keep;
		GfxVkLock_Give(&s_deadLock);
	}
}

u32 GfxVkObjects_Live(GfxVkObjectType type)
{
	return s_live[type];
}

// ---- buffers ----------------------------------------------------------------------------------------------------
static VkBufferUsageFlags BufferUsage(const GfxVkBufferDesc *desc)
{
	VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if (desc->bind & GFXVK_BIND_VERTEX_BUFFER)
		usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
	if (desc->bind & GFXVK_BIND_INDEX_BUFFER)
		usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
	if (desc->bind & GFXVK_BIND_CONSTANT_BUFFER)
		usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
	if (desc->bind & (GFXVK_BIND_SHADER_RESOURCE | GFXVK_BIND_UNORDERED_ACCESS))
		usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
	return usage;
}

static bool IsRingBuffer(const GfxVkBufferDesc *desc)
{
	return desc->usage == GFXVK_USAGE_DYNAMIC && (desc->bind & GFXVK_BIND_CONSTANT_BUFFER);
}

struct BufferUpload
{
	GfxVkBuffer *staging;
	GfxVkBuffer *target;
	VkDeviceSize size;
};

static void RecordBufferUpload(VkCommandBuffer cmd, void *context)
{
	const BufferUpload *upload = (const BufferUpload *)context;
	VkBufferCopy region = {0, 0, upload->size};
	vk.CmdCopyBuffer(cmd, upload->staging->buffer, upload->target->buffer, 1, &region);
	VkMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT;
	VkDependencyInfo dependency = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
	dependency.memoryBarrierCount = 1;
	dependency.pMemoryBarriers = &barrier;
	vk.CmdPipelineBarrier2(cmd, &dependency);
}

// A device-local buffer's first contents, through a staging buffer of its own submitted at once: the engine makes
// most buffers while zones load, on the loading thread, and may use them in the next frame.
static bool UploadBuffer(GfxVkBuffer *target, const void *data, VkDeviceSize size)
{
	GfxVkBuffer staging;
	if (!GfxVkBuffer_Create(&staging, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true))
		return false;
	memcpy(staging.allocation.mapped, data, size);
	BufferUpload upload = {&staging, target, size};
	const bool ok = GfxVk_Submit(RecordBufferUpload, &upload);
	GfxVkBuffer_DestroyNow(&staging);  // GfxVk_Submit waited: a level loads for minutes without a frame
	return ok;
}

GfxVkBufferObject *GfxVkBufferObject_Create(const GfxVkBufferDesc *desc, const void *initialData)
{
	if (!desc->size)
	{
		GfxVk_SetError("a buffer of 0 bytes", 0);
		return nullptr;
	}
	GfxVkBufferObject *buffer = (GfxVkBufferObject *)NewObject(GFXVK_OBJECT_BUFFER);
	if (!buffer)
		return nullptr;
	buffer->desc = *desc;
	bool ok = true;
	if (IsRingBuffer(desc))
	{
		buffer->shadow = (u8 *)GfxVkPlatform_Alloc(desc->size);
		ok = buffer->shadow != nullptr;
		if (ok && initialData)
			memcpy(buffer->shadow, initialData, desc->size);
	}
	else if (desc->usage == GFXVK_USAGE_DYNAMIC)
	{
		ok = GfxVkBuffer_Create(&buffer->copies[0], desc->size, BufferUsage(desc), true);
		buffer->copyCount = ok ? 1 : 0;
		if (ok && initialData)
			memcpy(buffer->copies[0].allocation.mapped, initialData, desc->size);
	}
	else if (desc->usage == GFXVK_USAGE_STAGING)
	{
		ok = GfxVkBuffer_Create(&buffer->buffer, desc->size, BufferUsage(desc), true);
		if (ok && initialData)
			memcpy(buffer->buffer.allocation.mapped, initialData, desc->size);
	}
	else
	{
		ok = GfxVkBuffer_Create(&buffer->buffer, desc->size, BufferUsage(desc), false);
		if (ok && initialData)
			ok = UploadBuffer(&buffer->buffer, initialData, desc->size);
	}
	if (!ok)
	{
		GfxVkObject_Release(buffer);
		return nullptr;
	}
	return buffer;
}

// A copy the GPU no longer reads: taken last in a frame that has finished, or never.
static u32 FreeCopy(GfxVkBufferObject *buffer)
{
	for (u32 i = 0; i < buffer->copyCount; i++)
		if (i != buffer->current && buffer->copyFrame[i] <= gfxVk.completedFrame + 1)
			return i;
	if (buffer->copyCount == GFXVK_BUFFER_MAX_COPIES)
		return 0xFFFFFFFF;
	GfxVkBuffer *copy = &buffer->copies[buffer->copyCount];
	if (!GfxVkBuffer_Create(copy, buffer->desc.size, BufferUsage(&buffer->desc), true))
		return 0xFFFFFFFF;
	return buffer->copyCount++;
}

void *GfxVkBufferObject_Map(GfxVkBufferObject *buffer, u32 mapType)
{
	if (IsRingBuffer(&buffer->desc))
	{
		// mapped through a context (GfxVkCmd_MapConstants), which keeps its own renamed memory
		GfxVk_SetError("a dynamic constant buffer mapped without its context", (int)buffer->desc.size);
		return nullptr;
	}
	if (buffer->desc.usage == GFXVK_USAGE_DYNAMIC)
	{
		if (mapType == GFXVK_MAP_WRITE_DISCARD)
		{
			const u32 copy = FreeCopy(buffer);
			if (copy == 0xFFFFFFFF)
			{
				GfxVk_SetError("a dynamic buffer discarded more often than its copies allow", (int)buffer->desc.size);
				return nullptr;
			}
			buffer->current = copy;
			buffer->renamed = true;
		}
		buffer->copyFrame[buffer->current] = gfxVk.frameNumber + 1;
		return buffer->copies[buffer->current].allocation.mapped;
	}
	if (buffer->desc.usage == GFXVK_USAGE_STAGING)
		return buffer->buffer.allocation.mapped;
	GfxVk_SetError("Map of a buffer the CPU can't access", (int)buffer->desc.usage);
	return nullptr;
}

void GfxVkBufferObject_Unmap(GfxVkBufferObject *buffer)
{
	// the memory is host-coherent: nothing to flush
	(void)buffer;
}

bool GfxVkBufferObject_IsRing(const GfxVkBufferObject *buffer)
{
	return IsRingBuffer(&buffer->desc);
}

// A dynamic constant buffer's shared state (its shadow and the copy of it in this frame's ring) is written from
// whichever thread maps or binds it
static GfxVkLock s_shadowLock;

void GfxVkBufferObject_KeepContents(GfxVkBufferObject *buffer, const void *data)
{
	if (!buffer->shadow)
		return;
	GfxVkLock_Take(&s_shadowLock);
	memcpy(buffer->shadow, data, buffer->desc.size);
	buffer->ringFrame = 0;  // the frame's copy of the old contents no longer stands for the buffer
	GfxVkLock_Give(&s_shadowLock);
}

GfxVkBufferLocation GfxVkBufferObject_ConstantLocation(GfxVkBufferObject *buffer)
{
	if (!IsRingBuffer(&buffer->desc))
		return GfxVkBufferObject_Location(buffer);
	GfxVkLock_Take(&s_shadowLock);
	if (buffer->ringFrame != gfxVk.frameNumber + 1 && buffer->shadow
	    && GfxVkUpload_Alloc(buffer->desc.size, gfxVk.properties.limits.minUniformBufferOffsetAlignment, &buffer->ring))
	{
		memcpy(buffer->ring.data, buffer->shadow, buffer->desc.size);
		buffer->ringFrame = gfxVk.frameNumber + 1;
	}
	const GfxVkBufferLocation location = GfxVkBufferObject_Location(buffer);
	GfxVkLock_Give(&s_shadowLock);
	return location;
}

GfxVkBufferLocation GfxVkBufferObject_Location(const GfxVkBufferObject *buffer)
{
	GfxVkBufferLocation location = {};
	if (IsRingBuffer(&buffer->desc))
	{
		location.vkBuffer = buffer->ringFrame == gfxVk.frameNumber + 1 ? buffer->ring.buffer : VK_NULL_HANDLE;
		location.offset = buffer->ring.offset;
		location.size = buffer->desc.size;
		return location;
	}
	const GfxVkBuffer *gpu = buffer->desc.usage == GFXVK_USAGE_DYNAMIC ? &buffer->copies[buffer->current]
		: &buffer->buffer;
	location.buffer = (GfxVkBuffer *)gpu;
	location.vkBuffer = gpu->buffer;
	location.size = buffer->desc.size;
	return location;
}

static void DestroyBuffer(GfxVkBufferObject *buffer)
{
	GfxVkCmdList_ForgetBuffer(buffer);
	GfxVkBuffer_Destroy(&buffer->buffer);
	for (u32 i = 0; i < buffer->copyCount; i++)
		GfxVkBuffer_Destroy(&buffer->copies[i]);
	GfxVkPlatform_Free(buffer->shadow);
}

// ---- textures ---------------------------------------------------------------------------------------------------
u32 GfxVkTextureObject_MipCount(const GfxVkTextureDesc *desc)
{
	if (desc->mipLevels)
		return desc->mipLevels;
	u32 size = desc->width > desc->height ? desc->width : desc->height;
	if (desc->dimension == 3 && desc->depth > size)
		size = desc->depth;
	u32 mips = 1;
	while (size > 1)
	{
		size >>= 1;
		mips++;
	}
	return mips;
}

static u32 MipSize(u32 size, u32 mip)
{
	const u32 s = size >> mip;
	return s ? s : 1;
}

struct ImageUpload
{
	GfxVkImage *image;
	GfxVkBuffer *staging;
	VkBufferImageCopy *regions;
	u32 regionCount;
};

static void RecordImageUpload(VkCommandBuffer cmd, void *context)
{
	const ImageUpload *upload = (const ImageUpload *)context;
	GfxVkImage_Access(cmd, upload->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
	vk.CmdCopyBufferToImage(cmd, upload->staging->buffer, upload->image->image,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, upload->regionCount, upload->regions);
	GfxVkImage_Access(cmd, upload->image, GfxVkImage_ReadLayout(upload->image), false);
}

static void RecordImageLayout(VkCommandBuffer cmd, void *context)
{
	GfxVkImage *image = (GfxVkImage *)context;
	GfxVkImage_Access(cmd, image, GfxVkImage_ReadLayout(image), false);
}

// The image's first contents (D3D11_SUBRESOURCE_DATA, mips inner and array slices outer), repacked tightly into a
// staging buffer and copied in a submission of their own.
static bool UploadImage(GfxVkTextureObject *texture, const GfxVkSubresourceData *data)
{
	const GfxVkTextureDesc *desc = &texture->desc;
	const u32 mips = GfxVkTextureObject_MipCount(desc);
	const u32 slices = desc->dimension == 3 ? 1 : desc->arraySize;
	const VkDeviceSize count = (VkDeviceSize)mips * slices;
	VkDeviceSize total = 0;
	for (u32 slice = 0; slice < slices; slice++)
		for (u32 mip = 0; mip < mips; mip++)
		{
			const u32 depth = desc->dimension == 3 ? MipSize(desc->depth, mip) : 1;
			total += (VkDeviceSize)GfxVkFormat_RowPitch(desc->format, MipSize(desc->width, mip))
				* GfxVkFormat_Rows(desc->format, MipSize(desc->height, mip)) * depth;
			total = (total + 15) & ~(VkDeviceSize)15;
		}
	GfxVkBuffer staging;
	if (!GfxVkBuffer_Create(&staging, total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true))
		return false;
	VkBufferImageCopy *regions = (VkBufferImageCopy *)GfxVkPlatform_Alloc(count * sizeof(VkBufferImageCopy));
	if (!regions)
	{
		GfxVkBuffer_DestroyNow(&staging);
		return false;
	}
	u8 *out = (u8 *)staging.allocation.mapped;
	VkDeviceSize offset = 0;
	u32 region = 0;
	for (u32 slice = 0; slice < slices; slice++)
		for (u32 mip = 0; mip < mips; mip++)
		{
			const GfxVkSubresourceData *source = &data[slice * mips + mip];
			const u32 width = MipSize(desc->width, mip), height = MipSize(desc->height, mip);
			const u32 depth = desc->dimension == 3 ? MipSize(desc->depth, mip) : 1;
			const u32 pitch = GfxVkFormat_RowPitch(desc->format, width);
			const u32 rows = GfxVkFormat_Rows(desc->format, height);
			for (u32 z = 0; z < depth; z++)
				for (u32 row = 0; row < rows; row++)
				{
					const u8 *from = (const u8 *)source->data + (VkDeviceSize)z * source->slicePitch
						+ (VkDeviceSize)row * (source->rowPitch ? source->rowPitch : pitch);
					memcpy(out + offset + ((VkDeviceSize)z * rows + row) * pitch, from, pitch);
				}
			VkBufferImageCopy *r = &regions[region++];
			memset(r, 0, sizeof(*r));
			r->bufferOffset = offset;
			r->imageSubresource.aspectMask = texture->image.aspect & VK_IMAGE_ASPECT_DEPTH_BIT
				? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
			r->imageSubresource.mipLevel = mip;
			r->imageSubresource.baseArrayLayer = slice;
			r->imageSubresource.layerCount = 1;
			r->imageExtent = {width, height, depth};
			offset += (VkDeviceSize)pitch * rows * depth;
			offset = (offset + 15) & ~(VkDeviceSize)15;
		}
	ImageUpload upload = {&texture->image, &staging, regions, region};
	const bool ok = GfxVk_Submit(RecordImageUpload, &upload);
	GfxVkPlatform_Free(regions);
	GfxVkBuffer_DestroyNow(&staging);  // GfxVk_Submit waited: a level loads for minutes without a frame
	return ok;
}

static bool CreateCpuCopy(GfxVkTextureObject *texture)
{
	const GfxVkTextureDesc *desc = &texture->desc;
	const u32 mips = GfxVkTextureObject_MipCount(desc);
	const u32 slices = desc->dimension == 3 ? 1 : desc->arraySize;
	texture->subresources = mips * slices;
	texture->subresourceOffset = (u32 *)GfxVkPlatform_Alloc(texture->subresources * 3 * sizeof(u32));
	if (!texture->subresourceOffset)
		return false;
	texture->subresourceRowPitch = texture->subresourceOffset + texture->subresources;
	texture->subresourceSlicePitch = texture->subresourceRowPitch + texture->subresources;
	u32 total = 0;
	for (u32 slice = 0; slice < slices; slice++)
		for (u32 mip = 0; mip < mips; mip++)
		{
			const u32 index = slice * mips + mip;
			const u32 pitch = GfxVkFormat_RowPitch(desc->format, MipSize(desc->width, mip));
			const u32 rows = GfxVkFormat_Rows(desc->format, MipSize(desc->height, mip));
			const u32 depth = desc->dimension == 3 ? MipSize(desc->depth, mip) : 1;
			texture->subresourceOffset[index] = total;
			texture->subresourceRowPitch[index] = pitch;
			texture->subresourceSlicePitch[index] = pitch * rows;
			total += (pitch * rows * depth + 15) & ~15u;
		}
	texture->cpu = (u8 *)GfxVkPlatform_Alloc(total ? total : 16);
	return texture->cpu != nullptr;
}

GfxVkTextureObject *GfxVkTextureObject_Create(const GfxVkTextureDesc *desc, const GfxVkSubresourceData *initialData)
{
	const GfxVkFormatInfo *info = GfxVkFormat_Info(desc->format);
	if (info->kind == GFXVK_FORMAT_NONE || !desc->width || !desc->height)
	{
		GfxVk_SetError("a texture in a format the renderer doesn't take", (int)desc->format);
		return nullptr;
	}
	GfxVkTextureObject *texture = (GfxVkTextureObject *)NewObject(GFXVK_OBJECT_TEXTURE);
	if (!texture)
		return nullptr;
	texture->desc = *desc;
	if (!texture->desc.depth)
		texture->desc.depth = 1;
	if (!texture->desc.arraySize)
		texture->desc.arraySize = 1;
	desc = &texture->desc;
	const bool depthStencil = (desc->bind & GFXVK_BIND_DEPTH_STENCIL) != 0;
	// R32G8X24 and R24G8 only have depth and stencil views: a texture of theirs is a depth image even when it is never a
	// depth target itself (a copy of the depth buffer that shaders read)
	const bool depthFamily = info->typeless && info->depthFormat != VK_FORMAT_UNDEFINED
		&& (info->depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT || info->depthFormat == VK_FORMAT_D24_UNORM_S8_UINT);
	texture->format = GfxVkFormat_Image(desc->format, depthStencil || depthFamily);
	bool ok = true;
	if (desc->usage == GFXVK_USAGE_STAGING || desc->usage == GFXVK_USAGE_DYNAMIC)
		ok = CreateCpuCopy(texture);
	if (ok && desc->usage != GFXVK_USAGE_STAGING)
	{
		GfxVkImageParms parms = {};
		parms.format = texture->format;
		parms.dimension = desc->dimension;
		parms.width = desc->width;
		parms.height = desc->dimension == 1 ? 1 : desc->height;
		parms.depth = desc->dimension == 3 ? desc->depth : 1;
		parms.mipLevels = GfxVkTextureObject_MipCount(desc);
		parms.arrayLayers = desc->dimension == 3 ? 1 : desc->arraySize;
		parms.samples = desc->samples > 1 ? (VkSampleCountFlagBits)desc->samples : VK_SAMPLE_COUNT_1_BIT;
		parms.cube = (desc->misc & GFXVK_MISC_TEXTURECUBE) != 0;
		parms.mutableFormat = info->typeless || info->kind == GFXVK_FORMAT_DEPTH
			|| (desc->misc & GFXVK_MISC_MUTABLE_FORMAT) != 0;
		parms.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		if (desc->bind & GFXVK_BIND_RENDER_TARGET)
			parms.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		if (depthStencil)
			parms.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
		if (desc->bind & GFXVK_BIND_UNORDERED_ACCESS)
			parms.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
		// a depth image's views are its own format with an aspect, not another format
		if (depthStencil || depthFamily || GfxVkFormat_Info(desc->format)->kind == GFXVK_FORMAT_DEPTH)
			parms.mutableFormat = false;
		ok = GfxVkImage_Create(&texture->image, &parms);
		if (ok && initialData)
			ok = UploadImage(texture, initialData);
		else if (ok)
			ok = GfxVk_Submit(RecordImageLayout, &texture->image);
	}
	if (ok && desc->usage == GFXVK_USAGE_STAGING && (desc->cpuAccess & GFXVK_CPU_ACCESS_READ))
	{
		u32 last = texture->subresources - 1;
		const u32 size = texture->subresourceOffset[last] + texture->subresourceSlicePitch[last]
			* (desc->dimension == 3 ? desc->depth : 1);
		ok = GfxVkBuffer_Create(&texture->readback, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
	}
	if (ok && texture->cpu && initialData)
	{
		const u32 mips = GfxVkTextureObject_MipCount(desc);
		for (u32 i = 0; i < texture->subresources; i++)
		{
			const u32 mip = i % mips;
			const u32 rows = GfxVkFormat_Rows(desc->format, MipSize(desc->height, mip));
			for (u32 row = 0; row < rows; row++)
				memcpy(texture->cpu + texture->subresourceOffset[i] + row * texture->subresourceRowPitch[i],
					(const u8 *)initialData[i].data + (u64)row * initialData[i].rowPitch,
					texture->subresourceRowPitch[i]);
		}
	}
	if (!ok)
	{
		GfxVkObject_Release(texture);
		return nullptr;
	}
	return texture;
}

void *GfxVkTextureObject_Map(GfxVkTextureObject *texture, u32 subresource, u32 mapType, u32 *rowPitch,
	u32 *slicePitch)
{
	if (!texture->cpu || subresource >= texture->subresources)
	{
		GfxVk_SetError("Map of a texture the CPU can't access", (int)texture->desc.usage);
		return nullptr;
	}
	if ((mapType == GFXVK_MAP_READ || mapType == GFXVK_MAP_READ_WRITE) && texture->readback.buffer)
	{
		// the caller waited for the copy into `readback` (GfxVkTexture_WaitReadback)
		if (texture->readbackFrame)
			memcpy(texture->cpu, texture->readback.allocation.mapped, texture->readback.size);
	}
	*rowPitch = texture->subresourceRowPitch[subresource];
	*slicePitch = texture->subresourceSlicePitch[subresource];
	return texture->cpu + texture->subresourceOffset[subresource];
}

void GfxVkTextureObject_Unmap(GfxVkTextureObject *texture, u32 subresource)
{
	(void)texture;
	(void)subresource;
}

static void DestroyTexture(GfxVkTextureObject *texture)
{
	GfxVkImage_Destroy(&texture->image);
	GfxVkBuffer_Destroy(&texture->readback);
	GfxVkPlatform_Free(texture->cpu);
	GfxVkPlatform_Free(texture->subresourceOffset);
}

// ---- views ------------------------------------------------------------------------------------------------------
static VkImageViewType ViewType(u32 dimension, const GfxVkImage *image)
{
	switch (dimension)
	{
	case GFXVK_VIEW_1D:
		return VK_IMAGE_VIEW_TYPE_1D;
	case GFXVK_VIEW_1D_ARRAY:
		return VK_IMAGE_VIEW_TYPE_1D_ARRAY;
	case GFXVK_VIEW_2D:
	case GFXVK_VIEW_2DMS:
		return VK_IMAGE_VIEW_TYPE_2D;
	case GFXVK_VIEW_2D_ARRAY:
	case GFXVK_VIEW_2DMS_ARRAY:
		return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
	case GFXVK_VIEW_3D:
		return VK_IMAGE_VIEW_TYPE_3D;
	case GFXVK_VIEW_CUBE:
		return VK_IMAGE_VIEW_TYPE_CUBE;
	case GFXVK_VIEW_CUBE_ARRAY:
		return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
	default:
		return image->type == VK_IMAGE_TYPE_3D ? VK_IMAGE_VIEW_TYPE_3D
			: image->type == VK_IMAGE_TYPE_1D ? VK_IMAGE_VIEW_TYPE_1D : VK_IMAGE_VIEW_TYPE_2D;
	}
}

// A null description: the whole resource in its own format and natural dimension.
static GfxVkViewDesc WholeTexture(const GfxVkTextureObject *texture, GfxVkViewKind kind)
{
	GfxVkViewDesc desc = {};
	const GfxVkTextureDesc *t = &texture->desc;
	desc.format = t->format;
	desc.mipCount = kind == GFXVK_VIEW_SHADER_RESOURCE ? 0xFFFFFFFF : 1;
	desc.sliceCount = t->dimension == 3 ? 1 : t->arraySize;
	if (t->dimension == 1)
		desc.dimension = t->arraySize > 1 ? GFXVK_VIEW_1D_ARRAY : GFXVK_VIEW_1D;
	else if (t->dimension == 3)
		desc.dimension = GFXVK_VIEW_3D;
	else if ((t->misc & GFXVK_MISC_TEXTURECUBE) && kind == GFXVK_VIEW_SHADER_RESOURCE)
		desc.dimension = t->arraySize > 6 ? GFXVK_VIEW_CUBE_ARRAY : GFXVK_VIEW_CUBE;
	else if (t->samples > 1)
		desc.dimension = t->arraySize > 1 ? GFXVK_VIEW_2DMS_ARRAY : GFXVK_VIEW_2DMS;
	else
		desc.dimension = t->arraySize > 1 ? GFXVK_VIEW_2D_ARRAY : GFXVK_VIEW_2D;
	return desc;
}

GfxVkViewObject *GfxVkViewObject_CreateForTexture(GfxVkViewKind kind, GfxVkTextureObject *texture,
	const GfxVkViewDesc *descIn)
{
	if (!texture || !texture->image.image)
	{
		GfxVk_SetError("a view of a texture without an image", (int)kind);
		return nullptr;
	}
	GfxVkViewDesc desc = descIn ? *descIn : WholeTexture(texture, kind);
	if (!desc.format)
		desc.format = texture->desc.format;
	GfxVkImage *image = &texture->image;
	const u32 mips = image->mipLevels;
	if (desc.mipCount == 0xFFFFFFFF || desc.firstMip + desc.mipCount > mips)
		desc.mipCount = desc.firstMip < mips ? mips - desc.firstMip : 1;
	if (!desc.sliceCount)
		desc.sliceCount = 1;
	if (desc.dimension == GFXVK_VIEW_CUBE)
		desc.sliceCount = 6;
	if (desc.dimension == GFXVK_VIEW_CUBE_ARRAY)
		desc.sliceCount *= 6;
	if (desc.dimension == GFXVK_VIEW_3D || image->type == VK_IMAGE_TYPE_3D)
	{
		desc.firstSlice = 0;
		desc.sliceCount = 1;
	}
	const GfxVkFormatInfo *info = GfxVkFormat_Info(desc.format);
	VkImageAspectFlags aspect = image->aspect;
	VkFormat format = image->format;
	if (image->aspect & VK_IMAGE_ASPECT_DEPTH_BIT)
	{
		// a depth image: shaders read its depth, or its stencil for a stencil-aspect format; attachments use both
		if (kind == GFXVK_VIEW_SHADER_RESOURCE)
			aspect = info->kind == GFXVK_FORMAT_STENCIL ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
	}
	else if (info->format != VK_FORMAT_UNDEFINED && (image->flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT))
	{
		format = info->format;
	}
	GfxVkViewObject *view = (GfxVkViewObject *)NewObject(GFXVK_OBJECT_VIEW);
	if (!view)
		return nullptr;
	view->kind = kind;
	view->desc = desc;
	view->texture = texture;
	view->image = image;
	Hold(texture);
	VkImageViewType type = ViewType(desc.dimension, image);
	if (kind != GFXVK_VIEW_SHADER_RESOURCE && type == VK_IMAGE_VIEW_TYPE_CUBE)
		type = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
	const VkComponentMapping swizzle = kind == GFXVK_VIEW_SHADER_RESOURCE ? GfxVkFormat_Swizzle(desc.format)
		: VkComponentMapping{VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
			VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
	const u32 viewMips = kind == GFXVK_VIEW_SHADER_RESOURCE ? desc.mipCount : 1;
	const VkImageUsageFlags usage = kind == GFXVK_VIEW_SHADER_RESOURCE ? VK_IMAGE_USAGE_SAMPLED_BIT
		: kind == GFXVK_VIEW_UNORDERED_ACCESS ? VK_IMAGE_USAGE_STORAGE_BIT
		: kind == GFXVK_VIEW_DEPTH_STENCIL ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
		: VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	view->view = GfxVkImage_CreateViewEx(image, type, format, aspect, swizzle, desc.firstMip, viewMips,
		desc.firstSlice, desc.sliceCount, usage);
	view->target.image = image;
	view->target.view = view->view;
	view->target.mip = desc.firstMip;
	view->target.firstLayer = desc.firstSlice;
	view->target.layerCount = desc.sliceCount;
	view->target.aspect = aspect;
	view->target.format = format != image->format ? format : VK_FORMAT_UNDEFINED;
	if (!view->view)
	{
		GfxVkObject_Release(view);
		return nullptr;
	}
	return view;
}

GfxVkViewObject *GfxVkViewObject_CreateForBuffer(GfxVkViewKind kind, GfxVkBufferObject *buffer,
	const GfxVkViewDesc *desc)
{
	if (!buffer)
		return nullptr;
	GfxVkViewObject *view = (GfxVkViewObject *)NewObject(GFXVK_OBJECT_VIEW);
	if (!view)
		return nullptr;
	view->kind = kind;
	if (desc)
		view->desc = *desc;
	view->buffer = buffer;
	Hold(buffer);
	return view;
}

GfxVkViewObject *GfxVkViewObject_CreateForSwapImage(GfxVkImage *image)
{
	GfxVkViewObject *view = (GfxVkViewObject *)NewObject(GFXVK_OBJECT_VIEW);
	if (!view)
		return nullptr;
	view->kind = GFXVK_VIEW_RENDER_TARGET;
	view->backBuffer = true;
	view->image = image;
	view->target.image = image;
	view->target.view = image->view;
	view->target.layerCount = 1;
	view->target.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
	view->desc.mipCount = 1;
	view->desc.sliceCount = 1;
	return view;
}

static void DestroyView(GfxVkViewObject *view)
{
	if (view->view && view->texture)
		vk.DestroyImageView(gfxVk.device, view->view, nullptr);
}

// ---- state objects ----------------------------------------------------------------------------------------------
GfxVkSamplerObject *GfxVkSamplerObject_Create(const VkSamplerCreateInfo *info)
{
	GfxVkSamplerObject *sampler = (GfxVkSamplerObject *)NewObject(GFXVK_OBJECT_SAMPLER);
	if (!sampler)
		return nullptr;
	sampler->sampler = GfxVkSampler_Create(info);
	if (!sampler->sampler)
	{
		GfxVkObject_Release(sampler);
		return nullptr;
	}
	return sampler;
}

GfxVkBlendObject *GfxVkBlendObject_Create(const GfxVkBlendState *description)
{
	const GfxVkBlendState *state = GfxVkBlendState_Create(description);
	GfxVkBlendObject *object = state ? (GfxVkBlendObject *)NewObject(GFXVK_OBJECT_BLEND) : nullptr;
	if (object)
		object->state = state;
	return object;
}

GfxVkDepthStencilObject *GfxVkDepthStencilObject_Create(const GfxVkDepthStencilState *description)
{
	const GfxVkDepthStencilState *state = GfxVkDepthStencilState_Create(description);
	GfxVkDepthStencilObject *object = state ? (GfxVkDepthStencilObject *)NewObject(GFXVK_OBJECT_DEPTH_STENCIL)
		: nullptr;
	if (object)
		object->state = state;
	return object;
}

GfxVkRasterizerObject *GfxVkRasterizerObject_Create(const GfxVkRasterizerState *description)
{
	const GfxVkRasterizerState *state = GfxVkRasterizerState_Create(description);
	GfxVkRasterizerObject *object = state ? (GfxVkRasterizerObject *)NewObject(GFXVK_OBJECT_RASTERIZER) : nullptr;
	if (object)
		object->state = state;
	return object;
}

// ---- shaders ----------------------------------------------------------------------------------------------------
static u32 Read32(const u8 *p)
{
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

// A DXBC container's chunk by its four-character code.
static const u8 *FindChunk(const void *bytecode, u32 size, const char *fourcc, u32 *chunkSize)
{
	const u8 *data = (const u8 *)bytecode;
	if (size < 32 || memcmp(data, "DXBC", 4))
		return nullptr;
	const u32 count = Read32(data + 28);
	for (u32 i = 0; i < count && 32 + i * 4 + 4 <= size; i++)
	{
		const u32 offset = Read32(data + 32 + i * 4);
		if (offset + 8 > size)
			return nullptr;
		if (!memcmp(data + offset, fourcc, 4))
		{
			*chunkSize = Read32(data + offset + 4);
			if (offset + 8 + *chunkSize > size)
				return nullptr;
			return data + offset + 8;
		}
	}
	return nullptr;
}

enum
{
	SHADER_ARENA = 16 << 20,
};

static char Lower(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool SameName(const char *a, const char *b)
{
	for (; *a && *b; a++, b++)
		if (Lower(*a) != Lower(*b))
			return false;
	return *a == *b;
}

// The components a pixel shader's SV_Target outputs have, 4 bits a target, from its output signature (24-byte entries
// after the element count: name offset, semantic index, system value, component type, register, mask)
static u32 TargetMask(const void *bytecode, u32 size)
{
	u32 osgnSize = 0;
	const u8 *osgn = FindChunk(bytecode, size, "OSGN", &osgnSize);
	if (!osgn || osgnSize < 8)
		return 0xFFFFFFFF;
	u32 mask = 0;
	const u32 entries = Read32(osgn);
	for (u32 i = 0; i < entries && 8 + i * 24 + 24 <= osgnSize; i++)
	{
		const u8 *entry = osgn + 8 + i * 24;
		const u32 nameOffset = Read32(entry);
		const u32 reg = Read32(entry + 16);
		if (nameOffset < osgnSize && reg < GFXVK_MAX_COLOR_TARGETS && SameName((const char *)osgn + nameOffset, "SV_Target"))
			mask |= (u32)(entry[20] & 0xF) << (reg * 4);
	}
	return mask;
}

GfxVkShaderObject *GfxVkShaderObject_Create(GfxVkStage stage, const void *bytecode, u32 size)
{
	GfxVkShaderObject *object = (GfxVkShaderObject *)NewObject(GFXVK_OBJECT_SHADER);
	if (!object)
		return nullptr;
	u32 isgnSize = 0;
	const u8 *isgn = FindChunk(bytecode, size, "ISGN", &isgnSize);
	if (stage == GFXVK_VS && isgn)
	{
		object->inputSignature = (u8 *)GfxVkPlatform_Alloc(isgnSize);
		if (object->inputSignature)
		{
			memcpy(object->inputSignature, isgn, isgnSize);
			object->inputSignatureSize = isgnSize;
		}
	}
	if (stage == GFXVK_GS)
	{
		GfxVk_SetError("a geometry shader: the shader converter doesn't take them (the game has none)", (int)stage);
		return object;
	}
	gfxvk::Arena arena = {(uint8_t *)GfxVkPlatform_Alloc(SHADER_ARENA), SHADER_ARENA, 0};
	if (!arena.base)
	{
		GfxVk_SetError("out of memory converting a shader", (int)stage);
		return object;
	}
	gfxvk::ShaderBindings bindings = {};
	// a graphics stage's set is its GfxVkStage, a compute shader's set 0 (gfx_device.h)
	bindings.constantSet = bindings.textureSet = bindings.samplerSet = bindings.bufferSet = bindings.uavSet =
		stage == GFXVK_CS ? 0 : stage;
	bindings.constantBinding = 0;
	bindings.samplerBinding = GFXVK_BINDING_SAMPLER;
	bindings.textureBinding = GFXVK_BINDING_RESOURCE;
	bindings.bufferBinding = GFXVK_BINDING_RESOURCE;
	bindings.uavBinding = GFXVK_BINDING_UNORDERED;
	bindings.flags = gfxVk.flushDenorms ? gfxvk::SHADER_FLAG_FLUSH_DENORMS : 0u;
	gfxvk::ShaderResult result = {};
	if (!gfxvk::DxbcToSpirv(bytecode, size, bindings, arena, result))
	{
		GfxVk_SetError(result.error ? result.error : "a shader the converter refused", (int)result.errorToken);
		GfxVkPlatform_Free(arena.base);
		return object;
	}
	GfxVkShaderBinding list[GFXVK_BINDINGS];
	u32 count = 0;
	for (u32 i = 0; i < 14; i++)
		if (result.info.constantBufferVec4s[i])
			list[count++] = {i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER};
	for (u32 i = 0; i < 16; i++)
		if (result.info.samplers & (1u << i))
			list[count++] = {GFXVK_BINDING_SAMPLER + i, VK_DESCRIPTOR_TYPE_SAMPLER};
	for (u32 i = 0; i < 32; i++)
	{
		if (result.info.rawBuffers & (1u << i))
			list[count++] = {GFXVK_BINDING_RESOURCE + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
		else if (result.info.textures & (1u << i))
			list[count++] = {GFXVK_BINDING_RESOURCE + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE};
	}
	for (u32 i = 0; i < GFXVK_UNORDERED_SLOTS; i++)
		if (result.info.uavBuffers & (1u << i))
			list[count++] = {GFXVK_BINDING_UNORDERED + i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
	object->inputRegisters = result.info.inputRegisters;
	const u32 controlPoints = stage == GFXVK_HS ? result.info.inputControlPoints : 0;
	object->shader = GfxVkShader_Create(stage, result.words, result.wordCount, list, count, controlPoints);
	if (object->shader && stage == GFXVK_PS)
		object->shader->targetMask = TargetMask(bytecode, size);
	GfxVkPlatform_Free(arena.base);
	return object;
}

static void DestroyShader(GfxVkShaderObject *object)
{
	if (object->shader)
		GfxVkShader_Destroy(object->shader);
	GfxVkPlatform_Free(object->inputSignature);
}

// ---- input layouts ----------------------------------------------------------------------------------------------
GfxVkInputLayoutObject *GfxVkInputLayoutObject_Create(const GfxVkInputElement *elements, u32 count,
	const void *bytecode, u32 bytecodeSize)
{
	u32 isgnSize = 0;
	const u8 *isgn = FindChunk(bytecode, bytecodeSize, "ISGN", &isgnSize);
	if (!isgn || isgnSize < 8)
	{
		GfxVk_SetError("an input layout for a shader without an input signature", 0);
		return nullptr;
	}
	GfxVkVertexLayout layout = {};
	u32 slotEnd[GFXVK_VERTEX_STREAMS] = {};
	u32 offsets[32];
	for (u32 i = 0; i < count && i < 32; i++)
	{
		const GfxVkInputElement *e = &elements[i];
		if (e->slot >= GFXVK_VERTEX_STREAMS)
		{
			GfxVk_SetError("an input element past the vertex streams", (int)e->slot);
			return nullptr;
		}
		offsets[i] = e->offset == 0xFFFFFFFF ? slotEnd[e->slot] : e->offset;
		const u32 bytes = GfxVkFormat_Info(e->format)->blockBytes;
		slotEnd[e->slot] = offsets[i] + bytes;
		if (e->slot + 1 > layout.streamCount)
			layout.streamCount = e->slot + 1;
		layout.streamRate[e->slot] = e->perInstance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
	}
	// the signature: element count, then 24-byte entries (name offset, semantic index, system value, component
	// type, register, mask, read mask)
	const u32 entries = Read32(isgn);
	for (u32 i = 0; i < entries && 8 + i * 24 + 24 <= isgnSize; i++)
	{
		const u8 *entry = isgn + 8 + i * 24;
		const u32 nameOffset = Read32(entry);
		const u32 semanticIndex = Read32(entry + 4);
		const u32 systemValue = Read32(entry + 8);
		const u32 reg = Read32(entry + 16);
		const u8 readMask = entry[21];
		if (systemValue != 0 || !readMask || nameOffset >= isgnSize)
			continue;  // a system value (vertex id, instance id) or an input the shader doesn't read
		const char *name = (const char *)isgn + nameOffset;
		u32 found = 0xFFFFFFFF;
		for (u32 e = 0; e < count && e < 32; e++)
			if (elements[e].semanticIndex == semanticIndex && SameName(elements[e].semantic, name))
			{
				found = e;
				break;
			}
		if (found == 0xFFFFFFFF)
		{
			GfxVk_SetError("a vertex shader input no element of the layout supplies", (int)reg);
			return nullptr;
		}
		if (layout.attributeCount == GFXVK_VERTEX_ATTRIBUTES)
			break;
		VkVertexInputAttributeDescription *a = &layout.attributes[layout.attributeCount++];
		a->location = reg;
		a->binding = elements[found].slot;
		a->format = GfxVkFormat_Info(elements[found].format)->format;
		a->offset = offsets[found];
	}
	const GfxVkVertexLayout *shared = GfxVkVertexLayout_Create(&layout);
	if (!shared)
		return nullptr;
	GfxVkInputLayoutObject *object = (GfxVkInputLayoutObject *)NewObject(GFXVK_OBJECT_INPUT_LAYOUT);
	if (object)
		object->layout = shared;
	return object;
}

// ---- queries ----------------------------------------------------------------------------------------------------
GfxVkQueryObject *GfxVkQueryObject_Create(u32 kind)
{
	GfxVkQueryObject *query = (GfxVkQueryObject *)NewObject(GFXVK_OBJECT_QUERY);
	if (query)
	{
		query->kind = kind;
		query->index = GFXVK_QUERY_NONE;
	}
	return query;
}

// ---- finished command lists ----------------------------------------------------------------------------------------
GfxVkCommandListObject *GfxVkCommandListObject_Create()
{
	GfxVkCommandListObject *object = (GfxVkCommandListObject *)NewObject(GFXVK_OBJECT_COMMAND_LIST);
	if (!object)
		return nullptr;
	object->list = GfxVkCmdList_Create();
	if (!object->list)
	{
		GfxVkObject_Release(object);
		return nullptr;
	}
	return object;
}

// ---- destruction ------------------------------------------------------------------------------------------------
static void DestroyObject(GfxVkObject *object)
{
	switch (object->type)
	{
	case GFXVK_OBJECT_BUFFER:
		DestroyBuffer((GfxVkBufferObject *)object);
		break;
	case GFXVK_OBJECT_TEXTURE:
		DestroyTexture((GfxVkTextureObject *)object);
		break;
	case GFXVK_OBJECT_VIEW:
		DestroyView((GfxVkViewObject *)object);
		break;
	case GFXVK_OBJECT_SAMPLER:
		if (((GfxVkSamplerObject *)object)->sampler)
			vk.DestroySampler(gfxVk.device, ((GfxVkSamplerObject *)object)->sampler, nullptr);
		break;
	case GFXVK_OBJECT_SHADER:
		DestroyShader((GfxVkShaderObject *)object);
		break;
	case GFXVK_OBJECT_COMMAND_LIST:
		GfxVkCmdList_Destroy(((GfxVkCommandListObject *)object)->list);
		break;
	case GFXVK_OBJECT_QUERY:
		GfxVkQuery_Forget((GfxVkQueryObject *)object);
		break;
	default:  // state objects and layouts are shared and kept
		break;
	}
	__atomic_sub_fetch(&s_live[object->type], 1, __ATOMIC_RELAXED);
	GfxVkPlatform_Free(object);
}
