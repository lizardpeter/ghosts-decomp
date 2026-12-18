// enhanced/gfx_vk/r_bsp.cpp: gfx_d3d/r_bsp.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/r_bsp.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_gfx_world.h"

extern GfxWorld s_world;
extern void *unk_14A34B558;  // rgp.world

void R_ResetModelLighting();
void R_ReleaseStaticConstantBuffers();  // gfx_d3d/r_model_lighting.cpp
void R_ReleaseSModelVertexLighting();   // gfx_d3d/r_staticmodel.cpp
void R_FreeStaticVertexBuffer(ID3D11Buffer *vb);
void sub_1401B0000(ID3D11Buffer *buffer);  // r_buffers.cpp: takes a buffer out of the video memory total

#include "vk_engine.h"

// Store 1406006B0 (R_ReleaseWorld): with a world in use, its lighting and static constant buffers go (and the
// static model vertex lighting, unless the device is only being reset); after a lost device the world's vertex
// buffers go too, since they must be recreated. The index buffer goes unless the device is only being reset.
void R_ReleaseWorld(int isReset)
{
	if (unk_14A34B558)
	{
		R_ResetModelLighting();
		R_ReleaseStaticConstantBuffers();
		if (!isReset)
			R_ReleaseSModelVertexLighting();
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
		VkRelease(s_world.draw.indexBuffer);
		s_world.draw.indexBuffer = nullptr;
	}
}

// The loaded world's pointers R_Shutdown clears; in the servers these are r_init.cpp's g_worldDpvsPlanes, g_worldDpvs,
// g_worldAabbTrees, g_worldPlanes and g_worldDraw, in that order
struct GfxWorldDpvsStatic;
struct GfxWorldDraw;
extern unsigned long long unk_14A37D5B8;
extern GfxWorldDpvsStatic *g_worldDpvs;
extern unsigned long long unk_14A37D5C8;
extern int unk_14A346A94;
extern unsigned long long unk_14A37D5D0;
extern GfxWorldDraw *g_worldDraw;
extern unsigned long long unk_14B89E280[8];
bool sub_14046F520();  // WaitForSingleObject(146B625A0, 0) == WAIT_OBJECT_0; the result is unused here
void DB_SyncXAssets();

// Store 140600CB0 (name unknown; R_Shutdown's world part): unless restarting, syncs the asset database first; then
// R_ReleaseWorld (inlined) and the world's per-frame state is cleared: rgp.world, the draw constants and the globals
// R_Shutdown clears again after it
void sub_140600CB0(int isRestart)
{
	int i;

	if (!isRestart)
	{
		sub_14046F520();
		DB_SyncXAssets();
	}
	R_ReleaseWorld(isRestart);
	for (i = 0; i < 8; ++i)
		unk_14B89E280[i] = 0;
	unk_14A34B558 = nullptr;
	unk_14A37D5B8 = 0;
	g_worldDpvs = nullptr;
	unk_14A37D5C8 = 0;
	unk_14A346A94 = 0;
	unk_14A37D5D0 = 0;
	g_worldDraw = nullptr;
}
#endif
