#!/usr/bin/env python3
"""Which revision of the Open Dynamics Engine the game's physics/ode/src was made from.

    git clone https://github.com/thomasmarsh/ODE <dir> && python3 tools/external/date_ode.py <dir>

The PDBs of the PS4 server and the Xbox 360 client give every function of physics/ode/src its name and line. For each
upstream revision this counts the functions it has, and the pairs of neighbouring functions exactly as many lines apart
as in the game's file: a stretch the game's authors left alone. Both are highest at the revision they started from.
"""
import re
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from model import read_tsv  # noqa: E402

BUILDS = ("iw6_ds_ps4", "x360_mp_0909")


def git(*args):
    return subprocess.run(["git", "-C", sys.argv[1], *args], capture_output=True, text=True, errors="replace").stdout


def game():
    lines = defaultdict(dict)
    for build in BUILDS:
        for r in read_tsv(ROOT / "analysis" / build / "functions.tsv"):
            m = re.match(r"physics/ode/src/(\w+\.cpp)$", r["source"])
            if m and re.match(r"[\w:~]+$", r["pdb_name"]):
                lines[m[1]].setdefault(r["pdb_name"].split("::")[-1], int(r["line"] or 0))
    return lines


def definitions(blob, memo={}):
    if blob not in memo:
        found = {}
        for i, line in enumerate(git("cat-file", "blob", blob).replace('extern "C" ', "").split("\n"), 1):
            m = re.match(r"^(?:[\w:\*&<> ]+[\s\*&])?(?:\w+::)?(~?\w+)\s*\(", line)
            if m and not line.rstrip().endswith(";") and line[0] not in " \t#":
                found.setdefault(m[1], i)
        memo[blob] = found
    return memo[blob]


def main():
    lines = game()
    names = [(f, n) for f in lines for n in lines[f] if not n.startswith(("ODE_", "Phys_"))]
    revisions = [(git("rev-parse", "--short", t + "^{commit}").strip(), t) for t in git("tag").split()]
    revisions += [tuple(l.split(" ", 1)) for l in git("log", "--format=%h %ad", "--date=short", "--since=2003-01-01",
                                                      "--until=2007-06-01", "--", "ode/src").splitlines()]
    rows = []
    for revision, label in revisions:
        tree = {l.split("\t")[1].split("/")[-1]: l.split()[2] for l in git("ls-tree", "-r", revision, "ode/src/").splitlines()}
        has = {f: definitions(tree[f]) if f in tree else {} for f in lines}
        same = 0
        for f in lines:
            order = sorted((line, n) for n, line in lines[f].items() if line)
            for (a, na), (b, nb) in zip(order, order[1:]):
                same += na in has[f] and nb in has[f] and b - a == has[f][nb] - has[f][na]
        rows.append((sum(n in has[f] for f, n in names), same, revision, label))
    print(f"of {len(names)} functions: has, unchanged spacings, revision")
    for row in sorted(rows, reverse=True)[:12]:
        print(*row)


if __name__ == "__main__":
    main()
