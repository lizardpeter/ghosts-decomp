// enhanced/gfx_d3d/r_shade.cpp: a full dynamic vertex buffer, stale constant tags and missing material textures
// (records/patches.tsv P0093, P0094). Both renderers.

#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_init.h"
#include "gfx_d3d/r_shade_arguments.h"

extern "C" void Com_Memcpy(void *dest, const void *src, const unsigned int count);  // universal/com_shared.cpp

// Store 14065D0B0 (src/gfx_d3d/r_shade.cpp), enhanced (P0093, B0175). Vertices that don't fit in what is left of the
// frame's dynamic vertex buffer start it over, as R_SetIndexData does for indices: WRITE_DISCARD at offset 0 gives the
// draws already made the old contents. The original wrote past the buffer's end. A batch larger than the whole buffer
// isn't written.
int R_SetVertexData(GfxCmdBufState *state, const void *data, int vertexCount, int vertexSize)
{
	GfxVertexBufferState *vb = gfxBuf.dynamicVertexBuffer;
	const int bytes = vertexCount * vertexSize;
	if (bytes > vb->total)
		return 0;
	if (vb->used + bytes > vb->total)
		vb->used = 0;
	const int offset = vb->used;
	void *dst = R_LockVertexBuffer(dx.immediateContext, vb->buffer, offset, bytes,
	                               offset != 0 ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD);
	Com_Memcpy(dst, data, bytes);
	R_UnlockVertexBuffer(dx.immediateContext, vb->buffer);
	vb->used = offset + bytes;
	return offset;
}

// Store 14065C170 (src/gfx_d3d/r_shade.cpp), enhanced (P0094, B0176). A constant of several rows that isn't a matrix
// also takes the tags off its other rows' registers, whose values it overwrites; the original left them, so a constant
// put there before counted as still there.
bool sub_14065C170(GfxCmdBufContext context, const MaterialShaderArgument *arg, unsigned long long *constantState)
{
	const unsigned int index = arg->u.codeConst.index;
	const bool isMatrix = index >= CONST_SRC_FIRST_CODE_MATRIX;
	const unsigned int version = (isMatrix ? (unsigned int)context.source->matrixVersions[(index - CONST_SRC_FIRST_CODE_MATRIX) >> 2]
	                                       : (unsigned int)context.source->constVersions[index]) << 2;
	const unsigned long long tag = R_ConstantTag(arg, version);
	if (*constantState == tag)
		return false;
	R_ForgetMatrixHead(constantState);
	*constantState = tag;
	for (int row = 1; row < arg->u.codeConst.rowCount; ++row)
		constantState[row] = isMatrix ? R_ConstantTag(arg, version | (row & 3)) : CONSTANT_STATE_NONE;
	return true;
}

// The material's texture of this name: from where the last one was found (both are sorted by name), then once from the
// start; null when it has none
static const MaterialTextureDef *FindTexture(const Material *material, const MaterialTextureDef *from, unsigned int nameHash)
{
	const MaterialTextureDef *const table = material->textureTable;
	const MaterialTextureDef *const end = table + material->textureCount;
	for (const MaterialTextureDef *texdef = from; texdef != end; ++texdef)
	{
		if (texdef->nameHash == nameHash)
			return texdef;
	}
	for (const MaterialTextureDef *texdef = table; texdef != from; ++texdef)
	{
		if (texdef->nameHash == nameHash)
			return texdef;
	}
	return nullptr;
}

// Store 14065C920 (src/gfx_d3d/r_shade.cpp), enhanced (P0094, B0177). An argument for a texture the material doesn't
// have is skipped; the original walked on past the material's table until it faulted or met the hash by chance.
bool R_SetPassShaderStableArguments(GfxCmdBufContext context, const MaterialShaderArgument *__restrict firstArg,
                                    unsigned int argCount)
{
	const MaterialShaderArgument *arg = firstArg;
	const Material *material = context.state->material;
	bool changed = false;
	if (R_SetCodeArguments(context, arg, argCount, context.state->stableConstantState, context.state->prim.stableConstantShadow, &changed))
		return changed;

	const MaterialTextureDef *lastTexture = material->textureTable;
	const MaterialTextureDef *lastSampler = material->textureTable;
	for (const MaterialShaderArgument *const end = arg + argCount; arg != end; ++arg)
	{
		switch (arg->type)
		{
		case MTL_ARG_LITERAL_CONST:
			context.state->stableConstantState[arg->dest] = CONSTANT_STATE_NONE;
			memcpy(context.state->prim.stableConstantShadow[arg->dest], arg->u.literalConst, 16);
			changed = true;
			break;
		case MTL_ARG_MATERIAL_TEXTURE:
			if (const MaterialTextureDef *texdef = FindTexture(material, lastTexture, arg->u.nameHash))
				lastTexture = R_SetTextureFromMaterial(context, arg, texdef);
			break;
		case MTL_ARG_MATERIAL_SAMPLER:
			if (const MaterialTextureDef *texdef = FindTexture(material, lastSampler, arg->u.nameHash))
			{
				R_SetShaderSampler(context, arg, texdef->samplerState);
				lastSampler = texdef;
			}
			break;
		}
	}
	return changed;
}
