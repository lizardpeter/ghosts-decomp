// The game window's procedure over Vulkan (win32/win_wndproc.cpp, MainWndProc 140552660, which is not reconstructed).
//
// WM_ACTIVATE and WM_ACTIVATEAPP only set g_wv.activationStateChanged; RB_SwapBuffers answers by posting WM_USER, and
// that message is where the game learns whether its window has the focus: without it the mouse is never read, and keys
// held while the window loses the focus stay down. The original's WM_USER branch also switches exclusive fullscreen and
// presents, through the Direct3D swap chain. Over Vulkan there is no exclusive fullscreen and RB_SwapBuffers has
// presented already, so this procedure handles WM_USER itself, line for line but for the swap chain and the device
// lock that guards it, and gives every other message to the original.

#include <windows.h>

#include "client/client.h"
#include "gfx_d3d/r_dx.h"
#include "qcommon/dvar.h"
#include "win32/win_local.h"

#include "vk_engine.h"

#define WM_USER 0x0400
#define SW_MINIMIZE 6
#define SW_RESTORE 9
#define GWLP_WNDPROC (-4)
#define ES_DISPLAY_REQUIRED 2

struct WindowPlacement  // WINDOWPLACEMENT
{
	unsigned int length;
	unsigned int flags;
	unsigned int showCmd;
	POINT minPosition;
	POINT maxPosition;
	RECT normalPosition;
};
static_assert(sizeof(WindowPlacement) == 0x2C, "WINDOWPLACEMENT layout");

extern "C" {
unsigned int SetThreadExecutionState(unsigned int esFlags);
BOOL GetWindowPlacement(HWND hWnd, WindowPlacement *lpwndpl);
HWND GetFocus();
BOOL ShowWindow(HWND hWnd, int nCmdShow);
BOOL UnhookWindowsHookEx(HHOOK hhk);
LRESULT DefWindowProcA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
long long SetWindowLongPtrA(HWND hWnd, int nIndex, long long dwNewLong);
}

extern const dvar_t *r_displayMode;  // 0 = fullscreen, 1 = windowed without border, 2 = windowed
LRESULT MainWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
void sub_140535730();  // name unknown: runs 14054FE20 twice when the game becomes active

// Key_ClearStates, the original's: src/client/cl_keys.cpp and CL_GamepadButtonEvent under it are the PS4 server's, which
// numbers the bindings differently, so releasing a key through them would run the wrong "-" command here
static void (*const OriginalKeyClearStates)(LocalClientNum_t) = (void (*)(LocalClientNum_t))0x140310760;

LRESULT VkMainWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	if (uMsg != WM_USER)
		return MainWndProc(hWnd, uMsg, wParam, lParam);

	SetThreadExecutionState(ES_DISPLAY_REQUIRED);
	const HWND window = dx.windows[(unsigned short)wParam].hwnd;
	WindowPlacement placement;
	placement.length = sizeof(placement);
	placement.showCmd = 1;  // SW_SHOWNORMAL, if the call fails
	GetWindowPlacement(dx.windows[dx.targetWindowIndex].hwnd, &placement);
	if (r_displayMode->current.integer == 0)
		ShowWindow(window, GetFocus() == dx.windows[dx.targetWindowIndex].hwnd ? SW_RESTORE : SW_MINIMIZE);

	const bool hasFocus = GetFocus() == dx.windows[dx.targetWindowIndex].hwnd;
	g_wv.isMinimized = (placement.showCmd & ~2u) == 0;
	OriginalKeyClearStates(LOCAL_CLIENT_0);
	g_wv.hasFocus = hasFocus;
	// as in the original, which tests isMinimized the wrong way round; only WM_MOVE reads activeApp
	if (hasFocus && g_wv.isMinimized)
	{
		g_wv.activeApp = 1;
		sub_140535730();
	}
	else
	{
		g_wv.activeApp = 0;
	}
	IN_Activate(g_wv.hasFocus);
	// (the original also calls 14054D000 and drops its result: a test without side effects)
	if (g_wv.lowLevelKeyboardHook)
	{
		UnhookWindowsHookEx(g_wv.lowLevelKeyboardHook);
		g_wv.lowLevelKeyboardHook = nullptr;
	}
	return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

void VkInstallWndProc(HWND hWnd)
{
	SetWindowLongPtrA(hWnd, GWLP_WNDPROC, (long long)&VkMainWndProc);
}
