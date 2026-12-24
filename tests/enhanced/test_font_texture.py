"""P0120, P0121 (B0182): text as sharp as the screen (enhanced/gfx_d3d/font_outlines.cpp, font_file.cpp, block_texture.cpp, r_font.cpp).

The outlines, built for the machine the tests run on, with fonts made here from shapes whose true picture is known:
- drawn at four times the size from the texels alone, letters are several times closer to the shapes than the texels stretched, in the
  largest font and in a smaller one, and averaged down again they are the old texture's: the layout stays;
- with the typeface's file, made here too, they are closer still. One whose letters are others', or that is cut off or damaged, changes
  nothing and nothing outside it is read;
- the HUD's seven-segment digits are drawn from their shapes, and other digits aren't taken for them.
The BC3 blocks hold what is put into them. R_RegisterFont, emulated, finds the original's font."""
import ctypes as C
import math
import random
import struct
import subprocess
import tempfile
from functools import lru_cache
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SIDE, SCALE = 128, 4
SHAPES = {  # contours in a unit box, y up, clockwise
    "H": [[(0, 0), (0, 1), (.3, 1), (.3, .58), (.7, .58), (.7, 1), (1, 1), (1, 0), (.7, 0), (.7, .42), (.3, .42), (.3, 0)]],
    "L": [[(0, 0), (0, 1), (.3, 1), (.3, .2), (1, .2), (1, 0)]],
    "Z": [[(0, 0), (0, .2), (.65, .8), (0, .8), (0, 1), (1, 1), (1, .8), (.35, .2), (1, .2), (1, 0)]],
    "V": [[(0, 1), (.3, 1), (.5, .35), (.7, 1), (1, 1), (.65, 0), (.35, 0)]],
    "D": [[(0, 0), (0, 1), (.7, 1), (1, .7), (1, .3), (.7, 0)], [(.3, .22), (.6, .22), (.72, .38), (.72, .62), (.6, .78), (.3, .78)]]}
LIT = [0x7D, 0x60, 0x37, 0x67, 0x6A, 0x4F, 0x5F, 0x61, 0x7F, 0x6F]


class Glyph(C.Structure):
    _fields_ = [("letter", C.c_uint16), ("x0", C.c_int8), ("y0", C.c_int8), ("dx", C.c_uint8), ("w", C.c_uint8), ("h", C.c_uint8),
                ("s0", C.c_float), ("t0", C.c_float), ("s1", C.c_float), ("t1", C.c_float)]


class Font(C.Structure):
    _fields_ = [("name", C.c_char_p), ("pixelHeight", C.c_int), ("glyphCount", C.c_int), ("material", C.c_void_p),
                ("glow", C.c_void_p), ("glyphs", C.POINTER(Glyph))]


@lru_cache(None)
def library():
    folder = tempfile.mkdtemp()
    src = [ROOT / "tests/enhanced/font_probe.cpp"] + [ROOT / f"enhanced/gfx_d3d/{n}.cpp" for n in
                                                      ("coverage", "font_file", "font_outlines", "block_texture")]
    subprocess.run(["clang++", "-O2", "-std=c++20", "-shared", "-fPIC", f"-I{ROOT}/enhanced/include", f"-I{ROOT}/include",
                    *map(str, src), "-o", folder + "/probe.so"], check=True)
    return C.CDLL(folder + "/probe.so")


def inside(letter, x, y):
    crossings = 0
    for contour in SHAPES[letter]:
        for (ax, ay), (bx, by) in zip(contour, contour[1:] + contour[:1]):
            if (ay > y) != (by > y) and x < ax + (y - ay) * (bx - ax) / (by - ay):
                crossings += 1
    return crossings % 2


def picture(letter, w, h, size):
    out = bytearray()
    for y in range(h * size):
        for x in range(w * size):
            out.append(round(sum(inside(letter, (x + (i + .5) / 6) / (w * size), 1 - (y + (j + .5) / 6) / (h * size))
                                 for j in range(6) for i in range(6)) * 255 / 36))
    return bytes(out)


def font(pixels, letters, x, y, w, h, height, draw=picture):
    glyphs = (Glyph * len(letters))()
    for i, c in enumerate(letters):
        for row, line in enumerate(zip(*[iter(draw(c, w, h, 1))] * w)):
            pixels[(y + row) * SIDE + x:(y + row) * SIDE + x + w] = bytes(line)
        glyphs[i] = Glyph(ord(c), 0, -h, w + 1, w, h, x / SIDE, y / SIDE, (x + w) / SIDE, (y + h) / SIDE)
        x += w + 2
    return Font(b"fonts/x", height, len(letters), None, None, glyphs)


def draw(pixels, fonts, file=None, size=None):
    out = C.create_string_buffer(SIDE * SIDE * SCALE * SCALE)
    pointers = (C.POINTER(Font) * len(fonts))(*map(C.pointer, fonts))
    assert library().Draw(bytes(pixels), SIDE, SIDE, pointers, len(fonts), out, SIDE * SCALE, SIDE * SCALE, file, size or len(file or b""))
    return out.raw


def cut(texture, glyph, k):
    wide = SIDE * k
    x, y = round(glyph.s0 * wide), round(glyph.t0 * wide)
    return b"".join(texture[(y + r) * wide + x:(y + r) * wide + x + glyph.w * k] for r in range(glyph.h * k))


def rms(a, b):
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)) / len(a)) / 255


def stretched(glyph, pixels):
    """The glyph's texels at SCALE times the size, blended as the screen showed them."""
    small, w, h, out = cut(pixels, glyph, 1), glyph.w, glyph.h, bytearray()
    at = lambda x, y: small[min(max(y, 0), h - 1) * w + min(max(x, 0), w - 1)]
    for y in range(h * SCALE):
        for x in range(w * SCALE):
            u, v = (x + .5) / SCALE - .5, (y + .5) / SCALE - .5
            i, j = math.floor(u), math.floor(v)
            u, v = u - i, v - j
            out.append(round((at(i, j) * (1 - u) + at(i + 1, j) * u) * (1 - v) + (at(i, j + 1) * (1 - u) + at(i + 1, j + 1) * u) * v))
    return bytes(out)


def errors(texture, pixels, f):
    old = new = down = 0
    for i in range(f.glyphCount):
        g = f.glyphs[i]
        true, got = picture(chr(g.letter), g.w, g.h, SCALE), cut(texture, g, SCALE)
        new += rms(got, true) / f.glyphCount
        old += rms(stretched(g, pixels), true) / f.glyphCount
        wide = g.w * SCALE
        back = bytes(round(sum(got[(y * SCALE + j) * wide + x * SCALE + i] for j in range(SCALE) for i in range(SCALE)) / SCALE ** 2)
                     for y in range(g.h) for x in range(g.w))
        down = max(down, rms(back, cut(pixels, g, 1)))
    return old, new, down


def two_fonts():
    pixels = bytearray(SIDE * SIDE)
    return pixels, [font(pixels, "HLZVD", 2, 2, 20, 28, 40), font(pixels, "HLZVD", 2, 40, 11, 15, 22)]


def typeface(shapes):
    """A TrueType file with these letters: head, maxp, loca, glyf, cmap (format 4)."""
    glyf, loca = b"", [0, 0]
    letters = sorted(shapes)
    for c in letters:
        points = [(round(x * 700), round(y * 1000)) for s in shapes[c] for x, y in s]
        ends, n = [], 0
        for s in shapes[c]:
            n += len(s)
            ends.append(n - 1)
        g = struct.pack(">hhhhh", len(ends), 0, 0, 700, 1000) + b"".join(struct.pack(">H", e) for e in ends) + b"\0\0" + b"\x01" * n
        for axis in (0, 1):
            last = 0
            for p in points:
                g += struct.pack(">h", p[axis] - last)
                last = p[axis]
        glyf += g + b"\0" * (-len(g) % 4)
        loca.append(len(glyf))
    segments = [(ord(c), ord(c), (i + 1 - ord(c)) & 0xFFFF) for i, c in enumerate(letters)] + [(0xFFFF, 0xFFFF, 1)]
    n = len(segments)
    words = [2 * n, 0, 0, 0] + [s[1] for s in segments] + [0] + [s[0] for s in segments] + [s[2] for s in segments] + [0] * n
    table = struct.pack(">HHH", 4, 6 + 2 * len(words), 0) + b"".join(struct.pack(">H", w) for w in words)
    tables = {b"cmap": struct.pack(">HHHHI", 0, 1, 3, 1, 12) + table, b"glyf": glyf,
              b"head": struct.pack(">IIIIHH", 0x10000, 0, 0, 0x5F0F3CF5, 0, 1000) + bytes(30) + struct.pack(">hh", 1, 0),
              b"loca": b"".join(struct.pack(">I", v) for v in loca), b"maxp": struct.pack(">IH", 0x10000, n) + bytes(26)}
    at, directory, body = 12 + 16 * len(tables), b"", b""
    for tag, data in sorted(tables.items()):
        directory += tag + struct.pack(">III", 0, at + len(body), len(data))
        body += data + b"\0" * (-len(data) % 4)
    return struct.pack(">IHHHH", 0x10000, len(tables), 0, 0, 0) + directory + body


def test_letters_are_drawn_again(env):
    pixels, fonts = two_fonts()
    texture = draw(pixels, fonts)
    for f in fonts:
        old, new, down = errors(texture, pixels, f)
        assert new < .5 * old and down < .05, (f.pixelHeight, old, new, down)
    assert texture[-SIDE * SCALE:] == bytes(SIDE * SCALE)


def test_the_typefaces_own_file(env):
    pixels, fonts = two_fonts()
    traced, whole = draw(pixels, fonts), typeface(SHAPES)
    texture = draw(pixels, fonts, whole)
    for f in fonts:
        old, new, down = errors(texture, pixels, f)
        assert new < errors(traced, pixels, f)[1] / 2 and new < .03 and down < .05, (f.pixelHeight, old, new, down)
    others = dict(zip("HLZVD", (SHAPES[c] for c in "ZVDHL")))
    assert draw(pixels, fonts, typeface(others)) == traced
    r = random.Random(121)
    for _ in range(60):
        damaged = bytearray(whole)
        if r.random() < .5:
            damaged = damaged[:r.randrange(len(whole))]
        else:
            for _ in range(r.randint(1, 12)):
                damaged[r.randrange(len(damaged))] = r.randrange(256)
        draw(pixels, fonts, bytes(damaged), len(damaged))  # returns


def segments(letter, w, h, size):
    """A seven-segment digit in a 20 x 23 cell, without the slants."""
    lit, out = LIT[ord(letter) - 48], bytearray()
    boxes = [(4.75, 0, 15.25, 4), (4.75, 9.5, 15.25, 13.5), (4.75, 19, 15.25, 23), (0, 0, 4, 11.5), (0, 11.5, 4, 23), (16, 0, 20, 11.5),
             (16, 11.5, 20, 23)]
    boxes = [b for i, b in enumerate(boxes) if lit >> i & 1]
    if lit & 1:
        boxes += [(0, 0, 4, 4), (16, 0, 20, 4)]
    if lit & 4:
        boxes += [(0, 19, 4, 23), (16, 19, 20, 23)]
    for y in range(h * size):
        for x in range(w * size):
            n = 0
            for j in range(4):
                for i in range(4):
                    u, v = (x + (i + .5) / 4) * 20 / (w * size), (y + (j + .5) / 4) * 23 / (h * size)
                    n += any(a <= u < c and b <= v < d for a, b, c, d in boxes)
            out.append(round(n * 255 / 16))
    return bytes(out)


def test_seven_segment_digits(env):
    pixels = bytearray(SIDE * SIDE)
    # the one is only its right column; its glyph is as wide as the others here
    f = font(pixels, "0123456", 1, 2, 16, 18, 30, segments)
    g = font(pixels, "789", 1, 24, 16, 18, 30, segments)
    glyphs = (Glyph * 10)(*[f.glyphs[i] for i in range(7)], *[g.glyphs[i] for i in range(3)])
    f = Font(b"fonts/x", 30, 10, None, None, glyphs)
    texture = draw(pixels, [f])
    eight = cut(texture, glyphs[8], SCALE)
    # the gaps between the bars and the uprights are open, and the arrowheads are there
    wide = 16 * SCALE
    row = eight[2 * SCALE * wide:(2 * SCALE + 1) * wide]
    assert min(row[10:22]) < 200 and row[6] == 255 and row[32] == 255, list(row)
    letters = bytearray(SIDE * SIDE)
    odd = font(letters, "HLZVD", 2, 2, 20, 28, 40)
    for i in range(5):
        odd.glyphs[i].letter = ord("0") + i  # digits of another shape, and not all ten
    texture = draw(letters, [odd])
    for i, c in enumerate("HLZVD"):
        assert rms(cut(texture, odd.glyphs[i], SCALE), picture(c, 20, 28, SCALE)) < .1


def test_blocks(env):
    lib, r = library(), random.Random(3)
    for k in range(400):
        edge = r.uniform(-2, 6)
        alpha = bytes(max(0, min(255, int(255 * (x - edge + y * r.choice([0, .3]))))) for y in range(4) for x in range(4))
        if k % 4 == 0:
            alpha = bytes([r.randrange(256)] * 16)
        a, b = [bytes(r.randrange(256) for _ in range(3)) for _ in range(2)]
        colours = b"".join(r.choice([a, b]) for _ in range(16)) if k % 2 else None
        block, out = C.create_string_buffer(16), C.create_string_buffer(64)
        lib.Encode(alpha, colours, block)
        lib.Decode(block.raw, 4, 4, out)
        span = max(alpha) - min(alpha)
        for i in range(16):
            assert abs(out.raw[4 * i + 3] - alpha[i]) <= span / 14 + 1, (alpha, out.raw)
            for c in range(3):
                assert abs(out.raw[4 * i + c] - (colours[3 * i + c] if colours else 255)) <= (8 if colours else 0), (colours, out.raw)


def test_the_original_finds_the_same_font(env):
    from unicorn import x86_const as x
    register, find = "?R_RegisterFont@@YAPEAUFont_s@@PEBDH@Z", "?DB_FindXAssetHeader@@YA?ATXAssetHeader@@W4XAssetType@@PEBDH@Z"
    seen = []

    def found(mu):
        seen.append((mu.reg_read(x.UC_X86_REG_ECX), mu.reg_read(x.UC_X86_REG_R8D)))
        return 0
    hooks = {a: found for a in (env.dll.exports.get(find), env.table.get(find)) if a}
    for track in (0, 1, 3, 10):
        got = [env.machine.call(at, [b"fonts/bigFont\0", track], "int64", None, hooks)[0] for at in (env.table[register], env.va(register))]
        assert got[0] == got[1] == 0 and seen[-1] == seen[-2], (track, got, seen[-2:])
