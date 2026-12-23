// enhanced/include/enhanced/gfx_vk/dxbc_spirv.h: the game's compiled shaders (Direct3D shader model 5 bytecode, as stored in the
// zones' technique sets: vertex, pixel, hull and domain shaders; and the compute shaders of code_post_gfx_mp) compiled to
// SPIR-V for the Vulkan renderer (docs/vulkan.md).
//
// This is an asset conversion done once per shader when a zone loads it, as the D3D11 renderer hands the same bytes
// to CreateVertexShader / CreatePixelShader / CreateHullShader / CreateDomainShader: no Direct3D call is involved and
// nothing is converted while drawing.
// A shader whose source has been reconstructed is compiled from that source instead and never reaches this.
//
// Freestanding: no allocation except from the caller's arena, no C++ library.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace gfxvk {

// A bump allocator the compiler takes all its memory from. Reset `used` to reuse it for the next shader.
struct Arena
{
	uint8_t *base;
	size_t size;
	size_t used;
};

// Where each kind of shader input is bound. Register n of a kind is at `binding + n` in its set.
struct ShaderBindings
{
	uint32_t constantSet, constantBinding;  // cb0..: uniform blocks of float4
	uint32_t textureSet, textureBinding;    // t0..: sampled images
	uint32_t samplerSet, samplerBinding;    // s0..: samplers
	uint32_t bufferSet, bufferBinding;      // t0..: raw and structured buffers (ByteAddressBuffer, StructuredBuffer):
	                                        // read-only storage buffers of uint
	uint32_t uavSet, uavBinding;            // u0..: raw and structured unordered access views (RWByteAddressBuffer,
	                                        // RWStructuredBuffer): storage buffers of uint
	uint32_t flags;                         // SHADER_FLAG_*
};

enum : uint32_t
{
	// Direct3D flushes float32 denormals to a signed zero on the input and output of every float operation (moves
	// keep them). DenormFlushToZero does that; only where the device has shaderDenormFlushToZeroFloat32, else the
	// device's own handling applies.
	SHADER_FLAG_FLUSH_DENORMS = 1u << 0,
};

enum ShaderStage : uint32_t { SHADER_STAGE_VERTEX, SHADER_STAGE_PIXEL, SHADER_STAGE_HULL, SHADER_STAGE_DOMAIN,
	SHADER_STAGE_COMPUTE };
// Tessellation (hull and domain shaders): D3D11_SB_TESSELLATOR_DOMAIN, _PARTITIONING, _OUTPUT_PRIMITIVE values.
enum ShaderTessDomain : uint8_t { SHADER_DOMAIN_NONE = 0, SHADER_DOMAIN_ISOLINE = 1, SHADER_DOMAIN_TRI = 2, SHADER_DOMAIN_QUAD = 3 };
enum ShaderTessPartitioning : uint8_t { SHADER_PARTITION_NONE = 0, SHADER_PARTITION_INTEGER = 1, SHADER_PARTITION_POW2 = 2,
	SHADER_PARTITION_FRACTIONAL_ODD = 3, SHADER_PARTITION_FRACTIONAL_EVEN = 4 };
enum ShaderTessOutput : uint8_t { SHADER_OUTPUT_NONE = 0, SHADER_OUTPUT_POINT = 1, SHADER_OUTPUT_LINE = 2,
	SHADER_OUTPUT_TRIANGLE_CW = 3, SHADER_OUTPUT_TRIANGLE_CCW = 4 };

// The texture dimensions a shader declares (D3D10_SB_RESOURCE_DIMENSION values).
enum ShaderTextureDim : uint8_t { SHADER_TEX_NONE = 0, SHADER_TEX_2D = 3, SHADER_TEX_2DMS = 4, SHADER_TEX_3D = 5, SHADER_TEX_CUBE = 6,
	SHADER_TEX_2DARRAY = 8 };

// What the shader reads and writes: everything pipeline creation needs to know about it.
struct ShaderInterface
{
	ShaderStage stage;
	uint32_t inputRegisters;        // bit n: v<n> is an input at location n (not the pixel shader's position); hull and
	                                // domain shaders: a control point register
	uint32_t outputRegisters;       // bit n: o<n> is written; a vertex or domain shader's position is not counted; a hull
	                                // shader's output control point registers
	uint32_t patchConstants;        // hull: patch constant registers written (o<n> of the fork / join phases, the
	                                // tessellation factors not counted); domain: read. Location 16 + n, decorated Patch.
	uint8_t inputComponentType[32];  // per input register: 1 unsigned int, 2 signed int, 3 float (D3D component types)
	uint16_t constantBufferVec4s[14];  // per cb register: the float4 count it declares, 0 if unused
	uint8_t textureDim[32];          // per t register: ShaderTextureDim
	uint32_t textures;              // bit n: t<n> is declared
	uint32_t compareTextures;       // bit n: t<n> is sampled with a comparison (its image view must be a depth view)
	uint32_t uintTextures;          // bit n: t<n> returns unsigned integers (a stencil or _UINT view)
	uint32_t samplers;              // bit n: s<n> is declared
	uint32_t compareSamplers;       // bit n: s<n> is a comparison sampler
	uint32_t rawBuffers;            // bit n: t<n> is a raw or structured buffer (bound at bufferBinding + n, not as a
	                                // texture)
	uint32_t uavBuffers;            // compute: bit n: u<n> is a raw or structured buffer (bound at uavBinding + n)
	uint32_t threadGroup[3];        // compute: the thread group's size
	// tessellation: a hull shader's patch sizes and tessellator setup; a domain shader's domain and input patch size
	uint8_t inputControlPoints, outputControlPoints;
	ShaderTessDomain tessDomain;
	ShaderTessPartitioning tessPartitioning;
	ShaderTessOutput tessOutput;
	float maxTessFactor;
	bool readsFragCoord;
	bool writesDepth;               // pixel: oDepth
	bool discards;
};

struct ShaderResult
{
	const uint32_t *words;  // in the arena
	uint32_t wordCount;
	const char *error;      // a static string naming what the shader uses that the compiler doesn't handle
	uint32_t errorToken;    // the instruction's offset in the shader, in tokens
	ShaderInterface info;
};

// Compiles one DXBC container (vs, ps, hs, ds or cs, shader model 4 or 5). False with result.error set when the container is
// malformed or uses something not handled; nothing is ever approximated.
//
// A hull shader becomes one tessellation control shader: every invocation runs the control-point phase (or passes its
// input control point through when there is none) for its own output control point; then, after a barrier, invocation
// 0 runs the fork and join phases, each instance in turn, and writes the patch constants and tessellation factors
// (clamped to the declared maximum). Control-point registers 0-15 are at location n; patch constant registers 0-15 at
// location 16 + n, decorated Patch (never the same location as a control point register: not every validator gives
// Patch variables a location space of their own). Interface registers are float vectors at both ends; instructions
// read them as the type they need.
bool DxbcToSpirv(const void *dxbc, size_t size, const ShaderBindings &bindings, Arena &arena, ShaderResult &result);

}  // namespace gfxvk
