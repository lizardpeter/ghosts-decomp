// gfx_d3d/r_compute.cpp (Store build)
//
// Compute shader buffers, from the Microsoft Store build. The servers' PDBs have R_CreateComputeConstantBuffer and
// R_DestroyComputeBuffer(View) here; the view creation functions below are unnamed (they take a debug name the
// retail build doesn't use).

// ==== BEGIN images ====
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_rendercmds.h"
#include "gfx_d3d/r_state.h"
#include "qcommon/dvar.h"

// Store 1401AC380 (name unknown): a raw (byte address) unordered access view of a buffer, in 32-bit words
void sub_1401AC380(ID3D11Buffer *buffer, const char *name, ID3D11UnorderedAccessView **outView)
{
	D3D11_BUFFER_DESC bufferDesc;
	D3D11_UNORDERED_ACCESS_VIEW_DESC viewDesc;

	ComCall<void>(buffer, BUF_GetDesc, &bufferDesc);
	viewDesc.Buffer.NumElements = bufferDesc.ByteWidth >> 2;
	viewDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	viewDesc.Buffer.FirstElement = 0;
	viewDesc.Format = DXGI_FORMAT_R32_TYPELESS;
	viewDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
	ComCall<long>(dx.d3d11device, DEV_CreateUnorderedAccessView, buffer, &viewDesc, outView);
}

// Store 1401AC3F0 (name unknown): a raw shader resource view (BUFFEREX) of a buffer, in 32-bit words
void sub_1401AC3F0(ID3D11Buffer *buffer, const char *name, ID3D11ShaderResourceView **outView)
{
	D3D11_BUFFER_DESC bufferDesc;
	D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc;

	ComCall<void>(buffer, BUF_GetDesc, &bufferDesc);
	viewDesc.BufferEx.NumElements = bufferDesc.ByteWidth >> 2;
	viewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
	viewDesc.BufferEx.FirstElement = 0;
	viewDesc.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
	viewDesc.raw[3] = 0;
	viewDesc.Format = DXGI_FORMAT_R32_TYPELESS;
	ComCall<long>(dx.d3d11device, DEV_CreateShaderResourceView, buffer, &viewDesc, outView);
}

// Store 1401AC4D0 (name unknown): an unordered access view of a buffer of elementSize-byte elements
void sub_1401AC4D0(ID3D11Buffer *buffer, unsigned int elementSize, const char *name,
                   ID3D11UnorderedAccessView **outView)
{
	D3D11_BUFFER_DESC bufferDesc;
	D3D11_UNORDERED_ACCESS_VIEW_DESC viewDesc;

	ComCall<void>(buffer, BUF_GetDesc, &bufferDesc);
	viewDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	viewDesc.Buffer.FirstElement = 0;
	viewDesc.Buffer.Flags = 0;
	viewDesc.Format = DXGI_FORMAT_UNKNOWN;
	viewDesc.Buffer.NumElements = bufferDesc.ByteWidth / elementSize;
	ComCall<long>(dx.d3d11device, DEV_CreateUnorderedAccessView, buffer, &viewDesc, outView);
}

// Store 1401AC540 (name unknown): a shader resource view of a buffer of elementSize-byte elements
void sub_1401AC540(ID3D11Buffer *buffer, unsigned int elementSize, const char *name,
                   ID3D11ShaderResourceView **outView)
{
	D3D11_BUFFER_DESC bufferDesc;
	D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc;

	ComCall<void>(buffer, BUF_GetDesc, &bufferDesc);
	viewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
	viewDesc.BufferEx.FirstElement = 0;
	viewDesc.BufferEx.Flags = 0;
	viewDesc.raw[3] = 0;
	viewDesc.Format = DXGI_FORMAT_UNKNOWN;
	viewDesc.BufferEx.NumElements = bufferDesc.ByteWidth / elementSize;
	ComCall<long>(dx.d3d11device, DEV_CreateShaderResourceView, buffer, &viewDesc, outView);
}

static_assert(sizeof(D3D11_BUFFER_DESC) == 0x18, "D3D11_BUFFER_DESC");
static_assert(sizeof(D3D11_UNORDERED_ACCESS_VIEW_DESC) == 0x14, "D3D11_UNORDERED_ACCESS_VIEW_DESC");
// ==== END images ====

// ==== BEGIN device ====
// The frame's compute commands. The back end data (s_backEndData, one per SMP frame) keeps them in a command list at
// 0x150C50 that R_ToggleSmpFrame resets with sub_1401AC1B0. r_asyncCompute, latched by R_ToggleSmpFrame at 0x150C68,
// records them on a deferred context (0x150C70) instead; while that runs, 0x150C6B is set.

struct GfxBackEndData;
struct ID3D11CommandList;
struct ComputeShader;

// PS4 PDB ComputeCmdBufState (0x20): the context compute commands run on
struct ComputeCmdBufState
{
	ID3D11DeviceContext *device;
	GfxCmdBufState *refGfxState;  // the draw state whose context it shares
	const ComputeShader *computeShader;
	const GfxBackEndData *data;
};
static_assert(sizeof(ComputeCmdBufState) == 0x20, "ComputeCmdBufState");

// The compute command list (name unknown). sub_1401AC1B0 sets used to 0x6C and headsOffset to 0 and marks all 27
// heads at base + headsOffset empty (0xFFFFFF); each head is the byte offset from base of that stage's first command
struct GfxComputeCmdList
{
	unsigned char *base;
	unsigned char unknown8[4];
	int used;         // bytes, the heads included
	int headsOffset;  // bytes from base
};

extern const GfxBackEndData *backEndData;  // the frame the back end is drawing (set by its render thread)
extern GfxCmdBufState gfxCmdBufState;
extern const dvar_t *r_flushAfterExecute;  // gfx_d3d/r_dvars.cpp: "Whether to Flush after ExecuteCommandList."
int sub_1401AC230();  // the asynchronous compute commands have finished: !backEndData[0x150C6B] (name unknown)
// Store 1401AC700 (name unknown): runs each stage's commands, from its head on
void sub_1401AC700(ComputeCmdBufState *computeState, GfxComputeCmdList *list, const unsigned int *heads);

#define BACKEND_ASYNC_COMPUTE(data) (*((const bool *)(data) + 0x150C68))
#define BACKEND_COMPUTE_CONTEXT(data) (*(ID3D11DeviceContext *const *)((const char *)(data) + 0x150C70))
#define BACKEND_COMPUTE_CMDS(data) ((GfxComputeCmdList *)((const char *)(data) + 0x150C50))

// Store 1401ACAD0 (name unknown; its only caller is 14067BAD0): runs the frame's compute commands under the
// immediate context lock. With asynchronous compute it waits (R_ProcessWorkerCmdsWithTimeout) for the deferred
// context to finish recording, then executes that context's command list on the immediate context (flushing when
// r_flushAfterExecute is set) and releases it. Otherwise it runs the list itself on gfxCmdBufState's context, taking
// the lock once more while that context is the immediate one
void sub_1401ACAD0()
{
	const GfxBackEndData *data = backEndData;
	ID3D11CommandList *commandList;
	ComputeCmdBufState computeState;
	GfxComputeCmdList *cmds;

	if (BACKEND_ASYNC_COMPUTE(data))
		R_ProcessWorkerCmdsWithTimeout(sub_1401AC230, 1);
	R_LockImmediateContext();
	if (BACKEND_ASYNC_COMPUTE(data))
	{
		ComCall<long>(BACKEND_COMPUTE_CONTEXT(data), CTX_FinishCommandList, 0, &commandList);
		ComCall<void>(dx.immediateContext, CTX_ExecuteCommandList, commandList, 0);
		if (r_flushAfterExecute->current.enabled)
			ComCall<void>(dx.immediateContext, CTX_Flush);
		ComCall<unsigned int>(commandList, UNK_Release);
	}
	else
	{
		computeState.device = nullptr;
		computeState.refGfxState = &gfxCmdBufState;
		computeState.computeShader = nullptr;
		computeState.data = backEndData;
		if (gfxCmdBufState.prim.device == dx.immediateContext)
			R_LockImmediateContext();
		cmds = BACKEND_COMPUTE_CMDS(data);
		if (cmds->used)
			sub_1401AC700(&computeState, cmds, (const unsigned int *)(cmds->base + cmds->headsOffset));
		if (computeState.refGfxState->prim.device == dx.immediateContext)
			R_UnlockImmediateContext();
		computeState.refGfxState = nullptr;
	}
	R_UnlockImmediateContext();
}
// ==== END device ====
