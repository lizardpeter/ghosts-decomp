#!/usr/bin/env python3
"""The Vulkan renderer's shaders against Direct3D's semantics, on every shader of the given zones.

    python3 tests/vulkan/test_shaders.py <dxbc-dir> [--work DIR] [--limit N] [--seeds N]

<dxbc-dir> holds the shaders tools/shaders/extract.py took out of the zones (game data, .work/shaders), or the ones
tests/vulkan/synthetic.py writes (CI). For each one:

1. enhanced/gfx_vk/dxbc_spirv.cpp compiles it and spirv-val accepts the module for Vulkan 1.3;
2. it runs on a Vulkan device (tests/vulkan/shader_runner.cpp; lavapipe in CI) with random constants, inputs and
   texture colours, and tools/shaders/sm4.py (the reference interpreter, written from the Direct3D specification)
   runs the bytecode on the same values. Every output component the shader writes must agree: bit for bit when the
   bits aren't a float the device could round differently, otherwise within the tolerance below.

Where the reference's own result is a NaN or an infinity that moves (log2 of a negative random colour and the like:
an infinity every run agrees on, 2 / 0, is compared), or swings
with the last bits of a logarithm (see FUNCTION_ERROR below), or depends on a choice Direct3D leaves to the
implementation (the reference runs once more making the other choice: sm4.Interpreter's variant), the component is
skipped for that run; every output component a shader writes must be compared in at least one run, or the shader is
"undecided". The runs use different input ranges (make_inputs) so that few results are undefined in all of them. A
run whose loop doesn't end on its inputs (the reference gives up) is not run on the device either.

Fails if any shader doesn't compile, validate or agree, or is undecided without being listed in
tests/vulkan/undecided.txt.
"""
import argparse
import hashlib
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "shaders"))
import sm4  # noqa: E402
import tessellation  # noqa: E402

SENTINEL = np.float32(-12345.0)
# No device rounds log2, exp2, sin, cos, rsq and sqrt exactly, and one may fuse or reorder mad, dot and div. What that
# does to a shader's result depends on the shader: specular code raises to powers up to 8192. So the reference runs
# three times, exactly and with those results pushed up and down by the errors below, and the device must be inside
# the span of the three, widened by MARGIN on each side, plus REL / ABS. A component whose span is wider than
# ILL_CONDITIONED of its value says nothing either way on those inputs and is skipped like a non-finite one.
FUNCTION_ERROR, ARITHMETIC_ERROR = 1e-5, 3e-7
MARGIN, REL, ABS = 4.0, 2e-5, 2e-6
ILL_CONDITIONED = 0.02


def build(work: Path):
    work.mkdir(parents=True, exist_ok=True)
    common = ["-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-ffp-contract=off", f"-I{ROOT / 'enhanced' / 'include'}"]
    compiler = ROOT / "enhanced" / "gfx_vk" / "dxbc_spirv.cpp"
    subprocess.run(["clang++", *common, ROOT / "tests" / "vulkan" / "dxbc_spirv_tool.cpp", compiler, "-o", work / "dxbc_spirv_tool"], check=True)
    subprocess.run(["clang++", *common, ROOT / "tests" / "vulkan" / "shader_runner.cpp", compiler, "-lvulkan", "-o", work / "shader_runner"], check=True)
    subprocess.run(["glslangValidator", "-V", "--quiet", ROOT / "tests" / "vulkan" / "passthrough.vert", "-o", work / "passthrough.spv"], check=True)


def make_inputs(rng, seed, buffers):
    """Random values; constants: {cb register: [rows, 4]} for the buffers the shader declares ({register: rows}).
    Run 0: constants mostly in [0, 1) with some signed rows, inputs signed. Runs 1, 2: everything positive, in
    [0.05, 1) and then [0.3, 0.7), where logarithms and square roots of differences are mostly defined. Run 3: inputs
    signed, constants whole numbers 1..3 (light counts and loop bounds).
    inputs [3, 16, 4]: the input registers' values, then (pixel shaders) how much each changes per pixel in x and in y,
    so that derivatives, coarse and fine, are not all 0. Values are multiples of 1 / 1024 and changes k / 256,
    |k| <= 4: every interpolated value is then exact on any device (see passthrough.vert)."""
    textures = rng.random((32, 4), dtype=np.float32)
    constants = {}
    if seed % 3 == 0:
        for reg, rows in sorted(buffers.items()):
            c = rng.random((rows, 4), dtype=np.float32)
            signed = rng.random((rows, 1)) < 0.3
            constants[reg] = np.where(signed, c * 2 - 1, c).astype(np.float32)
            if seed:  # run 3: whole numbers 1..3, which counts and loop bounds kept in constants need
                constants[reg] = (1 + np.floor(rng.random((rows, 4), dtype=np.float32) * 3)).astype(np.float32)
        inputs = (rng.random((16, 4), dtype=np.float32) * 2 - 1).astype(np.float32)
        inputs[:, 3] = np.abs(inputs[:, 3]) + 0.25  # w components away from zero
        return constants, with_gradients(rng, inputs), textures
    low, high = (0.05, 1.0) if seed % 3 == 1 else (0.3, 0.7)
    for reg, rows in sorted(buffers.items()):
        constants[reg] = (low + rng.random((rows, 4), dtype=np.float32) * (high - low)).astype(np.float32)
    inputs = (low + rng.random((16, 4), dtype=np.float32) * (high - low)).astype(np.float32)
    textures = (low + textures * (high - low)).astype(np.float32)
    return constants, with_gradients(rng, inputs), textures


def with_gradients(rng, values):
    values = np.round(values * 1024) / 1024
    gradients = rng.integers(-4, 5, size=(2, 16, 4)) / 256
    return np.concatenate([values[None], gradients]).astype(np.float32)


def shader_seed(f):
    """The extracted shaders are named <stage>_<sha1>; tests/vulkan/synthetic.py's by what they test."""
    tail = f.stem.split("_", 1)[1]
    try:
        return int(tail, 16)
    except ValueError:
        return int(hashlib.sha1(tail.encode()).hexdigest(), 16)


def case_bytes(path, constants, inputs, textures, tess=None, harness=()):
    """One case as shader_runner reads it (tess: a hull or domain shader's control points, patch constants and raw
    buffer words; harness: its harness modules)."""
    mask = sum(1 << r for r in constants)
    parts = [struct.pack("<I", len(path)), path, struct.pack("<I", mask)]
    for reg in sorted(constants):
        parts += [struct.pack("<I", len(constants[reg])), constants[reg].tobytes()]
    parts += [inputs.tobytes(), textures.tobytes(), struct.pack("<I", 1 if tess else 0)]
    if tess:
        cp, pc, raw = tess
        parts += [cp.tobytes(), pc.tobytes(), raw.tobytes()]
        for h in harness:
            b = str(h.resolve()).encode() if str(h) != "." else b""
            parts += [struct.pack("<I", len(b)), b]
    return b"".join(parts)


def read_results(path):
    """shader_runner's results: per case (status, float32 [rows, 4])."""
    data, out, at = path.read_bytes(), [], 0
    while at < len(data):
        status, rows = struct.unpack_from("<II", data, at)
        at += 8
        out.append((status, np.frombuffer(data, dtype=np.float32, count=rows * 4, offset=at).reshape(rows, 4)))
        at += rows * 16
    return out


def component_key(stage, row):
    """What a result row is, across runs and lanes: the output register (and component), not the pixel, patch or
    domain point it was for."""
    if stage == "ps":
        return row // 4
    if stage == "hs":
        return row % tessellation.HULL_ROWS
    if stage == "ds":
        return row % tessellation.DOMAIN_ROWS
    return row


def expected(shader, constants, inputs, textures, function_error=0.0, arithmetic_error=0.0, variant=0):
    """(values [32, 4] float32 as the runner lays them out, compare mask [32, 4] bool)."""
    values = np.zeros((32, 4), dtype=np.float32)
    mask = np.zeros((32, 4), dtype=bool)
    consts = {r: constants[r] for r in shader.constant_buffers}  # out-of-range rows read 0
    tex = {r: textures[r] for r in shader.textures}
    # raw buffers: the textures' words, half each by turns (shader_runner.cpp fills them the same)
    plain_raw = np.ascontiguousarray(textures).view(np.uint32).reshape(2, 64)
    state = {"raw": {r: plain_raw[r % 2] for r in shader.raw_buffers}}
    if shader.stage == "ps":
        ins = {}
        for reg, decl in shader.input_decls.items():
            if decl["position"]:
                ins[reg] = np.array([[x + 0.5, y + 0.5, 0.5, 2.0] for y in (0, 1) for x in (0, 1)], dtype=np.float32)
            elif decl["interpolation"] == 1:  # constant: the first vertex's value, at pixel (0, 0)
                ins[reg] = np.tile(inputs[0][reg], (4, 1))
            else:  # at the pixel centres; exact (with_gradients)
                ins[reg] = np.array([inputs[0][reg] + inputs[1][reg] * (x + 0.5) + inputs[2][reg] * (y + 0.5)
                                     for y in (0, 1) for x in (0, 1)], dtype=np.float32)
        run = sm4.Interpreter(shader, 4, function_error, arithmetic_error, variant).run(ins, consts, tex, state)
        for reg, out in run.outputs.items():
            for pixel in range(4):
                row = reg * 4 + pixel
                if run.discarded[pixel]:
                    values[row] = SENTINEL
                    mask[row] = True
                else:
                    values[row] = out[pixel].view(np.float32)
                    mask[row] = [bool(run.written[reg] >> c & 1) for c in range(4)]
    else:
        types = {e["register"]: e["component_type"] for e in shader.inputs}
        ins = {}
        for reg in shader.input_decls:
            raw = inputs[0][reg].reshape(1, 4)
            ins[reg] = raw if types.get(reg, 3) == 3 else raw.view(np.uint32)  # integer attributes: the same bits
        run = sm4.Interpreter(shader, 1, function_error, arithmetic_error, variant).run(ins, consts, tex, state)
        for reg, out in run.outputs.items():
            row = 0 if shader.output_decls[reg]["position"] else 1 + reg
            values[row] = out[0].view(np.float32)
            mask[row] = [bool(run.written[reg] >> c & 1) for c in range(4)]
    return values, mask


def make_reference(sh, constants, inputs, textures, tess):
    """reference(function_error, arithmetic_error, variant[, points]) -> (values, mask) in the runner's rows."""
    consts = {r: constants[r] for r in sh.constant_buffers}
    tex = {r: textures[r] for r in sh.textures}
    if sh.stage == "hs":
        return lambda fe, ae, v: tessellation.hull(sh, consts, tex, *tess, fe, ae, v)
    if sh.stage == "ds":
        return lambda fe, ae, v, points: tessellation.domain(sh, consts, tex, *tess, points, fe, ae, v)
    return lambda fe, ae, v: expected(sh, constants, inputs, textures, fe, ae, v)


def agree(got, want, low, high, runs):
    """The device's component against the exact reference value and the span of the perturbed runs (runs: the
    component in the exact and the perturbed runs)."""
    if got.view(np.uint32) == want.view(np.uint32):
        return True
    # Bit patterns that are not ordinary floats (integers, masks, denormals) must match exactly, unless the perturbed
    # runs show they come from inexact float arithmetic (f32tof16 of a logarithm, a packed colour): then the device's
    # bits must be among the integers the runs span.
    if abs(float(want)) < 1e-30 and want.view(np.uint32) != 0 or abs(float(got)) < 1e-30 and got.view(np.uint32) != 0:
        bits = [int(x.view(np.uint32)) for x in runs]
        return min(bits) < max(bits) and min(bits) <= int(got.view(np.uint32)) <= max(bits)
    if not np.isfinite(got):
        return False
    span = float(high) - float(low)
    slack = MARGIN * span + max(ABS, REL * abs(float(want)))
    return float(low) - slack <= float(got) <= float(high) + slack


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dxbc", type=Path)
    ap.add_argument("--work", type=Path, default=ROOT / "build" / "vulkan-shaders")
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--seeds", type=int, default=4)
    ap.add_argument("--only", default="", help="comma-separated shader file stems")
    args = ap.parse_args()
    build(args.work)
    files = sorted(args.dxbc.glob("*.dxbc"))
    if args.only:
        files = [f for f in files if f.stem in args.only.split(",")]
    if args.limit:
        files = files[:args.limit]
    if not files:
        sys.exit("no shaders")

    # 1. compile and validate, also as converted for a device that flushes float32 denormals (DenormFlushToZero:
    # lavapipe hasn't the feature, so those are validated, not run)
    spv, spv_ftz = args.work / "spv", args.work / "spv-flush-denorms"
    spv.mkdir(exist_ok=True)
    spv_ftz.mkdir(exist_ok=True)
    failures = []
    for i in range(0, len(files), 500):
        r = subprocess.run([args.work / "dxbc_spirv_tool", spv, *files[i:i + 500]], capture_output=True, text=True)
        failures += [line for line in r.stdout.splitlines() if line.startswith("error")]
        subprocess.run([args.work / "dxbc_spirv_tool", "--flush-denorms", spv_ftz, *files[i:i + 500]],
                       capture_output=True, text=True)
    for line in failures[:20]:
        print(line)
    invalid = 0
    modules = [d / (f.stem + ".spv") for f in files for d in (spv, spv_ftz)]
    for i in range(0, len(modules), 64):
        batch = modules[i:i + 64]
        procs = [(m, subprocess.Popen(["spirv-val", "--target-env", "vulkan1.3", m], stderr=subprocess.PIPE, text=True))
                 for m in batch if m.exists()]
        for m, p in procs:
            err = p.communicate()[1]
            if p.returncode:
                invalid += 1
                if invalid <= 10:
                    print(f"invalid {m.name}: {err.splitlines()[0] if err else ''}")
    print(f"{len(files)} shaders: {len(failures)} not compiled, {invalid} invalid SPIR-V")

    # 2. run on the device and in the interpreter
    shaders, undecided = {}, []
    for f in files:
        if f.name.startswith("compute_"):
            continue  # run by test_compute_shaders.py
        try:
            sh = sm4.Shader(f.read_bytes())
            if any(reg >= 16 for reg in sh.input_decls):  # the runner gives 16; NVIDIA's particle shaders use more
                raise sm4.Unsupported("an input register past v15")
            shaders[f] = sh
        except sm4.Unsupported as e:
            undecided.append((f.name, f"decode: {e}"))
    # The reference runs first: a run it cannot decide (a loop that does not end on these inputs: a float counter
    # never reaching 0) is not given to the device, which has no way to stop it. Such a shader is decided by its
    # other runs; with none left it is undecided.
    cases, reference_failed = [], {}
    with open(args.work / "cases.bin", "wb") as out:
        out.write(struct.pack("<II", 0x43533654, 0))
        for seed in range(args.seeds):
            for f in shaders:
                # per shader and run, so a shader's inputs don't depend on which others are tested
                sh = shaders[f]
                tess, harness = None, ()
                for attempt in range(8 if sh.stage == "hs" and seed % 2 else 1):
                    rng = np.random.default_rng([seed, shader_seed(f)] + ([attempt] if attempt else []))
                    constants, inputs, textures = make_inputs(rng, seed, sh.constant_buffers)
                    if sh.stage in ("hs", "ds"):
                        tess = tessellation.make_inputs(rng, seed, sh, inputs[0])
                        harness = tessellation.harness(sh, args.work)
                    if attempt % 2:
                        # constants as small whole-number bits: an offset or a flag the shader reads as an integer
                        # (the subdivision hull shader finds its patch's factors in a raw buffer at such an offset)
                        constants = {r: rng.integers(0, 4, size=v.shape).astype(np.uint32).view(np.float32)
                                     for r, v in constants.items()}
                    reference_fn = make_reference(sh, constants, inputs, textures, tess)
                    if sh.stage != "hs" or not seed % 2:
                        break
                    # Hull shaders cull most random patches before computing anything else. On the game-like runs,
                    # draw again (up to 8 times) until a patch is tessellated; the reference picks the inputs, both
                    # sides then run on them.
                    try:
                        first = reference_fn(0, 0, 0)[0]
                    except sm4.Unsupported:
                        break
                    if first[0, 0] == 1 or first[tessellation.HULL_ROWS, 0] == 1:
                        break
                try:
                    # a domain shader's reference needs the domain points the device evaluated: after the run
                    reference = None if sh.stage == "ds" else tuple(
                        reference_fn(*a) for a in ((0, 0, 0), (FUNCTION_ERROR, ARITHMETIC_ERROR, 0),
                                                   (-FUNCTION_ERROR, -ARITHMETIC_ERROR, 0), (0, 0, 1)))
                except sm4.Unsupported as e:
                    reference_failed.setdefault(f.name, str(e))
                    continue
                out.write(case_bytes(str(f.resolve()).encode(), constants, inputs, textures, tess, harness))
                cases.append((f, reference_fn, reference))
        out.seek(4)
        out.write(struct.pack("<I", len(cases)))
    r = subprocess.run([args.work / "shader_runner", args.work / "cases.bin", args.work / "results.bin", args.work / "passthrough.spv"],
                       capture_output=True, text=True)
    if r.returncode:
        print(r.stderr[-2000:])
        sys.exit("shader_runner failed")
    results = read_results(args.work / "results.bin")
    mismatched, not_run, compared, skipped, written, covered, undefined = {}, 0, 0, 0, {}, {}, {}
    for (f, reference_fn, reference), (status, got) in zip(cases, results):
        if status:
            not_run += 1
            continue
        stage = shaders[f].stage
        if stage == "ds":
            points = np.ascontiguousarray(got[0::tessellation.DOMAIN_ROWS, :3])
            if not len(points):
                mismatched.setdefault(f.name, "the device evaluated no domain points")
                continue
            edge_error = tessellation.edge_points(shaders[f].domain, points)
            if edge_error:
                mismatched.setdefault(f.name, edge_error)
                continue
            try:
                reference = tuple(reference_fn(*a, points=points) for a in (
                    (0, 0, 0), (FUNCTION_ERROR, ARITHMETIC_ERROR, 0), (-FUNCTION_ERROR, -ARITHMETIC_ERROR, 0), (0, 0, 1)))
            except sm4.Unsupported as e:
                reference_failed.setdefault(f.name, str(e))
                continue
        (want, mask), (up, _), (down, _), (other, _) = reference
        if got.shape != want.shape:
            mismatched.setdefault(f.name, f"the device gave {len(got)} rows, the reference {len(want)}")
            continue
        with np.errstate(all="ignore"):
            low, high = np.minimum(np.minimum(want, up), down), np.maximum(np.maximum(want, up), down)
            # undefined: not finite, or depending on a choice Direct3D leaves to the implementation
            # an infinity all the runs agree on (2 / 0) is a result like any other, compared exactly
            same = (want.view(np.uint32) == up.view(np.uint32)) & (want.view(np.uint32) == down.view(np.uint32))
            infinite = np.isinf(want) & same
            defined = ((np.isfinite(want) & np.isfinite(up) & np.isfinite(down)) | infinite) & (want.view(np.uint32) == other.view(np.uint32))
            conditioned = ((high - low) <= ILL_CONDITIONED * np.maximum(np.abs(want), 1e-3)) | infinite
        finite = mask & defined & conditioned
        skipped += int(mask.sum() - finite.sum())
        for row, c in zip(*np.nonzero(mask & ~defined)):
            undefined.setdefault(f.name, set()).add((component_key(stage, row), c))
        for row, c in zip(*np.nonzero(mask)):
            written.setdefault(f.name, set()).add((component_key(stage, row), c))
        for row, c in zip(*np.nonzero(finite)):
            covered.setdefault(f.name, set()).add((component_key(stage, row), c))
        mask = finite
        bad = [(row, c) for row, c in zip(*np.nonzero(mask)) if not agree(got[row, c], want[row, c], low[row, c], high[row, c], (want[row, c], up[row, c], down[row, c]))]
        if bad:
            # A disagreement counts only where the reference is stable: noise functions (frac(sin(x) * 42178) < k)
            # flip on an error far below what the span above shows. Push the same results a hundred times harder; a
            # component that moves then is ill-conditioned on these inputs and is skipped, not compared.
            far = [reference_fn(sign * 100 * FUNCTION_ERROR, sign * 100 * ARITHMETIC_ERROR, 0,
                                **({"points": points} if stage == "ds" else {}))[0] for sign in (1, -1)]
            with np.errstate(all="ignore"):
                moved = np.maximum(np.abs(far[0] - want), np.abs(far[1] - want))
                unstable = ~(moved <= ILL_CONDITIONED * np.maximum(np.abs(want), 1e-3))
            for row, c in [b for b in bad if unstable[b]]:
                mask[row, c] = False
                covered[f.name].discard((component_key(stage, row), c))
                skipped += 1
            bad = [b for b in bad if not unstable[b]]
            recovered = {(component_key(stage, row), c) for row, c in zip(*np.nonzero(mask))}
            covered[f.name] |= recovered
        compared += int(mask.sum())
        if bad and f.name not in mismatched:
            row, c = bad[0]
            mismatched[f.name] = f"{len(bad)} components, first [{row}][{c}]: device {got[row, c]!r} reference {want[row, c]!r}"
    for name, why in sorted(reference_failed.items()):
        if name not in written:
            undecided.append((name, f"no run decided: {why}"))
    for name in sorted(written):
        missing = written[name] - covered.get(name, set())
        if missing:
            nan = len(missing & undefined.get(name, set()))
            undecided.append((name, f"{len(missing)} written output components skipped in every run "
                                    f"({nan} with an undefined reference value, {len(missing) - nan} unstable)"))
    # Shaders known to stay undecided: hash-noise generators and the like, whose value on random inputs is undefined
    # or unstable by construction (tests/vulkan/undecided.txt). Anything else undecided fails.
    known = {line.split()[0] for line in (ROOT / "tests" / "vulkan" / "undecided.txt").read_text().splitlines()
             if line.strip() and not line.startswith("#")}
    expected_undecided = [(n, why) for n, why in undecided if Path(n).stem in known]
    undecided = [(n, why) for n, why in undecided if Path(n).stem not in known]
    if not args.only and not args.limit:
        for name in sorted(known - {Path(n).stem for n, _ in expected_undecided}):
            print(f"note: {name} is listed in undecided.txt but was decided")
    (args.work / "undecided.txt").write_text("".join(f"{Path(n).stem}  {why}\n" for n, why in sorted(set(undecided + expected_undecided))))
    for name, why in list(mismatched.items())[:25]:
        print(f"mismatch {name}: {why}")
    for name, why in undecided[:10]:
        print(f"undecided {name}: {why}")
    print(f"{len(cases)} runs ({args.seeds} per shader): {not_run} not run, {len(mismatched)} shaders disagree, "
          f"{len({n for n, _ in undecided})} undecided ({len({n for n, _ in expected_undecided})} more listed in undecided.txt), {compared} components compared, {skipped} skipped (reference undefined or ill-conditioned on those inputs)")
    sys.exit(1 if failures or invalid or not_run or mismatched or undecided else 0)


if __name__ == "__main__":
    main()
