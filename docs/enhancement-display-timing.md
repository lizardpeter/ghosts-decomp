# Display, frame timing and input latency: Black Ops 2's enhancements in Ghosts

What black-ops-2-decomp's display and timing enhancements became here. Addresses are the Microsoft Store build's
(`iw6mp64_MSStore_ship`). The patches named P008x are records/patches.tsv's; what a frame does is in docs/frame.md. The new
code is in the Vulkan build (enhanced/gfx_vk, docs/vulkan.md); the Direct3D build only shares the frame cap.

| Black Ops 2 | Here | State |
| --- | --- | --- |
| P0004 key events to the millisecond on the game's clock | `IN_KeyDown` 14030EE50, `IN_KeyUp` 14030EE80, the window procedure | P0084 |
| P0006 the frame cap to the microsecond | `Com_Frame_Try_Block_Function` 140460400 | P0080 |
| P0007 wait for the display before input is read | `R_SyncGpu` 1406327D0 | P0081 (Direct3D: P0004) |
| P0008 the idle render thread blocks instead of polling | `RB_RenderThread` 140674A80 | not needed: see below |
| P0009 one frame on the CPU at a time | `R_SyncGpu`, `RB_SwapBuffers` 140675C50 | P0081 |
| P0028 native resolution by default, a refresh rate setting | `R_EnumDisplayModes` 14062FC90, `R_CreateGameWindow` 14062F930 | native size: the original already; the rate: P0083 |
| P0028 every mode listed | `R_EnumDisplayModes` | mostly: see below |
| P0029 DPI awareness; borderless when exclusive is refused | the exe's manifest; `R_CreateGameWindow` | DPI: not needed (the manifest says PerMonitorV2); fallback: P0082 |
| P0034, P0042, P0119 the Direct3D renderer's rates and restarts | | not done: the Direct3D path stays as it is |
| exclusive fullscreen over Vulkan | the window procedure, enhanced/gfx_vk/r_fullscreen.cpp | P0082 |

## Functions rebuilt for it

- `MainWndProc` 140552660, `MapKey` 140552F00, 140535730 (src/win32/win_wndproc.cpp); `Sys_CheckQuitRequest`
  14054D890, 14054E790, `Sys_AllowVidRestart` 14054D000 (src/win32/win_main.cpp); 140632B70 (src/gfx_d3d/r_init.cpp).
- `Com_Frame` 140460380, `Com_Frame_Try_Block_Function` 140460400, `Com_StartHunkUsers` 140463320
  (src/qcommon/common.cpp). `Com_FrameLimit` there is part of the original body, a function of its own so that the
  enhanced build can replace only it.
- `CL_GamepadButtonEvent` 14030AAB0 (src/client/cl_gamepad.cpp) and `Key_ClearStates` 140310760, which the window
  procedure calls; the source was the PS4 server's.
- `RB_RenderThread` 140674A80 and its frame 140674970, 1406700E0, 1406700D0 (src/gfx_d3d/rb_backend.cpp).

Still to rebuild around them: `Com_EnterError` 14045FA80, `Com_ErrorCleanup` 14045FB80, `CL_ExecBinding` 14030BC00,
`SCR_UpdateScreen` 14031B6A0.

## A frame's wait (Vulkan)

`R_SyncGpu` runs once a client frame, before the frame reads its input, and does all the waiting:

1. The render thread has presented the last frame, so a frame's input, simulation and submission run back to back.
   `r_renderOverlap 1` lets them overlap as the original does: more frames when the CPU is the limit, more latency.
2. The display shows the present before the last one (`VK_KHR_present_wait`): one frame queued at most. Without the
   extension, `Present` returning already means the frame before it has left the GPU (two frame slots).
3. `com_maxfps`: `Com_FrameLimit` says when the frame starts, to the microsecond.
4. The keys and buttons that arrived meanwhile (P0009).

The patches depend on each other: P0080 needs the enhanced clock (`Sys_Milliseconds` 14054FE20, P0026) installed too,
because com_frameTime is then on that clock, and a cap above 100 needs P0013. P0084 does nothing without P0080.
`com_frameStartUs` is only new when the enhanced `Com_Frame_Try_Block_Function` is installed. Without it `R_SyncGpu` waits
the original's `g_maxFpsWaitTime` milliseconds.

## The idle render thread

Black Ops 2's render thread polls with `Sleep(0)`. Ghosts' doesn't: with nothing to do it is in
`R_ProcessWorkerCmdsWithTimeout`, which blocks on `backendEvent[0]` for a millisecond at a time (`Sys_WakeRenderer` sets that
event too), or, without `sys_smp_allowed`, on `backendEvent[1]` for 10 ms at a time.

## Fullscreen

`r_displayMode` 0 takes the monitor `r_monitor` names: its mode is set to `r_mode` at `r_refreshRate`
(0, the default, is the highest it has there), the window covers it, and the render thread takes the display before its next
frame. Losing the focus undoes it and minimizes the window. `r_refreshRates` and `r_displayRefreshRate` are for the menus;
the original's `r_displayRefresh` has never done anything (B0153).

More than 256 modes on one monitor: the enhanced `R_EnumDisplayModes` (P0040) keeps the 256 largest, so the native size
is there and the smallest may not be.

## What hasn't been checked

- Exclusive fullscreen, `VK_KHR_present_wait` and the display mode changes have only run against models of the driver and
  of Windows (tests/vulkan/engine_*.py). Mesa's software driver, which tests/vulkan/run.py uses, has neither extension.
- No latency or frame time has been measured.
