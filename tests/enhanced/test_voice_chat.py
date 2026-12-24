"""P0065 (B0123 to B0126, B0128): voice chat is Opus at 48 kHz, with a decoder for each player and less delay.

The exe's own voice path runs around both codecs, frame by frame on one clock: Voice_Init, then CL_VoiceFrame every frame:
a microphone (a DirectSound capture buffer the driver fills), Record_QueueAudioDataForEncoding, CL_WriteVoicePacket; what it
hands to NET_OutOfBandVoiceData is the network's message. On the other side CL_VoicePacket reads the messages, and
CL_VoiceFrame plays a DirectSound buffer per player, whose cursor the driver moves and whose sound it keeps. For the
enhanced run the exe's functions jump to the DLL's, as in the package. Stood in for: who is in the session and may
hear whom, the dvars, and DirectSound. From black-ops-2-decomp's tests of its P0102 and P0103.
"""
import functools
import math
import random
import struct
import sys
from pathlib import Path

import numpy as np
import unicorn.x86_const as X
import x64_driver

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from offline import package  # noqa: E402

RATE, FRAME_MS, START = 48000, 16, 1000  # the test's sound; the game's frame; the clock's first millisecond
WIRE_ROOM = 1262 - 4  # enhanced/direct/transport.cpp's payload, less the out-of-band mark
HOST, ME, TALKER = 0, 2, 5  # clients: the host, this game's player when it listens or sends, somebody else

VOICE_INIT, VOICE_FRAME = 0x140551B60, 0x14031DB30
VOICE_PACKET, INCOMING = 0x14031DC80, 0x140551A10
PATCHED = {va: package.ENHANCED[va] for va in (
    0x140435A20, 0x140435BF0, 0x140436470, 0x140551A10, 0x140436970, 0x140435EF0, 0x140435FF0, 0x140436A30, 0x140436740,
    0x140550C40)}
SAMPLES, PACKETS, PACKET_COUNT, SENT = 0x149D62B80, 0x1442BE170, 0x1442BEB98, 0x1442BEBA0

DRIVER_SOURCE = r"""
typedef unsigned char u8; typedef short s16; typedef unsigned int u32; typedef long long s64; typedef unsigned long long u64;
typedef struct Job Job; typedef struct Buffer Buffer;
struct Buffer { void **vtbl; Job *job; u8 *data; u32 bytes, rate, cursor, playing, frequency; s64 fraction; s16 *out; };
typedef struct { u32 size, flags, bytes, reserved; u8 *format; } Desc;
typedef struct { int overflowed, readOnly; u8 *data, *split; int max, size, splitSize, read, rest[4]; } Msg;
struct Job {
    int listenOnly, frames, frameMs, now;
    u8 (*init)(void); void (*frame)(int); void (*packet)(int, Msg *); void *unused;
    void **samples; int talkers, messages; u8 *schedule; s16 *mic; int micCount, hitchAt; s16 *out; u8 *ring;
    int captureRate, playbackRate, hitchMs, failBuffer; void *vtbl[24];
    Buffer buffers[20]; int made, players[4], badLocks;
};
static u32 Nothing(void) { return 0; }
static u32 Lock(Buffer *b, u32 at, u32 n, void **p1, u32 *n1, void **p2, u32 *n2, u32 flags) {
    if (at >= b->bytes || n == 0 || n > b->bytes) { b->job->badLocks++; return 0x80070057; }
    u32 first = b->bytes - at; if (first > n) first = n;
    *p1 = b->data + at; *n1 = first; *p2 = n > first ? b->data : 0; *n2 = n - first; return 0;
}
static u32 Position(Buffer *b, u32 *a, u32 *c) { *a = b->cursor; *c = b->cursor; return 0; }
static u32 Play(Buffer *b, u32 x, u32 y, u32 flags) { b->playing = 1; return 0; }
static u32 Start(Buffer *b, u32 flags) { b->playing = 1; return 0; }
static u32 Stop(Buffer *b) { b->playing = 0; return 0; }
static u32 SetPosition(Buffer *b, u32 at) { b->cursor = at; b->fraction = 0; return 0; }
static u32 SetFrequency(Buffer *b, u32 f) { b->frequency = f; return 0; }
static u32 Make(Buffer **device, Desc *d, Buffer **out, void *outer) {
    Job *j = (Job *)device[1];
    if (j->failBuffer && d->flags) { *out = 0; return 0x88780096; }
    Buffer *b = &j->buffers[j->made];
    b->job = j; b->bytes = d->bytes; b->rate = *(u32 *)(d->format + 4); b->frequency = b->rate; b->cursor = 0;
    b->data = j->ring + 0x20000 * j->made; b->playing = 0; b->vtbl = j->vtbl; b->out = 0;
    for (u32 i = 0; i < b->bytes; i++) b->data[i] = 0;
    for (int t = 0; t < j->talkers; t++) if (d->flags && j->players[t] == j->made)
        b->out = j->out + (u64)t * j->frames * j->frameMs * 48;
    if (d->flags) j->playbackRate = b->rate; else j->captureRate = b->rate;
    j->made++; *out = b; return 0;
}
static u32 MakeCapture(Buffer **device, Desc *d, Buffer **out, void *outer) {
    u32 r = Make(device, d, out, outer); Job *j = (Job *)device[1];
    void **v = (void **)(j->ring + 0x20000 * 19); for (int i = 0; i < 24; i++) v[i] = Nothing;
    v[4] = Position; v[8] = Lock; v[9] = Start; v[10] = Stop; (*out)->vtbl = v; return r;
}
int Run(Job *j) {
    for (int i = 0; i < 24; i++) j->vtbl[i] = Nothing;
    j->vtbl[4] = Position; j->vtbl[11] = Lock; j->vtbl[12] = Play; j->vtbl[13] = SetPosition;
    j->vtbl[17] = SetFrequency; j->vtbl[18] = Stop;
    void **sound = (void **)(j->ring + 0x20000 * 19 + 0x200), **capture = sound + 16;
    for (int i = 0; i < 16; i++) sound[i] = capture[i] = Nothing;
    sound[3] = Make; capture[3] = MakeCapture;
    u64 *devices = (u64 *)(j->ring + 0x20000 * 19 + 0x400);
    devices[0] = (u64)sound; devices[1] = (u64)j; devices[2] = (u64)capture; devices[3] = (u64)j;
    j->init();
    Buffer *mic = 0; u8 *at = j->schedule; int next = 0; s64 heard = 0, elapsed = 0;
    if (!j->listenOnly) { j->frame(0); mic = &j->buffers[j->made - 1]; }
    for (int f = 0; f < j->frames; f++) {
        int ms = j->frameMs + (f == j->hitchAt ? j->hitchMs : 0);
        elapsed += ms;
        if (mic) for (; heard < elapsed * mic->rate / 1000; heard++) {
            s64 from = heard * 48000 / mic->rate;
            *(s16 *)(mic->data + mic->cursor) = from < j->micCount ? j->mic[from] : 0;
            mic->cursor = (mic->cursor + 2) % mic->bytes;
        }
        for (int t = 0; t < j->talkers && j->made > 17; t++) {
            Buffer *b = &j->buffers[j->players[t]]; s16 *out = b->out + (u64)f * j->frameMs * 48;
            for (int i = 0; b->playing && i < j->frameMs * 48; i++) {
                out[i] = *(s16 *)(b->data + b->cursor);
                b->fraction += b->frequency;
                while (b->fraction >= 48000) { b->fraction -= 48000; b->cursor = (b->cursor + 2) % b->bytes; }
            }
        }
        j->now += ms;
        for (; next < j->messages && *(int *)at <= j->now; next++, at += 1408) {
            Msg m = {0}; m.data = at + 8; m.size = *(int *)(at + 4); m.max = 1400; m.read = 2;  /* after "v" */
            j->packet(0, &m);
        }
        j->frame(0);
    }
    return j->made;
}
"""

# mapped on first use, and not rolled back after a call: each run starts it anew
AREA, AREA_SIZE = 0x70000000, 0x1000000
JOB, SESSION, DVARS, CODE = AREA, AREA + 0x4000, AREA + 0x6000, AREA + 0x8000
SCHEDULE, MIC, OUT, RINGS, MALLOC = AREA + 0x10000, AREA + 0x200000, AREA + 0x300000, AREA + 0x900000, AREA + 0xD00000
JOB_FORMAT = "<iiii4QQiiQQiiQQiiii"
GUARD = b"\xEE" * 16
DVAR_VALUES = {
    "winvoice_mic_mute": ("i", 0), "winvoice_mic_reclevel": ("f", 65535.0), "winvoice_mic_threshold": ("f", 3276.8),
    "winvoice_mic_outTime": ("f", 0.5), "winvoice_save_voice": ("i", 0), "winvoice_mic_scaler": ("f", 1.0),
    "winvoice_loopback": ("i", 0), "cl_voice": ("i", 1), "cl_pushToTalk": ("i", 1),
    "maxVoicePacketsPerSec": ("i", 100000), "maxVoicePacketsPerSecForServer": ("i", 100000)}
DVAR_POINTERS = {0x1442B5720: "cl_voice", 0x1442B5728: "cl_pushToTalk", 0x149D59D18: "maxVoicePacketsPerSec",
                 0x149D59D20: "maxVoicePacketsPerSecForServer"}
# The exe's globals a run may write: the outgoing packets, groupvoice's and win_voice's. Not the exe's partial frame
# buffer (1469C4C40), which has no room for a 48 kHz frame, nor what follows it.
GLOBALS = [(0x1442BE170, 0x1442BEBA8), (0x1469C3B90, 0x1469C3C28), (0x1469C5150, 0x1469C5768), (0x149D62B00, 0x149D62D40),
           (0x140BC79B8, 0x140BC79C0)]  # whole qwords: Machine.call reports them so


def arg(mu, i):
    return mu.reg_read((X.UC_X86_REG_RCX, X.UC_X86_REG_RDX, X.UC_X86_REG_R8, X.UC_X86_REG_R9)[i])


def real(function, count=1):
    """An import on doubles."""
    def run(mu):
        v = [struct.unpack("<d", struct.pack("<Q", mu.reg_read(r) & (1 << 64) - 1))[0]
             for r in (X.UC_X86_REG_XMM0, X.UC_X86_REG_XMM1)[:count]]
        mu.reg_write(X.UC_X86_REG_XMM0, struct.unpack("<Q", struct.pack("<d", function(*v)))[0])
    return run


def message(packets, talker=TALKER, recipients=0, count=None):
    """What CL_WriteVoicePacket makes of the packets."""
    return (b"v\0" + bytes([talker]) + struct.pack("<I", recipients) + bytes([len(packets) if count is None else count]) +
            b"".join(bytes([len(p)]) + p for p in packets))


def packets_of(data):
    assert data[:2] == b"v\0"
    out, at = [], 8
    for _ in range(data[7]):
        out.append(data[at + 1:at + 1 + data[at]])
        at += 1 + data[at]
    assert at == len(data), "a message cut off"
    return out


class Run:
    def __init__(self, env, enhanced, mic=None, schedule=(), players=(TALKER,), ms=1000, talk=1, hitch=(-1, 0), host=False,
                 dvars=None, fail_buffer=0, listeners=(HOST,), recorders=0):
        self.env, self.mu, machine = env, env.machine.mu, env.machine
        mu = self.mu
        if not any(low <= AREA <= high for low, high, _ in mu.mem_regions()):
            mu.mem_map(AREA, AREA_SIZE)
        mu.mem_write(AREA, bytes(AREA_SIZE))
        code, entry = x64_driver.build(DRIVER_SOURCE, "Run", 0x4000)
        mu.mem_write(CODE, code)
        mu.ctl_remove_cache(CODE, CODE + len(code))
        self.sent, self.at, self.live = [], MALLOC, {}  # sent: (time, to, message)
        frames = ms // FRAME_MS
        ours = HOST if host else ME
        values = {**DVAR_VALUES, **{n: (DVAR_VALUES[n][0], v) for n, v in (dvars or {}).items()}}
        self.dvars = {name: DVARS + 0x80 * i for i, name in enumerate(values)}
        for name, (kind, value) in values.items():
            mu.mem_write(self.dvars[name] + 0x10, struct.pack("<" + kind, value))
        for client in range(18):  # Session: registered, an address of its own
            mu.mem_write(SESSION + 0x68 + 0x30 * client, b"\1\1")
            mu.mem_write(SESSION + 0x7C + 0x30 * client, struct.pack("<i4BHHI", 4, 10, 0, 0, client + 1, 0x7069, 0, 0))

        rax = lambda value: lambda mu: mu.reg_write(X.UC_X86_REG_RAX, value)

        def device(offset):
            def run(mu):
                machine._emulated_write(arg(mu, 1), struct.pack("<Q", RINGS + 0x20000 * 19 + 0x400 + offset))
                mu.reg_write(X.UC_X86_REG_RAX, 0)
            return run
        for name, fn in {
                "api-ms-win-crt-heap-l1-1-0.dll!malloc": lambda mu: self.allocate(arg(mu, 0), b"\xA5"),
                "api-ms-win-crt-heap-l1-1-0.dll!calloc": lambda mu: self.allocate(arg(mu, 0) * arg(mu, 1), b"\0"),
                "api-ms-win-crt-heap-l1-1-0.dll!free": self.free, "user32.dll!GetDesktopWindow": rax(1),
                "winmm.dll!mixerGetNumDevs": rax(recorders), "winmm.dll!waveInGetNumDevs": rax(recorders),
                **{f"winmm.dll!mixer{n}": rax(0) for n in ("GetDevCapsA", "Open", "Close", "GetLineInfoA", "GetLineControlsA",
                                                           "GetControlDetailsA", "SetControlDetails")},
                "dsound.dll!#6": device(16), "dsound.dll!#11": device(0),
                **{f"api-ms-win-crt-math-l1-1-0.dll!{n}": real(f, c) for n, f, c in (
                    ("exp", math.exp, 1), ("log", math.log, 1), ("sqrt", math.sqrt, 1), ("cos", math.cos, 1),
                    ("sin", math.sin, 1), ("acos", math.acos, 1), ("floor", math.floor, 1), ("ceil", math.ceil, 1),
                    ("pow", math.pow, 2))}}.items():
            machine.on_import(name, fn)

        def route(mu):  # CL_BuildRouteList: straight to each listener
            for client in listeners:
                mu.mem_write(arg(mu, 3) + 4 * client, struct.pack("<I", 1 << client))

        def send(mu):  # NET_OutOfBandVoiceData
            to = bytes(mu.mem_read(arg(mu, 1), 16))[7] - 1
            self.sent.append((self.clock(), to, bytes(mu.mem_read(arg(mu, 2), arg(mu, 3) & 0xFFFFFFFF))))
            return 1
        register = lambda mu: self.dvars[bytes(mu.mem_read(arg(mu, 0), 64)).split(b"\0")[0].decode()]
        is_host = lambda mu: int(arg(mu, 1) & 0xFFFFFFFF == HOST)
        fakes = {
            0x14053D490: register, 0x14053D870: register,  # Dvar_RegisterBool, Dvar_RegisterFloat
            0x14053C7E0: lambda mu: 25000,                 # Dvar_GetInt("rate")
            env.table["?Sys_Milliseconds@@YAHXZ"]: lambda mu: self.clock(),
            0x14030EE10: lambda mu: talk,                  # IN_IsTalkKeyHeld
            0x140323150: lambda mu: 1, 0x140323090: lambda mu: SESSION, 0x1403230A0: lambda mu: SESSION,  # the lobby
            0x14054C090: lambda mu: SESSION, 0x14032A070: lambda mu: 0,
            0x140345180: lambda mu: 0, 0x14054C720: lambda mu: 1, 0x14054C230: lambda mu: ours,  # signed in, as `ours`
            0x1405CF250: lambda mu: HOST, 0x1405CF280: is_host, 0x1405F29C0: lambda mu: int(host),
            0x1405CF0D0: lambda mu: 0, 0x1405CF0E0: lambda mu: 0, 0x1405CEF40: lambda mu: 0, 0x1405CF540: lambda mu: 0,
            0x14031C9C0: lambda mu: 0, 0x140551870: lambda mu: 1,  # nobody muted
            0x14031C040: route, 0x1405AA0B0: lambda mu: 1, 0x14046A2D0: lambda mu: 0, 0x140535CF0: lambda mu: 0,
            0x14046A460: send, 0x14031D3E0: lambda mu: 0}

        exe_names = {va: name for name, va in env.table.items()}
        for at, fn in list(fakes.items()):  # the enhanced build's own version of each, where it has one
            if exe_names.get(at) in env.dll.exports:
                fakes[env.dll.exports[exe_names[at]]] = fn

        def setup(w):
            for at, name in DVAR_POINTERS.items():
                w.u64(at, self.dvars[name])
            w.write(env.table["?cl_talkKeyHeld@@3_NA"], bytes([talk]))
            w.u32(0x1441CB828, FRAME_MS)  # the frame's length, for the level's hold
        body = b"".join(struct.pack("<ii1400s", when, len(m), m) for when, m in schedule)
        assert len(body) < MIC - SCHEDULE and 2 * 48 * ms * len(players) < RINGS - OUT
        assert all(len(m) <= 1400 for _, m in schedule)
        mic_data = b"" if mic is None else np.asarray(mic, "<i2").tobytes()
        assert len(mic_data) <= OUT - MIC
        mu.mem_write(SCHEDULE, body)
        mu.mem_write(MIC, mic_data)
        mu.mem_write(RINGS, b"\xEE" * (0x20000 * 19))
        head = struct.pack(JOB_FORMAT, int(mic is None), frames, FRAME_MS, START, VOICE_INIT, VOICE_FRAME, VOICE_PACKET, 0,
                           SAMPLES, len(players), len(schedule), SCHEDULE, MIC, len(mic_data) // 2, hitch[0], OUT, RINGS,
                           0, 0, hitch[1], fail_buffer)
        mu.mem_write(JOB, head)
        players_at = len(head) + 24 * 8 + 20 * 64 + 4
        mu.mem_write(JOB + players_at, struct.pack("<4i", *players, *[-1] * (4 - len(players))))

        saved = [(at, bytes(mu.mem_read(at, 5))) for at in PATCHED]
        for at, name in PATCHED.items():
            if enhanced:
                mu.mem_write(at, b"\xE9" + struct.pack("<i", env.dll.exports[name] - at - 5))
            mu.ctl_remove_cache(at, at + 5)
        try:
            result, _, written, observed = machine.call(CODE + entry, [JOB], "int", setup, fakes,
                                                        {env.dll.exports[n]: "" for n in PATCHED.values()}, 0)
            self.device_calls = [n.split("!")[1] for n in machine.imports_called if n.lower().startswith("winmm")]
        finally:
            for at, old in saved:
                mu.mem_write(at, old)
                mu.ctl_remove_cache(at, at + 5)
        self.result = result
        self.entered = {o[0] for o in observed} & set(env.dll.exports.values())
        if isinstance(result, str):
            return
        want = {env.dll.exports[n] for at, n in PATCHED.items()} if enhanced else set()
        if mic is not None and enhanced:
            want.discard(env.dll.exports[PATCHED[INCOMING]])
            assert want <= self.entered, "the enhanced code didn't run"
        assert enhanced or not self.entered, "the enhanced code ran"
        self.capture_rate, self.playback_rate = struct.unpack("<ii", mu.mem_read(JOB + len(head) - 16, 8))
        assert struct.unpack("<i", mu.mem_read(JOB + players_at + 16, 4))[0] == 0, "a Lock outside the buffer"
        self.check_bounds(written, enhanced)
        count = frames * FRAME_MS * 48
        self.out = [np.frombuffer(bytes(mu.mem_read(OUT + 2 * count * t, 2 * count)), "<i2").astype(float)
                    for t in range(len(players))]

    def clock(self):
        return struct.unpack("<i", self.mu.mem_read(JOB + 12, 4))[0]

    def allocate(self, size, fill):
        assert self.at + size + 64 < AREA + AREA_SIZE
        self.mu.mem_write(self.at, fill * size + GUARD)  # malloc's is never zeroed for the caller
        self.mu.reg_write(X.UC_X86_REG_RAX, self.at)
        self.live[self.at] = size
        self.at += size + 47 & ~15

    def free(self, mu):
        assert not arg(mu, 0) or self.live.pop(arg(mu, 0), None)

    def check_bounds(self, written, enhanced):
        for at, size in self.live.items():
            assert bytes(self.mu.mem_read(at + size, 16)) == GUARD, "wrote past a block of memory"
        for i in range(19):
            size = struct.unpack("<I", self.mu.mem_read(JOB + struct.calcsize(JOB_FORMAT) + 24 * 8 + 64 * i + 24, 4))[0]
            past = bytes(self.mu.mem_read(RINGS + 0x20000 * i + size, 0x20000 - size))
            assert not past.strip(b"\xEE"), "wrote past a sound buffer"
        if enhanced:
            exe = self.env.machine.images[0]
            stray = [f"{a:X}" for a in written if exe.base <= a < exe.base + exe.size
                     and not any(lo <= a < hi for lo, hi in GLOBALS)]
            assert not stray, ("wrote to the exe's other globals", stray[:8])

    def packets(self, to=HOST):
        """[(time, packet)] sent to a listener."""
        return [(when, p) for when, who, m in self.sent if who == to for p in packets_of(m)]


def heard_as(messages, talker=TALKER):
    """The messages as they reach the listeners: from another player, for nobody else."""
    return [(when, message(packets_of(m), talker)) for when, _, m in messages]


@functools.lru_cache(None)
def speech(ms, seed=1, top=11000):
    """Speech-like sound: a gliding voice of harmonics up to `top` Hz, in syllables, with noise between."""
    rnd = np.random.default_rng(seed)
    t = np.arange(ms * 48) / RATE
    pitch = 120 + 40 * seed + 30 * np.sin(2 * np.pi * 2.3 * t + seed)
    phase = 2 * np.pi * np.cumsum(pitch) / RATE
    voice = sum(np.sin(k * phase + k * k) / k ** 0.9 for k in range(1, int(top / 220)))
    loud = np.clip(np.sin(2 * np.pi * 3.1 * t + seed) + 0.6, 0.05, 1)
    out = voice * loud + 0.02 * rnd.standard_normal(len(t))
    return (out / np.abs(out).max() * 14000).astype(np.int16)


def delay_and_match(sent, heard):
    """(delay in ms of `heard` after `sent`, their correlation there) from 300 Hz, above the filter for rumble that
    shifts the lowest tones, to 5 kHz; higher, a codec keeps how the sound is spread, not its waveform."""
    a, b = np.asarray(sent, float), heard[:len(sent)]
    n = 1 << (len(a) + len(b)).bit_length()
    keep = np.abs(np.fft.rfftfreq(n, 1 / RATE) - 2650) < 2350
    fa, fb = np.fft.rfft(a, n) * keep, np.fft.rfft(b, n) * keep
    cross = np.fft.irfft(fb * np.conj(fa), n)[:RATE]
    a, b = np.fft.irfft(fa, n)[:len(a)], np.fft.irfft(fb, n)[:len(b)]
    lag = int(np.argmax(cross))
    a, b = a[:len(b) - lag], b[lag:]
    return lag / 48, float(np.dot(a, b) / math.sqrt(np.dot(a, a) * np.dot(b, b) + 1e-9))


def tone_of(sound):
    """(frequency in Hz, amplitude) of the strongest tone."""
    window = np.hanning(len(sound))
    n = 1 << 20
    spectrum = np.abs(np.fft.rfft(sound * window, n))
    return float(np.argmax(spectrum)) * RATE / n, float(spectrum.max()) * 2 / window.sum()


MS = 960
_cache = {}


def sending(env, enhanced, seed=1):
    if (enhanced, seed) not in _cache:
        _cache[enhanced, seed] = Run(env, enhanced, mic=speech(MS, seed), ms=MS)
    return _cache[enhanced, seed]


def test_sent_at_once_at_64_kbit(env):
    run = sending(env, True)
    assert run.capture_rate == RATE == run.playback_rate, (run.capture_rate, run.playback_rate)
    packets = run.packets()
    assert len(packets) == MS // 20, len(packets)
    assert [p[0] for _, p in packets] == list(range(len(packets))), "sequence numbers"
    assert all(2 <= len(p) <= 254 for _, p in packets)
    rate = sum(len(p) - 1 for _, p in packets) * 8 / (MS / 1000)
    print("  bits per second:", round(rate))
    assert 50000 < rate < 72000, rate
    for i, (when, _) in enumerate(packets):  # sent in the game frame that captured its last sample
        assert 0 <= when - START - 20 * (i + 1) < FRAME_MS, (i, when)
    assert max(len(m) for _, _, m in run.sent) <= WIRE_ROOM


def test_tones_keep_pitch_and_level(env):
    t = np.arange(MS * 48) / RATE
    for enhanced, tones in ((True, (440, 1000, 5000, 9000)), (False, (440, 1000))):
        for frequency in tones:
            sent = (8000 * np.sin(2 * np.pi * frequency * t)).astype(np.int16)
            made = Run(env, enhanced, mic=sent, ms=MS)
            run = Run(env, enhanced, schedule=heard_as(made.sent), ms=MS + 640)
            sound = run.out[0]
            on = np.flatnonzero(np.abs(sound) > 500)
            got, level = tone_of(sound[on[0] + 9600:on[-1] - 4800])
            print(f"  {'Opus' if enhanced else 'Speex'}: {frequency} Hz comes out as {got:.1f} Hz, "
                  f"{20 * math.log10(level / 8000):+.1f} dB")
            if enhanced:
                # the playback runs up to 1% slow or 2% fast to keep its delay
                assert -0.012 < got / frequency - 1 < 0.022 and 0.8 < level / 8000 < 1.25, (frequency, got, level)


def test_heard_clearly_and_sooner(env):
    sent = speech(MS)
    run = Run(env, True, schedule=heard_as(sending(env, True).sent), ms=MS + 320)
    delay, match = delay_and_match(sent, run.out[0])
    old_sent = sending(env, False)
    assert old_sent.capture_rate == 8192 == old_sent.playback_rate
    old = Run(env, False, schedule=heard_as(old_sent.sent), ms=MS + 640)
    old_delay, old_match = delay_and_match(sent, old.out[0])
    print(f"  microphone to speaker: {delay:.0f} ms, match {match:.2f}; the original {old_delay:.0f} ms, {old_match:.2f}")
    assert match > 0.97 and delay < 125, (match, delay)
    assert old_delay > delay + 60


def test_silence_after_the_last_word(env):
    """B0125: longer than the buffer, so what is left in it is old sound unless silence follows."""
    sent = heard_as(sending(env, True).sent)
    packets = [packets_of(m) for _, m in sent]
    count = sum(map(len, packets))
    again = sent + [(when + MS, message([bytes([p[0] + count & 255]) + p[1:] for p in ps]))
                    for (when, _), ps in zip(sent[:-3], packets)]
    end = max(when for when, _ in again) - START
    run = Run(env, True, schedule=again, ms=2 * MS + 320)
    after = run.out[0][(end + 160) * 48:]
    assert len(after) > 4800 and not after.any(), np.abs(after).max()
    last = np.flatnonzero(run.out[0])[-1] / 48
    assert last > end + 40, (last, end)


def test_lost_and_late_packets(env):
    sent = speech(MS)
    flat = [(when, p) for when, m in heard_as(sending(env, True).sent) for p in packets_of(m)]
    one = lambda packets: [(when, message([p])) for when, p in packets]
    whole = Run(env, True, schedule=one(flat), ms=MS + 320).out[0]
    kept = [p for i, p in enumerate(flat) if i % 9 != 5 and i not in (20, 21)]
    assert len(flat) - len(kept) >= 7
    run = Run(env, True, schedule=one(kept), ms=MS + 320)
    delay, match = delay_and_match(sent, run.out[0])
    print(f"  {len(flat) - len(kept)} of {len(flat)} lost: match {match:.2f}, delay {delay:.0f} ms")
    assert delay < 125 and match > 0.85, (delay, match)
    assert abs(np.flatnonzero(run.out[0])[-1] - np.flatnonzero(whole)[-1]) < 48 * 25, "sound left out"
    # each twice: played once. One after the next: the next one's copy of it was played, it isn't played again
    twice = [q for p in flat for q in (p, p)]
    assert np.array_equal(Run(env, True, schedule=one(twice), ms=MS + 320).out[0], whole)
    swapped = list(flat)
    for i in range(4, len(flat) - 1, 7):
        swapped[i], swapped[i + 1] = (flat[i][0], flat[i + 1][1]), (flat[i + 1][0], flat[i][1])
    late = Run(env, True, schedule=one(swapped), ms=MS + 320).out[0]
    delay, match = delay_and_match(sent, late)
    assert delay < 125 and match > 0.85, (delay, match)
    # a forged number far ahead must not silence the player: after 300 ms the sequence starts anew
    forged = flat[:10] + [(flat[9][0], bytes([flat[9][1][0] + 100 & 255]) + flat[9][1][1:])] + flat[10:]
    back = Run(env, True, schedule=one(forged), ms=MS + 320).out[0]
    assert np.abs(back[700 * 48:MS * 48]).max() > 2000


def test_players_talking_at_once(env):
    """B0123: the original's one decoder mixes them up."""
    for enhanced in (True, False):
        a, b = (heard_as(sending(env, enhanced, seed).sent, who) for seed, who in ((1, TALKER), (2, 11)))
        alone = Run(env, enhanced, schedule=a, ms=MS + 640).out[0]
        both = Run(env, enhanced, schedule=sorted(a + b, key=lambda m: m[0]), players=(TALKER, 11), ms=MS + 640).out
        assert both[1].any() and np.abs(alone).max() > 5000
        _, match = delay_and_match(alone, both[0])
        print(f"  {'Opus' if enhanced else 'Speex'}: with another player talking, a voice matches itself alone by {match:.2f}")
        if enhanced:
            assert np.array_equal(both[0], alone)
        else:
            assert match < 0.7, "the original kept them apart: no test"


def test_long_frames_fit_the_message(env):
    """A 700 ms hitch hands over 35 frames at once, to three listeners."""
    run = Run(env, True, mic=speech(1920, 3), ms=MS, hitch=(20, 700), listeners=(HOST, 3, 17))
    assert max(m[7] for _, _, m in run.sent) > 3
    print("  the longest message:", max(len(m) for _, _, m in run.sent), "bytes")
    assert max(len(m) for _, _, m in run.sent) <= WIRE_ROOM
    for to in (HOST, 3, 17):
        assert len(run.packets(to)) == (MS + 700) // 20, len(run.packets(to))
    heard = Run(env, True, schedule=heard_as([s for s in run.sent if s[1] == HOST]), ms=MS + 1024).out[0]
    # and what came in late doesn't leave the player behind for good
    assert np.flatnonzero(heard)[-1] / 48 < MS + 700 + 450


def test_talking(env):
    """The talk key; without it (cl_pushToTalk 0) the microphone's level against winvoice_mic_threshold."""
    assert not Run(env, True, mic=speech(MS), ms=320, talk=0).sent
    quiet = (speech(MS) / 200).astype(np.int16)
    for enhanced in (True, False):
        loud, soft = (Run(env, enhanced, mic=mic, ms=MS, talk=0, dvars={"cl_pushToTalk": 0,
                                                                        "winvoice_mic_threshold": 2000.0})
                      for mic in (speech(MS), quiet))
        assert loud.sent and not soft.sent, enhanced


def test_loud_samples_clip(env):
    """B0178: winvoice_mic_scaler above 1. The original turns a loud sample into its opposite sign."""
    t = np.arange(MS * 48) / RATE
    sent = (30000 * np.sin(2 * np.pi * 400 * t)).astype(np.int16)
    purity = []
    for enhanced in (True, False):
        made = Run(env, enhanced, mic=sent, ms=MS, dvars={"winvoice_mic_scaler": 1.5})
        sound = Run(env, enhanced, schedule=heard_as(made.sent), ms=MS + 640).out[0]
        on = np.flatnonzero(np.abs(sound) > 500)
        part = sound[on[0] + 9600:on[-1] - 4800]
        purity.append(tone_of(part)[1] / math.sqrt(2) / part.std())
    print(f"  how much of the sound is the tone: {purity[0]:.2f}, the original {purity[1]:.2f}")
    assert purity[0] > 0.95 > 0.8 > purity[1], purity


def test_recording_devices_left_alone(env):
    """B0179 (P0095): Windows' recording devices. The original sets each one's level and mute when voice starts."""
    for muted in (0, 1):
        ours, theirs = (Run(env, enhanced, ms=32, recorders=2, dvars={"winvoice_mic_mute": muted}).device_calls
                        for enhanced in (True, False))
        assert not ours and theirs.count("mixerSetControlDetails") == 4, (ours, theirs)


def test_microphone_mute(env):
    """P0095: winvoice_mic_mute mutes the game's own recording: nothing is sent, with the talk key or by level."""
    for push in (0, 1):
        dvars = {"cl_pushToTalk": push, "winvoice_mic_threshold": 2000.0}
        heard, muted = (Run(env, True, mic=speech(MS), ms=320, dvars={**dvars, "winvoice_mic_mute": m}) for m in (0, 1))
        assert heard.sent and not muted.sent, push


def test_damaged_packets(env):
    """Noise, cut and changed packets, messages that promise more than they hold: Run checks every buffer's end."""
    rnd = random.Random(65)
    good = [p for _, p in sending(env, True).packets()]
    bad = []
    for i in range(240):
        kind, who = i % 6, (TALKER, 11)[i // 6 % 2]
        p = bytearray(good[rnd.randrange(len(good))])
        if kind == 0:
            p = bytes(rnd.randrange(256) for _ in range(rnd.randrange(1, 255)))
        elif kind == 1:
            p = p[:rnd.randrange(1, len(p))]
        elif kind == 2:
            for _ in range(4):
                p[rnd.randrange(1, len(p))] = rnd.randrange(256)
        elif kind == 3:  # more frames than one, or longer: Opus allows 120 ms
            p[1] = p[1] & 0xFC | rnd.randrange(1, 4)
            p[2] = rnd.randrange(256)
        m = message([bytes(p)] * (1 + i % 3), who)
        if kind == 4:  # the message ends inside a packet
            m = m[:rnd.randrange(8, len(m))]
        elif kind == 5:  # a size of 0 or 255, a count or a talker out of range
            m = rnd.choice([m[:8] + bytes([rnd.choice((0, 255))]) + m[9:], m[:7] + bytes([rnd.choice((0, 41, 255))]) + m[8:],
                            m[:2] + bytes([rnd.randrange(18, 256)]) + m[3:]])
        bad.append((START + i * 3, m))
    after = [(when + 1100, m) for when, m in heard_as(sending(env, True).sent)]
    run = Run(env, True, schedule=bad + after, players=(TALKER, 11), ms=1100 + MS + 320)
    assert not isinstance(run.result, str), run.result
    _, match = delay_and_match(speech(MS), run.out[0][1100 * 48:])  # and the player is heard again
    assert match > 0.95, match


def test_host_passes_a_voice_on(env):
    """B0128: CL_VoicePacket on a host. All 16 others get every packet unchanged; the original's limit stops most."""
    voice = sending(env, True).sent
    others = [c for c in range(18) if c not in (HOST, TALKER)]
    wanted = sum(1 << c for c in others) | 1 << HOST
    schedule = [(when, message(packets_of(m), TALKER, wanted)) for when, _, m in voice]
    limit = Run(env, True, schedule=schedule, host=True, ms=MS + 64, dvars={"maxVoicePacketsPerSecForServer": limits(env)[1]})
    for client in others:
        assert limit.packets(client) == [(max(w, START + 16), p) for w, p in sending(env, True).packets()], client
    assert limit.out[0].any(), "the host hears it too"
    few = Run(env, True, schedule=schedule, host=True, ms=MS + 64, dvars={"maxVoicePacketsPerSecForServer": 20})
    print(f"  messages passed on in a second: {len(limit.sent)}, with the original's limit {len(few.sent)}")
    assert len(few.sent) <= 21
    # the original's own five messages a second from one voice are too many for it as well
    old = [(when, message(packets_of(m), TALKER, wanted)) for when, _, m in sending(env, False).sent]
    kept = Run(env, False, schedule=old, host=True, ms=MS + 64, dvars={"maxVoicePacketsPerSecForServer": 20})
    assert len(kept.sent) < len(old) * len(others), (len(kept.sent), len(old))


def limits(env):
    """The defaults Live_Init's two calls register, through the package's CALLS."""
    found = []
    for call in (0x14054C49F, 0x14054C4CE):
        target, symbol = package.CALLS[call]
        got = []
        env.call(symbol, [0x1408738C0, 20, 0, 0x7FFFFFFF, 0, 0], "int64", fakes={
            at: lambda mu: got.append([arg(mu, i) & 0xFFFFFFFF for i in (1, 2, 3)]) or 7
            for at in (target, env.dll.exports["?Dvar_RegisterInt@@YAPEBUdvar_t@@PEBDHHHI0@Z"])})
        found += [got[0][0]]
        assert got[0][1:] == [0, 0x7FFFFFFF]
    return found


def test_message_limits(env):
    client, host = limits(env)
    assert client >= 50 * 17 and host >= 50 * 17 * 4, (client, host)


def test_no_playback_buffer(env):
    """B0126: DirectSound can't make a buffer. The original calls through a null pointer; the players are silent here."""
    voice = heard_as(sending(env, True).sent)
    run = Run(env, True, schedule=voice, ms=320, fail_buffer=1)
    assert not isinstance(run.result, str) and not run.out[0].any()
    assert "fault" in str(Run(env, False, ms=32, fail_buffer=1).result)
