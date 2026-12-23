#!/usr/bin/env python3
"""Writes small pixel, hull and domain shaders, as DXBC, for what the game's shaders don't reach with random inputs.

    python3 tests/vulkan/synthetic.py <out-dir>
    python3 tests/vulkan/test_shaders.py <out-dir>

The game's shaders exercise most conversions on random inputs (tests/vulkan/test_shaders.py over the extracted
shaders), but a few cases never show there: the game's `bfi` only inserts values that fit, its `oMask` comes from an
alpha dither that random inputs always discard, its coarse derivatives feed only that dither, `lod`'s result is
used in ways that hide a swapped component, its `rcp`s never see a zero or an infinity, and its indexable temps
written at a computed index (compute shaders) never see an index outside the array; its hull shaders give equal factors to most edges, never exceed their
declared maximum and read raw buffers without a swizzle. Each shader here puts one of those straight into its
outputs, where the comparison sees it. They are generated, not game data, so CI runs them.

An integer result whose bits read as a float NaN or infinity is skipped like an undefined float (the comparison
can't tell the two apart), so the values here are chosen to stay clear of those patterns.

The bytecode is written from the shader model 5 token format (the opcode and operand numbers below are Direct3D's
D3D10_SB_* / D3D11_SB_* values), independently of the converter and of tools/shaders/sm4.py, which only reads it.
A container with only a SHEX chunk is enough for both; the checksum is not checked by either and is left zero.
"""
import struct
import sys
from pathlib import Path

# opcodes
ADD, AND, FTOU, ITOF, LT, MAD, MOV, MOVC, MUL, RET = 0, 1, 28, 43, 49, 50, 54, 55, 56, 62
UTOF = 86
DCL_RESOURCE, DCL_SAMPLER, DCL_INPUT_PS, DCL_OUTPUT, DCL_TEMPS, DCL_INDEXABLE_TEMP = 88, 90, 98, 101, 104, 105
LOD, GATHER4, RESINFO = 108, 109, 61
DERIV_RTX_COARSE, DERIV_RTX_FINE, DERIV_RTY_COARSE, DERIV_RTY_FINE = 122, 123, 124, 125
RCP, F32TOF16, F16TOF32, UBFE, BFI = 129, 130, 131, 138, 140
# operand types
TEMP, INPUT, OUTPUT, INDEXABLE_TEMP, IMM32, SAMPLER, RESOURCE, COVERAGE = 0, 1, 2, 3, 4, 6, 7, 15


def op(opcode, *operands, extra=0):
    words = [w for o in operands for w in o]
    return [opcode | extra | (1 + len(words)) << 24, *words]


def reg(kind, index, mask=0xF, swizzle=None):
    """A register operand: a mask (destination) or a swizzle "xyzw" (source)."""
    if swizzle is None:
        return [2 | 0 << 2 | mask << 4 | kind << 12 | 1 << 20, index]
    sel = sum("xyzw".index(c) << (2 * k) for k, c in enumerate(swizzle))
    return [2 | 1 << 2 | sel << 4 | kind << 12 | 1 << 20, index]


def imm(*values):
    """A 4-component immediate: floats or (for integers) Python ints."""
    bits = [struct.unpack("<I", struct.pack("<f", v))[0] if isinstance(v, float) else v & 0xFFFFFFFF for v in values]
    return [2 | 1 << 2 | 0xE4 << 4 | IMM32 << 12, *bits]


def r(i, m=0xF): return reg(TEMP, i, m)
def rs(i, s="xyzw"): return reg(TEMP, i, swizzle=s)
def v(i, s="xyzw"): return reg(INPUT, i, swizzle=s)
def o(i, m=0xF): return reg(OUTPUT, i, m)


def x(array, element, mask=0xF, swizzle=None, relative=None):
    """x<array>[element]: an indexable temp element, at element + r<relative[0]>.<relative[1]> when `relative` is given."""
    sel = (0, mask) if swizzle is None else (1, sum("xyzw".index(c) << (2 * k) for k, c in enumerate(swizzle)))
    token = 2 | sel[0] << 2 | sel[1] << 4 | INDEXABLE_TEMP << 12 | 2 << 20
    if relative is None:
        return [token, array, element]
    temp, component = relative
    rel = [2 | 2 << 2 | "xyzw".index(component) << 4 | TEMP << 12 | 1 << 20, temp]
    return [token | 3 << 25, array, element, *rel]  # immediate plus relative


def shader(code, inputs=(1,), outputs=(0,), temps=2, coverage=False, texture=False, indexable=()):
    decls = []
    if texture:
        decls += op(DCL_SAMPLER, [0 | SAMPLER << 12 | 1 << 20, 0])
        decls += op(DCL_RESOURCE, [0 | RESOURCE << 12 | 1 << 20, 0], [0x5555], extra=3 << 11)  # texture2d, float4
    for i in inputs:
        decls += op(DCL_INPUT_PS, reg(INPUT, i), extra=2 << 11)  # linear
    for i in outputs:
        decls += op(DCL_OUTPUT, o(i))
    if coverage:
        decls += op(DCL_OUTPUT, [1 | COVERAGE << 12])
    decls += op(DCL_TEMPS, [temps])
    for i, count in enumerate(indexable):
        decls += op(DCL_INDEXABLE_TEMP, [i], [count], [4])
    tokens = [0 << 16 | 5 << 4 | 0, 0, *decls, *code, *op(RET)]  # ps_5_0
    tokens[1] = len(tokens)
    shex = struct.pack(f"<{len(tokens)}I", *tokens)
    chunk = b"SHEX" + struct.pack("<I", len(shex)) + shex
    header = b"DXBC" + bytes(16) + struct.pack("<III", 1, 32 + 4 + len(chunk), 1) + struct.pack("<I", 36)
    return header + chunk


SHADERS = {
    # coarse derivatives of a linear input: the same in both rows (columns), so defined, and x and y differ;
    # fine derivatives of its square, which differ by row and column
    "derivatives": shader(
        op(DERIV_RTX_COARSE, o(0), v(1)) + op(DERIV_RTY_COARSE, o(1), v(1))
        + op(MUL, r(0), v(1), v(1)) + op(DERIV_RTX_FINE, o(2), rs(0)) + op(DERIV_RTY_FINE, o(3), rs(0)),
        outputs=(0, 1, 2, 3)),
    # oMask from the input's sign: all bits but bit 0 (the pixel is dropped) or only bit 0 (kept)
    "coverage": shader(
        op(MOV, o(0), v(1)) + op(LT, r(0, 1), v(1, "xxxx"), imm(0.0, 0.0, 0.0, 0.0))
        + op(MOVC, [1 | COVERAGE << 12], rs(0, "xxxx"), imm(-2, -2, -2, -2), imm(1, 1, 1, 1)),
        coverage=True),
    # lod: x the clamped level (0 on a one-mip texture), z and w 0; y is the implementation's, so not written
    "lod": shader(op(LOD, o(0, 0b1101), v(1), [2 | 1 << 2 | 0xE4 << 4 | RESOURCE << 12 | 1 << 20, 0], [0 | SAMPLER << 12 | 1 << 20, 0]),
                  texture=True),
    # gather4 of components 2 and 1 (every texel is one colour, so this checks the selection), and resinfo as uints,
    # floats and reciprocals, with a mip past the last (sizes 0)
    "gather_size": shader(
        op(GATHER4, o(0), v(1), [2 | 1 << 2 | 0xE4 << 4 | RESOURCE << 12 | 1 << 20, 0], [2 | 2 << 2 | 2 << 4 | SAMPLER << 12 | 1 << 20, 0])
        + op(GATHER4, o(1), v(1), [2 | 1 << 2 | 0xE4 << 4 | RESOURCE << 12 | 1 << 20, 0], [2 | 2 << 2 | 1 << 4 | SAMPLER << 12 | 1 << 20, 0])
        + op(RESINFO, r(0), [1 | IMM32 << 12, 0], [2 | 1 << 2 | 0xE4 << 4 | RESOURCE << 12 | 1 << 20, 0], extra=2 << 11)
        + op(UTOF, o(2), rs(0))
        + op(RESINFO, o(3), [1 | IMM32 << 12, 0], [2 | 1 << 2 | 0xE4 << 4 | RESOURCE << 12 | 1 << 20, 0], extra=1 << 11)
        + op(RESINFO, o(4), [1 | IMM32 << 12, 7], [2 | 1 << 2 | 0xE4 << 4 | RESOURCE << 12 | 1 << 20, 0]),
        outputs=(0, 1, 2, 3, 4), texture=True),
    # bfi and ubfe with widths and offsets that spill past bit 31, a width of 0, and inserts wider than the field
    # (the inputs are multiples of 1 / 1024, so their low mantissa bits are 0: immediates give the rest)
    "bitfields": shader(
        op(FTOU, r(0), v(1))
        + op(BFI, o(0), imm(8, 31, 1, 0), imm(4, 1, 31, 7), imm(0x12345, 0x2AAAAAAA, 3, 0x7F), v(1))
        + op(BFI, o(1), imm(28, 4, 16, 31), imm(8, 30, 16, 0), v(1), rs(0))
        + op(UBFE, o(2), imm(8, 31, 1, 0), imm(4, 1, 31, 7), v(1))
        + op(UBFE, o(3), imm(28, 4, 16, 32), imm(8, 30, 16, 33), imm(0x89ABCDEF, 0x12345678, 0x7FFF0000, 0x76543217)),
        outputs=(0, 1, 2, 3)),
    # half precision: round toward zero, the largest finite half, infinity, a half denormal, a float denormal
    # flushed, signs; and back (f16tof32 of the input's low bits and of the edge values)
    "halves": shader(
        op(F32TOF16, o(0), v(1))
        + op(F32TOF16, o(1), imm(65519.0, -70000.0, float("inf"), 1.0009765625 + 2 ** -12))
        + op(F32TOF16, o(2), imm(-6e-8, 1e-40, 2.0 ** -14 * 0.99, -0.0))
        + op(F16TOF32, o(3), v(1)) + op(F16TOF32, r(1), imm(0x7BFF, 0x8001, 0x3555, 0x0400)) + op(ADD, o(4), rs(1), rs(1)),
        outputs=(0, 1, 2, 3, 4)),
    # rcp of the input and of the edges: +-0 (+-infinity), +-infinity (+-0), a float denormal (flushed: infinity)
    "reciprocal": shader(
        op(RCP, o(0), v(1)) + op(RCP, o(1), imm(0.0, -0.0, float("inf"), float("-inf")))
        + op(RCP, o(2), imm(1e-40, 3.0, -0.75, 2.0 ** 126)),
        outputs=(0, 1, 2)),
    # indexable temp writes at computed indices, 0..7 into an array of 4 (the game's subdivision compute shaders):
    # one inside is written, one outside dropped (Direct3D) and the array left as it was; a whole register and a
    # masked one, the second at the index plus an immediate
    "indexed_writes": shader(
        op(MUL, r(0), v(1), imm(1024.0, 1024.0, 1024.0, 1024.0)) + op(FTOU, r(0), rs(0))
        + op(AND, r(0), rs(0), imm(7, 7, 7, 7))
        + sum((op(MOV, x(0, k), imm(0.5 + k, 0.25 - k, 2.0 * k, -1.0)) for k in range(4)), [])
        + op(MOV, x(0, 0, relative=(0, "x")), v(1))
        + op(MOV, x(0, 1, 0b1010, relative=(0, "y")), imm(7.0, 8.0, 9.0, 10.0))
        + sum((op(MOV, o(k), x(0, k, swizzle="xyzw")) for k in range(4)), []),
        outputs=(0, 1, 2, 3), indexable=(4,)),
}


# hull shaders
HS_DECLS, HS_CONTROL_POINT_PHASE, HS_FORK_PHASE = 113, 114, 115
DCL_INPUT, DCL_OUTPUT_SIV, ISHL, LD_RAW = 95, 103, 41, 165
DCL_IN_CP, DCL_OUT_CP, DCL_DOMAIN, DCL_PARTITIONING, DCL_PRIMITIVE, DCL_MAX_FACTOR, DCL_RESOURCE_RAW = (
    147, 148, 149, 150, 151, 152, 161)
INPUT_PRIMITIVEID, OUTPUT_CONTROL_POINT_ID, OUTPUT_CONTROL_POINT = 11, 22, 26
INPUT_CONTROL_POINT, INPUT_PATCH_CONSTANT, INPUT_DOMAIN_POINT = 25, 27, 28


def cp_reg(kind, cp, r, mask=0xF, swizzle=None, relative=None):
    """A two-dimensional control point register [cp][r]; cp a relative temp's x when `relative` is given."""
    sel = (0, mask) if swizzle is None else (1, sum("xyzw".index(c) << (2 * k) for k, c in enumerate(swizzle)))
    token = 2 | sel[0] << 2 | sel[1] << 4 | kind << 12 | 2 << 20
    if relative is None:
        return [token, cp, r]
    return [token | 2 << 22, 2 | 2 << 2 | 0 << 4 | TEMP << 12 | 1 << 20, relative, r]  # [r<relative>.x][r]


def scalar(kind):
    return [1 | kind << 12]


def container(tokens):
    tokens[1] = len(tokens)
    shex = struct.pack(f"<{len(tokens)}I", *tokens)
    chunk = b"SHEX" + struct.pack("<I", len(shex)) + shex
    return b"DXBC" + bytes(16) + struct.pack("<III", 1, 36 + len(chunk), 1) + struct.pack("<I", 36) + chunk


def hull_shader(quad, constants=None):
    """Three (four) control points; the control point phase doubles each input control point's register 0 (reading
    it at the output control point id); the fork phase computes every edge and inside factor from a different output
    control point component (1 + 8 v^2, past the declared maximum for some inputs), and fills two patch constants
    from a raw buffer: at a constant address with a swizzle, and at an address from the primitive id. They are the
    two registers after the factors', or <constants> and the next."""
    n = 4 if quad else 3
    max_factor = 5.5 if quad else 7.25
    t = [3 << 16 | 5 << 4, 0]  # hs_5_0
    t += op(HS_DECLS)
    t += op(DCL_IN_CP, extra=n << 11) + op(DCL_OUT_CP, extra=n << 11)
    t += op(DCL_DOMAIN, extra=(3 if quad else 2) << 11) + op(DCL_PARTITIONING, extra=1 << 11)
    t += op(DCL_PRIMITIVE, extra=3 << 11)
    t += [DCL_MAX_FACTOR | 2 << 24, struct.unpack("<I", struct.pack("<f", max_factor))[0]]
    t += op(DCL_RESOURCE_RAW, [0 | RESOURCE << 12 | 1 << 20, 0])
    # control point phase
    t += op(HS_CONTROL_POINT_PHASE)
    t += op(DCL_INPUT, scalar(OUTPUT_CONTROL_POINT_ID))
    t += op(DCL_INPUT, cp_reg(INPUT, n, 0))
    t += op(DCL_OUTPUT, o(0))
    t += op(DCL_TEMPS, [1])
    t += op(MOV, r(0, 1), scalar(OUTPUT_CONTROL_POINT_ID))
    t += op(MUL, o(0), cp_reg(INPUT, 0, 0, swizzle="xyzw", relative=0), imm(2.0, 2.0, 2.0, 2.0))
    t += op(RET)
    # fork phase
    t += op(HS_FORK_PHASE)
    t += op(DCL_INPUT, cp_reg(OUTPUT_CONTROL_POINT, n, 0))
    t += op(DCL_INPUT, scalar(INPUT_PRIMITIVEID))
    names = [11, 12, 13, 14, 15, 16] if quad else [17, 18, 19, 20]
    for k, name in enumerate(names):
        t += op(DCL_OUTPUT_SIV, o(k, 1), [name])
    first = constants or len(names)
    t += op(DCL_OUTPUT, o(first)) + op(DCL_OUTPUT, o(first + 1))
    t += op(DCL_TEMPS, [2])
    for k in range(len(names)):
        src = cp_reg(OUTPUT_CONTROL_POINT, k % n, 0, swizzle="xyzw"[k % 4] * 4)
        t += op(MUL, r(0, 1), src, src)
        t += op(MAD, o(k, 1), rs(0, "xxxx"), imm(8.0, 8.0, 8.0, 8.0), imm(1.0, 1.0, 1.0, 1.0))
    raw = lambda swz: [2 | 1 << 2 | sum("xyzw".index(c) << (2 * i) for i, c in enumerate(swz)) << 4 | RESOURCE << 12 | 1 << 20, 0]
    t += op(LD_RAW, o(first), imm(4, 4, 4, 4), raw("yzwx"))
    t += op(ISHL, r(1, 1), scalar(INPUT_PRIMITIVEID), imm(3, 3, 3, 3))
    t += op(LD_RAW, o(first + 1), rs(1, "xxxx"), raw("wzyx"))
    t += op(RET)
    return container(t)


SHADERS["hull_tri"] = hull_shader(False)
SHADERS["hull_quad"] = hull_shader(True)
# Registers 16 and 17, as the displaced world surfaces with four layers have on mp_chasm.
SHADERS["hull_high_constants"] = hull_shader(False, constants=16)


def domain_shader():
    """Control point register 9 with patch constant registers 16 and 17, and an output in register 16."""
    point = [2 | 1 << 2 | 0x24 << 4 | INPUT_DOMAIN_POINT << 12]
    constant = lambda n: [2 | 1 << 2 | 0xE4 << 4 | INPUT_PATCH_CONSTANT << 12 | 1 << 20, n]
    t = [4 << 16 | 5 << 4, 0]  # ds_5_0
    t += op(DCL_IN_CP, extra=3 << 11) + op(DCL_DOMAIN, extra=2 << 11)
    t += op(DCL_INPUT, [2 | 0x7 << 4 | INPUT_DOMAIN_POINT << 12])
    t += op(DCL_INPUT, cp_reg(INPUT_CONTROL_POINT, 3, 9))
    t += op(DCL_INPUT, [2 | 0xF << 4 | INPUT_PATCH_CONSTANT << 12 | 1 << 20, 16])
    t += op(DCL_INPUT, [2 | 0xF << 4 | INPUT_PATCH_CONSTANT << 12 | 1 << 20, 17])
    t += op(DCL_OUTPUT_SIV, o(0), [1]) + op(DCL_OUTPUT, o(1)) + op(DCL_OUTPUT, o(16))
    t += op(MAD, o(0), cp_reg(INPUT_CONTROL_POINT, 1, 9, swizzle="xyzw"), point, constant(16))
    t += op(MOV, o(1), constant(17))
    t += op(ADD, o(16), constant(16), cp_reg(INPUT_CONTROL_POINT, 2, 9, swizzle="wzyx"))
    t += op(RET)
    return container(t)


SHADERS["domain_high_constants"] = domain_shader()


def main():
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "build/synthetic-shaders")
    out.mkdir(parents=True, exist_ok=True)
    for name, data in SHADERS.items():
        (out / (f"{name}.dxbc" if name.startswith(("hull_", "domain_")) else f"pixel_{name}.dxbc")).write_bytes(data)
    print(f"{len(SHADERS)} shaders in {out}")


if __name__ == "__main__":
    main()
