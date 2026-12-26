#!/usr/bin/env python3
"""Blind evaluation of Store MP to SP metadata matching.

    python3 tools/match/store_holdout.py --predictions > .work/store-predictions.tsv

Freeze the entire assignment before reading any labels. Do not run consolidation,
subtract matches or restrict the search to entries with known identities.
"""
import argparse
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
