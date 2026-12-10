// gfx_d3d/r_draw_xmodel.cpp (Store build)
//
// Drawing model surfaces (PS4 PDB gfx_d3d/r_draw_xmodel.cpp). The Store build keeps the surface's stream setup out
// of line; the PS4 server inlines the same code into its R_DrawXModel* functions.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_xsurface.h"

void R_SetStreamSource(GfxCmdBufPrimState *primState, ID3D11Buffer *vb, unsigned int vertexOffset,
                       unsigned int vertexStride, unsigned int vertexCount);  // gfx_d3d/r_draw_bsp.cpp

// Store 140622650 (name unknown): binds a model surface's index buffer (16-bit indices) if it changed and its vertex
// buffer as the only stream, as the PS4's R_DrawXModelRigidSurfInternal (r_draw_xmodel.cpp:602) does inline
void sub_140622650(GfxCmdBufPrimState *primState, const XSurface *surf)
{
	if (primState->indexBuffer != surf->indexBuffer)
	{
		primState->indexBuffer = surf->indexBuffer;
		ComCall<void>(primState->device, CTX_IASetIndexBuffer, surf->indexBuffer, DXGI_FORMAT_R16_UINT_VALUE, 0u);
	}
	R_SetStreamSource(primState, surf->vb0, 0, XSurfaceGetVert0Size(surf), surf->vertCount);
}
