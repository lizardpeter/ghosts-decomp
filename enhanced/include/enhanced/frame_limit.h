// enhanced/include/enhanced/frame_limit.h: com_maxfps to the microsecond (records/patches.tsv P0080).
#pragma once

// When the current frame starts, on Sys_Microseconds' clock: now, or later when com_maxfps holds it back
// (enhanced/qcommon/com_frame_limit.cpp). com_frameTime is its whole milliseconds. R_SyncGpu waits until then.
extern long long com_frameStartUs;

// Sleeps until less than `spinUs` microseconds before `until` (at most `maxUs`), on a high-resolution timer when Windows
// has one, then returns; false when the time has come. The caller spins out the rest.
bool Com_SleepUntilUs(long long until, long long spinUs, long long maxUs);
