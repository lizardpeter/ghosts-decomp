// enhanced/gfx_vk/r_shader.cpp: gfx_d3d/r_shader.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/r_shader.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include <string.h>

#include <iw6_static.h>

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_material.h"
#include "gfx_d3d/r_state_d3d11.h"
#include "qcommon/dvar.h"

#define IW6_SOURCE "gfx_d3d/r_shader.cpp"

// ---- assets (gfx_d3d/r_material.h: the Store build's layouts) --------------------------------------------------

struct ComputeShader  // xb3 PDB ComputeShader; the loadDef has no loadForRenderer check here
{
	const char *name;
	ID3D11ComputeShader *cs;
	GfxHullShaderLoadDef loadDef;
};

// Where a stream source lives in a vertex declaration type's buffers; Stream 0xFF: the type lacks it.
struct stream_source_info_t
{
	unsigned char Stream;
	unsigned char Offset;
	unsigned char unknown[2];
	int Format;  // DXGI_FORMAT
};

struct GfxVertexDeclSources  // one per vertex declaration type, name unknown
{
	unsigned int unknown;
	stream_source_info_t source[23];
};

struct stream_dest_info_t
{
	unsigned char semanticNameIndex;  // into s_vertexSemanticNames
	unsigned char semanticIndex;
};

struct TempPriority
{
	void *threadHandle;
	int oldPriority;
};

static_assert(sizeof(GfxVertexDeclSources) == 0xBC, "GfxVertexDeclSources layout");

extern const dvar_t *r_loadForRenderer;
extern const dvar_t *r_rendererInUse;

void Sys_TempPriorityAtLeastNormalBegin(TempPriority *priority);
void Sys_TempPriorityEnd(TempPriority *priority);

// gfx_d3d/r_state_vertex.cpp in the PS4 server's MAP
IW6_STATIC const stream_dest_info_t s_streamDestInfo[] IW6_AT("", "s_streamDestInfo");
IW6_STATIC const char *const s_vertexSemanticNames[] IW6_AT("", "s_vertexSemanticNames");
// Black Ops' s_streamSourceInfo: per vertex declaration type, where each stream source is
IW6_STATIC const GfxVertexDeclSources s_streamSourceInfo[VERTEXDECL_TYPE_COUNT] IW6_AT("", "s_streamSourceInfo");

// ---- shaders --------------------------------------------------------------------------------------------------

#include "vk_engine.h"

// Store 14063AC20 (gfx_d3d/r_material.cpp in the PS4 MAP)
void Load_CreateComputeShader(unsigned char **data, ComputeShader *shader)
{
	if (!*data)
	{
		shader->cs = (ID3D11ComputeShader *)*data;
		return;
	}
	VkCreateShader(GFXVK_CS, (const void *)*data, (unsigned long long)shader->loadDef.programSize, (void **)(&shader->cs));
}

// Store 14063AD10 (gfx_d3d/r_material.cpp in the PS4 MAP)
void Load_CreateMaterialDomainShader(unsigned char **data, MaterialDomainShader *shader)
{
	if (*data && r_loadForRenderer->current.enabled &&
	    shader->prog.loadDef.loadForRenderer == r_rendererInUse->current.integer)
	{
		VkCreateShader(GFXVK_DS, (const void *)*data, (unsigned long long)shader->prog.loadDef.programSize, (void **)(&shader->prog.ds));
		return;
	}
	shader->prog.ds = nullptr;
}

// Store 14063AD70 (gfx_d3d/r_material.cpp in the PS4 MAP)
void Load_CreateMaterialHullShader(unsigned char **data, MaterialHullShader *shader)
{
	if (*data && r_loadForRenderer->current.enabled &&
	    shader->prog.loadDef.loadForRenderer == r_rendererInUse->current.integer)
	{
		VkCreateShader(GFXVK_HS, (const void *)*data, (unsigned long long)shader->prog.loadDef.programSize, (void **)(&shader->prog.hs));
		return;
	}
	shader->prog.hs = nullptr;
}

// Store 14063ADD0 (gfx_d3d/r_material.cpp in the PS4 MAP)
void Load_CreateMaterialPixelShader(unsigned char **data, MaterialPixelShader *shader)
{
	if (*data && r_loadForRenderer->current.enabled &&
	    shader->prog.loadDef.loadForRenderer == r_rendererInUse->current.integer)
	{
		TempPriority priority;
		Sys_TempPriorityAtLeastNormalBegin(&priority);
		VkCreateShader(GFXVK_PS, (const void *)*data, (unsigned long long)shader->prog.loadDef.programSize, (void **)(&shader->prog.ps));
		Sys_TempPriorityEnd(&priority);
		return;
	}
	shader->prog.ps = nullptr;
}

// Store 14063AE60 (gfx_d3d/r_material.cpp in the PS4 MAP)
void Load_CreateMaterialVertexShader(unsigned char **data, MaterialVertexShader *shader)
{
	if (*data && r_loadForRenderer->current.enabled &&
	    shader->prog.loadDef.loadForRenderer == r_rendererInUse->current.integer)
	{
		TempPriority priority;
		Sys_TempPriorityAtLeastNormalBegin(&priority);
		VkCreateShader(GFXVK_VS, (const void *)*data, (unsigned long long)shader->prog.loadDef.programSize, (void **)(&shader->prog.vs));
		Sys_TempPriorityEnd(&priority);
		return;
	}
	shader->prog.vs = nullptr;
}

// Store 14063BA50: the asset reload callbacks (Material_Reload*, gfx_d3d/r_material.cpp in the PS4 MAP) create the
// shader again from its own load definition.
void Material_ReloadComputeShader(XAssetHeader header, void *data)
{
	ComputeShader *shader = header.computeShader;
	if (!shader->loadDef.program)
	{
		shader->cs = (ID3D11ComputeShader *)shader->loadDef.program;
		return;
	}
	VkCreateShader(GFXVK_CS, (const void *)shader->loadDef.program, (unsigned long long)shader->loadDef.programSize, (void **)(&shader->cs));
}

// Store 14063BAA0
void Material_ReloadDomainShader(XAssetHeader header, void *data)
{
	MaterialDomainShader *shader = header.domainShader;
	if (shader->prog.loadDef.program && r_loadForRenderer->current.enabled &&
	    shader->prog.loadDef.loadForRenderer == r_rendererInUse->current.integer)
	{
		VkCreateShader(GFXVK_DS, (const void *)shader->prog.loadDef.program, (unsigned long long)shader->prog.loadDef.programSize, (void **)(&shader->prog.ds));
		return;
	}
	shader->prog.ds = nullptr;
}

// Store 14063BB10
void Material_ReloadHullShader(XAssetHeader header, void *data)
{
	MaterialHullShader *shader = header.hullShader;
	if (shader->prog.loadDef.program && r_loadForRenderer->current.enabled &&
	    shader->prog.loadDef.loadForRenderer == r_rendererInUse->current.integer)
	{
		VkCreateShader(GFXVK_HS, (const void *)shader->prog.loadDef.program, (unsigned long long)shader->prog.loadDef.programSize, (void **)(&shader->prog.hs));
		return;
	}
	shader->prog.hs = nullptr;
}

// Store 14063BB80
void Material_ReloadPixelShader(XAssetHeader header, void *data)
{
	MaterialPixelShader *shader = header.pixelShader;
	if (shader->prog.loadDef.program && r_loadForRenderer->current.enabled &&
	    shader->prog.loadDef.loadForRenderer == r_rendererInUse->current.integer)
	{
		TempPriority priority;
		Sys_TempPriorityAtLeastNormalBegin(&priority);
		VkCreateShader(GFXVK_PS, (const void *)shader->prog.loadDef.program, (unsigned long long)shader->prog.loadDef.programSize, (void **)(&shader->prog.ps));
		Sys_TempPriorityEnd(&priority);
		return;
	}
	shader->prog.ps = nullptr;
}

// Store 14063BC10
void Material_ReloadVertexShader(XAssetHeader header, void *data)
{
	MaterialVertexShader *shader = header.vertexShader;
	if (shader->prog.loadDef.program && r_loadForRenderer->current.enabled &&
	    shader->prog.loadDef.loadForRenderer == r_rendererInUse->current.integer)
	{
		TempPriority priority;
		Sys_TempPriorityAtLeastNormalBegin(&priority);
		VkCreateShader(GFXVK_VS, (const void *)shader->prog.loadDef.program, (unsigned long long)shader->prog.loadDef.programSize, (void **)(&shader->prog.vs));
		Sys_TempPriorityEnd(&priority);
		return;
	}
	shader->prog.vs = nullptr;
}

// ---- input layouts --------------------------------------------------------------------------------------------

// Store 140665180 (Black Ops' Material_BuildVertexDecl, gfx_d3d/r_material.cpp): the input layout that feeds a
// vertex shader from one vertex declaration type. Elements are kept sorted by input slot (insertion sort); NULL
// when the type lacks one of the routed sources.
ID3D11InputLayout *Material_BuildVertexDecl(const MaterialStreamRouting *routingData, unsigned int streamCount,
                                            const GfxVertexDeclSources *sourceTable, const MaterialVertexShader *vs)
{
	D3D11_INPUT_ELEMENT_DESC elemTable[257];
	ID3D11InputLayout *decl = nullptr;
	int elemIndex = 0;

	for (; streamCount; streamCount--, routingData++)
	{
		const stream_source_info_t *sourceInfo = &sourceTable->source[routingData->source];
		if (sourceInfo->Stream == 0xFF)
			return nullptr;
		const stream_dest_info_t *destInfo = &s_streamDestInfo[routingData->dest];
		int elemIndexInsert = elemIndex;
		while (elemIndexInsert > 0 && elemTable[elemIndexInsert - 1].InputSlot > sourceInfo->Stream)
		{
			elemTable[elemIndexInsert] = elemTable[elemIndexInsert - 1];
			elemIndexInsert--;
		}
		elemIndex++;
		elemTable[elemIndexInsert].SemanticName = s_vertexSemanticNames[destInfo->semanticNameIndex];
		elemTable[elemIndexInsert].SemanticIndex = destInfo->semanticIndex;
		elemTable[elemIndexInsert].Format = sourceInfo->Format;
		elemTable[elemIndexInsert].InputSlot = sourceInfo->Stream;
		elemTable[elemIndexInsert].AlignedByteOffset = sourceInfo->Offset;
		elemTable[elemIndexInsert].InputSlotClass = 0;
		elemTable[elemIndexInsert].InstanceDataStepRate = 0;
	}
	VkCreateInputLayout((const D3D11_INPUT_ELEMENT_DESC *)elemTable, (unsigned int)elemIndex, (const void *)vs->prog.loadDef.program, (unsigned long long)vs->prog.loadDef.programSize, &decl);
	return decl;
}
#endif
