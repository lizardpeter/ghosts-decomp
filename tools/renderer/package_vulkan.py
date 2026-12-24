#!/usr/bin/env python3
"""Package the Vulkan build so the Store game runs it: the enhanced game's package plus the native Vulkan renderer.

    python3 tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced --vulkan
    python3 tools/renderer/package_vulkan.py --original .work/originals/iw6mp64_MSStore_ship.exe --output .work/vulkan-package

tools/offline/package.py makes the enhanced game: a copy of the pinned exe that loads recon.dll, with jumps at the
reviewed entries only. The Vulkan renderer (enhanced/gfx_vk/, docs/vulkan.md) isn't among them, so a package made by
it alone still draws with Direct3D 11. This adds a jump at the entry of every function enhanced/gfx_vk/ replaces, all
of them or none: a renderer can't be half one API and half the other. It refuses a replacement that isn't exported,
isn't at a function's entry, or shares its entry with a different one. An entry the enhanced package already
redirects keeps that redirect. The original exe is never modified and the enhanced package doesn't change.
"""
import argparse
import csv
import json
import shutil
import struct
import sys
from pathlib import Path

import pefile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from offline import package as base  # noqa: E402
from offline.detachment_audit import audit_package  # noqa: E402

DLL = ROOT / "build" / base.BUILD / "enhanced-vulkan" / "recon.dll"


def rows(path):
    with path.open() as f:
        return list(csv.DictReader(f, delimiter="\t"))


def replacements(symbols, functions, exports):
    """[(original va, symbol, its address in the DLL)] for every function enhanced/gfx_vk/ replaces."""
    found = {}
    for r in symbols:
        if not r["source"].startswith("enhanced/gfx_vk/") or not r["va"]:
            continue
        va, name = int(r["va"], 16), r["symbol"]
        if name not in exports:
            raise ValueError(f"{name}: not exported by the DLL")
        if functions.get(va, 0) < 5:
            raise ValueError(f"{name}: {va:09X} isn't the entry of a function of 5 bytes or more")
        if va in found and exports[found[va]] != exports[name]:
            raise ValueError(f"{va:09X}: replaced by both {found[va]} and {name}")
        found[va] = name
    if not found:
        raise ValueError("no Vulkan functions: build with --enhanced --vulkan")
    return [(va, name, exports[name]) for va, name in sorted(found.items())]


def transform(original, dll_bytes, symbols, functions):
    data, manifest = base.transform(original, dll_bytes, mode="direct")
    data = bytearray(data)
    pe, dll = pefile.PE(data=bytes(data)), pefile.PE(data=dll_bytes)
    exports = {e.name.decode(): dll.OPTIONAL_HEADER.ImageBase + e.address
               for e in dll.DIRECTORY_ENTRY_EXPORT.symbols if e.name}
    taken = {int(g["va"], 16) for g in manifest["guards"] + manifest["enhanced"]}
    added = []
    for va, name, target in replacements(symbols, functions, exports):
        if va in taken:
            continue
        at = pe.get_offset_from_rva(va - pe.OPTIONAL_HEADER.ImageBase)
        jump = b"\xe9" + struct.pack("<i", target - va - 5)
        added.append({"va": f"{va:09X}", "symbol": name, "export_va": f"{target:09X}",
                      "before": data[at:at + 5].hex(), "after": jump.hex()})
        data[at:at + 5] = jump
    checksum = pe.OPTIONAL_HEADER.get_field_absolute_offset("CheckSum")
    struct.pack_into("<I", data, checksum, 0)
    struct.pack_into("<I", data, checksum, pefile.PE(data=bytes(data)).generate_checksum())
    manifest.update(renderer="vulkan", vulkan=added, exe_sha256=base.sha(data))
    errors = audit_package(bytes(data), manifest, dll_bytes)
    if errors:
        raise ValueError("vendor boundary regression:\n" + "\n".join(errors))
    return bytes(data), manifest


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--original", type=Path, default=ROOT / ".work/originals" / (base.BUILD + ".exe"))
    ap.add_argument("--dll", type=Path, default=DLL)
    ap.add_argument("--output", type=Path, required=True, help="a new directory")
    args = ap.parse_args()
    functions = {int(r["va"], 16): int(r["size"]) for r in rows(ROOT / "analysis" / base.BUILD / "functions.tsv")}
    dll_bytes = args.dll.read_bytes()
    data, manifest = transform(args.original.read_bytes(), dll_bytes, rows(args.dll.parent / "recon.symbols.tsv"),
                               functions)
    args.output.mkdir(parents=True)  # refuses an existing directory
    (args.output / manifest["exe_name"]).write_bytes(data)
    (args.output / "recon.dll").write_bytes(dll_bytes)
    (args.output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    shutil.copyfile(ROOT / "tools/direct/LaunchDirect.ps1", args.output / "LaunchDirect.ps1")
    shutil.copytree(ROOT / "assets/fonts", args.output / "fonts")  # the text's typefaces (P0121)
    print(f"{args.output / manifest['exe_name']}: {len(manifest['vulkan'])} Vulkan functions installed, with the "
          f"enhanced game's {len(manifest['guards']) + len(manifest['enhanced'])}")


if __name__ == "__main__":
    main()
