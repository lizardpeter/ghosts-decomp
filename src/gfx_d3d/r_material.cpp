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
