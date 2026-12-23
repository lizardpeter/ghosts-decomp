// win32/win_wndproc.cpp (Store build): the game window's procedure.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship); the servers have no window. The names are Black
// Ops' (PDB, win32/win_wndproc.cpp:444 MapKey, :503 MainWndProc); the procedure is Quake 3's MainWndProc grown for
// this engine.
//
// The procedure runs on the main thread, whenever messages are pumped (Sys_GetEvent, Sys_LoadingKeepAlive). Keys,
// characters and the wheel become events in the system event queue, stamped with g_wv.sysMsgTime, the message time the
// pump stored. The renderer posts WM_USER after an activation (RB_SwapBuffers): this is where exclusive fullscreen is
// entered and left, the frame presented and the input code told whether the window has the focus.

#include <windows.h>

#include "client/client.h"
#include "gfx_d3d/com_call.h"
#include "gfx_d3d/r_dx.h"
#include "gfx_d3d/r_init.h"
#include "qcommon/dvar.h"
#include "win32/win_local.h"

typedef struct HMONITOR__ *HMONITOR;
typedef long HRESULT;

struct MONITORINFO
{
	DWORD cbSize;
	RECT rcMonitor;
	RECT rcWork;
	DWORD dwFlags;
};

struct WINDOWPLACEMENT
{
	UINT length;
	UINT flags;
	UINT showCmd;
	POINT ptMinPosition;
	POINT ptMaxPosition;
	RECT rcNormalPosition;
};
static_assert(sizeof(WINDOWPLACEMENT) == 0x2C, "WINDOWPLACEMENT layout");

extern "C" {
unsigned int SetThreadExecutionState(unsigned int esFlags);
HANDLE GetCurrentProcess(void);
BOOL SetPriorityClass(HANDLE hProcess, DWORD dwPriorityClass);
UINT RegisterWindowMessageA(const char *lpString);
LONG GetWindowLongA(HWND hWnd, int nIndex);
BOOL AdjustWindowRect(RECT *lpRect, DWORD dwStyle, BOOL bMenu);
HMONITOR MonitorFromWindow(HWND hwnd, DWORD dwFlags);
BOOL GetMonitorInfoA(HMONITOR hMonitor, MONITORINFO *lpmi);
BOOL MoveWindow(HWND hWnd, int X, int Y, int nWidth, int nHeight, BOOL bRepaint);
BOOL GetWindowPlacement(HWND hWnd, WINDOWPLACEMENT *lpwndpl);
HWND GetFocus(void);
BOOL ShowWindow(HWND hWnd, int nCmdShow);
BOOL UnhookWindowsHookEx(HHOOK hhk);
UINT MapVirtualKeyA(UINT uCode, UINT uMapType);
LRESULT DefWindowProcA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam);
}

#define ES_DISPLAY_REQUIRED 0x2
#define GWL_STYLE (-16)
#define MONITOR_DEFAULTTONEAREST 2
#define SW_MINIMIZE 6
#define SW_RESTORE 9
#define NORMAL_PRIORITY_CLASS 0x20
#define IDLE_PRIORITY_CLASS 0x40
#define HIGH_PRIORITY_CLASS 0x80
#define MAPVK_VK_TO_CHAR 2
#define SC_SCREENSAVE 0xF140
#define PBT_APMQUERYSTANDBY 1
#define BROADCAST_QUERY_DENY 0x424D5144
#define VK_RETURN 0x0D
#define VK_NUMPAD0 0x60
#define VK_NUMPAD9 0x69
#define VK_DECIMAL 0x6E
#define MK_RBUTTON 0x02
#define MK_MBUTTON 0x10
#define MK_XBUTTON1 0x20
#define MK_XBUTTON2 0x40

#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_MOVE 0x0003
#define WM_ACTIVATE 0x0006
#define WM_SETFOCUS 0x0007
#define WM_KILLFOCUS 0x0008
#define WM_CLOSE 0x0010
#define WM_ACTIVATEAPP 0x001C
#define WM_DISPLAYCHANGE 0x007E
#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define WM_CHAR 0x0102
#define WM_SYSKEYDOWN 0x0104
#define WM_SYSKEYUP 0x0105
#define WM_SYSCOMMAND 0x0112
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONUP 0x0202
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_MBUTTONDOWN 0x0207
#define WM_MBUTTONUP 0x0208
#define WM_MOUSEWHEEL 0x020A
#define WM_XBUTTONDOWN 0x020B
#define WM_XBUTTONUP 0x020C
#define WM_POWERBROADCAST 0x0218
#define WM_USER 0x0400

#define K_MWHEELDOWN 0xCD
#define K_MWHEELUP 0xCE

struct CharKeyMap  // name unknown
{
	unsigned int character;  // UTF-8 bytes, high byte first (0xC2B5)
	unsigned int key;        // keyNum_t
};

extern UINT MSH_MOUSEWHEEL;                  // 149D62DB8 (Quake 3's name): "MSWHEEL_ROLLMSG", registered on WM_CREATE
extern const dvar_t *r_autopriority;         // 149D62DC0
extern const dvar_t *r_elevatedPriority;     // 14A2E2900 (gfx_d3d/r_dvars.cpp)
extern const dvar_t *r_displayMode;
extern const dvar_t *r_monitor;
extern const dvar_t *vid_xpos;
extern const dvar_t *vid_ypos;
extern const unsigned char unk_140BC79C0[0x92][2];  // keyNum_t by virtual key and the extended-key bit
extern const CharKeyMap unk_140BC7AF0[];     // the national letters' keys, ending with a 0
extern int g_waitingForKey;                  // 149AC3C88 (ui/ui_shared.cpp): the next key is bound to a command
extern int g_editingField;                   // 149AC3C8C (ui/ui_shared.cpp): a text field takes the keys

void Dvar_ClearModified(const dvar_t *dvar);
int Sys_Milliseconds();                      // win32/win_shared.cpp
void Key_ClearStates(LocalClientNum_t localClientNum);  // client/cl_keys.cpp
int sub_140632B70(POINT pt);                 // gfx_d3d/r_init.cpp
void sub_140535730();                        // below
void sub_14054E790();                        // win32/win_main.cpp
bool Sys_AllowVidRestart();                        // win32/win_main.cpp

// Store 140535730 (name unknown; the Store build keeps two timer reads whose results nothing uses): the window has
// become active
void sub_140535730()
{
	Sys_Milliseconds();
	Sys_Milliseconds();
}

// Store 140552F00 (lineage: Black Ops' MapKey(long, unsigned int), win_wndproc.cpp:444): the engine's key for a key
// message: the console key by its scan code, the table by virtual key and extended bit, else the character the key
// types.
unsigned char MapKey(LPARAM lParam, WPARAM wParam)
{
	unsigned int key;
	const int extended = (lParam >> 24) & 1;

	if ((unsigned char)(lParam >> 16) == 0x29)  // the key left of 1, whatever the layout has there
		return '~';
	if (wParam - 1 <= 0x90)
	{
		key = unk_140BC79C0[wParam][extended];
		const int keyCatchers = clientUIActives[0].keyCatchers;
		const bool typing = (keyCatchers & (KEYCATCH_UI | KEYCATCH_UNKNOWN_40)) ? g_editingField != 0
		                                                                        : (keyCatchers & KEYCATCH_CONSOLE) != 0;
		// while text is typed, the number pad types its digits and the decimal point
		if (typing && !extended && !g_waitingForKey
		    && ((wParam >= VK_NUMPAD0 && wParam <= VK_NUMPAD9) || wParam == VK_DECIMAL))
			key = 0;
		if (key)
			return (unsigned char)key;
	}
	key = (unsigned char)MapVirtualKeyA((UINT)wParam, MAPVK_VK_TO_CHAR);
	if (key > 0x7F)
	{
		// The table holds two UTF-8 bytes, but key is one byte: nothing is ever found, and a national letter's key is
		// its code page byte
		for (int i = 0; unk_140BC7AF0[i].character; i++)
		{
			if (key == unk_140BC7AF0[i].character)
				return (unsigned char)unk_140BC7AF0[i].key;
		}
	}
	return (unsigned char)key;
}

// Store 140552660 (lineage: Black Ops' MainWndProc, win_wndproc.cpp:503)
LRESULT MainWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	unsigned char key;

	SetThreadExecutionState(ES_DISPLAY_REQUIRED);
	if (uMsg == MSH_MOUSEWHEEL)
	{
		// the wheel of old IntelliMouse drivers
		const int wheel = (int)wParam > 0 ? K_MWHEELUP : K_MWHEELDOWN;
		Sys_QueEvent(g_wv.sysMsgTime, SE_KEY, wheel, 1, 0, nullptr);
		Sys_QueEvent(g_wv.sysMsgTime, SE_KEY, wheel, 0, 0, nullptr);
		return DefWindowProcA(hWnd, uMsg, wParam, lParam);
	}
	switch (uMsg)
	{
	case WM_CREATE:
		g_wv.hWnd = hWnd;
		g_wv.lowLevelKeyboardHook = nullptr;
		r_autopriority = Dvar_RegisterBool("r_autopriority", false, 1,
		                                   "Automatically set the priority of the windows process when the game is minimized");
		MSH_MOUSEWHEEL = RegisterWindowMessageA("MSWHEEL_ROLLMSG");
		break;

	case WM_DESTROY:
		g_wv.hWnd = nullptr;
		break;

	case WM_MOVE:
		if (r_displayMode->current.integer == GFX_DISPLAY_MODE_FULLSCREEN)
		{
			IN_ActivateMouse(0);
		}
		else
		{
			POINT pos;
			RECT r;

			pos.x = (short)lParam;
			pos.y = (short)(lParam >> 16);
			r.left = 0;
			r.top = 0;
			r.right = 1;
			r.bottom = 1;
			AdjustWindowRect(&r, GetWindowLongA(hWnd, GWL_STYLE), 0);
			Dvar_SetInt(vid_xpos, pos.x + r.left);
			Dvar_SetInt(vid_ypos, pos.y + r.top);
			Dvar_ClearModified(vid_xpos);
			Dvar_ClearModified(vid_ypos);
			if (g_wv.activeApp)
				IN_Activate(1);
			sub_140632B70(pos);
		}
		break;

	case WM_ACTIVATE:
	case WM_ACTIVATEAPP:
		// RB_SwapBuffers answers with WM_USER, below
		g_wv.activationStateChanged = 1;
		break;

	case WM_SETFOCUS:
		if (r_autopriority->current.enabled)
		{
			const DWORD priority = r_elevatedPriority->current.enabled ? HIGH_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS;
			SetPriorityClass(GetCurrentProcess(), priority);
			return 0;
		}
		break;

	case WM_KILLFOCUS:
		if (r_autopriority->current.enabled)
		{
			SetPriorityClass(GetCurrentProcess(), IDLE_PRIORITY_CLASS);
			return 0;
		}
		break;

	case WM_CLOSE:
		sub_14054E790();
		return 0;

	case WM_DISPLAYCHANGE:
	{
		MONITORINFO mi;
		RECT r;

		// a window that covers a monitor's size goes back to its corner
		HMONITOR monitor = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
		mi.cbSize = sizeof(mi);
		GetMonitorInfoA(monitor, &mi);
		GetWindowRect(hWnd, &r);
		if (r.right - r.left == mi.rcMonitor.right - mi.rcMonitor.left
		    && r.bottom - r.top == mi.rcMonitor.bottom - mi.rcMonitor.top)
			MoveWindow(hWnd, mi.rcMonitor.left, mi.rcMonitor.top, r.right - r.left, r.bottom - r.top, 1);
		IN_RecenterMouse();
		break;
	}

	case WM_SYSKEYDOWN:
		if (wParam == VK_RETURN)
			return 0;
		// fall through
	case WM_KEYDOWN:
		key = MapKey(lParam, wParam);
		if (key)
			Sys_QueEvent(g_wv.sysMsgTime, SE_KEY, key, 1, 0, nullptr);
		return 0;

	case WM_KEYUP:
	case WM_SYSKEYUP:
		key = MapKey(lParam, wParam);
		if (key)
			Sys_QueEvent(g_wv.sysMsgTime, SE_KEY, key, 0, 0, nullptr);
		return 0;

	case WM_CHAR:
		Sys_QueEvent(g_wv.sysMsgTime, SE_CHAR, (int)wParam, 0, 0, nullptr);
		break;

	case WM_SYSCOMMAND:
		if (wParam == SC_SCREENSAVE)
			return 0;
		break;

	case WM_MOUSEMOVE:
	case WM_LBUTTONDOWN:
	case WM_LBUTTONUP:
	case WM_RBUTTONDOWN:
	case WM_RBUTTONUP:
	case WM_MBUTTONDOWN:
	case WM_MBUTTONUP:
	case WM_XBUTTONDOWN:
	case WM_XBUTTONUP:
	{
		int mstate = 0;
		if (wParam & MK_LBUTTON)
			mstate |= 1;
		if (wParam & MK_RBUTTON)
			mstate |= 2;
		if (wParam & MK_MBUTTON)
			mstate |= 4;
		if (wParam & MK_XBUTTON1)
			mstate |= 8;
		if (wParam & MK_XBUTTON2)
			mstate |= 16;
		IN_MouseEvent(mstate);
		break;
	}

	case WM_MOUSEWHEEL:
	{
		const int wheel = (short)(wParam >> 16) > 0 ? K_MWHEELUP : K_MWHEELDOWN;
		Sys_QueEvent(g_wv.sysMsgTime, SE_KEY, wheel, 1, 0, nullptr);
		Sys_QueEvent(g_wv.sysMsgTime, SE_KEY, wheel, 0, 0, nullptr);
		break;
	}

	case WM_POWERBROADCAST:
		if (wParam <= PBT_APMQUERYSTANDBY)
			return BROADCAST_QUERY_DENY;
		break;

	case WM_USER:
	{
		// RB_SwapBuffers posts this instead of presenting: wParam's low word is the window, lParam's the sync interval
		const unsigned int window = (unsigned short)wParam;
		BOOL swapChainFullscreen;
		WINDOWPLACEMENT placement;  // its length is never set

		R_LockImmediateContext();
		ComCall<HRESULT>(dx.windows[window].swapChain, SWAPCHAIN_GetFullscreenState, &swapChainFullscreen,
		                 (IDXGIOutput **)nullptr);
		GetWindowPlacement(dx.windows[dx.targetWindowIndex].hwnd, &placement);
		// not minimized, in fact: SW_HIDE or SW_SHOWMINIMIZED
		const bool isMinimized = (placement.showCmd & ~2u) == 0;
		if (GetFocus() == dx.windows[dx.targetWindowIndex].hwnd)
		{
			if (r_displayMode->current.integer == GFX_DISPLAY_MODE_FULLSCREEN)
			{
				if (!swapChainFullscreen)
					ComCall<HRESULT>(dx.windows[window].swapChain, SWAPCHAIN_SetFullscreenState, 1, dx.dxgiOutput);
				if (r_displayMode->current.integer == GFX_DISPLAY_MODE_FULLSCREEN)
					ShowWindow(dx.windows[window].hwnd, SW_RESTORE);
			}
		}
		else if (r_displayMode->current.integer == GFX_DISPLAY_MODE_FULLSCREEN)
		{
			if (swapChainFullscreen)
				ComCall<HRESULT>(dx.windows[window].swapChain, SWAPCHAIN_SetFullscreenState, 0, (IDXGIOutput *)nullptr);
			if (r_displayMode->current.integer == GFX_DISPLAY_MODE_FULLSCREEN)
				ShowWindow(dx.windows[window].hwnd, SW_MINIMIZE);
		}
		ComCall<HRESULT>(dx.windows[window].swapChain, SWAPCHAIN_Present, (unsigned int)(unsigned short)lParam, 0u);
		R_UnlockImmediateContext();

		const HWND focus = GetFocus();
		const HWND target = dx.windows[dx.targetWindowIndex].hwnd;
		g_wv.isMinimized = isMinimized;
		Key_ClearStates(LOCAL_CLIENT_0);
		g_wv.hasFocus = focus == target;
		// active only when minimized: the test is the wrong way round. Only WM_MOVE reads activeApp
		if (g_wv.hasFocus && g_wv.isMinimized)
		{
			g_wv.activeApp = 1;
			sub_140535730();
		}
		else
		{
			g_wv.activeApp = 0;
		}
		IN_Activate(g_wv.hasFocus);
		Sys_AllowVidRestart();  // the result is dropped: a keyboard hook was set here
		if (g_wv.lowLevelKeyboardHook)
		{
			UnhookWindowsHookEx(g_wv.lowLevelKeyboardHook);
			g_wv.lowLevelKeyboardHook = nullptr;
		}
		break;
	}
	}
	return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}
