#!/usr/bin/env python3
"""Propose additional function pairs from the tracked Ghidra metadata alone.

    python3 tools/match/candidates.py iw6_ds_ps4 iw6_ds_xb3 --summary-only
    python3 tools/match/candidates.py iw6_ds_ps4 iw6mp64_MSStore_ship > .work/candidates.tsv

The review queue goes to stdout and evaluation to stderr. Never redirect the
queue into analysis/ or records/.

Symbols, authored records and the existing match tables are deliberately absent
from discovery. A pair is a lead for review, never an automatic identification.
"""
import argparse
import sys
import tomllib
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


def unique_names(names):
    counts = Counter(name for aliases in names.values() for name in aliases)
    return {name for name, n in counts.items() if n == 1}


def existing(ref_id, tgt_id):
    """Reserve both endpoints, even for pairs superseded in the merged table."""
    folder = validate.ROOT / "analysis" / tgt_id / "match"
    merged = folder / "functions.tsv"
    rows = validate.rd(merged) if merged.exists() else []
    path = folder / f"{ref_id}.tsv"
    pairs = set()
    if path.exists():
        for row in validate.rd(path):
            if row["ref_build"] != ref_id:
                raise ValueError(f"{path}: unexpected reference {row['ref_build']}")
            pairs.add((row["target_va"], row["ref_va"]))
    if any(r["ref_build"] == ref_id and (r["target_va"], r["ref_va"]) not in pairs for r in rows):
        raise ValueError(f"{path}: missing pairs present in {merged}")
    return pairs, rows


def records(tgt_id):
    """Reserve even unnamed functions, but use only actual identities for scoring."""
    folder = validate.ROOT / "records"
    names = defaultdict(set)
    authored = set()
    for row in validate.rd(folder / "names.tsv"):
        if row["build"] != tgt_id or row["kind"] != "function":
            continue
        authored.add(row["va"])
        if row["method"] != "unnamed":
            names[row["va"]].update({row["name"], row["symbol"]} - {""})
    tested = set()
    for row in validate.rd(folder / "functions.tsv"):
        if row["build"] == tgt_id:
            authored.add(row["va"])
            if row["status"] in ("matches", "integrated"):
                tested.add(row["va"])
    library = {r["va"] for r in validate.rd(folder / "library.tsv") if r["build"] == tgt_id}
    return names, authored, tested, library


def evaluate(ref_id, tgt_id, pairs):
    """Classify completed predictions without allowing labels to influence discovery."""
    baseline, merged = existing(ref_id, tgt_id)
    used_t = {t for t, r in baseline}
    used_r = {r for t, r in baseline}
    occupied = {row["target_va"] for row in merged}
    manual, authored, tested, library = records(tgt_id)
    reserved = {row["ref_name"] for row in merged} | set().union(*manual.values())
    ref = {r["va"]: r for r in validate.rd(validate.ROOT / "analysis" / ref_id / "functions.tsv")}
    aliases = validate.names(ref_id)
    truth = validate.names(tgt_id)
    if not truth:
        truth = manual
    distinct = unique_names(aliases)
    specific = distinct & unique_names(truth)
    groups = defaultdict(Counter)
    candidates = {}
    for t, r in sorted(pairs):
        row = ref[r]
        options = (row["pdb_name"], row["map_name"])
        name = next((n for n in options if n in distinct), "")
        if (t, r) in baseline:
            group = "already matched"
        elif t in used_t or r in used_r:
            group = "endpoint conflict"
        elif t in occupied:
            group = "other reference"
        elif t in authored:
            group = "authored"
        elif t in library:
            group = "library"
        elif not name or aliases[r] & distinct & reserved:
            group = "name unavailable"
        else:
            group = "candidates"
            candidates[t, r] = (name, row["source"])

        if not truth.get(t) or not aliases.get(r):
            result = "unknown"
        else:
            common = truth[t] & aliases[r]
            result = "agree" if common & specific else ("ambiguous" if common else "disagree")
        groups["all"][result] += 1
        groups[group][result] += 1
        if t in tested:
            groups["tested subset"][result] += 1
    return candidates, groups


def report(ref_id, tgt_id, summary_only):
    analysis = validate.ROOT / "analysis"
    ref = graph(analysis / ref_id / "ghidra")
    target = graph(analysis / tgt_id / "ghidra")
    pairs = discover(ref, target)
    queue, groups = evaluate(ref_id, tgt_id, pairs)
    print(f"{tgt_id} <- {ref_id}: {len(target):,} eligible targets", file=sys.stderr)
    print(f"{'group':18} {'pairs':>7} {'agree':>7} {'ambiguous':>10} {'disagree':>9} {'unknown':>8}", file=sys.stderr)
    for label in ("all", "already matched", "endpoint conflict", "other reference", "authored",
                  "library", "name unavailable", "candidates", "tested subset"):
        if label in groups or label in ("all", "candidates"):
            g = groups[label]
            print(f"{label:18} {g.total():7} {g['agree']:7} {g['ambiguous']:10} "
                  f"{g['disagree']:9} {g['unknown']:8}", file=sys.stderr)

    if not summary_only:
        print("target_va\tref_build\tref_va\tcandidate_name\tsource\tmethods\tconfidence\tevidence")
        for (t, r), (name, source) in queue.items():
            methods = pairs[t, r]
            f = target[t]
            evidence = (f"{f.size} bytes, {f.instructions} instructions, {len(f.calls)} outgoing and "
                        f"{len(f.callers)} incoming call sites")
            confidence = "medium" if len(methods) > 1 else "low"
            print(t, ref_id, r, name, source, "+".join(sorted(methods)), confidence, evidence, sep="\t")


def main():
    with (validate.ROOT / "target.toml").open("rb") as stream:
        builds = {b["id"]: b for b in tomllib.load(stream)["build"]}
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("reference", choices=[b for b in builds if builds[b]["kind"] == "reference"])
    parser.add_argument("target", choices=builds)
    parser.add_argument("--summary-only", action="store_true", help="suppress the candidate TSV")
    args = parser.parse_args()
    if args.reference == args.target:
        parser.error("choose two different builds")
    if builds[args.reference].get("ghidra_language") != builds[args.target].get("ghidra_language"):
        parser.error("shape comparison requires the same instruction set")
    report(args.reference, args.target, args.summary_only)


if __name__ == "__main__":
    main()
