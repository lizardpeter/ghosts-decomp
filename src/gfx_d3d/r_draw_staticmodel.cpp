// gfx_d3d/r_draw_staticmodel.cpp (Store build)
//
// Drawing static models (PS4 PDB gfx_d3d/r_draw_staticmodel.cpp). The PC build adds subdivided (tessellated) static
// model draws the servers don't have: sub_14061A050 picks one by the stream's kind, and each draws every listed model
// level by level through the XSurface subdivision helpers, with the model's constant buffer on the vertex, hull and
// domain stages. Their names are unknown.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_xsurface.h"

// A run of static models drawn with the same surface (PS4 PDB GfxStaticModelDrawStream; the Store build's members
// from +0x08 to +0x20 are not used here, and it keeps the subdivision level list and index offset after the list)
struct GfxStaticModelDrawStream
{
	void *smodelSurfIter;
	unsigned int precompiledIndex;  // the subdivided draw's kind (1 to 5) in sub_14061A050
	char unk_0C[0x20 - 0x0C];
	GfxTexture *reflectionProbeTexture;
	GfxTexture *lightmapPrimaryTexture;
	GfxTexture *lightmapSecondaryTexture;
	unsigned int customSamplerFlags;  // 1: reflection probe, 2: primary lightmap, 4: secondary lightmap
	const XSurface *localSurf;
	unsigned int smodelCount;
	const unsigned short *smodelList;
	const unsigned char *smodelSubdivLevels;  // per listed model (name unknown)
	int subdivIndexOffset;                   // advanced by 4 bytes a primitive drawn (name unknown)
};
static_assert(__builtin_offsetof(GfxStaticModelDrawStream, reflectionProbeTexture) == 0x20, "GfxStaticModelDrawStream");
static_assert(__builtin_offsetof(GfxStaticModelDrawStream, smodelList) == 0x50, "GfxStaticModelDrawStream");
static_assert(__builtin_offsetof(GfxStaticModelDrawStream, subdivIndexOffset) == 0x60, "GfxStaticModelDrawStream");

extern void *unk_14A34B558;                  // rgp.world (a GfxWorld *)
extern GfxWorldDraw *g_worldDraw;            // gfx_d3d/r_init.cpp
extern unsigned long long unk_14A37D5B8[3];  // [1]: the static models' constant buffers (tables at +0x100, +0x108)

void R_SetPrimType(GfxCmdBufPrimState *primState, unsigned int primType);
void R_DrawIndexedPrimitive(GfxCmdBufPrimState *primState, const GfxDrawPrimArgs *args);
unsigned int sub_1401B60D0(const XSurface *surf, int level);  // the last subdivision level to draw
void sub_1401B6FB0(GfxCmdBufPrimState *primState, const XSurface *surf, unsigned int lod);
void sub_1401B5F70(GfxDrawPrimArgs *args, const XSurface *surf, unsigned int lod);  // the level's primitive count
void sub_1401B6EB0(GfxCmdBufPrimState *primState, const XSurface *surf, unsigned int lod,
                   const GfxStaticModelDrawInst *smodelDrawInst);
void sub_1401B6260(GfxCmdBufContext context, const XSurface *surf, unsigned int lod, unsigned char maxLod,
                   int indexOffset);

#define SMODEL_REFLECTION_PROBE_INDEX(inst) (*((const unsigned char *)(inst) + 0xA6))
#define SMODEL_LIGHTMAP_INDEX(inst) (*(const unsigned int *)((const char *)(inst) + 0x98))
#define SMODEL_CONSTANT_BUFFERS(offset) (*(ID3D11Buffer *const *const *)((const char *)unk_14A37D5B8[1] + (offset)))

// What one of the draws binds besides the model's constant buffer
enum SubdivBinds
{
	SUBDIV_BIND_NONE,
	SUBDIV_BIND_REFLECTION,  // the reflection probe on slot 1, cached in the stream
	SUBDIV_BIND_LIT,         // and the primary (slot 2) and secondary (slot 3) lightmaps, cached in the stream
};

// The shared body: the PC build has one copy for each kind (two of them the same code), and kind 2 inline in
// sub_14061A050
static inline void R_DrawStaticModelSubdivArray(GfxStaticModelDrawStream *drawStream, GfxCmdBufContext context,
                                                unsigned int constantBufferTable, SubdivBinds binds)
{
	GfxCmdBufPrimState *primState;
	ID3D11DeviceContext *device;
	const GfxStaticModelDrawInst *smodelDrawInsts;
	const GfxStaticModelDrawInst *smodelDrawInst;
	const unsigned short *smodelList;
	const unsigned char *subdivLevels;
	GfxTexture *reflectionProbeTexture;
	GfxTexture *lightmapPrimaryTexture;
	GfxTexture *lightmapSecondaryTexture;
	GfxTexture *texture;
	unsigned int customSamplerFlags;
	unsigned int remaining;
	unsigned short smodelIndex;
	ID3D11Buffer *constantBuffer;
	unsigned char maxLod;
	unsigned int lod;
	GfxDrawPrimArgs args;
	int primCount;

	primState = &context.state->prim;
	R_SetPrimType(primState, 0x30);
	customSamplerFlags = drawStream->customSamplerFlags;
	reflectionProbeTexture = drawStream->reflectionProbeTexture;
	lightmapPrimaryTexture = drawStream->lightmapPrimaryTexture;
	lightmapSecondaryTexture = drawStream->lightmapSecondaryTexture;
	device = primState->device;
	subdivLevels = drawStream->smodelSubdivLevels;
	smodelDrawInsts = ((const GfxWorld *)unk_14A34B558)->dpvs.smodelDrawInsts;
	smodelList = drawStream->smodelList;
	for (remaining = drawStream->smodelCount; remaining; --remaining)
	{
		smodelIndex = *smodelList;
		smodelDrawInst = &smodelDrawInsts[smodelIndex];
		if (binds != SUBDIV_BIND_NONE && (customSamplerFlags & 1))
		{
			texture = &g_worldDraw->reflectionProbeTextures[SMODEL_REFLECTION_PROBE_INDEX(smodelDrawInst)];
			if (reflectionProbeTexture != texture)
			{
				reflectionProbeTexture = texture;
				ComCall<void>(device, CTX_PSSetShaderResources, 1u, 1u, &texture->shaderView);
			}
		}
		if (binds == SUBDIV_BIND_LIT)
		{
			if (!(customSamplerFlags & 4))
			{
				lightmapSecondaryTexture = nullptr;
			}
			else
			{
				texture = &g_worldDraw->lightmapSecondaryTextures[SMODEL_LIGHTMAP_INDEX(smodelDrawInst)];
				if (lightmapSecondaryTexture != texture)
				{
					ComCall<void>(device, CTX_PSSetShaderResources, 3u, 1u, &texture->shaderView);
					lightmapSecondaryTexture = texture;
				}
			}
			if (!(customSamplerFlags & 2))
			{
				lightmapPrimaryTexture = nullptr;
			}
			else
			{
				texture = &g_worldDraw->lightmapPrimaryTextures[SMODEL_LIGHTMAP_INDEX(smodelDrawInst)];
				if (lightmapPrimaryTexture != texture)
				{
					ComCall<void>(device, CTX_PSSetShaderResources, 2u, 1u, &texture->shaderView);
					lightmapPrimaryTexture = texture;
				}
			}
		}
		constantBuffer = SMODEL_CONSTANT_BUFFERS(constantBufferTable)[smodelIndex];
		ComCall<void>(primState->device, CTX_VSSetConstantBuffers, 0u, 1u, &constantBuffer);
		ComCall<void>(primState->device, CTX_HSSetConstantBuffers, 0u, 1u, &constantBuffer);
		ComCall<void>(primState->device, CTX_DSSetConstantBuffers, 0u, 1u, &constantBuffer);
		primState->perPrimVSPSConstantBuffer = nullptr;
		primState->perPrimHSDSConstantBuffer = nullptr;
		maxLod = (unsigned char)sub_1401B60D0(drawStream->localSurf, *subdivLevels + 1);
		lod = 0;
		do
		{
			sub_1401B6FB0(primState, drawStream->localSurf, lod);
			sub_1401B5F70(&args, drawStream->localSurf, lod);
			primCount = args.primCount;
			if (primCount)
			{
				sub_1401B6EB0(primState, drawStream->localSurf, lod, smodelDrawInst);
				sub_1401B6260(context, drawStream->localSurf, lod, maxLod, drawStream->subdivIndexOffset);
				drawStream->subdivIndexOffset += 4 * primCount;
				R_DrawIndexedPrimitive(primState, &args);
			}
			++lod;
		} while (lod <= maxLod);
		++smodelList;
		++subdivLevels;
	}
	if (binds != SUBDIV_BIND_NONE)
		drawStream->reflectionProbeTexture = reflectionProbeTexture;
	if (binds == SUBDIV_BIND_LIT)
	{
		drawStream->lightmapPrimaryTexture = lightmapPrimaryTexture;
		drawStream->lightmapSecondaryTexture = lightmapSecondaryTexture;
	}
	R_SetPrimType(primState, 4);
}

// Store 1406185F0 (name unknown): kind 1, the reflection probe and the constant buffers at +0x100
void sub_1406185F0(GfxStaticModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawStaticModelSubdivArray(drawStream, context, 0x100, SUBDIV_BIND_REFLECTION);
}

// Store 140618870 (name unknown): kind 3, the reflection probe and the constant buffers at +0x108
void sub_140618870(GfxStaticModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawStaticModelSubdivArray(drawStream, context, 0x108, SUBDIV_BIND_REFLECTION);
}

// Store 140618AF0 (name unknown): kind 4, the same code as kind 1 (a separate copy in the build)
void sub_140618AF0(GfxStaticModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawStaticModelSubdivArray(drawStream, context, 0x100, SUBDIV_BIND_REFLECTION);
}

// Store 140618D70 (name unknown): kind 5, the reflection probe and both lightmaps, the constant buffers at +0x100
void sub_140618D70(GfxStaticModelDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawStaticModelSubdivArray(drawStream, context, 0x100, SUBDIV_BIND_LIT);
}

// Store 14061A050 (name unknown): draws a subdivided static model stream by its kind; kind 2 binds no textures and is
// inline here. Other kinds draw nothing
void sub_14061A050(GfxStaticModelDrawStream *drawStream, GfxCmdBufContext context)
{
	switch (drawStream->precompiledIndex)
	{
	case 1:
		sub_1406185F0(drawStream, context);
		break;
	case 2:
		R_DrawStaticModelSubdivArray(drawStream, context, 0x100, SUBDIV_BIND_NONE);
		break;
	case 3:
		sub_140618870(drawStream, context);
		break;
	case 4:
		sub_140618AF0(drawStream, context);
		break;
	case 5:
		sub_140618D70(drawStream, context);
		break;
	}
}
