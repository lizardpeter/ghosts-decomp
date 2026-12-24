"""P0091 (B0014, B0062): packets to another machine every 8 ms on average whatever the frame rate, carrying every command.

CL_SendCmd runs once a frame for a second of frames; commands come on P0016's 5 ms grid. CL_WritePacket is a model that
does what the original does to the state: the sequence, and the out-packet's time and command number.
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from syms import va  # noqa: E402

SEND = "?CL_SendCmd@@YAXW4LocalClientNum_t@@@Z"
WRITE = "?CL_WritePacket@@YAXW4LocalClientNum_t@@@Z"
CMDNUMBER, MASK, OUT = 0x5428, 0xE034, 0xE044
NETCHAN = 0x40148
LOOPBACK, IP = 2, 4
CONNECTED, ACTIVE = 5, 10
START = 5000


class Client:
    def __init__(self, env, remote=IP, state=ACTIVE, mode=0):
        self.env, self.remote, self.state, self.mode = env, remote, state, mode
        self.seq, self.cmd, self.packets = 1, 100, []
        self.out = [(0, 0, START - 1000)] * 16
        self.last_send = START - 1000
        self.clock = bytes(8)

    def frame(self, now):
        env, sent = self.env, []

        def setup(w):
            cl, clc = va("clients"), va("clientConnections")
            w.u32(va("clientUIActives") + 8, self.state)
            w.u32(va("unk_143E96824"), self.mode)
            w.u32(cl + CMDNUMBER, self.cmd)
            w.u32(cl + MASK, 15)
            w.write(cl + OUT, b"".join(struct.pack("<iii", *p) for p in self.out))
            w.u32(clc + 0x1C, self.last_send)
            w.u32(clc + NETCHAN, self.seq)
            w.u32(clc + NETCHAN + 0x10, self.remote)
            w.u32(va("cls") + 0x120, now)
            d = w.alloc(bytes(0x60))
            w.u32(d + 0x10, 30)
            w.u64(va("cl_maxpackets"), d)
            w.write(env.data("cl_packetClock"), self.clock)
        clock = {}

        def write(mu):
            sent.append(1)

        value, _, written, _ = env.call(SEND, [0], "void", setup, {WRITE: write})
        assert value is None, value
        at = env.data("cl_packetClock")
        self.clock = b"".join(written.get(at + i, self.clock[i:i + 1]) for i in range(8))
        assert len(sent) <= 1
        if sent:
            self.out[self.seq & 15] = (self.cmd, 0, now)
            self.packets.append((now, self.cmd))
            self.seq += 1
            self.last_send = now
        return bool(sent)

    def run(self, step, msec=1000):
        """Frames `step` ms long (a float: the clock is whole ms); commands on the 5 ms grid."""
        t, first = 0.0, self.cmd
        while t < msec:
            now = int(START + t)
            self.cmd = first + (now - START) // 5
            self.frame(now)
            t += step
        return self.packets


def test_rate_does_not_depend_on_the_frame_rate(env):
    for fps in (1000, 500, 333, 240, 200, 165, 144, 130):
        n = len(Client(env).run(1000 / fps))
        assert 112 <= n <= 127, (fps, n)
    for fps in (60, 100, 120):
        n = len(Client(env).run(1000 / fps))
        assert abs(n - fps) <= 1, (fps, n)


def test_every_command_goes_out_soon_and_within_a_packet(env):
    for fps in (1000, 240, 144, 60, 20):
        packets = Client(env).run(1000 / fps)
        worst = max(1000 / fps, 8) + 5
        for (t0, c0), (t1, c1) in zip(packets, packets[1:]):
            assert c1 > c0, "a packet without a new command"
            assert t1 - t0 <= worst + 2, (fps, t0, t1)
            assert (c1 - c0) * 3 <= 32 or fps == 20, "cl_packetdup's copies fit too"


def test_idle_and_stalls(env):
    c = Client(env)
    c.frame(START)
    # no new command: nothing for 50 ms, then a packet
    assert [t for t in range(1, 80) if c.frame(START + t)] == [50]
    # after a stall the packets it missed aren't owed
    c.cmd += 1
    n = 0
    for t in range(700, 740):
        c.cmd += 1
        n += c.frame(START + t)
    assert n <= 6, n
    # the clock going back (a new connection) starts over
    c.cmd += 1
    assert c.frame(START - 3000)


def test_the_original_rules_stay(env):
    assert len(Client(env, remote=LOOPBACK).run(1, 50)) == 50
    assert len(Client(env, state=CONNECTED).run(1, 50)) <= 1
    assert not Client(env, mode=2).run(1, 50)
    assert not Client(env, state=1).run(1, 50)  # a cinematic
