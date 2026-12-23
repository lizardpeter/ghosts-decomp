// enhanced/gfx_vk/r_sync.cpp: R_SyncGpu over Vulkan, the frame's one wait (records/patches.tsv P0081).
#if defined(IW6_VULKAN)
//
// R_SyncGpu (Store 1406327D0, src/gfx_d3d/r_init.cpp) runs on the main thread once a client frame, before the frame
// reads its input. What it waits for here, in order, all of it before the input:
// 1. The render thread to finish the last frame and queue its present: one frame on the CPU at a time, so input,
//    simulation and submission of a frame run back to back and only the GPU overlaps them. The original lets the back
//    end of the last frame overlap this one, which is a higher frame rate when the CPU is the limit and up to a frame
//    more latency: r_renderOverlap 1 brings that back.
// 2. The display: the present before the last one is on screen (VK_KHR_present_wait), so at most one frame is queued
//    behind the one shown, as the Direct3D build's waitable swap chain gives (P0004). A driver without the extension
//    has the bound the renderer's frame slots give: a present returns once the frame before it has left the GPU
//    (GFXVK_FRAMES, vk_device.cpp).
// 3. com_maxfps, to the microsecond (com_frameStartUs, P0080): worker commands run while there is time, then a
//    high-resolution timer sleeps and the last half millisecond is spun.
// Then the keys and mouse buttons that arrived meanwhile are applied (CL_DispatchLateInput, P0009).
//
// Left out: the original's pacing term (at least 12 ms less the time since the last present, while a frame is in
// flight) which stood in for 1 and 2 at an assumed 83 Hz, and the credit for the time spent behind the back end, which
// made the com_maxfps wait longer by it.

#include <windows.h>

#include <iw6_static.h>

#include "client/client.h"
#include "enhanced/frame_limit.h"
#include "enhanced/render_time.h"
#include "gfx_d3d/r_init.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"
#include "r_fullscreen.h"
#include "vk_device.h"

#define IW6_SOURCE "gfx_d3d/r_init.cpp"

IW6_STATIC volatile long g_frontEndSwapFrame IW6_AT("", "g_frontEndSwapFrame");
IW6_STATIC int g_gpuFrameWait IW6_AT("", "g_gpuFrameWait");
extern volatile long g_gpuSwapFrame;
extern int g_maxFpsWaitTime;
extern double msecPerRawTimerTick;
extern int unk_14B2C59A0;             // a sound update is due (set by 14065BE30)
bool R_CheckLostDevice();
void sub_140316AD0(int unused);       // updates the sound system
int sub_14046F5C0();                  // qcommon/threads.cpp: g_renderWaitCount <= 1
void sub_140632BC0();                 // g_gpuSwapFrame up to the frames presented
void R_ProcessWorkerCmdsWithTimeout(int (*isDone)(), int timeout);
void Sys_LoadingKeepAlive();
void CL_DispatchLateInput();          // enhanced/client/cl_late_input.cpp
extern "C" unsigned long long __rdtsc();

const dvar_t *r_renderOverlap;

#define RENDER_WAIT_LIMIT_US 100000   // a registered frame that is never presented holds the game up once, no longer
#define WORKER_WAIT_MARGIN_US 2500    // the worker commands' own waits are 1 ms, and oversleep by up to another
#define SPIN_US 500

static long long s_renderWaitEndUs;
static int s_lostFrames;              // registered frames that were never presented (dropped after an error)
static bool s_displayStalled;         // the last wait for the display ran out: don't wait again until it moves

// Every registered frame has been presented, or as many as may be ahead with r_renderOverlap
static int R_FrameSubmitted()
{
	sub_140632BC0();
	const int ahead = (int)((unsigned long)g_frontEndSwapFrame - (unsigned long)g_gpuSwapFrame);
	if (!sub_14046F5C0() || ahead > g_gpuFrameWait)
		return 0;
	if (ahead < s_lostFrames)
		s_lostFrames = ahead > 0 ? ahead : 0;  // the counters were made equal again (R_FlushSwap)
	if (ahead <= s_lostFrames || r_renderOverlap->current.enabled)
		return 1;
	if (Sys_Microseconds() < s_renderWaitEndUs)
		return 0;
	s_lostFrames = ahead;
	return 1;
}

// How long the display may take before it counts as stopped (a minimized window): two refresh periods, 50 ms to 1 s
static long long R_DisplayTimeoutUs()
{
	const unsigned int numerator = vidConfig.displayFrequency[0];
	long long timeout = 50000;
	if (numerator)
	{
		const long long periods = 2000000ll * vidConfig.displayFrequency[1] / numerator;
		if (periods > timeout)
			timeout = periods > 1000000 ? 1000000 : periods;
	}
	return timeout;
}

static void R_WaitForDisplay()
{
	if (s_displayStalled)
	{
		s_displayStalled = !GfxVk_WaitForPresent(1, 0);
		return;
	}
	const long long end = Sys_Microseconds() + R_DisplayTimeoutUs();
	while (!GfxVk_WaitForPresent(1, 1000000))  // 1 ms at a time: the window's messages are pumped in between
	{
		if (Sys_Microseconds() >= end)
		{
			s_displayStalled = true;
			return;
		}
		Sys_LoadingKeepAlive();
	}
}

static long long s_frameStartUs;      // when this frame may start
static long long s_lastFrameStartUs;

static int R_FrameStartNear()
{
	return s_frameStartUs - Sys_Microseconds() <= WORKER_WAIT_MARGIN_US;
}

// One millisecond of the time-stamp counter, the deadline the original gives its work callback
static unsigned long long R_SyncGpuDeadline()
{
	return __rdtsc() + (unsigned long long)(1.0 / msecPerRawTimerTick);
}

void R_SyncGpu(int (*WorkCallback)(unsigned long long))
{
	if (!R_CheckLostDevice())
		return;
	if (!r_renderOverlap)
		r_renderOverlap = Dvar_RegisterBool("r_renderOverlap", false, DVAR_ARCHIVE,
		                                    "Prepare the next frame while the render thread still draws the last one: "
		                                    "a higher frame rate when the CPU is the limit, more latency");
	// com_maxfps' exact time for this frame, or, where the original's Com_Frame still counts it, its milliseconds
	s_frameStartUs = com_frameStartUs != s_lastFrameStartUs ? com_frameStartUs
	                                                        : Sys_Microseconds() + g_maxFpsWaitTime * 1000ll;
	s_lastFrameStartUs = com_frameStartUs;
	R_VkUpdateFullscreen();
	s_renderWaitEndUs = Sys_Microseconds() + RENDER_WAIT_LIMIT_US;
	while (WorkCallback && !R_FrameSubmitted() && WorkCallback(R_SyncGpuDeadline()))  // every caller passes null
		;
	R_ProcessWorkerCmdsWithTimeout(R_FrameSubmitted, 1);
	R_WaitForDisplay();
	if (unk_14B2C59A0)
	{
		unk_14B2C59A0 = 0;
		sub_140316AD0(0);
	}
	g_maxFpsWaitTime = 0;
	if (!R_FrameStartNear())
		R_ProcessWorkerCmdsWithTimeout(R_FrameStartNear, 1);
	while (Com_SleepUntilUs(s_frameStartUs, SPIN_US, 1000))
		__builtin_ia32_pause();
	CL_DispatchLateInput();
}

#endif
