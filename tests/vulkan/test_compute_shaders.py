#!/usr/bin/env python3
"""The game's compute shaders, converted for the Vulkan renderer, against Direct3D's semantics.

    python3 tests/vulkan/test_compute_shaders.py <dxbc-dir> [--work DIR] [--seeds N] [--only stems]

<dxbc-dir> holds the shaders tools/shaders/extract.py took out of code_post_gfx_mp and patch_code_post_gfx (game
data, .work/shaders): every compute_*.dxbc there. For each one, per run: random constant buffers, raw buffers and
starting UAV contents; enhanced/gfx_vk/dxbc_spirv.cpp compiles it, tests/vulkan/compute_runner.cpp dispatches two
thread groups on a Vulkan device (lavapipe in CI) and reads the UAVs back, and tools/shaders/sm4.py (the reference
interpreter) runs the same threads on the same data. Every UAV word must agree: bit for bit, or within the
tolerance tests/vulkan/test_shaders.py allows where the three reference runs (exact, errors pushed up and down)
show the word comes from inexact float arithmetic.

The shaders find their work through their constants and buffers (counts, offsets, indices), so the runs give them
small whole numbers there, or floats, or a mix (make_case). Undefined, and not compared: a word two threads write
with different values (their order is the device's). A shader is "undecided" when no run compared a word it wrote; that
fails like a disagreement. Also undefined: what a thread writes after reading a UAV word another thread writes
(no ordering between threads), and a word whose value depends on a choice Direct3D leaves to the implementation
(a NaN's half-precision bits: the reference runs again making the other choice).
"""
import argparse
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "shaders"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import sm4  # noqa: E402
from test_shaders import ARITHMETIC_ERROR, FUNCTION_ERROR, ILL_CONDITIONED, agree, shader_seed  # noqa: E402

GROUPS = (2, 1, 1)
RAW_WORDS = 8192
UAV_WORDS = 8192


def build(work: Path):
    work.mkdir(parents=True, exist_ok=True)
    common = ["-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers", "-ffp-contract=off",
              f"-I{ROOT / 'enhanced' / 'include'}"]
    subprocess.run(["clang++", *common, ROOT / "tests" / "vulkan" / "compute_runner.cpp",
                    ROOT / "enhanced" / "gfx_vk" / "dxbc_spirv.cpp", "-lvulkan", "-o", work / "compute_runner"],
                   check=True)


def words(rng, kind, n):
    """n uint32 words: whole numbers (offsets, counts, indices), floats (positions, weights), or a mix."""
    ints = rng.integers(0, 1024 if kind != "tiny" else 64, size=n).astype(np.uint32)
    floats = (rng.random(n, dtype=np.float32) * 2 - 1).astype(np.float32).view(np.uint32)
    if kind in ("int", "tiny"):
        return ints
    if kind == "float":
        return floats
    return np.where(rng.random(n) < 0.5, ints, floats).astype(np.uint32)


def make_case(rng, seed, sh):
    """Run 0: whole numbers everywhere; 1: constants whole, buffers mixed; 2: constants mixed, buffers floats;
    3: small whole numbers (counts that keep every thread in range)."""
    ckind, bkind = [("int", "int"), ("int", "mix"), ("mix", "float"), ("tiny", "tiny")][seed % 4]
    constants = {r: words(rng, ckind, rows * 4).reshape(rows, 4) for r, rows in sorted(sh.constant_buffers.items())}
    if ckind == "int":  # counts and offsets in constants: below the buffers' sizes
        constants = {r: c % np.uint32(256) for r, c in constants.items()}
    raw = {r: words(rng, bkind, RAW_WORDS) for r in sorted(sh.raw_buffers)}
    uav = {r: words(rng, bkind, UAV_WORDS) for r in sorted(sh.uavs)}
    return {r: c.astype(np.uint32) for r, c in constants.items()}, raw, uav


def threads(sh):
    gx, gy, gz = sh.thread_group
    ids = []
    for g in range(GROUPS[0] * GROUPS[1] * GROUPS[2]):
        G = (g % GROUPS[0], g // GROUPS[0] % GROUPS[1], g // (GROUPS[0] * GROUPS[1]))
        for z in range(gz):
            for y in range(gy):
                for x in range(gx):
                    ids.append((G, (x, y, z)))
    P = len(ids)
    out = {k: np.zeros((P, 4), dtype=np.uint32) for k in sm4.COMPUTE_INPUTS}
    for lane, (G, L) in enumerate(ids):
        for c in range(3):
            out["INPUT_THREAD_ID"][lane, c] = G[c] * sh.thread_group[c] + L[c]
            out["INPUT_THREAD_GROUP_ID"][lane, c] = G[c]
            out["INPUT_THREAD_ID_IN_GROUP"][lane, c] = L[c]
        out["INPUT_THREAD_ID_IN_GROUP_FLATTENED"][lane, 0] = L[2] * gx * gy + L[1] * gx + L[0]
    return P, out


def reference(sh, constants, raw, uav, fe=0.0, ae=0.0, variant=0):
    """(UAV words after the dispatch {reg: uint32}, undefined words {reg: bool}, written words {reg: bool}) or raises
    sm4.Unsupported."""
    P, ids = threads(sh)
    state = {"raw": {r: v.copy() for r, v in raw.items()}, "uav": {r: v.copy() for r, v in uav.items()},
             "threads": ids}
    consts = {r: c.view(np.float32) for r, c in constants.items()}
    run = sm4.Interpreter(sh, P, fe, ae, variant).run({}, consts, {}, state)
    undefined = {r: np.zeros(len(v), dtype=bool) for r, v in uav.items()}
    written = {r: np.zeros(len(v), dtype=bool) for r, v in uav.items()}
    for r in uav:
        undefined[r][list(run.undefined_words(r))] = True
        written[r][list(run.uav_writers.get(r, ()))] = True
    return state["uav"], undefined, written


def case_bytes(path, constants, raw, uav):
    parts = [struct.pack("<I", len(path)), path, struct.pack("<III", *GROUPS)]
    parts.append(struct.pack("<I", sum(1 << r for r in constants)))
    for r in sorted(constants):
        parts += [struct.pack("<I", len(constants[r])), constants[r].tobytes()]
    for bufs in (raw, uav):
        parts.append(struct.pack("<I", sum(1 << r for r in bufs)))
        for r in sorted(bufs):
            parts += [struct.pack("<I", len(bufs[r])), bufs[r].tobytes()]
    return b"".join(parts)


def read_results(path, cases):
    data, at, out = path.read_bytes(), 0, []
    for _, _, _, _, uav, _ in cases:
        status, = struct.unpack_from("<I", data, at)
        at += 4
        got = {}
        if status == 0:
            for r in sorted(uav):
                n, = struct.unpack_from("<I", data, at)
                at += 4
                got[r] = np.frombuffer(data, dtype=np.uint32, count=n, offset=at).copy()
                at += 4 * n
        out.append((status, got))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dxbc", type=Path)
    ap.add_argument("--work", type=Path, default=ROOT / "build" / "vulkan-compute")
    ap.add_argument("--seeds", type=int, default=8)
    ap.add_argument("--only", default="", help="comma-separated shader file stems")
    args = ap.parse_args()
    build(args.work)
    files = sorted(args.dxbc.glob("compute_*.dxbc"))
    if args.only:
        files = [f for f in files if f.stem in args.only.split(",")]
    if not files:
        sys.exit("no compute shaders")

    refused, shaders = [], {}
    for f in files:
        try:
            shaders[f] = sm4.Shader(f.read_bytes())
        except sm4.Unsupported as e:
            refused.append((f.name, str(e)))
    cases, undecided_runs = [], {}
    for seed in range(args.seeds):
        for f, sh in shaders.items():
            rng = np.random.default_rng([seed, shader_seed(f)])
            constants, raw, uav = make_case(rng, seed, sh)
            try:
                runs = [reference(sh, constants, raw, uav, fe, ae, v) for fe, ae, v in (
                    (0, 0, 0), (FUNCTION_ERROR, ARITHMETIC_ERROR, 0), (-FUNCTION_ERROR, -ARITHMETIC_ERROR, 0), (0, 0, 1))]
            except sm4.Unsupported as e:
                undecided_runs.setdefault(f.name, str(e))
                continue
            cases.append((f, constants, raw, uav, uav, runs))
    with open(args.work / "cases.bin", "wb") as out:
        out.write(struct.pack("<II", 0x53433654, len(cases)))
        for f, constants, raw, uav, _, _ in cases:
            out.write(case_bytes(str(f.resolve()).encode(), constants, raw, uav))
    r = subprocess.run([args.work / "compute_runner", args.work / "cases.bin", args.work / "results.bin"],
                       capture_output=True, text=True)
    if r.returncode:
        print(r.stderr[-2000:])
        sys.exit("compute_runner failed")
    not_compiled = sorted({f.name for (f, *_), (status, _) in zip(cases, read_results(args.work / "results.bin", cases))
                           if status})
    for line in r.stderr.splitlines()[:10]:
        print(line)

    mismatched, covered, compared, skipped = {}, {}, 0, 0
    for (f, _, _, start, _, runs), (status, got) in zip(cases, read_results(args.work / "results.bin", cases)):
        if status:
            continue
        (want, undefined, written), (up, _, _), (down, _, _), (other, _, _) = runs
        for reg in sorted(want):
            w, u, d, g = (a[reg] for a in (want, up, down, got))
            if len(g) != len(w):
                mismatched.setdefault(f.name, f"u{reg}: the device gave {len(g)} words, the reference {len(w)}")
                continue
            wf, uf, df, gf = (a.view(np.float32) for a in (w, u, d, g))
            with np.errstate(all="ignore"):
                same = (w == u) & (w == d)
                low, high = np.minimum(np.minimum(wf, uf), df), np.maximum(np.maximum(wf, uf), df)
                conditioned = same | (np.isfinite(low) & np.isfinite(high) &
                                      ((high - low) <= ILL_CONDITIONED * np.maximum(np.abs(wf), 1e-3)))
            defined = ~undefined[reg] & conditioned & (w == other[reg])
            skipped += int((written[reg] & ~defined).sum())
            exact = defined & same
            bad = list(np.nonzero(exact & (g != w))[0])
            loose = np.nonzero(defined & ~same)[0]
            bad += [i for i in loose if not agree(gf[i], wf[i], low[i], high[i], (wf[i], uf[i], df[i]))]
            compared += int(defined.sum())
            if np.any(written[reg] & defined):
                covered[f.name] = True
            if bad and f.name not in mismatched:
                i = int(sorted(bad)[0])
                mismatched[f.name] = (f"u{reg}: {len(bad)} words, first [{i}]: device {g[i]:#010x} reference "
                                      f"{w[i]:#010x} (was {start[reg][i]:#010x})")
    undecided = []
    for f in shaders:
        if f.name not in covered and f.name not in mismatched and f.name not in not_compiled:
            undecided.append((f.name, undecided_runs.get(f.name, "no run compared a word it wrote")))
    for name, why in refused:
        print(f"not decoded {name}: {why}")
    for name in not_compiled:
        print(f"not compiled {name}")
    for name, why in sorted(mismatched.items())[:25]:
        print(f"mismatch {name}: {why}")
    for name, why in undecided:
        print(f"undecided {name}: {why}")
    print(f"{len(files)} compute shaders: {len(refused)} not decoded by the reference, {len(not_compiled)} not "
          f"compiled; {len(cases)} runs, {len(mismatched)} shaders disagree, {len(undecided)} undecided, "
          f"{compared} words compared, {skipped} written words skipped (undefined or ill-conditioned)")
    sys.exit(1 if not_compiled or mismatched or undecided else 0)


if __name__ == "__main__":
    main()
