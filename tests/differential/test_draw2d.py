"""Differential cases against the Store build for drawing in 2D: the front end's commands (gfx_d3d/r_rendercmds.cpp), the
colors (r_utils.cpp), the materials' test and pictures (r_material.cpp), the virtual screen (client/screen_placement.cpp), the
client's drawing functions, the console's rectangle and the commands passed on to the server. The command list lies in the
game's own memory, so what is written to it is compared."""
import random
import struct

from logfakes import begin, log
from syms import va

STORE = "iw6mp64_MSStore_ship"
SCR = "PEBUScreenPlacement@@"
LIST = va("iw6s@gfx_d3d/r_rendercmds.cpp@@s_backEndData") + 0x100
CMDS = LIST + 0x1000
f32 = lambda *v: struct.pack(f"<{len(v)}f", *v)
NUMBERS = [0.0, 1.0, -1.0, 0.5, 4.0, -4.0, 12.25, 320.0, 640.0, 1e6, -7.3, 1 / 3]
TEXTS = [b"", b"a", b"abc", b"abcd", b"A longer line of text, ^2colored^7", b"x" * 300]
MATERIAL, DEFAULT, OTHER = 0x5E0000, 0x5E0400, 0x5E0800  # scratch memory
TECHNIQUES = 0x5E1000


def number(r):
    return r.choice(NUMBERS) if r.random() < 0.6 else r.uniform(-900, 900)


def color(r):
    if r.random() < 0.15:
        return 0
    return f32(*(r.choice([0.0, 1.0, 0.5, -1.0, 2.0, 0.00196, 0.998, r.random()]) for _ in range(4)))


def placement(r):
    return f32(*(round(r.uniform(-3, 3), 3) if i < 6 else round(r.uniform(-100, 2000), 1) for i in range(28)))


def screenshot(r, w):
    if r.random() < 0.3:
        w.u32(va("?unk_14A37D568@@3HA"), 1)
        w.write(va("unk_14A37D56C"), f32(r.choice([1.0, 4.0, 2.5]), r.choice([1.0, 3.0])))
        w.write(va("unk_14A37D574"), f32(r.choice([0.0, 1.0, 3.0]), r.choice([0.0, 2.0])))
    w.write(va("cls") + 0x188, struct.pack("<II", *r.choice([(1920, 1080), (640, 480), (0xFFFFFFFF, 3)])))


def world(seed):
    def setup(w):
        r = random.Random(seed)
        begin(w.m)
        used, critical = r.choice([(0, 0), (0x40, 0), (0x2000, 0x2000), (0x1FC0, 0x20)])
        size = 0x2000 + used - critical + r.choice([0x37, 0x38, 0x39, 0x5F, 0x60, 0x64, 0x1000, 0x1000, 0x1000, 0x1000])
        w.write(LIST, struct.pack("<4Q", CMDS, used, critical, 0x1234))
        w.write(CMDS, b"\xCC" * 0x3000)
        w.u64(va("iw6s@gfx_d3d/r_rendercmds.cpp@@s_cmdList"), LIST)
        w.u64(va("iw6s@gfx_d3d/r_rendercmds.cpp@@s_renderCmdBufferSize"), size)
        screenshot(r, w)
        # materials: the default one, another with its contents or with one part of its own
        w.u64(va("unk_14A34B478"), DEFAULT)
        parts = [TECHNIQUES, 0x111, 0x222]
        for at in (DEFAULT, MATERIAL):
            if at == MATERIAL and r.random() < 0.6:
                i = r.randrange(3)
                parts[i] += 0x800 if i == 0 else 1
            m = bytearray(0x3A8)
            m[0xA], m[0xB] = r.choice([(1, 1), (0, 0), (1, 0), (0, 1), (2, 1), (1, 4), (4, 4), (8, 8), (255, 255)])
            m[0x1C7] = r.choice([0, 0xEF, 0x10, 0xFF])
            struct.pack_into("<3Q", m, 0x1D0, *parts)
            w.m.mu.mem_write(at, bytes(m))
        for at in (TECHNIQUES, TECHNIQUES + 0x800):
            have = [r.choice([0, 0, 5]) if i in (3, 7) else r.choice([0, 9]) for i in range(16)]
            w.m.mu.mem_write(at, struct.pack("<16Q", 0, 0, *have[:14]))
            w.m.mu.mem_write(at + 0x10, struct.pack("<14Q", *have[:14]))
        w.u64(va("r_atlasAnimFPS"), w.alloc(bytes(0x10) + struct.pack("<i", r.choice([0, 1, 15, 15, 30, 120, -1])) + bytes(64)))
        w.u32(va("unk_14A37D50C"), r.choice([0, 1, 999, 1000, 123456, r.getrandbits(32)]))
    return setup


def _atlas(mu):
    """TextureAtlas_GetCoords_ByIndex: something that depends on its arguments."""
    from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RSP
    i, cols, rows = (mu.reg_read(x) & 0xFFFFFFFF for x in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8))
    out = [mu.reg_read(UC_X86_REG_R9), *struct.unpack("<3Q", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RSP) + 0x28, 24)))]
    for at, v in zip(out, (i * 0.25, 1 / max(cols, 1), cols + 0.5, 1 / max(rows, 1))):
        mu.mem_write(at, f32(v))


FAKES = {
    "?TextureAtlas_GetCoords_ByIndex@@YAXIIIAEAM000@Z": log("TextureAtlas_GetCoords_ByIndex", "iii", _atlas),
    "?CL_AddReliableCommand@@YAXW4LocalClientNum_t@@PEBD@Z": log("CL_AddReliableCommand", "is"),
}


def case(symbol, seed, n, args, ret="void", setup=world):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": FAKES,
            "inputs": [{"args": args(r), "setup": setup(r.getrandbits(32))} for _ in range(n)]}


F = lambda r, n: [("f", number(r)) for _ in range(n)]
text = lambda r: [r.choice(TEXTS) + b"\0" * 8, r.choice([0x7FFFFFFF, 0, 3]), 0x123456789]
style = lambda r: r.choice([0, 3, 6, 7, 8, 0x80, 0x84, 1, 4])
align = lambda r: r.choice([*range(-1, 14)])
material = lambda r: r.choice([0, MATERIAL, MATERIAL, DEFAULT])
rect = lambda r: [f32(number(r)) for _ in range(4)]


def forward(seed):
    def setup(w):
        r = random.Random(seed)
        begin(w.m)
        words = [r.choice(["say", "+attack", "-attack", "", "x"])] + ["b"] * r.choice([0, 0, 1, 2])
        if r.random() < 0.1:
            words = []
        base = va("?cmd_args@@3UCmdArgs@@A")
        w.write(base, struct.pack("<i", 1))
        w.write(base + 0x44 + 4, struct.pack("<i", len(words)))
        w.u64(base + 0x68 + 8, w.alloc(b"".join(struct.pack("<Q", w.cstr(x)) for x in words) + bytes(8)))
        w.write(va("clientUIActives") + 8, struct.pack("<i", r.choice([0, 4, 5, 10])))
    return setup


def console(seed):
    def setup(w):
        r = random.Random(seed)
        screenshot(r, w)
        w.write(va("iw6s@client/screen_placement.cpp@@scrPlaceFull"), placement(r))
        w.u64(va("cl_modifiedDebugPlacement"), w.alloc(bytes(0x10) + bytes([r.choice([0, 1])]) + bytes(64)))
        w.write(va("cls") + 0x178, struct.pack("<Q", r.choice([0, 1, 1, 1]) and w.alloc(struct.pack("<Qi", 0, r.choice([16, 9, 1, 40])) + bytes(32))))
    return setup


CASES = [
    case("?R_ConvertColorToBytes@@YAXQEBMQEAE@Z", 179, 300, lambda r: [color(r), bytes(4)]),
    case("?R_AddCmdDrawStretchPic@@YAXMMMMMMMMQEBMPEAUMaterial@@@Z", 2170, 500, lambda r: F(r, 8) + [color(r), material(r)]),
    case("?AddBaseDrawTextCmd@@YAPEAUGfxCmdDrawText2D@@PEBDHPEAUFont_s@@MMMMMQEBMHHD@Z", 2317, 500,
         lambda r: text(r) + F(r, 5) + [color(r), style(r), r.choice([-1, -5, 0, 7]), ord("_")], "int64"),
    case("?R_AddCmdDrawText@@YAXPEBDHPEAUFont_s@@MMMMMQEBMH@Z", 2425, 200, lambda r: text(r) + F(r, 5) + [color(r), style(r)]),
    case("?R_AddCmdDrawTextWithCursor@@YAXPEBDHPEAUFont_s@@MMMMMQEBMHHD@Z", 2500, 200,
         lambda r: text(r) + F(r, 5) + [color(r), style(r), r.choice([-1, 0, 7]), ord("|")]),
    case("?R_AddCmdProjectionSet2D@@YAXXZ", 8, 40, lambda r: []),
    case("?Material_IsDefault@@YA_NPEBUMaterial@@@Z", 3, 60, lambda r: [r.choice([MATERIAL, MATERIAL, DEFAULT])], "char"),
    case("?Material_Process2DTextureCoordsForAtlasing@@YAXPEBUMaterial@@PEAM111@Z", 3185, 400, lambda r: [material(r)] + rect(r)),
    case(f"?ScrPlace_ApplyX@@YAM{SCR}MH@Z", 369, 400, lambda r: [placement(r), ("f", number(r)), align(r)], "float"),
    case(f"?ScrPlace_ApplyY@@YAM{SCR}MH@Z", 370, 400, lambda r: [placement(r), ("f", number(r)), align(r)], "float"),
    case(f"?ScrPlace_ApplyRect@@YAX{SCR}PEAM111HH@Z", 613, 800, lambda r: [placement(r)] + rect(r) + [align(r), align(r)]),
    case(f"?ScrPlace_ApplyRectWithoutSplitScreenScaling@@YAX{SCR}PEAM111HH@Z", 614, 100,
         lambda r: [placement(r)] + rect(r) + [align(r), align(r)]),
    case(f"?ScrPlace_GetFullPlacement@@YA{SCR}XZ", 1, 1, lambda r: [], "int64"),
    case(f"?CL_DrawStretchPic@@YAX{SCR}MMMMHHMMMMQEBMPEAUMaterial@@@Z", 990, 300,
         lambda r: [placement(r)] + F(r, 4) + [align(r), align(r)] + F(r, 4) + [color(r), material(r)]),
    case(f"?CL_DrawText@@YAX{SCR}PEBDHPEAUFont_s@@MMHHMMQEBMH@Z", 4, 200,
         lambda r: [placement(r)] + text(r) + F(r, 2) + [align(r), align(r)] + F(r, 2) + [color(r), style(r)]),
    case("?CL_DrawTextPhysical@@YAXPEBDHPEAUFont_s@@MMMMQEBMH@Z", 5, 200, lambda r: text(r) + F(r, 4) + [color(r), style(r)]),
    case(f"?CL_DrawTextWithCursor@@YAX{SCR}PEBDHPEAUFont_s@@MMHHMMQEBMHHD@Z", 6, 200,
         lambda r: [placement(r)] + text(r) + F(r, 2) + [align(r), align(r)] + F(r, 2) + [color(r), style(r), r.choice([-1, 0, 7]), 95]),
    case("?CL_ForwardCommandToServer@@YAXW4LocalClientNum_t@@PEBD@Z", 2130, 200, lambda r: [0, b"the whole line\0"], setup=forward),
    case("?Con_CheckResize@@YAXXZ", 633, 200, lambda r: [], setup=console),
]
