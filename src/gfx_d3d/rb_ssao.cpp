// gfx_d3d/rb_ssao.cpp (Store build; the file name is ours: the servers' PDBs have no HBAO+ code)
//
// The PC build's ambient occlusion through NVIDIA's HBAO+ library (GFSDK_SSAO, loaded with the other GFSDK
// libraries by 1401AAEF0, its context created by 1401AB0xx into unk_1430D5C68). The library's interface is used
// through two virtual calls; the structures handed to it are laid out as the game fills them, field names unknown.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_state.h"
#include "qcommon/dvar.h"

struct GfxSSAOViewport  // 0x18 as filled (the last 8 bytes are left alone)
{
	unsigned long long unknown0;  // 0
	float width;                  // the view's x + width
	float height;                 // the view's y + height
	float minDepth;               // 0
	float maxDepth;               // 1
	unsigned char unknown18[8];
};

struct GfxSSAOInput  // 0x28
{
	int depthType;                       // 0
	unsigned char unknown4[4];
	ID3D11ShaderResourceView *depthView;  // the scene's depth, multisampled or not
	GfxSSAOViewport *viewport;
	const void *projection;              // the view's projection (view info + 0x40)
	int unknown20;                       // 0
	float metersToViewSpaceUnits;        // r_hbaoSceneScale
};
static_assert(sizeof(GfxSSAOInput) == 0x28, "GfxSSAOInput");

struct GfxSSAOParameters  // 0x60 as laid out on the stack; holes at 0x3C, 0x44 and 0x58 are left alone
{
	float radius;          // r_hbaoRadius
	int unknown4;          // 1
	float bias;            // r_hbaoBias
	float detailAO;        // view info + 0x184C times r_hbaoDetailAO
	float coarseAO;        // view info + 0x184C times r_hbaoCoarseAO
	float powerExponent;   // r_hbaoPowerExponent
	unsigned long long unknown18;  // 0
	unsigned int blurEnable;       // r_hbaoBlurEnable
	int unknown24;                 // 1
	float blurSharpness;           // r_hbaoBlurSharpness
	int unknown2C;                 // 0
	float unknown30;               // 4
	int unknown34;                 // 0
	float unknown38;               // 1
	unsigned char unknown3C[4];
	unsigned int unknown40;        // r_hbaoDebug is off
	unsigned char unknown44[4];
	unsigned long long unknown48;  // 0
	unsigned long long unknown50;  // 0
	unsigned char unknown58[8];
};
static_assert(sizeof(GfxSSAOParameters) == 0x60, "GfxSSAOParameters");

// What sub_14068E830 reads from the view it is given (the caller is 14067C210)
struct GfxSSAOView
{
	unsigned char unknown0[0x40];
	unsigned char projection[0x150 - 0x40];  // 0x40: handed to the library
	int viewportX;                           // 0x150
	int viewportY;
	int viewportWidth;
	int viewportHeight;
	unsigned char unknown160[0x184C - 0x160];
	float aoScale;                           // 0x184C: scales the detail and coarse strengths
	unsigned char unknown1850[0x18B4 - 0x1850];
	bool multisampled;                       // 0x18B4
	unsigned char unknown18B5[0x1A6C - 0x18B5];
	int renderTargetIds[2];                  // 0x1A6C
	unsigned int renderTargetIndex;          // 0x1A74
};
static_assert(__builtin_offsetof(GfxSSAOView, multisampled) == 0x18B4, "GfxSSAOView");
static_assert(__builtin_offsetof(GfxSSAOView, renderTargetIndex) == 0x1A74, "GfxSSAOView");

// The HBAO+ context's two calls the game makes (slot 0 takes the input, slot 1 renders into a target)
struct GfxSSAOContext
{
	struct Vtbl
	{
		int (*setInput)(GfxSSAOContext *context, const GfxSSAOInput *input, int unknown);
		int (*renderAO)(GfxSSAOContext *context, ID3D11DeviceContext *deviceContext, ID3D11RenderTargetView *target,
		                const GfxSSAOParameters *parameters, int renderMask);
	} *vtbl;
};

#define SSAO_RENDER_MASK 3

extern GfxSSAOContext *unk_1430D5C68;  // the HBAO+ context
extern const dvar_t *r_hbaoDebug;
extern const dvar_t *r_hbaoRadius;
extern const dvar_t *r_hbaoBias;
extern const dvar_t *r_hbaoDetailAO;
extern const dvar_t *r_hbaoCoarseAO;
extern const dvar_t *r_hbaoPowerExponent;
extern const dvar_t *r_hbaoBlurEnable;
extern const dvar_t *r_hbaoBlurSharpness;
extern const dvar_t *r_hbaoSceneScale;
extern ID3D11ShaderResourceView *unk_14A3852D0;  // the scene's depth
extern ID3D11ShaderResourceView *unk_14A3852E0;  // the scene's multisampled depth
extern GfxCmdBufState gfxCmdBufState;
void R_ClearAllPixelTextures(GfxCmdBufState *state);  // gfx_d3d/r_state.cpp

// Store 14068E830 (name unknown; 14067C210 calls it): under the immediate context lock, hands HBAO+ the scene depth
// (multisampled when the view is), the view's size and projection, then renders the ambient occlusion into the
// view's current render target (its multisampled view when the view is) with the r_hbao dvars' settings, and
// unbinds every pixel shader texture
void sub_14068E830(const GfxSSAOView *view)
{
	GfxSSAOContext *context = unk_1430D5C68;
	GfxSSAOParameters parameters;
	GfxSSAOViewport viewport;
	GfxSSAOInput input;
	GfxRenderTarget *renderTarget;
	ID3D11RenderTargetView *target;

	parameters.unknown30 = 4.0f;
	parameters.unknown4 = 1;
	parameters.unknown18 = 0;
	parameters.unknown24 = 1;
	parameters.unknown2C = 0;
	parameters.unknown34 = 0;
	parameters.unknown38 = 1.0f;
	parameters.unknown48 = 0;
	parameters.unknown50 = 0;
	R_LockImmediateContext();
	input.unknown20 = 0;
	viewport.unknown0 = 0;
	viewport.minDepth = 0.0f;
	viewport.maxDepth = 1.0f;
	renderTarget = &gfxRenderTargets[view->renderTargetIds[view->renderTargetIndex]];
	input.depthType = 0;
	target = view->multisampled ? renderTarget->imageAndSurfaces[GFX_MSAA_STATE_ON].surface.color
	                            : renderTarget->imageAndSurfaces[GFX_MSAA_STATE_OFF].surface.color;
	viewport.width = (float)(view->viewportWidth + view->viewportX);
	viewport.height = (float)(view->viewportHeight + view->viewportY);
	input.depthView = view->multisampled ? unk_14A3852E0 : unk_14A3852D0;
	input.viewport = &viewport;
	input.projection = view->projection;
	input.metersToViewSpaceUnits = r_hbaoSceneScale->current.value;
	context->vtbl->setInput(context, &input, 0);
	parameters.radius = r_hbaoRadius->current.value;
	parameters.bias = r_hbaoBias->current.value;
	parameters.detailAO = view->aoScale * r_hbaoDetailAO->current.value;
	parameters.coarseAO = view->aoScale * r_hbaoCoarseAO->current.value;
	parameters.powerExponent = r_hbaoPowerExponent->current.value;
	parameters.unknown40 = !r_hbaoDebug->current.enabled;
	parameters.blurEnable = r_hbaoBlurEnable->current.enabled;
	parameters.blurSharpness = r_hbaoBlurSharpness->current.value;
	context->vtbl->renderAO(context, dx.immediateContext, target, &parameters, SSAO_RENDER_MASK);
	R_ClearAllPixelTextures(&gfxCmdBufState);
	R_UnlockImmediateContext();
}
