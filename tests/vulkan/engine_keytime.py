"""Key events timed to the millisecond on the game's clock (enhanced/gfx_vk/win_keytime.cpp, records/patches.tsv P0084).

What must hold: a button's press and release times are when its key changed (the raw input thread's time, else the
message's handling), so a key pressed in the middle of a frame moves the player for the rest of it; auto-repeats, keys
out of step, stale times and callers that pass another time change nothing.
"""
import struct

from syms import va
from win32_display import CURRENT, _ret

RAW = "?IN_RawKeyAdd@@YAXPEBURawKeyboard@@@Z"
MESSAGE = "?IN_TimeMessage@@YAXI_K_J@Z"
DOWN, UP = "?IN_KeyDown@@YAXPEAUkbutton_t@@HI@Z", "?IN_KeyUp@@YAXPEAUkbutton_t@@HI@Z"
STATE = "?CL_KeyState@@YAMPEAUkbutton_t@@@Z"
MILLIS = "?Sys_Milliseconds@@YAHXZ"
WM_KEYDOWN, WM_KEYUP = 0x100, 0x101
BUTTON = 0x505000  # a kbutton_t in the harness's scratch memory
VK_W, K_W = 0x57, ord("w")
W_LPARAM = 0x110001


class Keys:
    def __init__(self, env, focus=1, exact=True):
        self.exact = exact  # the enhanced Com_Frame sets com_frameTime
        self.env, self.focus, self.mem = env, focus, {}
        self.button = bytes(0x14)

    def call(self, symbol, args, now, frame=0, frame_msec=0, ret="void"):
        env = self.env
        button = [self.button]

        def setup(w):
            CURRENT["m"] = w.m
            for a, b in self.mem.items():
                w.write(a, b)
            w.u32(va("g_wv") + 0x28, self.focus)
            w.u32(va("com_frameTime"), frame & 0xFFFFFFFF)
            w.u32(va("frame_msec"), frame_msec)
            w.write(env.data("com_frameStartUs"), struct.pack("<q", frame * 1000 + 300 if self.exact else 0))
            w.m.mu.mem_write(BUTTON, button[0])
            w.m.on_import("user32.dll!MapVirtualKeyA", lambda mu: _ret(mu, 0))
        value, _, written, _ = env.call(symbol, args, ret, setup, {MILLIS: lambda mu: now})
        self.mem.update(written)
        self.button = bytes(env.machine.mu.mem_read(BUTTON, 0x14))
        return value

    def raw(self, now, down, vk=VK_W):
        report = struct.pack("<HHHHII", 0x11, 0 if down else 1, 0, vk, 0, 0)
        self.call(RAW, [report], now)

    def message(self, now, down, repeat=False, vk=VK_W):
        self.call(MESSAGE, [WM_KEYDOWN if down else WM_KEYUP, vk, W_LPARAM | (0x40000000 if repeat else 0)], now)

    def sys_msg_time(self):
        a = va("g_wv") + 0x40
        return struct.unpack("<I", b"".join(self.mem.get(a + i, b"\0") for i in range(4)))[0]

    def state(self, frame, frame_msec):
        return self.call(STATE, [BUTTON], frame, frame, frame_msec, "float")


def test_partial_frames(env):
    k = Keys(env)
    k.raw(1003, True)                    # W goes down 3 ms into a 10 ms frame
    k.message(1009, True)                # the message is pumped at its end
    assert k.sys_msg_time() == 1003
    k.call(DOWN, [BUTTON, K_W, 1000], 1009, frame=1000)
    assert abs(k.state(1010, 10) - 0.7) < 1e-6
    assert k.state(1020, 10) == 1.0
    k.raw(1024, False)
    k.message(1029, False)
    k.call(UP, [BUTTON, K_W, 1020], 1029, frame=1020)
    assert abs(k.state(1030, 10) - 0.4) < 1e-6
    assert k.state(1040, 10) == 0.0


def test_without_raw_input_the_message_counts(env):
    k = Keys(env)
    k.message(1006, True)
    k.call(DOWN, [BUTTON, K_W, 1000], 1008, frame=1000)
    assert abs(k.state(1010, 10) - 0.4) < 1e-6


def test_not_recorded_without_the_focus(env):
    k = Keys(env, focus=0)
    k.raw(1003, True)
    k.message(1009, True)
    assert k.sys_msg_time() == 1009


def test_repeats_and_missed_changes(env):
    k = Keys(env)
    k.raw(1003, True)
    k.message(1004, True)
    for now in range(1500, 1800, 30):
        k.raw(now, True)
        k.message(now + 2, True, repeat=True)
    k.raw(1807, False)
    k.message(1809, False)
    assert k.sys_msg_time() == 1807
    k.raw(2000, True)                    # a press whose message never came
    k.raw(2010, False)
    k.message(2012, False)
    assert k.sys_msg_time() == 2010
    k.raw(3000, True)
    k.message(3400, True)                # too far apart to be the same press
    assert k.sys_msg_time() == 3400


def test_nothing_without_the_exact_frame_time(env):
    k = Keys(env, exact=False)
    k.message(1003, True)
    k.call(DOWN, [BUTTON, K_W, 1000], 1005, frame=1000)
    assert struct.unpack("<I", k.button[8:12])[0] == 1000, k.button


def test_other_times_are_kept(env):
    k = Keys(env)
    k.message(1003, True)
    k.call(DOWN, [BUTTON, K_W, 0], 1005, frame=1000)     # CL_UseReload gives 0
    assert struct.unpack("<I", k.button[8:12])[0] == 0, k.button
    k = Keys(env)
    k.message(1003, True)
    k.call(DOWN, [BUTTON, K_W, 950], 1005, frame=1000)   # a time that isn't the frame's is the caller's own
    assert struct.unpack("<I", k.button[8:12])[0] == 950, k.button
    k = Keys(env)
    k.message(1003, True)
    k.call(DOWN, [BUTTON, K_W, 5000], 5000, frame=5000)  # a stall: not this frame's
    assert struct.unpack("<I", k.button[8:12])[0] == 5000, k.button
