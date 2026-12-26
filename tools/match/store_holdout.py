#!/usr/bin/env python3
"""Blind evaluation of Store MP to SP metadata matching.

    python3 tools/match/store_holdout.py --predictions > .work/store-predictions.tsv
    python3 tools/match/store_holdout.py
    python3 tools/match/store_holdout.py --without-bytes
    python3 tools/match/store_holdout.py --details > .work/store-heldout.tsv

Freeze the entire assignment before reading any labels. Do not run consolidation,
subtract matches or restrict the search to entries with known identities.
"""
import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass
from io import StringIO
from pathlib import Path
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
        if r in by_mp or t in by_sp or ((t, r) in shapes and (t, r) in neighbors):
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


def write_predictions(assignment, stream=None):
    """A complete label-free manifest, including abstentions on either side."""
    print("mp_va\tsp_va\tmethods\tanchors", file=stream)
    for va in sorted(assignment.mp):
        if pair := assignment.by_mp.get(va):
            print(*pair, sep="\t", file=stream)
        else:
            print(va, "", "abstain", 0, sep="\t", file=stream)
    for va in sorted(assignment.sp - assignment.by_sp.keys()):
        print("", va, "abstain", 0, sep="\t", file=stream)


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


def pair_labels(rows, previous=None):
    """Join on identity alone. Reject duplicate labels and competing address owners.

    For a prospective check, reserve every name and address in the earlier sample
    inventory. Switching suites, moving an entry or relabelling it is not a new case.
    """
    if previous is not None:
        old_names, old_addresses = set(), set()
        for r in previous:
            if r["build"] in (MP, SP):
                old_names.add((r["library"], r["name"]))
                old_addresses.add((r["build"], r["va"]))
        if not old_addresses:
            raise ValueError("previous test inventory has no Store rows")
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
        if previous is not None:
            if cohort != "sample" or (key[0], key[-1]) in old_names:
                continue
            if any((b, v) in old_addresses for b, side in sides.items() for v in side):
                continue
            cohort = "sample-new"
        if any(len(side) > 1 or any(counts[b, v] > 1 for v in side) for b, side in sides.items()):
            omitted[cohort]["ambiguous"] += 1
        elif not sides[SP]:
            omitted[cohort]["MP only"] += 1
        elif not sides[MP]:
            omitted[cohort]["SP only"] += 1
        else:
            pairs.append(Pair(cohort, key, sides[MP][0], sides[SP][0]))
    return pairs, omitted


class Observation(NamedTuple):
    cohort: str
    label: str
    mp_va: str
    sp_va: str
    predicted_sp: str
    predicted_mp: str
    mp_to_sp: str
    sp_to_mp: str
    mp_methods: str
    sp_methods: str
    shape_signal: str
    shared_keys: int
    unique_keys: int
    best_mp_hits: int
    best_sp_hits: int
    best_mp_owners: int
    best_sp_owners: int


def key_index(graph):
    """Count all occurrences, including unlabelled distractors and repeated sites."""
    keys = defaultdict(set)
    hits = Counter()
    for key, va in c.fingerprints(graph):
        keys[va].add(key)
        hits[key] += 1
    owners = Counter(key for owned in keys.values() for key in owned)
    return keys, hits, owners


def outcome(found, expected):
    if not found:
        return "abstain"
    return "correct" if found == expected else "wrong"


def score(assignment, pairs, mp_index, sp_index):
    """Diagnostics only. Never rerank, fill a missing selection or choose between ties."""
    mp_keys, mp_hits, mp_owners = mp_index
    sp_keys, sp_hits, sp_owners = sp_index
    results = []
    for cohort, label, r, t in pairs:
        forward = assignment.by_mp.get(r)
        reverse = assignment.by_sp.get(t)
        predicted_sp = forward.sp if forward else ""
        predicted_mp = reverse.mp if reverse else ""
        shared = mp_keys.get(r, set()) & sp_keys.get(t, set())
        sizes = [(mp_hits[k] * sp_hits[k], mp_hits[k], sp_hits[k], mp_owners[k], sp_owners[k]) for k in shared]
        unique = sum(size[0] == 1 for size in sizes)
        _, m, s, mo, so = min(sizes, default=(0, 0, 0, 0, 0))
        if r not in assignment.mp or t not in assignment.sp:
            signal = "missing"
        elif unique:
            # A unique key can still lose to a competing vote on either endpoint.
            signal = "unique" if forward and forward.sp == t and forward.methods != "neighbors" else "contested"
        elif shared:
            signal = "collision"
        else:
            signal = "none"
        results.append(Observation(cohort, " | ".join(label), r, t, predicted_sp, predicted_mp,
                                   outcome(predicted_sp, t), outcome(predicted_mp, r),
                                   forward.methods if forward else "", reverse.methods if reverse else "",
                                   signal, len(shared), unique, m, s, mo, so))
    return results


def percent(n, total):
    return f"{100 * n / total:.2f}" if total else "n/a"


def summary(results, omitted, mode, *, header=True):
    """Coverage includes wrong selections. Precision excludes abstentions."""
    if header:
        print("mode", "cohort", "direction", "pairs", "correct", "wrong", "abstain", "precision_pct", "coverage_pct",
              "shape_picks", "graph_picks", "unique", "contested", "collision", "none", "missing",
              "mp_only", "sp_only", "ambiguous", sep="\t")
    cohorts = set(omitted) | {r.cohort for r in results}
    for cohort in sorted(cohorts, key=lambda group: (not group.startswith("sample"), group)):
        rows = [r for r in results if r.cohort == cohort]
        signals = Counter(r.shape_signal for r in rows)
        excluded = omitted.get(cohort, Counter())
        for direction, methods in (("mp_to_sp", "mp_methods"), ("sp_to_mp", "sp_methods")):
            graph_picks = sum(getattr(r, methods) == "neighbors" for r in rows)
            counts = Counter(getattr(r, direction) for r in rows)
            picked = counts["correct"] + counts["wrong"]
            print(mode, cohort, direction, len(rows), counts["correct"], counts["wrong"], counts["abstain"],
                  percent(counts["correct"], picked), percent(picked, len(rows)),
                  picked - graph_picks, graph_picks, signals["unique"], signals["contested"],
                  signals["collision"], signals["none"], signals["missing"],
                  excluded["MP only"], excluded["SP only"], excluded["ambiguous"], sep="\t")


def freeze(without_bytes, manifest):
    mp, sp = load_graphs(without_bytes)
    assignment = predict(mp, sp)
    if manifest:
        current = StringIO()
        write_predictions(assignment, current)
        if current.getvalue().encode() != manifest.read_bytes():
            raise ValueError(f"predictions changed since {manifest}, no labels scored")
    return assignment, mp, sp


def compare(folder, details):
    """Check both published manifests first, then score against the same label snapshot."""
    runs = {
        "default": freeze(False, folder / "store-predictions.tsv"),
        "no-digest": freeze(True, folder / "store-nobytes.tsv"),
    }
    inventory = list(labels(c.validate.ROOT))
    pairs, omitted = pair_labels(inventory)
    fresh, exclusions = pair_labels(inventory, c.validate.rd(folder / "labels-before.tsv"))
    new_keys = {(p.mp, p.sp) for p in fresh}
    omitted.update(exclusions)
    omitted.setdefault("sample-new", Counter())
    if details:
        print("mode", "new_sample", *Observation._fields, sep="\t")
    for i, (mode, (assignment, mp, sp)) in enumerate(runs.items()):
        results = score(assignment, pairs, key_index(mp), key_index(sp))
        if details:
            for r in results:
                print(mode, int((r.mp_va, r.sp_va) in new_keys), *r, sep="\t")
        else:
            subset = [r._replace(cohort="sample-new") for r in results if (r.mp_va, r.sp_va) in new_keys]
            summary(results + subset, omitted, mode, header=i == 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--without-bytes", action="store_true", help="control with all body digests removed")
    parser.add_argument("--check-manifest", type=Path,
                        help="require exact agreement with an earlier --predictions file before scoring")
    parser.add_argument("--new-since", type=Path, metavar="PREVIOUS_TESTS",
                        help="score only new sampled names and endpoints absent from a prior library_tests.tsv")
    parser.add_argument("--compare", type=Path, metavar="DIR",
                        help="compare store-predictions.tsv and store-nobytes.tsv with labels-before.tsv in DIR")
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--predictions", action="store_true", help="emit only the blind prediction manifest")
    output.add_argument("--details", action="store_true", help="one row per held-out pair instead of totals")
    args = parser.parse_args()
    try:
        if args.compare:
            if args.without_bytes or args.predictions or args.check_manifest or args.new_since:
                parser.error("--compare takes only the optional --details flag")
            return compare(args.compare, args.details)
        assignment, mp, sp = freeze(args.without_bytes, args.check_manifest)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    if args.predictions:
        write_predictions(assignment)
        return

    # Label access starts only after the full, unrestricted search has finished.
    previous = c.validate.rd(args.new_since) if args.new_since else None
    pairs, omitted = pair_labels(labels(c.validate.ROOT), previous)
    results = score(assignment, pairs, key_index(mp), key_index(sp))
    if args.details:
        print(*Observation._fields, sep="\t")
        for result in results:
            print(*result, sep="\t")
    else:
        if args.new_since and not results and not omitted:
            omitted["sample-new"] = Counter()
        summary(results, omitted, "no-digest" if args.without_bytes else "default")


if __name__ == "__main__":
    main()
