// gfx_d3d/r_draw_bsp.cpp (Store build)
//
// Binding the world's vertex streams (PS4 PDB gfx_d3d/r_draw_bsp.cpp, with R_SetStreamSource inline from
// gfx_d3d/r_state.h). The Store build keeps an out-of-line copy of R_SetStreamSource.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_gfx_world.h"
#include "gfx_d3d/r_state.h"

// Store 14061B810 (PS4 PDB R_SetStreamSource(GfxCmdBufPrimState *, ID3D11Buffer *, unsigned int, unsigned int,
// unsigned int), gfx_d3d/r_state.h:1552): binds one vertex stream and unbinds streams 1 and 2, setting only the
// range of slots whose cached buffer, offset or stride changed (the vertex count is unused)
void R_SetStreamSource(GfxCmdBufPrimState *primState, ID3D11Buffer *vb, unsigned int vertexOffset,
                       unsigned int vertexStride, unsigned int vertexCount)
{
	unsigned int firstStream;
	unsigned int lastStream;

	(void)vertexCount;
	firstStream = 3;
	lastStream = 3;
	if (primState->streamBuffers[0] != vb || primState->streamOffsets[0] != vertexOffset
	    || primState->streamStrides[0] != vertexStride)
	{
		primState->streamBuffers[0] = vb;
		primState->streamOffsets[0] = vertexOffset;
		primState->streamStrides[0] = vertexStride;
		firstStream = 0;
		lastStream = 0;
	}
	if (primState->streamBuffers[1] || primState->streamOffsets[1] || primState->streamStrides[1])
	{
		lastStream = 1;
		primState->streamBuffers[1] = nullptr;
		primState->streamOffsets[1] = 0;
		primState->streamStrides[1] = 0;
		if (firstStream != 0)
			firstStream = 1;
	}
	if (primState->streamBuffers[2] || primState->streamOffsets[2] || primState->streamStrides[2])
	{
		lastStream = 2;
		primState->streamBuffers[2] = nullptr;
		primState->streamOffsets[2] = 0;
		primState->streamStrides[2] = 0;
		if (firstStream > 1)
			firstStream = 2;
	}
	if (firstStream != 3)
		ComCall<void>(primState->device, CTX_IASetVertexBuffers, firstStream, lastStream - firstStream + 1,
		              &primState->streamBuffers[firstStream], &primState->streamStrides[firstStream],
		              &primState->streamOffsets[firstStream]);
}

// A world surface's triangles (PS4 PDB srfTriangles_t; GfxSurface starts with the same fields)
struct srfTriangles_t
{
	unsigned int vertexLayerData;  // byte offset of the surface's layer data in the layer vertex buffer
	unsigned int firstVertex;
	float maxEdgeLength;
	unsigned short vertexCount;
	unsigned short triCount;
	unsigned int baseIndex;
};
static_assert(sizeof(srfTriangles_t) == 0x14, "srfTriangles_t");

extern const int g_layerDataStride[];  // per MaterialVertexDeclType: 0 when the declaration has no layer
extern GfxWorldDraw *g_worldDraw;     // gfx_d3d/r_init.cpp: the drawn world's GfxWorldDraw

// PS4 PDB R_SetDoubleStreamSource (gfx_d3d/r_state.h:1591), inline in the Store build: binds two vertex streams and
// unbinds stream 2, setting only the range of slots that changed
static inline void R_SetDoubleStreamSource(GfxCmdBufPrimState *primState, ID3D11Buffer *vb0, unsigned int vertexOffset0,
                                           unsigned int vertexStride0, ID3D11Buffer *vb1, unsigned int vertexOffset1,
                                           unsigned int vertexStride1, unsigned int vertexCount)
{
	unsigned int firstStream;
	unsigned int lastStream;

	(void)vertexCount;
	firstStream = 3;
	lastStream = 3;
	if (primState->streamBuffers[0] != vb0 || primState->streamOffsets[0] != vertexOffset0
	    || primState->streamStrides[0] != vertexStride0)
	{
		primState->streamBuffers[0] = vb0;
		primState->streamOffsets[0] = vertexOffset0;
		primState->streamStrides[0] = vertexStride0;
		firstStream = 0;
		lastStream = 0;
	}
	if (primState->streamBuffers[1] != vb1 || primState->streamOffsets[1] != vertexOffset1
	    || primState->streamStrides[1] != vertexStride1)
	{
		lastStream = 1;
		primState->streamBuffers[1] = vb1;
		primState->streamOffsets[1] = vertexOffset1;
		primState->streamStrides[1] = vertexStride1;
		if (firstStream != 0)
			firstStream = 1;
	}
	if (primState->streamBuffers[2] || primState->streamOffsets[2] || primState->streamStrides[2])
	{
		lastStream = 2;
		primState->streamBuffers[2] = nullptr;
		primState->streamOffsets[2] = 0;
		primState->streamStrides[2] = 0;
		if (firstStream > 1)
			firstStream = 2;
	}
	if (firstStream != 3)
		ComCall<void>(primState->device, CTX_IASetVertexBuffers, firstStream, lastStream - firstStream + 1,
		              &primState->streamBuffers[firstStream], &primState->streamStrides[firstStream],
		              &primState->streamOffsets[firstStream]);
}

// Store 1406137E0 (PS4 PDB R_SetStreamsForBspSurface(GfxCmdBufPrimState *, const srfTriangles_t *),
// gfx_d3d/r_draw_bsp.cpp:288; the stream setters inlined): the world vertex buffer at the surface's first vertex
// (0x2C bytes a vertex), with the layer buffer as a second stream when the vertex declaration has layer data
void R_SetStreamsForBspSurface(GfxCmdBufPrimState *primState, const srfTriangles_t *__restrict tris)
{
	unsigned int vertexOffset0;

	vertexOffset0 = 0x2C * tris->firstVertex;
	if (!g_layerDataStride[primState->vertDeclType])
	{
		R_SetStreamSource(primState, g_worldDraw->vd.worldVb, vertexOffset0, 0x2C, tris->vertexCount);
		return;
	}
	R_SetDoubleStreamSource(primState, g_worldDraw->vd.worldVb, vertexOffset0, 0x2C, g_worldDraw->vld.layerVb,
	                        tris->vertexLayerData, g_layerDataStride[primState->vertDeclType], tris->vertexCount);
}
