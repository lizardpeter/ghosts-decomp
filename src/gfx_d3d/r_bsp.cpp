// gfx_d3d/r_bsp.cpp (Store build)
//
// The loaded world's device buffers (PS4 PDB gfx_d3d/r_bsp.cpp:664, R_ReleaseWorld; R_UnloadWorld is in
// r_init.cpp). s_world is the renderer's copy of the GfxWorld; unk_14A34B558 is rgp.world, set while a world is in
// use.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_gfx_world.h"

extern GfxWorld s_world;
extern void *unk_14A34B558;  // rgp.world

void R_ResetModelLighting();
void sub_14063ECE0();  // the servers' R_ReleaseStaticConstantBuffers, by its place here
void sub_1406652E0();  // the servers' R_ReleaseSModelVertexLighting, by its place here
void R_FreeStaticVertexBuffer(ID3D11Buffer *vb);
void sub_1401B0000(ID3D11Buffer *buffer);  // r_buffers.cpp: takes a buffer out of the video memory total

// Store 1406006B0 (R_ReleaseWorld): with a world in use, its lighting and static constant buffers go (and the
// static model vertex lighting, unless the device is only being reset); after a lost device the world's vertex
// buffers go too, since they must be recreated. The index buffer goes unless the device is only being reset.
void R_ReleaseWorld(int isReset)
{
	if (unk_14A34B558)
	{
		R_ResetModelLighting();
		sub_14063ECE0();
		if (!isReset)
			sub_1406652E0();
	}
	if (dx.deviceLost)
	{
		if (s_world.draw.vertexCount)
		{
			if (s_world.draw.vd.worldVb)
				R_FreeStaticVertexBuffer(s_world.draw.vd.worldVb);
			s_world.draw.vd.worldVb = nullptr;
		}
		if (s_world.draw.vertexLayerDataSize)
		{
			if (s_world.draw.vld.layerVb)
				R_FreeStaticVertexBuffer(s_world.draw.vld.layerVb);
			s_world.draw.vld.layerVb = nullptr;
		}
	}
	if (!isReset && s_world.draw.indexBuffer)
	{
		sub_1401B0000(s_world.draw.indexBuffer);
		ComCall<unsigned long>(s_world.draw.indexBuffer, UNK_Release);
		s_world.draw.indexBuffer = nullptr;
	}
}
