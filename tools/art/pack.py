#!/usr/bin/env python3
"""Packs art/hud/*.svg into enhanced/gfx_d3d/hud_art_data.cpp, the shapes the enhanced build draws HUD pictures from
(P0122). Run it after changing a picture; tests/enhanced/test_vector_art.py fails if the packed file is out of date.

A file's name is the game's image, and its viewBox that image's size. What is understood of SVG:
- path (M L H V C Q Z), rect, circle, polygon, polyline; g, with everything below inherited or nested; transform
- fill and stroke: a colour or a gradient; fill-opacity, stroke-opacity, opacity (of a shape, not of a group);
  stroke-width, with mitred corners and butt ends
- linearGradient and radialGradient, gradientUnits="userSpaceOnUse", with gradientTransform
- text in one of the game's typefaces, whose letters are taken from its file in assets/fonts as they are: font-family and
  font-weight as in FONTS, font-size, x, y and letter-spacing; the letters stand their own widths apart
- mask="url(#...)": a mask of one white rect over the whole picture, whose opacity or gradient is the mask; up to three
- filter="url(#...)": a feGaussianBlur
Anything else is an error, so a picture never looks different in the game than in an editor.
"""
import argparse
import math
import re
import struct
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCES, OUTPUT = ROOT / "art/hud", ROOT / "enhanced/gfx_d3d/hud_art_data.cpp"
SVG = "{http://www.w3.org/2000/svg}"
FLAT = 0.01  # how far a curve's lines may be from it, in the picture's units
SAME = (1, 0, 0, 1, 0, 0)
INHERITED = {"fill": "black", "stroke": "none", "stroke-width": "1", "fill-opacity": "1", "stroke-opacity": "1", "filter": None}
KNOWN = {"id", "d", "font-family", "font-weight", "font-size", "letter-spacing", "x", "y", "width", "height", "points", "cx", "cy", "r", "transform", "opacity", "mask", *INHERITED}


FONTS = {("Eurostile", "normal"): "eurostile-regular.ttf", ("Eurostile", "bold"): "eurostile-bold.ttf",
         ("Eurostile Extended", "normal"): "eurostile-extended.ttf"}


class ArtError(ValueError):
    pass


class Typeface:
    """The outlines and widths of a TrueType file's letters (a cmap of format 4, simple glyphs)."""
    files = {}

    def __init__(self, path):
        d = self.data = path.read_bytes()
        count, = struct.unpack_from(">H", d, 4)
        self.tables = {d[i:i + 4]: struct.unpack_from(">I", d, i + 8)[0] for i in range(12, 12 + 16 * count, 16)}
        self.em, = struct.unpack_from(">H", d, self.tables[b"head"] + 18)
        self.long, = struct.unpack_from(">h", d, self.tables[b"head"] + 50)
        self.widths, = struct.unpack_from(">H", d, self.tables[b"hhea"] + 34)

    @classmethod
    def named(cls, family, weight):
        if (family, weight) not in FONTS:
            raise ArtError(f"font {family} {weight}")
        path = ROOT / "assets/fonts" / FONTS[family, weight]
        if path not in cls.files:
            cls.files[path] = cls(path)
        return cls.files[path]

    def glyph(self, letter):
        d, cmap = self.data, self.tables[b"cmap"]
        for i in range(struct.unpack_from(">H", d, cmap + 2)[0]):
            platform, encoding, at = struct.unpack_from(">HHI", d, cmap + 4 + 8 * i)
            at += cmap
            if (platform, encoding) != (3, 1) or struct.unpack_from(">H", d, at)[0] != 4:
                continue
            n = struct.unpack_from(">H", d, at + 6)[0] // 2
            ends, starts, deltas = (struct.unpack_from(f">{n}H", d, at + 14 + k) for k in (0, 2 * n + 2, 4 * n + 2))
            for k in range(n):
                if starts[k] <= letter <= ends[k]:
                    where = at + 16 + 6 * n + 2 * k
                    offset, = struct.unpack_from(">H", d, where)
                    if not offset:
                        return (letter + deltas[k]) & 0xFFFF
                    glyph, = struct.unpack_from(">H", d, where + offset + 2 * (letter - starts[k]))
                    return (glyph + deltas[k]) & 0xFFFF if glyph else 0
        return 0

    def letter(self, letter):
        """(its loops, y up; how far the next letter is), for an em of 1"""
        d, glyph = self.data, self.glyph(ord(letter))
        if not glyph:
            raise ArtError(f"no letter {letter!r}")
        width = struct.unpack_from(">H", d, self.tables[b"hmtx"] + 4 * min(glyph, self.widths - 1))[0] / self.em
        loca = self.tables[b"loca"]
        if self.long:
            first, last = struct.unpack_from(">II", d, loca + 4 * glyph)
        else:
            first, last = (2 * v for v in struct.unpack_from(">HH", d, loca + 2 * glyph))
        if first == last:
            return [], width
        at = self.tables[b"glyf"] + first
        count, = struct.unpack_from(">h", d, at)
        if count < 0:
            raise ArtError(f"letter {letter!r} is made of parts")
        ends = struct.unpack_from(f">{count}H", d, at + 10)
        at += 10 + 2 * count
        at += 2 + struct.unpack_from(">H", d, at)[0]
        flags = []
        while len(flags) <= ends[-1]:
            again = d[at] & 8
            flags += [d[at]] * (1 + d[at + 1] if again else 1)
            at += 2 if again else 1
        axes = []
        for short, same in ((2, 16), (4, 32)):
            v, axis = 0, []
            for flag in flags[:ends[-1] + 1]:
                if flag & short:
                    v += d[at] if flag & same else -d[at]
                    at += 1
                elif not flag & same:
                    v += struct.unpack_from(">h", d, at)[0]
                    at += 2
                axis.append(v / self.em)
            axes.append(axis)
        loops, start = [], 0
        for end in ends:
            points = [(axes[0][i], axes[1][i], flags[i] & 1) for i in range(start, end + 1)]
            start = end + 1
            whole = []  # with the points between two that are off the curve
            for a, b in zip(points, points[1:] + points[:1]):
                whole.append(a)
                if not a[2] and not b[2]:
                    whole.append(((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, 1))
            on = next(i for i, p in enumerate(whole) if p[2])
            whole = whole[on:] + whole[:on + 1]
            loop = []
            for i, p in enumerate(whole):
                if not p[2]:
                    loop += curve([whole[i - 1][:2], p[:2], whole[i + 1][:2]], FLAT / 16)
                elif not i or whole[i - 1][2]:
                    loop.append(p[:2])
            loops.append(loop)
        return loops, width


def times(m, n):
    """The transform n, then m."""
    a, b, c, d, e, f = m
    g, h, i, j, k, l = n
    return (a * g + c * h, b * g + d * h, a * i + c * j, b * i + d * j, a * k + c * l + e, b * k + d * l + f)


def inverse(m):
    a, b, c, d, e, f = m
    det = a * d - b * c
    return (d / det, -b / det, -c / det, a / det, (c * f - d * e) / det, (b * e - a * f) / det)


def moved(m, p):
    return m[0] * p[0] + m[2] * p[1] + m[4], m[1] * p[0] + m[3] * p[1] + m[5]


def numbers(text):
    return [float(v) for v in re.findall(r"[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?", text)]


def transform(text):
    m = SAME
    for name, args in re.findall(r"(\w+)\s*\(([^)]*)\)", text or ""):
        v = numbers(args)
        if name == "matrix":
            n = tuple(v)
        elif name == "translate":
            n = (1, 0, 0, 1, v[0], v[1] if len(v) > 1 else 0)
        elif name == "scale":
            n = (v[0], 0, 0, v[-1], 0, 0)
        elif name == "skewX":
            n = (1, 0, math.tan(math.radians(v[0])), 1, 0, 0)
        elif name == "rotate" and len(v) == 1:
            s, c = math.sin(math.radians(v[0])), math.cos(math.radians(v[0]))
            n = (c, s, -s, c, 0, 0)
        else:
            raise ArtError(f"transform {name}")
        m = times(m, n)
    return m


def curve(points, flat=FLAT):
    """A Bezier curve's points after its first."""
    bend = max(math.hypot(a[0] - 2 * b[0] + c[0], a[1] - 2 * b[1] + c[1]) for a, b, c in zip(points, points[1:], points[2:]))
    order = len(points) - 1
    n = max(1, math.ceil(math.sqrt(order * (order - 1) / 8 * bend / flat)))
    out = []
    for i in range(1, n + 1):
        t, p = i / n, points
        while len(p) > 1:
            p = [(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t) for a, b in zip(p, p[1:])]
        out.append(p[0])
    return out


def path(text):
    """[(points, closed)]"""
    tokens = re.findall(r"[A-Za-z]|[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?", text)
    out, at, i, command = [], (0, 0), 0, None
    while i < len(tokens):
        if tokens[i].isalpha():
            command = tokens[i]
            i += 1
        kind, relative = command.upper(), command.islower()
        if kind == "Z":
            out[-1] = (out[-1][0], True)
            at = out[-1][0][0]
            command = None
            continue
        need = {"M": 2, "L": 2, "H": 1, "V": 1, "Q": 4, "C": 6}.get(kind)
        if need is None:
            raise ArtError(f"path command {command}")
        v = [float(t) for t in tokens[i:i + need]]
        i += need
        base = at if relative else (0, 0)
        if kind == "H":
            points = [(base[0] + v[0], at[1])]
        elif kind == "V":
            points = [(at[0], base[1] + v[0])]
        else:
            points = [(base[0] + v[k], base[1] + v[k + 1]) for k in range(0, need, 2)]
        if kind == "M":
            out.append(([points[0]], False))
            command = "l" if relative else "L"
        else:
            if out[-1][1]:
                out.append(([at], False))
            out[-1][0].extend(curve([at, *points]) if kind in "QC" else points)
        at = points[-1]
    return out


def outlines(node):
    tag = node.tag.removeprefix(SVG)
    if tag == "path":
        return path(node.get("d"))
    if tag == "rect":
        x, y, w, h = (float(node.get(k, 0)) for k in ("x", "y", "width", "height"))
        return [([(x, y), (x + w, y), (x + w, y + h), (x, y + h)], True)]
    if tag == "text":
        face = Typeface.named(node.get("font-family"), node.get("font-weight", "normal"))
        x, y, size, space = (float(node.get(k, 0)) for k in ("x", "y", "font-size", "letter-spacing"))
        out = []
        for letter in node.text:
            loops, width = face.letter(letter)
            out += [([(x + a * size, y - b * size) for a, b in loop], True) for loop in loops]
            x += width * size + space
        return out
    if tag == "circle":
        x, y, r = (float(node.get(k, 0)) for k in ("cx", "cy", "r"))
        k = r * 0.5522847498
        return path(f"M{x + r} {y}C{x + r} {y + k} {x + k} {y + r} {x} {y + r}C{x - k} {y + r} {x - r} {y + k} {x - r} {y}"
                    f"C{x - r} {y - k} {x - k} {y - r} {x} {y - r}C{x + k} {y - r} {x + r} {y - k} {x + r} {y}Z")
    if tag in ("polygon", "polyline"):
        v = numbers(node.get("points"))
        return [(list(zip(v[::2], v[1::2])), tag == "polygon")]
    raise ArtError(f"<{tag}>")


def stroked(points, closed, width):
    """The loops around a line `width` wide, corners mitred."""
    points = [p for i, p in enumerate(points) if not i or math.dist(p, points[i - 1]) > 1e-9]
    if closed and math.dist(points[0], points[-1]) < 1e-9:
        points.pop()
    n, half = len(points), width / 2
    if n < 2:
        return []

    def normal(a, b):
        size = math.dist(a, b)
        return (a[1] - b[1]) / size, (b[0] - a[0]) / size
    sides = ([], [])
    for i, p in enumerate(points):
        before = normal(points[i - 1], p) if i or closed else None
        after = normal(p, points[(i + 1) % n]) if i + 1 < n or closed else None
        a, b = before or after, after or before
        mid = (a[0] + b[0], a[1] + b[1])
        reach = 2 / (mid[0] ** 2 + mid[1] ** 2)
        if reach > 4:
            raise ArtError("a corner too sharp for a mitre")
        for side, sign in zip(sides, (half, -half)):
            side.append((p[0] + mid[0] * reach * sign, p[1] + mid[1] * reach * sign))
    return [sides[0], sides[1][::-1]] if closed else [sides[0] + sides[1][::-1]]


def colour(text):
    names = {"white": "#ffffff", "black": "#000000"}
    v = names.get(text, text)
    if not re.fullmatch(r"#[0-9a-fA-F]{6}", v):
        raise ArtError(f"colour {text}")
    return tuple(int(v[i:i + 2], 16) / 255 for i in (1, 3, 5))


class Pack:
    def __init__(self):
        self.pictures, self.shapes, self.paints, self.lines = [], [], [], []

    def paint(self, text, opacity, m):
        """The index of a colour or gradient, seen through the transform m."""
        if not text.startswith("url("):
            row = (0, (((0, *colour(text), opacity)),), (0, 0, 0, 0, 0, 0))
        else:
            node = self.ids[text[5:-1]]
            tag = node.tag.removeprefix(SVG)
            if node.get("gradientUnits") != "userSpaceOnUse" or tag not in ("linearGradient", "radialGradient"):
                raise ArtError(f"paint {text}")
            stops = tuple((float(s.get("offset")), *colour(s.get("stop-color", "white")), float(s.get("stop-opacity", 1)) * opacity)
                          for s in node)
            v = {k: float(node.get(k, 0)) for k in ("x1", "y1", "x2", "y2", "cx", "cy", "r")}
            if tag == "linearGradient":
                dx, dy = v["x2"] - v["x1"], v["y2"] - v["y1"]
                own = (dx, dy, -dy, dx, v["x1"], v["y1"])
            else:
                own = (v["r"], 0, 0, v["r"], v["cx"], v["cy"])
            row = (int(tag == "radialGradient"), stops, inverse(times(m, times(transform(node.get("gradientTransform")), own))))
        if row not in self.paints:
            self.paints.append(row)
        return self.paints.index(row)

    def mask(self, text, m):
        node = self.ids[text[5:-1]]
        if node.get("maskUnits") != "userSpaceOnUse" or len(node) != 1 or node[0].tag != SVG + "rect":
            raise ArtError(f"mask {text}")
        rect = node[0]
        (points, _), = outlines(rect)
        (x0, y0), (x1, y1) = moved(m, points[0]), moved(m, points[2])
        if min(x0, x1) > 0 or min(y0, y1) > 0 or max(x0, x1) < self.size[0] or max(y0, y1) < self.size[1]:
            raise ArtError(f"mask {text} doesn't cover the picture")
        index = self.paint(rect.get("fill", "white"), float(rect.get("fill-opacity", 1)), m)
        if any(stop[1:4] != (1, 1, 1) for stop in self.paints[index][1]):
            raise ArtError(f"mask {text} isn't white")
        return index

    def add(self, node, m, style, masks):
        if node.tag in (SVG + "defs", SVG + "title", SVG + "desc"):
            return
        unknown = set(node.attrib) - KNOWN
        if unknown:
            raise ArtError(f"attribute {', '.join(sorted(unknown))}")
        m = times(m, transform(node.get("transform")))
        style = {k: node.get(k, v) for k, v in style.items()}
        if node.get("mask"):
            masks = [*masks, self.mask(node.get("mask"), m)]
        if len(masks) > 3:
            raise ArtError("more than three masks")
        if node.tag == SVG + "g":
            if node.get("opacity"):
                raise ArtError("a group's opacity")
            for child in node:
                self.add(child, m, style, masks)
            return
        whole, blur = float(node.get("opacity", 1)), 0.0
        if style["filter"]:
            inner, = self.ids[style["filter"][5:-1]]
            if inner.tag != SVG + "feGaussianBlur":
                raise ArtError("filter")
            blur = float(inner.get("stdDeviation")) * math.sqrt(abs(m[0] * m[3] - m[1] * m[2]))
        loops = outlines(node)
        for kind in ("fill", "stroke"):
            if style[kind] == "none":
                continue
            drawn = [p for p, _ in loops] if kind == "fill" else [
                l for p, closed in loops for l in stroked(p, closed, float(style["stroke-width"]))]
            self.shapes.append((*self.outline(drawn, m), self.paint(style[kind], float(style[kind + "-opacity"]) * whole, m),
                                (*masks, -1, -1, -1)[:3], blur))

    def outline(self, loops, m):
        first = len(self.lines)
        for loop in loops:
            loop = [moved(m, p) for p in loop]
            for a, b in zip(loop, loop[1:] + loop[:1]):
                if a[1] != b[1]:  # a level line has no part in the coverage
                    self.lines.append((*a, *b))
        return first, len(self.lines) - first

    def picture(self, name, text):
        root = ET.fromstring(text)
        x, y, w, h = numbers(root.get("viewBox"))
        if (x, y) != (0, 0) or w != int(w) or h != int(h):
            raise ArtError("viewBox")
        self.size = w, h
        self.ids = {n.get("id"): n for n in root.iter() if n.get("id")}
        first = len(self.shapes)
        root.tag = SVG + "g"
        for key in ("viewBox", "width", "height"):
            root.attrib.pop(key, None)
        self.add(root, SAME, dict(INHERITED), [])
        self.pictures.append((name, int(w), int(h), first, len(self.shapes) - first))

    def source(self):
        n = lambda v: f"{v:.6g}" + ("" if re.search(r"[.e]", f"{v:.6g}") else ".0") + "f"
        out = ["// Generated by tools/art/pack.py from art/hud/*.svg. Change those and run it again.",
               '#include "enhanced/vector_art.h"', "", "// clang-format off", "extern const ArtPicture g_artPictures[] = {"]
        out += [f'\t{{"{name}", {w}, {h}, {first}, {count}}},' for name, w, h, first, count in self.pictures]
        out += ["};", f"extern const int g_artPictureCount = {len(self.pictures)};", "", "extern const ArtShape g_artShapes[] = {"]
        out += [f"\t{{{first}, {count}, {paint}, {{{', '.join(map(str, masks))}}}, {n(blur)}}},"
                for first, count, paint, masks, blur in self.shapes]
        out += ["};", "", "extern const ArtPaint g_artPaints[] = {"]
        stops = []
        for kind, own, m in self.paints:
            out.append(f"\t{{{kind}, {len(stops)}, {len(own)}, {', '.join(map(n, m))}}},")
            stops += own
        out += ["};", "", "extern const ArtStop g_artStops[] = {"] + ["\t{" + ", ".join(map(n, s)) + "}," for s in stops]
        out += ["};", "", "extern const float g_artLines[] = {"]
        out += ["\t" + " ".join(n(v) + "," for line in self.lines[i:i + 3] for v in line) for i in range(0, len(self.lines), 3)]
        return "\n".join(out + ["};", ""])


def pack(files):
    p = Pack()
    for file in files:
        try:
            p.picture(file.stem, file.read_text(encoding="utf-8"))
        except (ArtError, ET.ParseError, KeyError, ValueError) as e:
            raise ArtError(f"{file}: {e!r}") from e
    return p.source()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="only say whether the packed file is up to date")
    args = parser.parse_args()
    source = pack(sorted(SOURCES.glob("*.svg")))
    if args.check:
        if not OUTPUT.exists() or OUTPUT.read_text(encoding="utf-8") != source:
            sys.exit(f"{OUTPUT.relative_to(ROOT)} is out of date: run tools/art/pack.py")
        return
    OUTPUT.write_text(source, encoding="utf-8", newline="\n")
    print(f"{OUTPUT.relative_to(ROOT)}: {len(source)} bytes")


if __name__ == "__main__":
    main()
