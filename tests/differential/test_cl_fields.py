"""Differential cases for client/cl_keys.cpp's text fields (Field_*) and the chat line's keys (Message_Key) against the Store
build. The field lives in the chat line (playerKeys.chatField), so everything done to it is compared; its text holds the
two-byte characters the Store build keeps for 0x80 to 0xFF. The font is one of fixed-width letters."""
import random
import struct

from logfakes import begin, log, text_at
from syms import va

STORE = "iw6mp64_MSStore_ship"
SP = "PEBUScreenPlacement@@PEAUfield_t@@"
SCR, FONT, CLIP = 0x5A0000, 0x5A1000, 0x5B0000
KEYS, CTRL, SHIFT = 0x124, 0x9F, 0xA0
TEXTS = ["", "a", "abc", "hello world", "say this, please", "x" * 40, "y" * 253, "z" * 254, "w" * 255, "  two  ", "Âé",
         "aÂéb Âÿ c", "Âé" * 60, "tail Â", "_a-b"]
state = {}


def lat(s):
    return s.encode("latin-1")


def field(r):
    t = lat(r.choice(TEXTS))
    n = len(t)
    cursor = r.choice([0, n, n, r.randint(0, n), min(1, n)])
    scroll = r.choice([0, 0, r.randint(0, n), min(cursor, 3)])
    return struct.pack("<iiiifi", cursor, scroll, r.choice([0, 256, 5]), r.choice([10, 60, 200, 620, 4000]),
                       r.choice([16.0, 10.0, 24.0]), r.choice([0, 0, 1])) + t.ljust(256, b"\0")


def world(r, over=None):
    s = r.getrandbits(32)

    def setup(w):
        q = random.Random(s)
        begin(w.m)
        state.clear()
        state.update(clip=q.choice([None, b"", b"paste", b"a\x08b", b"\x16"[:0] + b"q\xe9", b"\x01x\x05y", b"n" * 60]), scale=(
            q.choice([1.0, 1.5]), q.choice([1.0, 0.75])))
        pk = va("playerKeys")
        w.write(pk, field(q))
        w.write(pk + 0x118, struct.pack("<ii", q.choice([0, 1]), q.choice([0, 0, 1])))
        for key in (CTRL, SHIFT):
            w.write(pk + KEYS + 12 * key, struct.pack("<i", q.choice([0, 0, 1])))
        w.write(va("cls") + 0x114, struct.pack("<i", q.choice([0, 1, 1, 1])))
        w.u64(va("cls") + 0x178, FONT)
        w.m.mu.mem_write(SCR, struct.pack("<16f", 1.5, 1.25, 2, 2, 0.6667, 0.8, *([0.0] * 10)))
        glyphs = b"".join(struct.pack("<HbbBBBx4f", 0x20 + i, 0, 0, 8 + i % 3, 5, 9, 0, 0, 1, 1) for i in range(0x60))
        w.m.mu.mem_write(FONT, struct.pack("<QiiQQQ", 0, 16, 0x60, 0, 0, FONT + 0x100) + bytes(0xD8) + glyphs)
        w.write(va("clientUIActives") + 4, struct.pack("<ii", q.choice([0x20, 0x31, 0]), q.choice([10, 10, 10, 9])))
        dvar = w.alloc(bytes(0x60))
        w.write(dvar + 0x10, bytes([q.choice([1, 1, 1, 0])]))
        w.u64(va("cl_textChatEnabled"), dvar)
    return setup


def _clipboard(mu):
    clip = state["clip"]
    if clip is None:
        return 0
    mu.mem_write(CLIP, clip + b"\0")
    return CLIP


def _scale(i):
    def run(mu):
        from unicorn.x86_const import UC_X86_REG_XMM0
        mu.reg_write(UC_X86_REG_XMM0, struct.unpack("<I", struct.pack("<f", state["scale"][i]))[0])
    return run


def _drawn(m, mu):
    """CL_DrawTextWithCursor's arguments: placement, text, letters, font, then the stack's."""
    from unicorn.x86_const import UC_X86_REG_RDX, UC_X86_REG_RSP
    sp = mu.reg_read(UC_X86_REG_RSP)
    rest = struct.unpack("<10Q", bytes(mu.mem_read(sp + 0x28, 80)))
    out = [x & 0xFFFFFFFF for x in rest]
    out[6], out[9] = rest[6], rest[9] & 0xFF  # the color's address, the cursor's letter
    return (text_at(mu, mu.reg_read(UC_X86_REG_RDX)), *out)


FAKES = {
    "?UI_GetFontHandle@@YAPEAUFont_s@@PEBUScreenPlacement@@HM@Z": log("UI_GetFontHandle", "pif", FONT),
    "?ScrPlace_GetActivePlacement@@YAPEBUScreenPlacement@@W4LocalClientNum_t@@@Z": log("ScrPlace_GetActivePlacement", "i", SCR),
    "?sub_140344A20@@YAPEBUScreenPlacement@@W4LocalClientNum_t@@@Z": log("sub_140344A20", "i", SCR),
    "?ScrPlace_HiResGetScaleX@@YAMXZ": _scale(0),
    "?ScrPlace_HiResGetScaleY@@YAMXZ": _scale(1),
    "?CL_DrawTextWithCursor@@YAXPEBUScreenPlacement@@PEBDHPEAUFont_s@@MMHHMMQEBMHHD@Z":
        log("CL_DrawTextWithCursor", "p", None, _drawn),
    "?Sys_GetClipboardData@@YAPEADXZ": log("Sys_GetClipboardData", "", _clipboard),
    "?CL_AddReliableCommand@@YAXW4LocalClientNum_t@@PEBD@Z": log("CL_AddReliableCommand", "is"),
}


def case(name, seed, n, args, ret):
    r = random.Random(seed)
    return {"symbol": name, "build": STORE, "ret": ret, "fakes": FAKES, "instruction_limit": 30_000_000,
            "inputs": [{"args": args(r), "setup": world(r)} for _ in range(n)]}


F = lambda: va("playerKeys")  # noqa: E731
KEYLIST = [0xA1, 0xC0, 0xA2, 0x9D, 0x9C, 0xA5, 0xA6, 0x61, 0x41, 0x65, 0x45, 0x62, 0x1B, 0x9D, 0x9C, 0xA2]
CHARS = [1, 3, 5, 8, 8, 0x16, 0, 0x1F, 0x20, 0x41, 0x7F, 0x80, 0xC2, 0xE9, 0xFF, 0x100, 0x61, 0x61, 0x62, 0xFFFFFFFF, 0xE0]
CASES = []


def _late():
    """The addresses need the build, which run.py sets before it loads the cases."""
    field_at = F()
    CASES.extend([
        case(f"?Field_AdjustScroll@@YAX{SP}@Z", 664, 500, lambda r: [SCR, field_at], "void"),
        case("?Field_Draw@@YAXW4LocalClientNum_t@@PEAUfield_t@@HHHH@Z", 644, 400, lambda r: [
            0, field_at, r.randint(0, 500), r.randint(0, 400), r.choice([0, 1, 5]), r.choice([0, 1, 5, 5])], "void"),
        case(f"?Field_Paste@@YA_NW4LocalClientNum_t@@{SP}@Z", 741, 100, lambda r: [0, SCR, field_at], "char"),
        case(f"?Field_KeyDownEvent@@YA_NW4LocalClientNum_t@@{SP}H@Z", 776, 900, lambda r: [
            0, SCR, field_at, r.choice(KEYLIST)], "char"),
        case(f"?Field_CharEvent@@YA_NW4LocalClientNum_t@@{SP}H@Z", 858, 900, lambda r: [0, SCR, field_at, r.choice(CHARS)],
             "char"),
        case("?Message_Key@@YAXW4LocalClientNum_t@@H@Z", 1553, 300, lambda r: [0, r.choice([0xD, 0xBF, 0x1B, 0x61] + KEYLIST)],
             "void"),
    ])


_late()
