#!/usr/bin/env python3
"""Propose additional function pairs from the tracked Ghidra metadata alone.

Symbols, authored records and the existing match tables are deliberately absent
from discovery. A pair is a lead for review, never an automatic identification.
"""
from collections import Counter, defaultdict
from dataclasses import dataclass, field

if __package__:
    from . import validate
else:
    import validate


@dataclass
class Function:
    size: int
    instructions: int
    digest: str
    calls: list = field(default_factory=list)
    callers: list = field(default_factory=list)

    @property
    def shape(self):
        return self.size, self.instructions


def graph(ghidra):
    """Address keys are local to one build. Positions are relative to each caller."""
    functions = {
        row["va"]: Function(int(row["size"]), int(row["instructions"]), row["bytes_sha256"])
        for row in validate.rd(ghidra / "functions.tsv")
        if not row["thunk"] and int(row["instructions"]) > 0 and int(row["size"]) > 0
    }
    for edge in validate.rd(ghidra / "callgraph.tsv"):
        caller, callee = edge["caller"], edge["callee"]
        if caller == callee or caller not in functions or callee not in functions:
            continue
        site = int(edge["site"], 16) - int(caller, 16)
        functions[caller].calls.append((site, edge["kind"], callee))
        functions[callee].callers.append((site, edge["kind"], caller))
    return functions


def fingerprints(functions):
    """Yield (key, local function). No key contains a function's address or name."""
    for va, f in functions.items():
        # Short common bodies can be unique within each file by accident.
        if f.digest and f.instructions >= 8:
            yield ("bytes", f.shape, f.digest), va

        if f.callers:
            parents = tuple(sorted((site, kind, functions[p].shape) for site, kind, p in f.callers))
            yield ("callers", f.shape, parents), va

        if not f.calls:
            continue
        sites = tuple(sorted((site, kind) for site, kind, _ in f.calls))
        if len(sites) >= 2 or f.instructions >= 20:
            yield ("sites", f.shape, sites), va
        if f.instructions >= 5:
            children = tuple(sorted((site, kind, functions[c].shape) for site, kind, c in f.calls))
            yield ("callees", f.shape, children), va

        # Distinguish even small, otherwise identical helpers by their use in a
        # larger caller. The caller need not have been matched by another rule.
        for site, kind, callee in f.calls:
            yield ("caller-site", f.shape, sites, site, kind, functions[callee].shape), callee


def unique(functions):
    index = {}
    for key, va in fingerprints(functions):
        index[key] = None if key in index else va
    return index


def discover(reference, target):
    """Only reciprocal, unopposed pairs. No tie-breaking or propagating guesses."""
    ref = unique(reference)
    votes = defaultdict(set)
    for key, t in unique(target).items():
        r = ref.get(key)
        if t and r:
            votes[t, r].add(key[0])
    targets = Counter(t for t, r in votes)
    refs = Counter(r for t, r in votes)
    return {(t, r): methods for (t, r), methods in votes.items() if targets[t] == refs[r] == 1}
