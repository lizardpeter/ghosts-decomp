"""P0064 (B0122): the streamed sounds' FLAC decoder is libFLAC 1.5.0.

The exe's own code runs around both decoders: 1404E2290, which makes the 64 streams' decoders, 1404E23C0, which fills
their buffers (with its read and write callbacks), and 1404DA550, which reads a file's header. For the enhanced run the
exe's FLAC functions jump to the DLL's, as in the package. The files are made by libFLAC 1.2.1's encoder
(external/flac-1.2.1), compiled for this machine.
- every sound comes out exactly as it went in, from both decoders, in the same number of calls;
- a looping sound starts over without a gap or a stray sample;
- a damaged file: the buffer never gets more than it holds, the call returns, and the sound is right again after it;
- a file's header: the same format, length, seek table and header size.
From black-ops-2-decomp's test of its P0104.
"""
import functools
import random
import struct
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from unicorn.x86_const import UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX
import x64_driver

ROOT = Path(__file__).resolve().parents[2]
OPEN_STREAMS, FILL_STREAMS, SLOTS, READ_HEADER = 0x1404E2290, 0x1404E23C0, 0x14099C990, 0x1404DA550
DECODER = tuple("FLAC__stream_decoder_" + n for n in (
    "new", "delete", "init_stream", "set_metadata_respond", "process_until_end_of_metadata", "process_single",
    "get_decode_position", "reset"))
AREA, AREA_SIZE = 0x60000000, 0x2000000  # not cleared or rolled back between calls
CODE, JOB, DATA, OUT, MALLOC = AREA, AREA + 0x2000, AREA + 0x100000, AREA + 0x400000, AREA + 0x800000

ENCODER_SOURCE = r"""
#include <stdio.h>
#include <stdlib.h>
#include "FLAC/stream_encoder.h"
/* encoder <channels> <block size> <level> <out>: 16-bit samples from stdin */
int main(int argc, char **argv) {
    int channels = atoi(argv[1]), n = 0; short s; static int v[1 << 20];
    while (fread(&s, 2, 1, stdin) == 1) v[n++] = s;
    FLAC__StreamEncoder *e = FLAC__stream_encoder_new();
    FLAC__stream_encoder_set_channels(e, channels); FLAC__stream_encoder_set_bits_per_sample(e, 16);
    FLAC__stream_encoder_set_sample_rate(e, 48000); FLAC__stream_encoder_set_compression_level(e, atoi(argv[3]));
    FLAC__stream_encoder_set_blocksize(e, atoi(argv[2]));
    if (FLAC__stream_encoder_init_file(e, argv[4], 0, 0)) return 1;
    return !(FLAC__stream_encoder_process_interleaved(e, v, n / channels) && FLAC__stream_encoder_finish(e));
}
"""

DRIVER_SOURCE = r"""
typedef unsigned char u8; typedef unsigned int u32; typedef short s16;
typedef struct { u32 offset, pad; u8 *data, *next; u32 size, nextSize; void *seek, *nextSeek; s16 ring[0x800];
                 u32 readAt, writeAt; int buffered; u32 total, wanted, started; u8 ended, loop, whole, more; u32 loopSamples,
                 channels, bytes, consumed, thisCall; void *decoder; } Stream;
typedef struct { int state, pad; Stream *stream; int rest[12]; } Slot;
_Static_assert(sizeof(Stream) == 0x1068 && sizeof(Slot) == 0x40, "the exe's streams");
typedef struct { void (*open)(void), (*fill)(void); Slot *slot; u8 *data; s16 *out;
                 u32 size, channels, loopSamples, piece, room, made, most, calls; } Job;
int Play(Job *j) {
    j->open();
    Slot *t = j->slot; Stream *s = t->stream;
    u32 hold = 0x800 / j->channels;
    t->state = 2; s->channels = j->channels; s->bytes = j->size; s->data = j->data;
    u32 given = j->loopSamples ? j->size : j->piece < j->size ? j->piece : j->size; s->size = given;
    if (j->loopSamples) { s->loop = s->whole = 1; s->loopSamples = j->loopSamples; }
    for (int idle = 0; idle < 8 && j->made < j->room; j->calls++) {
        /* the file arrives a piece at a time, as from disk: the next one once there is a place for it */
        if (!j->loopSamples && !s->next && given < j->size) {
            u32 n = j->size - given < j->piece ? j->size - given : j->piece;
            s->next = j->data + given; s->nextSize = n; given += n;
        }
        if (given == j->size) s->ended = 1;
        if (s->buffered < 0 || s->buffered > (int)hold) return -1;
        s->wanted = hold - s->buffered;
        j->fill();
        if (s->buffered > (int)j->most) j->most = s->buffered;
        u32 n = s->buffered < 0 ? 0 : s->buffered; if (n > 480) n = 480; if (n > j->room - j->made) n = j->room - j->made;
        for (u32 i = 0; i < n; i++) {
            for (u32 c = 0; c < j->channels; c++) j->out[j->made * j->channels + c] = s->ring[(s->readAt * j->channels + c) & 0x7FF];
            s->readAt = (s->readAt + 1) % hold; j->made++;
        }
        s->buffered -= n;
        if (n) idle = 0; else idle++;
    }
    return s->started;
}
"""


@functools.lru_cache(None)
def encoder():
    out = Path(tempfile.mkdtemp())
    (out / "main.c").write_text(ENCODER_SOURCE)
    flac = ROOT / "external" / "flac-1.2.1"
    units = [flac / "src" / "libFLAC" / f"{n}.c" for n in (
        "bitmath", "bitwriter", "cpu", "crc", "fixed", "float", "format", "lpc", "md5", "memory", "stream_encoder",
        "stream_encoder_framing", "window", "metadata_object", "stream_decoder", "bitreader")]
    subprocess.run(["clang", "-O2", "-w", '-DVERSION="1.2.1"', "-DFLAC__HAS_OGG=0", "-DFLAC__NO_DLL", "-DFLAC__NO_ASM",
                    "-DHAVE_LROUND", "-DHAVE_STDINT_H", "-DHAVE_INTTYPES_H", "-DSIZE_T_MAX=SIZE_MAX",
                    f"-I{flac / 'include'}", f"-I{flac / 'src' / 'libFLAC' / 'include'}", str(out / "main.c"),
                    *map(str, units), "-lm", "-o", str(out / "encoder")], check=True)
    return out / "encoder"


def encode(samples, channels, block=1024, level=5):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "x.flac"
        subprocess.run([str(encoder()), str(channels), str(block), str(level), str(path)], check=True,
                       input=np.asarray(samples, "<i2").tobytes())
        return path.read_bytes()


def sound(kind, count, channels, seed=1):
    rnd, t = np.random.default_rng(seed), np.arange(count)
    if kind == "silence":
        one = [np.zeros(count)] * channels
    elif kind == "noise":  # full scale: stored as it is
        one = [rnd.integers(-32768, 32768, count) for _ in range(channels)]
    elif kind == "edges":  # the largest side channel and steps
        one = [np.where(t // 50 % 2, 32767, -32768) * (-1) ** c for c in range(channels)]
    else:
        one = [9000 * np.sin(t / (9 + c)) + 5000 * np.sin(t / 41 + c) + rnd.normal(0, 60, count) for c in range(channels)]
    return np.clip(np.stack(one, 1), -32768, 32767).astype(np.int16)


class Exe:
    """The exe's functions with its own decoder or, behind the package's jumps, the DLL's."""
    def __init__(self, env, enhanced):
        self.env, self.enhanced, self.mu = env, enhanced, env.machine.mu
        if not any(lo <= AREA <= hi for lo, hi, _ in self.mu.mem_regions()):
            self.mu.mem_map(AREA, AREA_SIZE)
        self.at, self.sizes, self.live = MALLOC, {}, set()
        heap = "api-ms-win-crt-heap-l1-1-0.dll!"
        env.machine.on_import(heap + "malloc", lambda mu: self.allocate(mu.reg_read(UC_X86_REG_RCX), b"\xA5"))
        env.machine.on_import(heap + "calloc", lambda mu: self.allocate(mu.reg_read(UC_X86_REG_RCX) * mu.reg_read(UC_X86_REG_RDX), b"\0"))
        env.machine.on_import(heap + "realloc", self.realloc)
        env.machine.on_import(heap + "free", self.free)

    def allocate(self, size, fill):
        assert self.at + size < AREA + AREA_SIZE
        self.mu.mem_write(self.at, fill * size + b"\xEE" * 16)
        self.mu.reg_write(UC_X86_REG_RAX, self.at)
        self.sizes[self.at] = size
        self.live.add(self.at)
        self.at += size + 47 & ~15

    def realloc(self, mu):
        old, size = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX)
        kept = bytes(mu.mem_read(old, min(size, self.sizes[old]))) if old else b""
        self.live.discard(old)
        self.allocate(size, b"\xA5")
        mu.mem_write(mu.reg_read(UC_X86_REG_RAX), kept)

    def free(self, mu):
        at = mu.reg_read(UC_X86_REG_RCX)
        if at:
            self.live.remove(at)

    def call(self, va, args, expected):
        mu, env = self.mu, self.env
        saved = [(env.table[n], bytes(mu.mem_read(env.table[n], 14))) for n in DECODER]
        for (at, _), n in zip(saved, DECODER):
            if self.enhanced:
                mu.mem_write(at, b"\xe9" + struct.pack("<i", env.dll.exports[n] - at - 5))
            mu.ctl_remove_cache(at, at + 14)
        try:
            got = env.machine.call(va, args, "int", None, {}, {env.dll.exports[n]: "" for n in DECODER}, 2_000_000_000)
        finally:
            for at, code in saved:
                mu.mem_write(at, code)
                mu.ctl_remove_cache(at, at + 14)
        assert not isinstance(got[0], str), got[0]
        entered = {o[0] for o in got[3]}
        assert (env.dll.exports[expected] in entered) if self.enhanced else not entered, "the wrong decoder ran"
        for at, size in self.sizes.items():
            assert bytes(mu.mem_read(at + size, 16)) == b"\xEE" * 16, "wrote past the end of a block"
        return got[0]


class Play:
    def __init__(self, env, enhanced, data, channels, room, loop=0, piece=0x3000):
        exe = Exe(env, enhanced)
        code, entry = x64_driver.build(DRIVER_SOURCE, "Play")
        mu = exe.mu
        mu.mem_write(CODE, code)
        mu.ctl_remove_cache(CODE, CODE + len(code))
        mu.mem_write(DATA, bytes(0x300000))
        mu.mem_write(DATA, data)
        mu.mem_write(OUT, bytes(room * channels * 2))
        mu.mem_write(JOB, struct.pack("<5Q8I", OPEN_STREAMS, FILL_STREAMS, SLOTS, DATA, OUT, len(data), channels, loop,
                                      piece, room, 0, 0, 0))
        result = exe.call(CODE + entry, [JOB], DECODER[5])
        assert result == 1, ("the decoder never started, or the buffer overflowed", result)
        self.made, self.most, self.calls = struct.unpack("<3I", mu.mem_read(JOB + 5 * 8 + 5 * 4, 12))
        self.out = np.frombuffer(bytes(mu.mem_read(OUT, self.made * channels * 2)), "<i2").reshape(-1, channels)


def test_same_sound(env):
    for kind, channels, block, level in (
            ("music", 2, 1024, 5), ("music", 1, 1024, 8), ("music", 2, 576, 0), ("noise", 2, 1024, 5), ("edges", 2, 1024, 8),
            ("silence", 1, 1024, 5), ("noise", 1, 576, 8)):
        pcm = sound(kind, 9000, channels)
        data = encode(pcm, channels, block, level)
        old, new = (Play(env, e, data, channels, 12000) for e in (False, True))
        assert np.array_equal(old.out, pcm), (kind, "original", old.made)
        assert np.array_equal(new.out, pcm), (kind, channels, block, level, new.made)
        assert (old.calls, old.most) == (new.calls, new.most), (kind, old.calls, new.calls, old.most, new.most)


def test_loops(env):
    pcm = sound("music", 5120, 1, 3)
    data = encode(pcm, 1)
    want = np.concatenate([pcm] * 4)[:16000]
    for enhanced in (False, True):
        play = Play(env, enhanced, data, 1, 16000, loop=len(pcm))
        assert play.made == 16000 and np.array_equal(play.out, want), (enhanced, play.made)


def test_damaged_files(env):
    rnd = random.Random(92)
    pcm = sound("music", 16000, 1, 4)
    data = encode(pcm, 1)
    recovered = 0
    for i in range(12):
        bad = bytearray(data)
        at = rnd.randrange(len(data) // 5, len(data) // 2)
        if i % 3 == 0:  # a frame or more gone
            del bad[at:at + rnd.randrange(500, 5000)]
        elif i % 3 == 1:
            bad[at] ^= 1 << rnd.randrange(8)
        else:
            bad[at:at + 600] = bytes(rnd.randrange(256) for _ in range(600))
        play = Play(env, True, bytes(bad), 1, 20000)
        assert play.most <= 0x800, (i, play.most)
        assert play.made <= len(pcm), (i, play.made)
        recovered += np.array_equal(play.out[-2000:], pcm[-2000:])
    assert recovered >= 11, recovered
    for i in range(6):  # nothing but noise, and a header that promises everything
        Play(env, True, data[:42] + bytes(rnd.randrange(256) for _ in range(20000)), 1, 4000)


def test_file_headers(env):
    """1404DA550: the format, the length, the seek table and where the frames start; false when a block is missing."""
    pcm = sound("music", 9000, 2)
    plain = encode(pcm, 2)
    info, blocks, at = plain[4:42], [], 42
    points = [(0, 0, 1024), (4096, 7000, 1024), (0xFFFFFFFFFFFFFFFF, 0, 0)]
    seek = b"".join(struct.pack(">QQH", *p) for p in points)
    frames = plain[plain.index(b"\xff\xf8"):]

    def block(kind, body, last=False):
        return bytes([kind | last << 7]) + len(body).to_bytes(3, "big") + body
    full = [block(3, seek), block(2, b"fsiz" + struct.pack("<I", 123456)), block(1, bytes(40), True)]
    stream_info = b"\0" + info[1:]
    files = {"whole": b"fLaC" + stream_info + b"".join(full) + frames,
             "no seek table": b"fLaC" + stream_info + b"".join(full[1:]) + frames,
             "no size": b"fLaC" + stream_info + full[0] + full[2] + frames,
             "cut": (b"fLaC" + stream_info + b"".join(full))[:70], "not FLAC": b"RIFF" + bytes(400)}
    for name, data in files.items():
        seen = []
        for enhanced in (False, True):
            exe = Exe(env, enhanced)
            mu, sound_at, out = exe.mu, AREA + 0x4000, AREA + 0x5000
            mu.mem_write(DATA, data + bytes(64))
            mu.mem_write(sound_at, bytes(0x100))
            mu.mem_write(out, bytes(16))
            # RCX sound, RDX data, R8 size, R9 where the seek points go, stack: their number
            result = exe.call(READ_HEADER, [sound_at, DATA, len(data), out, out + 8], DECODER[2]) & 0xFF
            pointer, count = struct.unpack("<QI", mu.mem_read(out, 12))
            table = bytes(mu.mem_read(pointer, 0x18 * count)) if result else b""
            fields = bytearray(mu.mem_read(sound_at, 0x100))
            if result:
                assert struct.unpack_from("<Q", fields, 0x10)[0] == pointer
                fields[0x10:0x18] = bytes(8)
                assert exe.live == {pointer}, "memory kept"
                table = [struct.unpack_from("<QQI", table, 0x18 * i) for i in range(count)]
                if not enhanced:  # the exe's decoder fills only the low half of a point's sample count
                    assert all(p[2] >> 16 == 0xA5A5 for p in table), table
                    table = [(a, b, c & 0xFFFF) for a, b, c in table]
            seen.append((result, bytes(fields) if result else None, table, count))
        assert seen[0] == seen[1], (name, seen)
        assert seen[0][0] == (name == "whole"), (name, seen[0][0])
        if name == "whole":
            assert seen[1][2] == points
            assert struct.unpack_from("<I", seen[1][1], 8)[0] == len(data) - len(frames), "where the frames start"
