// enhanced/include/enhanced/gfx_vk/dxbc_spirv.h: the game's compiled shaders (Direct3D shader model 4 bytecode, as stored in the zones'
// MaterialVertexShader / MaterialPixelShader assets) compiled to SPIR-V for the Vulkan renderer (docs/vulkan-renderer.md).
//
// This is an asset conversion done once per shader when a zone loads it, as the D3D11 renderer hands the same bytes
// to CreateVertexShader / CreatePixelShader: no Direct3D call is involved and nothing is converted while drawing.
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
};

enum ShaderStage : uint32_t { SHADER_STAGE_VERTEX, SHADER_STAGE_PIXEL };

// The texture dimensions a shader declares (D3D10_SB_RESOURCE_DIMENSION values).
enum ShaderTextureDim : uint8_t { SHADER_TEX_NONE = 0, SHADER_TEX_2D = 3, SHADER_TEX_2DMS = 4, SHADER_TEX_3D = 5, SHADER_TEX_CUBE = 6,
	SHADER_TEX_2DARRAY = 8 };

// What the shader reads and writes: everything pipeline creation needs to know about it.
struct ShaderInterface
{
	ShaderStage stage;
	uint32_t inputRegisters;        // bit n: v<n> is an input at location n (not the pixel shader's position)
	uint32_t outputRegisters;       // bit n: o<n> is written; a vertex shader's position is not counted
	uint8_t inputComponentType[32];  // per input register: 1 unsigned int, 2 signed int, 3 float (D3D component types)
	uint16_t constantBufferVec4s[14];  // per cb register: the float4 count it declares, 0 if unused
	uint8_t textureDim[32];          // per t register: ShaderTextureDim
	uint32_t textures;              // bit n: t<n> is declared
	uint32_t compareTextures;       // bit n: t<n> is sampled with a comparison (its image view must be a depth view)
	uint32_t samplers;              // bit n: s<n> is declared
	uint32_t compareSamplers;       // bit n: s<n> is a comparison sampler
	bool readsFragCoord;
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

// Compiles one DXBC container (vs_4_0 or ps_4_0). False with result.error set when the container is malformed or uses
// something not handled; nothing is ever approximated.
bool DxbcToSpirv(const void *dxbc, size_t size, const ShaderBindings &bindings, Arena &arena, ShaderResult &result);

}  // namespace gfxvk
