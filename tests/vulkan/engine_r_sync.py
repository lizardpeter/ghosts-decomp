"""R_SyncGpu over Vulkan (enhanced/gfx_vk/r_sync.cpp, records/patches.tsv P0081).

What must hold: a lost device is all it handles when there is one; the last frame's present is waited for first, then
the display, then com_maxfps' exact start, and the late input comes after all of them; with r_renderOverlap a frame may
still be with the render thread; a registered frame that is never presented costs one bounded wait, not one each frame;
a display that stops is waited for once and then only asked.
"""
import struct

from syms import static, va
from win32_display import CURRENT, Callbacks, _ret, arg

SYNC = "?R_SyncGpu@@YAXP6AH_K@Z@Z"
SRC = "gfx_d3d/r_init.cpp"
LOCALS = {"r_renderOverlap": 8, "s_lastFrameStartUs": 8, "s_renderWaitEndUs": 8, "s_lostFrames": 4, "s_displayStalled": 1}


class Run:
    def __init__(self, env, overlap=0):
        self.env, self.overlap = env, overlap
        self.keep = {env.data(n): bytes(size) for n, size in LOCALS.items()}

    def frame(self, registered=10, presented=9, presents_at=300, start=5000, display=0, lost=False, sound=0, hz=(60, 1),
              wait_count=1, never=False, msec=0):
        """One R_SyncGpu at time 0 us. The render thread presents at `presents_at`, the display shows the frame before
        at `display` (None: never)."""
        env, log, clock = self.env, [], {"now": 0}
        m = env.machine
        swap, submitted = va("g_gpuSwapFrame"), static(SRC, "g_gpuSubmitSwapFrame")

        def setup(w):
            CURRENT["m"] = w.m
            dvar = w.alloc(bytes(0x60))
            w.write(dvar + 0x10, bytes([self.overlap]))
            self.dvar = dvar
            for a, b in self.keep.items():
                w.write(a, b)
            if any(self.keep[env.data("r_renderOverlap")]):
                w.u64(env.data("r_renderOverlap"), dvar)
            w.u32(static(SRC, "g_frontEndSwapFrame"), registered)
            w.u32(submitted, presented)
            w.u32(swap, presented)
            w.u32(static(SRC, "g_gpuFrameWait"), 1)
            w.write(va("msecPerRawTimerTick"), struct.pack("<d", 1e-6))
            w.u32(va("unk_14B2C59A0"), sound)
            w.u32(va("g_maxFpsWaitTime"), msec)
            w.write(va("vidConfig") + 0x18, struct.pack("<2I", *hz))
            w.write(env.data("com_frameStartUs"), struct.pack("<q", start))
            w.m.on_import("kernel32.dll!SetWaitableTimer", lambda mu: _ret(mu, 1))

        def render_thread():
            if clock["now"] >= presents_at and not never:
                m._emulated_write(submitted, struct.pack("<I", registered))

        def micros(mu):
            clock["now"] += 1
            render_thread()
            return clock["now"]

        def workers(mu):
            predicate = arg(mu, 0)
            log.append(("workers", predicate, clock["now"]))
            # as the real one does: ask, wait, ask again

            def run():
                while not (yield predicate, []) & 0xFFFFFFFF:
                    clock["now"] += 100
                    render_thread()
                    if clock["now"] > 3_000_000:
                        raise AssertionError("R_SyncGpu never stops waiting")
                return 0
            Callbacks(m).run(mu, run())

        def present_wait(mu):
            log.append(("display", arg(mu, 0) & 0xFFFFFFFF, arg(mu, 1), clock["now"]))
            shown = display is not None and display <= clock["now"] + arg(mu, 1) // 1000
            clock["now"] = clock["now"] + (arg(mu, 1) // 1000 if not shown else max(0, display - clock["now"]))
            return int(shown)

        def named(name, result=None):
            def call(mu):
                log.append((name, clock["now"]))
                return result(mu) if callable(result) else result
            return call

        def sleep(mu):
            log.append(("sleep", clock["now"]))
            until, spin, most = arg(mu, 0), arg(mu, 1), arg(mu, 2)
            left = until - clock["now"]
            if left <= 0:
                return 0
            clock["now"] += max(1, min(left - spin, most)) if left > spin else 10
            return 1
        value, _, written, _ = env.call(SYNC, [0], "void", setup, {
            "?R_CheckLostDevice@@YA_NXZ": named("lost?", 0 if lost else 1),
            "?Dvar_RegisterBool@@YAPEBUdvar_t@@PEBD_NI0@Z": named("register", lambda mu: self.dvar),
            "?Sys_Microseconds@@YA_JXZ": micros,
            "?sub_14046F5C0@@YAHXZ": lambda mu: int(wait_count <= 1),
            "?R_ProcessWorkerCmdsWithTimeout@@YAXP6AHXZH@Z": workers,
            "?GfxVk_WaitForPresent@@YA_NI_K@Z": present_wait,
            "?sub_140316AD0@@YAXH@Z": named("sound"),
            "?Sys_LoadingKeepAlive@@YAXXZ": named("pump"),
            "?R_VkUpdateFullscreen@@YAXXZ": named("fullscreen"),
            "?Com_SleepUntilUs@@YA_N_J00@Z": sleep,
            "?CL_DispatchLateInput@@YAXXZ": named("input")})
        assert value is None, value
        for a, b in self.keep.items():
            self.keep[a] = b"".join(written.get(a + i, b[i:i + 1]) for i in range(len(b)))
        self.written = written
        return log, clock["now"]


def names(log):
    return [e[0] for e in log]


def test_order(env):
    log, now = Run(env).frame(presents_at=300, display=2000, start=9000, sound=1)
    n = names(log)
    assert n[:5] == ["lost?", "register", "fullscreen", "workers", "display"], n
    first_display = next(e for e in log if e[0] == "display")
    assert first_display[1:3] == (1, 1000000) and first_display[3] >= 300, log
    assert n.count("sound") == 1 and n[-1] == "input" and n.count("input") == 1, n
    assert n.index("display") < n.index("sound") < n.index("sleep"), n
    assert 9000 <= now <= 9060, now


def test_late_frame_doesnt_wait_for_the_cap(env):
    log, now = Run(env).frame(presents_at=300, start=0)
    assert names(log)[-1] == "input" and now < 1000, (log, now)
    assert names(log).count("sleep") == 1  # asked once: the time has come


def test_original_frame_cap(env):
    run = Run(env)
    run.frame(start=7000)
    _, now = run.frame(start=7000, msec=11)  # Com_Frame didn't set a new start: its 11 ms
    assert 11_000 <= now < 11_100, now
    _, now = run.frame(start=7000, msec=0)
    assert now < 1000, now


def test_lost_device(env):
    assert names(Run(env).frame(lost=True)[0]) == ["lost?"]


def test_one_frame_at_a_time(env):
    log, _ = Run(env).frame(presents_at=4000, start=0)
    assert next(e for e in log if e[0] == "display")[3] >= 4000, log
    log, _ = Run(env, overlap=1).frame(presents_at=4000, start=0)
    assert next(e for e in log if e[0] == "display")[3] < 1000, log
    # r_renderOverlap still lets only one frame be ahead, as the original
    log, _ = Run(env, overlap=1).frame(registered=11, presented=9, presents_at=4000, start=0)
    assert next(e for e in log if e[0] == "display")[3] >= 4000, log


def test_dropped_frame_costs_one_wait(env):
    run = Run(env)
    _, now = run.frame(never=True, start=0)
    assert 100_000 <= now < 110_000, now
    for frame in range(3):  # the counters stay one apart; the next frames are waited for as usual
        _, now = run.frame(registered=11 + frame, presented=10 + frame, never=True, start=0)
        assert now < 1000, (frame, now)
    run.frame(registered=11, presented=11, start=0)  # made equal again
    _, now = run.frame(registered=12, presented=11, presents_at=3000, start=0)
    assert now >= 3000, now


def test_display_stops(env):
    run = Run(env)
    log, now = run.frame(display=None, start=0)
    assert 50_000 <= now < 55_000 and "pump" in names(log), now
    log, now = run.frame(display=None, start=0)
    waits = [e for e in log if e[0] == "display"]
    assert len(waits) == 1 and waits[0][2] == 0 and now < 1000, (waits, now)  # only asked
    log, now = run.frame(display=0, start=0)
    assert [e[2] for e in log if e[0] == "display"] == [0]
    log, _ = run.frame(display=0, start=0)
    assert [e[2] for e in log if e[0] == "display"] == [1000000]  # it moves again: waited for again
    _, now = Run(env).frame(display=None, start=0, hz=(24, 1))
    assert 83_000 <= now < 87_000, now
