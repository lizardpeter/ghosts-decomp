"""P0095 (B0178, B0179): the microphone's gain clips, its level and mute are the game's own, and no Windows recording
device is touched."""
import random
import struct

import test_voice as V  # tests/differential
from syms import static, va
from win32_display import CURRENT

RECORD = "?Record_QueueAudioDataForEncoding@@YAHPEAUaudioSample_t@@@Z"
INIT = "?Mixer_InitWaveInLineInfo@@YAXXZ"


def _capture(env, samples, mute=0, level=65535.0, scaler=1.0, held=1, original=False, queued=0):
    """The encoder's frames, the average level, the sent packets and the return value for one block."""
    r = random.Random(1)
    speex, state = V._speex(r, 160)
    speex[V.SPEEX_WRITE] = lambda mu: 38
    frames, sent = [], []
    encode = speex[V.SPEEX_ENCODE]

    def frame(mu):
        encode(mu)
        frames.append(struct.unpack("<160h", CURRENT["m"].observed[-1][3]))
        return 1
    speex[V.SPEEX_ENCODE] = frame

    def setup(w):
        CURRENT["m"] = w.m
        V._dvar(w, "cl_voice", 1)
        V._dvar(w, "cl_pushToTalk", 1)
        V._dvar(w, "winvoice_mic_mute", mute)
        V._dvar(w, "winvoice_mic_reclevel", level, "<f")
        w.write(va("cl_talkKeyHeld"), bytes([held]))
        w.write(va("cl_voiceCommunication") + 0xA28, struct.pack("<ii", queued, 0))
        w.write(va("voice_current_scaler"), struct.pack("<f", scaler))
        w.u32(va("g_frame_size"), 160)
        w.m.mu.mem_write(V.SAMPLE, struct.pack("<QiiiiBxxxii", V.BUFFER, 2 * len(samples), len(samples), 2, 16000, 0, 1, 0))
        w.m.mu.mem_write(V.BUFFER, struct.pack(f"<{len(samples)}h", *samples))
    fakes = {**speex, V.CLOCK: lambda mu: 1000, "?Dvar_GetInt@@YAHPEBD@Z": lambda mu: 25000, V.WRITE_PACKET: lambda mu: sent.append(1)}
    if original:
        hooks = {env.table[s]: fn for s, fn in fakes.items()}
        value, _, written, _ = env.machine.call(env.table[RECORD], [V.SAMPLE], "int", setup, hooks)
    else:
        value, _, written, _ = env.call(RECORD, [V.SAMPLE], "int", setup, fakes)
    assert isinstance(value, int), value
    at = va("voice_current_voicelevel")
    average = struct.unpack("<f", b"".join(written.get(at + i, b"\0") for i in range(4)))[0]
    assert original or va("voice_current_scaler") not in written, "the gain is put back"
    return frames, average, len(sent), value


LOUD = [30000 if i % 2 else -30000 for i in range(320)]


def test_unity_gain_is_the_original(env):
    r = random.Random(2)
    for _ in range(5):
        samples = [r.randint(-32768, 32767) for _ in range(500)]
        assert _capture(env, samples) == _capture(env, samples, original=True)


def test_loud_samples_clip(env):
    frames, average, _, _ = _capture(env, LOUD, scaler=1.5)
    assert set(frames[0]) == {-32768, 32767} and 32767 <= average <= 32768
    wrapped, _, _, _ = _capture(env, LOUD, scaler=1.5, original=True)
    assert set(wrapped[0]) == {20536, -20536}, "the original wraps to the other sign"


def test_record_level_is_a_gain(env):
    frames, _, _, _ = _capture(env, LOUD, level=32767.5)
    assert set(frames[0]) == {-15000, 15000}


def test_mute(env):
    frames, average, sent, value = _capture(env, LOUD, mute=1, queued=3)
    assert not frames and average == 0.0 and value == 0 and sent == 1, "what was said before the mute still goes out"
    assert _capture(env, LOUD, mute=1, held=0)[:2] == ([], 0.0)


def test_no_recording_device_is_touched(env):
    calls = []

    def setup(w):
        CURRENT["m"] = w.m
        V.Mixers(random.Random(1)).install(w.m)
        w.write(static("win32/win_voice.cpp", "s_waveInLineInfo"), bytes(range(160)))
    value, _, written, observed = env.call(INIT, [], "void", setup)
    assert value is None and not observed, observed
    at = static("win32/win_voice.cpp", "s_waveInLineInfo")
    assert all(written.get(at + i, b"\0") == b"\0" for i in range(1, 160)), "no line found: nothing to set or restore"
