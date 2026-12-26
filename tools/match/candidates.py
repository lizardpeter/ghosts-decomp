#!/usr/bin/env python3
"""Propose additional function pairs from the tracked Ghidra metadata alone.

    python3 tools/match/candidates.py iw6_ds_ps4 iw6_ds_xb3 --summary-only
    python3 tools/match/candidates.py iw6_ds_ps4 iw6mp64_MSStore_ship > .work/candidates.tsv

The review queue goes to stdout and evaluation to stderr. Never redirect the
queue into analysis/ or records/.

Discovery ignores target names, records and existing matches. Only --via uses
symbols, from two references. A pair is a lead for review, never an automatic
identification.
"""
import argparse
import sys
import tomllib
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from typing import NamedTuple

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
    return {p: votes[p] for p in unopposed(votes)}


def unopposed(pairs):
    targets = Counter(t for t, r in pairs)
    refs = Counter(r for t, r in pairs)
    return [(t, r) for t, r in pairs if targets[t] == refs[r] == 1]


def neighborhood_index(functions, anchors):
    """Index full multisets of anchored edges, preserving direction, kind and repetitions."""
    index = {}
    for va, f in functions.items():
        edges = []
        for direction, sites in (("in", f.callers), ("out", f.calls)):
            edges.extend((direction, kind, anchors[w]) for _, kind, w in sites if w in anchors)
        if len(edges) < 2:
            continue
        # Include all incoming sites in the count. Inlining can change the number
        # of outgoing calls to functions we have no way to compare.
        key = (len(f.callers), tuple(sorted(edges)))
        index[key] = None if key in index else va
    return index


def neighbors(reference, target, anchors, *, cross_arch=False):
    """One round only. Never let a new graph prediction support another prediction."""
    ref_anchors = {r: r for r in anchors.values()}
    if len(ref_anchors) != len(anchors):
        raise ValueError("expected one-to-one anchors")
    ref = neighborhood_index(reference, ref_anchors)
    found = {}
    for key, t in neighborhood_index(target, anchors).items():
        r = ref.get(key)
        if not t or not r or t in anchors or r in ref_anchors:
            continue
        edges = key[1]
        support = len({w for direction, kind, w in edges})
        left, right = target[t], reference[r]
        if support < 3:
            # With just two neighbors insist on a caller AND a callee, and
            # preserve the full function shape and number of outgoing sites.
            if (support != 2 or cross_arch or len({d for d, _, _ in edges}) != 2 or
                    left.shape != right.shape or len(left.calls) != len(right.calls)):
                continue
        limit = 2.5 if cross_arch else 1.25
        if any(max(x, y) > limit * min(x, y) for x, y in zip(left.shape, right.shape)):
            continue
        found[t, r] = support
    return found


def bridge_links(ref_names, via_names):
    """Map a second reference to the first by unambiguous aliases in both."""
    def owners(names):
        result = {}
        for va, aliases in names.items():
            for alias in aliases:
                result[alias] = va if alias not in result else None
        return result

    left, right = owners(ref_names), owners(via_names)
    pairs = {(v, left[name]) for name, v in right.items() if v and left.get(name)}
    # Two different unique aliases of one folded body can point to distinct
    # bodies in the other build. Drop the whole conflict in either direction.
    return dict(unopposed(pairs))


def reference_links(ref_id, via_id, ref, via):
    """Check global name uniqueness before removing thunks and folded sources."""
    left, left_folded = validate.symbol_index(ref_id)
    right, right_folded = validate.symbol_index(via_id)
    return {v: r for v, r in bridge_links(left, right).items()
            if v in via and r in ref and v not in right_folded and r not in left_folded}


def via_neighbors(ref, target, via, direct, links):
    """Project same-architecture anchors into a different instruction set.

    The target has supplied no labels. Keep previous proposals out of the
    review queue, even if their particular symbol did not map across builds.
    """
    projected = {t: links[v] for t, v in direct.items() if v in links}
    support = neighbors(ref, target, projected, cross_arch=True)
    earlier = neighbors(via, target, direct)
    used_t = {t for t, v in earlier}
    used_r = {links[v] for t, v in earlier if v in links}
    residual = {p: n for p, n in support.items() if p[0] not in direct}
    overlap = {p for p in residual if p[0] in used_t or p[1] in used_r}
    return residual, overlap, len(projected)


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
            names[row["va"]].update({row["name"].strip(), row["symbol"].strip()} - {""})
    tested = set()
    for row in validate.rd(folder / "functions.tsv"):
        if row["build"] == tgt_id:
            authored.add(row["va"])
            if row["status"] in ("matches", "integrated"):
                tested.add(row["va"])
    library = {r["va"] for r in validate.rd(folder / "library.tsv") if r["build"] == tgt_id}
    return names, authored, tested, library


def evaluate(ref_id, tgt_id, pairs, *, overlap=()):
    """Classify completed predictions without allowing labels to influence discovery."""
    baseline, merged = existing(ref_id, tgt_id)
    used_t = {t for t, r in baseline}
    used_r = {r for t, r in baseline}
    occupied = {row["target_va"] for row in merged}
    manual, authored, tested, library = records(tgt_id)
    reserved = {row["ref_name"] for row in merged} | set().union(*manual.values())
    ref = {r["va"]: r for r in validate.rd(validate.ROOT / "analysis" / ref_id / "functions.tsv")}
    aliases, folded = validate.symbol_index(ref_id)
    truth = validate.names(tgt_id)
    for t, labels in manual.items():
        truth.setdefault(t, labels)
    distinct = unique_names(aliases)
    specific = distinct & unique_names(truth)
    groups = defaultdict(Counter)
    candidates = {}
    for t, r in sorted(pairs):
        row = ref[r]
        options = (row["pdb_name"].strip(), row["map_name"].strip())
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
        elif (t, r) in overlap:
            group = "prior neighbors"
        elif r in folded:
            group = "folded source"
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


class Candidate(NamedTuple):
    target_va: str
    ref_build: str
    ref_va: str
    candidate_name: str
    source: str
    methods: str
    confidence: str
    evidence: str


def row(target, pair, ref_id, identity, methods, *, support=0, via_id=None):
    t, r = pair
    name, source = identity
    f = target[t]
    evidence = (f"{f.size} bytes, {f.instructions} instructions, {len(f.calls)} outgoing and "
                f"{len(f.callers)} incoming call sites")
    if support:
        evidence += f", {support} distinct anchored neighbors"
        if via_id:
            evidence += f" via {via_id}"
    confidence = "medium" if len(methods) > 1 else "low"
    return Candidate(t, ref_id, r, name, source, "+".join(sorted(methods)), confidence, evidence)


def emit(rows):
    print(*Candidate._fields, sep="\t")
    for item in rows:
        print(*item, sep="\t")


def report(ref_id, tgt_id, summary_only, *, use_neighbors=False, via_id=None):
    analysis = validate.ROOT / "analysis"
    ref = graph(analysis / ref_id / "ghidra")
    target = graph(analysis / tgt_id / "ghidra")
    via = graph(analysis / via_id / "ghidra") if via_id else ref
    pairs = discover(via, target)
    overlap = set()
    support = {}
    if use_neighbors or via_id:
        anchors = dict(pairs.keys())
        if via_id:
            links = reference_links(ref_id, via_id, ref, via)
            support, overlap, n = via_neighbors(ref, target, via, anchors, links)
            print(f"Projected {n:,} of {len(anchors):,} shape anchors via {via_id}", file=sys.stderr)
        else:
            support = neighbors(ref, target, anchors)
            print(f"Using {len(anchors):,} fixed shape anchors", file=sys.stderr)
        pairs = {pair: {"neighbors"} for pair in support}
    queue, groups = evaluate(ref_id, tgt_id, pairs, overlap=overlap)
    print(f"{tgt_id} <- {ref_id}: {len(target):,} eligible targets", file=sys.stderr)
    print(f"{'group':18} {'pairs':>7} {'agree':>7} {'ambiguous':>10} {'disagree':>9} {'unknown':>8}", file=sys.stderr)
    for label in ("all", "already matched", "endpoint conflict", "other reference", "authored",
                  "library", "prior neighbors", "folded source", "name unavailable", "candidates", "tested subset"):
        if label in groups or label in ("all", "candidates"):
            g = groups[label]
            print(f"{label:18} {g.total():7} {g['agree']:7} {g['ambiguous']:10} "
                  f"{g['disagree']:9} {g['unknown']:8}", file=sys.stderr)

    if not summary_only:
        emit(row(target, p, ref_id, identity, pairs[p], support=support.get(p, 0), via_id=via_id)
             for p, identity in queue.items())


def main():
    with (validate.ROOT / "target.toml").open("rb") as stream:
        builds = {b["id"]: b for b in tomllib.load(stream)["build"]}
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    references = [b for b in builds if builds[b]["kind"] == "reference"]
    parser.add_argument("reference", choices=references)
    parser.add_argument("target", choices=builds)
    parser.add_argument("--summary-only", action="store_true", help="suppress the candidate TSV")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--neighbors", action="store_true",
                      help="show only additional candidates supported by anchored call edges")
    mode.add_argument("--via", choices=references,
                      help="compare different architectures via a reference matching the target architecture")
    args = parser.parse_args()
    if args.reference == args.target:
        parser.error("choose two different builds")
    target_arch = builds[args.target].get("ghidra_language")
    if args.via and (args.via == args.target or builds[args.via].get("ghidra_language") != target_arch):
        parser.error("--via must be a separate reference with the target instruction set")
    cross_arch = builds[args.reference].get("ghidra_language") != target_arch
    if cross_arch and not args.via:
        parser.error("comparing different instruction sets requires --via")
    if args.via and not cross_arch:
        parser.error("use --neighbors when both builds have the same instruction set")
    report(args.reference, args.target, args.summary_only, use_neighbors=args.neighbors, via_id=args.via)


if __name__ == "__main__":
    main()
