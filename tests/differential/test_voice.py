"""Differential cases for the Store build's voice capture: groupvoice/record.cpp, groupvoice/encode.cpp, the outgoing
packets (client_mp/cl_voice.cpp), and the recording devices' settings (win32/win_voice.cpp).

A block is random samples in scratch memory (loud ones too, so the gain wraps), with lengths around whole frames and
samples left from the block before. The Speex calls are fakes that log the frame they get and return random sizes; the
packet writer is a fake. The Windows mixer is a model: mixers with or without a wave-in line, whose calls fail now and
then; every call is logged with the structure it is given, and the settings it is told to make.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX

from harness import SCRATCH
from syms import static, va
from win32_display import CURRENT, arg, logged_fake

STORE = "iw6mp64_MSStore_ship"
SAMPLE, BUFFER = SCRATCH + 0x1000, SCRATCH + 0x2000
SPEEX_CTL, SPEEX_RESET, SPEEX_ENCODE, SPEEX_WRITE = "speex_encoder_ctl", "speex_bits_reset", "speex_encode_int", "speex_bits_write"
WRITE_PACKET = "?CL_WriteVoicePacket@@YAXW4LocalClientNum_t@@@Z"
CLOCK = "?Sys_Milliseconds@@YAHXZ"
RECORD = "groupvoice/record.cpp"


def _dvar(w, name, value, fmt="<i"):
    d = w.alloc(bytes(0x60))
    w.m.mu.mem_write(d + 0x10, struct.pack(fmt, value))
    w.u64(va(name), d)


def _voice(r):
    """A setup of everything the capture and the packets depend on."""
    cl_voice, push, held = r.choice([0, 1, 1, 1]), r.choice([0, 1]), r.choice([0, 1, 1])
    rate, threshold = r.choice([4999, 5000, 25000, 25000, 25000]), r.choice([0.0, 3276.0, 3276.8])
    level = r.choice([0.0, 0.05, 0.3, float("nan")])
    count, last = r.choice([0, 0, 1, 5, 8, 9]), r.choice([0, 100, 300, 301])
    packets = bytes(r.getrandbits(8) for _ in range(0xA28))
    scaler, quality = r.choice([1.0, 1.0, 0.5, 1.5]), r.choice([3, 3, 8])

    def setup(w):
        CURRENT["m"] = w.m
        _dvar(w, "cl_voice", cl_voice)
        _dvar(w, "cl_pushToTalk", push)
        _dvar(w, "winvoice_mic_threshold", threshold, "<f")
        w.write(va("cl_talkKeyHeld"), bytes([held]))
        w.write(va("s_voiceLevel"), struct.pack("<f", level))
        w.write(va("cl_voiceCommunication"), packets + struct.pack("<ii", count, last))
        w.write(va("voice_current_scaler"), struct.pack("<f", scaler))
        w.u32(va("g_encoder_quality"), quality)
    clock = r.choice([500, 299, 300])
    return setup, {"?Dvar_GetInt@@YAHPEBD@Z": logged_fake("Dvar_GetInt", "s", rate), CLOCK: lambda mu: clock,
                   WRITE_PACKET: logged_fake("CL_WriteVoicePacket", "i")}


def _speex(r, frame):
    """Speex's functions as fakes; the first `frame` samples of a frame are compared."""
    sizes = [r.choice([0, 1, 38, 38, 38, 255, 256, -1]) for _ in range(64)]
    state = {}

    def encode(mu):
        CURRENT["m"].observed.append(("call", SPEEX_ENCODE, mu.reg_read(UC_X86_REG_RCX),
                                      bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RDX), 2 * frame)), mu.reg_read(UC_X86_REG_R8)))
        return 1

    def write(mu):
        m, out, room = CURRENT["m"], mu.reg_read(UC_X86_REG_RDX), mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF
        m.observed.append(("call", SPEEX_WRITE, mu.reg_read(UC_X86_REG_RCX), out, room))
        state["n"] = state.get("n", 0) + 1
        size = sizes[state["n"] % 64]
        if size > 0:
            m._emulated_write(out, bytes((state["n"] * 31 + i) & 0xFF for i in range(size)))
        return size & 0xFFFFFFFF
    return {SPEEX_CTL: lambda mu: CURRENT["m"].observed.append(("call", SPEEX_CTL, arg(mu, 0), arg(mu, 1) & 0xFFFFFFFF,
                                                                bytes(mu.mem_read(arg(mu, 2), 4)))),
            SPEEX_RESET: logged_fake(SPEEX_RESET, "q"), SPEEX_ENCODE: encode, SPEEX_WRITE: write}, state


def record(r):
    voice, fakes = _voice(r)
    frame = r.choice([320, 320, 320, 160, 0])
    length = r.choice([0, 1, 100, 319, 320, 321, 640, 800, 1600])
    size = r.choice([2, 2, 2, 2, 1])
    # 8-bit samples fill half of each frame and leave the stack's contents in the rest
    speex, state = _speex(r, frame if size == 2 else 0)
    partial = r.choice([0, 0, 1, 100, 315, 316, 317, 319]) if frame else 0
    if size == 1 and frame:
        partial = min(partial, 100)
    loud = r.choice([100, 32767])
    samples = struct.pack(f"<{length}h", *(r.randint(-loud - 1, loud) for _ in range(length)))
    waiting = bytes(r.getrandbits(8) for _ in range(2 * partial))
    bytes_ = r.choice([2 * length, 2 * length, 2 * length, 0])
    level = r.getrandbits(32)

    def setup(w):
        voice(w)
        state.clear()
        w.m.mu.mem_write(SAMPLE, struct.pack("<QiiiiBxxxii", BUFFER, bytes_, length, size, 16000, 0, 1, r_offset))
        w.m.mu.mem_write(BUFFER, samples)
        w.u32(va("g_frame_size"), frame)
        w.u32(va("voice_current_voicelevel"), level)
        w.u32(static(RECORD, "samples_in_partial_audio_buffer"), partial)
        w.write(static(RECORD, "partial_audio_buffer"), waiting + b"\0" * 8)
    r_offset = r.getrandbits(16)
    return {"args": [SAMPLE], "setup": setup, "fakes": {**fakes, **speex}}


def encode_sample(r):
    voice, fakes = _voice(r)
    speex, state = _speex(r, 160)

    def setup(w):
        voice(w)
        state.clear()
        w.m.mu.mem_write(BUFFER, bytes(range(64)) * 5)
    return {"args": [BUFFER, va_of(RECORD, "enc_buffer"), r.choice([0x1000, 7])], "setup": setup, "fakes": {**fakes, **speex}}


def encode_state(args):
    """Encode_Init and Encode_Shutdown: Speex is faked; its "get" writes, and a "set" may change the value it's given."""
    def make(r):
        encoder, answers = r.choice([0, 0x7000, 0x7000]), [r.randrange(1, 9000) for _ in range(6)]
        before = [r.randrange(4) for _ in range(5)]

        def ctl(mu):
            request, value = arg(mu, 1) & 0xFFFFFFFF, arg(mu, 2)
            log = CURRENT["m"].observed
            log.append(("call", SPEEX_CTL, arg(mu, 0), request, bytes(mu.mem_read(value, 1 if request in (30, 34) else 4))))
            if request in (3, 4, 24):
                mu.mem_write(value, struct.pack("<i", answers[len(log) % 6]))

        def setup(w):
            CURRENT["m"] = w.m
            w.u64(static("groupvoice/encode.cpp", "g_encoder"), encoder)
            for at, value in zip((static("groupvoice/encode.cpp", "s_encodeBitsInitialized"), va("g_encoder_quality"),
                                  va("g_encoder_samplerate"), va("g_frame_size"), va("g_current_bandwidth_setting")), before):
                w.u32(at, value)
        return {"args": args(r), "setup": setup, "fakes": {
            SPEEX_CTL: ctl, "speex_encoder_init": logged_fake("speex_encoder_init", "q", encoder),
            **{name: logged_fake(name, "q") for name in ("speex_encoder_destroy", "speex_bits_init", "speex_bits_destroy")}}}
    return make


def va_of(source, name):
    import syms
    saved, syms.BUILD = syms.BUILD, STORE
    try:
        return static(source, name)
    finally:
        syms.BUILD = saved


def simple(args=lambda r: []):
    def make(r):
        voice, fakes = _voice(r)
        return {"args": args(r), "setup": voice, "fakes": fakes}
    return make


def send(r):
    size = r.choice([0, -1, 1, 38, 256])
    return [size, bytes(r.getrandbits(8) for _ in range(256))]


# --- the mixer -----------------------------------------------------------------------------------------------------

WINMM = "winmm.dll!"


class Mixers:
    def __init__(self, r):
        self.count, self.waves = r.choice([0, 1, 2, 3, 6]), r.choice([0, 1, 1, 1])
        self.fail = {name: [r.random() < 0.12 for _ in range(16)] for name in
                     ("caps", "open", "line", "controls", "get", "set")}
        self.lines = [r.choice([0xFFFF0000, 5, 9]) for _ in range(8)]
        self.settings = [[r.randrange(65536), r.randrange(2)] for _ in range(8)]

    def install(self, m):
        self.m, self.calls = m, 0
        for name in ("mixerGetNumDevs", "waveInGetNumDevs", "mixerGetDevCapsA", "mixerOpen", "mixerClose", "mixerGetLineInfoA",
                     "mixerGetLineControlsA", "mixerGetControlDetailsA", "mixerSetControlDetails"):
            m.on_import(WINMM + name, self.run(name))

    def failed(self, name):
        self.calls += 1
        return 11 if self.fail[name][self.calls % 16] else 0

    def run(self, name):
        def call(mu):
            result = getattr(self, name)(mu, *(arg(mu, i) for i in range(4)))
            mu.reg_write(UC_X86_REG_RAX, result)
        return call

    def log(self, *entry):
        self.m.observed.append(("call", *entry))

    def mixerGetNumDevs(self, mu, *_):
        self.log("mixerGetNumDevs")
        return self.count

    def waveInGetNumDevs(self, mu, *_):
        self.log("waveInGetNumDevs")
        return self.waves

    def mixerGetDevCapsA(self, mu, mixer, caps, size, _):
        self.log("mixerGetDevCapsA", mixer, size & 0xFFFFFFFF)
        return self.failed("caps")

    def mixerOpen(self, mu, out, mixer, callback, instance):
        self.log("mixerOpen", mixer & 0xFFFFFFFF, callback, instance)
        failed = self.failed("open")
        if not failed:
            mu.mem_write(out, struct.pack("<Q", 0x4000 + (mixer & 7)))
        return failed

    def mixerClose(self, mu, handle, *_):
        self.log("mixerClose", handle)
        return 0

    def mixerGetLineInfoA(self, mu, handle, line, flags, _):
        flags &= 0xFFFFFFFF
        given = bytes(mu.mem_read(line, 0xAC)) if flags == 3 else bytes(mu.mem_read(line, 4)) + bytes(mu.mem_read(line + 12, 4))
        self.log("mixerGetLineInfoA", handle, flags, given)
        failed = self.failed("line")
        if not failed:
            mu.mem_write(line + 12, struct.pack("<I", self.lines[handle & 7]))
        return failed

    def mixerGetLineControlsA(self, mu, handle, controls, flags, _):
        self.log("mixerGetLineControlsA", handle, flags & 0xFFFFFFFF, bytes(mu.mem_read(controls, 0x14)))
        failed = self.failed("controls")
        if not failed:
            kind, out = struct.unpack("<I", bytes(mu.mem_read(controls + 8, 4)))[0], struct.unpack("<Q", bytes(mu.mem_read(controls + 0x14, 8)))[0]
            mu.mem_write(out + 4, struct.pack("<I", (handle & 7) << 8 | (kind == 0x20010002)))
        return failed

    def mixerGetControlDetailsA(self, mu, handle, details, flags, _):
        self.log("mixerGetControlDetailsA", handle, flags & 0xFFFFFFFF, bytes(mu.mem_read(details, 0x18)))
        failed = self.failed("get")
        control, out = struct.unpack("<I", bytes(mu.mem_read(details + 4, 4)))[0], struct.unpack("<Q", bytes(mu.mem_read(details + 0x18, 8)))[0]
        if not failed:
            mu.mem_write(out, struct.pack("<I", self.settings[control >> 8][control & 1]))
        return failed

    def mixerSetControlDetails(self, mu, handle, details, flags, _):
        out = struct.unpack("<Q", bytes(mu.mem_read(details + 0x18, 8)))[0]
        self.log("mixerSetControlDetails", handle, flags & 0xFFFFFFFF, bytes(mu.mem_read(details, 0x18)), bytes(mu.mem_read(out, 4)))
        return self.failed("set")


def mixer(args):
    def make(r):
        model = Mixers(r)
        lines = b"".join(struct.pack("<iIIii", r.choice([0, 1, 1]), i % 4, r.getrandbits(32), r.getrandbits(16), r.randrange(2))
                         for i in range(8))

        def setup(w):
            CURRENT["m"] = w.m
            model.install(w.m)
            w.write(static("win32/win_voice.cpp", "s_waveInLineInfo"), lines)
        return {"args": args(r), "setup": setup}
    return make


def _case(symbol, ret, make, n, seed):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "inputs": [make(r) for _ in range(n)]}


CASES = [
    _case("?Record_QueueAudioDataForEncoding@@YAHPEAUaudioSample_t@@@Z", "int", record, 1500, 52),
    _case("?Encode_Sample@@YAHPEAFPEADH@Z", "int", encode_sample, 80, 1),
    _case("?Encode_Init@@YA_NH@Z", "char", encode_state(lambda r: [r.choice([0, 0, 1, 2, 3, -1])]), 60, 10),
    _case("?Encode_Shutdown@@YA_NXZ", "char", encode_state(lambda r: []), 30, 11),
    _case("?Encode_GetFrameSize@@YAHXZ", "int", lambda r: (lambda n: {"args": [], "setup": lambda w: w.u32(va("g_frame_size"), n)})(
        r.getrandbits(16)), 20, 2),
    _case("?CL_IsUsingVoice@@YA_NW4LocalClientNum_t@@@Z", "char", simple(lambda r: [0]), 300, 3),
    _case("?CL_VoiceTransmit@@YAHW4LocalClientNum_t@@@Z", "int", simple(lambda r: [0]), 200, 4),
    _case("?Client_SendVoiceData@@YAHHPEBX@Z", "int", simple(send), 300, 5),
    _case("?Voice_IsLocalClientTalking@@YA_NPEAUSessionData@@W4LocalClientNum_t@@@Z", "char", simple(lambda r: [0, 0]), 200, 6),
    _case("?Mixer_InitWaveInLineInfo@@YAXXZ", "void", mixer(lambda r: []), 500, 402),
    _case("?Mixer_SetMuteState@@YAXIIH@Z", "void", mixer(lambda r: [r.randrange(8), 5, r.randrange(2)]), 100, 7),
    _case("?Mixer_SetRecordLevel@@YAXIIH@Z", "void", mixer(lambda r: [r.randrange(8), 5, 65535]), 100, 8),
    _case("?Mixer_SetWaveInRecordLevels@@YAXH@Z", "void", mixer(lambda r: [r.choice([65535, 100])]), 200, 9),
]
