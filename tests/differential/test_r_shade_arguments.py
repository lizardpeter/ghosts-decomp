"""Differential cases for the Store build's shader argument functions (gfx_d3d/r_shade.cpp): constants, textures and
samplers from the code, literals, and a material's textures and samplers by name hash.

Both states are the game's own (gfxCmdBufSourceState, gfxCmdBufState), random where the functions read: constants and
their versions, matrix versions, and constant registers tagged as up to date, stale, or as rows of a matrix whose first
register is intact or not. The setters, the code texture table, the code matrices and the water upload are fakes that
log their arguments (a matrix is random floats in scratch memory, the same for the same arguments). The material has
textures of every semantic; the debug view dvars and the globals behind them are random.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_RCX, UC_X86_REG_RDX

from harness import SCRATCH
from syms import va
from win32_display import CURRENT, logged_fake

STORE = "iw6mp64_MSStore_ship"
CONTEXT, ARGS, TEXDEFS, MATERIAL = (SCRATCH + 0x40000 + 0x1000 * i for i in range(4))
IMAGES, WATERS, LITERALS, MATRICES = (SCRATCH + 0x50000 + 0x10000 * i for i in range(4))
NONE = (1 << 64) - 1
PRIM, OBJECT, STABLE = (0x1BC0, 80), (0x1E40, 64), (0x2040, 88)
HASHES = [0x11111111 * (i + 1) for i in range(12)]
SEMANTICS = [2, 2, 3, 5, 8, 13, 11, 11, 0, 1, 2, 5]
DVARS = {"r_texShowMipMode": (0, 0, 0, 1, 2, 3, 4), "r_colorMap": (0, 1, 2), "r_detailMap": (0, 1), "r_normalMap": (0, 1),
         "r_specularMap": (0, 1, 2), "r_displacementMap": (0, 1, 2), "r_drawWater": (0, 1)}
SETTERS = {f"?R_Set{stage}{kind}@@YAXPEAUGfxCmdBufState@@I{'PEBUGfxImage@@' if kind == 'Texture' else 'E'}@Z":
           logged_fake(f"R_Set{stage}{kind}", "qi" + ("q" if kind == "Texture" else "b"))
           for stage in ("Vertex", "Domain", "Pixel") for kind in ("Texture", "Sampler")}


def _images(r):
    out = bytearray(0x1000)
    for i in range(16):
        out[0x100 * i + 0x1C] = r.choice([3, 3, 3, 4, 5])
    return bytes(out)


def _argument(r, kind, registers):
    shader = r.choice([2, 8, 0x10, 0x12, 0x1A, 0])
    dest = r.randrange(registers - 4)
    if kind == 0:
        index = r.choice([r.randrange(20), r.randrange(20), 290, 291 + r.randrange(115)])
        value = index | r.randrange(4) << 16 | r.choice([1, 1, 2, 3, 4]) << 24
    elif kind in (1, 2):
        value = r.randrange(65)
    elif kind == 4:
        value = LITERALS + 16 * r.randrange(32)
    else:
        value = r.choice(HASHES)
    return struct.pack("<BBHI", kind, shader, dest, 0) + struct.pack("<Q", value)


def _states(r, args, state_offset, registers):
    """Constant registers that agree with some arguments, are stale, or belong to matrices."""
    versions = [r.randrange(4) for _ in range(291)]
    matrix_versions = [r.randrange(4) for _ in range(29)]
    tags = [r.choice([NONE, r.getrandbits(40)]) for _ in range(registers)]
    for a in args:
        kind, _, dest, _, value = struct.unpack("<BBHIQ", a)
        if kind != 0 or r.random() < 0.4:
            continue
        index = value & 0xFFFF
        version = versions[index] if index < 291 else matrix_versions[(index - 291) >> 2]
        for row in range(value >> 24 & 0xFF if index >= 291 else 1):
            if r.random() < 0.9:
                tags[dest + row] = (version << 2 | row) << 32 | value & 0xFFFFFFFF
    return versions, matrix_versions, tags


def _setup(r, args, registers_of):
    offset, registers = registers_of
    versions, matrix_versions, tags = _states(r, args, offset, registers)
    images = _images(r)
    order = list(range(12))
    texdefs = b"".join(struct.pack("<IBBBBQ", HASHES[i], 0, 0, r.getrandbits(5), SEMANTICS[i],
                                   (WATERS if SEMANTICS[i] == 11 else IMAGES) + 0x100 * i) for i in order)
    times = [r.choice([1.5, 2.5, 7.0]) for _ in range(12)]
    float_time, rg_time = r.choice([1.5, 2.5]), r.choice([1.5, 7.0])
    consts = bytes(r.getrandbits(8) for _ in range(20 * 16))
    dvars = {name: r.choice(values) for name, values in DVARS.items()}
    literals = bytes(r.getrandbits(8) for _ in range(33 * 16))
    flags, overrides, colour = r.choice([0, 4, 0xFF]), r.choice([0, 1, 1]), r.choice([0, 1, 1, 2])
    max_filter = r.choice([0, 1, 3, 7])

    def setup(w):
        CURRENT["m"] = w.m
        mu, src, st = w.m.mu, va("gfxCmdBufSourceState"), va("gfxCmdBufState")
        mu.mem_write(CONTEXT, struct.pack("<QQ", src, st))
        mu.mem_write(ARGS, b"".join(args) + bytes([r_end]) + bytes(15))
        mu.mem_write(TEXDEFS, texdefs)
        mu.mem_write(MATERIAL + 0x1C4, bytes([12]))  # textureCount: nothing in the original reads it
        mu.mem_write(MATERIAL + 0x1D8, struct.pack("<Q", TEXDEFS))
        mu.mem_write(IMAGES, images)
        for i in range(12):
            mu.mem_write(WATERS + 0x100 * i, struct.pack("<f", times[i]))
            mu.mem_write(WATERS + 0x100 * i + 0x48, struct.pack("<Q", IMAGES + 0x100 * i))
        mu.mem_write(LITERALS, literals)
        w.write(src + 0x1200, consts)
        w.write(src + 0x2900, struct.pack("<291H", *versions))
        w.write(src + 0x2BD6, struct.pack("<29H", *matrix_versions))
        w.write(src + 0x2C34, bytes([max_filter]))
        w.write(src + 0x2C8C, struct.pack("<f", float_time))
        w.write(src + 0x2CFC, bytes([flags]))
        w.write(st + offset, struct.pack(f"<{registers}Q", *tags))
        w.write(st + 0x1B90, struct.pack("<Q", MATERIAL))
        w.write(va("rg_hasAnyImageOverrides"), bytes([overrides]))
        w.u32(va("rg_colorMap"), colour)
        w.write(va("rg_waterFloatTime"), struct.pack("<f", rg_time))
        for i, name in enumerate(("rgp_whiteImage", "rgp_blackImage", "rgp_grayImage", "rgp_identityNormalMapImage")):
            w.u64(va(name), IMAGES + 0x100 * (12 + i))
        for name, value in dvars.items():
            d = w.alloc(bytes(0x60))
            mu.mem_write(d + 0x10, struct.pack("<i", value))
            w.u64(va(name), d)
    r_end = r.choice([0, 6, 7, 9])  # what follows the arguments must not matter
    return setup


def _fakes(seed):
    def texture(mu):
        m, code = CURRENT["m"], mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF
        m.observed.append(("call", "R_GetTextureFromCode", mu.reg_read(UC_X86_REG_RCX), code))
        mu.mem_write(mu.reg_read(UC_X86_REG_R8), bytes([(code * 37 + seed) & 0xFF]))
        return 0 if (code + seed) % 5 == 0 else IMAGES + 0x100 * (code % 16)

    def matrix(mu):
        m = CURRENT["m"]
        index, row = mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF, mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF
        m.observed.append(("call", "R_GetCodeMatrix", mu.reg_read(UC_X86_REG_RCX), index, row))
        at = MATRICES + 0x80 * (index % 64)
        rr = random.Random(index * 7 + seed)
        mu.mem_write(at, bytes(rr.getrandbits(8) for _ in range(0x80)))
        return at + 16 * row

    def water(mu):
        ptr = struct.unpack("<Q", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RCX), 8)))[0]
        CURRENT["m"].observed.append(("call", "R_UploadWaterTextureInternal", ptr, bytes(mu.mem_read(ptr, 4))))
    return {**SETTERS, "?R_GetTextureFromCode@@YAPEBUGfxImage@@PEAUGfxCmdBufSourceState@@IPEAE@Z": texture,
            "?R_TextureFromCodeError@@YAXPEAUGfxCmdBufSourceState@@I@Z": logged_fake("R_TextureFromCodeError", "qi"),
            "?R_GetCodeMatrix@@YAPEBMPEAUGfxCmdBufSourceState@@II@Z": matrix,
            "?R_UploadWaterTextureInternal@@YAXPEAX@Z": water}


def walker(registers, kinds):
    def make(r):
        args = []
        for kind in kinds:
            some = [_argument(r, kind, registers[1]) for _ in range(r.choice([0, 0, 1, 2, 4]))]
            if kind >= 5:  # sorted as the material's table: the search never goes back
                some.sort(key=lambda a: struct.unpack_from("<I", a, 8)[0])
            args += some
        if not args:
            args = [_argument(r, kinds[0], registers[1])]
        return {"args": [CONTEXT, ARGS, len(args)], "setup": _setup(r, args, registers), "fakes": _fakes(r.randrange(100))}
    return make


def up_to_date(r):
    args = [_argument(r, 0, 88)]
    dest = struct.unpack_from("<H", args[0], 2)[0]
    return {"args": [CONTEXT, ARGS, va_state(dest)], "setup": _setup(r, args, STABLE)}


def va_state(dest):
    return _state_address() + 0x2040 + 8 * dest


def _state_address():
    import syms
    saved, syms.BUILD = syms.BUILD, STORE
    try:
        return va("gfxCmdBufState")
    finally:
        syms.BUILD = saved


def material_texture(r):
    args = [_argument(r, 5, 88)]
    return {"args": [CONTEXT, ARGS, TEXDEFS], "setup": _setup(r, args, STABLE), "fakes": _fakes(r.randrange(100))}


def _case(symbol, ret, make, n, seed):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "inputs": [make(r) for _ in range(n)]}


ARGUMENTS = "@@YA_NUGfxCmdBufContext@@PEIBUMaterialShaderArgument@@I@Z"
CASES = [
    _case("?sub_14065C170@@YA_NUGfxCmdBufContext@@PEBUMaterialShaderArgument@@PEA_K@Z", "char", up_to_date, 800, 153),
    _case("?R_SetTextureFromMaterial@@YAPEBUMaterialTextureDef@@UGfxCmdBufContext@@PEBUMaterialShaderArgument@@PEBU1@@Z",
          "int64", material_texture, 1200, 596),
    _case("?R_OverrideGrayscaleImage@@YAPEBUGfxImage@@HPEBUdvar_t@@@Z", "int64",
          lambda r: {"args": [r.choice([-1, 0, 1, 2, 3]), 0], "setup": _setup(r, [], STABLE)}, 30, 2360),
    _case("?R_SetPassShaderPrimArguments" + ARGUMENTS, "char", walker(PRIM, (0, 1, 2)), 700, 1),
    _case("?R_SetPassShaderObjectArguments" + ARGUMENTS, "char", walker(OBJECT, (0, 1, 2)), 700, 2),
    _case("?R_SetPassShaderStableArguments" + ARGUMENTS, "char", walker(STABLE, (0, 1, 2, 3, 4, 5, 6)), 2000, 767),
]
