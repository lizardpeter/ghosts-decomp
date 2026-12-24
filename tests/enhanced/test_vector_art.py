"""P0122 (B0183): the menus' and the HUD's plain pictures drawn from shapes (art/hud, tools/art/pack.py, enhanced/gfx_d3d/vector_art.cpp).

- the packed file is up to date, and every picture draws, with something in it;
- known shapes come out right: a rectangle's coverage, a circle's area, a gradient, a glow, a mask;
- at a larger size a picture is the same one: averaged down it is what is drawn small;
- what the packer doesn't understand it refuses.
How close they are to the game's pictures was measured where the game's files are; those aren't here (docs/hud-art.md)."""
import ctypes as C
import math
import struct
import subprocess
import sys
import tempfile
from functools import lru_cache
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/art"))
import pack  # noqa: E402

HEAD = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">'


@lru_cache(None)
def library():
    out = tempfile.mkdtemp() + "/probe.so"
    subprocess.run(["clang++", "-O2", "-std=c++20", "-shared", "-fPIC", f"-I{ROOT}/enhanced/include", f"{ROOT}/tests/enhanced/art_probe.cpp",
                    f"{ROOT}/enhanced/gfx_d3d/vector_art.cpp", f"{ROOT}/enhanced/gfx_d3d/coverage.cpp", "-o", out], check=True)
    return C.CDLL(out)


def draw(svg, scale):
    p = pack.Pack()
    p.picture("x", svg)
    (_, w, h, first, count), = p.pictures
    shapes = b"".join(struct.pack("<iiiiiif", a, n, paint, *masks, blur) for a, n, paint, masks, blur in p.shapes)
    paints, stops = b"", []
    for kind, own, m in p.paints:
        paints += struct.pack("<iii6f", kind, len(stops), len(own), *m)
        stops += own
    stops = b"".join(struct.pack("<5f", *s) for s in stops)
    lines = b"".join(struct.pack("<4f", *line) for line in p.lines)
    lib = library()
    lib.Set(shapes, len(shapes), paints, len(paints), stops, len(stops), lines, len(lines))
    out = C.create_string_buffer(4 * w * h * scale * scale)
    assert lib.Draw(w, h, first, count, scale, out)
    return w * scale, h * scale, out.raw


def test_packed_file_is_up_to_date(env):
    assert pack.OUTPUT.read_text(encoding="utf-8") == pack.pack(sorted(pack.SOURCES.glob("*.svg"))), "run tools/art/pack.py"


def test_every_picture_draws(env):
    files = sorted(pack.SOURCES.glob("*.svg"))
    assert len(files) > 50
    for file in files:
        w, h, small = draw(file.read_text(encoding="utf-8"), 1)
        big = draw(file.read_text(encoding="utf-8"), 4)[2]
        assert any(small[3::4]), file.name
        worst = 0
        for y in range(h):
            for x in range(w):
                alpha = [big[4 * ((4 * y + j) * 4 * w + 4 * x + i) + 3] for j in range(4) for i in range(4)]
                worst = max(worst, abs(sum(alpha) / 16 - small[4 * (y * w + x) + 3]))
        assert worst < 90, (file.name, worst)  # overlapping edges in one texel are the only difference


def test_known_shapes(env):
    w, _, p = draw(HEAD + '<rect x="2.5" y="4" width="4" height="3" fill="#ff8000" fill-opacity="0.5"/></svg>', 1)
    at = lambda x, y: tuple(p[4 * (y * w + x):4 * (y * w + x) + 4])
    assert at(3, 5) == (255, 128, 0, 128) and at(2, 5)[3] == 64 and at(6, 5)[3] == 64 and at(8, 5)[3] == 0 and at(3, 3)[3] == 0
    w, _, p = draw(HEAD + '<circle cx="8" cy="8" r="5" fill="white"/></svg>', 4)
    assert abs(sum(p[3::4]) / 255 / 16 - math.pi * 25) < .3
    gradient = ('<defs><linearGradient id="g" gradientUnits="userSpaceOnUse" x1="0" y1="0" x2="16" y2="0"><stop offset="0" stop-color="#000000"/>'
                '<stop offset="1" stop-color="#ffffff"/></linearGradient><mask id="m" maskUnits="userSpaceOnUse" x="0" y="0" width="16" height="16">'
                '<rect width="16" height="16" fill="white" fill-opacity="0.25"/></mask>'
                '<filter id="b"><feGaussianBlur stdDeviation="1.5"/></filter></defs>')
    w, _, p = draw(HEAD + gradient + '<g mask="url(#m)"><rect width="16" height="16" fill="url(#g)"/></g></svg>', 1)
    assert all(abs(p[4 * x] - (x + .5) * 255 / 16) <= 1 and p[4 * x + 3] == 64 for x in range(16))
    w, _, p = draw(HEAD + gradient + '<rect x="6" y="-20" width="4" height="60" fill="white" filter="url(#b)"/></svg>', 4)
    for x in range(64):
        bell = [.5 * math.erf(((x + .5) / 4 - edge) / 1.5 / math.sqrt(2)) for edge in (6, 10)]
        assert abs(p[4 * (32 * w + x) + 3] / 255 - (bell[0] - bell[1])) < .03


def test_unknown_svg_is_refused(env):
    for text in ('<ellipse cx="1" cy="1" rx="1" ry="2"/>', '<rect width="4" height="4" fill="red"/>', '<path d="M0 0A1 1 0 0 0 2 2Z"/>',
                 '<rect width="4" height="4" style="fill:red"/>', '<g opacity="0.5"><rect width="4" height="4"/></g>', '<text>A</text>'):
        try:
            draw(HEAD + text + "</svg>", 1)
        except (ValueError, KeyError):
            continue
        raise AssertionError(text)
