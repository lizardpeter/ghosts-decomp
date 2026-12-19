#!/usr/bin/env python3
"""Writes every distinct compiled shader (DXBC) the given zones carry to a folder, for the shader census and the
Vulkan shader tests (docs/vulkan.md, "Shaders").

    tools/shaders/extract.py OUT_DIR ZONE.ff [ZONE.ff ...]

Each zone is walked with every asset loader tools/fastfile has (tools/fastfile/image.py's walk_images), and every
technique set it holds (asset type 12, not a reference into another zone) is read with
tools/fastfile/material.py, as is every compute shader asset (type 6: code_post_gfx_mp's, loaded by name at
start-up by 14063B250). Each shader is written once as OUT_DIR/<stage>_<sha1>.dxbc; OUT_DIR/shaders.tsv lists
the shader names and the zones each was found in.

The shaders are game data: OUT_DIR belongs outside the repository (e.g. .work/shaders), never in it or in CI.
"""
import csv
import hashlib
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "fastfile"))
import image  # noqa: E402
import material  # noqa: E402

ASSET_TYPE_COMPUTESHADER = 0x06  # tools/fastfile/iw6ff.py: 0x20 bytes, the same layout as a hull shader's


def shaders_of(path):
    """(stage, name, program) for each shader of each technique set the zone defines."""
    _prefix, result, s = image.walk_images(path)
    assets = result[3]
    for a in assets:
        if a.type != material.ASSET_TYPE_TECHNIQUE_SET or a.name.startswith(","):
            continue
        ts = material.read_techset(s, a.header)
        for sh in material.iter_shaders(ts):
            yield sh["stage"], sh["name"], sh["program"]
    for a in assets:
        if a.type != ASSET_TYPE_COMPUTESHADER or not a.header:
            continue
        sh = material.read_shader(s, a.header, "compute")
        if sh["program"]:
            yield "compute", sh["name"], sh["program"]


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    seen = {}
    for zone in sys.argv[2:]:
        zname = os.path.splitext(os.path.basename(zone))[0]
        n = 0
        for stage, name, program in shaders_of(zone):
            key = f"{stage}_{hashlib.sha1(program).hexdigest()}"
            if key not in seen:
                (out / f"{key}.dxbc").write_bytes(program)
                seen[key] = {"names": set(), "zones": set()}
            seen[key]["names"].add(name)
            seen[key]["zones"].add(zname)
            n += 1
        print(f"{zname}: {n} shaders")
    with open(out / "shaders.tsv", "w", newline="\n") as f:
        w = csv.writer(f, delimiter="\t", lineterminator="\n")
        w.writerow(["file", "names", "zones"])
        for key in sorted(seen):
            w.writerow([key + ".dxbc", " ".join(sorted(seen[key]["names"])), " ".join(sorted(seen[key]["zones"]))])
    print(f"{len(seen)} distinct shaders -> {out}")


if __name__ == "__main__":
    main()
