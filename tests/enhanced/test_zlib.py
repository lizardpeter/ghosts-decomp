"""P0063 (B0121): both of the game's copies of zlib 1.1.4 are zlib 1.4.

The exe's functions and the enhanced DLL's run side by side in the emulator, the DLL's behind the jumps the package puts
at the exe's entries, so the exe's own inflateInit_, deflateInit_, unzip and MemFile code calls them.
- inflate: for the zlib/ and the db_zlib/ copy, whole streams, split input, small pieces of output, a second stream after
  the first: the same output, results, counts and adler as the exe's;
- damaged and cut-off streams: every one the exe refuses is refused, and so are those whose copies reach back before the
  data's start, which 1.1.4 fills with whatever its memory held; nothing is written past the output;
- the stream structure: the zlib/ copy's ends at 0x50, and what follows it (unzip's own field) is never written;
- memory: every block is freed once; and in the 0x20000 bytes fastfiles lend, never past the end;
- deflate: what the exe's MemFile code packs, both zlibs' inflate unpacks to the same data, and too little room fails.
"""
import random
import struct
import zlib

from harness import SCRATCH
from unicorn.x86_const import UC_X86_REG_RAX, UC_X86_REG_RCX
import x64_driver

DB, ZLIB = "db", "zlib"
# copy: (names of the replaced functions, inflateInit_ (which calls inflateInit2_), size of its z_stream)
COPIES = {DB: (("db_inflateInit2_", "db_inflate", "db_inflateEnd"), 0x140695E80, 0x58),
          ZLIB: (("inflateInit2_", "inflate", "inflateEnd"), 0x14056D990, 0x50)}
DEFLATE = ("deflateInit2_", "deflate", "deflateEnd")
UNCOMPRESS, COMPRESS = 0x1405415D0, 0x140542580  # MemFile's one-buffer helpers: (in, in size, out, room) -> size
AREA, AREA_SIZE = 0x76000000, 0x400000  # not cleared or rolled back between calls
LIMIT = 400_000_000

DRIVER = r"""
typedef unsigned char u8; typedef unsigned int u32; typedef unsigned long long u64;
typedef struct { u8 *next_in; u32 avail_in, total_in; u8 *next_out; u32 avail_out, total_out; const char *msg;
                 u8 *state; u8 *(*zalloc)(void *, u32, u32); void (*zfree)(void *, void *); void *opaque;
                 int data_type; u32 adler; u32 past[4]; } Stream;
typedef struct { u32 in, out; int flush; int again; } Step;
typedef struct { int result; u32 used, made, total_in, total_out, adler, past; } Seen;
typedef struct { int (*init)(Stream *, const char *, int); int (*init2)(Stream *, int, const char *, int);
                 int (*inflate)(Stream *, int); int (*end)(Stream *);
                 void (*lend)(Stream *, void *, int); void (*unlend)(Stream *); u8 *memory;
                 u8 *input, *output; const char *version; Step *step; Seen *seen; int size, bits, steps, end_result; } Job;
static int Start(Job *j, Stream *s) {
    for (u32 i = 0; i < sizeof *s; i++) ((volatile u8 *)s)[i] = 0;
    for (int i = 0; i < 4; i++) s->past[i] = 0xBEEF0000 + i;
    if (j->memory) j->lend(s, j->memory, 0x20000);
    s->next_in = j->input;
    return j->bits == 15 ? j->init(s, j->version, j->size) : j->init2(s, j->bits, j->version, j->size);
}
static int End(Job *j, Stream *s) { int r = j->end(s); if (j->memory) j->unlend(s); return r; }
int Drive(Job *j) {
    Stream s;
    int r = Start(j, &s);
    if (r) return r;
    s.next_out = j->output;
    for (int i = 0; i < j->steps; i++) {
        Step *t = &j->step[i]; Seen *e = &j->seen[i];
        if (t->again) { u8 *o = s.next_out; if (End(j, &s)) return -100; r = Start(j, &s); if (r) return r; s.next_out = o; }
        u8 *in = s.next_in, *out = s.next_out;
        s.avail_in = t->in; s.avail_out = t->out;
        e->result = j->inflate(&s, t->flush);
        e->used = (u32)(s.next_in - in); e->made = (u32)(s.next_out - out);
        e->total_in = s.total_in; e->total_out = s.total_out; e->adler = s.adler; e->past = s.past[0];
        for (int k = 1; k < 4; k++) if (s.past[k] != 0xBEEF0000 + k) return -102;
    }
    j->end_result = End(j, &s);
    return s.state ? -103 : 0;
}
"""


class Heap:
    """malloc and free: every block freed once, nothing written past its end."""
    def __init__(self, env):
        self.mu, self.at, self.live = env.machine.mu, AREA + 0x200000, {}
        for name, fn in (("malloc", self.malloc), ("free", self.free)):
            env.machine.on_import(f"api-ms-win-crt-heap-l1-1-0.dll!{name}", fn)

    def malloc(self, mu):
        size = mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF
        at, self.at = self.at, self.at + size + 0x2F & ~0xF
        assert self.at < AREA + AREA_SIZE
        mu.mem_write(at, b"\xA5" * size + b"\xEE" * 16)
        self.live[at] = size
        mu.reg_write(UC_X86_REG_RAX, at)

    def free(self, mu):
        at = mu.reg_read(UC_X86_REG_RCX)
        if at:
            size = self.live.pop(at)  # KeyError: freed twice, or never allocated
            assert bytes(mu.mem_read(at + size, 16)) == b"\xEE" * 16, "wrote past the end of a block"


def run(env, va, args, names, enhanced, setup=None):
    """Call an original function with the package's jumps at `names` (enhanced) or with the exe as it is."""
    mu = env.machine.mu
    if not any(lo <= AREA <= hi for lo, hi, _ in mu.mem_regions()):
        mu.mem_map(AREA, AREA_SIZE)
    if setup:
        setup()
    heap = Heap(env)
    saved = [(env.table[n], bytes(mu.mem_read(env.table[n], 14))) for n in names]
    entered = []
    for (at, _), n in zip(saved, names):
        if enhanced:
            mu.mem_write(at, b"\xFF\x25\0\0\0\0" + struct.pack("<Q", env.dll.exports[n]))
        mu.ctl_remove_cache(at, at + 14)
    env.machine.observed = []
    try:
        got = env.machine.call(va, args, "int", None, {}, {env.dll.exports[n]: "" for n in names}, LIMIT)
    finally:
        for at, code in saved:
            mu.mem_write(at, code)
            mu.ctl_remove_cache(at, at + 14)
    assert not isinstance(got[0], str), got[0]
    entered = {o[0] for o in got[3]}
    assert (len(entered) == len(names)) if enhanced else not entered, ("the wrong zlib ran", entered)
    assert not heap.live, "memory kept"
    return got[0]


def drive(env, copy, data, bits, steps, enhanced, names=None):
    """[(result, used, made, total_in, total_out, adler)], output."""
    code, entry = x64_driver.build(DRIVER, "Drive")
    names, init, size = COPIES[copy]
    mu, n, room = env.machine.mu, len(steps), sum(s[1] for s in steps)
    job, step, seen, source, out, version, memory = (AREA + o for o in (0x2000, 0x3000, 0x8000, 0x10000, 0x40000, 0x2F00, 0x100000))
    assert len(data) < 0x2F000 and room + 64 < 0xC0000 and n * 28 < 0x8000

    def setup():
        mu.mem_write(AREA, code)
        mu.ctl_remove_cache(AREA, AREA + len(code))
        mu.mem_write(version, b"1.1.4\0")
        mu.mem_write(step, b"".join(struct.pack("<IIii", *s) for s in steps))
        mu.mem_write(source, data + b"\xEE" * 16)
        mu.mem_write(out, b"\xCC" * (room + 64))
        mu.mem_write(memory, bytes(0x20000) + b"\xDD" * 0x1000)
        mu.mem_write(job, struct.pack("<12Q4i", init, env.table[names[0]], env.table[names[1]], env.table[names[2]],
                                      env.table["DB_Zip_InitThreadMemory"], env.table["DB_Zip_ShutdownThreadMemory"],
                                      memory if copy == DB else 0, source, out, version, step, seen, size, bits, n, 99))
    result = run(env, AREA + entry, [job], names, enhanced, setup)
    assert result == 0, (copy, bits, result)
    assert struct.unpack("<i", mu.mem_read(job + 108, 4))[0] == 0, "inflateEnd"
    assert bytes(mu.mem_read(memory + 0x20000, 0x1000)) == b"\xDD" * 0x1000, "past the lent memory"
    if copy == DB:
        assert struct.unpack("<i", mu.mem_read(memory, 4))[0] == 0, "blocks of the lent memory kept"
    rows = [struct.unpack("<i6I", mu.mem_read(seen + 28 * i, 28)) for i in range(n)]
    if copy == ZLIB:
        assert all(r[6] == 0xBEEF0000 for r in rows), "wrote past the 0x50-byte stream"
    output = bytes(mu.mem_read(out, room + 64))
    assert output[room:] == b"\xCC" * 64, "wrote past the output"
    return [r[:6] for r in rows], output[:room], [r[6] for r in rows]


def deflated(data, bits, level=9, strategy=0):
    c = zlib.compressobj(level, zlib.DEFLATED, bits, 8, strategy)
    return c.compress(data) + c.flush()


def samples():
    rnd = random.Random(1)
    words = [bytes(rnd.randrange(97, 123) for _ in range(rnd.randrange(2, 9))) for _ in range(60)]
    text = b" ".join(rnd.choice(words) for _ in range(2500))
    return {"empty": b"", "one": b"x", "text": text, "zeros": bytes(9000), "noise": rnd.randbytes(3000),
            "far": rnd.randbytes(700) + bytes(33000) + text[:300] + rnd.randbytes(700)}


def test_whole_streams_match(env):
    rnd = random.Random(2)
    n = 0
    for name, plain in samples().items():
        for level, strategy in ((1, 0), (9, 0), (6, 4), (0, 0)):
            for bits in (15, -15):
                data = deflated(plain, bits, level, strategy)
                cut = rnd.randrange(len(data) + 1)
                more = len(plain) + 5
                for steps in ([[len(data), more, 2, 0]], [[len(data), more, 4, 0]],
                              [[cut, more, 2, 0], [len(data) - cut, more, 2, 0]],
                              [[len(data), more, 2, 0], [len(data), more, 2, 1]]):
                    if len(steps) == 2 and level != 9:
                        continue
                    for copy in COPIES:
                        want, out, past = drive(env, copy, data, bits, steps, False)
                        got, out2, past2 = drive(env, copy, data, bits, steps, True)
                        if steps[-1][3] == 0 and len(steps) == 2:
                            # how much of a cut input and output one call gets through is the library's choice
                            want, got = [(w[0], *w[3:]) for w in want[1:]], [(g[0], *g[3:]) for g in got[1:]]
                        elif bits < 0:  # 1.1.4 leaves adler of a raw stream at 0, zlib 1.4 too
                            assert all(r[5] == 0 for r in want + got), (want, got)
                        if bits < 0 and want[-1][0] in (0, -5):  # 1.1.4 is done, but wants one more byte to say so
                            assert want[-1][-3:-1] == (len(data), len(plain)) or len(steps) == 2
                            want[-1], got[-1] = want[-1][1:], got[-1][1:]
                        assert got == want, (copy, name, bits, level, steps, got, want)
                        assert past2[-1] == past[-1], ("db_inflate's copy of adler", past2, past)
                        assert out2.startswith(plain) and out.startswith(plain), (copy, name)
                        n += 1
    assert n > 200, n


def test_small_pieces(env):
    """Many small calls, as MemFile's one byte at a time and the fastfile reader's 0x2000-byte blocks."""
    for name in ("text", "far"):
        plain = samples()[name]
        for bits in (15, -15):
            data = deflated(plain, bits)
            for copy in COPIES:
                for enhanced in (False, True):
                    steps, left, first = [], len(plain), 300
                    while left:
                        out = 1 if len(steps) < first else min(left, 700)
                        steps.append([len(data), out, 2, 0])
                        left -= out
                    seen, out, _ = drive(env, copy, data + bytes(len(data)), bits, steps, enhanced)
                    assert out == plain, (name, copy, enhanced)
                    assert [s[2] for s in seen] == [s[1] for s in steps]
                    assert all(s[0] in (0, 1) for s in seen)


def test_damaged_streams_are_refused(env):
    rnd = random.Random(4)
    refused = accepted = unchecked = 0
    for name in ("text", "far", "noise"):
        plain = samples()[name][:4000]
        for bits in (15, -15):
            good = deflated(plain, bits)
            for k in range(40):
                bad = bytearray(good)
                for _ in range(rnd.randrange(1, 4)):
                    bad[rnd.randrange(len(bad) if rnd.random() < .5 else min(len(bad), 60))] ^= 1 << rnd.randrange(8)
                if rnd.random() < .2:
                    del bad[rnd.randrange(len(bad)):]
                copy = DB if k % 2 else ZLIB
                steps = [[len(bad), len(plain) + 50, 4, 0]]
                want, out, _ = drive(env, copy, bytes(bad), bits, steps, False)
                got, out2, _ = drive(env, copy, bytes(bad), bits, steps, True)
                if got[0][0] == 1 and want[0][0] == -5:
                    # a raw stream's end: 1.1.4 has done everything, but asks for one more byte before it says so
                    assert bits < 0 and got[0][1:] == want[0][1:] and out2 == out, (name, bits, got, want)
                elif got[0][0] == 1:
                    assert (got, out2) == (want, out), (name, bits, got, want)
                    accepted += 1
                elif want[0][0] == 1:  # B0121: a distance from before the data's start, which 1.1.4 doesn't check
                    assert got[0][0] == -3, (name, bits, got, want)
                    try:
                        zlib.decompress(bytes(bad), bits)
                        raise AssertionError("the data was good")
                    except zlib.error as e:
                        assert "distance too far back" in str(e), e
                    unchecked += 1
                refused += want[0][0] == -3 and got[0][0] == -3
    assert refused > 60 and accepted and unchecked, (refused, accepted, unchecked)


def test_memfile_packs_and_unpacks(env):
    """MemFile's own one-buffer helpers, with each zlib packing and each unpacking."""
    mu = env.machine.mu
    source, out = AREA + 0x10000, AREA + 0x80000
    inflate = COPIES[ZLIB][0]
    for name, plain in samples().items():
        for packer in (False, True):
            for room in (len(plain) + 200, *([len(plain) // 200] if len(plain) > 2000 else [])):
                def setup(data=plain, room=room):
                    mu.mem_write(source, data + b"\0")
                    mu.mem_write(out, b"\xCC" * (room + 64))
                size = run(env, COMPRESS, [source, len(plain), out, room], DEFLATE, packer, setup)
                packed = bytes(mu.mem_read(out, room + 64))
                assert packed[room:] == b"\xCC" * 64, "wrote past the output"
                assert size <= room
                if room < len(plain):
                    continue
                packed = packed[:size]
                assert zlib.decompress(packed) == plain, (name, packer)
                for unpacker in (False, True):
                    def setup(data=packed):
                        mu.mem_write(source, data)
                        mu.mem_write(out, b"\xCC" * (len(plain) + 64))
                    size = run(env, UNCOMPRESS, [source, len(packed), out, len(plain)], inflate, unpacker, setup)
                    got = bytes(mu.mem_read(out, len(plain) + 64))
                    assert (size, got) == (len(plain), plain + b"\xCC" * 64), (name, packer, unpacker)


def test_bad_arguments(env):
    version, stream = SCRATCH, SCRATCH + 0x100
    for init, size in ((DEFLATE[0], 0x50), ("inflateInit2_", 0x50), ("db_inflateInit2_", 0x58)):
        extra = [8, 15, 8, 0] if init == DEFLATE[0] else []

        def call(strm, text, n, enhanced):
            va = env.dll.exports[init] if enhanced else env.table[init]
            return env.machine.call(va, [strm, 6 if extra else 15, *extra, text, n], "int",
                                    lambda w: w.write(version, b"1.1.4\0" b"2.0\0"))[0]
        for args in ((stream, version, size ^ 8), (stream, version + 6, size), (stream, 0, size), (0, version, size)):
            want, got = call(*args, False), call(*args, True)
            assert want == got and want in (-6, -2), (init, args, want, got)
    for name in ("inflate", "db_inflate", "deflate"):
        assert env.call(name, [0, 0], "int")[0] == -2
    for name in ("inflateEnd", "db_inflateEnd", "deflateEnd"):
        assert env.call(name, [0], "int")[0] == -2
