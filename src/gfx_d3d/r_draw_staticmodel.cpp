// gfx_d3d/r_draw_staticmodel.cpp (Store build)
//
// Drawing static models (PS4 PDB gfx_d3d/r_draw_staticmodel.cpp). The PC build adds subdivided (tessellated) static
// model draws the servers don't have: sub_14061A050 picks one by the stream's kind, and each draws every listed model
// level by level through the XSurface subdivision helpers, with the model's constant buffer on the vertex, hull and
// domain stages. Their names are unknown.

#include <xmmintrin.h>

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_xsurface.h"

// A run of subdivided static models drawn with the same surface (Store only; the name is this project's). The caller
// builds it on the stack: PS4 PDB GfxStaticModelDrawStream's members without eyeOffset (so 8 bytes earlier from the
// surface header on), then the subdivision level list and index offset after the model list. Members from +0x08 to
// +0x20 are not used here
struct GfxStaticModelSubdivDrawStream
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
static_assert(__builtin_offsetof(GfxStaticModelSubdivDrawStream, reflectionProbeTexture) == 0x20,
              "GfxStaticModelSubdivDrawStream");
static_assert(__builtin_offsetof(GfxStaticModelSubdivDrawStream, smodelList) == 0x50, "GfxStaticModelSubdivDrawStream");
static_assert(__builtin_offsetof(GfxStaticModelSubdivDrawStream, subdivIndexOffset) == 0x60,
              "GfxStaticModelSubdivDrawStream");

extern void *unk_14A34B558;                  // rgp.world (a GfxWorld *)
extern GfxWorldDraw *g_worldDraw;            // gfx_d3d/r_init.cpp
extern GfxWorldDpvsStatic *g_worldDpvs;      // gfx_d3d/r_init.cpp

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
// The static models' constant buffers: g_worldDpvs->constantBuffersLit (+0x100) or constantBuffersAmbient (+0x108)
#define SMODEL_CONSTANT_BUFFERS(offset) (*(ID3D11Buffer *const *const *)((const char *)g_worldDpvs + (offset)))

// What one of the draws binds besides the model's constant buffer
enum SubdivBinds
{
	SUBDIV_BIND_NONE,
	SUBDIV_BIND_REFLECTION,  // the reflection probe on slot 1, cached in the stream
	SUBDIV_BIND_LIT,         // and the primary (slot 2) and secondary (slot 3) lightmaps, cached in the stream
};

// The textures a draw binds for one model, each cached so it is bound only when it changes: the reflection probe on
// slot 1 (customSamplerFlags & 1), and for the lit kind the secondary (slot 3, & 4) and primary (slot 2, & 2)
// lightmaps, whose caches are dropped when the pass samples none
static inline void R_SetStaticModelSubdivTextures(ID3D11DeviceContext *device,
                                                  const GfxStaticModelDrawInst *smodelDrawInst,
                                                  unsigned int customSamplerFlags, SubdivBinds binds,
                                                  GfxTexture **reflectionProbeTexture,
                                                  GfxTexture **lightmapPrimaryTexture,
                                                  GfxTexture **lightmapSecondaryTexture)
{
	GfxTexture *texture;

	if (binds != SUBDIV_BIND_NONE && (customSamplerFlags & 1))
	{
		texture = &g_worldDraw->reflectionProbeTextures[SMODEL_REFLECTION_PROBE_INDEX(smodelDrawInst)];
		if (*reflectionProbeTexture != texture)
		{
			*reflectionProbeTexture = texture;
			ComCall<void>(device, CTX_PSSetShaderResources, 1u, 1u, &texture->shaderView);
		}
	}
	if (binds == SUBDIV_BIND_LIT)
	{
		if (!(customSamplerFlags & 4))
		{
			*lightmapSecondaryTexture = nullptr;
		}
		else
		{
			texture = &g_worldDraw->lightmapSecondaryTextures[SMODEL_LIGHTMAP_INDEX(smodelDrawInst)];
			if (*lightmapSecondaryTexture != texture)
			{
				ComCall<void>(device, CTX_PSSetShaderResources, 3u, 1u, &texture->shaderView);
				*lightmapSecondaryTexture = texture;
			}
		}
		if (!(customSamplerFlags & 2))
		{
			*lightmapPrimaryTexture = nullptr;
		}
		else
		{
			texture = &g_worldDraw->lightmapPrimaryTextures[SMODEL_LIGHTMAP_INDEX(smodelDrawInst)];
			if (*lightmapPrimaryTexture != texture)
			{
				ComCall<void>(device, CTX_PSSetShaderResources, 2u, 1u, &texture->shaderView);
				*lightmapPrimaryTexture = texture;
			}
		}
	}
}

// The shared body: the PC build has one copy for each kind (two of them the same code), and kind 2 inline in
// sub_14061A050
static inline void R_DrawStaticModelSubdivArray(GfxStaticModelSubdivDrawStream *drawStream, GfxCmdBufContext context,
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
		R_SetStaticModelSubdivTextures(device, smodelDrawInst, customSamplerFlags, binds, &reflectionProbeTexture,
		                               &lightmapPrimaryTexture, &lightmapSecondaryTexture);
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
void sub_1406185F0(GfxStaticModelSubdivDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawStaticModelSubdivArray(drawStream, context, 0x100, SUBDIV_BIND_REFLECTION);
}

// Store 140618870 (name unknown): kind 3, the reflection probe and the constant buffers at +0x108
void sub_140618870(GfxStaticModelSubdivDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawStaticModelSubdivArray(drawStream, context, 0x108, SUBDIV_BIND_REFLECTION);
}

// Store 140618AF0 (name unknown): kind 4, the same code as kind 1 (a separate copy in the build)
void sub_140618AF0(GfxStaticModelSubdivDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawStaticModelSubdivArray(drawStream, context, 0x100, SUBDIV_BIND_REFLECTION);
}

// Store 140618D70 (name unknown): kind 5, the reflection probe and both lightmaps, the constant buffers at +0x100
void sub_140618D70(GfxStaticModelSubdivDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawStaticModelSubdivArray(drawStream, context, 0x100, SUBDIV_BIND_LIT);
}

// Store 14061A050 (name unknown): draws a subdivided static model stream by its kind; kind 2 binds no textures and is
// inline here. Other kinds draw nothing
void sub_14061A050(GfxStaticModelSubdivDrawStream *drawStream, GfxCmdBufContext context)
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

// ---- subdivided static models from the subdivision cache (Store only) -----------------------------------------------

void sub_1401B7020(GfxCmdBufPrimState *primState, const XSurface *surf, int lod,
                   const GfxStaticModelDrawInst *smodelDrawInst);  // binds a subdivision level's faces and vertices
void sub_1401B6050(GfxDrawPrimArgs *args, const XSurface *surf, int lod);  // a level's faces as triangles

// The cache form's shared body: each model's last subdivision level drawn from the subdivision cache, with the
// model's constant buffer on the vertex stage only. The PC build has kind 5's copy as sub_140617F40 and the others
// inline in sub_140619AC0
static inline void R_DrawStaticModelSubdivCachedArray(GfxStaticModelSubdivDrawStream *drawStream,
                                                      GfxCmdBufContext context, unsigned int constantBufferTable,
                                                      SubdivBinds binds)
{
	GfxCmdBufPrimState *primState;
	ID3D11DeviceContext *device;
	const GfxStaticModelDrawInst *smodelDrawInsts;
	const GfxStaticModelDrawInst *smodelDrawInst;
	const unsigned short *smodelList;
	const unsigned char *subdivLevels;
	const XSurface *surf;
	GfxTexture *reflectionProbeTexture;
	GfxTexture *lightmapPrimaryTexture;
	GfxTexture *lightmapSecondaryTexture;
	unsigned int customSamplerFlags;
	unsigned int remaining;
	unsigned short smodelIndex;
	ID3D11Buffer *constantBuffer;
	unsigned char maxLod;
	GfxDrawPrimArgs args;

	primState = &context.state->prim;
	customSamplerFlags = drawStream->customSamplerFlags;
	reflectionProbeTexture = drawStream->reflectionProbeTexture;
	lightmapPrimaryTexture = drawStream->lightmapPrimaryTexture;
	lightmapSecondaryTexture = drawStream->lightmapSecondaryTexture;
	device = primState->device;
	surf = drawStream->localSurf;
	subdivLevels = drawStream->smodelSubdivLevels;
	smodelDrawInsts = ((const GfxWorld *)unk_14A34B558)->dpvs.smodelDrawInsts;
	smodelList = drawStream->smodelList;
	for (remaining = drawStream->smodelCount; remaining; --remaining)
	{
		smodelIndex = *smodelList;
		smodelDrawInst = &smodelDrawInsts[smodelIndex];
		maxLod = (unsigned char)sub_1401B60D0(surf, *subdivLevels + 1);
		sub_1401B7020(primState, surf, maxLod, smodelDrawInst);
		sub_1401B6050(&args, surf, maxLod);
		R_SetStaticModelSubdivTextures(device, smodelDrawInst, customSamplerFlags, binds, &reflectionProbeTexture,
		                               &lightmapPrimaryTexture, &lightmapSecondaryTexture);
		constantBuffer = SMODEL_CONSTANT_BUFFERS(constantBufferTable)[smodelIndex];
		ComCall<void>(primState->device, CTX_VSSetConstantBuffers, 0u, 1u, &constantBuffer);
		primState->perPrimVSPSConstantBuffer = nullptr;
		R_DrawIndexedPrimitive(primState, &args);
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
}

// Store 140617F40 (name unknown): kind 5 from the cache, the reflection probe and both lightmaps
void sub_140617F40(GfxStaticModelSubdivDrawStream *drawStream, GfxCmdBufContext context)
{
	R_DrawStaticModelSubdivCachedArray(drawStream, context, 0x100, SUBDIV_BIND_LIT);
}

// Store 140619AC0 (name unknown): draws a subdivided static model stream from the subdivision cache by its kind, as
// sub_14061A050 does tessellated; kinds 1 to 4 are inline here. Other kinds draw nothing
void sub_140619AC0(GfxStaticModelSubdivDrawStream *drawStream, GfxCmdBufContext context)
{
	switch (drawStream->precompiledIndex)
	{
	case 1:
		R_DrawStaticModelSubdivCachedArray(drawStream, context, 0x100, SUBDIV_BIND_REFLECTION);
		break;
	case 2:
		R_DrawStaticModelSubdivCachedArray(drawStream, context, 0x100, SUBDIV_BIND_NONE);
		break;
	case 3:
		R_DrawStaticModelSubdivCachedArray(drawStream, context, 0x108, SUBDIV_BIND_REFLECTION);
		break;
	case 4:
		R_DrawStaticModelSubdivCachedArray(drawStream, context, 0x100, SUBDIV_BIND_REFLECTION);
		break;
	case 5:
		sub_140617F40(drawStream, context);
		break;
	}
}

// ---- instanced static model arrays ----------------------------------------------------------------------------------

// A run of static models drawn with the same surface (PS4 PDB GfxStaticModelDrawStream, the same layout in the Store
// build)
struct GfxStaticModelDrawStream
{
	void *smodelSurfIter;
	unsigned int precompiledIndex;
	float eyeOffset[3];
	unsigned long long smodelSurfHeader;
	const unsigned char *smodelSurfVisData;
	const GfxTexture *reflectionProbeTexture;
	const GfxTexture *lightmapPrimaryTexture;
	const GfxTexture *lightmapSecondaryTexture;
	unsigned int customSamplerFlags;
	XSurface *localSurf;
	unsigned int smodelCount;
	const unsigned short *smodelList;
	const GfxBackEndData *data;
};
static_assert(__builtin_offsetof(GfxStaticModelDrawStream, reflectionProbeTexture) == 0x28, "GfxStaticModelDrawStream");
static_assert(__builtin_offsetof(GfxStaticModelDrawStream, smodelList) == 0x58, "GfxStaticModelDrawStream");

extern const __m128 g_keepXYZ;  // universal/com_vector4_const.cpp

void R_SetModelLightingCoords(unsigned int handle, float *out);  // gfx_d3d/r_model_lighting.cpp

#define SMODEL_PLACEMENT(inst) ((const float *)(inst))  // origin, axis[3][3], scale
#define SMODEL_LIGHTING_HANDLE(inst) (*(const unsigned short *)((const char *)(inst) + 0x9C))

static const __m128 g_unit = {0.0f, 0.0f, 0.0f, 1.0f};

// The instance's world matrix, as columns: the placement's axes times its scale, its origin as the last row,
// transposed
static inline void R_GetStaticModelWorldMat(const GfxStaticModelDrawInst *smodelDrawInst, __m128 *columns)
{
	const float *placement;
	__m128 scale, axis0, axis1, axis2, origin, t0, t1, t2, t3;

	placement = SMODEL_PLACEMENT(smodelDrawInst);
	scale = _mm_set1_ps(placement[12]);
	axis0 = _mm_mul_ps(_mm_and_ps(_mm_loadu_ps(placement + 3), g_keepXYZ), scale);
	axis1 = _mm_mul_ps(_mm_and_ps(_mm_loadu_ps(placement + 6), g_keepXYZ), scale);
	axis2 = _mm_mul_ps(_mm_and_ps(_mm_loadu_ps(placement + 9), g_keepXYZ), scale);
	origin = _mm_add_ps(_mm_and_ps(_mm_loadu_ps(placement), g_keepXYZ), g_unit);
	t0 = _mm_shuffle_ps(axis0, axis1, _MM_SHUFFLE(1, 0, 1, 0));
	t1 = _mm_shuffle_ps(axis2, origin, _MM_SHUFFLE(1, 0, 1, 0));
	t2 = _mm_shuffle_ps(axis0, axis1, _MM_SHUFFLE(3, 2, 3, 2));
	t3 = _mm_shuffle_ps(axis2, origin, _MM_SHUFFLE(3, 2, 3, 2));
	_mm_storeu_ps((float *)&columns[0], _mm_shuffle_ps(t0, t1, _MM_SHUFFLE(2, 0, 2, 0)));
	_mm_storeu_ps((float *)&columns[1], _mm_shuffle_ps(t0, t1, _MM_SHUFFLE(3, 1, 3, 1)));
	_mm_storeu_ps((float *)&columns[2], _mm_shuffle_ps(t2, t3, _MM_SHUFFLE(2, 0, 2, 0)));
	_mm_storeu_ps((float *)&columns[3], _mm_shuffle_ps(t2, t3, _MM_SHUFFLE(3, 1, 3, 1)));
}

// Draws the stream's models as instances of its surface: each instance's world matrix in
// dx.smodelWorldMatrixConstantBuffer and, for the lit (1) and ambient (3) forms, its lighting coordinates or ground
// lighting in dx.smodelLightingOrAmbientConstantBuffer; the unlit form (2) has only the matrices. The lit form starts
// a new draw wherever the next model has another reflection probe. Nothing bounds the instance count by the constant
// buffers' size (bug B0088)
template <int N>
void R_DrawStaticModelArray_Instanced(GfxStaticModelDrawStream *__restrict drawStream,
                                      GfxCmdBufPrimState *__restrict primState)
{
	ID3D11Buffer *indexBuffer;
	unsigned int triCount;
	ID3D11DeviceContext *device;
	const GfxStaticModelDrawInst *smodelDrawInsts;
	const GfxStaticModelDrawInst *smodelDrawInst;
	unsigned int smodelCount;
	const unsigned short *smodelList;
	const GfxTexture *reflectionProbeTexture;
	const GfxTexture *texture;
	unsigned int useReflectionProbe;
	D3D11_MAPPED_SUBRESOURCE worldMatrices;
	D3D11_MAPPED_SUBRESOURCE lighting;
	unsigned int instanceCount;
	float *ambient;

	indexBuffer = drawStream->localSurf->indexBuffer;
	triCount = drawStream->localSurf->triCount;
	if (primState->indexBuffer != indexBuffer)
	{
		primState->indexBuffer = indexBuffer;
		ComCall<void>(primState->device, CTX_IASetIndexBuffer, indexBuffer, DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
	device = primState->device;
	smodelDrawInsts = ((const GfxWorld *)unk_14A34B558)->dpvs.smodelDrawInsts;
	smodelCount = drawStream->smodelCount;
	smodelList = drawStream->smodelList;
	reflectionProbeTexture = drawStream->reflectionProbeTexture;
	useReflectionProbe = drawStream->customSamplerFlags & 1;
	for (;;)
	{
		if (N == 1 && useReflectionProbe)
		{
			texture = &g_worldDraw->reflectionProbeTextures[SMODEL_REFLECTION_PROBE_INDEX(&smodelDrawInsts[*smodelList])];
			if (reflectionProbeTexture != texture)
			{
				reflectionProbeTexture = texture;
				ComCall<void>(device, CTX_PSSetShaderResources, 1u, 1u, &texture->shaderView);
			}
		}
		ComCall<HRESULT>(device, CTX_Map, (ID3D11Resource *)dx.smodelWorldMatrixConstantBuffer, 0u,
		                 D3D11_MAP_WRITE_DISCARD, 0u, &worldMatrices);
		if (N != 2)
			ComCall<HRESULT>(device, CTX_Map, (ID3D11Resource *)dx.smodelLightingOrAmbientConstantBuffer, 0u,
			                 D3D11_MAP_WRITE_DISCARD, 0u, &lighting);
		for (instanceCount = 0; instanceCount < smodelCount; ++instanceCount)
		{
			smodelDrawInst = &smodelDrawInsts[smodelList[instanceCount]];
			if (N == 1 && useReflectionProbe
			    && reflectionProbeTexture
			           != &g_worldDraw->reflectionProbeTextures[SMODEL_REFLECTION_PROBE_INDEX(smodelDrawInst)])
				break;
			R_GetStaticModelWorldMat(smodelDrawInst, (__m128 *)worldMatrices.pData + 4 * instanceCount);
			if (N == 1)
				R_SetModelLightingCoords(SMODEL_LIGHTING_HANDLE(smodelDrawInst),
				                         (float *)((__m128 *)lighting.pData + instanceCount));
			if (N == 3)
			{
				ambient = (float *)((__m128 *)lighting.pData + instanceCount);
				ambient[0] = smodelDrawInst->groundLighting[0];
				ambient[1] = smodelDrawInst->groundLighting[1];
				ambient[2] = smodelDrawInst->groundLighting[2];
				ambient[3] = smodelDrawInst->groundLighting[3];
			}
		}
		ComCall<void>(device, CTX_Unmap, (ID3D11Resource *)dx.smodelWorldMatrixConstantBuffer, 0u);
		if (N != 2)
			ComCall<void>(device, CTX_Unmap, (ID3D11Resource *)dx.smodelLightingOrAmbientConstantBuffer, 0u);
		ComCall<void>(device, CTX_DrawIndexedInstanced, 3 * triCount, instanceCount, 0u, 0, 0u);
		if (instanceCount == smodelCount)
			break;
		smodelCount -= instanceCount;
		smodelList += instanceCount;
	}
	if (N == 1)
		drawStream->reflectionProbeTexture = reflectionProbeTexture;
}

// Store 1406175F0 (PS4 R_DrawStaticModelArray_Instanced<1>, r_draw_staticmodel.cpp:4037), 1406178B0 (<2>) and
// 140617D10 (<3>)
template void R_DrawStaticModelArray_Instanced<1>(GfxStaticModelDrawStream *__restrict, GfxCmdBufPrimState *__restrict);
template void R_DrawStaticModelArray_Instanced<2>(GfxStaticModelDrawStream *__restrict, GfxCmdBufPrimState *__restrict);
template void R_DrawStaticModelArray_Instanced<3>(GfxStaticModelDrawStream *__restrict, GfxCmdBufPrimState *__restrict);

// ---- static model arrays without a depth prepass --------------------------------------------------------------------

void R_SetStreamSource(GfxCmdBufPrimState *primState, ID3D11Buffer *vb, unsigned int vertexOffset,
                       unsigned int vertexStride, unsigned int vertexCount);  // gfx_d3d/r_draw_bsp.cpp
int XSurfaceGetVert0Size(const XSurface *surf);

struct GfxSModelArrayCallback_NoPrepass
{
	static void Callback(GfxStaticModelDrawStream *__restrict drawStream, GfxCmdBufPrimState *__restrict primState);
};

#define SMODEL_FLAGS(inst) (*(const unsigned short *)((const char *)(inst) + 0xA0))
#define STATIC_MODEL_FLAG_REACTIVE_MOTION 0x400
// The back end data's reactive motion constant buffers (rmBuf->cbs) and each static model's index into them
#define BACKEND_RM_CONSTANT_BUFFERS(data) \
	((ID3D11Buffer *const *)(*(const char *const *)((const char *)(data) + 0x150C80) + 0xD9000))
#define BACKEND_SMODEL_RM_CB_INDICES(data) ((const unsigned short *)((const char *)(data) + 0x51DB00))

// The textures a draw without a prepass binds for one model, each cached so it is bound only when it changes and
// dropped when the pass samples none: the reflection probe on slot 1 (customSamplerFlags & 1) and, with lightmaps, the
// secondary (slot 3, & 4) and primary (slot 2, & 2) lightmaps
static inline void R_SetStaticModelTextures(ID3D11DeviceContext *device, const GfxStaticModelDrawInst *smodelDrawInst,
                                            unsigned int customSamplerFlags, bool lightmaps,
                                            const GfxTexture **reflectionProbeTexture,
                                            const GfxTexture **lightmapPrimaryTexture,
                                            const GfxTexture **lightmapSecondaryTexture)
{
	const GfxTexture *texture;

	if (!(customSamplerFlags & 1))
	{
		*reflectionProbeTexture = nullptr;
	}
	else
	{
		texture = &g_worldDraw->reflectionProbeTextures[SMODEL_REFLECTION_PROBE_INDEX(smodelDrawInst)];
		if (*reflectionProbeTexture != texture)
		{
			ComCall<void>(device, CTX_PSSetShaderResources, 1u, 1u, &texture->shaderView);
			*reflectionProbeTexture = texture;
		}
	}
	if (!lightmaps)
		return;
	if (!(customSamplerFlags & 4))
	{
		*lightmapSecondaryTexture = nullptr;
	}
	else
	{
		texture = &g_worldDraw->lightmapSecondaryTextures[SMODEL_LIGHTMAP_INDEX(smodelDrawInst)];
		if (*lightmapSecondaryTexture != texture)
		{
			ComCall<void>(device, CTX_PSSetShaderResources, 3u, 1u, &texture->shaderView);
			*lightmapSecondaryTexture = texture;
		}
	}
	if (!(customSamplerFlags & 2))
	{
		*lightmapPrimaryTexture = nullptr;
	}
	else
	{
		texture = &g_worldDraw->lightmapPrimaryTextures[SMODEL_LIGHTMAP_INDEX(smodelDrawInst)];
		if (*lightmapPrimaryTexture != texture)
		{
			ComCall<void>(device, CTX_PSSetShaderResources, 2u, 1u, &texture->shaderView);
			*lightmapPrimaryTexture = texture;
		}
	}
}

// Binds the stream's surface indices when they changed and returns the draw of all its triangles
static inline GfxDrawPrimArgs R_SetStaticModelSurfIndices(const GfxStaticModelDrawStream *drawStream,
                                                          GfxCmdBufPrimState *primState)
{
	ID3D11Buffer *indexBuffer;
	GfxDrawPrimArgs args;

	indexBuffer = drawStream->localSurf->indexBuffer;
	args.primCount = drawStream->localSurf->triCount;
	args.baseIndex = 0;
	args.vertIndexBase = 0;
	if (primState->indexBuffer != indexBuffer)
	{
		primState->indexBuffer = indexBuffer;
		ComCall<void>(primState->device, CTX_IASetIndexBuffer, indexBuffer, DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
	return args;
}

// The model's constant buffer on the vertex stage (and its reactive motion buffer on slot 9 for the unlit and
// ambient draws), then the draw
static inline void R_DrawStaticModelNoPrepass(const GfxStaticModelDrawStream *drawStream,
                                              GfxCmdBufPrimState *primState,
                                              const GfxStaticModelDrawInst *smodelDrawInst, unsigned short smodelIndex,
                                              unsigned int constantBufferTable, bool reactiveMotion,
                                              const GfxDrawPrimArgs *args)
{
	ID3D11Buffer *constantBuffer;
	unsigned short rmIndex;

	if (reactiveMotion && (SMODEL_FLAGS(smodelDrawInst) & STATIC_MODEL_FLAG_REACTIVE_MOTION))
	{
		rmIndex = BACKEND_SMODEL_RM_CB_INDICES(drawStream->data)[smodelIndex];
		ComCall<void>(primState->device, CTX_VSSetConstantBuffers, 9u, 1u,
		              &BACKEND_RM_CONSTANT_BUFFERS(drawStream->data)[rmIndex]);
	}
	constantBuffer = SMODEL_CONSTANT_BUFFERS(constantBufferTable)[smodelIndex];
	ComCall<void>(primState->device, CTX_VSSetConstantBuffers, 0u, 1u, &constantBuffer);
	primState->perPrimVSPSConstantBuffer = nullptr;
	R_DrawIndexedPrimitive(primState, args);
}

// The unlit (constantBuffersLit) and ambient (constantBuffersAmbient) draws: the PC build has them inline in
// GfxSModelArrayCallback_NoPrepass::Callback
static inline void R_DrawStaticModelArray_UnlitOrAmbient(GfxStaticModelDrawStream *drawStream,
                                                         GfxCmdBufPrimState *primState,
                                                         unsigned int constantBufferTable)
{
	GfxDrawPrimArgs args;
	const GfxStaticModelDrawInst *smodelDrawInsts;
	const unsigned short *smodelList;
	unsigned int remaining;

	args = R_SetStaticModelSurfIndices(drawStream, primState);
	smodelList = drawStream->smodelList;
	smodelDrawInsts = ((const GfxWorld *)unk_14A34B558)->dpvs.smodelDrawInsts;
	for (remaining = drawStream->smodelCount; remaining; --remaining)
	{
		R_DrawStaticModelNoPrepass(drawStream, primState, &smodelDrawInsts[*smodelList], *smodelList,
		                           constantBufferTable, true, &args);
		++smodelList;
	}
}

// Store inline in 140619690 (PS4 R_DrawStaticModelArray_UnlitNoPrepass, r_draw_staticmodel.cpp:1444)
static inline void R_DrawStaticModelArray_UnlitNoPrepass(GfxStaticModelDrawStream *__restrict drawStream,
                                                         GfxCmdBufPrimState *__restrict primState)
{
	R_DrawStaticModelArray_UnlitOrAmbient(drawStream, primState, 0x100);
}

// Store inline in 140619690 (PS4 R_DrawStaticModelArray_AmbientNoPrepass, r_draw_staticmodel.cpp:2653)
static inline void R_DrawStaticModelArray_AmbientNoPrepass(GfxStaticModelDrawStream *__restrict drawStream,
                                                           GfxCmdBufPrimState *__restrict primState)
{
	R_DrawStaticModelArray_UnlitOrAmbient(drawStream, primState, 0x108);
}

// Store inline in 140619690 (PS4 R_DrawStaticModelArray_LitNoPrepass, r_draw_staticmodel.cpp:2125)
static inline void R_DrawStaticModelArray_LitNoPrepass(GfxStaticModelDrawStream *__restrict drawStream,
                                                       GfxCmdBufPrimState *__restrict primState)
{
	GfxDrawPrimArgs args;
	unsigned int customSamplerFlags;
	ID3D11DeviceContext *device;
	const GfxTexture *reflectionProbeTexture;
	const GfxStaticModelDrawInst *smodelDrawInsts;
	const GfxStaticModelDrawInst *smodelDrawInst;
	const unsigned short *smodelList;
	unsigned int remaining;

	args = R_SetStaticModelSurfIndices(drawStream, primState);
	customSamplerFlags = drawStream->customSamplerFlags;
	device = primState->device;
	reflectionProbeTexture = drawStream->reflectionProbeTexture;
	smodelList = drawStream->smodelList;
	smodelDrawInsts = ((const GfxWorld *)unk_14A34B558)->dpvs.smodelDrawInsts;
	for (remaining = drawStream->smodelCount; remaining; --remaining)
	{
		smodelDrawInst = &smodelDrawInsts[*smodelList];
		R_SetStaticModelTextures(device, smodelDrawInst, customSamplerFlags, false, &reflectionProbeTexture, nullptr,
		                         nullptr);
		R_DrawStaticModelNoPrepass(drawStream, primState, smodelDrawInst, *smodelList, 0x100, true, &args);
		++smodelList;
	}
	drawStream->reflectionProbeTexture = reflectionProbeTexture;
}

// Store 14061A5D0 (PS4 R_DrawStaticModelArray_VertexLitNoPrepass, r_draw_staticmodel.cpp:1876): each model's vertex
// lighting on stream 2 (0x14 bytes a vertex, from the surface's vertexLightingIndex), stream 2 cleared after
void R_DrawStaticModelArray_VertexLitNoPrepass(GfxStaticModelDrawStream *__restrict drawStream,
                                               GfxCmdBufPrimState *__restrict primState)
{
	GfxDrawPrimArgs args;
	unsigned int customSamplerFlags;
	ID3D11DeviceContext *device;
	const GfxTexture *reflectionProbeTexture;
	const GfxStaticModelDrawInst *smodelDrawInsts;
	const GfxStaticModelDrawInst *smodelDrawInst;
	const unsigned short *smodelList;
	unsigned int remaining;
	unsigned int stride;
	unsigned int offset;
	ID3D11Buffer *nullBuffer;

	args = R_SetStaticModelSurfIndices(drawStream, primState);
	customSamplerFlags = drawStream->customSamplerFlags;
	device = primState->device;
	reflectionProbeTexture = drawStream->reflectionProbeTexture;
	smodelList = drawStream->smodelList;
	smodelDrawInsts = ((const GfxWorld *)unk_14A34B558)->dpvs.smodelDrawInsts;
	for (remaining = drawStream->smodelCount; remaining; --remaining)
	{
		smodelDrawInst = &smodelDrawInsts[*smodelList];
		R_SetStaticModelTextures(device, smodelDrawInst, customSamplerFlags, false, &reflectionProbeTexture, nullptr,
		                         nullptr);
		stride = 0x14;
		offset = 0x14 * drawStream->localSurf->vertexLightingIndex;
		ComCall<void>(device, CTX_IASetVertexBuffers, 2u, 1u, &smodelDrawInst->vertexLightingInfo.lightingValuesVb,
		              &stride, &offset);
		R_DrawStaticModelNoPrepass(drawStream, primState, smodelDrawInst, *smodelList, 0x100, false, &args);
		++smodelList;
	}
	// the offset and stride arrays are passed the wrong way round; both are zero here
	primState->streamOffsets[2] = 0;
	primState->streamBuffers[2] = nullptr;
	primState->streamStrides[2] = 0;
	nullBuffer = nullptr;
	ComCall<void>(device, CTX_IASetVertexBuffers, 2u, 1u, &nullBuffer, &primState->streamOffsets[2],
	              &primState->streamStrides[2]);
	drawStream->reflectionProbeTexture = reflectionProbeTexture;
}

// Store 14061A320 (PS4 R_DrawStaticModelArray_ModelLmapNoPrepass, r_draw_staticmodel.cpp:2349): the surface's
// lightmap coordinates on stream 2 (8 bytes a vertex) and each model's lightmaps, stream 2 cleared after
void R_DrawStaticModelArray_ModelLmapNoPrepass(GfxStaticModelDrawStream *__restrict drawStream,
                                               GfxCmdBufPrimState *__restrict primState)
{
	GfxDrawPrimArgs args;
	unsigned int customSamplerFlags;
	ID3D11DeviceContext *device;
	const GfxTexture *reflectionProbeTexture;
	const GfxTexture *lightmapPrimaryTexture;
	const GfxTexture *lightmapSecondaryTexture;
	const GfxStaticModelDrawInst *smodelDrawInsts;
	const GfxStaticModelDrawInst *smodelDrawInst;
	const unsigned short *smodelList;
	unsigned int remaining;
	unsigned int stride;
	unsigned int offset;
	ID3D11Buffer *nullBuffer;

	args = R_SetStaticModelSurfIndices(drawStream, primState);
	customSamplerFlags = drawStream->customSamplerFlags;
	device = primState->device;
	reflectionProbeTexture = drawStream->reflectionProbeTexture;
	lightmapPrimaryTexture = drawStream->lightmapPrimaryTexture;
	lightmapSecondaryTexture = drawStream->lightmapSecondaryTexture;
	stride = 8;
	offset = 0;
	ComCall<void>(device, CTX_IASetVertexBuffers, 2u, 1u, &drawStream->localSurf->vblmap, &stride, &offset);
	smodelList = drawStream->smodelList;
	smodelDrawInsts = ((const GfxWorld *)unk_14A34B558)->dpvs.smodelDrawInsts;
	for (remaining = drawStream->smodelCount; remaining; --remaining)
	{
		smodelDrawInst = &smodelDrawInsts[*smodelList];
		R_SetStaticModelTextures(device, smodelDrawInst, customSamplerFlags, true, &reflectionProbeTexture,
		                         &lightmapPrimaryTexture, &lightmapSecondaryTexture);
		R_DrawStaticModelNoPrepass(drawStream, primState, smodelDrawInst, *smodelList, 0x100, false, &args);
		++smodelList;
	}
	// the offset and stride arrays are passed the wrong way round; both are zero here
	primState->streamOffsets[2] = 0;
	primState->streamBuffers[2] = nullptr;
	primState->streamStrides[2] = 0;
	nullBuffer = nullptr;
	ComCall<void>(device, CTX_IASetVertexBuffers, 2u, 1u, &nullBuffer, &primState->streamOffsets[2],
	              &primState->streamStrides[2]);
	drawStream->reflectionProbeTexture = reflectionProbeTexture;
	drawStream->lightmapPrimaryTexture = lightmapPrimaryTexture;
	drawStream->lightmapSecondaryTexture = lightmapSecondaryTexture;
}

// Store 140619690 (PS4 GfxSModelArrayCallback_NoPrepass::Callback, r_draw_staticmodel.cpp:2858): the stream's
// surface vertices, then its models by precompiledIndex
void GfxSModelArrayCallback_NoPrepass::Callback(GfxStaticModelDrawStream *__restrict drawStream,
                                                GfxCmdBufPrimState *__restrict primState)
{
	XSurface *surf;

	surf = drawStream->localSurf;
	R_SetStreamSource(primState, surf->vb0, 0, XSurfaceGetVert0Size(surf), surf->vertCount);
	switch (drawStream->precompiledIndex)
	{
	case 2:
		R_DrawStaticModelArray_UnlitNoPrepass(drawStream, primState);
		break;
	case 1:
		R_DrawStaticModelArray_LitNoPrepass(drawStream, primState);
		break;
	case 3:
		R_DrawStaticModelArray_AmbientNoPrepass(drawStream, primState);
		break;
	case 4:
		R_DrawStaticModelArray_VertexLitNoPrepass(drawStream, primState);
		break;
	case 5:
		R_DrawStaticModelArray_ModelLmapNoPrepass(drawStream, primState);
		break;
	}
}
