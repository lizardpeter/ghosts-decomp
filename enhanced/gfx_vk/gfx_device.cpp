// The device the renderer draws with, on Vulkan (gfx_device.h).

#include <string.h>

#include "gfx_device.h"

void GfxDevice::Begin(VkCommandBuffer commands)
{
	memset(this, 0, sizeof(*this));
	cmd = commands;
	topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	pipelineDirty = viewportDirty = scissorDirty = stencilDirty = topologyDirty = true;
	vertexDirty = indexDirty = imagesDirty = true;
	for (u32 i = 0; i < GFXVK_STAGES; i++)
		bindings[i].dirty = true;
}

void GfxDevice::Continue(VkCommandBuffer commands)
{
	cmd = commands;
	rendering = false;
	pipeline = nullptr;
	boundPipeline = VK_NULL_HANDLE;
	boundLayout = VK_NULL_HANDLE;
	pipelineDirty = viewportDirty = scissorDirty = stencilDirty = topologyDirty = true;
	vertexDirty = indexDirty = imagesDirty = true;
	for (u32 i = 0; i < GFXVK_STAGES; i++)
		bindings[i].dirty = true;
}

void GfxDevice::ResetState()
{
	EndRendering();
	const VkCommandBuffer commands = cmd;
	const u32 draws = drawCount, dispatches = dispatchCount, binds = pipelineBinds, sets = descriptorSets,
		passes = renderPasses;
	Begin(commands);
	drawCount = draws;
	dispatchCount = dispatches;
	pipelineBinds = binds;
	descriptorSets = sets;
	renderPasses = passes;
}

void GfxDevice::End()
{
	EndRendering();
	cmd = VK_NULL_HANDLE;
}

// ---- targets -----------------------------------------------------------------------------------------------
static bool SameTarget(const GfxVkTarget *a, const GfxVkTarget *b)
{
	return a->image == b->image && a->view == b->view;
}

static GfxVkTarget WholeImage(GfxVkImage *image)
{
	GfxVkTarget target = {};
	if (image)
	{
		target.image = image;
		target.view = image->view;
		target.layerCount = 1;
		target.aspect = image->aspect;
	}
	return target;
}

void GfxDevice::SetRenderTargets(u32 count, const GfxVkTarget *targets, const GfxVkTarget *depthTarget)
{
	const GfxVkTarget none = {};
	if (!depthTarget)
		depthTarget = &none;
	bool same = count == colorCount && SameTarget(depthTarget, &depth);
	for (u32 i = 0; same && i < count; i++)
		same = SameTarget(&targets[i], &color[i]);
	if (same)
		return;
	EndRendering();
	colorCount = count;
	for (u32 i = 0; i < GFXVK_MAX_COLOR_TARGETS; i++)
		color[i] = i < count ? targets[i] : none;
	depth = *depthTarget;
	pipelineDirty = true;  // the formats are part of the pipeline
	imagesDirty = true;    // a target may be bound as a texture
}

void GfxDevice::SetRenderTargets(u32 count, GfxVkImage *const *images, GfxVkImage *depthImage)
{
	GfxVkTarget targets[GFXVK_MAX_COLOR_TARGETS];
	for (u32 i = 0; i < count; i++)
		targets[i] = WholeImage(images[i]);
	const GfxVkTarget depthTarget = WholeImage(depthImage);
	SetRenderTargets(count, targets, &depthTarget);
}

void GfxDevice::EndRendering()
{
	if (rendering)
	{
		vk.CmdEndRendering(cmd);
		rendering = false;
	}
}

static u32 MipExtent(u32 extent, u32 mip)
{
	const u32 e = extent >> mip;
	return e ? e : 1;
}

bool GfxDevice::BeginRendering()
{
	if (rendering)
		return true;
	VkRenderingAttachmentInfo colorInfo[GFXVK_MAX_COLOR_TARGETS];
	VkExtent2D area = {0xFFFFFFFF, 0xFFFFFFFF};
	u32 layers = 0xFFFFFFFF;
	for (u32 i = 0; i < colorCount; i++)
	{
		GfxVkImage *image = color[i].image;
		memset(&colorInfo[i], 0, sizeof(colorInfo[i]));
		colorInfo[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		if (!image)
			continue;  // an unbound slot below the last bound one: what the shader writes there is dropped
		const VkImageLayout layout = GfxVkImage_AttachmentLayout(image);
		GfxVkImage_Access(cmd, image, layout, true);
		colorInfo[i].imageView = color[i].view;
		colorInfo[i].imageLayout = layout;
		colorInfo[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		colorInfo[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		area.width = area.width < MipExtent(image->extent.width, color[i].mip) ? area.width
			: MipExtent(image->extent.width, color[i].mip);
		area.height = area.height < MipExtent(image->extent.height, color[i].mip) ? area.height
			: MipExtent(image->extent.height, color[i].mip);
		layers = layers < color[i].layerCount ? layers : color[i].layerCount;
	}
	VkRenderingAttachmentInfo depthInfo = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	if (depth.image)
	{
		const VkImageLayout layout = GfxVkImage_AttachmentLayout(depth.image);
		GfxVkImage_Access(cmd, depth.image, layout, true);
		depthInfo.imageView = depth.view;
		depthInfo.imageLayout = layout;
		depthInfo.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		depthInfo.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		area.width = area.width < MipExtent(depth.image->extent.width, depth.mip) ? area.width
			: MipExtent(depth.image->extent.width, depth.mip);
		area.height = area.height < MipExtent(depth.image->extent.height, depth.mip) ? area.height
			: MipExtent(depth.image->extent.height, depth.mip);
		layers = layers < depth.layerCount ? layers : depth.layerCount;
	}
	if (!colorCount && !depth.image)
	{
		GfxVk_SetError("a draw with no render target", 0);
		return false;
	}
	VkRenderingInfo info = {VK_STRUCTURE_TYPE_RENDERING_INFO};
	info.renderArea.extent = area;
	info.layerCount = layers ? layers : 1;
	info.colorAttachmentCount = colorCount;
	info.pColorAttachments = colorInfo;
	info.pDepthAttachment = depth.image && (depth.image->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &depthInfo : nullptr;
	info.pStencilAttachment = depth.image && (depth.image->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &depthInfo
		: nullptr;
	vk.CmdBeginRendering(cmd, &info);
	rendering = true;
	renderPasses++;
	// dynamic state does not survive into a new render pass instance on every driver: set it again
	viewportDirty = scissorDirty = stencilDirty = topologyDirty = true;
	return true;
}

// Direct3D clears a view whether or not it is bound, so these stand apart from the render pass: any pass in
// progress is ended (the next draw resumes it, keeping what was drawn). A view clears its own mip and layers.
// The colour is cleared through the view (a render pass that only loads), not with vkCmdClearColorImage: the image may
// have another format than the view, and Direct3D converts the colour to the view's (linear to sRGB for an sRGB view).
void GfxDevice::ClearColor(const GfxVkTarget *target, const float *rgba)
{
	EndRendering();
	GfxVkImage *image = target->image;
	const VkImageLayout layout = GfxVkImage_AttachmentLayout(image);
	GfxVkImage_Access(cmd, image, layout, true);
	VkRenderingAttachmentInfo attachment = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	attachment.imageView = target->view;
	attachment.imageLayout = layout;
	attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	memcpy(attachment.clearValue.color.float32, rgba, sizeof(attachment.clearValue.color.float32));
	VkRenderingInfo info = {VK_STRUCTURE_TYPE_RENDERING_INFO};
	info.renderArea.extent = {MipExtent(image->extent.width, target->mip), MipExtent(image->extent.height, target->mip)};
	info.layerCount = target->layerCount;
	info.colorAttachmentCount = 1;
	info.pColorAttachments = &attachment;
	vk.CmdBeginRendering(cmd, &info);
	vk.CmdEndRendering(cmd);
	imagesDirty = true;
}

void GfxDevice::ClearDepthStencil(const GfxVkTarget *target, bool clearDepth, float depthValue, bool clearStencil,
	u8 stencil)
{
	GfxVkImage *image = target->image;
	VkImageAspectFlags aspects = 0;
	if (clearDepth)
		aspects |= VK_IMAGE_ASPECT_DEPTH_BIT;
	if (clearStencil)
		aspects |= VK_IMAGE_ASPECT_STENCIL_BIT;
	aspects &= image->aspect;
	if (!aspects)
		return;
	EndRendering();
	const VkImageLayout layout = image->layout == VK_IMAGE_LAYOUT_GENERAL ? VK_IMAGE_LAYOUT_GENERAL
		: VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	GfxVkImage_Access(cmd, image, layout, true);
	VkClearDepthStencilValue value = {depthValue, stencil};
	VkImageSubresourceRange range = {aspects, target->mip, 1, target->firstLayer, target->layerCount};
	vk.CmdClearDepthStencilImage(cmd, image->image, layout, &value, 1, &range);
	imagesDirty = true;
}

void GfxDevice::ClearColor(GfxVkImage *image, const float *rgba)
{
	EndRendering();
	GfxVkImage_Access(cmd, image, image->layout == VK_IMAGE_LAYOUT_GENERAL ? VK_IMAGE_LAYOUT_GENERAL
		: VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
	VkClearColorValue value;
	memcpy(value.float32, rgba, sizeof(value.float32));
	VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0,
		VK_REMAINING_ARRAY_LAYERS};
	vk.CmdClearColorImage(cmd, image->image, image->layout, &value, 1, &range);
	imagesDirty = true;
}

void GfxDevice::ClearDepthStencil(GfxVkImage *image, bool clearDepth, float depthValue, bool clearStencil,
	u8 stencil)
{
	EndRendering();
	VkImageAspectFlags aspects = (clearDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : 0)
		| (clearStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
	aspects &= image->aspect;
	if (!aspects)
		return;
	GfxVkImage_Access(cmd, image, image->layout == VK_IMAGE_LAYOUT_GENERAL ? VK_IMAGE_LAYOUT_GENERAL
		: VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
	VkClearDepthStencilValue value = {depthValue, stencil};
	VkImageSubresourceRange range = {aspects, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
	vk.CmdClearDepthStencilImage(cmd, image->image, image->layout, &value, 1, &range);
	imagesDirty = true;
}

// ---- state -------------------------------------------------------------------------------------------------
// The viewport is given Direct3D's way (y down from the top-left, clip-space y up). Vulkan's clip-space y points
// down, so the viewport is flipped with a negative height: the same pixels, and triangles keep their winding.
void GfxDevice::SetViewport(const int *rect, float minDepth, float maxDepth)
{
	viewport.x = (float)rect[0];
	viewport.y = (float)rect[1] + (float)rect[3];
	viewport.width = (float)rect[2];
	viewport.height = -(float)rect[3];
	viewport.minDepth = minDepth;
	viewport.maxDepth = maxDepth;
	viewportDirty = true;
}

void GfxDevice::SetViewport(float x, float y, float width, float height, float minDepth, float maxDepth)
{
	viewport.x = x;
	viewport.y = y + height;
	viewport.width = width;
	viewport.height = -height;
	viewport.minDepth = minDepth;
	viewport.maxDepth = maxDepth;
	viewportDirty = true;
}

void GfxDevice::SetScissor(const int *rect)
{
	scissor.offset.x = rect[0];
	scissor.offset.y = rect[1];
	scissor.extent.width = (u32)rect[2];
	scissor.extent.height = (u32)rect[3];
	scissorDirty = true;
}

void GfxDevice::SetRenderStates(const GfxVkBlendState *newBlend, const GfxVkDepthStencilState *newDepthStencil,
	const GfxVkRasterizerState *newRasterizer, u8 newStencilRef)
{
	if (blend != newBlend || depthStencil != newDepthStencil || rasterizer != newRasterizer)
	{
		blend = newBlend;
		depthStencil = newDepthStencil;
		rasterizer = newRasterizer;
		pipelineDirty = true;
	}
	if (stencilRef != newStencilRef)
	{
		stencilRef = newStencilRef;
		stencilDirty = true;
	}
}

void GfxDevice::SetShader(GfxVkStage stage, const GfxVkShader *shader)
{
	if (shaders[stage] == shader)
		return;
	shaders[stage] = shader;
	bindings[stage].dirty = true;  // its descriptor set is laid out for the shader
	imagesDirty = true;
	if (stage != GFXVK_CS)
		pipelineDirty = true;
}

void GfxDevice::SetVertexLayout(const GfxVkVertexLayout *layout)
{
	if (vertexLayout != layout)
	{
		vertexLayout = layout;
		pipelineDirty = true;
		vertexDirty = true;
	}
}

static u32 TopologyClass(VkPrimitiveTopology topology)
{
	switch (topology)
	{
	case VK_PRIMITIVE_TOPOLOGY_POINT_LIST:
		return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
	case VK_PRIMITIVE_TOPOLOGY_LINE_LIST:
	case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP:
	case VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY:
	case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY:
		return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
	case VK_PRIMITIVE_TOPOLOGY_PATCH_LIST:
		return VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
	default:
		return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	}
}

void GfxDevice::SetTopology(VkPrimitiveTopology newTopology)
{
	if (topology == newTopology)
		return;
	if (TopologyClass(topology) != TopologyClass(newTopology))
		pipelineDirty = true;
	topology = newTopology;
	topologyDirty = true;
}

void GfxDevice::SetVertexBuffer(u32 stream, VkBuffer buffer, VkDeviceSize offset, u32 stride)
{
	vertexBuffer[stream] = buffer;
	vertexOffset[stream] = offset;
	vertexStride[stream] = stride;
	vertexDirty = true;
}

void GfxDevice::SetIndexBuffer(VkBuffer buffer, VkDeviceSize offset, VkIndexType type)
{
	indexBuffer = buffer;
	indexOffset = offset;
	indexType = type;
	indexDirty = true;
}

// ---- bindings ----------------------------------------------------------------------------------------------
// A slot past its range is refused and reported, not written past the table (what an unchecked index would do).
static bool SlotInRange(const char *what, u32 slot, u32 count)
{
	if (slot < count)
		return true;
	GfxVk_SetError(what, (int)slot);
	return false;
}

void GfxDevice::SetConstants(GfxVkStage stage, u32 slot, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range)
{
	if (!SlotInRange("constant slot out of range", slot, GFXVK_CONSTANT_SLOTS))
		return;
	GfxVkStageBindings *b = &bindings[stage];
	b->constantBuffer[slot] = buffer;
	b->constantOffset[slot] = offset;
	b->constantRange[slot] = range;
	b->dirty = true;
}

bool GfxDevice::UploadConstants(u32 stageMask, u32 slot, const void *data, u32 size)
{
	GfxVkUpload upload;
	if (!GfxVkUpload_Alloc(size, gfxVk.properties.limits.minUniformBufferOffsetAlignment, &upload))
		return false;
	memcpy(upload.data, data, size);
	for (u32 stage = 0; stage < GFXVK_STAGES; stage++)
		if (stageMask & (1u << stage))
			SetConstants((GfxVkStage)stage, slot, upload.buffer, upload.offset, size);
	return true;
}

void GfxDevice::SetSampler(GfxVkStage stage, u32 slot, VkSampler sampler)
{
	if (!SlotInRange("sampler slot out of range", slot, GFXVK_SAMPLER_SLOTS))
		return;
	if (bindings[stage].samplers[slot] == sampler)
		return;
	bindings[stage].samplers[slot] = sampler;
	bindings[stage].dirty = true;
}

static void SetView(GfxVkView *view, GfxVkImage *image, VkImageView imageView, GfxVkBuffer *buffer,
	VkDeviceSize offset, VkDeviceSize range)
{
	memset(view, 0, sizeof(*view));
	view->image = image;
	view->imageView = imageView;
	view->buffer = buffer;
	view->vkBuffer = buffer ? buffer->buffer : VK_NULL_HANDLE;
	view->offset = offset;
	view->range = range;
	view->mipCount = view->layerCount = 0xFFFFFFFF;
}

void GfxDevice::SetTexture(GfxVkStage stage, u32 slot, const GfxVkView *view)
{
	if (!SlotInRange("texture slot out of range", slot, GFXVK_RESOURCE_SLOTS))
		return;
	if (view)
		bindings[stage].resources[slot] = *view;
	else
		memset(&bindings[stage].resources[slot], 0, sizeof(GfxVkView));
	bindings[stage].dirty = true;
	imagesDirty = true;
}

void GfxDevice::SetTexture(GfxVkStage stage, u32 slot, GfxVkImage *image, VkImageView view)
{
	if (!SlotInRange("texture slot out of range", slot, GFXVK_RESOURCE_SLOTS))
		return;
	SetView(&bindings[stage].resources[slot], image, view, nullptr, 0, 0);
	bindings[stage].dirty = true;
	imagesDirty = true;
}

void GfxDevice::SetBuffer(GfxVkStage stage, u32 slot, GfxVkBuffer *buffer, VkDeviceSize offset, VkDeviceSize range)
{
	if (!SlotInRange("buffer slot out of range", slot, GFXVK_RESOURCE_SLOTS))
		return;
	SetView(&bindings[stage].resources[slot], nullptr, VK_NULL_HANDLE, buffer, offset, range);
	bindings[stage].dirty = true;
}

void GfxDevice::SetUnorderedTexture(GfxVkStage stage, u32 slot, GfxVkImage *image, VkImageView view)
{
	if (!SlotInRange("unordered slot out of range", slot, GFXVK_UNORDERED_SLOTS))
		return;
	SetView(&bindings[stage].unordered[slot], image, view, nullptr, 0, 0);
	bindings[stage].dirty = true;
	imagesDirty = true;
}

void GfxDevice::SetUnorderedBuffer(GfxVkStage stage, u32 slot, GfxVkBuffer *buffer, VkDeviceSize offset,
	VkDeviceSize range)
{
	if (!SlotInRange("unordered slot out of range", slot, GFXVK_UNORDERED_SLOTS))
		return;
	SetView(&bindings[stage].unordered[slot], nullptr, VK_NULL_HANDLE, buffer, offset, range);
	bindings[stage].dirty = true;
}

// Whether a view's mips and layers include the target's. Direct3D unbinds a shader view of a subresource that is
// bound as a target; a view of other mips or layers of the same image stays readable.
static bool Overlaps(const GfxVkView *view, const GfxVkTarget *target)
{
	if (view->image != target->image)
		return false;
	if (target->mip < view->firstMip || (view->mipCount != 0xFFFFFFFF && target->mip >= view->firstMip + view->mipCount))
		return false;
	const u32 viewEnd = view->layerCount == 0xFFFFFFFF ? 0xFFFFFFFF : view->firstLayer + view->layerCount;
	return target->firstLayer < viewEnd && view->firstLayer < target->firstLayer + target->layerCount;
}

static bool IsTarget(const GfxVkView *view, const GfxVkTarget *color, u32 colorCount, const GfxVkTarget *depth)
{
	if (!view->image)
		return false;
	if (depth->image && Overlaps(view, depth))
		return true;
	for (u32 i = 0; i < colorCount; i++)
		if (Overlaps(view, &color[i]))
			return true;
	return false;
}

static VkImageLayout ReadLayout(const GfxVkImage *image)
{
	return GfxVkImage_ReadLayout(image);
}

// Puts every image the stages' shaders can reach into the layout they read it in. Vulkan allows no layout change
// inside a render pass, so when one is needed the pass is ended first (the draw resumes it). An image that is also
// a current render target is left alone: its slot reads the null image, as Direct3D unbinds such a view.
bool GfxDevice::PrepareImages(u32 firstStage, u32 stageCount)
{
	const bool graphics = firstStage != GFXVK_CS;
	for (u32 stage = firstStage; stage < firstStage + stageCount; stage++)
	{
		const GfxVkShader *shader = shaders[stage];
		if (!shader)
			continue;
		for (u32 i = 0; i < shader->bindingCount; i++)
		{
			const u32 binding = shader->bindings[i].binding;
			const VkDescriptorType type = shader->bindings[i].type;
			const GfxVkView *view = nullptr;
			VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
			bool write = false;
			if (type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
			{
				view = &bindings[stage].resources[binding - GFXVK_BINDING_RESOURCE];
				if (view->image)
					layout = ReadLayout(view->image);
			}
			else if (type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
			{
				view = &bindings[stage].unordered[binding - GFXVK_BINDING_UNORDERED];
				write = true;
			}
			if (!view || !view->image)
				continue;
			if (graphics && IsTarget(view, color, colorCount, &depth))
				continue;
			GfxVkImage *image = view->image;
			if (image->layout == layout && !image->lastWrote && !(write && image->lastRead))
			{
				image->lastRead |= !write;
				continue;
			}
			EndRendering();
			GfxVkImage_Access(cmd, image, layout, write);
		}
	}
	return true;
}

// What an unbound buffer slot holds
static VkDescriptorBufferInfo NullBuffer()
{
	return {gfxVk.nullDescriptors ? VK_NULL_HANDLE : gfxVk.nullBuffer.buffer, 0, VK_WHOLE_SIZE};
}

bool GfxDevice::BindDescriptors(u32 firstStage, u32 stageCount, VkPipelineBindPoint bindPoint,
	VkPipelineLayout layout)
{
	const bool graphics = firstStage != GFXVK_CS;
	for (u32 stage = firstStage; stage < firstStage + stageCount; stage++)
	{
		const GfxVkShader *shader = shaders[stage];
		GfxVkStageBindings *b = &bindings[stage];
		if (!shader || !b->dirty)
			continue;
		b->dirty = false;
		if (!shader->bindingCount)
			continue;
		VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		alloc.descriptorPool = gfxVk.frames[gfxVk.frame].descriptors;
		alloc.descriptorSetCount = 1;
		alloc.pSetLayouts = &shader->setLayout;
		VkDescriptorSet set;
		VkResult result = vk.AllocateDescriptorSets(gfxVk.device, &alloc, &set);
		if (result != VK_SUCCESS)
		{
			GfxVk_SetError("the frame's descriptor pool is full", result);
			return false;
		}
		VkWriteDescriptorSet writes[GFXVK_BINDINGS];
		VkDescriptorImageInfo images[GFXVK_BINDINGS];
		VkDescriptorBufferInfo buffers[GFXVK_BINDINGS];
		for (u32 i = 0; i < shader->bindingCount; i++)
		{
			const u32 binding = shader->bindings[i].binding;
			const VkDescriptorType type = shader->bindings[i].type;
			VkWriteDescriptorSet *write = &writes[i];
			memset(write, 0, sizeof(*write));
			write->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write->dstSet = set;
			write->dstBinding = binding;
			write->descriptorCount = 1;
			write->descriptorType = type;
			write->pImageInfo = &images[i];
			write->pBufferInfo = &buffers[i];
			memset(&images[i], 0, sizeof(images[i]));
			if (type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)
			{
				buffers[i].buffer = b->constantBuffer[binding];
				buffers[i].offset = b->constantOffset[binding];
				buffers[i].range = b->constantRange[binding];
				if (!buffers[i].buffer)
					buffers[i] = NullBuffer();
			}
			else if (type == VK_DESCRIPTOR_TYPE_SAMPLER)
			{
				images[i].sampler = b->samplers[binding - GFXVK_BINDING_SAMPLER];
				if (!images[i].sampler)
					images[i].sampler = gfxVk.nullSampler;
			}
			else if (type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
			{
				const bool sampled = type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
				const GfxVkView *view = sampled ? &b->resources[binding - GFXVK_BINDING_RESOURCE]
					: &b->unordered[binding - GFXVK_BINDING_UNORDERED];
				const GfxVkImage *image = view->image;
				if (image && graphics && IsTarget(view, color, colorCount, &depth))
					image = nullptr;
				if (image)
				{
					images[i].imageView = view->imageView ? view->imageView : image->view;
					images[i].imageLayout = sampled ? ReadLayout(image) : VK_IMAGE_LAYOUT_GENERAL;
				}
				else
				{
					images[i].imageView = gfxVk.nullDescriptors ? VK_NULL_HANDLE : gfxVk.nullImage.view;
					images[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
				}
			}
			else  // storage buffers: t slots read-only, u slots read-write
			{
				const GfxVkView *view = binding >= GFXVK_BINDING_UNORDERED
					? &b->unordered[binding - GFXVK_BINDING_UNORDERED]
					: &b->resources[binding - GFXVK_BINDING_RESOURCE];
				if (view->vkBuffer)
				{
					buffers[i].buffer = view->vkBuffer;
					buffers[i].offset = view->offset;
					buffers[i].range = view->range ? view->range : VK_WHOLE_SIZE;
				}
				else
					buffers[i] = NullBuffer();
			}
		}
		vk.UpdateDescriptorSets(gfxVk.device, shader->bindingCount, writes, 0, nullptr);
		vk.CmdBindDescriptorSets(cmd, bindPoint, layout, graphics ? stage : 0, 1, &set, 0, nullptr);
		descriptorSets++;
	}
	return true;
}

// The format a target view renders in: the image's, unless the view reinterprets a mutable-format image (kept with
// the view by the object layer in the image's format field otherwise).
static u32 TargetFormat(const GfxVkTarget *target)
{
	return target->format ? target->format : target->image->format;
}

// ---- drawing -----------------------------------------------------------------------------------------------
bool GfxDevice::FlushDraw()
{
	if (!shaders[GFXVK_VS] || !blend || !depthStencil || !rasterizer)
	{
		GfxVk_SetError("a draw without a vertex shader or its state objects", 0);
		return false;
	}
	if (pipelineDirty)
	{
		GfxVkPipelineKey key;
		memset(&key, 0, sizeof(key));
		for (u32 i = 0; i < GFXVK_GRAPHICS_STAGES; i++)
			key.shaders[i] = shaders[i] ? shaders[i]->id : 0;
		key.vertexLayout = vertexLayout ? vertexLayout->id : 0;
		key.blend = blend->id;
		key.depthStencil = depthStencil->id;
		key.rasterizer = rasterizer->id;
		key.topologyClass = TopologyClass(topology);
		key.patchControlPoints = shaders[GFXVK_HS] ? shaders[GFXVK_HS]->patchControlPoints : 0;
		key.colorCount = colorCount;
		for (u32 i = 0; i < colorCount; i++)
			key.colorFormats[i] = color[i].image ? TargetFormat(&color[i]) : VK_FORMAT_UNDEFINED;
		key.depthFormat = depth.image ? depth.image->format : VK_FORMAT_UNDEFINED;
		key.samples = depth.image ? depth.image->samples : VK_SAMPLE_COUNT_1_BIT;
		for (u32 i = 0; i < colorCount; i++)
			if (color[i].image)
				key.samples = color[i].image->samples;
		pipeline = GfxVkPipeline_Get(&key, shaders, vertexLayout, blend, depthStencil, rasterizer);
		if (!pipeline)
			return false;
		pipelineDirty = false;
	}
	if (imagesDirty)
	{
		if (!PrepareImages(0, GFXVK_GRAPHICS_STAGES))
			return false;
		imagesDirty = false;
	}
	if (!BeginRendering())
		return false;
	if (boundPipeline != pipeline->pipeline)
	{
		vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline);
		boundPipeline = pipeline->pipeline;
		pipelineBinds++;
		if (boundLayout != pipeline->layout)
		{
			// sets bound for another layout do not carry over: every stage binds again
			boundLayout = pipeline->layout;
			for (u32 i = 0; i < GFXVK_GRAPHICS_STAGES; i++)
				bindings[i].dirty = true;
		}
	}
	if (viewportDirty)
	{
		vk.CmdSetViewport(cmd, 0, 1, &viewport);
		viewportDirty = false;
	}
	if (scissorDirty)
	{
		vk.CmdSetScissor(cmd, 0, 1, &scissor);
		scissorDirty = false;
	}
	if (stencilDirty)
	{
		vk.CmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, stencilRef);
		stencilDirty = false;
	}
	if (topologyDirty)
	{
		vk.CmdSetPrimitiveTopology(cmd, topology);
		topologyDirty = false;
	}
	if (vertexDirty && vertexLayout && vertexLayout->streamCount)
	{
		VkBuffer streams[GFXVK_VERTEX_STREAMS];
		for (u32 i = 0; i < vertexLayout->streamCount; i++)
			streams[i] = vertexBuffer[i] ? vertexBuffer[i] : gfxVk.nullBuffer.buffer;
		vk.CmdBindVertexBuffers2(cmd, 0, vertexLayout->streamCount, streams, vertexOffset, nullptr, vertexStride);
		vertexDirty = false;
	}
	return BindDescriptors(0, GFXVK_GRAPHICS_STAGES, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->layout);
}

bool GfxDevice::Draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance)
{
	if (!FlushDraw())
		return false;
	vk.CmdDraw(cmd, vertexCount, instanceCount, firstVertex, firstInstance);
	drawCount++;
	return true;
}

bool GfxDevice::DrawIndexed(u32 indexCount, u32 instanceCount, u32 firstIndex, int vertexOffsetValue,
	u32 firstInstance)
{
	if (!FlushDraw())
		return false;
	if (indexDirty)
	{
		vk.CmdBindIndexBuffer(cmd, indexBuffer, indexOffset, indexType);
		indexDirty = false;
	}
	vk.CmdDrawIndexed(cmd, indexCount, instanceCount, firstIndex, vertexOffsetValue, firstInstance);
	drawCount++;
	return true;
}

// Everything before against everything after, for memory: what a dispatch reads may have been written by anything
// earlier (a copy, an upload, a draw), and what it writes is read by anything later (GPU skinning's output as vertex
// buffers).
static void FullMemoryBarrier(VkCommandBuffer cmd)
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

// Compute runs outside the render pass. Direct3D's driver ordered a dispatch against the draws, copies and other
// dispatches around it; here the pass is ended, the images the shader reads or writes are moved to the layouts it
// uses them in, and memory barriers order it against what comes before and after.
bool GfxDevice::Dispatch(u32 x, u32 y, u32 z)
{
	const GfxVkShader *shader = shaders[GFXVK_CS];
	if (!shader)
	{
		GfxVk_SetError("a dispatch without a compute shader", 0);
		return false;
	}
	EndRendering();
	if (!PrepareImages(GFXVK_CS, 1))
		return false;
	imagesDirty = true;  // what it wrote may be read by the next draw in another layout
	vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, shader->computePipeline);
	bindings[GFXVK_CS].dirty = true;
	if (!BindDescriptors(GFXVK_CS, 1, VK_PIPELINE_BIND_POINT_COMPUTE, shader->computeLayout))
		return false;
	FullMemoryBarrier(cmd);
	vk.CmdDispatch(cmd, x, y, z);
	FullMemoryBarrier(cmd);
	dispatchCount++;
	return true;
}

void GfxDevice::CopyImageToBuffer(GfxVkImage *image, GfxVkBuffer *buffer)
{
	EndRendering();
	GfxVkImage_Access(cmd, image, image->layout == VK_IMAGE_LAYOUT_GENERAL ? VK_IMAGE_LAYOUT_GENERAL
		: VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, false);
	VkBufferImageCopy region = {};
	region.imageSubresource.aspectMask = image->aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT
		: VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.layerCount = 1;
	region.imageExtent = image->extent;
	vk.CmdCopyImageToBuffer(cmd, image->image, image->layout, buffer->buffer, 1, &region);
	imagesDirty = true;
}
