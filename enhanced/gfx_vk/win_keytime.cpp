// enhanced/gfx_vk/win_keytime.cpp: key events timed to the millisecond on the game's clock (records/patches.tsv P0084).
#if defined(IW6_VULKAN)
//
// A held button moves the player for the part of the frame it was down (CL_KeyState: com_frameTime - downtime over
// frame_msec). The original gives every button com_frameTime as the time it was pressed or released
// (CL_ExecBinding, 14030BC00), so that part is always all of a frame or none of it, whenever in the frame the key moved; and
// the time it has for the key event, the Windows message's, is on another clock (B0154).
//
// Here each key message leaves the time its key changed, on Sys_Milliseconds' clock, for the button that the key
// presses (IN_KeyDown, IN_KeyUp). The time is the one the raw input thread saw the change at, which doesn't wait for the
// game to pump its messages; for a key it didn't see, the time the message was handled. A time that isn't close to the
// frame (a key event left over from a stall) isn't used, and none is before the enhanced Com_Frame runs (P0080), whose
// com_frameTime is on this clock. Events in the queue carry the same time (g_wv.sysMsgTime).

#include <windows.h>

#include "client/client.h"
#include "client_mp/client_mp.h"
#include "enhanced/frame_limit.h"
#include "enhanced/raw_input.h"
#include "win32/win_local.h"

#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define WM_SYSKEYDOWN 0x0104
#define WM_SYSKEYUP 0x0105
#define RI_KEY_BREAK 1
#define KEY_RING 8
#define KEY_MATCH_MSEC 250

int Sys_Milliseconds();
unsigned char MapKey(LPARAM lParam, WPARAM wParam);  // src/win32/win_wndproc.cpp
extern int com_frameTime;

// Raw changes per virtual key: filled by the raw input thread, emptied by the window's (not static: tests read them)
struct KeyChange
{
	int time;
	bool down;
};
KeyChange in_keyRing[256][KEY_RING];
unsigned char in_keyHead[256];
unsigned char in_keyTail[256];

// The last change of each key in each direction, by the engine's key number, until a button takes it
struct KeyTime
{
	int time;
	bool valid;
};
KeyTime in_keyTimes[256][2];

// The raw input thread. Only the keys of the game itself: with its window in front, and only when they change.
void IN_RawKeyAdd(const RawKeyboard *key)
{
	const int vk = key->VKey;
	if (!g_wv.hasFocus || vk <= 0 || vk >= 0xFF)  // 0xFF: part of an escape sequence, not a key
		return;
	const unsigned char head = in_keyHead[vk];
	const bool down = !(key->Flags & RI_KEY_BREAK);
	if (head != __atomic_load_n(&in_keyTail[vk], __ATOMIC_ACQUIRE) && in_keyRing[vk][(head - 1) % KEY_RING].down == down)
		return;  // auto-repeat
	if ((unsigned char)(head - __atomic_load_n(&in_keyTail[vk], __ATOMIC_ACQUIRE)) >= KEY_RING)
		return;  // the window doesn't take them: its messages have their own times
	in_keyRing[vk][head % KEY_RING] = {Sys_Milliseconds(), down};
	__atomic_store_n(&in_keyHead[vk], (unsigned char)(head + 1), __ATOMIC_RELEASE);
}

// The first raw change in the message's direction and close to now; those before it are out of step and dropped
static int IN_RawKeyTime(int vk, bool down, int now)
{
	unsigned char tail = in_keyTail[vk];
	const unsigned char head = __atomic_load_n(&in_keyHead[vk], __ATOMIC_ACQUIRE);
	int time = now;
	while (tail != head)
	{
		const KeyChange change = in_keyRing[vk][tail % KEY_RING];
		tail++;
		if (change.down == down && now - change.time <= KEY_MATCH_MSEC && change.time <= now)
		{
			time = change.time;
			break;
		}
	}
	__atomic_store_n(&in_keyTail[vk], tail, __ATOMIC_RELEASE);
	return time;
}

// Before the window procedure handles a message (VkMainWndProc)
void IN_TimeMessage(UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	int time = Sys_Milliseconds();
	const bool down = uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN;
	if (down || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP)
	{
		if (wParam < 256 && !(down && (lParam & 0x40000000)))  // bit 30: the key was down already, a repeat
		{
			time = IN_RawKeyTime((int)wParam, down, time);
			KeyTime *keyTime = &in_keyTimes[MapKey(lParam, wParam)][down];
			keyTime->time = time;
			keyTime->valid = true;
		}
	}
	g_wv.sysMsgTime = time ? time : 1;  // 0 is "now" to Sys_QueEvent
}

// The time to give a button whose handler got `frameTime`
static unsigned int IN_ButtonTime(int key, bool down, unsigned int frameTime)
{
	if (frameTime != (unsigned int)com_frameTime || key < 0 || key >= 256)
		return frameTime;  // not a key's own time (CL_UseReload and the like give 0)
	if ((int)(com_frameStartUs / 1000) != com_frameTime)
		return frameTime;  // the original's Com_Frame counts com_frameTime, on a clock that began at another moment
	KeyTime *keyTime = &in_keyTimes[key][down];
	const int age = (int)(frameTime - (unsigned int)keyTime->time);
	const bool valid = keyTime->valid && age <= KEY_MATCH_MSEC && age >= -KEY_MATCH_MSEC && keyTime->time;
	keyTime->valid = false;
	return valid ? (unsigned int)keyTime->time : frameTime;
}

// Store 14030EE50 (src/client_mp/cl_input.cpp), enhanced: pressed when the key was
void IN_KeyDown(kbutton_t *b, int k, unsigned int downtime)
{
	downtime = IN_ButtonTime(k, true, downtime);
	if (k == b->down[0] || k == b->down[1])
		return;
	if (!b->down[0])
		b->down[0] = k;
	else if (!b->down[1])
		b->down[1] = k;
	else
		return;
	if (b->active)
		return;
	b->downtime = downtime;
	b->active = true;
	b->wasPressed = true;
}

// Store 14030EE80, enhanced: released when the key was
void IN_KeyUp(kbutton_t *b, int k, unsigned int uptime)
{
	uptime = IN_ButtonTime(k, false, uptime);
	if (b->down[0] == k)
		b->down[0] = 0;
	else if (b->down[1] == k)
		b->down[1] = 0;
	else
		return;
	if (b->down[0] || b->down[1])
		return;
	b->active = false;
	if (uptime)
	{
		// released before the last CL_KeyState of the frame counted it to com_frameTime: nothing is taken back
		const int held = (int)(uptime - b->downtime);
		if (held > 0)
			b->msec += held;
	}
	else
	{
		b->msec += frame_msec / 2;
	}
}

#endif
