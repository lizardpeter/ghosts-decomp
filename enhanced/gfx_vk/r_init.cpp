// enhanced/gfx_vk/r_init.cpp: gfx_d3d/r_init.cpp's device-layer functions for the Vulkan renderer (docs/vulkan.md,
// "The Vulkan build"). Each is the faithful function (src/gfx_d3d/r_init.cpp, with its notes) with what it asked of
// Direct3D done through the renderer instead (vk_engine.h); the engine-side work is unchanged. Vulkan build only.
#if defined(IW6_VULKAN)
#include <windows.h>

#include <iw6_static.h>

#include "client/client.h"
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_buffers.h"
#include "gfx_d3d/r_init.h"
#include "gfx_d3d/r_state_d3d11.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#define IW6_SOURCE "gfx_d3d/r_init.cpp"

// File statics (PS4 PDB names): the swap frame counters and the swap fences
IW6_STATIC volatile long g_frontEndSwapFrame IW6_AT("", "g_frontEndSwapFrame");
IW6_STATIC volatile int g_gpuSubmitSwapFrame IW6_AT("", "g_gpuSubmitSwapFrame");
IW6_STATIC ID3D11Query *g_gpuSwapFence[8] IW6_AT("", "g_gpuSwapFence");

// ---- Win32 (imports of the Store build) ----
typedef struct HMONITOR__ *HMONITOR;
typedef struct HDC__ *HDC;

struct MONITORINFO
{
	unsigned int cbSize;
	RECT rcMonitor;
	RECT rcWork;
	unsigned int dwFlags;
};

#define MONITOR_DEFAULTTOPRIMARY 1
#define MONITOR_DEFAULTTONEAREST 2
#define SPI_GETWORKAREA 0x30
#define SM_CXSCREEN 0
#define SM_CYSCREEN 1
#define SM_REMOTESESSION 0x1000

#define DXGI_ERROR_NOT_CURRENTLY_AVAILABLE ((HRESULT)0x887A0022)
#define DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE 1
#define DXGI_MODE_SCALING_CENTERED 1

extern "C" {
typedef BOOL (*MONITORENUMPROC)(HMONITOR, HDC, RECT *, LPARAM);
BOOL EnumDisplayMonitors(HDC hdc, const RECT *lprcClip, MONITORENUMPROC lpfnEnum, LPARAM dwData);
HMONITOR MonitorFromPoint(POINT pt, unsigned int dwFlags);
BOOL GetMonitorInfoA(HMONITOR hMonitor, MONITORINFO *lpmi);
BOOL SystemParametersInfoA(unsigned int uiAction, unsigned int uiParam, void *pvParam, unsigned int fWinIni);
int GetSystemMetrics(int nIndex);
void *CreateMutexA(void *lpMutexAttributes, BOOL bInitialOwner, const char *lpName);
// CRT: qsort is imported; sscanf and sprintf are the UCRT's inline wrappers compiled into the exe
void qsort(void *base, unsigned long long num, unsigned long long width, int (*compare)(const void *, const void *));
int sscanf(const char *buffer, const char *format, ...);
int sprintf(char *buffer, const char *format, ...);
void *memset(void *dst, int value, unsigned long long n);
double floor(double x);
const char *va(const char *format, ...);
}

// ---- elsewhere in the game ----
extern const dvar_t *r_displayMode;     // 0 = fullscreen, 1 = windowed without border, 2 = windowed
extern const dvar_t *r_monitor;         // "Index of the monitor to use in a multi monitor system"
extern const dvar_t *vid_xpos;
extern const dvar_t *vid_ypos;
extern const dvar_t *r_rendererInUse;
extern const dvar_t *r_amdGPU;
extern const dvar_t *r_multiGPU;
extern const dvar_t *r_mode;
extern const dvar_t *r_displayRefresh;

extern int unk_14A346B40;  // a resolution index R_EnumDisplayModes takes as r_mode's default (name unknown)

void Dvar_SetBool(const dvar_t *dvar, bool value);
const dvar_t *Dvar_RegisterEnum(const char *dvarName, const char *const valueList[], int defaultIndex,
                                unsigned int flags, const char *description);
void Sys_DirectXFatalError();
bool Sys_IsMainThread();
bool R_IsReallyNvidiaGPU();                       // gfx_d3d/r_dvars.cpp
int sub_140623E30(GfxAAMode aaMode);              // gfx_d3d/r_dvars.cpp?: the MSAA sample count of an r_aaMode
void sub_1401B0030();                             // clears dx+0x7D70 (name unknown)
bool sub_140631850(IDXGIAdapter *adapter);        // AMD CrossFire: more than one GPU behind the adapter (AGS)
void R_WaitFrontendWorkerCmds();
void R_UnlockSkinnedCache();
int R_PopRemoteScreenUpdate();
void R_SyncRenderThread();
void R_PushRemoteScreenUpdate(int remoteScreenUpdateNesting);
struct GfxCmdBufPrimState;
void R_ClearAllStreamSources(GfxCmdBufPrimState *primState);
struct GfxCmdBufState;
extern GfxCmdBufState gfxCmdBufState;             // its primitive state (prim) comes first

struct NV_GET_CURRENT_SLI_STATE
{
	unsigned int version;
	unsigned int maxNumAFRGroups;
	unsigned int numAFRGroups;
	// the rest is not read
};
extern "C" int NvAPI_D3D_GetCurrentSLIState(void *pDevice, NV_GET_CURRENT_SLI_STATE *pSliState);

extern bool unk_14A37D580;  // set when the device is created (name unknown)
#define WM_USER 0x0400
#define SW_SHOW 5

extern "C" {
BOOL IsWindow(HWND hWnd);
BOOL DestroyWindow(HWND hWnd);
BOOL CloseHandle(void *hObject);
BOOL AdjustWindowRectEx(RECT *lpRect, unsigned int dwStyle, BOOL bMenu, unsigned int dwExStyle);
HINSTANCE GetModuleHandleA(const char *lpModuleName);
HWND CreateWindowExA(unsigned int dwExStyle, const char *lpClassName, const char *lpWindowName, unsigned int dwStyle,
                     int X, int Y, int nWidth, int nHeight, HWND hWndParent, void *hMenu, HINSTANCE hInstance,
                     void *lpParam);
BOOL ShowWindow(HWND hWnd, int nCmdShow);
long _InterlockedCompareExchange(long volatile *destination, long exchange, long comparand);
}

// R_RecoverLostDevice and R_ResetDevice (callees as in the PS4 server's)
void DB_SyncXAssets();
void DB_BeginRecoverLostDevice();
void DB_EndRecoverLostDevice();
void R_Cinematic_BeginLostDevice();
void R_Cinematic_EndLostDevice();
void R_ResetModelLighting();
void R_ReleaseLostImages();
void R_ReloadLostImages();
void Material_ReleaseAll();
void Material_ReloadAll();
void R_ReleaseWorld(int);
void R_ReloadWorld();
unsigned int R_GetGlobalMultisampleCount();
const char *R_ErrorDescription(HRESULT hr);
bool R_CreateForInitOrReset(int reset);
void R_AcquireGpuFenceLock();
void R_FinishGpuFence();
void R_InsertGpuFence();
void R_ReleaseGpuFenceLock();

struct GfxCmdBufSourceState;
struct GfxCmdBufInput;
struct GfxCmdBufContext
{
	GfxCmdBufSourceState *source;
	GfxCmdBufState *state;
};
extern GfxCmdBufSourceState gfxCmdBufSourceState;
extern GfxCmdBufInput gfxCmdBufInput;
extern const GfxCmdBufContext gfxCmdBufContext;  // {&gfxCmdBufSourceState, &gfxCmdBufState}
void R_InitCmdBufSourceState(GfxCmdBufSourceState *source, const GfxCmdBufInput *input, unsigned int cameraView);
void R_InitCmdBufState(GfxCmdBufState *state);
void RB_InitSceneViewport();
void R_SetRenderTargetSize(GfxCmdBufSourceState *source, GfxRenderTargetId newTargetId);
void R_SetRenderTarget(GfxCmdBufContext context, GfxRenderTargetId newTargetId);

extern unsigned int unk_14A37CD6C;  // passed where the PS4's R_ResetDevice passes rg.frontEndFrameCount
extern volatile long g_gpuSwapFrame;
extern bool g_allocateMinimalResources;

struct GfxAssets
{
	ID3D11Query *pixelCountQuery;
};
extern GfxAssets gfxAssets;

// R_CreateForInitOrReset: D3D11_BUFFER_DESC is in gfx_d3d/r_dxgi.h
struct D3D11_SUBRESOURCE_DATA;
HRESULT R_CreateBufferInternal(const D3D11_BUFFER_DESC *desc, const D3D11_SUBRESOURCE_DATA *initialData,
                               ID3D11Buffer **buffer);
void R_BuildSubDomainRangeConstantBuffers();
void R_SetupPrecompiledConstantBuffer();
void R_InitDefaultDepthImage();
void R_InitDaltonize();
void sub_14068EAE0();  // the matcher's R_InitRandomRotationTexture(GfxImage *); the Store's takes no argument
void sub_1401B6130();
void sub_140640510();
void sub_1406310F0();
void sub_1406508E0();
void sub_14068C300();
void sub_14063EBD0();
void sub_1401B1400();
void R_CreateDynamicBuffers();
void R_CreateParticleCloudBuffer();
void sub_14068BC80();
void sub_14068D600();
void sub_1401AAEF0();
void sub_1401AB1C0();

// R_CreateGameWindow
extern const dvar_t *com_wideScreen;              // "wideScreen"
extern const dvar_t *r_smp_worker_thread[9];
void Dvar_ClearModified(const dvar_t *dvar);
void sub_14046F6D0(unsigned int thread);          // resumes thread `thread` (ResumeThread)
void sub_140673FE0();
void sub_140631540();
void sub_1406038A0();
void sub_14068F530();
void sub_140655D70();
void sub_14062C100();
void sub_14063B250();
void sub_14066A360();
void sub_140634CD0();
void sub_1406294D0();
void sub_1406466E0();
void sub_140550190();
void sub_140632660();                             // this file

// R_InitRenderBuffers (Store layouts: GfxVertexBufferState, gfx_d3d/r_buffers.h, is 0x30 bytes, the servers' 0x18)

struct GfxMeshData
{
	unsigned int indexCount;
	unsigned int totalIndexCount;
	ID3D11Buffer *ib;
	unsigned short *indices;
	GfxVertexBufferState vb;
	unsigned int vertSize;
};

struct GfxQuadMeshData
{
	float x;
	float y;
	float width;
	float height;
	GfxMeshData meshData;
};

struct GfxMeshGlobals
{
	GfxQuadMeshData fullSceneViewMesh[6];
	GfxQuadMeshData spotShadowViewMeshSmall;
	GfxQuadMeshData spotShadowViewMeshLarge;
	GfxMeshData spotShadowBatchedQuadMesh[6][4];
	GfxMeshData sunShadowBatchedQuadMesh[6][2][9];
	GfxQuadMeshData sunShadowCacheQuadMesh[6][2][9];
};

// A compute command buffer (name unknown): sub_1401ACD10 sets it up
struct GfxComputeCmdBuf
{
	void *data;
	unsigned int size;
	unsigned int used;
	unsigned int unk10;
};

// The part of each of the two back-end data sets that R_InitRenderBuffers sets up (names unknown; the servers'
// GfxBackEndData has mesh[6] the same way)
struct GfxBackEndDynamicData
{
	GfxMeshData mesh[6];                        // 0x000
	char unk_1E0[0x370 - 0x1E0];
	GfxComputeCmdBuf computeCmdBuf;             // 0x370
	char unk_388[0x390 - 0x388];
	ID3D11DeviceContext *computeContext;        // 0x390
	unsigned long long unk_398;                 // 0x398: cleared by R_ShutdownRenderBuffers
	char unk_3A0[0x550 - 0x3A0];
	struct
	{
		ID3D11DeviceContext *context;
		char unk_08[0x10];
	} workerContexts[65];                       // 0x550: deferred contexts
	char unk_B68[0x645080 - 0xB68];
};

// The flare surface lists (name unknown; the servers have s_flareSurfList[1].flareMesh)
struct GfxFlareSurfList
{
	GfxMeshData flareMesh;
	char unk_50[0x4858 - 0x50];
};

extern GfxMeshGlobals gfxMeshGlob;
extern GfxBackEndDynamicData unk_14A4FEAE0[2];
extern GfxFlareSurfList unk_14B076500[2];
void *R_AllocDynamicIndexBuffer(ID3D11Buffer **ib, int sizeInBytes, const char *name);
void R_InitDynamicVertexBufferState(GfxVertexBufferState *vb, int bytes, bool dynamic);
void R_AssignNullBuffer(ID3D11Buffer **buffer);
void R_SetQuadMesh(GfxQuadMeshData *quadMesh, float x, float y, float width, float height, float s0, float t0,
                   float s1, float t1, unsigned int color);
void R_InitBatchedQuadMesh(GfxMeshData *mesh, int quadCount);
void *sub_14066A480(unsigned int size, const char *name);  // jumps to Z_VirtualAllocInternal(size)
void sub_14066A630(void *ptr);                     // jumps to VirtualFree(ptr, 0, MEM_RELEASE)
void R_DestroyDynamicVertexBufferState(GfxVertexBufferState *vb);
void sub_1401ACD10(GfxComputeCmdBuf *cmdBuf, void *data, unsigned int size);

// R_ReleaseForShutdownOrReset
HRESULT R_ReleaseBuffer(ID3D11Buffer *buffer);
void R_ShutdownSubDomainRangeConstantBuffers();
void sub_1401B0000(ID3D11Buffer *buffer);        // takes the buffer's size off the tracked buffer memory
void sub_1401B7160();
void sub_140640830();
void R_ShutdownZoneState(unsigned char zone);    // this file
void sub_1401AB230();
void R_ShutdownRenderTargets();                   // gfx_d3d/r_rendertarget.cpp
void sub_14063F200();
void sub_1401B1390();
void sub_14062C5C0();
void R_ShutdownDaltonize();  // gfx_d3d/rb_daltonize.cpp
void sub_14068F3B0();
void sub_1401B7F00();
void R_DestroyDynamicBuffers();
void R_DestroyParticleCloudBuffer();
void R_ShutdownRenderBuffers();
void sub_14068DB60();
void RB_FreeOcclusionQueries();
void sub_140663EA0();
void sub_140663EB0();
void sub_140663D60();

// R_Shutdown
enum DBSyncMode : int
{
	DB_LOAD_ASYNC_FORCE_FREE = 3,
};
struct XZoneInfo
{
	const char *name;
	int allocFlags;
	int freeFlags;
};
extern const dvar_t *r_nvidiaGPU;
extern const dvar_t *r_nvidiaGPUCount;
extern bool unk_14A37D581;
extern void *unk_14A34B558;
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
void DB_LoadXAssets(XZoneInfo *zoneInfo, unsigned int zoneCount, DBSyncMode syncMode);
void DB_ShutdownXAssets();
void sub_1401AAE90();
void sub_140683F70();
void sub_140634FC0();
void sub_140600CB0(int isRestart);
void R_ReleaseStaticConstantBuffers();
void R_ReleaseSModelVertexLighting();
void sub_140316750();
void sub_14018F210();
void sub_140460B90();
void sub_140603D50();
void sub_14064D7E0();
void sub_14062EB40();
void sub_140605130();

// RB_SwapBuffers
struct ID3D11RenderTargetView;
extern const dvar_t *r_vsync;
extern int unk_14A37D568;
extern ID3D11RenderTargetView *unk_14B07F658;  // the frame buffer's render target view (set by 14064F420)
extern int unk_149D62D6C;                       // set by the window procedure on WM_ACTIVATE/WM_ACTIVATEAPP
extern ID3D11Query *unk_14A385398;              // the swap fence of the frame
extern int *unk_14A107B60;
bool sub_1406968F0();
void sub_1406967E0(ID3D11DeviceContext *context, ID3D11RenderTargetView *view);
void sub_140696900(ID3D11DeviceContext *context, ID3D11RenderTargetView *view);
void Sys_LoadingKeepAlive();

// R_ErrorDescription, R_ComErrorCleanup
extern "C" {
unsigned int FormatMessageA(unsigned int dwFlags, const void *lpSource, unsigned int dwMessageId,
                            unsigned int dwLanguageId, char *lpBuffer, unsigned int nSize, void *Arguments);
void *LocalFree(void *hMem);
}
#define FORMAT_MESSAGE_ALLOCATE_BUFFER 0x100
#define FORMAT_MESSAGE_IGNORE_INSERTS 0x200
#define FORMAT_MESSAGE_FROM_SYSTEM 0x1000
#define MAKELANGID(primary, sub) (((sub) << 10) | (primary))
#define LANG_NEUTRAL 0
#define SUBLANG_DEFAULT 1
void I_strncpyz(char *dest, const char *src, int destsize);
int Com_sprintf(char *dest, int size, const char *fmt, ...);
struct GfxBackEndData;
extern GfxBackEndData *frontEndDataOut;
void CG_HudLighting_ComErrorCleanup();
void RB_SetUploadShaderFastMode(int fastMode);
void R_AbortRenderCommands();

// ---- this file ----

#include "r_fullscreen.h"
#include "vk_engine.h"

// Store 140631810 (lineage: Black Ops' R_MonitorEnumCallback, r_init.cpp:1676): finds the monitor of a given index
struct GfxMonitorByIndex
{
	int index;
	HMONITOR monitor;
};
BOOL R_MonitorEnumCallback(HMONITOR monitorHandle, HDC hdc, RECT *rect, LPARAM userData);
BOOL sub_140631830(HMONITOR monitorHandle, HDC hdc, RECT *rect, LPARAM userData);
void R_FlushSwap();
void sub_14062EC80(ID3D11Query *fence);

// Store 14062EEF0 (lineage: Black Ops' R_ChooseAdapter with R_ChooseMonitor, r_init.cpp:1690-1713). Creates the
// DXGI factory, then picks the monitor: in fullscreen the r_monitor'th one, else (or when there is no such monitor)
// the one at vid_xpos/vid_ypos, after moving the window into the work area. The adapter is the first one with an
// output on that monitor; failing that, the first adapter that supports feature level 11_0, with its first output.
// Vulkan: the same, through DXGI, which is how Windows lists adapters and displays; only the feature level probe
// (D3D11CreateDevice on each adapter) is gone, so every adapter counts. GfxVk_Init picks the Vulkan device.
void R_ChooseAdapter()
{
	bool foundAdapter;
	IDXGIAdapter *adapter;
	IDXGIOutput *output;
	HMONITOR monitor;
	unsigned int adapterIndex;
	unsigned int outputIndex;
	D3D_FEATURE_LEVEL featureLevel;
	DXGI_OUTPUT_DESC outputDesc;

	CreateDXGIFactory(IID_IDXGIFactory, (void **)&dx.dxgiFactory);
	foundAdapter = false;
	adapter = nullptr;
	dx.dxgiAdapter = nullptr;
	dx.adapterIndex = 0;
	dx.dxgiOutput = nullptr;
	monitor = nullptr;
	if (r_displayMode->current.integer == GFX_DISPLAY_MODE_FULLSCREEN)
	{
		GfxMonitorByIndex enumData;
		enumData.index = r_monitor->current.integer;
		enumData.monitor = nullptr;
		EnumDisplayMonitors(nullptr, nullptr, R_MonitorEnumCallback, (LPARAM)&enumData);
		monitor = enumData.monitor;
	}
	if (!monitor)
	{
		POINT pos;
		POINT corner;
		RECT workArea;
		MONITORINFO mi;
		bool moved;

		pos.x = Dvar_GetInt("vid_xpos");
		pos.y = Dvar_GetInt("vid_ypos");
		corner.x = pos.x + 32;
		corner.y = pos.y + 32;
		monitor = MonitorFromPoint(corner, MONITOR_DEFAULTTONEAREST);
		mi.cbSize = sizeof(mi);
		mi.rcMonitor.left = 0;
		mi.rcMonitor.top = 0;
		mi.rcMonitor.right = 0;
		mi.rcMonitor.bottom = 0;
		mi.rcWork.left = 0;
		mi.rcWork.top = 0;
		mi.rcWork.right = 0;
		mi.rcWork.bottom = 0;
		mi.dwFlags = 0;
		if (monitor && GetMonitorInfoA(monitor, &mi))
			workArea = mi.rcWork;
		else
			SystemParametersInfoA(SPI_GETWORKAREA, 0, &workArea, 0);
		moved = false;
		if (pos.x < workArea.left)
		{
			moved = true;
			pos.x = workArea.left;
		}
		if (pos.y < workArea.top)
		{
			moved = true;
			pos.y = workArea.top;
		}
		if (pos.x + 32 > workArea.right || pos.y + 32 > workArea.bottom)
		{
			pos.x = workArea.left;
			pos.y = workArea.top;
			moved = true;
		}
		if (moved)
		{
			Dvar_SetInt(vid_xpos, pos.x);
			Dvar_SetInt(vid_ypos, pos.y);
		}
		GfxMonitorByIndex findData;
		findData.monitor = MonitorFromPoint(pos, MONITOR_DEFAULTTOPRIMARY);
		findData.index = 0;
		EnumDisplayMonitors(nullptr, nullptr, sub_140631830, (LPARAM)&findData);
		Dvar_SetInt(r_monitor, findData.index);
		monitor = MonitorFromPoint(pos, MONITOR_DEFAULTTOPRIMARY);
	}
	adapterIndex = 0;
	if (ComCall<HRESULT>(dx.dxgiFactory, FACTORY_EnumAdapters, 0u, &adapter) != DXGI_ERROR_NOT_FOUND)
	{
		do
		{
			featureLevel = D3D_FEATURE_LEVEL_11_0;  // Vulkan: no Direct3D device to probe (see above)
			if (true)
			{
				if (featureLevel >= D3D_FEATURE_LEVEL_11_0)
				{
					if (!dx.dxgiAdapter)
					{
						foundAdapter = true;
						dx.dxgiAdapter = adapter;
						dx.adapterIndex = adapterIndex;
					}
					output = nullptr;
					outputIndex = 0;
					if (ComCall<HRESULT>(adapter, ADAPTER_EnumOutputs, 0u, &output) != DXGI_ERROR_NOT_FOUND)
					{
						do
						{
							if (!dx.dxgiOutput)
								dx.dxgiOutput = output;
							ComCall<HRESULT>(output, OUTPUT_GetDesc, &outputDesc);
							if (outputDesc.Monitor == monitor)
							{
								if (dx.dxgiOutput != output)
									ComCall<unsigned long>(dx.dxgiOutput, UNK_Release);
								if (dx.dxgiAdapter != adapter)
									ComCall<unsigned long>(dx.dxgiAdapter, UNK_Release);
								dx.dxgiAdapter = adapter;
								dx.dxgiOutput = output;
								dx.adapterIndex = adapterIndex;
								return;
							}
							if (dx.dxgiOutput != output)
								ComCall<unsigned long>(output, UNK_Release);
							++outputIndex;
						} while (ComCall<HRESULT>(adapter, ADAPTER_EnumOutputs, outputIndex, &output) !=
						         DXGI_ERROR_NOT_FOUND);
					}
					if (dx.dxgiAdapter != adapter)
						ComCall<unsigned long>(adapter, UNK_Release);
				}
				else
				{
					ComCall<unsigned long>(adapter, UNK_Release);
				}
			}
			++adapterIndex;
		} while (ComCall<HRESULT>(dx.dxgiFactory, FACTORY_EnumAdapters, adapterIndex, &adapter) !=
		         DXGI_ERROR_NOT_FOUND);
		if (foundAdapter)
			return;
	}
	Sys_DirectXFatalError();
}

// Black Ops' R_SetD3DPresentParameters (r_init.cpp:388), inlined in the Store build (R_CreateDevice, R_ResetDevice):
// the swap chain of a window. Two R8G8B8A8 buffers, no MSAA (the multisampled targets are separate), windowed (the
// fullscreen state is switched later with SetFullscreenState), DXGI_SWAP_EFFECT_DISCARD, mode switches allowed.
static void R_SetD3DPresentParameters(DXGI_SWAP_CHAIN_DESC *swapChainDesc, const GfxWindowParms *wndParms)
{
	swapChainDesc->BufferDesc.Width = wndParms->displayWidth;
	swapChainDesc->BufferDesc.Height = wndParms->displayHeight;
	swapChainDesc->BufferDesc.RefreshRate.Numerator = wndParms->hz.Numerator;
	swapChainDesc->BufferDesc.RefreshRate.Denominator = wndParms->hz.Denominator;
	swapChainDesc->BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	swapChainDesc->BufferDesc.ScanlineOrdering = 0;
	swapChainDesc->BufferDesc.Scaling = 0;
	swapChainDesc->SampleDesc.Count = 1;
	swapChainDesc->SampleDesc.Quality = 0;
	swapChainDesc->BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	swapChainDesc->BufferCount = 2;
	swapChainDesc->OutputWindow = wndParms->hwnd;
	swapChainDesc->Windowed = 1;
	swapChainDesc->SwapEffect = 0;
	swapChainDesc->Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
}
// ---- Frame pacing between the front end, the back end and the GPU (docs/frame.md) ----
//
// g_frontEndSwapFrame counts the frames the front end registered for presenting (R_RegisterRenderFrame),
// g_gpuSubmitSwapFrame the frames the back end presented (sub_14062EC80, after RB_SwapBuffers' Present), and
// g_gpuSwapFrame the frames the GPU is known to have finished. The shipped build never reads the swap fences it stores in
// g_gpuSwapFence: every check below moves g_gpuSwapFrame straight up to g_gpuSubmitSwapFrame (the PS4 server has the
// same loops), so "finished on the GPU" means "Present returned". The GPU's own queue is bounded only by DXGI.

IW6_STATIC volatile long s_beginSmpFrameTime IW6_AT("", "s_beginSmpFrameTime");          // when the last present began
IW6_STATIC volatile long s_prevBeginSmpFrameTime IW6_AT("", "s_prevBeginSmpFrameTime");  // the one before
IW6_STATIC volatile int s_beginSmpFrameTimeValid IW6_AT("", "s_beginSmpFrameTimeValid");  // 0 while a present is under way
IW6_STATIC volatile long s_renderCompleteTime IW6_AT("", "s_renderCompleteTime");        // when the last present returned
IW6_STATIC int g_gpuFrameWait IW6_AT("", "g_gpuFrameWait");  // frames the front end may run ahead of the presents
IW6_STATIC int g_waitRendererTime IW6_AT("", "g_waitRendererTime");      // R_SyncGpu's end time
IW6_STATIC int s_gpuStartCatchUpTime IW6_AT("", "s_gpuStartCatchUpTime");  // while R_SyncGpu waits for the back end
IW6_STATIC int s_gpuEndCatchUpTime IW6_AT("", "s_gpuEndCatchUpTime");

extern int g_maxFpsWaitTime;          // gfx_d3d/r_init.cpp: the rest of com_maxfps' frame time (Com_Frame sets it)
extern double msecPerRawTimerTick;    // qcommon/timing.cpp
extern int unk_14B2C59A0;             // a sound update is due (set by 14065BE30; name unknown)
void sub_140316AD0(int unused);       // client_mp: updates the sound system unless it is already updating (name unknown)
int Sys_Milliseconds();
int sub_14046F5C0();                  // qcommon/threads.cpp: the render thread has fewer than two frames to finish
void Sys_Sleep(int msec);
void R_ProcessWorkerCmdsWithTimeout(int (*isDone)(), int timeout);
extern "C" long _InterlockedIncrement(long volatile *addend);
extern "C" long _InterlockedExchange(long volatile *target, long value);
extern "C" unsigned long long __rdtsc();

// One millisecond of the time-stamp counter, the deadline R_SyncGpu gives its work callback
static unsigned long long R_SyncGpuDeadline()
{
	const unsigned long long now = __rdtsc();
	return now + (unsigned long long)(1.0 / msecPerRawTimerTick);
}

// PS4 PDB R_ResetDevice (gfx_d3d/r_init.cpp:7393), inlined into R_RecoverLostDevice in the Store build: releases
// everything that depends on the swap chain, creates a new swap chain for the window on the same device and recreates
// the resources. Vulkan: the renderer's swap chain is made again at the window's size (VkSwapChainRecreate); the
// window association has no Vulkan counterpart (the engine handles Alt+Enter itself)
static void R_ResetDevice()
{
	GfxWindowParms wndParms;
	DXGI_SWAP_CHAIN_DESC swapChainDesc;
	HRESULT hr;

	wndParms.hwnd = dx.windows[0].hwnd;
	wndParms.hz.Numerator = vidConfig.displayFrequency[0];
	wndParms.hz.Denominator = vidConfig.displayFrequency[1];
	wndParms.displayMode = (GfxDisplayMode)vidConfig.displayMode;
	wndParms.x = 0;
	wndParms.y = 0;
	wndParms.aspectRatioWindow = vidConfig.windowAspectRatio;
	wndParms.shadowTileResSmall = vidConfig.shadowTileResSmall;
	wndParms.shadowTileResLarge = vidConfig.shadowTileResLarge;
	wndParms.sceneWidth = vidConfig.sceneWidth;
	wndParms.sceneHeight = vidConfig.sceneHeight;
	wndParms.displayWidth = dx.windows[0].width;
	wndParms.displayHeight = dx.windows[0].height;
	wndParms.omitRTFlags = vidConfig.omitRTFlags;
	wndParms.letterbox4x3 = vidConfig.letterbox4x3;
	wndParms.aaSamples = R_GetGlobalMultisampleCount();
	R_SetD3DPresentParameters(&swapChainDesc, &wndParms);
	R_ReleaseForShutdownOrReset(unk_14A37CD6C, 1);
	hr = VkSwapChainRecreate((unsigned int)wndParms.displayWidth, (unsigned int)wndParms.displayHeight,
	                         (unsigned int)r_vsync->current.integer);
	dx.windows[0].swapChain = GfxVk_EngineSwapChain();
	if (hr < 0)
	{
		// the message is lost: Sys_DirectXFatalError takes none
		va("Couldn't reset a lost Vulkan device - the swap chain couldn't be made: %s", gfxVk.error);
		Sys_DirectXFatalError();
	}
	dx.deviceLost = false;
	if (!R_CreateForInitOrReset(1))
		Sys_DirectXFatalError();
	R_InitCmdBufSourceState(&gfxCmdBufSourceState, &gfxCmdBufInput, 0);
	R_InitCmdBufState(&gfxCmdBufState);
	RB_InitSceneViewport();
	R_SetRenderTargetSize(&gfxCmdBufSourceState, R_RENDERTARGET_FRAME_BUFFER);
	R_SetRenderTarget(gfxCmdBufContext, R_RENDERTARGET_FRAME_BUFFER);
}
// Store 140631A80 (PS4 PDB R_RecoverLostDevice, gfx_d3d/r_init.cpp:7525)
bool R_RecoverLostDevice()
{
	int remoteScreenUpdateNesting;

	remoteScreenUpdateNesting = R_PopRemoteScreenUpdate();
	R_SyncRenderThread();
	DB_SyncXAssets();
	R_SyncRenderThread();
	R_Cinematic_BeginLostDevice();
	DB_BeginRecoverLostDevice();
	R_ResetModelLighting();
	R_ReleaseLostImages();
	Material_ReleaseAll();
	R_ReleaseWorld(1);
	R_ResetDevice();
	R_ReloadWorld();
	Material_ReloadAll();
	R_ReloadLostImages();
	DB_EndRecoverLostDevice();
	R_Cinematic_EndLostDevice();
	R_PushRemoteScreenUpdate(remoteScreenUpdateNesting);
	R_FlushSwap();
	return true;
}

#define PCI_VENDOR_AMD 0x1002
#define PCI_VENDOR_AMD_ALT 0x1022
#define RENDERER_IN_USE_DX11 2

// tests/vulkan/engine_r_init.py relies on this offset
static_assert(__builtin_offsetof(GfxVkContext, properties) + __builtin_offsetof(VkPhysicalDeviceProperties, vendorID) ==
              0x30, "GfxVkContext::properties.vendorID");

// A call through a renderer object as if it were a Direct3D one (vk_objects.h): engine code that still talks to
// Direct3D, which the Vulkan build must not reach. Fatal, with what is needed to find the caller.
static void R_VkStrayCall(u32 slot, const void *object, const void *caller)
{
	Com_Error(ERR_FATAL, "Vulkan renderer: a Direct3D call (interface slot %u) on %p from %p, which the Vulkan build "
	                     "has no version of", slot, object, caller);
}

// Store 14062F420, Vulkan. The faithful one creates the Direct3D 11 device and immediate context on the chosen
// adapter, picks the MSAA sample count, makes the window's swap chain and checks for SLI / CrossFire. Here:
// - the Vulkan device and the window's swap chain (GfxVk_Init, at the display size; the game's default of no v-sync,
//   presenting immediately), and the immediate context's command list with the first frame begun; a renderer that
//   can't start is fatal, as a missing DX11 adapter is;
// - the engine's slots hold the renderer's objects (vk_renderer.h), and a stray Direct3D call on one is fatal;
// - the feature level is reported as 11_0, which the engine checks for;
// - no MSAA (dx.multiSampleType 0): GfxDevice has no multisampled targets yet;
// - r_amdGPU from the GPU's PCI vendor id as before; r_multiGPU off, since the Vulkan device uses one GPU;
// - the immediate context's mutex, the created flag and deviceLost as the faithful one sets them.
bool R_CreateDevice(const GfxWindowParms *wndParms)
{
	GfxVkInitParms parms = {};
	parms.window = wndParms->hwnd;
	parms.width = (u32)wndParms->displayWidth;
	parms.height = (u32)wndParms->displayHeight;
	parms.validation = false;
	parms.vsync = false;
	if (!GfxVk_Init(&parms) || !GfxVk_CreateImmediateContext())
		Com_Error(ERR_FATAL, "Couldn't start the Vulkan renderer: %s", gfxVk.error);
	gfxVkStrayCall = R_VkStrayCall;
	dx.d3d11device = GfxVk_EngineDevice();
	dx.d3d11FeatureLevel = D3D_FEATURE_LEVEL_11_0;
	dx.immediateContext = (ID3D11DeviceContext *)&gfxVkImmediateContext;
	sub_1401B0030();
	dx.multiSampleType = 0;
	dx.windows[0].swapChain = GfxVk_EngineSwapChain();
	Dvar_SetInt(r_rendererInUse, RENDERER_IN_USE_DX11);
	Dvar_SetInt(r_rendererInUse, 0);  // as the faithful one, which sets it twice
	if (gfxVk.properties.vendorID == PCI_VENDOR_AMD || gfxVk.properties.vendorID == PCI_VENDOR_AMD_ALT)
		Dvar_SetBool(r_amdGPU, true);
	dx.immediateContextMutex = CreateMutexA(nullptr, 0, nullptr);
	unk_14A37D580 = true;
	dx.deviceLost = false;
	Dvar_SetBool(r_multiGPU, false);
	return true;
}

// Store 14062F700 (lineage: Black Ops' R_CreateForInitOrReset, r_init.cpp:1265): the resources that depend on the
// device, created at start-up and again (reset != 0) after a lost device. Only the first creation makes the GPU
// fences (one flush fence and a ring of 32 swap fences) and the occlusion query.
bool R_CreateForInitOrReset(int reset)
{
	D3D11_BUFFER_DESC bufferDesc;
	ID3D11Buffer *buffer;
	D3D11_QUERY_DESC queryDesc;
	ID3D11Query *query;
	unsigned int fenceIndex;

	dx.constantBufferTables[0][0] = dx.defaultConstantBuffers[0];
	dx.constantBufferTables[1][0] = dx.defaultConstantBuffers[1];
	dx.constantBufferTables[2][0] = dx.defaultConstantBuffers[2];
	R_BuildSubDomainRangeConstantBuffers();
	sub_1401B6130();
	bufferDesc.ByteWidth = 0x2000;
	bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
	bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	bufferDesc.MiscFlags = 0;
	bufferDesc.StructureByteStride = 0;
	R_CreateBufferInternal(&bufferDesc, nullptr, &buffer);
	dx.smodelWorldMatrixConstantBuffer = buffer;
	bufferDesc.ByteWidth = 0x800;
	bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
	bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	bufferDesc.MiscFlags = 0;
	bufferDesc.StructureByteStride = 0;
	R_CreateBufferInternal(&bufferDesc, nullptr, &buffer);
	dx.smodelLightingOrAmbientConstantBuffer = buffer;
	sub_140640510();
	sub_1406310F0();
	dx.depthStencilStateTables[0] = dx.defaultDepthStencilStates;
	dx.blendStateTables[0] = dx.defaultBlendStates;
	sub_1406508E0();
	sub_14068C300();
	if (!g_allocateMinimalResources)
	{
		R_InitRenderBuffers();
		if (!reset)
		{
			sub_14063EBD0();
			sub_1401B1400();
		}
	}
	R_CreateDynamicBuffers();
	R_SetupPrecompiledConstantBuffer();
	R_InitDefaultDepthImage();
	R_InitDaltonize();
	sub_14068EAE0();
	if (!g_allocateMinimalResources)
		R_CreateParticleCloudBuffer();
	dx.flushGpuFenceIssued = false;
	if (!reset)
	{
		queryDesc.Query = D3D11_QUERY_EVENT;
		queryDesc.MiscFlags = 0;
		if (VkCreateQuery(&queryDesc, &dx.flushGpuFence) < 0)
			return false;
		dx.nextFence = 0;
		for (fenceIndex = 0; fenceIndex < 32; ++fenceIndex)
		{
			queryDesc.Query = D3D11_QUERY_EVENT;
			queryDesc.MiscFlags = 0;
			if (VkCreateQuery(&queryDesc, &dx.fencePool[fenceIndex]) < 0)
				return false;
		}
	}
	if (!g_allocateMinimalResources && !reset)
	{
		sub_14068BC80();
		sub_14068D600();
		queryDesc.Query = D3D11_QUERY_OCCLUSION;
		queryDesc.MiscFlags = 0;
		if (VkCreateQuery(&queryDesc, &query) < 0)
			query = nullptr;
		gfxAssets.pixelCountQuery = query;
		sub_1401AAEF0();
	}
	else
	{
		sub_1401AAEF0();
		if (reset)
			sub_1401AB1C0();
	}
	return true;
}

// The monitor a fullscreen window covers: r_monitor's, as R_ChooseAdapter picks it, else the primary one
static bool R_FullscreenRect(RECT *rc)
{
	GfxMonitorByIndex enumData;
	MONITORINFO mi = {};

	enumData.index = r_monitor->current.integer;
	enumData.monitor = nullptr;
	EnumDisplayMonitors(nullptr, nullptr, R_MonitorEnumCallback, (LPARAM)&enumData);
	if (!enumData.monitor)
	{
		const POINT origin = {0, 0};
		enumData.monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTONEAREST);
	}
	mi.cbSize = sizeof(mi);
	if (!enumData.monitor || !GetMonitorInfoA(enumData.monitor, &mi))
		return false;
	*rc = mi.rcMonitor;
	return true;
}

// Store 14062F930 (lineage: Black Ops' R_CreateGameWindow, r_init.cpp:2272, with R_CreateWindow, R_InitHardware and
// R_StoreWindowSettings inlined): the game window, the device, the renderer's resources, then shows the window.
// The window is created windowed (a borderless popup, or a captioned window). Vulkan: fullscreen, which the original
// leaves to the Direct3D swap chain, is a borderless window over the whole monitor r_monitor names, which then takes the
// display (R_VkEnterFullscreen: exclusive fullscreen at the chosen resolution and refresh rate); where the driver has no
// exclusive fullscreen the present scales the picture from the chosen resolution to the window.
bool R_CreateGameWindow(GfxWindowParms *wndParms)
{
	unsigned int style;
	RECT rc;
	HINSTANCE hinst;
	unsigned int threadIndex;

	style = wndParms->displayMode != GFX_DISPLAY_MODE_WINDOWED ? 0x96000000 : 0x00C80000;
	rc.left = 0;
	rc.top = 0;
	rc.right = wndParms->displayWidth;
	rc.bottom = wndParms->displayHeight;
	if (wndParms->displayMode == GFX_DISPLAY_MODE_FULLSCREEN && R_FullscreenRect(&rc))
	{
		wndParms->x = rc.left;
		wndParms->y = rc.top;
		rc.right -= rc.left;
		rc.bottom -= rc.top;
		rc.left = 0;
		rc.top = 0;
	}
	R_VkRegisterRefreshRates(wndParms);
	const int clientWidth = rc.right;
	const int clientHeight = rc.bottom;
	AdjustWindowRectEx(&rc, style, 0, 0);
	hinst = GetModuleHandleA(nullptr);
	wndParms->hwnd = CreateWindowExA(0, "IW6", "Call of Duty Ghosts Multiplayer", style, wndParms->x, wndParms->y,
	                                 rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, hinst, nullptr);
	if (!wndParms->hwnd)
		return false;
	VkInstallWndProc(wndParms->hwnd);
	if (!R_CreateDevice(wndParms))
		return false;
	vidConfig.sceneWidth = wndParms->sceneWidth;
	vidConfig.sceneHeight = wndParms->sceneHeight;
	vidConfig.displayWidth = wndParms->displayWidth;
	vidConfig.displayHeight = wndParms->displayHeight;
	vidConfig.omitRTFlags = wndParms->omitRTFlags;
	vidConfig.letterbox4x3 = wndParms->letterbox4x3;
	// the window's size: the mouse code scales the cursor from it to displayWidth x displayHeight
	vidConfig.monitorWidth = clientWidth;
	vidConfig.monitorHeight = clientHeight;
	vidConfig.displayFrequency[0] = wndParms->hz.Numerator;
	vidConfig.displayFrequency[1] = wndParms->hz.Denominator;
	vidConfig.displayMode = wndParms->displayMode;
	vidConfig.windowAspectRatio = wndParms->aspectRatioWindow;
	vidConfig.displayAspectRatio = (float)wndParms->displayWidth / (float)wndParms->displayHeight;
	vidConfig.sceneAspectRatio = (float)wndParms->sceneWidth / (float)wndParms->sceneHeight;
	vidConfig.shadowTileResSmall = wndParms->shadowTileResSmall;
	vidConfig.shadowTileResLarge = wndParms->shadowTileResLarge;
	Dvar_SetBool(com_wideScreen, wndParms->aspectRatioWindow != 4.0f / 3.0f);
	vidConfig.aspectRatioScenePixel =
		(float)vidConfig.sceneHeight * vidConfig.windowAspectRatio / (float)vidConfig.sceneWidth;
	vidConfig.aspectRatioDisplayPixel =
		(float)vidConfig.displayHeight * vidConfig.windowAspectRatio / (float)vidConfig.displayWidth;
	RB_InitSceneViewport();
	sub_140673FE0();
	if (!R_CreateForInitOrReset(0))
		return false;
	sub_140631540();
	sub_1406038A0();
	sub_14068F530();
	sub_140655D70();
	sub_14062C100();
	sub_14063B250();
	sub_14066A360();
	sub_140634CD0();
	sub_1406294D0();
	sub_1406466E0();
	sub_1401AB1C0();
	dx.windows[dx.windowCount].hwnd = wndParms->hwnd;
	dx.windows[dx.windowCount].width = wndParms->displayWidth;
	dx.windows[dx.windowCount].height = wndParms->displayHeight;
	++dx.windowCount;
	for (threadIndex = 0; threadIndex < 8; ++threadIndex)
	{
		Dvar_ClearModified(r_smp_worker_thread[threadIndex]);
		if (r_smp_worker_thread[threadIndex]->current.enabled)
			sub_14046F6D0(threadIndex + 2);
	}
	// (the faithful one leaves exclusive fullscreen here; the window procedure enters it)
	dx.targetWindowIndex = 0;
	ShowWindow(wndParms->hwnd, SW_SHOW);
	R_VkEnterFullscreen();
	sub_140550190();
	return true;
}

// PS4 PDB R_InitDynamicMesh? (the name of the allocation, "R_InitDynamicMesh"), inlined: a mesh with dynamic index
// and vertex buffers
static void R_InitDynamicMesh(GfxMeshData *mesh, int indexCount, int vertexBytes, int vertSize)
{
	mesh->indices = (unsigned short *)R_AllocDynamicIndexBuffer(&mesh->ib, 2 * indexCount, "R_InitDynamicMesh");
	mesh->totalIndexCount = indexCount;
	mesh->indexCount = 0;
	mesh->vertSize = vertSize;
	R_InitDynamicVertexBufferState(&mesh->vb, vertexBytes, false);
}

// Store 14064C860 (PS4 PDB R_InitRenderBuffers, gfx_d3d/r_rendercmds.cpp:657; the matcher's identification): the
// dynamic meshes of the two back-end data sets, their deferred contexts (65 for the worker threads, one for
// compute), and the full-screen, shadow and flare meshes
void R_InitRenderBuffers()
{
	int dataIndex;
	int contextIndex;
	int viewIndex;
	int i;
	int j;
	int k;

	for (dataIndex = 0; dataIndex < 2; ++dataIndex)
	{
		GfxBackEndDynamicData *data = &unk_14A4FEAE0[dataIndex];
		R_InitDynamicMesh(&data->mesh[0], 0xF00, 0x1E000, 0x30);
		R_InitDynamicMesh(&data->mesh[1], 0xF00, 0x1E000, 0x30);
		R_InitDynamicMesh(&data->mesh[2], 0x30000, 0x600000, 0x30);
		R_InitDynamicMesh(&data->mesh[3], 0x4800, 0x42000, 0x20);
		R_InitDynamicMesh(&data->mesh[4], 0x2400, 0xD8000, 0x90);
		R_AssignNullBuffer(&data->mesh[5].ib);
		data->mesh[5].indices = nullptr;
		data->mesh[5].indexCount = 0;
		data->mesh[5].totalIndexCount = 0;
		data->mesh[5].vertSize = 0x14;
		R_InitDynamicVertexBufferState(&data->mesh[5].vb, 0xB4000, false);
		for (contextIndex = 0; contextIndex < 65; ++contextIndex)
			VkCreateDeferredContext(0u, &data->workerContexts[contextIndex].context);
	}
	for (dataIndex = 0; dataIndex < 2; ++dataIndex)
	{
		GfxBackEndDynamicData *data = &unk_14A4FEAE0[dataIndex];
		VkCreateDeferredContext(0u, &data->computeContext);
		sub_1401ACD10(&data->computeCmdBuf, sub_14066A480(0x100000, "computeCmds"), 0x100000);
	}
	for (viewIndex = 0; viewIndex < 6; ++viewIndex)
	{
		R_InitDynamicMesh(&gfxMeshGlob.fullSceneViewMesh[viewIndex].meshData, 6, 0x80, 0x20);
		R_SetQuadMesh(&gfxMeshGlob.fullSceneViewMesh[viewIndex], 0.0f, 0.0f, (float)vidConfig.sceneWidth,
		              (float)vidConfig.sceneHeight, 0.0f, 0.0f, 1.0f, 1.0f, 0xFFFFFFFF);
	}
	R_InitDynamicMesh(&gfxMeshGlob.spotShadowViewMeshSmall.meshData, 6, 0x80, 0x20);
	R_SetQuadMesh(&gfxMeshGlob.spotShadowViewMeshSmall, 0.0f, 0.0f, (float)vidConfig.shadowTileResSmall,
	              (float)vidConfig.shadowTileResSmall, 0.0f, 0.0f, 0.5f, 0.5f, 0xFFFFFFFF);
	R_InitDynamicMesh(&gfxMeshGlob.spotShadowViewMeshLarge.meshData, 6, 0x80, 0x20);
	R_SetQuadMesh(&gfxMeshGlob.spotShadowViewMeshLarge, 0.0f, 0.0f, (float)vidConfig.shadowTileResLarge,
	              (float)vidConfig.shadowTileResLarge, 0.0f, 0.0f, 1.0f, 1.0f, 0xFFFFFFFF);
	for (i = 0; i < 6; ++i)
	{
		for (j = 0; j < 4; ++j)
		{
			R_InitDynamicMesh(&gfxMeshGlob.spotShadowBatchedQuadMesh[i][j], 0x1800, 0x20000, 0x20);
			R_InitBatchedQuadMesh(&gfxMeshGlob.spotShadowBatchedQuadMesh[i][j], 0x400);
		}
	}
	for (i = 0; i < 6; ++i)
	{
		for (j = 0; j < 2; ++j)
		{
			for (k = 0; k < 9; ++k)
			{
				R_InitDynamicMesh(&gfxMeshGlob.sunShadowBatchedQuadMesh[i][j][k], 0x6000, 0x80000, 0x20);
				R_InitBatchedQuadMesh(&gfxMeshGlob.sunShadowBatchedQuadMesh[i][j][k], 0x1000);
				R_InitDynamicMesh(&gfxMeshGlob.sunShadowCacheQuadMesh[i][j][k].meshData, 6, 0x80, 0x20);
			}
		}
	}
	for (i = 0; i < 2; ++i)
		R_InitDynamicMesh(&unk_14B076500[i].flareMesh, 0x1200, 0x24000, 0x30);
}

// Inlined into R_ShutdownRenderBuffers once per mesh (name unknown)
static void R_ShutdownDynamicMesh(GfxMeshData *mesh)
{
	if (mesh->ib)
	{
		sub_1401B0000(mesh->ib);
		VkRelease(mesh->ib);
		mesh->ib = nullptr;
	}
	R_DestroyDynamicVertexBufferState(&mesh->vb);
}

// Store 14064D450 (PS4 PDB R_ShutdownRenderBuffers, gfx_d3d/r_rendercmds.cpp:890): releases what
// R_InitRenderBuffers made. The Store build also frees each data set's compute command memory and releases its
// compute context; the worker contexts are released without being cleared, as on the PS4
void R_ShutdownRenderBuffers()
{
	int dataIndex;
	int meshIndex;
	int contextIndex;
	int viewIndex;
	int i;
	int j;
	int k;

	for (dataIndex = 0; dataIndex < 2; ++dataIndex)
	{
		GfxBackEndDynamicData *data = &unk_14A4FEAE0[dataIndex];
		data->unk_398 = 0;
		for (meshIndex = 0; meshIndex < 6; ++meshIndex)
			R_ShutdownDynamicMesh(&data->mesh[meshIndex]);
		for (contextIndex = 0; contextIndex < 65; ++contextIndex)
			VkRelease(data->workerContexts[contextIndex].context);
	}
	for (dataIndex = 0; dataIndex < 2; ++dataIndex)
	{
		GfxBackEndDynamicData *data = &unk_14A4FEAE0[dataIndex];
		sub_14066A630(data->computeCmdBuf.data);
		if (data->computeContext)
		{
			VkRelease(data->computeContext);
			data->computeContext = nullptr;
		}
	}
	unk_14A385398 = nullptr;
	for (viewIndex = 0; viewIndex < 6; ++viewIndex)
		R_ShutdownDynamicMesh(&gfxMeshGlob.fullSceneViewMesh[viewIndex].meshData);
	R_ShutdownDynamicMesh(&gfxMeshGlob.spotShadowViewMeshSmall.meshData);
	R_ShutdownDynamicMesh(&gfxMeshGlob.spotShadowViewMeshLarge.meshData);
	for (i = 0; i < 6; ++i)
	{
		for (j = 0; j < 4; ++j)
			R_ShutdownDynamicMesh(&gfxMeshGlob.spotShadowBatchedQuadMesh[i][j]);
	}
	for (i = 0; i < 6; ++i)
	{
		for (j = 0; j < 2; ++j)
		{
			for (k = 0; k < 9; ++k)
			{
				R_ShutdownDynamicMesh(&gfxMeshGlob.sunShadowBatchedQuadMesh[i][j][k]);
				R_ShutdownDynamicMesh(&gfxMeshGlob.sunShadowCacheQuadMesh[i][j][k].meshData);
			}
		}
	}
	for (i = 0; i < 2; ++i)
		R_ShutdownDynamicMesh(&unk_14B076500[i].flareMesh);
}

// PS4 PDB R_ShutdownConstantBuffers (gfx_d3d/r_init.cpp:1852), inlined into R_ReleaseForShutdownOrReset
static void R_ShutdownConstantBuffers()
{
	int tableIndex;
	unsigned int bufferIndex;

	for (tableIndex = 0; tableIndex < 3; ++tableIndex)
	{
		for (bufferIndex = 0; bufferIndex < dx.constantBufferCounts[tableIndex][0]; ++bufferIndex)
			R_ReleaseBuffer(dx.defaultConstantBuffers[tableIndex][bufferIndex].buffer);
		memset(dx.defaultConstantBuffers[tableIndex], 0,
		       sizeof(GfxZoneTableEntry) * dx.constantBufferCounts[tableIndex][0]);
		dx.constantBufferTables[tableIndex][0] = nullptr;
		dx.constantBufferCounts[tableIndex][0] = 0;
	}
	R_ShutdownSubDomainRangeConstantBuffers();
	sub_1401B7160();
	sub_1401B0000(dx.smodelWorldMatrixConstantBuffer);
	VkRelease(dx.smodelWorldMatrixConstantBuffer);
	dx.smodelWorldMatrixConstantBuffer = nullptr;
	sub_1401B0000(dx.smodelLightingOrAmbientConstantBuffer);
	VkRelease(dx.smodelLightingOrAmbientConstantBuffer);
	dx.smodelLightingOrAmbientConstantBuffer = nullptr;
}

// Store 140632700 (PS4 PDB R_ShutdownZoneState(unsigned char), gfx_d3d/r_init.cpp:2262): releases a zone's
// depth-stencil and blend states, clearing its count and table first
void R_ShutdownZoneState(unsigned char zone)
{
	unsigned int count;
	const GfxZoneTableEntry *table;
	unsigned int stateIndex;

	count = dx.depthStencilStateCounts[zone];
	table = dx.depthStencilStateTables[zone];
	dx.depthStencilStateCounts[zone] = 0;
	dx.depthStencilStateTables[zone] = nullptr;
	for (stateIndex = 0; stateIndex < count; ++stateIndex)
		VkRelease(table[stateIndex].depthStencilState);
	count = dx.blendStateCounts[zone];
	table = dx.blendStateTables[zone];
	dx.blendStateCounts[zone] = 0;
	dx.blendStateTables[zone] = nullptr;
	for (stateIndex = 0; stateIndex < count; ++stateIndex)
		VkRelease(table[stateIndex].blendState);
}

// PS4 PDB R_ShutdownStateTables (gfx_d3d/r_init.cpp:2290), inlined into R_ReleaseForShutdownOrReset
static void R_ShutdownStateTables()
{
	unsigned int depthStencilStateCount;
	unsigned int blendStateCount;
	int stateIndex;

	sub_140640830();
	depthStencilStateCount = dx.depthStencilStateCounts[0];
	blendStateCount = dx.blendStateCounts[0];
	R_ShutdownZoneState(0);
	memset(dx.defaultDepthStencilStates, 0, sizeof(GfxZoneTableEntry) * depthStencilStateCount);
	memset(dx.defaultDepthStencilStateBits, 0, sizeof(dx.defaultDepthStencilStateBits[0]) * depthStencilStateCount);
	memset(dx.defaultBlendStates, 0, sizeof(GfxZoneTableEntry) * blendStateCount);
	memset(dx.defaultBlendStateBits, 0, sizeof(dx.defaultBlendStateBits[0]) * blendStateCount);
	for (stateIndex = 0; stateIndex < 32; ++stateIndex)
	{
		VkRelease(dx.rasterizerStates[stateIndex]);
		dx.rasterizerStates[stateIndex] = nullptr;
	}
}

// Store 140631DA0 (PS4 PDB R_ReleaseForShutdownOrReset(unsigned frontEndFrameCount, int resetOnly),
// gfx_d3d/r_init.cpp:2572): takes each window out of fullscreen and releases its swap chain and depth-stencil
// texture, then everything created by R_CreateForInitOrReset; a reset keeps the fences and queries
void R_ReleaseForShutdownOrReset(unsigned int frontEndFrameCount, int resetOnly)
{
	int windowIndex;
	int fullscreen;
	int fenceIndex;
	int samplerIndex;

	for (windowIndex = 0; windowIndex < dx.windowCount; ++windowIndex)
	{
		GfxWindowTarget *window = &dx.windows[windowIndex];
		// no exclusive fullscreen to leave (vk_engine.h); the swap chain itself stays with the device
		VkRelease(window->depthStencilTex);
		window->depthStencilTex = nullptr;
		VkSwapChainRelease(window->swapChain);
		window->swapChain = nullptr;
	}
	R_ShutdownConstantBuffers();
	R_ShutdownStateTables();
	sub_1401AB230();
	R_ShutdownRenderTargets();
	if (!resetOnly)
	{
		sub_14063F200();
		sub_1401B1390();
	}
	sub_14062C5C0();
	R_ShutdownDaltonize();
	sub_14068F3B0();
	sub_1401B7F00();
	R_DestroyDynamicBuffers();
	R_DestroyParticleCloudBuffer();
	if (!g_allocateMinimalResources)
		R_ShutdownRenderBuffers();
	if (dx.flushGpuFence)
	{
		R_LockImmediateContext();
		R_FlushSwap();
		R_UnlockImmediateContext();
		if (!resetOnly)
		{
			VkRelease(dx.flushGpuFence);
			dx.flushGpuFence = nullptr;
		}
	}
	if (!resetOnly)
	{
		for (fenceIndex = 0; fenceIndex < 32; ++fenceIndex)
		{
			if (dx.fencePool[fenceIndex])
			{
				VkRelease(dx.fencePool[fenceIndex]);
				dx.fencePool[fenceIndex] = nullptr;
			}
		}
	}
	if (!g_allocateMinimalResources && !resetOnly)
	{
		sub_14068DB60();
		RB_FreeOcclusionQueries();
	}
	if (gfxAssets.pixelCountQuery && !resetOnly)
	{
		VkRelease(gfxAssets.pixelCountQuery);
		gfxAssets.pixelCountQuery = nullptr;
	}
	for (samplerIndex = 0; samplerIndex < 256; ++samplerIndex)
	{
		if (dx.samplerStates[samplerIndex])
		{
			VkRelease(dx.samplerStates[samplerIndex]);
			dx.samplerStates[samplerIndex] = nullptr;
		}
	}
	sub_140663EA0();
	sub_140663EB0();
	sub_140663D60();
}

// Store 1406322A0 (PS4 PDB R_Shutdown(int destroyWindow, int isRestart), gfx_d3d/r_init.cpp:1117; empty in the
// server), with R_ShutdownDirect3D inlined: with destroyWindow, unloads the graphics zones, releases everything,
// destroys the windows and releases the context, device, output, adapter and factory
void R_Shutdown(int destroyWindow, int isRestart)
{
	XZoneInfo zoneInfo;
	int i;

	R_SyncRenderThread();
	unk_14A37D581 = false;
	sub_1401AAE90();
	sub_140632660();
	sub_140683F70();
	sub_140634FC0();
	sub_140600CB0(isRestart);
	R_ResetModelLighting();
	R_ReleaseStaticConstantBuffers();
	if (!isRestart)
		R_ReleaseSModelVertexLighting();
	unk_14A34B558 = nullptr;
	unk_14A37D5B8 = 0;
	g_worldDpvs = nullptr;
	unk_14A37D5C8 = 0;
	unk_14A346A94 = 0;
	unk_14A37D5D0 = 0;
	g_worldDraw = nullptr;
	for (i = 0; i < 8; ++i)
		unk_14B89E280[i] = 0;
	R_UnlockSkinnedCache();
	if (destroyWindow)
	{
		R_VkLeaveFullscreen();  // the monitor's own mode back before the window goes
		sub_140316750();
		zoneInfo.name = nullptr;
		zoneInfo.allocFlags = 0;
		zoneInfo.freeFlags = 0x46;
		sub_14018F210();
		DB_LoadXAssets(&zoneInfo, 1, DB_LOAD_ASYNC_FORCE_FREE);
		sub_140460B90();
		DB_ShutdownXAssets();
		sub_140603D50();
		R_ReleaseForShutdownOrReset(0, 0);
		while (dx.windowCount)
		{
			--dx.windowCount;
			if (IsWindow(dx.windows[dx.windowCount].hwnd))
				DestroyWindow(dx.windows[dx.windowCount].hwnd);
			dx.windows[dx.windowCount].hwnd = nullptr;
		}
		if (dx.immediateContext)
		{
			R_LockImmediateContext();
			VkClearState(dx.immediateContext);
			VkFlush(dx.immediateContext);
			VkRelease(dx.immediateContext);
			dx.immediateContext = nullptr;
			R_UnlockImmediateContext();
		}
		CloseHandle(dx.immediateContextMutex);
		dx.immediateContextMutex = nullptr;
		if (dx.d3d11device)
		{
			VkRelease(dx.d3d11device);
			dx.d3d11device = nullptr;
		}
		if (dx.dxgiOutput)
		{
			ComCall<unsigned long>(dx.dxgiOutput, UNK_Release);  // DXGI's (R_ChooseAdapter)
			dx.dxgiOutput = nullptr;
		}
		if (dx.dxgiAdapter)
		{
			ComCall<unsigned long>(dx.dxgiAdapter, UNK_Release);  // DXGI's (R_ChooseAdapter)
			dx.dxgiAdapter = nullptr;
		}
		if (dx.dxgiFactory)
		{
			ComCall<unsigned long>(dx.dxgiFactory, UNK_Release);  // DXGI's (R_ChooseAdapter)
			dx.dxgiFactory = nullptr;
		}
		sub_14064D7E0();
		sub_14062EB40();
	}
	sub_140605130();
	Dvar_SetBool(r_nvidiaGPU, false);
	Dvar_SetInt(r_nvidiaGPUCount, 0);
}

// Store 140675C50 (lineage: Black Ops' RB_SwapBuffers, gfx_d3d/rb_backend.cpp:5189; kept here with the device code
// until rb_backend.cpp exists): presents the frame with r_vsync's sync interval (0-4), then waits for the oldest of
// the 32 swap fences and issues it again for this frame. When the swap chain's fullscreen state doesn't match
// r_displayMode, or the window was (de)activated, the present goes to the window procedure (WM_USER), which switches
// the fullscreen state first.
extern "C" BOOL SetEvent(void *hEvent);
extern void *backendEvent[2] __asm__("iw6s@qcommon/threads.cpp@@backendEvent");

void RB_SwapBuffers()
{
	int syncInterval;
	HRESULT hr;
	HRESULT removedReason;
	int fullscreen;
	const char *reason;
	ID3D11Query *fence;

	syncInterval = r_vsync->current.integer;
	if (syncInterval >= 4)
		syncInterval = 4;
	if (syncInterval <= 0)
		syncInterval = 0;
	R_LockImmediateContext();
	if (unk_14A37D568)
	{
		sub_1406967E0(dx.immediateContext, unk_14B07F658);
	}
	else if (sub_1406968F0())
	{
		sub_140696900(dx.immediateContext, unk_14B07F658);
	}
	else
	{
		// Vulkan: always presented here. The faithful one hands the present to the window procedure (WM_USER) to
		// switch exclusive fullscreen first when it doesn't match r_displayMode or the window was (de)activated; here
		// the renderer switches it between frames, when the window procedure has asked (r_fullscreen.cpp). The message
		// is still how the game learns that its window gained or lost the focus, so an activation posts it
		// (gfx_vk/win_wndproc.cpp), after the present.
		(void)fullscreen;
		hr = VkSwapChainPresent(dx.windows[dx.targetWindowIndex].swapChain, (unsigned int)syncInterval);
		if (unk_149D62D6C)
		{
			unk_149D62D6C = 0;  // before the post: an activation meanwhile gets a message of its own
			PostMessageA(dx.windows[dx.targetWindowIndex].hwnd, WM_USER, dx.targetWindowIndex, syncInterval);
		}
		if (hr < 0)
		{
			// a Vulkan device error is not recoverable here: the renderer's description of it
			(void)removedReason;
			(void)reason;
			Com_Error(ERR_FATAL, "Vulkan Present failed: %s\n", gfxVk.error);
		}
	}
	// the lock again, keeping the loading screen alive while the main thread waits for it
	if (Sys_IsMainThread())
	{
		while (WaitForSingleObject(dx.immediateContextMutex, 1) == WAIT_TIMEOUT)
			Sys_LoadingKeepAlive();
	}
	else
	{
		WaitForSingleObject(dx.immediateContextMutex, 0xFFFFFFFF);
	}
	if (dx.immediateContextLockCount == 0)
		dx.immediateContextThreadId = GetCurrentThreadId();
	++dx.immediateContextLockCount;
	unk_14A385398 = dx.fencePool[dx.nextFence];
	dx.nextFence = (dx.nextFence + 1) & 31;
	do
	{
		fence = unk_14A385398;
		VkQueryDataSize(fence);
	} while (VkGetData(dx.immediateContext, fence, (void *)nullptr, 0u, 0u) == 1);
	GfxVkCmd_EndQuery(VkList(dx.immediateContext), VkObject<GfxVkQueryObject>(unk_14A385398, GFXVK_OBJECT_QUERY));
	R_UnlockImmediateContext();
	sub_14062EC80(unk_14A385398);
	R_UnlockImmediateContext();
	*unk_14A107B60 = 0;
	// Vulkan: the main thread waits for this present (R_SyncGpu, r_sync.cpp); without a signal its 1 ms wait for worker
	// commands would run out first
	SetEvent(backendEvent[0]);
}

static_assert(__builtin_offsetof(DxGlobals, immediateContextLockCount) == 0x18, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, immediateContextMutex) == 0x3B68, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, adapterIndex) == 0x3B70, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, adapterNativeIsValid) == 0x3B74, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, displayModes) == 0x3B84, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, resolutionNameTable) == 0x5788, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, refreshRateNameTable) == 0x5F90, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, modeText) == 0x6798, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, fencePool) == 0x7B98, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, multiSampleType) == 0x7C9C, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, deviceLost) == 0x7CC8, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, windowCount) == 0x7CD4, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, windows) == 0x7CD8, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, flushGpuFence) == 0x7CF8, "DxGlobals layout (Store)");
static_assert(__builtin_offsetof(DxGlobals, flushGpuFenceIssued) == 0x7D00, "DxGlobals layout (Store)");
static_assert(sizeof(GfxWindowTarget) == 0x20, "GfxWindowTarget");
static_assert(__builtin_offsetof(vidConfig_t, letterbox4x3) == 0x11, "vidConfig_t (Store)");
static_assert(__builtin_offsetof(vidConfig_t, displayFrequency) == 0x18, "vidConfig_t (Store)");
static_assert(sizeof(vidConfig_t) == 0x40, "vidConfig_t (Store)");

// ==== BEGIN images ====
// The adapter's memory sizes (DXGI_ADAPTER_DESC), which the image code budgets textures against. Names unknown.

#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_image.h"
#include "qcommon/dvar.h"

extern "C" const GUID IID_IDXGIDevice;  // dxguid
extern const dvar_t *r_amdGPU;
extern const dvar_t *r_amdGPUVideoMemoryScale;

// Store 140630CA0 (name unknown): the adapter's shared system memory
unsigned long long sub_140630CA0()
{
	IDXGIDevice *dxgiDevice;
	IDXGIAdapter *adapter;
	DXGI_ADAPTER_DESC desc;

	// Vulkan: the description of the adapter R_ChooseAdapter picked (DXGI, which lists adapters and displays)
	(void)dxgiDevice;
	(void)adapter;
	ComCall<long>(dx.dxgiAdapter, ADAPTER_GetDesc, &desc);
	return desc.SharedSystemMemory;
}

// Store 140630D20 (name unknown): the adapter's dedicated video and system memory, scaled by
// r_amdGPUVideoMemoryScale when r_amdGPU is set
unsigned long long sub_140630D20()
{
	IDXGIDevice *dxgiDevice;
	IDXGIAdapter *adapter;
	DXGI_ADAPTER_DESC desc;

	// Vulkan: the description of the adapter R_ChooseAdapter picked (DXGI, which lists adapters and displays)
	(void)dxgiDevice;
	(void)adapter;
	ComCall<long>(dx.dxgiAdapter, ADAPTER_GetDesc, &desc);
	unsigned long long memory = desc.DedicatedSystemMemory + desc.DedicatedVideoMemory;
	if (r_amdGPU->current.enabled)
		return (unsigned long long)((float)memory * r_amdGPUVideoMemoryScale->current.value);
	return memory;
}

static_assert(sizeof(DXGI_ADAPTER_DESC) == 0x130, "DXGI_ADAPTER_DESC");
static_assert(__builtin_offsetof(DXGI_ADAPTER_DESC, DedicatedVideoMemory) == 0x110, "DXGI_ADAPTER_DESC");
static_assert(__builtin_offsetof(DXGI_ADAPTER_DESC, SharedSystemMemory) == 0x120, "DXGI_ADAPTER_DESC");
// ==== END images ====

// ---- the world (gfx_d3d/r_init.cpp:6602) -------------------------------------------------------------------------

#include "gfx_d3d/r_gfx_world.h"

extern GfxWorld s_world;  // gfx_d3d/r_bsp.cpp
void Sys_Error(const char *fmt, ...);
void R_FreeStaticVertexBuffer(ID3D11Buffer *vb);
void sub_1401B0000(ID3D11Buffer *buffer);  // r_buffers.cpp: takes a buffer out of the video memory total

// Store 140632AD0 (R_UnloadWorld, PS4 PDB gfx_d3d/r_init.cpp:6602): an error while a world is in use; otherwise
// the world's vertex, layer and index buffers are released and its vertex counts cleared.
void R_UnloadWorld()
{
	if (unk_14A34B558)
		Sys_Error("Cannot unload bsp while it is in use");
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
	s_world.draw.vertexCount = 0;
	s_world.draw.vertexLayerDataSize = 0;
	if (s_world.draw.indexBuffer)
	{
		sub_1401B0000(s_world.draw.indexBuffer);
		VkRelease(s_world.draw.indexBuffer);
		s_world.draw.indexBuffer = nullptr;
	}
}

// ==== BEGIN device ====
// AMD CrossFire detection through the AMD GPU Services library (amd_ags64.dll, its 2.x interface)
#define AGS_SUCCESS 1
#define DISPLAY_DEVICE_ATTACHED_TO_DESKTOP 0x1
#define ENUM_CURRENT_SETTINGS ((unsigned int)-1)
#define MONITOR_DEFAULTTONULL 0
#define CROSSFIRE_MAX_DISPLAYS 16

struct DISPLAY_DEVICEA  // 0x1A8
{
	unsigned int cb;
	char DeviceName[32];
	char DeviceString[128];
	unsigned int StateFlags;
	char DeviceID[128];
	char DeviceKey[128];
};
static_assert(sizeof(DISPLAY_DEVICEA) == 0x1A8, "DISPLAY_DEVICEA");

struct DEVMODEA  // 0x9C: the display fields of the union
{
	char dmDeviceName[32];
	unsigned short dmSpecVersion;
	unsigned short dmDriverVersion;
	unsigned short dmSize;
	unsigned short dmDriverExtra;
	unsigned int dmFields;
	POINT dmPosition;
	unsigned int dmDisplayOrientation;
	unsigned int dmDisplayFixedOutput;
	short dmColor;
	short dmDuplex;
	short dmYResolution;
	short dmTTOption;
	short dmCollate;
	char dmFormName[32];
	unsigned short dmLogPixels;
	unsigned int dmBitsPerPel;
	unsigned int dmPelsWidth;
	unsigned int dmPelsHeight;
	unsigned int dmDisplayFlags;
	unsigned int dmDisplayFrequency;
	unsigned int dmICMMethod;
	unsigned int dmICMIntent;
	unsigned int dmMediaType;
	unsigned int dmDitherType;
	unsigned int dmReserved1;
	unsigned int dmReserved2;
	unsigned int dmPanningWidth;
	unsigned int dmPanningHeight;
};
static_assert(__builtin_offsetof(DEVMODEA, dmPosition) == 0x2C, "DEVMODEA");
static_assert(sizeof(DEVMODEA) == 0x9C, "DEVMODEA");

extern "C" {
BOOL EnumDisplayDevicesA(const char *lpDevice, unsigned int iDevNum, DISPLAY_DEVICEA *lpDisplayDevice,
                         unsigned int dwFlags);
BOOL EnumDisplaySettingsExA(const char *lpszDeviceName, unsigned int iModeNum, DEVMODEA *lpDevMode,
                            unsigned int dwFlags);
int agsInit();
int agsDeInit();
int agsCrossfireGetGPUCount(int displayIndex, int *numGPUs);
}

// ==== END device ====
#endif
