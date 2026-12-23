#!/usr/bin/env python3
"""Fails when a function the Vulkan build links still calls a Direct3D or DXGI interface.

    python3 tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced --vulkan
    python3 tools/renderer/stray_calls.py

Every interface call in src/ and enhanced/ goes through the ComCall template, so the callers of its instances in the
linked DLL are exactly the functions that would reach an interface table: on a renderer object that is the fatal
"stray Direct3D call" (docs/vulkan.md). The linked DLL, not the sources, is what counts: a Vulkan version replaces a
faithful function of the same name, and the faithful one's calls go with it. Two kinds may stay: calls on DXGI
adapters and displays, which are still real DXGI objects (ALLOWED), and functions the Vulkan build never reaches
(UNREACHABLE in d3d11_calls.py, and faithful functions no jump and no other function in the DLL leads to).
"""
import bisect
import csv
import re
import subprocess
import sys
from pathlib import Path

import pefile

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build" / "iw6mp64_MSStore_ship" / "enhanced-vulkan"
# DXGI's adapters, factories, outputs and display modes, and their release at shutdown (docs/vulkan.md, "Adapters and displays")
ALLOWED = ("R_ChooseAdapter", "R_Shutdown@", "R_ChooseMonitor", "R_EnumDisplayModes", "sub_140630CA0", "sub_140630D20",
           "Iw6SecureEnumDisplayModes")


def functions():
    """[(address, symbol, object)] of the DLL's code, from the linker's map."""
    out = []
    for line in (BUILD / "recon.map").read_text(errors="replace").splitlines():
        m = re.match(r"\s*0001:[0-9a-f]+\s+(\S+)\s+([0-9a-f]{16})\s+(.*)", line)
        if m:
            out.append((int(m[2], 16), m[1], m[3].split()[-1]))
    return sorted(out)


def calls():
    """[(from, to)] direct calls and jumps in the DLL's code."""
    text = subprocess.run(["llvm-objdump", "-d", "--no-show-raw-insn", BUILD / "recon.dll"], check=True,
                          capture_output=True, text=True).stdout
    for m in re.finditer(r"^\s*([0-9a-f]+):\s+(?:callq?|jmpq?|leaq?)\s+.*?0x(18[0-9a-f]{7})", text, re.M):
        yield int(m[1], 16), int(m[2], 16)


def main():
    # function bounds from the DLL's unwind table: the faithful copy of a replaced function is still in the DLL but
    # not in the map, and its calls mustn't count as the function's before it
    named = {a: (n, o) for a, n, o in functions()}
    dll = pefile.PE(str(BUILD / "recon.dll"))
    entries = {dll.OPTIONAL_HEADER.ImageBase + e.struct.BeginAddress for e in dll.DIRECTORY_ENTRY_EXCEPTION}
    code = [(a, *named.get(a, ("(replaced)", ""))) for a in sorted(entries | set(named))]
    starts = [a for a, _, _ in code]

    def at(address):
        i = bisect.bisect_right(starts, address) - 1
        return i if i >= 0 else None

    graph = {}
    for source, target in calls():
        i, j = at(source), at(target)
        if i is not None and j is not None and code[j][0] == target and i != j:
            graph.setdefault(i, set()).add(j)
    # entered from the game: a Vulkan function installed over an original (tools/renderer/package_vulkan.py), or one
    # of the enhanced game's own
    rows = list(csv.DictReader((BUILD / "recon.symbols.tsv").open(), delimiter="\t"))
    entered = {r["symbol"] for r in rows if r["source"].startswith("enhanced/") and
               (r["va"] or not r["source"].startswith("enhanced/gfx_vk/"))}
    reached, stack = set(), [i for i, (_, name, _) in enumerate(code) if name in entered]
    while stack:
        i = stack.pop()
        if i not in reached:
            reached.add(i)
            stack += graph.get(i, ())
    bad = [i for i in sorted(reached) if "ComCall@" not in code[i][1]
           and any("ComCall@" in code[j][1] for j in graph.get(i, ())) and not any(a in code[i][1] for a in ALLOWED)]
    for i in bad:
        print(f"{code[i][0]:09X} {code[i][1]} [{code[i][2]}]")
    print(f"{len(reached)} functions reached, {len(bad)} still call Direct3D")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
