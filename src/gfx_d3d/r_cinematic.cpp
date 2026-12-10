// gfx_d3d/r_cinematic.cpp (Store build)
//
// The Bink cinematic's textures (the servers' PDBs list gfx_d3d/r_cinematic.cpp, all stubbed there). Its Y, crR,
// crB and alpha planes are filled to black when playback stops (140603660).

#include <string.h>

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_dx.h"

// Store 1406033C0 (name unknown): fills a cinematic plane's texture with value, row pitch by height bytes, on the
// immediate context (the width is passed but unused). If Map fails it returns with the immediate context still
// locked (bugs.tsv)
void sub_1406033C0(ID3D11Resource *texture, int width, int height, int value)
{
	D3D11_MAPPED_SUBRESOURCE mapped;

	(void)width;
	R_LockImmediateContext();
	if (ComCall<HRESULT>(dx.immediateContext, CTX_Map, texture, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped) < 0)
		return;
	memset(mapped.pData, (unsigned char)value, mapped.RowPitch * height);
	ComCall<void>(dx.immediateContext, CTX_Unmap, texture, 0u);
	R_UnlockImmediateContext();
}
