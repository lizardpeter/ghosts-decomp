#!/usr/bin/env python3
"""The digits of the HUD's four digital fonts (ammunition, score, time) as font files: assets/fonts/hud-digits-<size>.ttf.

    python3 tools/art/hud_digits.py          # write them (needs fontTools)

No file of their typeface is known (docs/fonts.md). These are measured, not drawn: the ten digits of a size are put together from the
same pieces on one grid, and SIZES holds the numbers that bring that grid closest to the game's texels, in texels from the digit's
corner. Each size has its own, since the game's four are fitted to their own texels. Left and right mirror each other.
"""
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
UNIT = 100  # font units to a texel

# width, height, uprights' width, bars' height, the middle bar's top;
# gaps: bar to upright, upper corner to upright, lower corner to upright; radii of the upper and the lower corners;
# the cuts above and below the arrowhead: each one's y at the outer and at the inner side, then their heights
SIZES = {
    40: (20, 22, 4, 4, 9, 0.80, 0.00, 0.00, 2.25, 1.95, 10.90, 8.85, 11.25, 13.30, 0.35, 0.25),
    30: (14, 18, 3, 3, 8, 0.23, 1.15, 0.50, 1.70, 2.55, 9.11, 7.43, 9.41, 10.81, 0.10, 0.40),
    25: (13, 15, 3, 3, 6, 0.37, 0.00, 0.00, 1.70, 2.35, 7.34, 6.02, 7.59, 8.94, 0.15, 0.30),
    20: (9, 12, 2, 2, 5, 0.07, 0.55, 0.50, 1.15, 0.95, 5.94, 4.91, 6.16, 7.11, 0.20, 0.15),
}

# T, M, B: the bars. On the left (L) and on the right (R): 1 the upper corner, 2 the upper upright, 3 the arrowhead,
# 4 the lower upright, 5 the lower corner
DIGITS = {
    "0": ("TB", "12345", "12345"), "1": ("", "", "12345"), "2": ("TMB", "1345", "1235"), "3": ("TMB", "15", "12345"),
    "4": ("M", "123", "12345"), "5": ("TMB", "1235", "1345"), "6": ("TMB", "12345", "1345"), "7": ("T", "1", "12345"),
    "8": ("TMB", "12345", "12345"), "9": ("TMB", "1235", "12345")}


def corner(r, turn):
    """Points on a quarter circle of radius r in the box's corner, from its side to its top."""
    steps = 8
    points = [(r - r * math.cos(i * math.pi / 2 / steps), r - r * math.sin(i * math.pi / 2 / steps)) for i in range(steps + 1)]
    return points[::-1] if turn else points


def pieces(size, digit):
    """The digit's outlines, y down, clockwise."""
    (w, h, side, bar, middle, gap, gap_above, gap_below, round_above, round_below,
     upper_out, upper_in, lower_out, lower_in, upper_cut, lower_cut) = SIZES[size]
    bars, left, right = DIGITS[digit]
    out = [[(side + gap, y), (w - side - gap, y), (w - side - gap, y + bar), (side + gap, y + bar)]
           for name, y in (("T", 0), ("M", middle), ("B", h - bar)) if name in bars]
    for parts, mirrored in ((left, False), (right, True)):
        top = corner(round_above, False) + [(side, 0)]
        under_top = [(side, upper_in - upper_cut / 2), (0, upper_out - upper_cut / 2)]
        over_bottom = [(0, lower_out + lower_cut / 2), (side, lower_in + lower_cut / 2)]
        bottom = [(side, h)] + [(x, h - y) for x, y in corner(round_below, True)]
        shapes = []
        if "1" in parts and "2" in parts and not gap_above:
            shapes.append(top + under_top)
        else:
            shapes += [top + [(side, bar), (0, bar)]] if "1" in parts else []
            shapes += [[(0, bar + gap_above), (side, bar + gap_above)] + under_top] if "2" in parts else []
        if "3" in parts:
            shapes.append([(0, upper_out + upper_cut / 2), (side, upper_in + upper_cut / 2), (side, lower_in - lower_cut / 2),
                           (0, lower_out - lower_cut / 2)])
        if "4" in parts and "5" in parts and not gap_below:
            shapes.append(over_bottom + bottom)
        else:
            shapes += [over_bottom + [(side, h - bar - gap_below), (0, h - bar - gap_below)]] if "4" in parts else []
            shapes += [[(0, h - bar), (side, h - bar)] + bottom] if "5" in parts else []
        out += [[(w - x, y) for x, y in s][::-1] if mirrored else s for s in shapes]
    return out


def write(size, path):
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    w, h = SIZES[size][:2]
    names = {c: f"digit{c}" for c in DIGITS}
    glyphs = {".notdef": TTGlyphPen(None).glyph()}
    for c, name in names.items():
        pen = TTGlyphPen(None)
        for shape in pieces(size, c):
            points = []
            for x, y in shape:
                at = (round(x * UNIT), round((h - y) * UNIT))
                if not points or at != points[-1]:
                    points.append(at)
            pen.moveTo(points[0])
            for at in points[1:]:
                pen.lineTo(at)
            pen.closePath()
        glyphs[name] = pen.glyph()
    font = FontBuilder(h * UNIT, isTTF=True)
    font.setupGlyphOrder(list(glyphs))
    font.setupCharacterMap({ord(c): name for c, name in names.items()})
    font.setupGlyf(glyphs)
    font.setupHorizontalMetrics({name: ((w + 2) * UNIT, 0) for name in glyphs})
    font.setupHorizontalHeader(ascent=h * UNIT, descent=0)
    font.setupNameTable({"familyName": f"HUD digits {size}", "styleName": "Regular"})
    font.setupOS2()
    font.setupPost()
    font.font["head"].created = font.font["head"].modified = 0  # the same file every time
    font.font.recalcTimestamp = False
    font.save(path)


if __name__ == "__main__":
    for size in SIZES:
        write(size, ROOT / f"assets/fonts/hud-digits-{size}.ttf")
