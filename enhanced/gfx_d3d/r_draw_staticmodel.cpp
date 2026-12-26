// P0126: Store 1406175F0, 1406178B0 and 140617D10. Batch the mapped writes,
// retaining probe changes as additional draw boundaries for lit instances.
#if !defined(IW6_VULKAN)
#include <xmmintrin.h>

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_smodel_instances.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_xsurface.h"

extern void *unk_14A34B558;
extern GfxWorldDraw *g_worldDraw;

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

void R_SetModelLightingCoords(unsigned int handle, float *out);  // gfx_d3d/r_model_lighting.cpp

// Draws the stream's models as instances of its surface: each instance's world matrix in
// dx.smodelWorldMatrixConstantBuffer and, for the lit (1) and ambient (3) forms, its lighting coordinates or ground
// lighting in dx.smodelLightingOrAmbientConstantBuffer; the unlit form (2) has only the matrices. The lit form starts
// a new draw wherever the next model has another reflection probe. Each map holds at most 128 instances (B0088).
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
			texture = &g_worldDraw->reflectionProbeTextures[smodelDrawInsts[*smodelList].reflectionProbeIndex];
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
		const unsigned int batch = R_StaticInstanceBatch(smodelCount);
		if (N == 1)
		{
			for (instanceCount = 0; instanceCount < batch; ++instanceCount)
			{
				smodelDrawInst = &smodelDrawInsts[smodelList[instanceCount]];
				if (useReflectionProbe && reflectionProbeTexture !=
				    &g_worldDraw->reflectionProbeTextures[smodelDrawInst->reflectionProbeIndex])
					break;
				R_GetStaticModelWorldMat(smodelDrawInst, (__m128 *)worldMatrices.pData + 4 * instanceCount);
				R_SetModelLightingCoords(smodelDrawInst->lightingHandle, (float *)lighting.pData + 4 * instanceCount);
			}
		}
		else
		{
			instanceCount = batch;
			R_FillStaticInstances<N == 3>(smodelDrawInsts, smodelList, batch, (float *)worldMatrices.pData,
			                              N == 3 ? (float *)lighting.pData : nullptr);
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
#endif
