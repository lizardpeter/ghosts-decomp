#!/usr/bin/env python3
"""Consolidate the Store review queues, including named, tested MP sources for SP.

    python3 tools/match/store_queue.py iw6mp64_MSStore_ship > .work/store-mp.tsv
    python3 tools/match/store_queue.py iw6sp64_MSStore_ship > .work/store-sp.tsv

No generated files or records are written. A source status never transfers to its target.
"""
import argparse
import sys
from collections import Counter, defaultdict

if __package__:
    from . import candidates as c
else:
    import candidates as c


SERVER = "iw6_ds_ps4"
MP = "iw6mp64_MSStore_ship"
SP = "iw6sp64_MSStore_ship"
CLIENT = {MP: "x360_mp_0909", SP: "x360_sp_0909"}


def from_references(tgt_id, target):
    """The three passes from candidates.py, sharing the large graphs."""
    analysis = c.validate.ROOT / "analysis"
    server = c.graph(analysis / SERVER / "ghidra")
    shapes = c.discover(server, target)
    direct = dict(shapes.keys())
    neighbors = c.neighbors(server, target, direct)
    combined = {**shapes, **{pair: {"neighbors"} for pair in neighbors}}
    queue, _ = c.evaluate(SERVER, tgt_id, combined)
    for p, identity in queue.items():
        yield c.row(target, p, SERVER, identity, combined[p], support=neighbors.get(p, 0))

    client_id = CLIENT[tgt_id]
    client = c.graph(analysis / client_id / "ghidra")
    left = {v: a for v, a in c.validate.names(client_id).items() if v in client}
    right = {v: a for v, a in c.validate.names(SERVER).items() if v in server}
    support, overlap, _ = c.via_neighbors(client, target, server, direct, c.bridge_links(left, right))
    queue, _ = c.evaluate(client_id, tgt_id, support, overlap=overlap)
    for p, identity in queue.items():
        yield c.row(target, p, client_id, identity, {"neighbors"}, support=support[p], via_id=SERVER)


def tested_identities():
    """Require an unambiguous authored name on a tested MP function outside the libraries."""
    names, _, tested, library = c.records(MP)
    distinct = c.unique_names(names)
    identities = defaultdict(set)
    for r in c.validate.rd(c.validate.ROOT / "records" / "names.tsv"):
        if (r["build"] == MP and r["kind"] == "function" and r["method"] != "unnamed"
                and r["va"] in tested and r["va"] not in library and r["name"] in distinct):
            identities[r["va"]].add((r["name"], r["source"]))
    return {v: next(iter(rows)) for v, rows in identities.items() if len(rows) == 1}


def from_mp(target):
    mp = c.graph(c.validate.ROOT / "analysis" / MP / "ghidra")
    shapes = c.discover(mp, target)
    support = c.neighbors(mp, target, dict(shapes.keys()))
    print(f"MP to SP: {len(shapes):,} shapes, {len(support):,} graph pairs", file=sys.stderr)
    names = tested_identities()
    for t, r in sorted(shapes.keys() | support.keys()):
        if r not in names:
            continue
        p = t, r
        row = c.row(target, p, MP, names[r], shapes.get(p, {"neighbors"}), support=support.get(p, 0))
        yield row._replace(evidence=row.evidence + ", tested MP source only")


def consolidate(tgt_id, rows):
    """Suppress disputed targets or aliases. Report agreement with earlier generated matches separately."""
    manual, authored, _, library = c.records(tgt_id)
    _, existing = c.existing(SERVER, tgt_id)
    matched = {r["target_va"]: r for r in existing}
    reference_ids = {SERVER, CLIENT[tgt_id]} | {r["ref_build"] for r in existing}
    names = {b: c.validate.names(b) for b in sorted(reference_ids)}
    if tgt_id == SP:
        names[MP] = c.records(MP)[0]
    unique = {b: c.unique_names(aliases) for b, aliases in names.items()}

    def aliases(build, va):
        return names[build].get(va, set()) & unique[build]

    reserved = set().union(*manual.values())
    for old in existing:
        reserved.add(old["ref_name"])
        reserved.update(aliases(old["ref_build"], old["ref_va"]))

    stats = Counter()
    by_target = defaultdict(list)
    owners = defaultdict(set)
    for item in rows:
        t = item.target_va
        labels = aliases(item.ref_build, item.ref_va)
        if item.candidate_name not in labels:
            raise ValueError(f"{item.ref_build} {item.ref_va}: nonunique candidate name")
        if t in matched:
            old = matched[t]
            other = aliases(old["ref_build"], old["ref_va"])
            if not other:
                stats["existing ambiguous"] += 1
            else:
                stats["existing agreement" if labels & other else "existing disagreement"] += 1
        elif t in authored or t in library:
            stats["reserved target"] += 1
        elif labels & reserved:
            stats["reserved name"] += 1
        else:
            by_target[t].append((item, labels))
            for label in labels:
                owners[label].add(t)

    queue = []
    for t, proposals in sorted(by_target.items()):
        if any(len(owners[n]) > 1 for _, labels in proposals for n in labels):
            stats["alias conflict"] += 1
            continue
        if not set.intersection(*(labels for _, labels in proposals)):
            stats["target conflict"] += 1
            continue
        item = proposals[0][0]  # a symbol reference precedes the MP transfer
        if len(proposals) > 1:
            stats["corroborated"] += 1
            extra = proposals[1][0]
            item = item._replace(evidence=item.evidence + f", also {extra.ref_build} {extra.ref_va}")
        queue.append(item)
    return queue, stats


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("target", choices=CLIENT)
    parser.add_argument("--summary-only", action="store_true")
    args = parser.parse_args()
    target = c.graph(c.validate.ROOT / "analysis" / args.target / "ghidra")
    rows = list(from_references(args.target, target))
    if args.target == SP:
        rows.extend(from_mp(target))
    queue, stats = consolidate(args.target, rows)
    print(f"{args.target}: {len(queue):,} review candidates by reference "
          f"{dict(Counter(item.ref_build for item in queue))}", file=sys.stderr)
    if stats:
        print(dict(sorted(stats.items())), file=sys.stderr)
    if not args.summary_only:
        c.emit(queue)


if __name__ == "__main__":
    main()
