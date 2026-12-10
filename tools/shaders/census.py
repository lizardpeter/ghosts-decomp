#!/usr/bin/env python3
"""What the game's compiled shaders use: the scope the Vulkan shader converter has to cover (docs/vulkan.md,
"Shaders").

    tools/shaders/census.py SHADER_DIR [--build iw6mp64_MSStore_ship]

Reads every SHADER_DIR/*.dxbc (tools/shaders/extract.py) with tools/fastfile/dxbc.py and counts, per shader stage:
shader types and versions, instructions (by opcode, with _sat, test and resinfo variants), and declarations (each
dcl_ line with its register numbers taken out: resource dimensions and return types, sampler modes, system values,
interpolation modes, tessellator and thread-group settings, global flags). Also the largest constant buffer and
temp count per stage.

Writes (GENERATED) analysis/<build>/shaders/census.tsv: kind, item, stage, shaders (how many shaders use it).
Counts only; no shader code.
"""
import argparse
import collections
import csv
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "fastfile"))
import dxbc  # noqa: E402

REGISTER = re.compile(r"\b(?:[vortsux]|cb|icb|vicp|vocp|vpc|g|fb|fp|l|th|vThread\w*)\d+(?:\[\d+\])*(?:\.[xyzw]+)?")
CB_SIZE = re.compile(r"cb(\d+)\[(\d+)\]")


def normalise(text):
    """A declaration with register numbers and immediates removed, so the same declaration counts once."""
    text = CB_SIZE.sub(r"cb#[n]", text)
    text = REGISTER.sub(lambda m: re.sub(r"\d+", "#", m.group(0)), text)
    return re.sub(r"\bl\([^)]*\)", "l(..)", text)


def census(directory):
    counts = collections.Counter()  # (kind, item, stage) -> shaders
    largest = collections.defaultdict(int)  # (what, stage) -> max
    stages = collections.Counter()
    failed = []
    for path in sorted(Path(directory).glob("*.dxbc")):
        blob = path.read_bytes()
        try:
            chunks = dict(dxbc.parse_container(blob))
            code = chunks.get("SHEX") or chunks.get("SHDR")
            program = dxbc.Program(code)
        except Exception as e:  # recorded, never skipped silently
            failed.append((path.name, str(e)))
            continue
        stage = f"{program.type}_{program.major}_{program.minor}"
        stages[stage] += 1
        seen = set()
        for name, tok, toks in program.instructions:
            text = dxbc._instruction(name, tok, toks)
            if name.startswith("dcl") or text.startswith("dcl"):
                key = ("declaration", normalise(text))
                for cb, n in CB_SIZE.findall(text):
                    largest[("constant buffer float4s", stage)] = max(largest[("constant buffer float4s", stage)],
                                                                      int(n))
                if name == "dcl_temps":
                    largest[("temps", stage)] = max(largest[("temps", stage)], int(text.split()[1]))
            else:
                key = ("instruction", text.split(" ", 1)[0])
            seen.add(key)
        for kind, item in seen:
            counts[(kind, item, stage)] += 1
    return stages, counts, largest, failed


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("directory")
    ap.add_argument("--build", default="iw6mp64_MSStore_ship")
    args = ap.parse_args()
    stages, counts, largest, failed = census(args.directory)
    out = ROOT / "analysis" / args.build / "shaders"
    out.mkdir(parents=True, exist_ok=True)
    with open(out / "census.tsv", "w", newline="\n") as f:
        w = csv.writer(f, delimiter="\t", lineterminator="\n")
        w.writerow(["kind", "item", "stage", "shaders"])
        for stage, n in sorted(stages.items()):
            w.writerow(["stage", stage, stage, n])
        for (what, stage), n in sorted(largest.items()):
            w.writerow(["largest", what, stage, n])
        for (kind, item, stage), n in sorted(counts.items()):
            w.writerow([kind, item, stage, n])
        for name, error in failed:
            w.writerow(["unparsed", name, error, 1])
    print("shaders by stage:", dict(sorted(stages.items())))
    print("distinct instructions:", len({i for k, i, s in counts if k == "instruction"}),
          "distinct declarations:", len({i for k, i, s in counts if k == "declaration"}))
    print("unparsed:", len(failed))
    print("->", out / "census.tsv")


if __name__ == "__main__":
    main()
