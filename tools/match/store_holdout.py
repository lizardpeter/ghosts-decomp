#!/usr/bin/env python3
"""Blind evaluation of Store MP to SP metadata matching.

    python3 tools/match/store_holdout.py --predictions > .work/store-predictions.tsv

Freeze the entire assignment before reading any labels. Do not run consolidation,
subtract matches or restrict the search to entries with known identities.
"""
import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass
from typing import NamedTuple

if __package__:
    from . import candidates as c
    from .store_queue import MP, SP
else:
    import candidates as c
    from store_queue import MP, SP


class Prediction(NamedTuple):
    mp: str
    sp: str
    methods: str
    anchors: int


@dataclass
class Assignment:
    mp: set
    sp: set
    by_mp: dict
    by_sp: dict


def predict(mp, sp):
    """Apply the unchanged Store transfer rule with no source or target labels."""
    shapes = c.discover(mp, sp)
    neighbors = c.neighbors(mp, sp, dict(shapes.keys()))
    by_mp, by_sp = {}, {}
    for t, r in shapes.keys() | neighbors.keys():
        if r in by_mp or t in by_sp or (t, r) in shapes and (t, r) in neighbors:
            raise ValueError("nonreciprocal Store predictions")
        methods = "+".join(sorted(shapes.get((t, r), {"neighbors"})))
        pair = Prediction(r, t, methods, neighbors.get((t, r), 0))
        by_mp[r] = by_sp[t] = pair
    return Assignment(set(mp), set(sp), by_mp, by_sp)


def load_graphs(without_bytes):
    def load(build):
        graph = c.graph(c.validate.ROOT / "analysis" / build / "ghidra")
        if without_bytes:
            for f in graph.values():
                f.digest = ""
        return graph

    return load(MP), load(SP)


def write_predictions(assignment):
    """A complete label-free manifest, including abstentions on either side."""
    print("mp_va\tsp_va\tmethods\tanchors")
    for va in sorted(assignment.mp):
        if pair := assignment.by_mp.get(va):
            print(*pair, sep="\t")
        else:
            print(va, "", "abstain", 0, sep="\t")
    for va in sorted(assignment.sp - assignment.by_sp.keys()):
        print("", va, "abstain", 0, sep="\t")


class Label(NamedTuple):
    cohort: str
    key: tuple
    build: str
    va: str


class Pair(NamedTuple):
    cohort: str
    key: tuple
    mp: str
    sp: str


def labels(root):
    """Only sampled comparisons, source traces and independently indexed handlers.

    Never accept names from the ordinary content or order matcher as labels.
    Names remain qualified, case-sensitive and exact within their library/source.
    """
    for r in c.validate.rd(root / "records/library_tests.tsv"):
        yield Label("sample", (r["library"], r["suite"], r["source"], r["name"]), r["build"], r["va"])
    for r in c.validate.rd(root / "records/library.tsv"):
        if r["how"] == "trace":
            yield Label("trace", (r["library"], r["source"], r["name"]), r["build"], r["va"])
    for build in (MP, SP):
        for r in c.validate.rd(root / "analysis" / build / "library/catches.tsv"):
            yield Label("handler", (r["source"], r["line"], r["api"], r["catch"]), build, r["va"])


def pair_labels(rows):
    """Join on identity alone. Reject duplicate labels and competing address owners."""
    groups = defaultdict(lambda: {MP: [], SP: []})
    counts = Counter()
    for cohort, key, build, va in rows:
        if build not in (MP, SP):
            continue
        if not va or not all(s.strip() for s in key):
            raise ValueError(f"empty {cohort} label")
        groups[cohort, key][build].append(va)
        counts[build, va] += 1
    omitted = defaultdict(Counter)
    pairs = []
    for (cohort, key), sides in sorted(groups.items()):
        if any(len(side) > 1 or any(counts[b, v] > 1 for v in side) for b, side in sides.items()):
            omitted[cohort]["ambiguous"] += 1
        elif not sides[SP]:
            omitted[cohort]["MP only"] += 1
        elif not sides[MP]:
            omitted[cohort]["SP only"] += 1
        else:
            pairs.append(Pair(cohort, key, sides[MP][0], sides[SP][0]))
    return pairs, omitted


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--without-bytes", action="store_true", help="control with all body digests removed")
    parser.add_argument("--predictions", action="store_true", help="emit only the blind prediction manifest")
    args = parser.parse_args()
    mp, sp = load_graphs(args.without_bytes)
    assignment = predict(mp, sp)
    write_predictions(assignment)


if __name__ == "__main__":
    main()
