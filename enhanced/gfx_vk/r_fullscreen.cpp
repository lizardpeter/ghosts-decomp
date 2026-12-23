// enhanced/gfx_vk/r_fullscreen.cpp: r_displayMode "fullscreen" over Vulkan is exclusive fullscreen, at the resolution
// and refresh rate chosen (records/patches.tsv P0082, P0083).
#if defined(IW6_VULKAN)
//
// Direct3D's swap chain does three things in SetFullscreenState: it sets the monitor's mode, puts the window over the
// monitor and takes the display from the compositor. Vulkan has only the last (VK_EXT_full_screen_exclusive, taken by
// the thread that presents: GfxVk_RequestExclusive), so the first two are done here with Win32, on the main thread, which
// owns the window.
//
// Without the extension, or when the driver refuses twice, the window stays a borderless one over the monitor at the
// desktop's own mode, and the present scales the picture to it: what r_displayMode "fullscreen" was before.
//
// Losing the focus gives the display back and minimizes the window, and getting it again takes it again, as the
// original's window procedure does with SetFullscreenState (gfx_vk/win_wndproc.cpp calls these).
//
// Refresh rate: the original has an r_displayRefresh setting and never reads it; every swap chain asks for 60 Hz
// (B0153). r_refreshRate is the rate in Hz, 0 (the default) the highest the monitor lists at the resolution.
// r_refreshRates lists the rates at the resolution in use, highest first, and r_displayRefreshRate the one the monitor
// runs at.

#include <windows.h>

#include "client/client.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_init.h"
#include "qcommon/dvar.h"
#include "r_fullscreen.h"
#include "vk_device.h"
#include "vk_platform.h"

typedef struct HMONITOR__ *HMONITOR;
typedef struct HDC__ *HDC;

struct MONITORINFOEXA
{
	DWORD cbSize;
	RECT rcMonitor;
	RECT rcWork;
	DWORD dwFlags;
	char szDevice[32];
};
static_assert(sizeof(MONITORINFOEXA) == 0x48, "MONITORINFOEXA");

struct DEVMODEA
{
	unsigned char dmDeviceName[32];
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
	unsigned char dmFormName[32];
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
static_assert(sizeof(DEVMODEA) == 0x9C, "DEVMODEA");

typedef BOOL (*MONITORENUMPROC)(HMONITOR, HDC, RECT *, LPARAM);

extern "C" {
BOOL EnumDisplayMonitors(HDC hdc, const RECT *lprcClip, MONITORENUMPROC lpfnEnum, LPARAM dwData);
HMONITOR MonitorFromPoint(POINT pt, unsigned int dwFlags);
BOOL GetMonitorInfoA(HMONITOR hMonitor, MONITORINFOEXA *lpmi);
BOOL EnumDisplaySettingsExA(const char *lpszDeviceName, unsigned int iModeNum, DEVMODEA *lpDevMode,
                            unsigned int dwFlags);
LONG ChangeDisplaySettingsExA(const char *lpszDeviceName, DEVMODEA *lpDevMode, HWND hwnd, DWORD dwflags,
                              void *lParam);
BOOL ShowWindow(HWND hWnd, int nCmdShow);
BOOL SetWindowPos(HWND hWnd, HWND hWndInsertAfter, int X, int Y, int cx, int cy, UINT uFlags);
int sprintf(char *buffer, const char *format, ...);
void *memcpy(void *dest, const void *src, unsigned long long count);
}

#define MONITOR_DEFAULTTOPRIMARY 1
#define ENUM_CURRENT_SETTINGS 0xFFFFFFFF
#define DM_BITSPERPEL 0x40000
#define DM_PELSWIDTH 0x80000
#define DM_PELSHEIGHT 0x100000
#define DM_DISPLAYFREQUENCY 0x400000
#define DM_INTERLACED 2
#define CDS_FULLSCREEN 4
#define DISP_CHANGE_SUCCESSFUL 0
#define SWP_FRAMECHANGED 0x20
#define SW_RESTORE 9

BOOL R_MonitorEnumCallback(HMONITOR monitorHandle, HDC hdc, RECT *rect, LPARAM userData);  // gfx_d3d/r_init.cpp
struct GfxMonitorByIndex
{
	int index;
	HMONITOR monitor;
};
extern const dvar_t *r_monitor;
void Dvar_ClearModified(const dvar_t *dvar);
void Dvar_SetStringByName(const char *dvarName, const char *value);

const dvar_t *r_refreshRate;
const dvar_t *r_displayRefreshRate;

// Not static: tests set them
bool r_vkFullscreenTaken;       // the display is asked for or held
bool r_vkModeSet;               // the monitor's mode is ours
int r_vkFullscreenRefusals;     // how often the driver has refused; after two the window stays borderless
char r_vkFullscreenDevice[32];  // the monitor whose mode was set
#define MAX_REFUSALS 2

// The monitor of fullscreen: r_monitor's, as R_ChooseAdapter picks it, else the primary one
static HMONITOR R_VkMonitor(MONITORINFOEXA *info)
{
	GfxMonitorByIndex enumData;
	enumData.index = r_monitor->current.integer;
	enumData.monitor = nullptr;
	EnumDisplayMonitors(nullptr, nullptr, R_MonitorEnumCallback, (LPARAM)&enumData);
	if (!enumData.monitor)
	{
		const POINT origin = {0, 0};
		enumData.monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
	}
	*info = {};
	info->cbSize = sizeof(*info);
	if (enumData.monitor && !GetMonitorInfoA(enumData.monitor, info))
		return nullptr;
	return enumData.monitor;
}

static bool R_VkMode(const char *device, unsigned int index, DEVMODEA *mode)
{
	*mode = {};
	mode->dmSize = sizeof(*mode);
	return EnumDisplaySettingsExA(device, index, mode, 0) != 0;
}

static unsigned int R_VkCurrentRate(const char *device)
{
	DEVMODEA mode;
	// 0 and 1 stand for the display's default
	return R_VkMode(device, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1 ? mode.dmDisplayFrequency : 0;
}

#define MAX_RATES 64

// The progressive rates Windows lists for a monitor at a size, highest first, each once
static int R_VkRates(const char *device, int width, int height, unsigned int rates[MAX_RATES])
{
	int count = 0;
	DEVMODEA mode;
	for (unsigned int i = 0; R_VkMode(device, i, &mode); i++)
	{
		const unsigned int rate = mode.dmDisplayFrequency;
		if ((int)mode.dmPelsWidth != width || (int)mode.dmPelsHeight != height || mode.dmBitsPerPel != 32 || rate <= 1
		    || (mode.dmDisplayFlags & DM_INTERLACED))
			continue;
		int at = 0;
		while (at < count && rates[at] > rate)
			at++;
		if ((at < count && rates[at] == rate) || at == MAX_RATES)
			continue;
		if (count == MAX_RATES)
			count--;  // the lowest one goes
		for (int k = count; k > at; k--)
			rates[k] = rates[k - 1];
		rates[at] = rate;
		count++;
	}
	return count;
}

void R_VkRegisterRefreshRates(GfxWindowParms *wndParms)
{
	MONITORINFOEXA info;
	unsigned int rates[MAX_RATES];
	char list[MAX_RATES * 11 + 1];

	r_refreshRate = Dvar_RegisterInt("r_refreshRate", 0, 0, 1000, DVAR_ARCHIVE,
	                                 "Refresh rate in fullscreen, in Hz; 0 is the highest the monitor has at the resolution");
	Dvar_RegisterString("r_refreshRates", "", 0, "The refresh rates the monitor has at the resolution");
	r_displayRefreshRate = Dvar_RegisterInt("r_displayRefreshRate", 0, 0, 1000, 0, "The refresh rate the monitor runs at");
	if (!R_VkMonitor(&info))
		return;
	const int count = R_VkRates(info.szDevice, wndParms->displayWidth, wndParms->displayHeight, rates);
	list[0] = 0;
	for (int i = 0, at = 0; i < count; i++)
		at += sprintf(list + at, i ? " %u" : "%u", rates[i]);
	Dvar_SetStringByName("r_refreshRates", list);

	const unsigned int rate = R_VkCurrentRate(info.szDevice);
	if (rate)
	{
		wndParms->hz.Numerator = rate;
		wndParms->hz.Denominator = 1;
		Dvar_SetInt(r_displayRefreshRate, (int)rate);
	}
}

// The window over the monitor, and what the rest of the game reads about it: the size the mouse code scales the cursor
// from, and the rate
static void R_VkCoverMonitor(const MONITORINFOEXA *info)
{
	const RECT *rc = &info->rcMonitor;
	const int width = rc->right - rc->left;
	const int height = rc->bottom - rc->top;
	SetWindowPos(dx.windows[0].hwnd, nullptr, rc->left, rc->top, width, height, SWP_FRAMECHANGED);
	vidConfig.monitorWidth = width;
	vidConfig.monitorHeight = height;
	cls.vidConfig.monitorWidth = width;
	cls.vidConfig.monitorHeight = height;
	const unsigned int rate = R_VkCurrentRate(info->szDevice);
	if (rate)
	{
		vidConfig.displayFrequency[0] = rate;
		vidConfig.displayFrequency[1] = 1;
		cls.vidConfig.displayFrequency[0] = rate;
		cls.vidConfig.displayFrequency[1] = 1;
		Dvar_SetInt(r_displayRefreshRate, (int)rate);
	}
}

static void R_VkSetMode(const MONITORINFOEXA *info, int width, int height, unsigned int rate)
{
	DEVMODEA mode;
	if (R_VkMode(info->szDevice, ENUM_CURRENT_SETTINGS, &mode) && (int)mode.dmPelsWidth == width
	    && (int)mode.dmPelsHeight == height && mode.dmDisplayFrequency == rate)
		return;
	mode = {};
	mode.dmSize = sizeof(mode);
	mode.dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
	mode.dmBitsPerPel = 32;
	mode.dmPelsWidth = width;
	mode.dmPelsHeight = height;
	mode.dmDisplayFrequency = rate;
	// CDS_FULLSCREEN: a change for this program, which Windows undoes itself if the program dies
	if (ChangeDisplaySettingsExA(info->szDevice, &mode, nullptr, CDS_FULLSCREEN, nullptr) != DISP_CHANGE_SUCCESSFUL)
	{
		GfxVkPlatform_Log("the monitor refused the display mode: the picture is scaled to the desktop's");
		return;
	}
	r_vkModeSet = true;
	memcpy(r_vkFullscreenDevice, info->szDevice, sizeof(r_vkFullscreenDevice));
}

static void R_VkRestoreMode()
{
	if (!r_vkModeSet)
		return;
	r_vkModeSet = false;
	ChangeDisplaySettingsExA(r_vkFullscreenDevice, nullptr, nullptr, 0, nullptr);
}

bool R_VkEnterFullscreen()
{
	MONITORINFOEXA info;

	if (vidConfig.displayMode != GFX_DISPLAY_MODE_FULLSCREEN || !gfxVk.fullScreenExclusive || !dx.windows[0].hwnd
	    || r_vkFullscreenRefusals >= MAX_REFUSALS)
		return false;
	if (r_vkFullscreenTaken)
		return true;
	HMONITOR monitor = R_VkMonitor(&info);
	if (!monitor)
		return false;
	Dvar_ClearModified(r_refreshRate);
	unsigned int rates[MAX_RATES];
	const int count = R_VkRates(info.szDevice, vidConfig.displayWidth, vidConfig.displayHeight, rates);
	if (count)  // a resolution the monitor doesn't have is scaled to the desktop's
	{
		unsigned int rate = rates[0];
		for (int i = 0; i < count; i++)
			if ((int)rates[i] == r_refreshRate->current.integer)
				rate = rates[i];
		R_VkSetMode(&info, vidConfig.displayWidth, vidConfig.displayHeight, rate);
		R_VkMonitor(&info);  // its rectangle in the new mode
	}
	ShowWindow(dx.windows[0].hwnd, SW_RESTORE);
	R_VkCoverMonitor(&info);
	r_vkFullscreenTaken = true;
	GfxVk_RequestExclusive(monitor);
	return true;
}

bool R_VkLeaveFullscreen()
{
	if (!r_vkFullscreenTaken)
		return false;
	r_vkFullscreenTaken = false;
	GfxVk_RequestExclusive(nullptr);
	R_VkRestoreMode();
	return true;
}

void R_VkUpdateFullscreen()
{
	MONITORINFOEXA info;

	if (!r_vkFullscreenTaken)
		return;
	if (r_refreshRate->modified)  // another rate chosen in the game
	{
		R_VkLeaveFullscreen();
		R_VkEnterFullscreen();
		return;
	}
	if (!gfxVk.swap.exclusiveRefused || gfxVk.swap.exclusiveChanged)
		return;
	r_vkFullscreenRefusals++;
	GfxVkPlatform_Log("exclusive fullscreen refused: a borderless window over the monitor");
	R_VkLeaveFullscreen();
	if (R_VkMonitor(&info))
		R_VkCoverMonitor(&info);
}

// Where tests/vulkan/engine_present.py and engine_fullscreen.py find these fields
extern const int gfxVk_testOffsets[];
const int gfxVk_testOffsets[] = {
	__builtin_offsetof(GfxVkContext, presentWait), __builtin_offsetof(GfxVkContext, fullScreenExclusive),
	__builtin_offsetof(GfxVkContext, hasSwapChain), __builtin_offsetof(GfxVkContext, swap.exclusiveRefused),
	__builtin_offsetof(GfxVkContext, swap.exclusiveChanged), __builtin_offsetof(vidConfig_t, displayMode),
	__builtin_offsetof(GfxWindowParms, hz), __builtin_offsetof(GfxWindowParms, displayWidth),
	__builtin_offsetof(GfxWindowParms, displayHeight)};

#endif
