"""P0067 (B0135 to B0138): downloaded pictures are decoded by libjpeg-turbo 3.2.2.

The exe's own function that draws a picture into an image (140514F40) runs whole around both decoders, over a model of
Direct3D: Image_Register hands out an image of a chosen size and the mapped texture is the test's memory, with other
memory on both sides. For the enhanced run the exe's two functions jump to the DLL's, as in the package.
- ordinary files: every way of storing color, odd sizes, restart markers: red, green, blue and 255 at the original's
  place, within 3 of the original's and as close to the picture before compression; everything beside the picture is 0;
- a picture wider than the image's shape, which the original writes 4 GB past the texture, is at the left edge;
- progressive files, which the original refuses, are the same picture as the plain file, bit for bit;
- a file whose Huffman table is longer than the original's room for it: the original writes it over its own return address;
- damaged, cut and oversized files, and ones asking for thousands of passes: decoded or refused, nothing written past the
  texture, and nothing in it when refused; every block of memory freed.
The JPEGs are made by libjpeg-turbo's encoder (external/libjpeg-turbo-3.2.2), compiled for this machine.
"""
import functools
import random
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

import numpy as np
import unicorn.x86_const as X
from com import ComModel

ROOT = Path(__file__).resolve().parents[2]
DRAW = 0x140514F40
SIZE, DECODE = "?sub_140699D30@@YAHPEBXHPEAH11@Z", "?sub_14069A620@@YAPEAXPEBXHPEAXHHHHHIHHP6AXXZ2@Z"
REGISTER, LOCK = "?Image_Register@@YAPEAUGfxImage@@PEBDEH@Z", "?R_LockImmediateContextWithPumpOnMain@@YAXXZ"
POOL_FUNCTIONS = (0x14069A6E0, 0x140699D10)
DEVICE, CTX, RES = "ID3D11Device", "ID3D11DeviceContext", "ID3D11Resource"
IMAGE = 0x00500000  # harness.py SCRATCH: the setup's first allocation
AREA, AREA_SIZE = 0x60000000, 0x4000000  # not cleared or rolled back between calls
DATA, POOL, POOL_SIZE, TEXTURE, MEMORY = AREA, AREA + 0x100000, 0x200000, AREA + 0x400000, AREA + 0xC00000
EDGE = 0x10000  # checked before and after the texture
RCX, RDX, R8, RAX, RSP = (getattr(X, f"UC_X86_REG_{n}") for n in ("RCX", "RDX", "R8", "RAX", "RSP"))
KEPT = [getattr(X, f"UC_X86_REG_{n}") for n in ("RBX", "RBP", "RSI", "RDI", "R12", "R13", "R14", "R15",
                                                *(f"XMM{i}" for i in range(6, 16)))]
LIMIT = 3_000_000_000

ENCODER_SOURCE = r"""
#include <stdio.h>
#include <stdlib.h>
#include "jpeglib.h"
/* encoder <w> <h> <planes> <h samples> <v samples> <quality> <progressive> <restart>: samples from stdin */
int main(int argc, char **argv) {
    int a[9]; for (int i = 1; i < 9; i++) a[i] = atoi(argv[i]);
    struct jpeg_compress_struct c; struct jpeg_error_mgr e; c.err = jpeg_std_error(&e);
    unsigned char *mem = 0; unsigned long n = 0;
    jpeg_create_compress(&c); jpeg_mem_dest(&c, &mem, &n);
    c.image_width = a[1]; c.image_height = a[2]; c.input_components = a[3];
    c.in_color_space = a[3] == 1 ? JCS_GRAYSCALE : a[3] == 3 ? JCS_RGB : JCS_CMYK;
    jpeg_set_defaults(&c); jpeg_set_quality(&c, a[6], 1);
    c.comp_info[0].h_samp_factor = a[4]; c.comp_info[0].v_samp_factor = a[5]; c.restart_interval = a[8];
    if (a[7]) jpeg_simple_progression(&c);
    jpeg_start_compress(&c, 1);
    unsigned char *row = malloc(a[1] * a[3]);
    while (c.next_scanline < c.image_height) { fread(row, a[3], a[1], stdin); jpeg_write_scanlines(&c, &row, 1); }
    jpeg_finish_compress(&c); fwrite(mem, 1, n, stdout); return 0;
}
"""


@functools.lru_cache(None)
def encoder():
    out, source = Path(tempfile.mkdtemp()), ROOT / "external" / "libjpeg-turbo-3.2.2" / "src"
    for name in ("jconfig.h", "jconfigint.h", "jversion.h"):  # not the stand-ins for this machine's own headers
        shutil.copy(ROOT / "external" / "config" / "libjpeg-turbo-3.2.2" / name, out)
    (out / "main.c").write_text(ENCODER_SOURCE)
    units = [source / f"{n}.c" for n in (
        "jcapimin", "jchuff", "jcinit", "jclhuff", "jcmarker", "jcmaster", "jcomapi", "jcparam", "jcphuff", "jdatadst",
        "jerror", "jfdctflt", "jmemmgr", "jmemnobs", "jpeg_nbits")]
    units += [p for k in ("jc", "jf", "ju") for p in sorted((source / "wrapper").glob(k + "*.c"))]
    subprocess.run(["clang", "-O1", "-w", "-D__forceinline=inline __attribute__((always_inline))",
                    "-D__declspec(x)=__thread", f"-I{out}", f"-I{source}", str(out / "main.c"), *map(str, units), "-lm",
                    "-o", str(out / "encoder")], check=True)
    return out / "encoder"


def make(samples, across=2, down=2, quality=90, progressive=0, restart=0):
    h, w, planes = samples.shape
    return subprocess.run([str(encoder()), *map(str, (w, h, planes, across, down, quality, progressive, restart))],
                          input=samples.astype(np.uint8).tobytes(), stdout=subprocess.PIPE, check=True).stdout


def picture(w, h, planes=3, kind="smooth", seed=1):
    y, x = np.mgrid[0:h, 0:w]
    if kind == "noise":
        return np.random.default_rng(seed).integers(0, 256, (h, w, planes))
    if kind == "edges":
        return np.stack([((x // 5 + y // 7 + c) % 2) * 255 for c in range(planes)], 2)
    return np.stack([128 + 100 * np.sin((x * (c + 1) + y * 2) / 23) for c in range(planes)], 2).astype(int)


class Fault(Exception):
    pass


def draw(env, enhanced, data, iw, ih, spare_pitch=0):
    """(what 140514F40 returns, the texture's pixels [ih, iw, 4], how many copies were made)"""
    m, mu = env.machine, env.machine.mu
    if not any(lo <= AREA <= hi for lo, hi, _ in mu.mem_regions()):
        mu.mem_map(AREA, AREA_SIZE)
    pitch = iw * 4 + spare_pitch
    size = pitch * ih
    assert EDGE + size + EDGE < MEMORY - TEXTURE and len(data) < POOL - DATA - 64
    mu.mem_write(DATA, data + b"\xEE" * 64)
    mu.mem_write(TEXTURE, b"\xAB" * (EDGE + size + EDGE))
    live, state, copies = {}, {"at": MEMORY, "jumps": {}}, []
    reg = mu.reg_read

    def malloc(mu):
        n = reg(RCX)
        if state["at"] + n + 64 > AREA + AREA_SIZE:
            return mu.reg_write(RAX, 0)
        mu.mem_write(state["at"], b"\xA5" * n + b"\xEE" * 32)
        live[state["at"]] = n
        mu.reg_write(RAX, state["at"])
        state["at"] += n + 47 & ~15

    def free(mu):
        at = reg(RCX)
        if at:
            n = live.pop(at)
            assert bytes(mu.mem_read(at + n, 32)) == b"\xEE" * 32, "wrote past the end of a block"

    def setjmp(mu):  # at the import stub's return: the return address is at rsp
        sp = reg(RSP)
        state["jumps"][reg(RCX)] = sp, bytes(mu.mem_read(sp, 8)), [reg(r) for r in KEPT]
        mu.reg_write(RAX, 0)

    def longjmp(mu):
        sp, back, kept = state["jumps"][reg(RCX)]
        mu.mem_write(sp, back)
        for r, v in zip(KEPT, kept):
            mu.reg_write(r, v)
        mu.reg_write(RAX, reg(RDX) & 0xFFFFFFFF or 1)
        mu.reg_write(RSP, sp)
    heap = "api-ms-win-crt-heap-l1-1-0.dll!"
    for name, fn in ((heap + "malloc", malloc), (heap + "free", free), ("vcruntime140.dll!__intrinsic_setjmp", setjmp),
                     ("vcruntime140.dll!longjmp", longjmp)):
        m.on_import(name, fn)
    desc = struct.pack("<11I", iw, ih, 1, 1, 87, 1, 0, 0, 8, 0, 0)
    replaced = {env.table[n]: env.dll.exports[n] for n in (SIZE, DECODE)}

    def forget():
        for at in replaced:
            mu.ctl_remove_cache(at, at + 16)

    def map_(call):
        call.mu.mem_write(call.arg(4), struct.pack("<QII", TEXTURE + EDGE, pitch, size))
        return 0

    def setup(w):
        model = ComModel({(RES, 10 * 8): "p", (DEVICE, 5 * 8): "ppp", (CTX, 14 * 8): "piiip", (CTX, 15 * 8): "pi",
                          (CTX, 47 * 8): "pp", (RES, 2 * 8): ""},
                         {(RES, 10 * 8): lambda call: call.write(call.arg(0), desc),
                          (DEVICE, 5 * 8): lambda call: (call.out_object(2, RES), 0)[1], (CTX, 14 * 8): map_,
                          (CTX, 15 * 8): lambda call: 0, (CTX, 47 * 8): lambda call: copies.append(1)})
        model.install(m)
        w.u64(env.table["?dx@@3UDxGlobals@@A"] + 0x08, model.new(DEVICE))
        w.u64(env.table["?dx@@3UDxGlobals@@A"] + 0x10, model.new(CTX))
        image = bytearray(0x68)
        struct.pack_into("<Q", image, 0, model.new(RES))
        struct.pack_into("<HH", image, 0x2C, iw, ih)
        assert w.alloc(bytes(image)) == IMAGE
        for at, to in replaced.items() if enhanced else ():
            w.write(at, b"\xe9" + struct.pack("<i", to - at - 5))
    forget()
    got = m.call(DRAW, [b"iotd_image\0", DATA, len(data), POOL, POOL_SIZE], "char", setup,
                 {env.table[REGISTER]: lambda mu: IMAGE, env.table[LOCK]: lambda mu: 0},
                 {to: "" for to in replaced.values()}, LIMIT)
    forget()
    entered = [o[0] for o in got[3] if o[0] in replaced.values()]
    assert bool(entered) == enhanced, "the wrong decoder ran"
    if isinstance(got[0], str):
        raise Fault(got[0])
    assert not live, ("memory kept", live)
    all_ = bytes(mu.mem_read(TEXTURE, EDGE + size + EDGE))
    assert all_[:EDGE] == all_[-EDGE:] == b"\xAB" * EDGE, "wrote outside the texture"
    assert bytes(mu.mem_read(DATA, len(data) + 64)) == data + b"\xEE" * 64
    rows = np.frombuffer(all_[EDGE:-EDGE], np.uint8).reshape(ih, pitch)
    if copies:
        assert not rows[:, iw * 4:].any(), "wrote between the rows"
    return got[0], rows[:, :iw * 4].reshape(ih, iw, 4).astype(int), len(copies)


def place(iw, ih, w, h):
    """Where the caller puts the picture's left edge."""
    f = np.float32
    if f(iw) / f(ih) == f(w) / f(h):
        return 0
    n = int(f(f(h) / f(ih)) * f(iw)) - w
    return n // 2 if n >= 0 else -(-n // 2)


def check_place(pixels, w, h, left):
    inside = np.zeros(pixels.shape[:2], bool)
    inside[:h, left:left + w] = True
    assert not pixels[~inside].any(), "something beside the picture"
    assert (pixels[inside][:, 3] == 255).all(), "alpha"
    return pixels[:h, left:left + w, :3]


def test_ordinary_files(env):
    worst = 0
    for kind in ("smooth", "edges", "noise"):
        for iw, ih, w, h, across, down, quality, restart, spare in (
                (128, 64, 128, 64, 2, 2, 90, 0, 0), (128, 64, 120, 60, 2, 2, 75, 3, 64), (128, 64, 63, 61, 1, 1, 90, 0, 0),
                (128, 64, 33, 64, 2, 1, 90, 5, 0), (128, 64, 77, 45, 1, 2, 95, 0, 32), (64, 128, 1, 5, 2, 2, 90, 0, 0),
                (100, 75, 17, 33, 4, 1, 90, 0, 0)):
            before = picture(w, h, kind=kind)
            data = make(before, across, down, quality, 0, restart)
            left = place(iw, ih, w, h)
            assert left >= 0
            both = []
            for enhanced in (False, True):
                ok, pixels, copies = draw(env, enhanced, data, iw, ih, spare)
                assert (ok, copies) == (1, 1), (enhanced, kind, w, h, ok, copies)
                both.append(check_place(pixels, w, h, left))
            apart = np.abs(both[0] - both[1])
            error = [np.abs(b - before).mean() for b in both]
            key = (kind, across, down)
            assert error[1] < error[0] + 0.05, (key, w, h, error)
            if across == 2 and down == 1:  # B0137: the exe takes the second last pair's color for the last one's
                assert kind != "noise" or apart[:, -2:].max() > 30
                apart = apart[:, :-2]
            if w > 4:  # libjpeg-turbo doesn't smooth the color of a picture a few pixels wide
                worst = max(worst, int(apart.max()))
    assert worst == 3, worst


def test_wider_than_the_image(env):
    """B0135: half the image's height, all of its width: the caller's left edge is -32."""
    before = picture(64, 32)
    data = make(before)
    assert place(64, 64, 64, 32) == -16
    try:
        draw(env, False, data, 64, 64)
        raise AssertionError("the original wrote inside the texture")
    except Fault as e:
        assert "write" in str(e).lower() or "WRITE" in str(e), e
    ok, pixels, _ = draw(env, True, data, 64, 64)
    assert ok == 1 and np.abs(check_place(pixels, 64, 32, 0) - before).mean() < 4


def test_progressive_and_gray(env):
    """B0138: the original refuses both before it touches the texture (progressive) or after clearing it (gray)."""
    for kind in ("smooth", "noise"):
        for across, down in ((2, 2), (1, 1)):
            before = picture(90, 50, kind=kind)
            plain, passes = (make(before, across, down, progressive=p) for p in (0, 1))
            assert draw(env, False, passes, 100, 50)[0] == 0
            want, got = draw(env, True, plain, 100, 50), draw(env, True, passes, 100, 50)
            assert want[0] == got[0] == 1 and np.array_equal(want[1], got[1]), (kind, across)
    before = picture(90, 50, 1)
    data = make(before, 1, 1)
    assert draw(env, False, data, 100, 50)[0] == 0
    ok, pixels, _ = draw(env, True, data, 100, 50)
    assert ok == 1 and np.abs(check_place(pixels, 90, 50, 5) - before).mean() < 2


def refused(env, data, iw=64, ih=64):
    ok, pixels, copies = draw(env, True, data, iw, ih)
    assert ok == 0, "accepted"
    assert not copies or not pixels.any(), "refused, but something was drawn"


def test_oversized_huffman_table(env):
    """B0136: eight lengths of 255 codes, 2040 values where the decoder has room for 256."""
    counts = bytes(8) + b"\xFF" * 8
    table = b"\x13" + counts + b"\x41" * sum(counts)
    data = b"\xFF\xD8\xFF\xC4" + struct.pack(">H", 2 + len(table)) + table + make(picture(32, 32))[2:]
    try:
        draw(env, False, data, 64, 64)
        raise AssertionError("the original refused it")
    except Fault as e:
        assert "0x4141414141414141" in str(e), e  # it returned to where the file says
    refused(env, data)


def test_refused_files(env):
    before = picture(64, 64, kind="noise")
    good = make(before)
    passes = make(before, progressive=1)
    scan = good.rindex(b"\xFF\xDA")
    frame = good.index(b"\xFF\xC0")
    last = passes.rindex(b"\xFF\xDA")

    def sized(h, w):
        return good[:frame + 5] + struct.pack(">HH", h, w) + good[frame + 9:]
    assert draw(env, True, good[:-2], 64, 64)[0] == 1  # only the end marker is missing
    for data in (good[:scan + 400], good[:scan], good[:scan + 14], good[:frame + 6], good[:2], b"\xFF", good[1:], bytes(500),
                 b"\x89PNG\r\n\x1a\n" + bytes(200), passes[:last], passes[:last + 60],
                 passes[:-2] + passes[last:-2] * 300 + b"\xFF\xD9",  # a pass 300 times over
                 make(picture(32, 32, 4), 1, 1),               # four planes
                 make(picture(65, 64)), make(picture(64, 65)), sized(65535, 65535), sized(0, 64), sized(64, 0)):
        refused(env, data)


def test_bounds_of_the_decoder(env):
    """The decode function alone, asked for more than its caller asks: never outside the texture it was told of."""
    data = make(picture(40, 30))
    m, mu = env.machine, env.machine.mu
    draw(env, True, data, 64, 64)  # leaves the file and the imports' models in place
    for args, want in (((64, 64, 24, 34, 4, 256), 1), ((64, 64, 25, 0, 4, 256), 0), ((64, 64, 0, 35, 4, 256), 0),
                       ((64, 64, 64, 0, 4, 256), 0), ((64, 64, 2 ** 31 - 1, 0, 4, 256), 0), ((64, 64, 0, 64, 4, 256), 0),
                       ((64, 64, 0, -1, 4, 256), 0), ((64, 64, 0, 0, 3, 256), 0), ((64, 64, 0, 0, 4, 255), 0),
                       ((39, 64, 0, 0, 4, 256), 0), ((0, 0, 0, 0, 4, 256), 0), ((64, 64, -2 ** 31, 0, 4, 256), 1)):
        mu.mem_write(TEXTURE, b"\xAB" * (EDGE * 2 + 0x4000))
        got = m.call(env.dll.exports[DECODE], [DATA, len(data), TEXTURE + EDGE, *(a & 0xFFFFFFFF for a in args), 1, 0, 0, 0],
                     "int64", limit=LIMIT)[0]
        after = bytes(mu.mem_read(TEXTURE, EDGE * 2 + 0x4000))
        assert got == (TEXTURE + EDGE if want else 0), (args, got)
        assert after[:EDGE] == after[-EDGE:] == b"\xAB" * EDGE, args
        assert want or after == b"\xAB" * len(after), (args, "refused, but something was drawn")


def test_damaged_files(env):
    rnd = random.Random(67)
    files = [make(picture(w, h, kind=k), a, d, 85, p, r) for w, h, k, a, d, p, r in (
        (48, 40, "smooth", 2, 2, 0, 0), (33, 48, "noise", 1, 1, 0, 2), (48, 31, "edges", 2, 1, 1, 0),
        (40, 48, "noise", 2, 2, 1, 3))]
    count = [0, 0]
    for k in range(240):
        data = bytearray(files[k % 4])
        first = data.index(b"\xFF\xDA") if k % 3 else len(data)  # two of three in the headers
        for _ in range(rnd.choice((1, 1, 2, 5))):
            data[rnd.randrange(2, first)] = rnd.choice((rnd.randrange(256), 0, 255))
        if k % 5 == 0:
            del data[rnd.randrange(len(data)):]
        ok, pixels, copies = draw(env, True, bytes(data), 48, 48)
        count[ok] += 1
        if ok:
            shown = pixels[..., 3] == 255
            assert not pixels[~shown].any() and shown.any()
        else:
            assert not pixels.any() or not copies, "refused, but something was drawn"
    assert min(count) > 40, count
    print(f"    {count[0]} refused, {count[1]} drawn")
