"""Hull and domain shaders in tests/vulkan/test_shaders.py: the harness shaders around them, their random inputs and
what the reference interpreter (tools/shaders/sm4.py) says they output, in shader_runner.cpp's row layout.

A hull shader runs as the control shader between tests/vulkan/tess_vertex.vert, which feeds it two patches of the
case's control points, and an evaluation shader written here that copies what it receives (tessellation levels,
patch constants, output control points) to a buffer. A domain shader runs as the evaluation shader behind a control
shader written here, which hands it one patch of the case's control points and constants and fixed tessellation
levels; a first draw with a capturing evaluation shader gives the domain points, in the order the second draw
evaluates the converted shader at.
"""
import hashlib
import subprocess
from pathlib import Path

import numpy as np

import sm4

HULL_ROWS = 3 + 32 + 32 * 32  # per patch: tessellated?, outer levels, inner levels, patch constants, control points
DOMAIN_ROWS = 34              # per domain point: its coordinate, the position, output registers 0..31
LAST_PATCH_LOCATION = 31      # patch constant register n is at location 31 - n (enhanced/gfx_vk/dxbc_spirv.cpp)
# the domain shader test's levels: edges of different lengths, so the points are not symmetric
DOMAIN_LEVELS = {"tri": ([2, 3, 4, 0], [3, 0]), "quad": ([2, 3, 4, 2], [3, 2]), "isoline": ([2, 3, 0, 0], [0, 0])}
RELEVANT = {"tri": (3, 1), "quad": (4, 2), "isoline": (2, 0)}  # outer and inner levels the domain uses

SPACING = {1: "equal_spacing", 3: "fractional_odd_spacing", 4: "fractional_even_spacing"}
DOMAIN = {"tri": "triangles", "quad": "quads", "isoline": "isolines"}


def compile_glsl(source: str, stage: str, work: Path) -> Path:
    """SPIR-V for a harness shader, cached by its text."""
    out = work / "harness" / (hashlib.sha1(source.encode()).hexdigest()[:16] + ".spv")
    if not out.exists():
        out.parent.mkdir(parents=True, exist_ok=True)
        src = out.with_suffix("." + stage)
        src.write_text(source)
        subprocess.run(["glslangValidator", "-V", "--quiet", "--target-env", "vulkan1.3", src, "-o", out], check=True)
    return out


def hull_evaluation(sh: sm4.Shader) -> str:
    """The evaluation shader behind a hull shader: the tessellator setup the hull shader declares, and every
    invocation writes its patch's levels, constants and control points (all the same values) to the results."""
    layout = [DOMAIN[sh.domain], SPACING[sh.partitioning]]
    if sh.output_primitive in (3, 4):
        layout.append("cw" if sh.output_primitive == 3 else "ccw")
    elif sh.output_primitive == 1:
        layout.append("point_mode")
    lines = ["#version 450", f"layout({', '.join(layout)}) in;"]
    for r in sorted(sh.cp_output_regs):
        lines.append(f"layout(location = {r}) in vec4 cp{r}[];")
    for r in sorted(sh.patch_regs):
        lines.append(f"layout(location = {LAST_PATCH_LOCATION - r}) patch in vec4 pc{r};")
    lines += ["layout(set = 2, binding = 2, std430) buffer Results { vec4 rows[]; } results;",
              "void main()", "{",
              f"\tconst uint base = uint(gl_PrimitiveID) * {HULL_ROWS}u;",
              "\tresults.rows[base] = vec4(1, 0, 0, 0);",
              "\tresults.rows[base + 1] = vec4(gl_TessLevelOuter[0], gl_TessLevelOuter[1], gl_TessLevelOuter[2], "
              "gl_TessLevelOuter[3]);",
              "\tresults.rows[base + 2] = vec4(gl_TessLevelInner[0], gl_TessLevelInner[1], 0, 0);"]
    for r in sorted(sh.patch_regs):
        lines.append(f"\tresults.rows[base + {3 + r}u] = pc{r};")
    for r in sorted(sh.cp_output_regs):
        lines.append(f"\tfor (uint c = 0; c < {sh.cp_outputs}u; ++c) results.rows[base + {35 + r}u + 32u * c] = cp{r}[c];")
    return "\n".join(lines + ["}", ""])


def domain_control(sh: sm4.Shader) -> str:
    """The control shader in front of a domain shader: patch 0 of the case, the fixed levels."""
    outer, inner = DOMAIN_LEVELS[sh.domain]
    lines = ["#version 450", f"layout(vertices = {sh.cp_inputs}) out;",
             "layout(set = 2, binding = 1, std430) readonly buffer Tess { vec4 controlPoints[2][32][16]; "
             "vec4 patchConstants[2][32]; } t;"]
    for r in sorted(sh.cp_input_regs):
        lines.append(f"layout(location = {r}) out vec4 cp{r}[];")
    for r in sorted(sh.patch_regs):
        lines.append(f"layout(location = {LAST_PATCH_LOCATION - r}) patch out vec4 pc{r};")
    lines += ["void main()", "{"]
    for r in sorted(sh.cp_input_regs):
        lines.append(f"\tcp{r}[gl_InvocationID] = t.controlPoints[0][gl_InvocationID][{r}];")
    lines += ["\tif (gl_InvocationID == 0)", "\t{"]
    for r in sorted(sh.patch_regs):
        lines.append(f"\t\tpc{r} = t.patchConstants[0][{r}];")
    lines += [f"\t\tgl_TessLevelOuter[{k}] = {v}.0;" for k, v in enumerate(outer)]
    lines += [f"\t\tgl_TessLevelInner[{k}] = {v}.0;" for k, v in enumerate(inner)]
    return "\n".join(lines + ["\t}", "}", ""])


def domain_coordinates(sh: sm4.Shader) -> str:
    """Captures each domain point (location 0) with the tessellator setup the runner gives the domain shader."""
    return "\n".join(["#version 450", f"layout({DOMAIN[sh.domain]}, equal_spacing, cw, point_mode) in;",
                      "layout(location = 0) out vec4 coord;", "void main()", "{",
                      "\tcoord = vec4(gl_TessCoord, 0);", "}", ""])


def harness(sh: sm4.Shader, work: Path) -> list[Path]:
    vertex = compile_glsl((Path(__file__).parent / "tess_vertex.vert").read_text(), "vert", work)
    if sh.stage == "hs":
        return [vertex, compile_glsl(hull_evaluation(sh), "tese", work), Path()]
    return [vertex, compile_glsl(domain_control(sh), "tesc", work), compile_glsl(domain_coordinates(sh), "tese", work)]


def make_inputs(rng, seed, sh, values):
    """Control points [2, 32, 16, 4] and patch constants [2, 32, 4] in the same ranges as the case's input registers
    (values: what test_shaders.make_inputs gave them; only the ranges matter), and raw buffer words [4, 64].

    Runs 1 and 3 give the control point registers the kind of value the game does, by their signature: a clip-space
    position (a name with CLIP: x and y inside the frustum, z and w positive) and small whole numbers in integer
    registers (instance ids, flags). With random bits there instead, the hull shaders cull every patch (a nonzero flag
    zeroes an edge's factor), and nothing past the culling test would ever be compared."""
    low, high = float(values.min()), float(values.max())
    cp = rng.random((2, 32, 16, 4), dtype=np.float32)
    pc = rng.random((2, 32, 4), dtype=np.float32)
    if low < 0:
        cp, pc = cp * 2 - 1, pc * 2 - 1
        cp[..., 3] = np.abs(cp[..., 3]) + 0.25
    else:
        cp, pc = low + cp * (high - low), low + pc * (high - low)
    cp, pc = cp.astype(np.float32), pc.astype(np.float32)
    raw = rng.integers(0, 2 ** 32, size=(4, 64), dtype=np.uint64).astype(np.uint32)
    if seed % 2:
        bits = cp.view(np.uint32)
        for e in sh.inputs:
            r = e["register"]
            if r >= 16:
                continue
            if "CLIP" in e["name"]:
                cp[:, :, r, :2] = rng.random((2, 32, 2), dtype=np.float32) * 0.6 - 0.3
                cp[:, :, r, 2:] = rng.random((2, 32, 2), dtype=np.float32) * 0.5 + 0.5
            elif e["component_type"] == 1:
                for c in range(4):
                    if e["mask"] >> c & 1:
                        bits[:, :, r, c] = rng.integers(0, 2, size=(2, 32))
    return cp, pc, raw


def hull(sh, consts, tex, cp, pc, raw, function_error=0.0, arithmetic_error=0.0, variant=0):
    """The reference's rows for both patches (shader_runner.cpp's layout), and which components to compare."""
    values = np.zeros((2 * HULL_ROWS, 4), dtype=np.float32)
    mask = np.zeros((2 * HULL_ROWS, 4), dtype=bool)
    raws = {r: raw[r] for r in sh.raw_buffers}
    outer_n, inner_n = RELEVANT[sh.domain]
    for patch in range(2):
        base = patch * HULL_ROWS
        cp_in = {r: np.ascontiguousarray(cp[patch, :sh.cp_inputs, r]).view(np.uint32) for r in range(16)}
        kw = dict(function_error=function_error, arithmetic_error=arithmetic_error, variant=variant)
        cp_phase = [p for p in sh.phases if p.kind == "cp"]
        if cp_phase:
            run = sm4.Interpreter(sh, sh.cp_outputs, phase=cp_phase[0], **kw).run(
                {}, consts, tex, {"cp_in": cp_in, "primitive": patch, "raw": raws})
            cp_out = {r: run.outputs[r] for r in run.outputs}
            cp_written = dict(run.written)
        else:
            cp_out = {r: cp_in[r] for r in sh.cp_output_regs}
            cp_written = {r: 0xF for r in sh.cp_output_regs}
        patch_regs, patch_written, factors = {}, {}, {}
        for ph in sh.phases:
            if ph.kind == "cp":
                continue
            for instance in range(ph.instances):
                run = sm4.Interpreter(sh, 1, phase=ph, **kw).run(
                    {}, consts, tex, {"cp_in": cp_in, "cp_out": cp_out, "primitive": patch, "instance": instance,
                                      "patch": patch_regs, "raw": raws})
                for r, m in run.written.items():
                    cur = patch_regs.setdefault(r, np.full(4, 0x7FC00000, dtype=np.uint32))
                    for c in range(4):
                        if m >> c & 1:
                            cur[c] = run.outputs[r][0, c]
                    patch_written[r] = patch_written.get(r, 0) | m
            for reg, comp, name in ph.factors:
                factors[sm4.FACTOR_NAMES[name]] = (reg, comp)
        # the levels the evaluation shader sees: clamped to the declared maximum (a NaN stays a NaN)
        levels = {}
        for (kind, k), (reg, comp) in factors.items():
            f = patch_regs.get(reg, np.full(4, 0x7FC00000, dtype=np.uint32))[comp:comp + 1].view(np.float32)[0]
            levels[(kind, k)] = np.float32(sh.max_tess_factor) if f > sh.max_tess_factor else f
        outer = [levels.get(("outer", k), np.float32(np.nan)) for k in range(outer_n)]
        culled = not all(f > 0 for f in outer)
        mask[base, 0] = True
        values[base, 0] = 0 if culled else 1
        for (kind, k), f in levels.items():
            row = base + (1 if kind == "outer" else 2)
            if k < (outer_n if kind == "outer" else inner_n):
                values[row, k], mask[row, k] = f, True
        for r, m in patch_written.items():
            if r in sh.patch_regs:
                values[base + 3 + r] = patch_regs[r].view(np.float32)
                mask[base + 3 + r] = [bool(m >> c & 1) for c in range(4)]
        for r, m in cp_written.items():
            for c in range(sh.cp_outputs):
                row = base + 35 + r + 32 * c
                values[row] = cp_out[r][c].view(np.float32)
                mask[row] = [bool(m >> k & 1) for k in range(4)]
        if culled:
            # nothing reaches the evaluation shader: what the patch writes is not seen on this run (undefined, so not
            # compared, but still written: a shader whose patches are culled in every run stays undecided)
            values[base + 1:base + HULL_ROWS] = np.nan
    return values, mask


def edge_points(domain_name, points):
    """The tessellation level order Direct3D gives its factors (SV_TessFactor: the u = 0 edge first, then v = 0, then
    w = 0 or u = 1, v = 1) is the converter's TessLevelOuter order. On the device's own domain points: the edge
    where the k-th coordinate condition holds must have DOMAIN_LEVELS' outer level k + 1 points. A message when not."""
    outer = DOMAIN_LEVELS[domain_name][0]
    if domain_name == "tri":
        edges = [points[:, 0] == 0, points[:, 1] == 0, points[:, 2] == 0]
    elif domain_name == "quad":
        edges = [points[:, 0] == 0, points[:, 1] == 0, points[:, 0] == 1, points[:, 1] == 1]
    else:
        return None
    for k, on_edge in enumerate(edges):
        if int(on_edge.sum()) != outer[k] + 1:
            return (f"{domain_name} edge {k} has {int(on_edge.sum())} points, its level is {outer[k]}: the device orders "
                    "the outer tessellation levels differently from Direct3D's factors")
    return None


def domain(sh, consts, tex, cp, pc, raw, points, function_error=0.0, arithmetic_error=0.0, variant=0):
    """The reference's rows for the domain points the device evaluated (points: float32 [n, 3])."""
    n = len(points)
    values = np.zeros((n * DOMAIN_ROWS, 4), dtype=np.float32)
    mask = np.zeros((n * DOMAIN_ROWS, 4), dtype=bool)
    if not n:
        return values, mask
    cp_in = {r: np.ascontiguousarray(cp[0, :sh.cp_inputs, r]).view(np.uint32) for r in range(16)}
    patch = {r: np.ascontiguousarray(pc[0, r]).view(np.uint32) for r in range(32)}
    run = sm4.Interpreter(sh, n, function_error, arithmetic_error, variant).run(
        {}, consts, tex, {"cp_in": cp_in, "patch": patch, "domain": points, "primitive": 0,
                          "raw": {r: raw[r] for r in sh.raw_buffers}})
    for reg, out in run.outputs.items():
        row = 1 if sh.output_decls[reg]["position"] else 2 + reg
        for k in range(n):
            values[k * DOMAIN_ROWS + row] = out[k].view(np.float32)
            mask[k * DOMAIN_ROWS + row] = [bool(run.written[reg] >> c & 1) for c in range(4)]
    return values, mask
