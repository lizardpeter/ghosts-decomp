"""P0092 (B0172, B0173): a snapshot a game frame for remote clients, and sv_snapshotRate's rounds between frames.

The server thread's network loop runs against a model of the main thread: game frames every 50 ms, sv.timeResidual
counted at the main thread's own frame rate, the clock running on. SV_SendClientMessages is a fake that logs svs.time.
"""
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from harness import SCRATCH  # noqa: E402
from syms import va  # noqa: E402

LOOP = "?Com_ServerPacketEvent@@YAXXZ"
ROUND = "?SV_SnapshotsBetweenFrames@@YAXXZ"
MESSAGE = "?SV_SendMessageToClient@@YAXPEAUmsg_t@@PEAUclient_t@@@Z"
SEND = "?SV_SendClientMessages@@YAXXZ"
ARCHIVE = "?SV_UpdateArchiveSnapshot@@YAXXZ"
ARCHIVE_TIME = "?G_GetClientArchiveTime@@YAHH@Z"
CLOCK = "?Sys_Milliseconds@@YAHXZ"
STRIDE = 0x83568
MSG, MSGDATA, LARGE = SCRATCH + 0x1000, SCRATCH + 0x2000, SCRATCH + 0x20000


def _dvar(w, address, value, fmt="<i"):
    d = w.alloc(bytes(0x60))
    w.m.mu.mem_write(d + 0x10, struct.pack(fmt, value))  # not journaled: read back after the call
    w.u64(address, d)
    return d


def _nothing(mu):
    return 0


NETWORK = {s: _nothing for s in (
    "?NET_GetServerPacket@@YAHPEAUnetadr_s@@PEAUmsg_t@@@Z", "?NET_GetLoopPacket@@YAHW4netsrc_t@@PEAUnetadr_s@@PEAUmsg_t@@@Z",
    "?SV_ShouldDoBlockTest@@YAHXZ", "?SV_ProcessClientThinks@@YAXXZ", "?MSG_Init@@YAXPEAUmsg_t@@PEAEH@Z",
    "??0LargeLocal@@QEAA@_K@Z", "?GetBuf@LargeLocal@@QEAAPEAXXZ", "??1LargeLocal@@QEAA@XZ")}


class Server:
    def __init__(self, env, rate, state=2, running=1, migrating=0):
        self.env, self.rate, self.state, self.running, self.migrating = env, rate, state, running, migrating
        self.rounds, self.sent = bytes(12), []

    def loop(self, now, frame_time, level_time, residual, main_time):
        env, times, set_ints = self.env, [], []

        def setup(w):
            _dvar(w, env.data("sv_snapshotRate"), self.rate)
            _dvar(w, va("com_sv_running"), self.running)
            self.fps = _dvar(w, va("sv_network_fps"), 50)
            w.u32(va("sv_state"), self.state)
            w.u32(va("svs_time"), frame_time)
            w.u32(va("sv_levelTime"), level_time)
            w.u32(va("sv_timeResidual"), residual)
            w.u32(va("com_frameTime"), main_time)
            w.write(env.data("sv_snapshotRounds"), self.rounds)

        def send(mu):
            times.append(struct.unpack("<i", bytes(mu.mem_read(va("svs_time"), 4)))[0])
            assert bytes(mu.mem_read(env.data("sv_snapshotRounds") + 8, 4)) != bytes(4)

        fakes = {**NETWORK, SEND: send, CLOCK: lambda mu: now, ARCHIVE_TIME: _nothing,
                 "?SV_IsMigrating@@YA_NXZ": lambda mu: self.migrating,
                 "?Dvar_SetInt@@YAXPEBUdvar_t@@H@Z": lambda mu: set_ints.append(
                     (mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF))}
        value, _, written, _ = env.call(LOOP, [], "void", setup, fakes)
        assert value is None, value
        after = b"".join(written.get(va("svs_time") + i, b) for i, b in enumerate(struct.unpack("4c", struct.pack("<i", frame_time))))
        assert after == struct.pack("<i", frame_time), "svs.time is put back"
        # through the engine's setter: its integrity check ends the game when a dvar's memory changes any other way
        assert set_ints == [(self.fps, 200)], set_ints
        assert struct.unpack("<i", bytes(env.machine.mu.mem_read(self.fps + 0x10, 4)))[0] == 50
        at = env.data("sv_snapshotRounds")
        self.rounds = b"".join(written.get(at + i, self.rounds[i:i + 1]) for i in range(12))
        assert self.rounds[8:] == bytes(4)
        self.sent += times
        return times

    def run(self, main_step, msec=300, start=10000):
        """The loop every 5 ms; the main thread's frames `main_step` ms long; the game clock starts at 0 at `start`."""
        frame, residual, main_time, out = 0, 0, start, []
        for t in range(0, msec, 5):
            while main_time + main_step <= start + t:
                main_time += main_step
                residual += main_step
                while residual >= 50:
                    residual -= 50
                    frame += 50
            for time in self.loop(start + t, 1000 + frame, 1000 + frame, residual, main_time):
                out.append((t, time))
        return out


def test_rounds_come_on_time(env):
    for rate, main_step in ((60, 4), (100, 4), (60, 16), (100, 33), (40, 7)):
        rounds = Server(env, rate).run(main_step)
        times = [time for _, time in rounds]
        assert times == sorted(set(times)), "each later than the last"
        offsets = {k * 1000 // rate for k in range(1, 50) if 0 < k * 1000 // rate < 50}
        assert {(time - 1000) % 50 for time in times} <= offsets, (rate, times)
        for t, time in rounds:
            assert -5 <= t - (time - 1000) <= main_step + 5, (rate, main_step, t, time)
        # a host at 30 fps starts its game frames late, and their first rounds are then past
        assert len(times) >= len(offsets) * (5 if main_step < 20 else 3), (rate, times)


def test_no_rounds_when_not_asked_for(env):
    assert not Server(env, 20).run(4, 100)
    assert not Server(env, 100, state=1).run(4, 100)
    assert not Server(env, 100, running=0).run(4, 100)
    assert not Server(env, 100, migrating=1).run(4, 100)
    assert not Server(env, 100).loop(10020, 1000, 1050, 20, 10020), "a game frame is due"


def _clients(w, clients):
    for i, c in enumerate(clients):
        for at, v in c.items():
            w.write(va("svs_clients") + STRIDE * i + at, struct.pack("<i", v))
    w.u32(va("svs_clientCount"), len(clients))


def test_kill_cam_viewers_stay_on_game_frames(env):
    def setup(w):
        _dvar(w, env.data("sv_snapshotRate"), 100)
        _dvar(w, va("com_sv_running"), 1)
        for name, v in (("sv_state", 2), ("svs_time", 1000), ("sv_levelTime", 1000), ("sv_timeResidual", 25), ("com_frameTime", 10)):
            w.u32(va(name), v)
        _clients(w, [{0: 5, 0x41E88: 1001}, {0: 5, 0x41E88: 1001}, {0: 1, 0x41E88: 1001}])
    from unicorn.x86_const import UC_X86_REG_RCX
    fakes = {SEND: _nothing, CLOCK: lambda mu: 10, "?SV_IsMigrating@@YA_NXZ": _nothing,
             ARCHIVE_TIME: lambda mu: 4000 if mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF else 0}
    value, _, written, _ = env.call(ROUND, [], "void", setup, fakes)
    assert value is None, value
    due = lambda i: b"".join(written.get(va("svs_clients") + STRIDE * i + 0x41E88 + k, b"?") for k in range(4))
    assert due(0) == b"????" and due(2) == b"????" and due(1) == struct.pack("<i", 1050)


def _next(env, client, time, sending=0, count=8, size=400):
    """nextSnapshotTime (from time) and rateDelayed after a message to the client."""
    def setup(w):
        mu = w.m.mu
        mu.mem_write(MSG, struct.pack("<QQQiiQQQ", 0, MSGDATA, 0, 0x20000, 500, 0, 0, 0))
        _clients(w, [{0x41E9C: 4, **client}])
        w.u32(va("svs_time"), time)
        w.u32(va("svs_packetBackupCount"), count)
        w.u32(va("svs_packetBackupMask"), count - 1)
        for name, v in (("sv_local_client_snapshot_msec", -1), ("sv_remote_client_snapshot_msec", 100), ("sv_zlib_threshold", 1200)):
            _dvar(w, va(name), v)
        w.write(env.data("sv_snapshotRounds"), struct.pack("<iii", time // 50 * 50, 1, sending))
    fakes = {**NETWORK, "?GetBuf@LargeLocal@@QEAAPEAXXZ": lambda mu: LARGE, CLOCK: _nothing,
             "?SV_Netchan_Transmit@@YA_NPEAUclient_t@@PEAEH@Z": lambda mu: 1,
             "?MSG_WriteBitsCompress@@YAH_NPEBEPEAEH@Z": lambda mu: size - 4}
    value, _, written, _ = env.call(MESSAGE, [MSG, va("svs_clients")], "void", setup, fakes)
    assert value is None, value
    get = lambda at, old: struct.unpack("<i", b"".join(written.get(va("svs_clients") + at + k, struct.pack("<i", old)[k:k + 1])
                                                        for k in range(4)))[0]
    return get(0x41E88, client.get(0x41E88, 0)) - time, get(0xC, 0)


def test_when_the_next_snapshot_is_due(env):
    near = {0: 5, 8: 98, 0x18: 100, 0x28: 4, 0x41EA0: 25000}
    assert _next(env, near, 1000) == (1, 0), "every round there is; the next game frame at the latest"
    assert _next(env, near, 1016, sending=1) == (1, 0)
    far = {**near, 8: 95}
    assert _next(env, far, 1016, sending=1) == (34, 0), "half the ring on its way: game frames only"
    assert _next(env, far, 1000) == (50, 0)
    assert _next(env, far, 1016, sending=1, count=16) == (1, 0)
    assert _next(env, {**near, 8: 92}, 1000)[0] == 400, "nothing acknowledged: the original's backoff"
    assert _next(env, {**near, 0x41EA0: 5000}, 1000) == (89, 1), "a client's own low rate holds"
    assert _next(env, {**near, 0x28: 2}, 1000)[0] == -1, "a local client"
    assert _next(env, {**near, 0: 4}, 1000)[0] == 1000, "one still loading"


def test_the_archive_is_a_game_frames(env):
    for sending in (0, 1):
        calls = []

        def setup(w):
            w.u32(va("sv_state"), 2)
            w.write(env.data("sv_snapshotRounds"), struct.pack("<iii", 1000, 1, sending))
            w.u32(va("svsHeader_nextCachedSnapshotFrames"), 77)
        fakes = {**NETWORK, "?SV_ArchiveEnabled@@YAHXZ": lambda mu: 1,
                 "?SV_ArchiveSnapshot@@YAXPEAUmsg_t@@@Z": lambda mu: calls.append(1)}
        value, _, written, _ = env.call(ARCHIVE, [], "void", setup, fakes)
        assert value is None, value
        assert len(calls) == 1 - sending
        assert written[va("svs_nextCachedSnapshotFrames")] == bytes([77])
        assert (va("svs_archive_nextArchivedSnapshotFrames") in written) == (not sending)
