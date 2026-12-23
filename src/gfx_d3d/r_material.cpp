// gfx_d3d/r_material.cpp (Store build): material load-time creation.
//
// The servers' MAP names Load_InitMaterialConstantBuffer in gfx_d3d/r_material.cpp but folds it into an empty stub;
// the Store build's body is the source. The shader and input layout creators of the same file are in
// gfx_d3d/r_shader.cpp.

#include "database/db_misc_assets.h"
#include "database/xasset_type.h"
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_material.h"

// database/db_registry.cpp (Store 140534BC0): calls fn on every loaded asset of the type
void DB_EnumXAssetsForLostDevice(XAssetType type, void (*fn)(XAssetHeader header, void *data), void *data);

// Store 14063AF00: creates the material's constant buffers, one per stage that has data, initialised from the
// loaded data. They are immutable unless the material's asset flags have bit 0 set, which makes them dynamic and
// CPU-writable. Results aren't checked (a failed create leaves the buffer NULL).
void Load_InitMaterialConstantBuffer(unsigned char *constantBufferCount, Material *material)
{
	unsigned int dynamic = material->assetFlags & 1;
	unsigned int cpuAccessFlags = dynamic << 16;  // D3D11_CPU_ACCESS_WRITE
	unsigned int usage = dynamic + 1;            // D3D11_USAGE_IMMUTABLE or D3D11_USAGE_DYNAMIC

	for (int bufferIndex = 0; bufferIndex < (int)material->constantBufferCount; bufferIndex++)
	{
		D3D11_BUFFER_DESC desc;
		D3D11_SUBRESOURCE_DATA data;
		MaterialConstantBufferDef *def = &material->constantBufferTable[bufferIndex];

		desc.ByteWidth = 0;
		desc.Usage = (D3D11_USAGE)usage;
		desc.BindFlags = 4;  // D3D11_BIND_CONSTANT_BUFFER
		desc.CPUAccessFlags = cpuAccessFlags;
		desc.MiscFlags = 0;
		desc.StructureByteStride = 0;
		data.pSysMem = nullptr;
		data.SysMemPitch = 0;
		data.SysMemSlicePitch = 0;
		if (def->vsDataSize)
		{
			data.pSysMem = def->vsData;
			desc.ByteWidth = def->vsDataSize;
			R_CreateBufferInternal(&desc, &data, &material->constantBufferTable[bufferIndex].vsConstantBuffer);
		}
		def = &material->constantBufferTable[bufferIndex];
		if (def->hsDataSize)
		{
			data.pSysMem = def->hsData;
			desc.ByteWidth = def->hsDataSize;
			R_CreateBufferInternal(&desc, &data, &material->constantBufferTable[bufferIndex].hsConstantBuffer);
		}
		def = &material->constantBufferTable[bufferIndex];
		if (def->dsDataSize)
		{
			data.pSysMem = def->dsData;
			desc.ByteWidth = def->dsDataSize;
			R_CreateBufferInternal(&desc, &data, &material->constantBufferTable[bufferIndex].dsConstantBuffer);
		}
		def = &material->constantBufferTable[bufferIndex];
		if (def->psDataSize)
		{
			data.pSysMem = def->psData;
			desc.ByteWidth = def->psDataSize;
			R_CreateBufferInternal(&desc, &data, &material->constantBufferTable[bufferIndex].psConstantBuffer);
		}
	}
}

// ---- releasing the device objects (a lost device, a zone unload) --------------------------------------------------
//
// PS4 PDB gfx_d3d/r_material.cpp:1939/2001/2040/2068/2227. The servers fold the five shader releasers into one
// body (and the five *Resources into another); the Store build keeps each, in name order (14063B660-14063B9A0):
// each Material_Release<X> registered with DB_EnumXAssetsForLostDevice repeats its <X>Resources' body.

// Store 14063B690: the compute shader's object, released and cleared (also DB_RemoveComputeShader's body)
void Material_ReleaseComputeShaderResources(ComputeShader *shader)
{
	if (shader->prog.cs)
	{
		ComCall<unsigned long>(shader->prog.cs, UNK_Release);
		shader->prog.cs = nullptr;
	}
}

// Store 14063B6F0
void Material_ReleaseDomainShaderResources(MaterialDomainShader *shader)
{
	if (shader->prog.ds)
	{
		ComCall<unsigned long>(shader->prog.ds, UNK_Release);
		shader->prog.ds = nullptr;
	}
}

// Store 14063B750
void Material_ReleaseHullShaderResources(MaterialHullShader *shader)
{
	if (shader->prog.hs)
	{
		ComCall<unsigned long>(shader->prog.hs, UNK_Release);
		shader->prog.hs = nullptr;
	}
}

// Store 14063B8A0
void Material_ReleasePixelShaderResources(MaterialPixelShader *shader)
{
	if (shader->prog.ps)
	{
		ComCall<unsigned long>(shader->prog.ps, UNK_Release);
		shader->prog.ps = nullptr;
	}
}

// Store 14063B9A0
void Material_ReleaseVertexShaderResources(MaterialVertexShader *shader)
{
	if (shader->prog.vs)
	{
		ComCall<unsigned long>(shader->prog.vs, UNK_Release);
		shader->prog.vs = nullptr;
	}
}

// Store 14063B920: every input layout the declaration built (one per vertex declaration type)
void Material_ReleaseVertexDeclResources(MaterialVertexDeclaration *decl)
{
	for (int i = 0; i < VERTEXDECL_TYPE_COUNT; i++)
	{
		if (decl->routing.decl[i])
		{
			ComCall<unsigned long>(decl->routing.decl[i], UNK_Release);
			decl->routing.decl[i] = nullptr;
		}
	}
}

// Store 14063B660, 14063B6C0, 14063B720, 14063B870, 14063B970, 14063B8D0: the DB_EnumXAssetsForLostDevice callbacks
void Material_ReleaseComputeShader(XAssetHeader header, void *data)
{
	(void)data;
	Material_ReleaseComputeShaderResources(header.computeShader);
}

void Material_ReleaseDomainShader(XAssetHeader header, void *data)
{
	(void)data;
	Material_ReleaseDomainShaderResources(header.domainShader);
}

void Material_ReleaseHullShader(XAssetHeader header, void *data)
{
	(void)data;
	Material_ReleaseHullShaderResources(header.hullShader);
}

void Material_ReleasePixelShader(XAssetHeader header, void *data)
{
	(void)data;
	Material_ReleasePixelShaderResources(header.pixelShader);
}

void Material_ReleaseVertexShader(XAssetHeader header, void *data)
{
	(void)data;
	Material_ReleaseVertexShaderResources(header.vertexShader);
}

void Material_ReleaseVertexDecl(XAssetHeader header, void *data)
{
	(void)data;
	Material_ReleaseVertexDeclResources(header.vertexDecl);
}

// Store 14063B5E0: every shader and vertex declaration of every loaded zone gives up its device objects (a lost
// device: R_RecoverLostDevice). Declarations first, then the shaders by asset type.
void Material_ReleaseAll()
{
	DB_EnumXAssetsForLostDevice(ASSET_TYPE_VERTEXDECL, Material_ReleaseVertexDecl, nullptr);
	DB_EnumXAssetsForLostDevice(ASSET_TYPE_COMPUTESHADER, Material_ReleaseComputeShader, nullptr);
	DB_EnumXAssetsForLostDevice(ASSET_TYPE_VERTEXSHADER, Material_ReleaseVertexShader, nullptr);
	DB_EnumXAssetsForLostDevice(ASSET_TYPE_HULLSHADER, Material_ReleaseHullShader, nullptr);
	DB_EnumXAssetsForLostDevice(ASSET_TYPE_DOMAINSHADER, Material_ReleaseDomainShader, nullptr);
	DB_EnumXAssetsForLostDevice(ASSET_TYPE_PIXELSHADER, Material_ReleasePixelShader, nullptr);
}

// ==== BEGIN states ====
// The shader prewarm queue (names unknown): technique sets queued as they load (140693C40 and its neighbours) are
// bound pass by pass on the back end's state, so the driver compiles their shaders before they are first drawn.
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_state.h"
#include "gfx_d3d/r_state_d3d11.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"
#include "qcommon/threads.h"

#define PREWARM_QUEUE_SIZE 0x900
#define PREWARM_TIME_BUDGET_MSEC 5
#define TECHSET_FLAG_PREWARMED 0x1
#define TECHSET_FLAG_UNKNOWN2 0x2       // with dvar 14A2E2590 zero, its techniques with a stage config of 1 are skipped
#define TECHNIQUE_FLAG_PREWARMED 0x8000

extern MaterialTechniqueSet *unk_14BAD2830[PREWARM_QUEUE_SIZE];  // the queue (name unknown)
extern unsigned int unk_14BAD7030;                                // its head
extern unsigned int unk_14BAD7034;                                // its tail
extern const dvar_t *unk_14A2E2590;                               // name unknown
extern const dvar_t *r_rendererInUse;
extern const GfxCmdBufContext gfxCmdBufContext;  // {&gfxCmdBufSourceState, &gfxCmdBufState}
void R_SetVertexShader(GfxCmdBufState *state, const MaterialVertexShader *vertexShader);  // gfx_d3d/r_shade.cpp
void R_SetPixelShader(GfxCmdBufState *state, const MaterialPixelShader *pixelShader);     // gfx_d3d/r_shade.cpp
bool sub_14063CD00(const MaterialTechnique *technique);  // a pass has stage config 1 (name unknown)

// Store 140693CB0 (name unknown; 14069407F calls it): for at most about 5 ms, takes technique sets off the queue and
// binds the shaders of every pass of each technique not prewarmed yet (built for r_rendererInUse), marking sets and
// techniques done. After each set, while any technique has been counted, an event query is ended and waited on
// (dropping the immediate context lock for 10 ms at a time) so the driver finishes the work. Returns the number of
// techniques counted
int sub_140693CB0()
{
	int startTime;
	int prewarmed;
	MaterialTechniqueSet *techniqueSet;
	MaterialTechnique *technique;
	ID3D11Query *query;
	D3D11_QUERY_DESC queryDesc;
	unsigned int done;
	unsigned int passIndex;
	int techType;

	startTime = Sys_Milliseconds();
	prewarmed = 0;
	if (unk_14BAD7030 == unk_14BAD7034)
		return 0;
	do
	{
		techniqueSet = unk_14BAD2830[unk_14BAD7030 % PREWARM_QUEUE_SIZE];
		if (!(techniqueSet->flags & TECHSET_FLAG_PREWARMED))
		{
			techniqueSet->flags |= TECHSET_FLAG_PREWARMED;
			for (techType = 0; techType < TECHNIQUE_COUNT; techType++)
			{
				technique = techniqueSet->techniques[techType];
				if (!technique || (technique->flags & TECHNIQUE_FLAG_PREWARMED))
					continue;
				technique->flags |= TECHNIQUE_FLAG_PREWARMED;
				if (!unk_14A2E2590->current.integer && (techniqueSet->flags & TECHSET_FLAG_UNKNOWN2) &&
				    sub_14063CD00(technique))
					continue;
				if (!technique->passCount)
					continue;
				if (technique->passArray[0].pixelShader->prog.loadDef.loadForRenderer ==
				    (unsigned int)r_rendererInUse->current.integer)
				{
					passIndex = 0;
					do
					{
						R_SetVertexShader(gfxCmdBufContext.state, technique->passArray[passIndex].vertexShader);
						if (technique->passArray[passIndex].hullShader && technique->passArray[passIndex].domainShader)
							R_SetHullAndDomainShaders(gfxCmdBufContext.state, technique->passArray[passIndex].hullShader,
							                          technique->passArray[passIndex].domainShader);
						R_SetPixelShader(gfxCmdBufContext.state, technique->passArray[passIndex].pixelShader);
						passIndex++;
					} while (passIndex < technique->passCount);
				}
				prewarmed++;
			}
			if (prewarmed)
			{
				queryDesc.Query = 0;  // D3D11_QUERY_EVENT
				queryDesc.MiscFlags = 0;
				ComCall<HRESULT>(dx.d3d11device, DEV_CreateQuery, &queryDesc, &query);
				ComCall<void>(dx.immediateContext, CTX_End, query);
				while (ComCall<HRESULT>(dx.immediateContext, CTX_GetData, query, &done, 4u, 0u))
				{
					R_UnlockImmediateContext();
					Sys_Sleep(10);
					R_LockImmediateContext();
				}
				ComCall<unsigned int>(query, UNK_Release);
			}
			if ((unsigned int)(Sys_Milliseconds() - startTime) > PREWARM_TIME_BUDGET_MSEC)
				return prewarmed;
		}
		++unk_14BAD7030;
	} while (unk_14BAD7030 != unk_14BAD7034);
	return prewarmed;
}
// ==== END states ====

// ==== 2D drawing (names: the 360 client's, x360_mp_0909, gfx_d3d/r_material.cpp) ====

extern Material *unk_14A34B478;       // rgp.defaultMaterial
extern const dvar_t *r_atlasAnimFPS;  // gfx_d3d/r_dvars.cpp: the frames a second of a material with several pictures
extern unsigned int unk_14A37D50C;    // the 2D materials' time in ms (name unknown)
void TextureAtlas_GetCoords_ByIndex(unsigned int index, unsigned int atlasRowCount, unsigned int atlasColumnCount,
                                    float &s0, float &ds, float &t0, float &dt);  // universal/textureatlas.cpp

// Store 14063B440. Whether a material has the default one's contents (a missing material's stand-in is a copy of it).
bool Material_IsDefault(const Material *material)
{
	return material->textureTable == unk_14A34B478->textureTable && material->constantTable == unk_14A34B478->constantTable &&
	       material->techniqueSet == unk_14A34B478->techniqueSet;
}

// Store 14063B480, gfx_d3d/r_material.cpp:3185 on the 360. The part of a material with several pictures to show now.
void Material_Process2DTextureCoordsForAtlasing(const Material *material, float *s0, float *s1, float *t0, float *t1)
{
	if (!material)
		return;
	const unsigned int columnCount = material->info.textureAtlasColumnCount;
	if (columnCount == 1)
	{
		if (material->info.textureAtlasRowCount == 1)
			return;
	}
	else if (columnCount == 0)
	{
		return;
	}
	const unsigned int rowCount = material->info.textureAtlasRowCount;
	const int fps = r_atlasAnimFPS->current.integer;
	if (rowCount == 0 || fps < 1)
		return;
	const unsigned int period = columnCount * rowCount * 1000 / (unsigned int)fps;
	const unsigned int index = unk_14A37D50C % period * (unsigned int)fps / 1000;
	float sBase, ds, tBase, dt;
	TextureAtlas_GetCoords_ByIndex(index, columnCount, rowCount, sBase, ds, tBase, dt);
	*s0 = ds * *s0 + sBase;
	*s1 = ds * *s1 + sBase;
	*t0 = dt * *t0 + tBase;
	*t1 = dt * *t1 + tBase;
}
