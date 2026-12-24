"""Differential cases for gfx_d3d/r_font.cpp and stringed/stringed_hooks.cpp against the Store build: random UTF-8 text with
every escape and with broken bytes, on a random font whose letters above 0x7F are sorted as in the game's."""
import random
import struct

from logfakes import begin, log
from syms import va

STORE = "iw6mp64_MSStore_ship"
FONT = 0x500000  # the first thing allocated in scratch memory
PIECES = ["^1", "^7", "^;", "^<", "^^", "^", " ", "  ", "a", "W", "word", ".", "\t", "\r", "\n", "\x1e", "\x1f", "é", "€", "あ",
          "\U0001F600", " ", "\u2003", "\x7f", "ÿ"]
RAW = [b"\xc3", b"\x80", b"\xff", b"\xe2\x82", b"\xf0\x9f", b"\xed\xa0\x80", b"\xc0\x80", b"\xf4\x90\x80\x80", b"\xf7\xbf\xbf\xbf"]


def text(r, most=14):
    out = b""
    for _ in range(r.randint(0, most)):
        roll = r.random()
        if roll < 0.08:
            out += r.choice(RAW)
        elif roll < 0.16:  # a picture: width, height, name length, name
            name = r.choice([b"icon", b"k", b""])
            out += b"^" + bytes([r.choice([1, 2]), r.choice([16, 32, 48, 80, 127, 1]), r.choice([16, 48]), len(name)]) + name
        else:
            out += r.choice(PIECES).encode()
    return out


def font(r, w):
    letters = list(range(0x20, 0x80)) + sorted(r.sample([0xE9, 0xFF, 0x20AC, 0x3042, 0xF600, 0xA0, 0x2003, 0x100], r.randint(0, 8)))
    if r.random() < 0.1:
        letters = letters[:0x60]
    glyphs = b"".join(struct.pack("<HbbBBB x4f", c, r.randint(-3, 3), r.randint(-20, 0), r.randint(0, 40), 5, 9, 0, 0, 1, 1)
                      for c in letters)
    at = w.alloc(bytes(0x28))
    assert at == FONT
    w.m.mu.mem_write(at, struct.pack("<QiiQQQ", 0, r.choice([9, 16, 24, 36, 48, 1]), len(letters), 0, 0, w.alloc(glyphs)))


def case(name, seed, n, args, ret):
    r = random.Random(seed)

    def one():
        s = r.getrandbits(32)

        def setup(w):
            begin(w.m)
            font(random.Random(s), w)
        return {"args": args(r), "setup": setup}
    return {"symbol": name, "build": STORE, "ret": ret, "fakes": FAKES, "inputs": [one() for _ in range(n)]}


FAKES = {"?DB_FindXAssetHeader@@YA?ATXAssetHeader@@W4XAssetType@@PEBDH@Z": log("DB_FindXAssetHeader", "isi", 0x7777)}


def cstr(b):
    return b + b"\0" * 8


def scale(r):
    return ("f", r.choice([1.0, 0.5, 0.25, 0.375, 2.0, 1.3333, 0.0]))


LETTERS = [0, 9, 10, 13, 0x1F, 0x20, 0x21, 0x2E, 0x41, 0x7F, 0x80, 0xA0, 0xE9, 0xFF, 0x100, 0x1FFF, 0x2000, 0x2003, 0x200B, 0x200C,
           0x20AC, 0x3042, 0xF600, 0x1F600, 0xFFFFFFFF, 0x40, 0x10041]
CASES = [
    case("?R_GetCharacterGlyph@@YAPEBUGlyph@@PEAUFont_s@@I@Z", 35, 200, lambda r: [FONT, r.choice(LETTERS)], "int64"),
    case("?R_IsSpace@@YA_NI@Z", 84, 60, lambda r: [r.choice(LETTERS)], "char"),
    case("?GetGlyphFromUTF8@@YAHPEBEPEAH@Z", 102, 300, lambda r: [cstr(text(r, 2)), bytes(4)], "int"),
    case("?R_FontGetRandomLetter@@YAIH@Z", 228, 100, lambda r: [r.getrandbits(32)], "int"),
    case("?R_RegisterFont@@YAPEAUFont_s@@PEBDH@Z", 303, 20, lambda r: [b"fonts/x\0", r.choice([0, 1, 9, 10, 11])], "int64"),
    case("?R_NormalizedTextScale@@YAMPEAUFont_s@@M@Z", 329, 40, lambda r: [FONT, scale(r)], "float"),
    case("?R_TextWidth@@YAHPEBDHPEAUFont_s@@@Z", 343, 500, lambda r: [cstr(text(r)), r.choice([0, 0, -1, 1, 3, 8, 100]), FONT], "int"),
    case("?R_TextHeight@@YAHPEAUFont_s@@@Z", 384, 20, lambda r: [FONT], "int"),
    case("?R_TextLineWrapPosition@@YAPEBDPEBDHHPEAUFont_s@@M@Z", 401, 1500, lambda r: [
        cstr(text(r, 25)), r.choice([0, 0, 512, 1, 5, 20, 40]), r.choice([0, 20, 60, 150, 1000]), r.choice([FONT] * 6 + [0]),
        scale(r)], "int64"),
    case("?R_TextLineBreakPosition@@YAPEBDPEBDHPEAUFont_s@@MPEAH@Z", 464, 1000, lambda r: [
        cstr(text(r, 25)), r.choice([0, 20, 60, 150, 1000]), FONT, scale(r), bytes(4)], "int64"),
    case("?SEH_DecodeLetter@@YAIPEBDPEAH@Z", 1, 200, lambda r: [cstr(text(r, 2)), bytes(4)], "int"),
    case("?SEH_PrintStrlen@@YAHPEBD@Z", 2, 300, lambda r: [cstr(text(r)) if r.random() < 0.95 else 0], "int"),
]


def _read_char(r):
    """The text pointer is in a global (the servername, unused here), so where it moves to is compared."""
    t = text(r, 3)

    def setup(w):
        begin(w.m)
        w.u64(va("cls") + 0x40, w.cstr(t))
    return {"args": [va("cls") + 0x40], "setup": setup}


_r = random.Random(3)
CASES.append({"symbol": "?SEH_ReadCharFromString@@YAIPEAPEBD@Z", "build": STORE, "ret": "int",
              "inputs": [_read_char(_r) for _ in range(200)]})


def _add(name, args):
    """More inputs, every boundary once."""
    case_ = next(c for c in CASES if c["symbol"].startswith(name))
    case_["inputs"] += [{**case_["inputs"][0], "args": a} for a in args]


_add("?R_IsSpace@", [[c] for c in LETTERS + [0x1FFF, 0x2000, 0x200A, 0x200B, 0x200C, 0x9F, 0xA1, 8, 11, 12, 14]])
_add("?GetGlyphFromUTF8@", [[cstr(chr(c).encode("utf-8", "surrogatepass")), bytes(4)] for c in (
    0, 1, 0x7E, 0x7F, 0x80, 0x7FF, 0x800, 0xD7FF, 0xD800, 0xDFFF, 0xE000, 0xFFFF, 0x10000, 0x10FFFE, 0x10FFFF)])
