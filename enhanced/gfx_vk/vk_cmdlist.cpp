// The contexts' command lists and the frame they are replayed into (vk_cmdlist.h).

#include <string.h>

#include "vk_cmdlist.h"
#include "vk_platform.h"

enum OpKind : u32
{
	OP_TARGETS,
	OP_CLEAR_COLOR,
	OP_CLEAR_DEPTH,
	OP_VIEWPORT,
	OP_SCISSOR,
	OP_BLEND,
	OP_DEPTH_STENCIL,
	OP_RASTERIZER,
	OP_SHADER,
	OP_LAYOUT,
	OP_TOPOLOGY,
	OP_VERTEX_BUFFER,
	OP_INDEX_BUFFER,
	OP_CONSTANTS,
	OP_SAMPLER,
	OP_TEXTURE,
	OP_UNORDERED,
	OP_DRAW,
	OP_DRAW_INDEXED,
	OP_DISPATCH,
	OP_COPY_BUFFER,
	OP_UPLOAD_IMAGE,
	OP_COPY_IMAGE,
	OP_IMAGE_TO_BUFFER,
	OP_RESOLVE,
	OP_MIPS,
	OP_CLEAR_STATE,
	OP_EXECUTE,
	OP_BEGIN_QUERY,
	OP_END_QUERY,
};

struct OpHeader
{
	OpKind kind;
	u32 size;  // bytes, header included
};

// The buffers a context has bound, as the engine bound them: a Map(WRITE_DISCARD) gives a dynamic buffer new memory
// (a ring allocation, or another copy), and in Direct3D the draws after it see the new contents through the same
// binding, so the bindings that name the buffer are recorded again at its Unmap (GfxVkCmd_BufferRenamed).
struct BoundBuffers
{
	GfxVkBufferObject *constants[GFXVK_STAGES][GFXVK_CONSTANT_SLOTS];
	GfxVkBufferObject *vertex[GFXVK_VERTEX_STREAMS];
	u32 vertexStride[GFXVK_VERTEX_STREAMS], vertexOffset[GFXVK_VERTEX_STREAMS];
	GfxVkBufferObject *index;
	u32 indexFormat, indexOffset;
};

// A dynamic constant buffer mapped through this context in this frame: Direct3D renames a buffer for the context
// that discards it (workers map the same buffers on their own deferred contexts at once), so the renamed memory is
// the context's, and its bindings in this context use it
struct RenamedConstants
{
	GfxVkBufferObject *buffer;
	GfxVkUpload upload;
	u64 frame;  // gfxVk.frameNumber + 1 when it was mapped
};

enum
{
	RENAMED_CONSTANTS = 64,  // the engine maps a handful of dynamic constant buffers per context in a frame
};

struct GfxVkCmdList
{
	u8 *data;
	u32 used, capacity;
	u32 stencilRef;  // what the depth-stencil op last set, for OMSetDepthStencilState's pair
	BoundBuffers bound;
	RenamedConstants renamed[RENAMED_CONSTANTS];
	u32 nextRenamed;
	GfxVkCmdList *next;  // every list, for a buffer's destruction (s_lists)
};

static GfxVkCmdList *s_lists;

// Submissions are counted: a frame's own, and the extra ones a wait for the GPU in mid-frame makes. A query is done
// once the submission that carried the commands before its End has finished.
static u64 s_submission = 1;         // the submission being recorded
static u64 s_completedSubmission;    // every submission up to this one has finished
static u64 s_frameSubmission[GFXVK_FRAMES];  // the last submission of each frame slot

// The back buffer's place in a recorded target: the image is whichever the frame presents.
static GfxVkImage s_backBufferMarker;

GfxVkCmdList *GfxVkCmdList_Create()
{
	GfxVkCmdList *list = (GfxVkCmdList *)GfxVkPlatform_Alloc(sizeof(GfxVkCmdList));
	if (list)
	{
		memset(list, 0, sizeof(*list));
		list->next = s_lists;
		s_lists = list;
	}
	return list;
}

void GfxVkCmdList_Destroy(GfxVkCmdList *list)
{
	if (!list)
		return;
	for (GfxVkCmdList **at = &s_lists; *at; at = &(*at)->next)
		if (*at == list)
		{
			*at = list->next;
			break;
		}
	GfxVkPlatform_Free(list->data);
	GfxVkPlatform_Free(list);
}

// A buffer being destroyed: no list keeps it as bound (the engine unbinds before releasing, as Direct3D's bindings
// hold a reference; this keeps a later buffer at the same address from being taken for it)
void GfxVkCmdList_ForgetBuffer(const GfxVkBufferObject *buffer)
{
	for (GfxVkCmdList *list = s_lists; list; list = list->next)
	{
		BoundBuffers *b = &list->bound;
		for (u32 stage = 0; stage < GFXVK_STAGES; stage++)
			for (u32 slot = 0; slot < GFXVK_CONSTANT_SLOTS; slot++)
				if (b->constants[stage][slot] == buffer)
					b->constants[stage][slot] = nullptr;
		for (u32 slot = 0; slot < GFXVK_VERTEX_STREAMS; slot++)
			if (b->vertex[slot] == buffer)
				b->vertex[slot] = nullptr;
		if (b->index == buffer)
			b->index = nullptr;
		for (u32 i = 0; i < RENAMED_CONSTANTS; i++)
			if (list->renamed[i].buffer == buffer)
				list->renamed[i].buffer = nullptr;
	}
}

static RenamedConstants *FindRenamed(GfxVkCmdList *list, const GfxVkBufferObject *buffer)
{
	for (u32 i = 0; i < RENAMED_CONSTANTS; i++)
		if (list->renamed[i].buffer == buffer && list->renamed[i].frame == gfxVk.frameNumber + 1)
			return &list->renamed[i];
	return nullptr;
}

void *GfxVkCmd_MapConstants(GfxVkCmdList *list, GfxVkBufferObject *buffer)
{
	RenamedConstants *entry = FindRenamed(list, buffer);
	if (!entry)
	{
		// a free entry, or one from an earlier frame, or else the oldest taken
		for (u32 i = 0; i < RENAMED_CONSTANTS && !entry; i++)
			if (!list->renamed[i].buffer || list->renamed[i].frame != gfxVk.frameNumber + 1)
				entry = &list->renamed[i];
		if (!entry)
		{
			entry = &list->renamed[list->nextRenamed];
			list->nextRenamed = (list->nextRenamed + 1) % RENAMED_CONSTANTS;
		}
	}
	GfxVkUpload upload;
	if (!GfxVkUpload_Alloc(buffer->desc.size, gfxVk.properties.limits.minUniformBufferOffsetAlignment, &upload))
		return nullptr;
	entry->buffer = buffer;
	entry->upload = upload;
	entry->frame = gfxVk.frameNumber + 1;
	return upload.data;
}

void GfxVkCmd_UnmapConstants(GfxVkCmdList *list, GfxVkBufferObject *buffer)
{
	RenamedConstants *entry = FindRenamed(list, buffer);
	if (!entry)
		return;
	GfxVkBufferObject_KeepContents(buffer, entry->upload.data);
	GfxVkCmd_BufferRenamed(list, buffer);
}

bool GfxVkCmdList_Empty(const GfxVkCmdList *list)
{
	return !list->used;
}

static void *Push(GfxVkCmdList *list, OpKind kind, u32 payload)
{
	const u32 size = (u32)((sizeof(OpHeader) + payload + 7) & ~7u);
	if (list->used + size > list->capacity)
	{
		u32 capacity = list->capacity ? list->capacity * 2 : 64 << 10;
		while (capacity < list->used + size)
			capacity *= 2;
		u8 *grown = (u8 *)GfxVkPlatform_Realloc(list->data, capacity);
		if (!grown)
		{
			GfxVk_SetError("out of memory recording a command list", (int)capacity);
			return nullptr;
		}
		list->data = grown;
		list->capacity = capacity;
	}
	OpHeader *header = (OpHeader *)(list->data + list->used);
	header->kind = kind;
	header->size = size;
	list->used += size;
	return header + 1;
}

template <class T> static T *PushOp(GfxVkCmdList *list, OpKind kind)
{
	T *op = (T *)Push(list, kind, sizeof(T));
	if (op)
		memset(op, 0, sizeof(T));
	return op;
}

// ---- payloads ---------------------------------------------------------------------------------------------------
struct TargetsOp
{
	u32 count;
	GfxVkTarget color[GFXVK_MAX_COLOR_TARGETS];
	GfxVkTarget depth;
};

struct ClearOp
{
	GfxVkTarget target;
	float rgba[4];
	u32 flags;
	float depth;
	u8 stencil;
};

struct ViewportOp
{
	float x, y, width, height, minDepth, maxDepth;
};

struct ScissorOp
{
	int rect[4];
};

struct StateOp
{
	const void *state;
	u32 stencilRef;
};

struct ShaderOp
{
	GfxVkStage stage;
	const GfxVkShader *shader;
};

struct TopologyOp
{
	VkPrimitiveTopology topology;
};

struct BufferBindOp
{
	u32 slot;
	GfxVkStage stage;
	VkBuffer buffer;
	VkDeviceSize offset, range;
	u32 stride;
	VkIndexType indexType;
};

struct SamplerOp
{
	GfxVkStage stage;
	u32 slot;
	VkSampler sampler;
};

struct ViewOp
{
	GfxVkStage stage;
	u32 slot;
	GfxVkView view;
};

struct DrawOp
{
	u32 count, instances, first;
	int baseVertex;
	u32 firstInstance;
};

struct CopyBufferOp
{
	VkBuffer src, dst;
	VkDeviceSize srcOffset, dstOffset, size;
};

struct ImageRegionOp
{
	GfxVkImage *image;
	VkBuffer buffer;
	VkBufferImageCopy region;
};

struct CopyImageOp
{
	GfxVkImage *dst;
	GfxVkImage *src;
	u32 regionCount;
	VkImageCopy regions[1];  // followed by the rest
};

struct ImageOp
{
	GfxVkImage *dst;
	GfxVkImage *src;
	u32 dstSubresource, srcSubresource;
};

struct ExecuteOp
{
	GfxVkCmdList *list;
};

// ---- recording --------------------------------------------------------------------------------------------------
static GfxVkTarget TargetOf(GfxVkViewObject *view)
{
	GfxVkTarget target = {};
	if (!view)
		return target;
	target = view->target;
	if (view->backBuffer)
		target.image = &s_backBufferMarker;
	return target;
}

void GfxVkCmd_SetTargets(GfxVkCmdList *list, u32 count, GfxVkViewObject *const *color, GfxVkViewObject *depth)
{
	TargetsOp *op = PushOp<TargetsOp>(list, OP_TARGETS);
	if (!op)
		return;
	// Direct3D packs nothing: a null view leaves its slot unbound. Vulkan's attachments are taken in order, so the
	// bound views are kept in their slots up to the last one bound.
	u32 last = 0;
	for (u32 i = 0; i < count && i < GFXVK_MAX_COLOR_TARGETS; i++)
		if (color && color[i])
			last = i + 1;
	op->count = last;
	for (u32 i = 0; i < last; i++)
		op->color[i] = TargetOf(color[i]);
	op->depth = TargetOf(depth);
}

void GfxVkCmd_ClearColor(GfxVkCmdList *list, GfxVkViewObject *view, const float *rgba)
{
	if (!view)
		return;
	ClearOp *op = PushOp<ClearOp>(list, OP_CLEAR_COLOR);
	if (!op)
		return;
	op->target = TargetOf(view);
	memcpy(op->rgba, rgba, sizeof(op->rgba));
}

void GfxVkCmd_ClearDepthStencil(GfxVkCmdList *list, GfxVkViewObject *view, u32 flags, float depth, u8 stencil)
{
	if (!view)
		return;
	ClearOp *op = PushOp<ClearOp>(list, OP_CLEAR_DEPTH);
	if (!op)
		return;
	op->target = TargetOf(view);
	op->flags = flags;
	op->depth = depth;
	op->stencil = stencil;
}

void GfxVkCmd_SetViewport(GfxVkCmdList *list, float x, float y, float width, float height, float minDepth,
	float maxDepth)
{
	ViewportOp *op = PushOp<ViewportOp>(list, OP_VIEWPORT);
	if (op)
		*op = {x, y, width, height, minDepth, maxDepth};
}

void GfxVkCmd_SetScissor(GfxVkCmdList *list, int left, int top, int right, int bottom)
{
	ScissorOp *op = PushOp<ScissorOp>(list, OP_SCISSOR);
	if (!op)
		return;
	op->rect[0] = left;
	op->rect[1] = top;
	op->rect[2] = right > left ? right - left : 0;
	op->rect[3] = bottom > top ? bottom - top : 0;
}

void GfxVkCmd_SetBlend(GfxVkCmdList *list, GfxVkBlendObject *blend)
{
	StateOp *op = PushOp<StateOp>(list, OP_BLEND);
	if (op)
		op->state = blend ? blend->state : nullptr;
}

void GfxVkCmd_SetDepthStencil(GfxVkCmdList *list, GfxVkDepthStencilObject *depthStencil, u32 stencilRef)
{
	StateOp *op = PushOp<StateOp>(list, OP_DEPTH_STENCIL);
	if (!op)
		return;
	op->state = depthStencil ? depthStencil->state : nullptr;
	op->stencilRef = stencilRef;
}

void GfxVkCmd_SetRasterizer(GfxVkCmdList *list, GfxVkRasterizerObject *rasterizer)
{
	StateOp *op = PushOp<StateOp>(list, OP_RASTERIZER);
	if (op)
		op->state = rasterizer ? rasterizer->state : nullptr;
}

void GfxVkCmd_SetShader(GfxVkCmdList *list, GfxVkStage stage, GfxVkShaderObject *shader)
{
	ShaderOp *op = PushOp<ShaderOp>(list, OP_SHADER);
	if (!op)
		return;
	op->stage = stage;
	op->shader = shader ? shader->shader : nullptr;
}

void GfxVkCmd_SetInputLayout(GfxVkCmdList *list, GfxVkInputLayoutObject *layout)
{
	StateOp *op = PushOp<StateOp>(list, OP_LAYOUT);
	if (op)
		op->state = layout ? layout->layout : nullptr;
}

void GfxVkCmd_SetTopology(GfxVkCmdList *list, u32 topology)
{
	TopologyOp *op = PushOp<TopologyOp>(list, OP_TOPOLOGY);
	if (!op)
		return;
	switch (topology)
	{
	case 1:
		op->topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
		break;
	case 2:
		op->topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
		break;
	case 3:
		op->topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
		break;
	case 5:
		op->topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
		break;
	default:
		op->topology = topology >= 33 && topology <= 64 ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST
			: VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		break;
	}
}

void GfxVkCmd_SetVertexBuffer(GfxVkCmdList *list, u32 slot, GfxVkBufferObject *buffer, u32 stride, u32 offset)
{
	if (slot < GFXVK_VERTEX_STREAMS)
	{
		list->bound.vertex[slot] = buffer;
		list->bound.vertexStride[slot] = stride;
		list->bound.vertexOffset[slot] = offset;
	}
	BufferBindOp *op = PushOp<BufferBindOp>(list, OP_VERTEX_BUFFER);
	if (!op)
		return;
	op->slot = slot;
	op->stride = stride;
	if (buffer)
	{
		const GfxVkBufferLocation location = GfxVkBufferObject_Location(buffer);
		op->buffer = location.vkBuffer;
		op->offset = location.offset + offset;
	}
}

void GfxVkCmd_SetIndexBuffer(GfxVkCmdList *list, GfxVkBufferObject *buffer, u32 format, u32 offset)
{
	list->bound.index = buffer;
	list->bound.indexFormat = format;
	list->bound.indexOffset = offset;
	BufferBindOp *op = PushOp<BufferBindOp>(list, OP_INDEX_BUFFER);
	if (!op)
		return;
	op->indexType = format == 42 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
	if (buffer)
	{
		const GfxVkBufferLocation location = GfxVkBufferObject_Location(buffer);
		op->buffer = location.vkBuffer;
		op->offset = location.offset + offset;
	}
}

void GfxVkCmd_SetConstantBuffer(GfxVkCmdList *list, GfxVkStage stage, u32 slot, GfxVkBufferObject *buffer)
{
	if (stage < GFXVK_STAGES && slot < GFXVK_CONSTANT_SLOTS)
		list->bound.constants[stage][slot] = buffer;
	BufferBindOp *op = PushOp<BufferBindOp>(list, OP_CONSTANTS);
	if (!op)
		return;
	op->stage = stage;
	op->slot = slot;
	if (buffer)
	{
		const RenamedConstants *entry = FindRenamed(list, buffer);
		const GfxVkBufferLocation location = entry ? GfxVkBufferLocation{}
			: GfxVkBufferObject_ConstantLocation(buffer);
		op->buffer = entry ? entry->upload.buffer : location.vkBuffer;
		op->offset = entry ? entry->upload.offset : location.offset;
		op->range = buffer->desc.size;
	}
}

void GfxVkCmd_SetSampler(GfxVkCmdList *list, GfxVkStage stage, u32 slot, GfxVkSamplerObject *sampler)
{
	SamplerOp *op = PushOp<SamplerOp>(list, OP_SAMPLER);
	if (!op)
		return;
	op->stage = stage;
	op->slot = slot;
	op->sampler = sampler ? sampler->sampler : VK_NULL_HANDLE;
}

// A view as a shader slot holds it: the image and its range, or a buffer's current location.
static GfxVkView ViewOf(GfxVkViewObject *object)
{
	GfxVkView view = {};
	if (!object)
		return view;
	if (object->buffer)
	{
		const GfxVkBufferLocation location = GfxVkBufferObject_Location(object->buffer);
		view.buffer = location.buffer;
		view.vkBuffer = location.vkBuffer;
		// what the view's elements are: a raw view's are 32-bit words; a structured buffer's (format UNKNOWN), its
		// stride; a typed view's, its format's size
		const GfxVkBufferDesc *desc = &object->buffer->desc;
		u32 element = 4;
		if (object->desc.dimension != GFXVK_VIEW_RAW_BUFFER)
		{
			if (!object->desc.format && (desc->misc & GFXVK_MISC_STRUCTURED) && desc->stride)
				element = desc->stride;
			else if (object->desc.format && GfxVkFormat_Info(object->desc.format)->blockBytes)
				element = GfxVkFormat_Info(object->desc.format)->blockBytes;
		}
		view.offset = location.offset + (VkDeviceSize)object->desc.firstElement * element;
		view.range = object->desc.elementCount ? (VkDeviceSize)object->desc.elementCount * element
			: location.size - (VkDeviceSize)object->desc.firstElement * element;
		return view;
	}
	view.image = object->image;
	view.imageView = object->view;
	view.firstMip = object->desc.firstMip;
	view.mipCount = object->desc.mipCount;
	view.firstLayer = object->desc.firstSlice;
	view.layerCount = object->desc.sliceCount;
	return view;
}

void GfxVkCmd_SetShaderResource(GfxVkCmdList *list, GfxVkStage stage, u32 slot, GfxVkViewObject *view)
{
	ViewOp *op = PushOp<ViewOp>(list, OP_TEXTURE);
	if (!op)
		return;
	op->stage = stage;
	op->slot = slot;
	op->view = ViewOf(view);
}

void GfxVkCmd_SetUnorderedAccess(GfxVkCmdList *list, GfxVkStage stage, u32 slot, GfxVkViewObject *view)
{
	ViewOp *op = PushOp<ViewOp>(list, OP_UNORDERED);
	if (!op)
		return;
	op->stage = stage;
	op->slot = slot;
	op->view = ViewOf(view);
}

void GfxVkCmd_Draw(GfxVkCmdList *list, u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance)
{
	DrawOp *op = PushOp<DrawOp>(list, OP_DRAW);
	if (op)
		*op = {vertexCount, instanceCount, firstVertex, 0, firstInstance};
}

void GfxVkCmd_DrawIndexed(GfxVkCmdList *list, u32 indexCount, u32 instanceCount, u32 firstIndex, int baseVertex,
	u32 firstInstance)
{
	DrawOp *op = PushOp<DrawOp>(list, OP_DRAW_INDEXED);
	if (op)
		*op = {indexCount, instanceCount, firstIndex, baseVertex, firstInstance};
}

void GfxVkCmd_Dispatch(GfxVkCmdList *list, u32 x, u32 y, u32 z)
{
	DrawOp *op = PushOp<DrawOp>(list, OP_DISPATCH);
	if (op)
		*op = {x, y, z, 0, 0};
}

void GfxVkCmd_UpdateBuffer(GfxVkCmdList *list, GfxVkBufferObject *buffer, u32 offset, const void *data, u32 size)
{
	if (!buffer || !size)
		return;
	const GfxVkBufferLocation location = GfxVkBufferObject_Location(buffer);
	GfxVkUpload upload;
	if (!location.vkBuffer || !GfxVkUpload_Alloc(size, 16, &upload))
		return;
	memcpy(upload.data, data, size);
	CopyBufferOp *op = PushOp<CopyBufferOp>(list, OP_COPY_BUFFER);
	if (op)
		*op = {upload.buffer, location.vkBuffer, upload.offset, location.offset + offset, size};
}

static u32 MipOf(const GfxVkTextureObject *texture, u32 subresource)
{
	return subresource % GfxVkTextureObject_MipCount(&texture->desc);
}

static u32 SliceOf(const GfxVkTextureObject *texture, u32 subresource)
{
	return subresource / GfxVkTextureObject_MipCount(&texture->desc);
}

static u32 MipSize(u32 size, u32 mip)
{
	const u32 s = size >> mip;
	return s ? s : 1;
}

static VkImageAspectFlags CopyAspect(const GfxVkImage *image)
{
	return image->aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
}

// Rows of a region of one subresource, from `data` at its pitches, packed into the ring and copied into the image.
static void RecordUpload(GfxVkCmdList *list, GfxVkTextureObject *texture, u32 subresource, u32 x, u32 y, u32 z,
	u32 width, u32 height, u32 depth, const u8 *data, u32 rowPitch, u32 slicePitch)
{
	const u32 format = texture->desc.format;
	const u32 pitch = GfxVkFormat_RowPitch(format, width);
	const u32 rows = GfxVkFormat_Rows(format, height);
	GfxVkUpload upload;
	if (!pitch || !GfxVkUpload_Alloc((VkDeviceSize)pitch * rows * depth, 16, &upload))
		return;
	for (u32 slice = 0; slice < depth; slice++)
		for (u32 row = 0; row < rows; row++)
			memcpy((u8 *)upload.data + ((VkDeviceSize)slice * rows + row) * pitch,
				data + (VkDeviceSize)slice * slicePitch + (VkDeviceSize)row * rowPitch, pitch);
	ImageRegionOp *op = PushOp<ImageRegionOp>(list, OP_UPLOAD_IMAGE);
	if (!op)
		return;
	op->image = &texture->image;
	op->buffer = upload.buffer;
	op->region.bufferOffset = upload.offset;
	op->region.imageSubresource.aspectMask = CopyAspect(&texture->image);
	op->region.imageSubresource.mipLevel = MipOf(texture, subresource);
	op->region.imageSubresource.baseArrayLayer = texture->desc.dimension == 3 ? 0 : SliceOf(texture, subresource);
	op->region.imageSubresource.layerCount = 1;
	op->region.imageOffset = {(int)x, (int)y, (int)z};
	op->region.imageExtent = {width, height, depth};
}

void GfxVkCmd_UpdateTexture(GfxVkCmdList *list, GfxVkTextureObject *texture, u32 subresource, const u32 *box,
	const void *data, u32 rowPitch, u32 slicePitch)
{
	if (!texture || !texture->image.image || !data)
		return;
	const u32 mip = MipOf(texture, subresource);
	u32 x = 0, y = 0, z = 0;
	u32 width = MipSize(texture->desc.width, mip), height = MipSize(texture->desc.height, mip);
	u32 depth = texture->desc.dimension == 3 ? MipSize(texture->desc.depth, mip) : 1;
	if (box)
	{
		x = box[0];
		y = box[1];
		z = box[2];
		width = box[3] - box[0];
		height = box[4] - box[1];
		depth = box[5] - box[2];
	}
	RecordUpload(list, texture, subresource, x, y, z, width, height, depth, (const u8 *)data, rowPitch, slicePitch);
}

void GfxVkCmd_UploadMapped(GfxVkCmdList *list, GfxVkTextureObject *texture, u32 subresource)
{
	if (!texture || !texture->cpu || !texture->image.image || subresource >= texture->subresources)
		return;
	const u32 mip = MipOf(texture, subresource);
	const u32 depth = texture->desc.dimension == 3 ? MipSize(texture->desc.depth, mip) : 1;
	RecordUpload(list, texture, subresource, 0, 0, 0, MipSize(texture->desc.width, mip),
		MipSize(texture->desc.height, mip), depth, texture->cpu + texture->subresourceOffset[subresource],
		texture->subresourceRowPitch[subresource], texture->subresourceSlicePitch[subresource]);
}

// One subresource of a texture to another: a staging texture's CPU copy goes up through the ring, a texture with an
// image is copied on the GPU, and a copy into a staging texture with read access goes to its readback buffer.
static void CopyTextureSubresource(GfxVkCmdList *list, GfxVkTextureObject *dst, u32 dstSub, u32 x, u32 y, u32 z,
	GfxVkTextureObject *src, u32 srcSub, const u32 *box)
{
	const u32 srcMip = MipOf(src, srcSub);
	u32 sx = 0, sy = 0, sz = 0;
	u32 width = MipSize(src->desc.width, srcMip), height = MipSize(src->desc.height, srcMip);
	u32 depth = src->desc.dimension == 3 ? MipSize(src->desc.depth, srcMip) : 1;
	if (box)
	{
		sx = box[0];
		sy = box[1];
		sz = box[2];
		width = box[3] - box[0];
		height = box[4] - box[1];
		depth = box[5] - box[2];
	}
	if (!src->image.image && src->cpu && dst->image.image)
	{
		const u32 rowPitch = src->subresourceRowPitch[srcSub];
		const u32 slicePitch = src->subresourceSlicePitch[srcSub];
		const GfxVkFormatInfo *info = GfxVkFormat_Info(src->desc.format);
		const u8 *data = src->cpu + src->subresourceOffset[srcSub] + (u64)sz * slicePitch
			+ (u64)(sy / info->blockSize) * rowPitch + (u64)(sx / info->blockSize) * info->blockBytes;
		RecordUpload(list, dst, dstSub, x, y, z, width, height, depth, data, rowPitch, slicePitch);
		return;
	}
	if (src->image.image && dst->image.image)
	{
		CopyImageOp *op = PushOp<CopyImageOp>(list, OP_COPY_IMAGE);
		if (!op)
			return;
		op->dst = &dst->image;
		op->src = &src->image;
		op->regionCount = 1;
		VkImageCopy *r = &op->regions[0];
		r->srcSubresource = {CopyAspect(&src->image), srcMip,
			src->desc.dimension == 3 ? 0 : SliceOf(src, srcSub), 1};
		r->dstSubresource = {CopyAspect(&dst->image), MipOf(dst, dstSub),
			dst->desc.dimension == 3 ? 0 : SliceOf(dst, dstSub), 1};
		r->srcOffset = {(int)sx, (int)sy, (int)sz};
		r->dstOffset = {(int)x, (int)y, (int)z};
		r->extent = {width, height, depth};
		return;
	}
	if (src->image.image && dst->readback.buffer)
	{
		ImageRegionOp *op = PushOp<ImageRegionOp>(list, OP_IMAGE_TO_BUFFER);
		if (!op)
			return;
		op->image = &src->image;
		op->buffer = dst->readback.buffer;
		dst->readbackFrame = s_submission;
		op->region.bufferOffset = dst->subresourceOffset[dstSub];
		op->region.imageSubresource = {CopyAspect(&src->image), srcMip,
			src->desc.dimension == 3 ? 0 : SliceOf(src, srcSub), 1};
		op->region.imageOffset = {(int)sx, (int)sy, (int)sz};
		op->region.imageExtent = {width, height, depth};
		return;
	}
	GfxVk_SetError("a texture copy the renderer doesn't make", (int)dst->desc.usage);
}

void GfxVkCmd_CopyResource(GfxVkCmdList *list, GfxVkObject *dst, GfxVkObject *src)
{
	if (!dst || !src || dst->type != src->type)
		return;
	if (dst->type == GFXVK_OBJECT_BUFFER)
	{
		GfxVkBufferObject *d = (GfxVkBufferObject *)dst, *s = (GfxVkBufferObject *)src;
		const GfxVkBufferLocation from = GfxVkBufferObject_Location(s), to = GfxVkBufferObject_Location(d);
		CopyBufferOp *op = PushOp<CopyBufferOp>(list, OP_COPY_BUFFER);
		if (op && from.vkBuffer && to.vkBuffer)
			*op = {from.vkBuffer, to.vkBuffer, from.offset, to.offset, from.size < to.size ? from.size : to.size};
		if (d->desc.usage == GFXVK_USAGE_STAGING)
			d->readbackFrame = s_submission;
		return;
	}
	GfxVkTextureObject *d = (GfxVkTextureObject *)dst, *s = (GfxVkTextureObject *)src;
	const u32 count = d->subresources ? d->subresources
		: GfxVkTextureObject_MipCount(&d->desc) * (d->desc.dimension == 3 ? 1 : d->desc.arraySize);
	for (u32 i = 0; i < count; i++)
		CopyTextureSubresource(list, d, i, 0, 0, 0, s, i, nullptr);
}

void GfxVkCmd_CopySubresourceRegion(GfxVkCmdList *list, GfxVkObject *dst, u32 dstSubresource, u32 x, u32 y, u32 z,
	GfxVkObject *src, u32 srcSubresource, const u32 *box)
{
	if (!dst || !src || dst->type != src->type)
		return;
	if (dst->type == GFXVK_OBJECT_BUFFER)
	{
		const GfxVkBufferLocation from = GfxVkBufferObject_Location((GfxVkBufferObject *)src);
		const GfxVkBufferLocation to = GfxVkBufferObject_Location((GfxVkBufferObject *)dst);
		const VkDeviceSize start = box ? box[0] : 0;
		const VkDeviceSize size = box ? box[3] - box[0] : from.size;
		CopyBufferOp *op = PushOp<CopyBufferOp>(list, OP_COPY_BUFFER);
		if (op && from.vkBuffer && to.vkBuffer)
			*op = {from.vkBuffer, to.vkBuffer, from.offset + start, to.offset + x, size};
		GfxVkBufferObject *d = (GfxVkBufferObject *)dst;
		if (d->desc.usage == GFXVK_USAGE_STAGING)
			d->readbackFrame = s_submission;
		return;
	}
	CopyTextureSubresource(list, (GfxVkTextureObject *)dst, dstSubresource, x, y, z, (GfxVkTextureObject *)src,
		srcSubresource, box);
}

void GfxVkCmd_Resolve(GfxVkCmdList *list, GfxVkTextureObject *dst, u32 dstSubresource, GfxVkTextureObject *src,
	u32 srcSubresource)
{
	if (!dst || !src)
		return;
	ImageOp *op = PushOp<ImageOp>(list, OP_RESOLVE);
	if (op)
		*op = {&dst->image, &src->image, dstSubresource, srcSubresource};
}

void GfxVkCmd_GenerateMips(GfxVkCmdList *list, GfxVkViewObject *view)
{
	if (!view || !view->image)
		return;
	ImageOp *op = PushOp<ImageOp>(list, OP_MIPS);
	if (op)
		*op = {view->image, nullptr, view->desc.firstMip, view->desc.firstSlice};
}

void GfxVkCmd_ClearState(GfxVkCmdList *list)
{
	memset(&list->bound, 0, sizeof(list->bound));
	Push(list, OP_CLEAR_STATE, 0);
}

void GfxVkCmd_BufferRenamed(GfxVkCmdList *list, GfxVkBufferObject *buffer)
{
	const BoundBuffers bound = list->bound;  // the Set calls below write it back unchanged
	for (u32 stage = 0; stage < GFXVK_STAGES; stage++)
		for (u32 slot = 0; slot < GFXVK_CONSTANT_SLOTS; slot++)
			if (bound.constants[stage][slot] == buffer)
				GfxVkCmd_SetConstantBuffer(list, (GfxVkStage)stage, slot, buffer);
	for (u32 slot = 0; slot < GFXVK_VERTEX_STREAMS; slot++)
		if (bound.vertex[slot] == buffer)
			GfxVkCmd_SetVertexBuffer(list, slot, buffer, bound.vertexStride[slot], bound.vertexOffset[slot]);
	if (bound.index == buffer)
		GfxVkCmd_SetIndexBuffer(list, buffer, bound.indexFormat, bound.indexOffset);
}

void GfxVkCmd_Execute(GfxVkCmdList *list, GfxVkCmdList *worker)
{
	if (!worker || !worker->used)
		return;
	// the worker's list starts from the default state and leaves none behind (FinishCommandList(FALSE),
	// ExecuteCommandList(FALSE)); its ops are copied, so the worker can record its next list at once
	Push(list, OP_CLEAR_STATE, 0);
	const u32 size = worker->used;
	u8 *ops = (u8 *)Push(list, OP_EXECUTE, size);
	if (ops)
		memcpy(ops, worker->data, size);
	worker->used = 0;
	memset(&worker->bound, 0, sizeof(worker->bound));
	memset(&list->bound, 0, sizeof(list->bound));
	Push(list, OP_CLEAR_STATE, 0);
}

// ---- queries ----------------------------------------------------------------------------------------------------
// Each frame slot has a pool of occlusion queries, reset when the slot's command buffer begins. A query takes the
// next one at its Begin (as replayed) and is noted in s_occlusionQueries, so that when the slot comes round again
// (its frame finished: the fence was waited for) the counts still unread are copied into their queries before the
// reset. Begin and End are recorded outside rendering (the renderer ends its rendering instance first), so a query
// spans the draws between them whatever targets they use.
struct QueryOp
{
	GfxVkQueryObject *query;
};

static GfxVkQueryObject *s_occlusionQueries[GFXVK_FRAMES][GFXVK_OCCLUSION_QUERIES];
static u32 s_occlusionUsed[GFXVK_FRAMES];
static u64 s_occlusionGeneration[GFXVK_FRAMES];  // bumped at each reset of the slot's pool
static bool s_occlusionFull;                      // reported once

static bool IsOcclusion(const GfxVkQueryObject *query)
{
	return query->kind == GFXVK_QUERY_OCCLUSION || query->kind == GFXVK_QUERY_OCCLUSION_PREDICATE;
}

static bool InPool(const GfxVkQueryObject *query)
{
	return query->index != GFXVK_QUERY_NONE && query->generation == s_occlusionGeneration[query->poolSlot];
}

void GfxVkQuery_Forget(GfxVkQueryObject *query)
{
	if (query && IsOcclusion(query) && InPool(query)
	    && s_occlusionQueries[query->poolSlot][query->index] == query)
		s_occlusionQueries[query->poolSlot][query->index] = nullptr;
}

void GfxVkCmd_BeginQuery(GfxVkCmdList *list, GfxVkQueryObject *query)
{
	if (!query || !IsOcclusion(query))
		return;
	QueryOp *op = PushOp<QueryOp>(list, OP_BEGIN_QUERY);
	if (op)
		op->query = query;
	query->endFrame = 0;
	query->hasResult = false;
}

void GfxVkCmd_EndQuery(GfxVkCmdList *list, GfxVkQueryObject *query)
{
	if (!query)
		return;
	query->endFrame = s_submission;
	if (!IsOcclusion(query))
	{
		query->result = 1;
		return;
	}
	QueryOp *op = PushOp<QueryOp>(list, OP_END_QUERY);
	if (op)
		op->query = query;
	query->hasResult = false;
}

static bool Finished(u64 submission)
{
	return submission <= s_completedSubmission;
}

static void WaitFor(GfxVkCmdList *immediate, u64 submission);

bool GfxVkQuery_GetData(GfxVkQueryObject *query, u64 *result)
{
	if (!query || !query->endFrame || !Finished(query->endFrame))
		return false;
	if (IsOcclusion(query) && !query->hasResult)
	{
		// finished but its pool not yet reused: read its count there
		if (!InPool(query) || query->active)
			return false;
		u64 count = 0;
		if (vk.GetQueryPoolResults(gfxVk.device, gfxVk.frames[query->poolSlot].occlusion, query->index, 1,
			    sizeof(count), &count, sizeof(count), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
			return false;
		query->result = count;
		query->hasResult = true;
	}
	if (result)
		*result = query->result;
	return true;
}

void GfxVkQuery_Wait(GfxVkCmdList *immediate, GfxVkQueryObject *query)
{
	if (query && query->endFrame && !Finished(query->endFrame))
		WaitFor(immediate, query->endFrame);
}

void GfxVkTexture_WaitReadback(GfxVkCmdList *immediate, GfxVkTextureObject *texture)
{
	if (texture && texture->readbackFrame && !Finished(texture->readbackFrame))
		WaitFor(immediate, texture->readbackFrame);
}

void GfxVkBuffer_WaitReadback(GfxVkCmdList *immediate, GfxVkBufferObject *buffer)
{
	if (buffer && buffer->readbackFrame && !Finished(buffer->readbackFrame))
		WaitFor(immediate, buffer->readbackFrame);
}

// ---- the frame ----------------------------------------------------------------------------------------------------
static GfxDevice s_device;
static const GfxVkBlendState *s_defaultBlend;
static const GfxVkDepthStencilState *s_defaultDepthStencil;
static const GfxVkRasterizerState *s_defaultRasterizer;
static const GfxVkBlendState *s_blend;
static const GfxVkDepthStencilState *s_depthStencil;
static const GfxVkRasterizerState *s_rasterizer;
static u32 s_stencilRef;
static int s_scissor[4];  // the context's scissor rectangle, in force when the rasterizer state enables the test

static void ApplyScissor()
{
	static const int everything[4] = {0, 0, 32767, 32767};
	s_device.SetScissor(s_rasterizer && s_rasterizer->scissorTest ? s_scissor : everything);
}

GfxDevice *GfxVkFrame_Device()
{
	return &s_device;
}

// Direct3D's defaults for a null state object.
static void CreateDefaults()
{
	if (s_defaultBlend)
		return;
	GfxVkBlendState blend = {};
	for (u32 i = 0; i < GFXVK_MAX_COLOR_TARGETS; i++)
	{
		blend.targets[i].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
		blend.targets[i].dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
		blend.targets[i].colorBlendOp = VK_BLEND_OP_ADD;
		blend.targets[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		blend.targets[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
		blend.targets[i].alphaBlendOp = VK_BLEND_OP_ADD;
		blend.targets[i].colorWriteMask = 0xF;
	}
	s_defaultBlend = GfxVkBlendState_Create(&blend);
	GfxVkDepthStencilState depth = {};
	depth.depthTest = depth.depthWrite = true;
	depth.depthCompare = VK_COMPARE_OP_LESS;
	depth.front = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xFF, 0xFF, 0};
	depth.back = depth.front;
	s_defaultDepthStencil = GfxVkDepthStencilState_Create(&depth);
	GfxVkRasterizerState raster = {};
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	raster.cullMode = VK_CULL_MODE_BACK_BIT;
	raster.depthClip = true;
	s_defaultRasterizer = GfxVkRasterizerState_Create(&raster);
}

static void ApplyStates()
{
	s_device.SetRenderStates(s_blend ? s_blend : s_defaultBlend,
		s_depthStencil ? s_depthStencil : s_defaultDepthStencil, s_rasterizer ? s_rasterizer : s_defaultRasterizer,
		(u8)s_stencilRef);
	ApplyScissor();
}

static GfxVkTarget Resolved(const GfxVkTarget *target)
{
	GfxVkTarget t = *target;
	if (t.image == &s_backBufferMarker)
	{
		t.image = GfxVk_BackBuffer();
		t.view = t.image ? t.image->view : VK_NULL_HANDLE;
	}
	return t;
}

static void ResetBindings()
{
	s_device.ResetState();
	s_blend = nullptr;
	s_depthStencil = nullptr;
	s_rasterizer = nullptr;
	s_stencilRef = 0;
	memset(s_scissor, 0, sizeof(s_scissor));
	ApplyStates();
}

static VkImageLayout CopyLayout(const GfxVkImage *image, bool destination)
{
	if (image->layout == VK_IMAGE_LAYOUT_GENERAL)
		return VK_IMAGE_LAYOUT_GENERAL;
	return destination ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
}

static void BufferBarrier(VkCommandBuffer cmd)
{
	VkMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
	VkDependencyInfo dependency = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
	dependency.memoryBarrierCount = 1;
	dependency.pMemoryBarriers = &barrier;
	vk.CmdPipelineBarrier2(cmd, &dependency);
}

static void GenerateMips(VkCommandBuffer cmd, GfxVkImage *image, u32 firstMip, u32 layer)
{
	GfxVkImage_Access(cmd, image, VK_IMAGE_LAYOUT_GENERAL, true);
	for (u32 mip = firstMip + 1; mip < image->mipLevels; mip++)
	{
		VkImageBlit blit = {};
		blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, layer, 1};
		blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, layer, 1};
		blit.srcOffsets[1] = {(int)MipSize(image->extent.width, mip - 1), (int)MipSize(image->extent.height, mip - 1),
			1};
		blit.dstOffsets[1] = {(int)MipSize(image->extent.width, mip), (int)MipSize(image->extent.height, mip), 1};
		vk.CmdBlitImage(cmd, image->image, VK_IMAGE_LAYOUT_GENERAL, image->image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit,
			VK_FILTER_LINEAR);
		image->lastWrote = true;
		GfxVkImage_Access(cmd, image, VK_IMAGE_LAYOUT_GENERAL, true);
	}
}

// Replayed Begin: the next query of the slot's pool. A full pool (more than GFXVK_OCCLUSION_QUERIES in a frame) is
// reported once; such a query counts nothing and reads 0.
static void ReplayBeginQuery(VkCommandBuffer cmd, GfxVkQueryObject *query)
{
	const u32 slot = gfxVk.frame;
	GfxVkQuery_Forget(query);
	query->active = false;
	query->index = GFXVK_QUERY_NONE;
	if (s_occlusionUsed[slot] >= GFXVK_OCCLUSION_QUERIES)
	{
		if (!s_occlusionFull)
			GfxVk_SetError("more occlusion queries in a frame than the pool holds", GFXVK_OCCLUSION_QUERIES);
		s_occlusionFull = true;
		return;
	}
	s_device.EndRendering();
	query->poolSlot = slot;
	query->index = s_occlusionUsed[slot]++;
	query->generation = s_occlusionGeneration[slot];
	s_occlusionQueries[slot][query->index] = query;
	const bool precise = query->kind == GFXVK_QUERY_OCCLUSION && gfxVk.enabled.occlusionQueryPrecise;
	vk.CmdBeginQuery(cmd, gfxVk.frames[slot].occlusion, query->index, precise ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
	query->active = true;
}

static void ReplayEndQuery(VkCommandBuffer cmd, GfxVkQueryObject *query)
{
	query->endFrame = s_submission;
	if (query->index == GFXVK_QUERY_NONE)
	{
		query->result = 0;
		query->hasResult = true;
		return;
	}
	if (!query->active)
		return;
	s_device.EndRendering();
	vk.CmdEndQuery(cmd, gfxVk.frames[query->poolSlot].occlusion, query->index);
	query->active = false;
}

// A query is begun and ended in one command buffer: one still counting when the commands are submitted (in
// mid-frame or at present) ends there, with what it has counted; its End later only marks when it was read.
static void EndActiveQueries(VkCommandBuffer cmd)
{
	const u32 slot = gfxVk.frame;
	for (u32 i = 0; i < s_occlusionUsed[slot]; i++)
	{
		GfxVkQueryObject *query = s_occlusionQueries[slot][i];
		if (query && query->active)
		{
			vk.CmdEndQuery(cmd, gfxVk.frames[slot].occlusion, i);
			query->active = false;
		}
	}
}

// The slot's frame has finished: the counts not yet read go into their queries, and the pool is reset for the frame
// beginning in `cmd`.
static void RecycleOcclusion(VkCommandBuffer cmd)
{
	const u32 slot = gfxVk.frame;
	const u32 used = s_occlusionUsed[slot];
	if (used)
	{
		static u64 counts[GFXVK_OCCLUSION_QUERIES];
		const VkResult result = vk.GetQueryPoolResults(gfxVk.device, gfxVk.frames[slot].occlusion, 0, used,
			sizeof(counts), counts, sizeof(u64), VK_QUERY_RESULT_64_BIT);
		for (u32 i = 0; i < used; i++)
		{
			GfxVkQueryObject *query = s_occlusionQueries[slot][i];
			if (query && !query->hasResult && result == VK_SUCCESS)
			{
				query->result = counts[i];
				query->hasResult = true;
			}
			s_occlusionQueries[slot][i] = nullptr;
		}
	}
	s_occlusionUsed[slot] = 0;
	s_occlusionGeneration[slot]++;
	vk.CmdResetQueryPool(cmd, gfxVk.frames[slot].occlusion, 0, GFXVK_OCCLUSION_QUERIES);
}

static void Replay(const u8 *data, u32 used)
{
	VkCommandBuffer cmd = s_device.Commands();
	for (u32 at = 0; at < used;)
	{
		const OpHeader *header = (const OpHeader *)(data + at);
		const void *payload = header + 1;
		at += header->size;
		switch (header->kind)
		{
		case OP_TARGETS:
		{
			const TargetsOp *op = (const TargetsOp *)payload;
			GfxVkTarget color[GFXVK_MAX_COLOR_TARGETS];
			for (u32 i = 0; i < op->count; i++)
				color[i] = Resolved(&op->color[i]);
			// an unbound slot below the last bound one: Vulkan has no hole; it draws into nothing there
			u32 count = op->count;
			for (u32 i = 0; i < count; i++)
				if (!color[i].image)
				{
					for (u32 j = i; j + 1 < count; j++)
						color[j] = color[j + 1];
					count--;
					i--;
				}
			const GfxVkTarget depth = Resolved(&op->depth);
			s_device.SetRenderTargets(count, color, depth.image ? &depth : nullptr);
			break;
		}
		case OP_CLEAR_COLOR:
		{
			const ClearOp *op = (const ClearOp *)payload;
			const GfxVkTarget target = Resolved(&op->target);
			if (target.image)
				s_device.ClearColor(&target, op->rgba);
			break;
		}
		case OP_CLEAR_DEPTH:
		{
			const ClearOp *op = (const ClearOp *)payload;
			const GfxVkTarget target = Resolved(&op->target);
			if (target.image)
				s_device.ClearDepthStencil(&target, op->flags & 1, op->depth, (op->flags & 2) != 0, op->stencil);
			break;
		}
		case OP_VIEWPORT:
		{
			const ViewportOp *op = (const ViewportOp *)payload;
			s_device.SetViewport(op->x, op->y, op->width, op->height, op->minDepth, op->maxDepth);
			break;
		}
		case OP_SCISSOR:
			memcpy(s_scissor, ((const ScissorOp *)payload)->rect, sizeof(s_scissor));
			ApplyScissor();
			break;
		case OP_BLEND:
			s_blend = (const GfxVkBlendState *)((const StateOp *)payload)->state;
			ApplyStates();
			break;
		case OP_DEPTH_STENCIL:
			s_depthStencil = (const GfxVkDepthStencilState *)((const StateOp *)payload)->state;
			s_stencilRef = ((const StateOp *)payload)->stencilRef;
			ApplyStates();
			break;
		case OP_RASTERIZER:
			s_rasterizer = (const GfxVkRasterizerState *)((const StateOp *)payload)->state;
			ApplyStates();
			break;
		case OP_SHADER:
			s_device.SetShader(((const ShaderOp *)payload)->stage, ((const ShaderOp *)payload)->shader);
			break;
		case OP_LAYOUT:
			s_device.SetVertexLayout((const GfxVkVertexLayout *)((const StateOp *)payload)->state);
			break;
		case OP_TOPOLOGY:
			s_device.SetTopology(((const TopologyOp *)payload)->topology);
			break;
		case OP_VERTEX_BUFFER:
		{
			const BufferBindOp *op = (const BufferBindOp *)payload;
			if (op->slot < GFXVK_VERTEX_STREAMS)
				s_device.SetVertexBuffer(op->slot, op->buffer, op->offset, op->stride);
			break;
		}
		case OP_INDEX_BUFFER:
		{
			const BufferBindOp *op = (const BufferBindOp *)payload;
			s_device.SetIndexBuffer(op->buffer ? op->buffer : gfxVk.nullBuffer.buffer, op->offset, op->indexType);
			break;
		}
		case OP_CONSTANTS:
		{
			const BufferBindOp *op = (const BufferBindOp *)payload;
			s_device.SetConstants(op->stage, op->slot, op->buffer, op->offset, op->range);
			break;
		}
		case OP_SAMPLER:
		{
			const SamplerOp *op = (const SamplerOp *)payload;
			s_device.SetSampler(op->stage, op->slot, op->sampler);
			break;
		}
		case OP_TEXTURE:
		{
			const ViewOp *op = (const ViewOp *)payload;
			s_device.SetTexture(op->stage, op->slot, &op->view);
			break;
		}
		case OP_UNORDERED:
		{
			const ViewOp *op = (const ViewOp *)payload;
			if (op->view.image)
				s_device.SetUnorderedTexture(op->stage, op->slot, op->view.image, op->view.imageView);
			else
				s_device.SetUnorderedBuffer(op->stage, op->slot, op->view.buffer, op->view.offset, op->view.range);
			break;
		}
		case OP_DRAW:
		{
			const DrawOp *op = (const DrawOp *)payload;
			s_device.Draw(op->count, op->instances, op->first, op->firstInstance);
			break;
		}
		case OP_DRAW_INDEXED:
		{
			const DrawOp *op = (const DrawOp *)payload;
			s_device.DrawIndexed(op->count, op->instances, op->first, op->baseVertex, op->firstInstance);
			break;
		}
		case OP_DISPATCH:
		{
			const DrawOp *op = (const DrawOp *)payload;
			s_device.Dispatch(op->count, op->instances, op->first);
			break;
		}
		case OP_COPY_BUFFER:
		{
			const CopyBufferOp *op = (const CopyBufferOp *)payload;
			s_device.EndRendering();
			BufferBarrier(cmd);
			VkBufferCopy region = {op->srcOffset, op->dstOffset, op->size};
			vk.CmdCopyBuffer(cmd, op->src, op->dst, 1, &region);
			BufferBarrier(cmd);
			break;
		}
		case OP_UPLOAD_IMAGE:
		{
			const ImageRegionOp *op = (const ImageRegionOp *)payload;
			s_device.EndRendering();
			const VkImageLayout layout = CopyLayout(op->image, true);
			GfxVkImage_Access(cmd, op->image, layout, true);
			vk.CmdCopyBufferToImage(cmd, op->buffer, op->image->image, layout, 1, &op->region);
			s_device.ImagesChanged();
			break;
		}
		case OP_COPY_IMAGE:
		{
			const CopyImageOp *op = (const CopyImageOp *)payload;
			s_device.EndRendering();
			if (op->src == op->dst)
				break;
			GfxVkImage_Access(cmd, op->src, CopyLayout(op->src, false), false);
			GfxVkImage_Access(cmd, op->dst, CopyLayout(op->dst, true), true);
			vk.CmdCopyImage(cmd, op->src->image, op->src->layout, op->dst->image, op->dst->layout, op->regionCount,
				op->regions);
			s_device.ImagesChanged();
			break;
		}
		case OP_IMAGE_TO_BUFFER:
		{
			const ImageRegionOp *op = (const ImageRegionOp *)payload;
			s_device.EndRendering();
			GfxVkImage_Access(cmd, op->image, CopyLayout(op->image, false), false);
			vk.CmdCopyImageToBuffer(cmd, op->image->image, op->image->layout, op->buffer, 1, &op->region);
			s_device.ImagesChanged();
			break;
		}
		case OP_RESOLVE:
		{
			const ImageOp *op = (const ImageOp *)payload;
			s_device.EndRendering();
			GfxVkImage_Access(cmd, op->src, CopyLayout(op->src, false), false);
			GfxVkImage_Access(cmd, op->dst, CopyLayout(op->dst, true), true);
			VkImageResolve region = {};
			region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, op->srcSubresource, 1};
			region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, op->dstSubresource, 1};
			region.extent = op->dst->extent;
			if (op->src->samples > 1)
				vk.CmdResolveImage(cmd, op->src->image, op->src->layout, op->dst->image, op->dst->layout, 1, &region);
			else
			{
				VkImageCopy copy = {region.srcSubresource, {}, region.dstSubresource, {}, region.extent};
				vk.CmdCopyImage(cmd, op->src->image, op->src->layout, op->dst->image, op->dst->layout, 1, &copy);
			}
			s_device.ImagesChanged();
			break;
		}
		case OP_MIPS:
		{
			const ImageOp *op = (const ImageOp *)payload;
			s_device.EndRendering();
			GenerateMips(cmd, op->dst, op->dstSubresource, op->srcSubresource);
			s_device.ImagesChanged();
			break;
		}
		case OP_CLEAR_STATE:
			ResetBindings();
			break;
		case OP_BEGIN_QUERY:
			ReplayBeginQuery(cmd, ((const QueryOp *)payload)->query);
			break;
		case OP_END_QUERY:
			ReplayEndQuery(cmd, ((const QueryOp *)payload)->query);
			break;
		case OP_EXECUTE:
			Replay((const u8 *)payload, header->size - (u32)sizeof(OpHeader));
			break;
		}
	}
}

void GfxVkFrame_Flush(GfxVkCmdList *immediate)
{
	if (!immediate->used)
		return;
	Replay(immediate->data, immediate->used);
	immediate->used = 0;
}

static void BeginFrame()
{
	const VkCommandBuffer cmd = GfxVk_BeginFrame();
	// the slot's fence was waited for: its frame's submissions have finished
	if (s_frameSubmission[gfxVk.frame] > s_completedSubmission)
		s_completedSubmission = s_frameSubmission[gfxVk.frame];
	GfxVkObjects_CollectReleased();
	RecycleOcclusion(cmd);
	s_device.Continue(cmd);
	ApplyStates();
}

void GfxVkFrame_Start()
{
	CreateDefaults();
	s_device.Begin(VK_NULL_HANDLE);
	BeginFrame();
}

// Waits for a submission: the one being recorded is submitted now (the frame goes on in a new command buffer), and
// one already submitted is waited for.
static void WaitFor(GfxVkCmdList *immediate, u64 submission)
{
	if (submission >= s_submission)
	{
		GfxVkFrame_Flush(immediate);
		s_device.EndRendering();
		EndActiveQueries(s_device.Commands());
		const VkCommandBuffer cmd = GfxVk_SubmitMidFrame();
		s_completedSubmission = s_submission++;
		s_device.Continue(cmd);
		ApplyStates();
		return;
	}
	GfxVk_WaitSubmitted();
	s_completedSubmission = s_submission - 1;
}

static GfxVkImage *s_presentImage;

void GfxVkFrame_SetPresentImage(GfxVkImage *image)
{
	s_presentImage = image;
}

// The engine's back buffer onto the swap chain image (a blit: the swap chain's format may differ).
static void BlitToSwapChain(VkCommandBuffer cmd, GfxVkImage *source, GfxVkImage *swapImage)
{
	GfxVkImage_Access(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, false);
	GfxVkImage_Access(cmd, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
	VkImageBlit region = {};
	region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.srcSubresource.layerCount = 1;
	region.srcOffsets[1] = {(int)source->extent.width, (int)source->extent.height, 1};
	region.dstSubresource = region.srcSubresource;
	region.dstOffsets[1] = {(int)swapImage->extent.width, (int)swapImage->extent.height, 1};
	vk.CmdBlitImage(cmd, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swapImage->image,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_LINEAR);
}

bool GfxVkFrame_Present(GfxVkCmdList *immediate)
{
	GfxVkFrame_Flush(immediate);
	s_device.EndRendering();
	EndActiveQueries(s_device.Commands());
	if (s_presentImage && GfxVk_BackBuffer())
		BlitToSwapChain(s_device.Commands(), s_presentImage, GfxVk_BackBuffer());
	s_frameSubmission[gfxVk.frame] = s_submission++;
	const bool ok = GfxVk_EndFrame();
	BeginFrame();
	// a dynamic constant buffer still bound keeps its contents into the new frame: they go to the new frame's ring
	// (last frame's will be overwritten), as its binding is recorded again
	for (u32 stage = 0; stage < GFXVK_STAGES; stage++)
		for (u32 slot = 0; slot < GFXVK_CONSTANT_SLOTS; slot++)
		{
			GfxVkBufferObject *buffer = immediate->bound.constants[stage][slot];
			if (buffer && buffer->desc.usage == GFXVK_USAGE_DYNAMIC && (buffer->desc.bind & GFXVK_BIND_CONSTANT_BUFFER))
				GfxVkCmd_SetConstantBuffer(immediate, (GfxVkStage)stage, slot, buffer);
		}
	return ok;
}
