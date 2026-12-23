// The game window's procedure over Vulkan (win32/win_wndproc.cpp, MainWndProc 140552660).
//
// WM_ACTIVATE and WM_ACTIVATEAPP only set g_wv.activationStateChanged; RB_SwapBuffers answers by posting WM_USER, and
// that message is where the game learns whether its window has the focus: without it the mouse is never read, and keys
// held while the window loses the focus stay down. The original's WM_USER branch also switches the Direct3D swap chain's
// exclusive fullscreen and presents. Over Vulkan RB_SwapBuffers has presented already, so this procedure handles
// WM_USER itself and gives every other message to the rebuilt original. What it does about fullscreen is the same, through
// r_fullscreen.cpp: a window that loses the focus gives the display back and is minimized, one that gets it again is
// restored and takes it again. Where the display can't be taken the window is a borderless one and stays where it is.

#include <windows.h>

#include "client/client.h"
#include "gfx_d3d/r_dx.h"
#include "win32/win_local.h"

#include "r_fullscreen.h"
#include "vk_engine.h"

#define WM_USER 0x0400
#define GWLP_WNDPROC (-4)
#define ES_DISPLAY_REQUIRED 2
#define SW_MINIMIZE 6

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

LRESULT MainWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);  // src/win32/win_wndproc.cpp
void IN_TimeMessage(UINT uMsg, WPARAM wParam, LPARAM lParam);              // gfx_vk/win_keytime.cpp
void Key_ClearStates(LocalClientNum_t localClientNum);                    // client/cl_keys.cpp
void sub_140535730();  // name unknown: runs 14054FE20 twice when the game becomes active

LRESULT VkMainWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	IN_TimeMessage(uMsg, wParam, lParam);
	if (uMsg != WM_USER)
		return MainWndProc(hWnd, uMsg, wParam, lParam);

	const HWND window = dx.windows[dx.targetWindowIndex].hwnd;
	SetThreadExecutionState(ES_DISPLAY_REQUIRED);
	WindowPlacement placement;
	placement.length = sizeof(placement);
	placement.showCmd = 1;  // SW_SHOWNORMAL, if the call fails
	GetWindowPlacement(window, &placement);
	const bool hasFocus = GetFocus() == window;
	if (hasFocus)
		R_VkEnterFullscreen();
	else if (R_VkLeaveFullscreen())
		ShowWindow(window, SW_MINIMIZE);
	g_wv.isMinimized = (placement.showCmd & ~2u) == 0;
	Key_ClearStates(LOCAL_CLIENT_0);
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
	// (the original also calls Sys_AllowVidRestart and drops its result: a test without side effects)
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
