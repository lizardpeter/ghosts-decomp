"""com_maxfps to the microsecond (enhanced/qcommon/com_frame_limit.cpp, records/patches.tsv P0080).

What must hold: frames start on an exact cadence of 1000000 / com_maxfps microseconds, the fraction never lost (the
original gives whole milliseconds: 144 runs at 166.7 fps, 85 at 90.9); a frame a little late doesn't move the cadence and
one more than a period late starts it again; the game's millisecond clock moves by at least 1 ms a frame and com_frameTime
is the millisecond the frame starts in; without a cap, or with the time scale below 0.1, it does what the original does;
the wait sleeps on the high-resolution timer up to the last half millisecond.
"""
import struct

from syms import va
from win32_display import CURRENT, _ret, arg

LIMIT = "?Com_FrameLimit@@YAHH@Z"
SLEEP = "?Com_SleepUntilUs@@YA_N_J00@Z"
MICROS = "?Sys_Microseconds@@YA_JXZ"
STATE = {"com_frameStartUs": "q", "com_nextFrameUs": "q", "com_nextFrameFraction": "i", "com_cadenceFps": "i"}


class Frames:
    """Com_FrameLimit called frame after frame; its globals persist."""

    def __init__(self, env, fps, now, scale=1.0):
        self.env, self.fps, self.scale = env, fps, scale
        self.mem = {env.data(n): struct.pack("<" + f, 0) for n, f in STATE.items()}
        self.mem[va("com_frameTime")] = struct.pack("<i", now // 1000 - 1)
        self.mem[va("g_maxFpsWaitTime")] = bytes(4)

    def frame(self, now):
        def setup(w):
            CURRENT["m"] = w.m
            cap = w.alloc(bytes(0x60))
            w.u32(cap + 0x10, self.fps & 0xFFFFFFFF)
            w.u64(va("com_maxfps"), cap)
            w.write(va("com_timescaleValue"), struct.pack("<f", self.scale))
            for a, b in self.mem.items():
                w.write(a, b)
        msec, _, written, _ = self.env.call(LIMIT, [1], "int", setup, {MICROS: lambda mu: now})
        for a, b in self.mem.items():
            self.mem[a] = b"".join(written.get(a + i, b[i:i + 1]) for i in range(len(b)))
        start = struct.unpack("<q", self.mem[self.env.data("com_frameStartUs")])[0]
        time, = struct.unpack("<i", self.mem[va("com_frameTime")])
        wait, = struct.unpack("<i", self.mem[va("g_maxFpsWaitTime")])
        assert time == start // 1000 and msec >= 1 and wait == start // 1000 - now // 1000, (now, start, time, msec, wait)
        return start, msec


def test_exact_average(env):
    for fps in (30, 60, 85, 100, 144, 165, 239, 240, 360, 999, 1000):
        f = Frames(env, fps, 5_000_000)
        first, _ = f.frame(5_000_300)
        now, start = first, first
        total = 0
        for n in range(1, 300):
            start, msec = f.frame(now + 200)  # 200 us of work before the limiter looks at the clock
            total += msec
            assert start == first + n * 1000000 // fps, (fps, n, start - first)
            now = start
        assert abs(total - (start - first) / 1000) <= 1, (fps, total)


def test_late_frames(env):
    f = Frames(env, 100, 1_000_000)
    base, _ = f.frame(1_000_000)
    assert f.frame(base + 14_000)[0] == base + 14_000   # 4 ms late: starts at once
    assert f.frame(base + 14_100)[0] == base + 20_000   # and the cadence stays
    assert f.frame(base + 45_000)[0] == base + 45_000   # 15 ms late: more than a period, a new cadence
    assert f.frame(base + 46_000)[0] == base + 55_000


def test_cap_changes_and_clock_jumps(env):
    f = Frames(env, 60, 1_000_000)
    base, _ = f.frame(1_000_000)
    f.fps = 250
    now, _ = f.frame(base + 100)
    assert now == base + 1000  # a new cadence starts now, but the game's clock moves by 1 ms
    f.fps = 60
    assert f.frame(now + 90_000)[0] == now + 90_000
    back, msec = f.frame(500_000)  # the clock went back: no wait for the old due time
    assert back == 501_000 and msec == 1, (back, msec)


def test_uncapped(env):
    f = Frames(env, 0, 1_000_000)
    assert f.frame(1_007_300) == (1_007_300, 8)
    assert f.frame(1_007_600) == (1_008_000, 1)  # at least a millisecond, at its first microsecond
    assert f.frame(1_008_100) == (1_009_000, 1)


def test_slow_motion_lowers_the_cap(env):
    f = Frames(env, 0, 1_000_000, scale=0.05)  # 16 fps
    base, _ = f.frame(1_000_000 + 1000)
    assert f.frame(base + 100)[0] == base + 62_500
    f = Frames(env, 10, 1_000_000, scale=0.05)
    base, _ = f.frame(1_000_000 + 1000)
    assert f.frame(base + 100)[0] == base + 100_000


def _sleep(env, now, until, timer=0x660, set_ok=1, tried=False, spin=500, most=1000):
    calls = []

    def setup(w):
        CURRENT["m"] = w.m
        w.u64(env.data("s_frameTimer"), timer if tried else 0)
        w.write(env.data("s_frameTimerTried"), bytes([tried]))

        def on(name, result, log):
            def call(mu):
                calls.append((name, *log(mu)))
                _ret(mu, result)
            w.m.on_import("kernel32.dll!" + name, call)
        on("CreateWaitableTimerExW", timer, lambda mu: (arg(mu, 2) & 0xFFFFFFFF,))
        on("SetWaitableTimer", set_ok, lambda mu: (arg(mu, 0), struct.unpack("<q", bytes(mu.mem_read(arg(mu, 1), 8)))[0]))
        on("WaitForSingleObject", 0, lambda mu: (arg(mu, 0),))
    value = env.call(SLEEP, [until, spin, most], "char", setup, {MICROS: lambda mu: now})[0]
    return value & 1, calls


def test_sleep(env):
    made = ("CreateWaitableTimerExW", 2)
    assert _sleep(env, 1000, 1000) == (0, [])
    assert _sleep(env, 1000, 900) == (0, [])
    assert _sleep(env, 1000, 2100) == (1, [made, ("SetWaitableTimer", 0x660, -6000), ("WaitForSingleObject", 0x660)])
    assert _sleep(env, 1000, 9000, tried=True) == (1, [("SetWaitableTimer", 0x660, -10000), ("WaitForSingleObject", 0x660)])
    assert _sleep(env, 1000, 1400, tried=True) == (1, [])            # the last half millisecond is the caller's to spin
    assert _sleep(env, 1000, 2100, timer=0) == (1, [made])           # no such timer: never Sleep's coarse wait
    assert _sleep(env, 1000, 2100, set_ok=0, tried=True) == (1, [("SetWaitableTimer", 0x660, -6000)])
