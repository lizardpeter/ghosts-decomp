// gfx_d3d/r_shade_arguments.h: a material pass's shader arguments (Store build): their types, and the inline helpers of
// gfx_d3d/r_shade.cpp's argument functions, which the enhanced build's version (enhanced/gfx_d3d/r_shade.cpp) shares.
#pragma once

#include "gfx_d3d/r_state.h"

extern "C" void *memcpy(void *dst, const void *src, unsigned long long n);

#define CONST_SRC_FIRST_CODE_MATRIX 291
#define CONSTANT_STATE_NONE (~0ULL)

// MaterialShaderArgument::shader
#define MTL_SHADER_VERTEX 0x02
#define MTL_SHADER_DOMAIN 0x08
#define MTL_SHADER_PIXEL 0x10

#define SAMPLER_FILTER_MASK 0x07
#define SAMPLER_MIPMAP_MASK 0x18

const GfxImage *R_GetTextureFromCode(GfxCmdBufSourceState *source, unsigned int codeTexture, unsigned char *samplerState);
void R_TextureFromCodeError(GfxCmdBufSourceState *source, unsigned int codeTexture);
const float *R_GetCodeMatrix(GfxCmdBufSourceState *source, unsigned int sourceIndex, unsigned int firstRow);
void R_SetVertexTexture(GfxCmdBufState *state, unsigned int textureIndex, const GfxImage *image);
void R_SetDomainTexture(GfxCmdBufState *state, unsigned int textureIndex, const GfxImage *image);
void R_SetPixelTexture(GfxCmdBufState *state, unsigned int textureIndex, const GfxImage *image);
void R_SetVertexSampler(GfxCmdBufState *state, unsigned int samplerIndex, unsigned char samplerState);
void R_SetDomainSampler(GfxCmdBufState *state, unsigned int samplerIndex, unsigned char samplerState);
void R_SetPixelSampler(GfxCmdBufState *state, unsigned int samplerIndex, unsigned char samplerState);
bool sub_14065C170(GfxCmdBufContext context, const MaterialShaderArgument *arg, unsigned long long *constantState);
const MaterialTextureDef *R_SetTextureFromMaterial(GfxCmdBufContext context, const MaterialShaderArgument *arg,
                                                   const MaterialTextureDef *texdef);

// A constant register's tag: the argument that filled it, then the version of its value << 2 | its row in a matrix
static inline unsigned long long R_ConstantTag(const MaterialShaderArgument *arg, unsigned int versionAndRow)
{
	return (unsigned long long)versionAndRow << 32 | arg->u.codeSampler;
}

// A register about to change that holds a later row of a matrix: the matrix' first register no longer says that all of
// it is there. Inlined.
static inline void R_ForgetMatrixHead(unsigned long long *constantState)
{
	const unsigned long long tag = *constantState;
	const unsigned int row = (unsigned int)(tag >> 32) & 3;
	if (tag == CONSTANT_STATE_NONE || !row)
		return;
	if (constantState[-(long long)row] == (tag & ~(3ULL << 32)))
		constantState[-(long long)row] = CONSTANT_STATE_NONE;
}

static inline void R_SetShaderTexture(GfxCmdBufState *state, const MaterialShaderArgument *arg, const GfxImage *image)
{
	if (arg->shader & MTL_SHADER_VERTEX)
		R_SetVertexTexture(state, arg->dest, image);
	if (arg->shader & MTL_SHADER_DOMAIN)
		R_SetDomainTexture(state, arg->dest, image);
	if (arg->shader & MTL_SHADER_PIXEL)
		R_SetPixelTexture(state, arg->dest, image);
}

static inline void R_SetShaderSampler(GfxCmdBufContext context, const MaterialShaderArgument *arg, unsigned char samplerState)
{
	if ((samplerState & SAMPLER_FILTER_MASK) > context.source->maxSamplerFilter)
		samplerState = (samplerState & ~SAMPLER_FILTER_MASK) | context.source->maxSamplerFilter;
	if (arg->shader & MTL_SHADER_VERTEX)
		R_SetVertexSampler(context.state, arg->dest, samplerState);
	if (arg->shader & MTL_SHADER_DOMAIN)
		R_SetDomainSampler(context.state, arg->dest, samplerState);
	if (arg->shader & MTL_SHADER_PIXEL)
		R_SetPixelSampler(context.state, arg->dest, samplerState);
}

// The arguments from the code, which the three argument functions begin with (inlined in each): constants, textures,
// samplers. Moves arg past them; true once every argument is done.
static inline bool R_SetCodeArguments(GfxCmdBufContext context, const MaterialShaderArgument *&arg, unsigned int &argCount,
                                      unsigned long long *constantState, float (*constantShadow)[4], bool *changed)
{
	for (; arg->type == MTL_ARG_CODE_CONST; ++arg)
	{
		if (sub_14065C170(context, arg, &constantState[arg->dest]))
		{
			const unsigned int index = arg->u.codeConst.index;
			const float *data = index < CONST_SRC_FIRST_CODE_MATRIX ? context.source->input.consts[index]
			                                                        : R_GetCodeMatrix(context.source, index, arg->u.codeConst.firstRow);
			memcpy(constantShadow[arg->dest], data, 16 * arg->u.codeConst.rowCount);
			*changed = true;
		}
		if (--argCount == 0)
			return true;
	}
	for (; arg->type == MTL_ARG_CODE_TEXTURE; ++arg)
	{
		unsigned char samplerState;
		const GfxImage *image = R_GetTextureFromCode(context.source, arg->u.codeSampler, &samplerState);
		if (!image)
			R_TextureFromCodeError(context.source, arg->u.codeSampler);
		R_SetShaderTexture(context.state, arg, image);
		if (--argCount == 0)
			return true;
	}
	for (; arg->type == MTL_ARG_CODE_SAMPLER; ++arg)
	{
		unsigned char samplerState;
		R_GetTextureFromCode(context.source, arg->u.codeSampler, &samplerState);
		R_SetShaderSampler(context, arg, samplerState);
		if (--argCount == 0)
			return true;
	}
	return false;
}
