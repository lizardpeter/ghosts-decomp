#!/usr/bin/env python3
"""Writes the DXBC shaders tests/vulkan/test_engine.cpp draws with, as a C++ header.

    python3 tests/vulkan/engine_shaders.py <out.h>

The engine hands the renderer shader model 5 bytecode, so the engine-level test does too: a vertex shader that
passes a position and a color through (with an input signature, which an input layout is matched against), and a
pixel shader that multiplies the color by the first row of constant buffer 0 and adds the texture in slot 0 sampled
at the color's xy. They are generated from the token format (tests/vulkan/synthetic.py's helpers), not game data.

The tessellation mode draws through all four graphics stages, the way the game's subdivision and displacement draws
do: a vertex shader passing its position through, a hull shader (three control points, triangle domain, integer
partitioning, output triangle_cw or triangle_ccw) copying the control points and taking every tessellation factor
from its constant buffer 0, a domain shader placing the point by its domain coordinate (cp0 * u + cp1 * v + cp2 * w,
plus an offset from its own constant buffer 0) and passing the coordinate on as a colour, and a pixel shader writing
that colour.

The depth mode's pixel shaders write white and a depth from constant buffer 0's x: to oDepth, oDepthGE or oDepthLE
(the game's motion blur depth masks write oDepth, its SMAA edge detection oDepthLE).

The targets mode also has a pixel shader that discards when constant buffer 0's y isn't 0, and a vertex shader whose
colour's red is SV_InstanceID: both need a Vulkan feature the device must turn on.
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from synthetic import (DCL_INPUT_PS, DCL_OUTPUT, DCL_RESOURCE, DCL_SAMPLER, DCL_TEMPS, MOV, MUL, MAD, ADD, RET,  # noqa: E402
                       HS_DECLS, HS_CONTROL_POINT_PHASE, HS_FORK_PHASE, DCL_IN_CP, DCL_OUT_CP, DCL_DOMAIN,
                       DCL_PARTITIONING, DCL_PRIMITIVE, DCL_MAX_FACTOR, OUTPUT_CONTROL_POINT_ID, cp_reg, imm, scalar,
                       INPUT, OUTPUT, RESOURCE, SAMPLER, TEMP, op, reg, o, r, rs, v)

DCL_CONSTANT_BUFFER, DCL_INPUT, DCL_OUTPUT_SIV, SAMPLE = 89, 95, 103, 69
CONSTANT_BUFFER = 8
CB_DECL = [2 | 0 << 2 | 0xE4 << 4 | CONSTANT_BUFFER << 12 | 2 << 20, 0, 1]  # cb0[1]
SV_POSITION, SV_INSTANCE_ID = 1, 8
DCL_INPUT_SGV, UTOF, DISCARD = 96, 86, 13


def cb(slot, row, swizzle="xyzw"):
    sel = sum("xyzw".index(c) << (2 * k) for k, c in enumerate(swizzle))
    return [2 | 1 << 2 | sel << 4 | CONSTANT_BUFFER << 12 | 2 << 20, slot, row]


def signature(fourcc, elements):
    """An ISGN/OSGN chunk: (name, semantic index, system value, register, mask)."""
    head = struct.pack("<II", len(elements), 8)
    names = b""
    entries = b""
    base = 8 + 24 * len(elements)
    for name, index, system, register, mask in elements:
        entries += struct.pack("<IIIIIBBH", base + len(names), index, system, 3, register, mask, mask, 0)
        names += name.encode() + b"\0"
    while len(names) % 4:
        names += b"\0"
    data = head + entries + names
    return fourcc + struct.pack("<I", len(data)) + data


def container(program, tokens, chunks=()):
    tokens = [program << 16 | 5 << 4 | 0, 0, *tokens, *op(RET)]
    tokens[1] = len(tokens)
    shex = struct.pack(f"<{len(tokens)}I", *tokens)
    parts = [b"SHEX" + struct.pack("<I", len(shex)) + shex, *chunks]
    header_size = 32 + 4 * len(parts)
    offsets = []
    at = header_size
    for p in parts:
        offsets.append(at)
        at += len(p)
    header = b"DXBC" + bytes(16) + struct.pack("<III", 1, at, len(parts)) + struct.pack(f"<{len(parts)}I", *offsets)
    return header + b"".join(parts)


def vertex_shader():
    decls = (op(DCL_INPUT, reg(INPUT, 0)) + op(DCL_INPUT, reg(INPUT, 1))
             + op(DCL_OUTPUT_SIV, reg(OUTPUT, 0), [SV_POSITION]) + op(DCL_OUTPUT, o(1)))
    code = op(MOV, o(0), v(0)) + op(MOV, o(1), v(1))
    isgn = signature(b"ISGN", [("POSITION", 0, 0, 0, 0xF), ("COLOR", 0, 0, 1, 0xF)])
    osgn = signature(b"OSGN", [("SV_Position", 0, SV_POSITION, 0, 0xF), ("COLOR", 0, 0, 1, 0xF)])
    return container(1, decls + code, (isgn, osgn))


def instance_vertex_shader():
    decls = (op(DCL_INPUT, reg(INPUT, 0)) + op(DCL_INPUT, reg(INPUT, 1))
             + op(DCL_INPUT_SGV, reg(INPUT, 2, 1), [SV_INSTANCE_ID])
             + op(DCL_OUTPUT_SIV, reg(OUTPUT, 0), [SV_POSITION]) + op(DCL_OUTPUT, o(1)))
    code = op(MOV, o(0), v(0)) + op(MOV, o(1, 0xE), v(1)) + op(UTOF, o(1, 1), v(2, "xxxx"))
    isgn = signature(b"ISGN", [("POSITION", 0, 0, 0, 0xF), ("COLOR", 0, 0, 1, 0xF),
                               ("SV_InstanceID", 0, SV_INSTANCE_ID, 2, 1)])
    osgn = signature(b"OSGN", [("SV_Position", 0, SV_POSITION, 0, 0xF), ("COLOR", 0, 0, 1, 0xF)])
    return container(1, decls + code, (isgn, osgn))


def discard_pixel_shader():
    decls = op(DCL_CONSTANT_BUFFER, CB_DECL) + op(DCL_INPUT_PS, reg(INPUT, 1), extra=2 << 11) + op(DCL_OUTPUT, o(0))
    code = op(DISCARD, cb(0, 0, "yyyy"), extra=1 << 18) + op(MOV, o(0), v(1))
    return container(0, decls + code, [signature(b"OSGN", [("SV_TARGET", 0, 0, 0, 0xF)])])


def pixel_shader(dimension=3):
    """cb0[0] * the vertex colour + t0 (a 2D texture; dimension 6: a cube) at the colour's coordinates."""
    decls = (op(DCL_CONSTANT_BUFFER, [2 | 0 << 2 | 0xE4 << 4 | CONSTANT_BUFFER << 12 | 2 << 20, 0, 1])
             + op(DCL_SAMPLER, [0 | SAMPLER << 12 | 1 << 20, 0])
             + op(DCL_RESOURCE, [0 | RESOURCE << 12 | 1 << 20, 0], [0x5555], extra=dimension << 11)  # float4
             + op(DCL_INPUT_PS, reg(INPUT, 1), extra=2 << 11)  # linear
             + op(DCL_OUTPUT, o(0)) + op(DCL_TEMPS, [2]))
    texture = [2 | 1 << 2 | 0xE4 << 4 | RESOURCE << 12 | 1 << 20, 0]
    sampler = [0 | SAMPLER << 12 | 1 << 20, 0]
    code = (op(MUL, r(0), v(1), cb(0, 0)) + op(SAMPLE, r(1), v(1, "xyzx"), texture, sampler)
            + op(ADD, o(0), rs(0), rs(1)))
    return container(0, decls + code, [signature(b"OSGN", [("SV_TARGET", 0, 0, 0, 0xF)])])


INPUT_CONTROL_POINT, INPUT_DOMAIN_POINT, OUTPUT_CONTROL_POINT = 25, 28, 26


def tess_vertex_shader():
    decls = op(DCL_INPUT, reg(INPUT, 0)) + op(DCL_OUTPUT, o(0))
    isgn = signature(b"ISGN", [("POSITION", 0, 0, 0, 0xF)])
    osgn = signature(b"OSGN", [("CONTROLPOINT", 0, 0, 0, 0xF)])
    return container(1, decls + op(MOV, o(0), v(0)), (isgn, osgn))


def plain_vertex_shader():
    """The same triangle without tessellation (the culling control): white."""
    decls = op(DCL_INPUT, reg(INPUT, 0)) + op(DCL_OUTPUT_SIV, o(0), [SV_POSITION]) + op(DCL_OUTPUT, o(1))
    code = op(MOV, o(0), v(0)) + op(MOV, o(1), imm(1.0, 1.0, 1.0, 1.0))
    isgn = signature(b"ISGN", [("POSITION", 0, 0, 0, 0xF)])
    return container(1, decls + code, (isgn,))


def tess_hull_shader(ccw):
    t = op(HS_DECLS)
    t += op(DCL_IN_CP, extra=3 << 11) + op(DCL_OUT_CP, extra=3 << 11)
    t += op(DCL_DOMAIN, extra=2 << 11) + op(DCL_PARTITIONING, extra=1 << 11)  # triangle, integer
    t += op(DCL_PRIMITIVE, extra=(4 if ccw else 3) << 11)                     # triangle_ccw / triangle_cw
    t += [DCL_MAX_FACTOR | 2 << 24, struct.unpack("<I", struct.pack("<f", 64.0))[0]]
    t += op(DCL_CONSTANT_BUFFER, CB_DECL)
    t += op(HS_CONTROL_POINT_PHASE)
    t += op(DCL_INPUT, scalar(OUTPUT_CONTROL_POINT_ID))
    t += op(DCL_INPUT, cp_reg(INPUT, 3, 0))
    t += op(DCL_OUTPUT, o(0))
    t += op(DCL_TEMPS, [1])
    t += op(MOV, r(0, 1), scalar(OUTPUT_CONTROL_POINT_ID))
    t += op(MOV, o(0), cp_reg(INPUT, 0, 0, swizzle="xyzw", relative=0))
    t += op(RET)
    t += op(HS_FORK_PHASE)
    for k, name in enumerate((17, 18, 19, 20)):  # the three edge factors, the inside factor
        t += op(DCL_OUTPUT_SIV, o(k, 1), [name])
    for k in range(4):
        t += op(MOV, o(k, 1), cb(0, 0, "xxxx"))
    return container(3, t)


def tess_domain_shader():
    domain = [2 | 1 << 2 | 0x24 << 4 | INPUT_DOMAIN_POINT << 12 | 0 << 20]  # vDomain.xyzx
    point = lambda c: [2 | 1 << 2 | ("xyz".index(c) * 0x55) << 4 | INPUT_DOMAIN_POINT << 12 | 0 << 20]
    decls = (op(DCL_IN_CP, extra=3 << 11) + op(DCL_DOMAIN, extra=2 << 11) + op(DCL_CONSTANT_BUFFER, CB_DECL)
             + op(DCL_INPUT, [2 | 0 << 2 | 0x7 << 4 | INPUT_DOMAIN_POINT << 12 | 0 << 20])
             + op(DCL_INPUT, cp_reg(INPUT_CONTROL_POINT, 3, 0))
             + op(DCL_OUTPUT_SIV, o(0), [SV_POSITION]) + op(DCL_OUTPUT, o(1)) + op(DCL_TEMPS, [1]))
    cp = lambda i: cp_reg(INPUT_CONTROL_POINT, i, 0, swizzle="xyzw")
    code = (op(MUL, r(0), cp(0), point("x")) + op(MAD, r(0), cp(1), point("y"), rs(0))
            + op(MAD, r(0), cp(2), point("z"), rs(0)) + op(ADD, o(0), rs(0), cb(0, 0))
            + op(MOV, o(1, 0x7), domain) + op(MOV, o(1, 0x8), imm(1.0, 1.0, 1.0, 1.0)))
    return container(4, decls + code)


def tess_pixel_shader():
    decls = op(DCL_INPUT_PS, reg(INPUT, 1), extra=2 << 11) + op(DCL_OUTPUT, o(0))
    return container(0, decls + op(MOV, o(0), v(1)))


OUTPUT_DEPTH, OUTPUT_DEPTH_GREATER_EQUAL, OUTPUT_DEPTH_LESS_EQUAL = 12, 38, 39


def depth_pixel_shader(kind):
    depth = [1 | kind << 12]  # one component, no index
    decls = op(DCL_CONSTANT_BUFFER, CB_DECL) + op(DCL_OUTPUT, o(0)) + op(DCL_OUTPUT, depth)
    return container(0, decls + op(MOV, o(0), imm(1.0, 1.0, 1.0, 1.0)) + op(MOV, depth, cb(0, 0, "xxxx")))


def array(name, data):
    words = ", ".join(f"0x{b:02x}" for b in data)
    return f"static const unsigned char {name}[{len(data)}] = {{{words}}};\n"


def main():
    out = Path(sys.argv[1])
    out.write_text("// generated by tests/vulkan/engine_shaders.py\n"
                   + array("engineVertexShader", vertex_shader()) + array("enginePixelShader", pixel_shader())
                   + array("cubePixelShader", pixel_shader(6))
                   + array("instanceVertexShader", instance_vertex_shader())
                   + array("discardPixelShader", discard_pixel_shader())
                   + array("tessVertexShader", tess_vertex_shader()) + array("plainVertexShader", plain_vertex_shader())
                   + array("tessHullShaderCw", tess_hull_shader(False))
                   + array("tessHullShaderCcw", tess_hull_shader(True))
                   + array("tessDomainShader", tess_domain_shader()) + array("tessPixelShader", tess_pixel_shader())
                   + array("depthPixelShader", depth_pixel_shader(OUTPUT_DEPTH))
                   + array("depthGreaterPixelShader", depth_pixel_shader(OUTPUT_DEPTH_GREATER_EQUAL))
                   + array("depthLessPixelShader", depth_pixel_shader(OUTPUT_DEPTH_LESS_EQUAL)))


if __name__ == "__main__":
    main()
