"""Differential cases for qcommon/dvar_cmds.cpp against the Store build: random command lines on the dvar pool of test_dvar,
with the setters run for real."""
import random
import struct

import test_dvar as td
from logfakes import log, text_at
from syms import va

STORE = "iw6mp64_MSStore_ship"
C = "iw6s@qcommon/dvar_cmds.cpp@@"
NAMES = td.NAMES + ["missing", "CG_FOV"]


def world(r, name, argc=(1, 2, 2, 3, 3, 4, 5, 6), **k):
    seed = r.getrandbits(32)
    n = r.choice(argc)

    def setup(w):
        s = random.Random(seed)
        td.start(w, s)
        td.build(s, w, **k)
        exempt = ["cl_freelook", "cl_mouseaccel", "sensitivity", "ui_mousePitch", "m_filter"]
        names = NAMES
        if name == "seta" and s.random() < 0.4:  # a dvar on the exemption list
            pool = va(td.P + "dvarPool")
            nm = s.choice(exempt)
            names = [nm]
            w.write(pool, td.dvar_bytes(s, w, w.cstr(nm), 7, s.choice([0x100, 0x100, 0x101, 0, 1])))
            w.u64(va(td.P + "dvarHashTable") + 8 * td.name_hash(nm), pool)
        first = s.choice(names) if name is None else name
        words = [first] + [s.choice(names)] * (n > 1) + [
            s.choice(td.STRINGS + ["one", "two", "0", "1", "2"] + (names if name == "setfromdvar" else [])) for _ in range(n - 2)]
        if name is None and s.random() < 0.05:
            words = words[:1] + ["y" * 3000, "z" * 1090, "w"][:max(n - 1, 0)]
        words = words[:n]
        base = va("?cmd_args@@3UCmdArgs@@A")
        w.write(base, struct.pack("<i", 1))
        w.write(base + 0x44 + 4, struct.pack("<i", len(words)))
        w.u64(base + 0x68 + 8, w.alloc(b"".join(struct.pack("<Q", w.cstr(x)) for x in words) + bytes(8)))
        w.write(va(C + "g_setaEnabled"), bytes([s.choice([0, 1, 1])]))
    return setup


def _printf(m, mu):
    import harness
    from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RCX, UC_X86_REG_RDX
    return (mu.reg_read(UC_X86_REG_RCX), text_at(mu, mu.reg_read(UC_X86_REG_RDX)), text_at(mu, mu.reg_read(UC_X86_REG_R8)),
            text_at(mu, mu.reg_read(UC_X86_REG_R9)))


FAKES = {**td.FAKES, "?FS_Printf@@YAH_JPEBDZZ": log("FS_Printf", "", 0, _printf),
         "?Dvar_Sort@@YAXXZ": log("Dvar_Sort", ""),
         "?Key_Bind_f@@YAXXZ": log("callback", "", None, lambda m, mu: (mu.reg_read(td._RCX), mu.reg_read(td._RDX)))}


def case(symbol, seed, n, name=None, args=lambda r: [], ret="void", **k):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": FAKES,
            "inputs": [{"args": args(r), "setup": world(r, name, **k)} for _ in range(n)]}


def _write_one(r):
    seed = r.getrandbits(32)
    kind, fl = r.choice(td.KINDS), r.choice([0, 1, 1, 5, 0x101])
    pool = va(td.P + "dvarPool")

    def setup(w):
        s = random.Random(seed)
        td.start(w, s)
        w.write(pool, td.dvar_bytes(s, w, w.cstr("the_dvar"), kind, fl))
        if kind == 7:
            w.u64(pool + 0x20, w.cstr("latched"))
    return {"args": [pool, struct.pack("<Q", 0x123456789A)], "setup": setup}


_r = random.Random(1)
SMALL = [0, 1, 4, 5, 6, 7]
CASES = [
    case("?Dvar_GetCombinedString@@YAXQEADH@Z", 117, 200, None, lambda r: [bytes(4200), r.randint(0, 4)]),
    case("?Dvar_Command@@YAHXZ", 146, 500, None, ret="int", kinds=SMALL),
    case("?Dvar_ToggleInternal@@YA_NXZ", 245, 1200, "toggle", ret="char"),
    case("?Dvar_ToggleInternal@@YA_NXZ", 246, 300, "toggle", ret="char", argc=(2,), kinds=[5], flags=[0, 1]),
    case("?Dvar_ToggleInternal@@YA_NXZ", 247, 300, "toggle", ret="char", argc=(2,), kinds=[1], flags=[0, 1]),
    case("?Dvar_Toggle_f@@YAXXZ", 313, 100, "toggle"),
    case("?Dvar_TogglePrint_f@@YAXXZ", 327, 100, "togglep"),
    case("?Dvar_Set_f@@YAXXZ", 360, 300, "set", kinds=SMALL),
    case("?Dvar_SetA_f@@YAXXZ", 652, 800, "seta", kinds=SMALL),
    case("?Dvar_SetFromDvar_f@@YAXXZ", 709, 300, "setfromdvar", kinds=SMALL),
    case("?Dvar_Reset_f@@YAXXZ", 735, 200, "reset"),
    {"symbol": "?Dvar_WriteSingleVariable@@YAXPEBUdvar_t@@PEAX@Z", "build": STORE, "ret": "void", "fakes": FAKES,
     "inputs": [_write_one(_r) for _ in range(200)]},
    case("?Dvar_WriteVariables@@YAX_J@Z", 800, 60, None, lambda r: [0x77]),
    case("?Dvar_AddCommands@@YAXXZ", 1294, 20),
    case("?Dvar_ForEach@@YAXP6AXPEBUdvar_t@@PEAX@Z1@Z", 646, 60, None, lambda r: [va("Key_Bind_f"), 0x99]),
]
