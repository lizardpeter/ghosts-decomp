// enhanced/qcommon/com_frame_limit.cpp: the frame cap exact to the microsecond (records/patches.tsv P0080).
//
// The original turns com_maxfps into a whole number of milliseconds a frame must last (85 is 11 ms: 90.9 fps, 144 is
// 6 ms: 166.7) and counts them from the last frame, so what a frame starts late is lost for good. Here the frames
// start on a cadence: frame k is due at t0 + k * 1000000 / com_maxfps microseconds, the fraction carried, so 144 is 144.
// A frame that starts late by less than a period keeps the cadence (the next one is due on time); one that is later
// than that starts the cadence again. The game's millisecond clock still moves by at least 1 ms a frame, and
// com_frameTime is still the millisecond the frame starts in, so every reader keeps its meaning; g_maxFpsWaitTime is
// the wait in milliseconds, for the Direct3D R_SyncGpu, and com_frameStartUs the exact start, for the Vulkan one.
//
// A time scale below 0.1 lowers the cap as in the original (Com_AdjustMaxFPS).

#include <windows.h>

#include "enhanced/frame_limit.h"
#include "enhanced/render_time.h"
#include "qcommon/dvar.h"

extern const dvar_t *com_maxfps;
extern float com_timescaleValue;
extern int com_frameTime;
extern int g_maxFpsWaitTime;

long long com_frameStartUs;

// The cadence (not static: tests set it)
long long com_nextFrameUs;     // when the next frame is due
int com_nextFrameFraction;     // and the fraction of a microsecond after that, in 1 / com_cadenceFps
int com_cadenceFps;            // the cap it runs at, 0: none yet

static int Com_FrameRateCap()
{
	int maxFPS = com_maxfps->current.integer;
	if (com_timescaleValue < 0.1f)
	{
		int slowMaxFPS = (int)(com_timescaleValue * 320.0f);
		if (slowMaxFPS < 1)
			slowMaxFPS = 1;
		if (maxFPS == 0 || slowMaxFPS < maxFPS)
			maxFPS = slowMaxFPS;
	}
	return maxFPS > 0 ? maxFPS : 0;
}

// src/qcommon/common.cpp's Com_FrameLimit (part of Store 140460400): the frame's time since the last one in
// milliseconds. The least time is the cadence's, not minMsec.
int Com_FrameLimit(int minMsec)
{
	(void)minMsec;
	const int fps = Com_FrameRateCap();
	const long long now = Sys_Microseconds();
	long long start = now;

	if (fps)
	{
		const long long period = 1000000 / fps;
		const long long late = now - com_nextFrameUs;
		long long due = com_nextFrameUs;
		if (fps != com_cadenceFps || late > period || late < -period - 1)
		{
			due = now;
			com_nextFrameFraction = 0;
		}
		else if (late < 0)
		{
			start = due;
		}
		com_nextFrameFraction += 1000000 % fps;
		com_nextFrameUs = due + period;
		if (com_nextFrameFraction >= fps)
		{
			com_nextFrameFraction -= fps;
			com_nextFrameUs++;
		}
	}
	com_cadenceFps = fps;

	int startMsec = (int)(start / 1000);
	int msec = (int)((unsigned int)startMsec - (unsigned int)com_frameTime);
	if (msec < 1)
	{
		// the game's clock moves by at least 1 ms a frame
		start = (start / 1000 + 1) * 1000;
		startMsec = (int)(start / 1000);
		msec = 1;
	}
	com_frameStartUs = start;
	com_frameTime = startMsec;
	g_maxFpsWaitTime = (int)(start / 1000 - now / 1000);
	return msec;
}

// ---- the wait ---------------------------------------------------------------------------------------------

extern "C" {
HANDLE CreateWaitableTimerExW(void *lpTimerAttributes, const unsigned short *lpTimerName, DWORD dwFlags,
                              DWORD dwDesiredAccess);
BOOL SetWaitableTimer(HANDLE hTimer, const LARGE_INTEGER *lpDueTime, LONG lPeriod, void *pfnCompletionRoutine,
                      void *lpArgToCompletionRoutine, BOOL fResume);
DWORD WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds);
}
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x2
#define TIMER_ALL_ACCESS 0x1F0003

static HANDLE s_frameTimer;
static bool s_frameTimerTried;

// Main thread only
bool Com_SleepUntilUs(long long until, long long spinUs, long long maxUs)
{
	const long long left = until - Sys_Microseconds();
	if (left <= 0)
		return false;
	if (!s_frameTimerTried)
	{
		s_frameTimerTried = true;
		// Windows 10 1803 and later; without one the caller spins (a plain timer would sleep up to a scheduler tick)
		s_frameTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	}
	long long sleep = left - spinUs;
	if (sleep > maxUs)
		sleep = maxUs;
	if (s_frameTimer && sleep > 0)
	{
		LARGE_INTEGER due;
		due.QuadPart = -sleep * 10;  // relative, in 100 ns
		if (SetWaitableTimer(s_frameTimer, &due, 0, nullptr, nullptr, 0))
			WaitForSingleObject(s_frameTimer, (DWORD)(maxUs / 1000 + 2));
	}
	return true;
}
