// gfx_d3d/r_state.h: the back end's command buffer state, Store-build layout.
//
// Names and order are the Xbox One server PDB's (iw6_ds_xb3: GfxCmdBufPrimState 0xF30, GfxCmdBufState 0x23B0,
// GfxCmdBufSourceState 0x29E0). The Store build's GfxCmdBufState has the same size and offsets, except that
// renderTargetSuiteId moved 4 bytes up to make room for msaaTarget (checked against R_SetRenderTarget,
// R_SetRenderTargetSuite and R_HW_SetGammaWriteEnable). Its GfxCmdBufSourceState is bigger (0x2D10): the code
// constants grew from 276 to 291 vectors. Only the source-state fields reconstructed code uses are spelled out,
// each checked against the Store code that reads it.
//
// The state is the renderer's cache of what is bound to one ID3D11DeviceContext (prim.device: the immediate
// context or a worker's deferred context). Every setter compares with it and only calls Direct3D on a change.
#pragma once

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_material.h"
#include "gfx_d3d/r_scene.h"

struct ID3D11InputLayout;
struct GfxMeshData;
struct ID3D11ShaderResourceView;

// R_RENDERTARGET_NONE and R_RENDERTARGET_SUITE_NONE in the Store build (0x181 and 3 in the xb3 server)
#define R_RENDERTARGET_NONE_STORE 0x184

#define DXGI_FORMAT_R16_UINT_VALUE 57  // the index format of every index buffer
#define R_RENDERTARGET_SUITE_NONE_STORE 4

enum GfxDepthRangeType  // xb3 PDB
{
	GFX_DEPTH_RANGE_SCENE = 0x0,
	GFX_DEPTH_RANGE_VIEWMODEL = 0x1,
	GFX_DEPTH_RANGE_FORCE_NEAR = 0x2,
	GFX_DEPTH_RANGE_FORCE_FAR = 0x3,
	GFX_DEPTH_RANGE_FULL = -1,  // what R_InitCmdBufState leaves
};

// xb3 PDB: R_RENDERTARGET_SUITE_LIT, _POST_OPAQUE, then _COUNT = 2 and _NONE = 3. The Store build has one more suite
// (NONE is 4, and GfxCmdBufInput has room for three pairs); its name is unknown.
enum GfxRenderTargetSuiteId
{
	R_RENDERTARGET_SUITE_LIT = 0,
	R_RENDERTARGET_SUITE_POST_OPAQUE = 1,
};

struct GfxViewport
{
	int x;
	int y;
	int width;
	int height;
};

struct GfxDrawPrimArgs
{
	int primCount;
	int baseIndex;
	int vertIndexBase;  // xb3 PDB: vertexCount there; DrawIndexed's BaseVertexLocation here
};

struct GfxCmdBufPrimState  // 0xF30
{
	ID3D11DeviceContext *device;
	ID3D11Buffer *indexBuffer;
	int vertDeclType;  // MaterialVertexDeclType: the index into a pass's routing.decl[]
	unsigned int primType;  // D3D11_PRIMITIVE_TOPOLOGY
	unsigned int streamStrides[3];
	ID3D11Buffer *streamBuffers[3];
	unsigned int streamOffsets[3];
	ID3D11InputLayout *vertexDecl;
	unsigned char padding[8];
	alignas(16) float perPrimConstantShadow[80][4];  // __m128 in the PDB: the structs are 16-byte aligned
	float perObjectConstantShadow[64][4];
	float stableConstantShadow[88][4];
	ID3D11Buffer *perPrimVSPSConstantBuffer;
	ID3D11Buffer *perPrimHSDSConstantBuffer;
	ID3D11Buffer *perObjectVSPSConstantBuffer;
	ID3D11Buffer *perObjectHSDSConstantBuffer;
	ID3D11Buffer *stableVSPSConstantBuffer;
	ID3D11Buffer *stableHSDSConstantBuffer;
	ID3D11Buffer *perMaterialVSConstantBuffer;
	ID3D11Buffer *perMaterialHSConstantBuffer;
	ID3D11Buffer *perMaterialDSConstantBuffer;
	ID3D11Buffer *perMaterialPSConstantBuffer;
};
static_assert(sizeof(GfxCmdBufPrimState) == 0xF30, "GfxCmdBufPrimState");
static_assert(__builtin_offsetof(GfxCmdBufPrimState, streamBuffers) == 0x28, "GfxCmdBufPrimState");
static_assert(__builtin_offsetof(GfxCmdBufPrimState, vertexDecl) == 0x50, "GfxCmdBufPrimState");
static_assert(__builtin_offsetof(GfxCmdBufPrimState, perObjectConstantShadow) == 0x560, "GfxCmdBufPrimState");
static_assert(__builtin_offsetof(GfxCmdBufPrimState, stableConstantShadow) == 0x960, "GfxCmdBufPrimState");
static_assert(__builtin_offsetof(GfxCmdBufPrimState, perPrimVSPSConstantBuffer) == 0xEE0, "GfxCmdBufPrimState");

struct GfxDeviceState  // 0x30
{
	float blendFactor[4];
	unsigned int sampleMask;
	bool srgbWrite;
	bool srgbRenderTarget;
	ID3D11RasterizerState *rasterizerState;
	ID3D11BlendState *blendState;
	ID3D11DepthStencilState *depthStencilState;
};
static_assert(sizeof(GfxDeviceState) == 0x30, "GfxDeviceState");

struct GfxCmdBufState  // 0x23B0
{
	GfxCmdBufPrimState prim;
	unsigned char vertexSamplerState[16];
	unsigned char domainSamplerState[16];
	unsigned char pixelSamplerState[16];
	const GfxTexture *vertexTexture[128];
	const GfxTexture *domainTexture[128];
	const GfxTexture *pixelTexture[128];
	int firstVertexSamplerDirty;
	int lastVertexSamplerDirty;
	int firstDomainSamplerDirty;
	int lastDomainSamplerDirty;
	int firstPixelSamplerDirty;
	int lastPixelSamplerDirty;
	int firstVertexTextureDirty;
	int lastVertexTextureDirty;
	int firstDomainTextureDirty;
	int lastDomainTextureDirty;
	int firstPixelTextureDirty;
	int lastPixelTextureDirty;
	const Material *material;
	MaterialTechniqueType techType;
	const MaterialTechnique *technique;
	const MaterialPass *pass;
	unsigned int passIndex;
	GfxDepthRangeType depthRangeType;
	float depthRangeNear;  // RSSetViewports' MaxDepth
	float depthRangeFar;   // RSSetViewports' MinDepth (the game uses reversed depth)
	unsigned long long perPrimConstantState[80];
	unsigned long long perObjectConstantState[64];
	unsigned long long stableConstantState[88];
	GfxDepthStencilMode depthStencilMode;
	bool forceNoDepthHack;
	unsigned int refStateBits[3];
	const MaterialPixelShader *pixelShader;
	const MaterialVertexShader *vertexShader;
	const MaterialHullShader *hullShader;
	const MaterialDomainShader *domainShader;
	const void *computeShader;
	int shaderMode;
	int scissorX;
	int scissorY;
	int scissorW;
	int scissorH;
	GfxViewport viewport;
	int renderTargetId;              // GfxRenderTargetId; R_RENDERTARGET_NONE_STORE when a suite is bound
	bool msaaTarget;                 // Store: the bound target's multisampled surfaces (imageAndSurfaces[1]) are used
	int renderTargetSuiteId;         // GfxRenderTargetSuiteId; R_RENDERTARGET_SUITE_NONE_STORE when a target is bound
	int renderTargetSuite[2];
	GfxDeviceState deviceState;
};
static_assert(sizeof(GfxCmdBufState) == 0x23B0, "GfxCmdBufState (Store build)");
static_assert(__builtin_offsetof(GfxCmdBufState, vertexTexture) == 0xF60, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, firstVertexSamplerDirty) == 0x1B60, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, material) == 0x1B90, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, pass) == 0x1BA8, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, depthRangeType) == 0x1BB4, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, perPrimConstantState) == 0x1BC0, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, depthStencilMode) == 0x2300, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, refStateBits) == 0x2308, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, pixelShader) == 0x2318, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, scissorX) == 0x2344, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, viewport) == 0x2354, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, renderTargetId) == 0x2364, "GfxCmdBufState");
static_assert(__builtin_offsetof(GfxCmdBufState, renderTargetSuiteId) == 0x236C, "GfxCmdBufState (Store)");
static_assert(__builtin_offsetof(GfxCmdBufState, deviceState) == 0x2378, "GfxCmdBufState");

struct GfxBackEndData;

// GfxCmdBufInput, Store layout (0x14A0; 0x11A0 in the xb3 server)
struct GfxCmdBufInput
{
	float consts[291][4];
	const GfxImage *codeImages[65];              // 0x1230: R_GetTextureFromCode
	unsigned char codeImageSamplerStates[65];    // 0x1438
	bool noLitPrepass;
	bool noLightMapPrepass;
	int renderTargetSuites[3][2];                // per GfxRenderTargetSuiteId: its two targets (R_SetRenderTargetSuite)
	unsigned char unknown1494[4];
	const GfxBackEndData *data;
};
static_assert(sizeof(GfxCmdBufInput) == 0x14A0, "GfxCmdBufInput (Store build)");
static_assert(__builtin_offsetof(GfxCmdBufInput, codeImageSamplerStates) == 0x1438, "GfxCmdBufInput (Store build)");
static_assert(__builtin_offsetof(GfxCmdBufInput, renderTargetSuites) == 0x147C, "GfxCmdBufInput (Store build)");

// GfxCmdBufSourceState, Store layout (0x2D10). Fields named from the xb3 PDB where the Store code reads them the same
// way.
struct GfxCmdBufSourceState
{
	unsigned char matrices[0x1200];               // GfxCodeMatrices
	GfxCmdBufInput input;                         // 0x1200
	unsigned char unknown26A0[0x26E0 - 0x26A0];   // viewParms.viewMatrix
	float projectionMatrix[4][4];                 // 0x26E0 viewParms.projectionMatrix
	float viewProjectionMatrix[4][4];             // 0x2720 viewParms.viewProjectionMatrix
	unsigned char unknown2760[0x27A0 - 0x2760];   // viewParms.inverseViewProjectionMatrix
	float cameraOrigin[3];                        // 0x27A0 viewParms.camera.origin
	unsigned char unknown27AC[0x2900 - 0x27AC];   // the rest of viewParms.camera, eyeOffset, shadowLookupMatrix
	unsigned short constVersions[291];            // 0x2900
	unsigned char unknown2B46[0x2BD6 - 0x2B46];
	unsigned short matrixVersions[29];            // 0x2BD6: per matrix (four forms each) of the code constants from 291 on
	const GfxPlacement *objectPlacement[3];       // 0x2C10 (0x28F0 in the xb3 server)
	unsigned char unknown2C28[8];
	unsigned int renderFlags;                     // 0x2C30 (0x2910 in the xb3 server)
	unsigned char maxSamplerFilter;               // 0x2C34
	unsigned char unknown2C35[3];
	GfxScaledPlacement skinnedPlacement;          // 0x2C38
	const GfxPlacement *objectPlacementPrevFrame;  // 0x2C58
	GfxScaledPlacement skinnedPlacementPrevFrame;  // 0x2C60
	int cameraView;                               // 0x2C80 (the xb3 PDB's order: just before viewMode)
	int viewMode;                                 // 0x2C84 (GfxViewMode)
	int sceneTime;                                // 0x2C88 sceneDef.time
	float sceneFloatTime;                         // 0x2C8C sceneDef.floatTime
	unsigned char unknown2C90[0x2CC0 - 0x2C90];   // the rest of sceneDef
	GfxViewport sceneViewport;                    // 0x2CC0
	GfxDepthStencilMode depthStencilMode;         // 0x2CD0
	bool multiSampled;                            // 0x2CD4 (Store): R_InitCmdBufSourceState's flags bit 1
	float materialTime;                           // 0x2CD8
	unsigned int genericMaterialData;             // 0x2CDC
	int viewportBehavior;                         // 0x2CE0: GfxViewportBehavior
	int renderTargetWidth;                        // 0x2CE4
	int renderTargetHeight;                       // 0x2CE8
	unsigned char unknown2CEC[0x2CFC - 0x2CEC];   // scene lights
	unsigned char flags;                          // 0x2CFC: bit 0 viewportIsDirty, bit 4 noPrepass (xb3 bitfields)
	unsigned char unknown2CFD[3];
	float pixelAspect;                            // 0x2D00
	unsigned char unknown2D04[0x2D10 - 0x2D04];
};
static_assert(sizeof(GfxCmdBufSourceState) == 0x2D10, "GfxCmdBufSourceState (Store build)");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, input.data) == 0x2698, "GfxCmdBufSourceState");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, cameraOrigin) == 0x27A0, "GfxCmdBufSourceState");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, objectPlacement) == 0x2C10, "GfxCmdBufSourceState");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, matrixVersions) == 0x2BD6, "GfxCmdBufSourceState");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, sceneFloatTime) == 0x2C8C, "GfxCmdBufSourceState");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, renderFlags) == 0x2C30, "GfxCmdBufSourceState");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, skinnedPlacementPrevFrame) == 0x2C60, "GfxCmdBufSourceState");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, cameraView) == 0x2C80, "GfxCmdBufSourceState");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, pixelAspect) == 0x2D00, "GfxCmdBufSourceState");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, renderTargetHeight) == 0x2CE8, "GfxCmdBufSourceState");
static_assert(__builtin_offsetof(GfxCmdBufSourceState, input.renderTargetSuites) == 0x267C, "GfxCmdBufSourceState");

#define GFX_SOURCE_VIEWPORT_IS_DIRTY 0x01
#define GFX_SOURCE_USE_TEXTURE_OVERRIDES 0x04
#define GFX_SOURCE_NO_PREPASS 0x10

struct GfxCmdBufContext
{
	GfxCmdBufSourceState *source;
	GfxCmdBufState *state;
};

// The render targets (gfx_d3d/r_rendertarget.cpp; GfxRenderTarget is in gfx_d3d/r_image.h)
extern GfxRenderTarget gfxRenderTargets[];

// ---- gfx_d3d/r_setstate_d3d.cpp ---------------------------------------------------------------------------------
void R_InitializeDefaultDeviceStates(GfxCmdBufState *state);
void R_HW_SetGammaWriteEnable(GfxCmdBufState *state, unsigned int stateBits0);

// ---- gfx_d3d/r_state.cpp (per-frame part) -------------------------------------------------------------------------
void R_SetState(GfxCmdBufContext context, const unsigned int *const stateBits, const GfxStateBits *refStateBits);
void R_SetCompleteState(GfxCmdBufState *state, const unsigned int *const stateBits);
void R_FlushTextureState(GfxCmdBufState *state);
void R_UnbindImage(GfxCmdBufState *state, const GfxImage *image);
void R_ClearAllStreamSources(GfxCmdBufPrimState *primState);
void R_SetPrimType(GfxCmdBufPrimState *primState, unsigned int primType);

void R_ClearAllVertexTextures(GfxCmdBufState *state);
void R_ClearAllDomainTextures(GfxCmdBufState *state);
void R_ClearAllPixelTextures(GfxCmdBufState *state);
void R_ShutdownCmdBufState(GfxCmdBufState *state);
void R_HW_SetScissor(GfxCmdBufState *state, const GfxViewport *scissor);

// ---- gfx_d3d/r_state_utils.cpp -----------------------------------------------------------------------------------
void R_InitCmdBufState(GfxCmdBufState *state);

// ---- gfx_d3d/r_shade.cpp ----------------------------------------------------------------------------------------
void R_SetHullAndDomainShaders(GfxCmdBufState *state, const MaterialHullShader *hullShader,
                               const MaterialDomainShader *domainShader);
bool R_SetStableConstantBuffer(GfxCmdBufState *state, const MaterialPass *pass);

// The back end's tessellation buffer (xb3 PDB materialCommands_t; the server keeps only 16 vertices, the Store build
// has 5450 vertices and 0x100000 indices, checked against RB_EndTessSurface and the 2D primitives)
struct GfxVertex  // 0x20
{
	float xyzw[4];
	unsigned int color;
	float texCoord[2];
	unsigned int normal;
};

struct materialCommands_t
{
	GfxVertex verts[5450];
	unsigned short indices[0x100000];
	int vertDeclType;
	unsigned int vertexSize;
	unsigned int indexCount;
	unsigned int vertexCount;
	unsigned int firstVertex;
	unsigned int lastVertex;
};
static_assert(__builtin_offsetof(materialCommands_t, indexCount) == 0x22A948, "materialCommands_t (Store build)");

extern materialCommands_t tess;  // 14B8A0780

enum GfxPrimStatsTarget  // xb3 PDB
{
	GFX_PRIM_STATS_WORLD = 0x0,
	GFX_PRIM_STATS_SMODELRIGID = 0x1,
	GFX_PRIM_STATS_XMODELRIGID = 0x2,
	GFX_PRIM_STATS_XMODELSKINNED = 0x3,
	GFX_PRIM_STATS_BMODEL = 0x4,
	GFX_PRIM_STATS_COUNT_GEO = 0x5,
	GFX_PRIM_STATS_FX = 0x5,
	GFX_PRIM_STATS_HUD = 0x6,
	GFX_PRIM_STATS_DEBUG = 0x7,
	GFX_PRIM_STATS_CODE = 0x8,
	GFX_PRIM_STATS_COUNT = 0x9,
	GFX_PRIM_STATS_INVALID = 0xA,
};

// ---- gfx_d3d/r_state.h inlines ------------------------------------------------------------------------------------

// xb3 PDB: R_HW_SetRenderTarget (gfx_d3d/r_state.h:2204), inlined everywhere in the Store build. Binds one target's
// colour view (the sRGB one when the state asks for gamma writes and the format has one) and its depth view, unless
// the same pair is bound already. Floating-point formats (R16G16B16A16_FLOAT, R11G11B10_FLOAT, R16_FLOAT) have no sRGB
// view, so gamma writes are ignored for them.
#if defined(IW6_VULKAN)
// the Vulkan build's versions of the context calls these inline functions make (enhanced/gfx_vk/vk_engine.cpp)
void VkSetRenderTargets(ID3D11DeviceContext *context, unsigned int count, ID3D11RenderTargetView *const *views,
	ID3D11DepthStencilView *depth);
void VkSetVertexBuffers(ID3D11DeviceContext *context, unsigned int first, unsigned int count,
	ID3D11Buffer *const *buffers, const unsigned int *strides, const unsigned int *offsets);
#endif

static inline void R_HW_SetRenderTarget(GfxCmdBufState *state, int newTargetId)
{
	if (newTargetId == R_RENDERTARGET_NONE_STORE)
		return;
	ID3D11DeviceContext *device = state->prim.device;
	bool srgb = false;
	if (state->deviceState.srgbWrite)
	{
		unsigned int format = (unsigned int)gfxRenderTargets[newTargetId].format;
		srgb = !(format < 0x37 && ((0x40000004000400ull >> (format & 0x3F)) & 1));
	}
	unsigned int msaa = state->msaaTarget;
	const GfxRenderTargetSurface *surface = &gfxRenderTargets[newTargetId].imageAndSurfaces[msaa].surface;
	bool wasSrgb = state->deviceState.srgbRenderTarget;
	ID3D11DepthStencilView *depthStencil = surface->depthStencil;
	state->deviceState.srgbRenderTarget = srgb;
	ID3D11RenderTargetView *color = srgb ? surface->colorGamma : surface->color;
	int oldTargetId = state->renderTargetId;
	if (oldTargetId != R_RENDERTARGET_NONE_STORE)
	{
		const GfxRenderTargetSurface *old = &gfxRenderTargets[oldTargetId].imageAndSurfaces[msaa].surface;
		if (depthStencil == old->depthStencil && color == (wasSrgb ? old->colorGamma : old->color))
			return;
	}
#if defined(IW6_VULKAN)
	VkSetRenderTargets(device, 1u, &color, depthStencil);  // enhanced/gfx_vk/vk_engine.h
#else
	ComCall<void>(device, CTX_OMSetRenderTargets, 1u, &color, depthStencil);
#endif
}

// The three vertex streams: stream 0 is (buffer0, offset0, stride0), the other two are cleared; the changed ones (and
// any between them) are bound in one IASetVertexBuffers call. The Store build inlines this wherever streams are set
// (R_SetStreamSource and the clears in the xb3 server).
static inline void R_SetStreams(GfxCmdBufPrimState *prim, ID3D11Buffer *buffer0, unsigned int offset0,
                                unsigned int stride0)
{
	unsigned int first = 3;
	unsigned int last = 0;
	for (unsigned int stream = 0; stream < 3; stream++)
	{
		ID3D11Buffer *buffer = stream == 0 ? buffer0 : nullptr;
		unsigned int offset = stream == 0 ? offset0 : 0;
		unsigned int stride = stream == 0 ? stride0 : 0;
		if (prim->streamBuffers[stream] != buffer || prim->streamOffsets[stream] != offset ||
		    prim->streamStrides[stream] != stride)
		{
			prim->streamBuffers[stream] = buffer;
			prim->streamOffsets[stream] = offset;
			prim->streamStrides[stream] = stride;
			last = stream;
			if (first > stream)
				first = stream;
		}
	}
	if (first != 3)
#if defined(IW6_VULKAN)
		VkSetVertexBuffers(prim->device, first, last - first + 1, (ID3D11Buffer *const *)&prim->streamBuffers[first],
		                   (const unsigned int *)&prim->streamStrides[first],
		                   (const unsigned int *)&prim->streamOffsets[first]);
#else
		ComCall<void>(prim->device, CTX_IASetVertexBuffers, first, last - first + 1,
		              (ID3D11Buffer *const *)&prim->streamBuffers[first],
		              (const unsigned int *)&prim->streamStrides[first],
		              (const unsigned int *)&prim->streamOffsets[first]);
#endif
}
