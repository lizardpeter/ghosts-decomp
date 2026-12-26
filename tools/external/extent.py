#!/usr/bin/env python3
"""Which of the Store exes' functions belong to the open-source libraries in external/, and which function each is.

    python3 tools/external/extent.py [--write]    -> records/library.tsv

Needs what check.py and identify.py need. Without --write, every named function (`content`, `order`) and every `item` of
the record must still be found; the rest may differ, since naming a function of the game changes which gaps can be
filled. A function counts as a library's when one of these says so, in this order (column how):

- sample: tests/external/verify.py compares results with the upstream functions on synthetic inputs;
- trace: source_traces.py finds a reviewed library trace and checks both Store builds;
- content, order: tools/external/identify.py names it;
- item: its code uses a string or table that only this library has;
- between: it lies between two such functions of one library, not far apart, with nothing of anybody else's in the gap.
  The linker keeps a library's files together;
- callee: only functions already counted for that library refer to it.

The last three have no name. The column upstream says whether the published source in external/ has the function: `yes`,
or `no` for one the game's authors added to the library's files (ODE has many). Functions without a name between ODE's
could be either and are left out.

So the result is what can be shown, not all there is, and it says whose code a function is, not that the exe's copy is
upstream's unchanged (docs/external-libraries.md). Strings of a library that isn't open (DemonWare, XAL) stop a gap from
being filled, and so do the game's functions that are named or matched to a reference build's.
"""
import bisect
import functools
import os
import re
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np
import pefile

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import identify  # noqa: E402
import model  # noqa: E402
import source_traces  # noqa: E402
import samples  # noqa: E402

RECORD = check.ROOT / "records" / "library.tsv"
SOURCE_ONLY = ("libHttpClient", "xbox-live-api")  # not compiled here: their strings come from the source text
GAP = 0x6000     # bytes between two of a library's functions
# items that must lie together: one alone can be a string the game has too. C++ libraries' strings are commoner, and
# their templates end up everywhere
CLUSTER, CLUSTER_SOURCE_ONLY = 2, 10
CLOSED = "closed"
NAMED = ("content", "order")


class Exe:
    def __init__(self, build):
        path = Path(os.environ.get("IW6_ORIGINALS", check.ROOT / ".work" / "originals")) / f"{build}.exe"
        pe = pefile.PE(str(path), fast_load=True)
        # without the zeroed part of .data, which is most of it
        end = max(s.VirtualAddress + min(s.SizeOfRawData, s.Misc_VirtualSize) for s in pe.sections[:4])
        self.base, self.image = pe.OPTIONAL_HEADER.ImageBase, pe.get_memory_mapped_image()[:end]
        text = pe.sections[0]
        self.lo, self.hi = text.VirtualAddress, text.VirtualAddress + text.Misc_VirtualSize
        # A tested entry within another function may have no range in the listing.
        # Do not split the enclosing function or invent a one-byte body for it.
        self.functions = sorted((int(va, 16), f.size, f) for va, f in model.load(build).items() if f.size)
        self.starts = [f[0] for f in self.functions]
        # every place in the code whose next four bytes, as a displacement from their end, reach an address
        raw = np.frombuffer(self.image[self.lo:self.hi + 4], np.uint8).astype(np.int64)
        reach = raw[:-3] | raw[1:-2] << 8 | raw[2:-1] << 16 | raw[3:] << 24
        reach = np.where(reach >= 1 << 31, reach - (1 << 32), reach) + np.arange(self.lo, self.lo + len(reach)) + 4
        self.order = np.argsort(reach, kind="stable")
        self.targets = reach[self.order]

    def owner(self, va):
        i = bisect.bisect(self.starts, va) - 1
        return i if i >= 0 and va < self.starts[i] + self.functions[i][1] else None

    @functools.lru_cache(maxsize=None)
    def users(self, rva):
        """The functions whose code refers to rva."""
        i, j = np.searchsorted(self.targets, [rva, rva + 1])
        return frozenset(o for k in range(i, j)
                         if (o := self.owner(self.base + self.lo + int(self.order[k]))) is not None)


def literals(library):
    out = set()
    for path in (check.EXTERNAL / library).rglob("*"):
        if path.suffix in (".cpp", ".h", ".c", ".hpp"):
            for m in re.finditer(r'"((?:[^"\\\n]|\\.){8,})"', path.read_text(errors="ignore")):
                out.add(m.group(1).replace("\\\\", "\\").replace('\\"', '"').replace("\\n", "\n").encode() + b"\0")
    return out


def items(objects):
    """({constant: libraries that have it}, {library: routine patterns})"""
    constants, routines = defaultdict(set), defaultdict(list)
    for name, units in objects.items():
        for unit, obj in units.items():
            if unit.endswith(".asm"):
                routines[name] += [pattern for _, pattern in check.routines(obj)]
            else:
                for _, _, body in check.tables(obj):
                    constants[body].add(name)
    for name in SOURCE_ONLY:
        for text in literals(name):
            constants[text].add(name)
    return constants, routines


def game_functions(exe, build):
    """Functions that are, or may be, the game's own: named in records/names.tsv, or matched to a reference build's. The
    weaker matches are wrong now and then, which here only leaves a gap unfilled."""
    own = {va for va, _, f in exe.functions if f.name and f.source and not identify.library_of(f.source)}
    for r in model.read_tsv(check.ROOT / "analysis" / build / "match" / "functions.tsv"):
        if r["source"] and not identify.library_of(r["source"]):
            own.add(int(r["target_va"], 16))
    return {i for i, (va, _, _) in enumerate(exe.functions) if va in own}


def extent(exe, constants, routines, names, game):
    """({index of a function: (library, how)}, {index: library} for every item before anything is left out)"""
    found = defaultdict(set)
    for body, having in constants.items():
        if len(having) == 1:
            at = exe.image.find(body, exe.hi)
            for i in exe.users(at) if at >= 0 else ():
                found[i] |= having
    for m in re.finditer(rb"[ -~]*(?:\\External\\xal\\Source|\\DemonWare)\\[ -~]*\0", exe.image):
        for i in exe.users(m.start()):
            found[i].add(CLOSED)
    code = exe.image[exe.lo:exe.hi]
    for name, patterns in routines.items():
        for pattern in patterns:
            at = [m.start() for m in re.finditer(pattern, code, re.S)]
            if len(at) == 1 and (i := exe.owner(exe.base + exe.lo + at[0])) is not None:
                found[i].add(name)
    at = {va: i for i, (va, _, _) in enumerate(exe.functions)}
    known = {at[va]: row[0] for va, row in names.items()}
    seen = {i: next(iter(n)) for i, n in found.items() if len(n) == 1} | known
    game = game - {i for i, n in seen.items() if n not in SOURCE_ONLY}
    kept = {}
    for name in sorted(set(seen.values())):  # those that lie together
        group = []
        for i in sorted(i for i, n in seen.items() if n == name and i not in game) + [None]:
            if i is None or group and exe.starts[i] - exe.starts[group[-1]] > GAP:
                if len(group) >= (CLUSTER_SOURCE_ONLY if name in SOURCE_ONLY else CLUSTER) or name == CLOSED or any(g in known for g in group):
                    kept.update((g, (name, "item")) for g in group)
                group = []
            if i is not None:
                group.append(i)
    stops = game | {i for i in found if i not in kept}
    between = sorted(kept)
    for last, i in zip(between, between[1:]):
        if kept[i][0] == kept[last][0] != CLOSED and exe.starts[i] - exe.starts[last] <= GAP and \
                not any(k in stops for k in range(last + 1, i)):
            kept.update((k, (kept[i][0], "between")) for k in range(last + 1, i))
    while True:
        new = {}
        for i, (va, _, f) in enumerate(exe.functions):
            if i in kept or i in stops:
                continue
            users = exe.users(va - exe.base) - {i}
            callers = {kept[u][0] if u in kept else None for u in users}
            if len(callers) == 1 and (name := callers.pop()) not in (None, CLOSED):
                new[i] = (name, "callee")
        if not new:
            return {i: v for i, v in kept.items() if v[0] != CLOSED}, seen
        kept.update(new)


def main():
    objects = {lib["name"]: check.build(lib) for lib in check.LIBRARIES if lib.get("compiled", True)}
    constants, routines = items(objects)
    lines, there = ["build\tva\tlibrary\thow\tname\tsource\tscore\tupstream"], set()
    all_names = identify.all_names()
    traces = source_traces.scan()
    by_build = {}
    for build in check.BUILDS:
        exe, names = Exe(build), all_names[build]
        result, seen = extent(exe, constants, routines, names, game_functions(exe, build))
        rows = [lines[0]]
        there |= {(build, f"{exe.functions[i][0]:09X}", name, "") for i, name in seen.items()}
        for i, (name, how) in sorted(result.items()):
            va, n, _ = exe.functions[i]
            if va in names:
                _, how, function, source, score = names[va]
                published = "yes" if identify.upstream(name, function) else "no"
                there.add((build, f"{va:09X}", name, function))
                rows.append(f"{build}\t{va:09X}\t{name}\t{how}\t{function}\t{source}\t{score:.2f}\t{published}")
            elif name == "ode":
                continue
            else:
                rows.append(f"{build}\t{va:09X}\t{name}\t{how}\t\t\t\tyes")
        extra = {key: spec for key, spec in traces.items() if key[0] == build}
        combined = source_traces.overlay(rows, extra)[1:]
        lines.extend(combined)
        by_build[build] = {va: n for va, n, _ in exe.functions}
    tested = samples.cases()
    lines = samples.overlay(lines, tested)
    # An independently tested second copy can sit outside the original cluster.
    # Base all coverage totals on the exact rows --write would emit.
    for build, sizes in by_build.items():
        count, size = defaultdict(int), defaultdict(int)
        for line in lines[1:]:
            build_id, va, name, *fields, published = line.split("\t")
            if build_id == build and published == "yes":
                count[name] += 1
                size[name] += sizes[int(va, 16)]
        total = sum(sizes.values())
        print(f"{build}: {sum(count.values()):,} functions, {sum(size.values()) / total:.1%} of the code; " +
              ", ".join(f"{n} {count[n]} ({size[n]:,} bytes)" for n in sorted(count, key=size.get, reverse=True)))
    if "--write" in sys.argv:
        RECORD.write_text("\n".join(lines) + "\n")
        return
    record = RECORD.read_text().splitlines()
    if samples.overlay(record, tested) != record:
        sys.exit("records/library.tsv: stale sample names, run samples.py --write")
    if source_traces.overlay(record, traces) != record:
        sys.exit("records/library.tsv: stale source traces, run source_traces.py --write")
    gone = []
    for line in record[1:]:
        build, va, library, how, name, *_ = line.split("\t")
        if how in (*NAMED, "item") and (build, va, library, name) not in there:
            gone.append(line)
    if gone:
        sys.exit("records/library.tsv: no longer found:\n" + "\n".join(gone[:40]))
    if record != lines:
        print(f"{len(set(record) ^ set(lines))} rows would change with --write")


if __name__ == "__main__":
    main()
