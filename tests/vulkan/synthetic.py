#!/usr/bin/env python3
"""Writes small pixel shaders, as DXBC, for what the game's shaders don't reach with random inputs.

    python3 tests/vulkan/synthetic.py <out-dir>
    python3 tests/vulkan/test_shaders.py <out-dir>

The game's shaders exercise most conversions on random inputs (tests/vulkan/test_shaders.py over the extracted
shaders), but a few cases never show there: the game's `bfi` only inserts values that fit, its `oMask` comes from an
alpha dither that random inputs always discard, its coarse derivatives feed only that dither, and `lod`'s result is
used in ways that hide a swapped component. Each shader here puts one of those straight into its outputs, where the
comparison sees it. They are generated, not game data, so CI runs them.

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
ADD, FTOU, ITOF, LT, MOV, MOVC, MUL, RET = 0, 28, 43, 49, 54, 55, 56, 62
DCL_RESOURCE, DCL_SAMPLER, DCL_INPUT_PS, DCL_OUTPUT, DCL_TEMPS = 88, 90, 98, 101, 104
LOD = 108
DERIV_RTX_COARSE, DERIV_RTX_FINE, DERIV_RTY_COARSE, DERIV_RTY_FINE = 122, 123, 124, 125
F32TOF16, F16TOF32, UBFE, BFI = 130, 131, 138, 140
# operand types
TEMP, INPUT, OUTPUT, IMM32, SAMPLER, RESOURCE, COVERAGE = 0, 1, 2, 4, 6, 7, 15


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


def shader(code, inputs=(1,), outputs=(0,), temps=2, coverage=False, texture=False):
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
}


def main():
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "build/synthetic-shaders")
    out.mkdir(parents=True, exist_ok=True)
    for name, data in SHADERS.items():
        (out / f"pixel_{name}.dxbc").write_bytes(data)
    print(f"{len(SHADERS)} shaders in {out}")


if __name__ == "__main__":
    main()
