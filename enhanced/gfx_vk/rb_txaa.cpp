// enhanced/gfx_vk/rb_txaa.cpp: gfx_d3d/rb_txaa.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/rb_txaa.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_state.h"
#include "qcommon/dvar.h"
#include "universal/com_math.h"

#define TXAA_FLAG_DEBUG 8
#define AA_MODE_5 5  // sub_140623CF0's result for which the resolve is not given flag 1 (name unknown)

typedef int (*GfxTXAAResolve)(void *context, ID3D11DeviceContext *deviceContext, ID3D11RenderTargetView *target,
                              ID3D11ShaderResourceView *source, ID3D11ShaderResourceView *depth,
                              ID3D11ShaderResourceView *motionVectors, unsigned int flags, float width, float height,
                              float depthNear, float depthFar, float limitPixels1, float limitPixels2,
                              const float (*viewProjection)[4], const float (*previousViewProjection)[4]);

extern GfxTXAAResolve unk_140CFC920;  // the TXAA library's resolve
extern unsigned char unk_1430D5C80[];  // the TXAA context
extern float unk_14BACB5A0[4][4];      // the previous frame's view-projection
extern const dvar_t *r_txaaDebug;
extern const dvar_t *r_txaaDepthRange;
extern const dvar_t *r_txaaLimitPixels1;
extern const dvar_t *r_txaaLimitPixels2;
extern const dvar_t *r_multiGPU;
extern ID3D11ShaderResourceView *unk_14A3852E0;  // the scene's multisampled depth
extern GfxCmdBufState gfxCmdBufState;
int sub_140623CF0();               // the anti-aliasing mode (from 14A2E1F38 and the GPU; name unknown)
float sub_140661F50(int index);    // name unknown: 0.984375 for 0, 0 for 3, else 1
bool R_IsReallyNvidiaGPU();
// NVAPI, statically linked (nvapi.h): a resource's handle, and bracketing a copy with it
#define NVAPI_D3D_RR_FLAG_FORCE_KEEP_CONTENT 2
extern "C" {
int NvAPI_D3D_GetObjectHandleForResource(ID3D11Device *device, ID3D11Resource *resource, void **handle);
int NvAPI_D3D_BeginResourceRendering(ID3D11Device *device, void *handle, unsigned int flags);
int NvAPI_D3D_EndResourceRendering(ID3D11Device *device, void *handle, unsigned int flags);
}
void R_ClearAllPixelTextures(GfxCmdBufState *state);  // gfx_d3d/r_state.cpp

// The camera's view matrix and projection as the caller passes them (name unknown)
struct GfxTXAAView
{
	float viewMatrix[4][4];        // 0x00: rotation rows; the translation row is rebuilt from origin
	float projectionMatrix[4][4];  // 0x40
	unsigned char unknown80[0x100 - 0x80];
	float origin[3];               // 0x100
};

#include "vk_engine.h"

// Store 14067B4D0 (name unknown; called from 14067D85D): resolves the multisampled render target `renderTargetId`
// into its resolved surface with TXAA, from the view-projection (the view with its translation row rebuilt from the
// camera origin, times the projection, transposed) and the previous frame's, which it then keeps; the motion vectors
// are target 74's. Then copies the resolved target into target 74 (bracketed by NVAPI's resource rendering, keeping the
// content, when r_multiGPU is set on an NVIDIA card) and unbinds every pixel shader texture
void sub_14067B4D0(void *unused, const GfxTXAAView *view, int renderTargetId)
{
	GfxRenderTarget *renderTarget = &gfxRenderTargets[renderTargetId];
	float viewMatrix[4][4];
	float viewProjection[4][4];
	float transposed[4][4];
	float negOrigin[3];
	float depthNear;
	unsigned int flags;
	void *handle;
	int mode = sub_140623CF0();
	ID3D11ShaderResourceView *depth = unk_14A3852E0;
	bool debug = r_txaaDebug->current.enabled;
	ID3D11RenderTargetView *target = renderTarget->imageAndSurfaces[GFX_MSAA_STATE_OFF].surface.color;
	ID3D11ShaderResourceView *source = renderTarget->imageAndSurfaces[GFX_MSAA_STATE_ON].image->texture.shaderView;
	ID3D11ShaderResourceView *motionVectors =
		gfxRenderTargets[R_RENDERTARGET_STORE_74].imageAndSurfaces[GFX_MSAA_STATE_OFF].image->texture.shaderView;
	float width = (float)renderTarget->width;
	float height = (float)renderTarget->height;

	depthNear = sub_140661F50(0);
	negOrigin[0] = -view->origin[0];
	negOrigin[1] = -view->origin[1];
	negOrigin[2] = -view->origin[2];
	for (int row = 0; row < 4; row++)
		for (int column = 0; column < 4; column++)
			viewMatrix[row][column] = view->viewMatrix[row][column];
	viewMatrix[3][0] = negOrigin[1] * view->viewMatrix[1][0] + negOrigin[0] * view->viewMatrix[0][0] +
	                   negOrigin[2] * view->viewMatrix[2][0];
	viewMatrix[3][1] = negOrigin[1] * view->viewMatrix[1][1] + negOrigin[0] * view->viewMatrix[0][1] +
	                   negOrigin[2] * view->viewMatrix[2][1];
	viewMatrix[3][2] = negOrigin[1] * view->viewMatrix[1][2] + negOrigin[0] * view->viewMatrix[0][2] +
	                   negOrigin[2] * view->viewMatrix[2][2];
	MatrixMultiply44(viewMatrix, view->projectionMatrix, viewProjection);
	MatrixTranspose44(&viewProjection[0][0], &transposed[0][0]);
	flags = mode != AA_MODE_5;
	if (debug)
		flags |= TXAA_FLAG_DEBUG;
	unk_140CFC920(unk_1430D5C80, dx.immediateContext, target, source, depth, motionVectors, flags, width, height,
	              depthNear, depthNear - r_txaaDepthRange->current.value, r_txaaLimitPixels1->current.value,
	              r_txaaLimitPixels2->current.value, transposed, unk_14BACB5A0);
	for (int row = 0; row < 4; row++)
		for (int column = 0; column < 4; column++)
			unk_14BACB5A0[row][column] = transposed[row][column];
	if (R_IsReallyNvidiaGPU() && r_multiGPU->current.enabled &&
	    !NvAPI_D3D_GetObjectHandleForResource(dx.d3d11device,
	                   gfxRenderTargets[R_RENDERTARGET_STORE_74].imageAndSurfaces[0].image->texture.basemap.resource,
	                   &handle))
	{
		NvAPI_D3D_BeginResourceRendering(dx.d3d11device, handle, NVAPI_D3D_RR_FLAG_FORCE_KEEP_CONTENT);
		GfxVkCmd_CopyResource(VkList(dx.immediateContext), VkResource(gfxRenderTargets[R_RENDERTARGET_STORE_74].imageAndSurfaces[0].image->texture.basemap.resource), VkResource(gfxRenderTargets[renderTargetId].imageAndSurfaces[0].image->texture.basemap.resource));
		NvAPI_D3D_EndResourceRendering(dx.d3d11device, handle, 0);
	}
	else
	{
		GfxVkCmd_CopyResource(VkList(dx.immediateContext), VkResource(gfxRenderTargets[R_RENDERTARGET_STORE_74].imageAndSurfaces[0].image->texture.basemap.resource), VkResource(gfxRenderTargets[renderTargetId].imageAndSurfaces[0].image->texture.basemap.resource));
	}
	R_ClearAllPixelTextures(&gfxCmdBufState);
}
#endif
