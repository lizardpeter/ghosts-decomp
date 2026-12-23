// gfx_vk/vk_objects.h: the renderer's objects that take the places of the engine's Direct3D objects.
//
// The engine keeps the objects its device layer hands it (buffers, textures, views, state objects, shaders, input
// layouts, queries) in its own structures and passes them back down; in the Vulkan build those pointers are these
// objects (vk_renderer.h has the rest of the seam). Each starts with a GfxVkObject header: a type, checked where the
// engine's pointer is turned back, and a reference count with Direct3D's rules (the engine adds and drops
// references itself, and a view holds one on its resource).
//
// An object whose count reaches zero is not destroyed at once: recorded commands (vk_cmdlist.h) may still name it.
// It waits until the frame being recorded has been submitted, and its Vulkan objects then go to the device's retire
// lists, which free them once the GPU has finished that frame.
//
// Descriptions are the engine's (its D3D11_*_DESC fields, in the same units and with the same numbers for usage,
// bind flags, CPU access, misc flags and DXGI formats), so the engine-side functions pass what the faithful code
// would have passed to Direct3D.
#pragma once

#include "gfx_device.h"
#include "vk_format.h"

enum GfxVkObjectType : u32
{
	GFXVK_OBJECT_NONE,
	GFXVK_OBJECT_BUFFER,
	GFXVK_OBJECT_TEXTURE,
	GFXVK_OBJECT_VIEW,
	GFXVK_OBJECT_SAMPLER,
	GFXVK_OBJECT_BLEND,
	GFXVK_OBJECT_DEPTH_STENCIL,
	GFXVK_OBJECT_RASTERIZER,
	GFXVK_OBJECT_SHADER,
	GFXVK_OBJECT_INPUT_LAYOUT,
	GFXVK_OBJECT_QUERY,
	GFXVK_OBJECT_COMMAND_LIST,
	GFXVK_OBJECT_TYPES,
};

// ---- calls through a renderer object as if it were a Direct3D one -------------------------------------------
// Every pointer the renderer hands the engine (the objects below, the contexts, the device and the swap chain)
// begins where a Direct3D object keeps its interface table, with one of these tables. The engine's functions that
// called Direct3D are rewritten not to call through it (enhanced/gfx_vk/), so a call that lands here comes from
// engine code that still talks to Direct3D. Slots 1 and 2 (IUnknown's AddRef and Release) keep an object's
// reference count, which has Direct3D's meaning; every other slot is reported with its caller through
// gfxVkStrayCall and returns E_NOTIMPL. The table also tells what a pointer is: GfxVkObject_AddRef and _Release
// accept the objects (gfxVkObjectTable) and the singletons (gfxVkSingletonTable), and report anything else (a
// Direct3D or DXGI object handed to the renderer) as a stray call.
#define GFXVK_STRAY_SLOTS 128
extern void *const gfxVkObjectTable[GFXVK_STRAY_SLOTS];
extern void *const gfxVkSingletonTable[GFXVK_STRAY_SLOTS];
// Reports a stray call (the Vulkan build sets it to a fatal error naming the slot and the caller's address; by
// default GfxVk_SetError).
extern void (*gfxVkStrayCall)(u32 slot, const void *object, const void *caller);

// The device, swap chain and context pointers the engine keeps (dx.d3d11device, dx.windows[0].swapChain, the
// contexts): not counted. AddRef returns 1; Release calls release if there is one (a worker's deferred context is
// freed by the engine's one Release) and returns 0, else returns 1.
struct GfxVkSingleton
{
	void *const *table;  // gfxVkSingletonTable
	void (*release)(GfxVkSingleton *singleton);
};

struct GfxVkObject
{
	void *const *table;  // gfxVkObjectTable
	GfxVkObjectType type;
	volatile u32 refs;   // the engine's references and the views' holds: the object goes when none is left
	volatile u32 holds;  // of those, the views of this resource: AddRef and Release don't count them in what they answer
	GfxVkObject *nextDead;  // the list of objects waiting for their frame to be submitted
};

// The object behind an engine pointer, or null when the pointer is null or is not an object of that type (a wrong
// type is reported with GfxVk_SetError: it means the engine passed something the renderer didn't make).
GfxVkObject *GfxVkObject_Of(const void *pointer, GfxVkObjectType type);
u32 GfxVkObject_AddRef(void *object);   // an object or a singleton; null is allowed and returns 0
u32 GfxVkObject_Release(void *object);  // an object or a singleton; null is allowed and returns 0
// Destroys every released object whose frame has been submitted: called after each submit.
void GfxVkObjects_CollectReleased();
// Objects alive per type (tests, and the leak report at shutdown).
u32 GfxVkObjects_Live(GfxVkObjectType type);

// ---- the engine's description numbers -------------------------------------------------------------------------
enum
{
	GFXVK_USAGE_DEFAULT = 0,
	GFXVK_USAGE_IMMUTABLE = 1,
	GFXVK_USAGE_DYNAMIC = 2,
	GFXVK_USAGE_STAGING = 3,

	GFXVK_BIND_VERTEX_BUFFER = 0x1,
	GFXVK_BIND_INDEX_BUFFER = 0x2,
	GFXVK_BIND_CONSTANT_BUFFER = 0x4,
	GFXVK_BIND_SHADER_RESOURCE = 0x8,
	GFXVK_BIND_STREAM_OUTPUT = 0x10,
	GFXVK_BIND_RENDER_TARGET = 0x20,
	GFXVK_BIND_DEPTH_STENCIL = 0x40,
	GFXVK_BIND_UNORDERED_ACCESS = 0x80,

	GFXVK_CPU_ACCESS_WRITE = 0x10000,
	GFXVK_CPU_ACCESS_READ = 0x20000,

	GFXVK_MISC_GENERATE_MIPS = 0x1,
	GFXVK_MISC_TEXTURECUBE = 0x4,
	GFXVK_MISC_RAW_VIEWS = 0x20,
	GFXVK_MISC_STRUCTURED = 0x40,
	// the renderer's own, past Direct3D's flags: views may use other formats of the class (the back buffer's sRGB
	// view)
	GFXVK_MISC_MUTABLE_FORMAT = 0x40000000,

	GFXVK_MAP_READ = 1,
	GFXVK_MAP_WRITE = 2,
	GFXVK_MAP_READ_WRITE = 3,
	GFXVK_MAP_WRITE_DISCARD = 4,
	GFXVK_MAP_WRITE_NO_OVERWRITE = 5,
};

// ---- buffers ----------------------------------------------------------------------------------------------------
enum
{
	GFXVK_BUFFER_MAX_COPIES = 64,
};

struct GfxVkBufferDesc
{
	u32 size, usage, bind, cpuAccess, misc, stride;  // D3D11_BUFFER_DESC
};

// Where a buffer's contents are for the GPU at the moment it is bound: recorded commands take this then, so a later
// Map that moves the buffer doesn't move what was already recorded.
struct GfxVkBufferLocation
{
	GfxVkBuffer *buffer;  // null for a constant buffer's ring copy, which has only the VkBuffer
	VkBuffer vkBuffer;
	VkDeviceSize offset;
	VkDeviceSize size;
};

// Default and immutable buffers are device-local and written by recorded copies. Dynamic buffers are written by the
// CPU and renamed on WRITE_DISCARD, as Direct3D renames them:
// - a constant buffer is mapped from the frame's upload ring each time (the engine discards them per draw);
// - any other dynamic buffer has host-visible copies, and a discard moves it to a copy the GPU is no longer reading
//   (one last used at least GFXVK_FRAMES frames ago), adding a copy when none is free; WRITE_NO_OVERWRITE stays on
//   the current copy, whose earlier contents the engine keeps writing after.
// Staging buffers are host-visible and read back by recorded copies.
struct GfxVkBufferObject
{
	GfxVkObject object;
	GfxVkBufferDesc desc;
	GfxVkBuffer buffer;                         // device-local, or the staging buffer
	GfxVkBuffer copies[GFXVK_BUFFER_MAX_COPIES];  // dynamic, not constant
	u64 copyFrame[GFXVK_BUFFER_MAX_COPIES];     // the frame each copy was last taken in, + 1 (0: never)
	u32 copyCount, current;
	GfxVkUpload ring;                           // dynamic constant buffers: the shadow's copy in this frame's ring
	u64 readbackFrame;                          // staging: the submission of the last copy into it, which a Map
	                                            // that reads waits for (0: none)
	u64 ringFrame;                              // + 1
	u8 *shadow;                                 // dynamic constant buffers: the contents, for a map that keeps them
	bool renamed;                               // a Map gave it new memory: its bindings follow at the Unmap
};

// Null with GfxVk_SetError when the description isn't one the renderer makes or the device is out of memory.
GfxVkBufferObject *GfxVkBufferObject_Create(const GfxVkBufferDesc *desc, const void *initialData);
void *GfxVkBufferObject_Map(GfxVkBufferObject *buffer, u32 mapType);
void GfxVkBufferObject_Unmap(GfxVkBufferObject *buffer);
GfxVkBufferLocation GfxVkBufferObject_Location(const GfxVkBufferObject *buffer);
// A constant buffer's location for a binding outside the context that last mapped it this frame: a dynamic one gets
// its last contents (the shadow) in this frame's ring, as Direct3D keeps a buffer's contents until the next discard.
GfxVkBufferLocation GfxVkBufferObject_ConstantLocation(GfxVkBufferObject *buffer);
// Whether it is a dynamic constant buffer (its maps go through a context: GfxVkCmd_MapConstants)
bool GfxVkBufferObject_IsRing(const GfxVkBufferObject *buffer);
// A dynamic constant buffer's new contents, kept as its last (the shadow)
void GfxVkBufferObject_KeepContents(GfxVkBufferObject *buffer, const void *data);

// ---- textures ---------------------------------------------------------------------------------------------------
struct GfxVkTextureDesc
{
	u32 dimension;                     // 1, 2 or 3
	u32 width, height, depth;          // depth: 3D textures; 1 otherwise
	u32 mipLevels;                     // 0: the full chain
	u32 arraySize;                     // 6 x cubes for a cube texture
	u32 format;                        // DXGI_FORMAT
	u32 samples, quality;
	u32 usage, bind, cpuAccess, misc;  // D3D11_TEXTURE*_DESC
};

struct GfxVkSubresourceData
{
	const void *data;
	u32 rowPitch, slicePitch;
};

// A texture's image, and for a staging or dynamic texture a CPU copy of its contents in Direct3D's mapped layout
// (each subresource's rows at its row pitch). A written CPU copy reaches the image through the upload ring when the
// engine copies it (staging) or unmaps it (dynamic); a staging texture read back is copied into it by a recorded copy
// that Map(READ) waits for.
struct GfxVkTextureObject
{
	GfxVkObject object;
	GfxVkTextureDesc desc;
	VkFormat format;                   // the image's
	GfxVkImage image;                  // none for a staging texture
	u8 *cpu;                           // staging and dynamic textures
	u32 subresources;                  // mips x array slices
	u32 *subresourceOffset;            // into cpu: each subresource's first byte
	u32 *subresourceRowPitch;
	u32 *subresourceSlicePitch;
	GfxVkBuffer readback;              // staging textures with CPU read access
	u64 readbackFrame;                 // the submission whose copy into `readback` Map(READ) waits for (0: none)
};

GfxVkTextureObject *GfxVkTextureObject_Create(const GfxVkTextureDesc *desc, const GfxVkSubresourceData *initialData);
u32 GfxVkTextureObject_MipCount(const GfxVkTextureDesc *desc);
// Map of a staging or dynamic texture: the subresource's CPU copy and its pitches.
void *GfxVkTextureObject_Map(GfxVkTextureObject *texture, u32 subresource, u32 mapType, u32 *rowPitch,
	u32 *slicePitch);
void GfxVkTextureObject_Unmap(GfxVkTextureObject *texture, u32 subresource);

// ---- views ------------------------------------------------------------------------------------------------------
enum GfxVkViewKind : u32
{
	GFXVK_VIEW_SHADER_RESOURCE,
	GFXVK_VIEW_RENDER_TARGET,
	GFXVK_VIEW_DEPTH_STENCIL,
	GFXVK_VIEW_UNORDERED_ACCESS,
};

// D3D11_*_VIEW_DESC: the view's format and dimension (D3D11_SRV_DIMENSION etc., which this keeps in the
// shader-resource numbering: 1 buffer, 2 1D, 3 1D array, 4 2D, 5 2D array, 6 2DMS, 7 2DMS array, 8 3D, 9 cube,
// 10 cube array, 11 raw buffer), its mips and slices, or a buffer view's elements.
struct GfxVkViewDesc
{
	u32 format;
	u32 dimension;
	u32 firstMip, mipCount;            // mipCount 0xFFFFFFFF: to the last mip
	u32 firstSlice, sliceCount;
	u32 firstElement, elementCount;    // buffer views, in 4-byte elements for a raw view
	u32 flags;                         // depth-stencil views: 1 read-only depth, 2 read-only stencil
};

enum
{
	GFXVK_VIEW_BUFFER = 1,
	GFXVK_VIEW_1D = 2,
	GFXVK_VIEW_1D_ARRAY = 3,
	GFXVK_VIEW_2D = 4,
	GFXVK_VIEW_2D_ARRAY = 5,
	GFXVK_VIEW_2DMS = 6,
	GFXVK_VIEW_2DMS_ARRAY = 7,
	GFXVK_VIEW_3D = 8,
	GFXVK_VIEW_CUBE = 9,
	GFXVK_VIEW_CUBE_ARRAY = 10,
	GFXVK_VIEW_RAW_BUFFER = 11,
};

struct GfxVkViewObject
{
	GfxVkObject object;
	GfxVkViewKind kind;
	GfxVkViewDesc desc;
	GfxVkTextureObject *texture;       // a reference is held on the resource
	GfxVkBufferObject *buffer;
	GfxVkImage *image;                 // the texture's, or the swap chain image's
	VkImageView view;
	GfxVkTarget target;                // render target and depth-stencil views
	bool backBuffer;                   // the swap chain's: whichever image the frame presents
};

// desc null: the whole resource in its own format, as a null view description asks.
GfxVkViewObject *GfxVkViewObject_CreateForTexture(GfxVkViewKind kind, GfxVkTextureObject *texture,
	const GfxVkViewDesc *desc);
GfxVkViewObject *GfxVkViewObject_CreateForBuffer(GfxVkViewKind kind, GfxVkBufferObject *buffer,
	const GfxVkViewDesc *desc);
// A render target view of a swap chain image (the back buffer), which the swap chain owns.
GfxVkViewObject *GfxVkViewObject_CreateForSwapImage(GfxVkImage *image);

// ---- state objects, shaders and input layouts ----------------------------------------------------------------
struct GfxVkSamplerObject
{
	GfxVkObject object;
	VkSampler sampler;
};

struct GfxVkBlendObject
{
	GfxVkObject object;
	const GfxVkBlendState *state;
};

struct GfxVkDepthStencilObject
{
	GfxVkObject object;
	const GfxVkDepthStencilState *state;
};

struct GfxVkRasterizerObject
{
	GfxVkObject object;
	const GfxVkRasterizerState *state;
};

GfxVkSamplerObject *GfxVkSamplerObject_Create(const VkSamplerCreateInfo *info);
// The state objects are kept for the life of the device whatever the engine releases (GfxVk*State_Create shares
// equal ones), so their objects only wrap them.
GfxVkBlendObject *GfxVkBlendObject_Create(const GfxVkBlendState *description);
GfxVkDepthStencilObject *GfxVkDepthStencilObject_Create(const GfxVkDepthStencilState *description);
GfxVkRasterizerObject *GfxVkRasterizerObject_Create(const GfxVkRasterizerState *description);

struct GfxVkShaderObject
{
	GfxVkObject object;
	GfxVkShader *shader;              // null for a shader the converter refused (drawn as if unbound)
	u32 inputRegisters;               // vertex shaders: the input registers it reads (its locations)
	u8 *inputSignature;               // vertex shaders: the ISGN chunk, for input layouts made against it
	u32 inputSignatureSize;
};

// stage: GFXVK_VS, GFXVK_PS, GFXVK_HS, GFXVK_DS or GFXVK_CS. The converter's refusal is reported with GfxVk_SetError
// and gives an object without a shader, as the engine keeps going after a failed CreateVertexShader.
GfxVkShaderObject *GfxVkShaderObject_Create(GfxVkStage stage, const void *bytecode, u32 size);

// D3D11_INPUT_ELEMENT_DESC, with the semantic name copied.
struct GfxVkInputElement
{
	char semantic[32];
	u32 semanticIndex;
	u32 format;                        // DXGI_FORMAT
	u32 slot;
	u32 offset;                        // 0xFFFFFFFF: right after the previous element
	u32 perInstance;
	u32 stepRate;
};

struct GfxVkInputLayoutObject
{
	GfxVkObject object;
	const GfxVkVertexLayout *layout;
};

// Matches the elements to the vertex shader's input signature by semantic and index (without case), as
// CreateInputLayout does: each element the shader reads goes to its register's location; a shader input no element
// supplies fails (null, with GfxVk_SetError).
GfxVkInputLayoutObject *GfxVkInputLayoutObject_Create(const GfxVkInputElement *elements, u32 count,
	const void *vertexShaderBytecode, u32 bytecodeSize);

// ---- queries ----------------------------------------------------------------------------------------------------
enum
{
	GFXVK_QUERY_EVENT = 0,
	GFXVK_QUERY_OCCLUSION = 1,
	GFXVK_QUERY_TIMESTAMP = 2,
	GFXVK_QUERY_TIMESTAMP_DISJOINT = 3,
	GFXVK_QUERY_OCCLUSION_PREDICATE = 5,
};

// An event query is done once the frame it was ended in has finished on the GPU; an occlusion query counts the
// samples that passed between its begin and end (a slot in the frame's occlusion pool), readable once that frame
// has finished.
struct GfxVkQueryObject
{
	GfxVkObject object;
	u32 kind;
	u64 endFrame;      // the submission its End was recorded in (0: never ended)
	u32 poolSlot;      // occlusion: the frame slot whose pool holds its count,
	u32 index;         // its query there (GFXVK_QUERY_NONE: none, the pool was full),
	u64 generation;    // and that pool's generation then (vk_cmdlist.cpp)
	u64 result;
	bool active;       // begun and not yet ended, in the frame being replayed
	bool hasResult;    // result holds the count of its last End
};

enum
{
	GFXVK_QUERY_NONE = ~0u,
};

GfxVkQueryObject *GfxVkQueryObject_Create(u32 kind);

// ---- finished command lists -------------------------------------------------------------------------------------
struct GfxVkCmdList;

// A worker's finished list (FinishCommandList), until it is executed and released.
struct GfxVkCommandListObject
{
	GfxVkObject object;
	GfxVkCmdList *list;
};

GfxVkCommandListObject *GfxVkCommandListObject_Create();
