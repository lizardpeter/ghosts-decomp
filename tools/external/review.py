#!/usr/bin/env python3
"""Replay trace and sample annotations on an earlier library table and list the changes.

    git show HEAD~1:records/library.tsv > .work/before.tsv
    python3 tools/external/review.py .work/before.tsv > .work/changes.tsv

Use a baseline from the same extent run. Changes to unrelated identifications
or the underlying library inventory stop the comparison.
"""
import argparse
import csv
import sys
from pathlib import Path

if __package__:
    from . import samples, source_traces
else:
    import samples
    import source_traces

HEADER = ("build", "va", "library", "change", "prior_name", "name", "evidence", "suite", "source", "definition")


def index(lines):
    rows = {}
    for row in csv.DictReader(lines, delimiter="\t", quoting=csv.QUOTE_NONE):
        key = row["build"], row["va"]
        if key in rows:
            raise ValueError(f"duplicate library address {key}")
        rows[key] = row
    return rows


def changes(before, current, traces, tests, root=source_traces.ROOT):
    """Check the entire table, including rows not covered by the new evidence."""
    original, final = index(before), index(current)
    expected = samples.overlay(source_traces.overlay(before, traces), tests, root)
    if expected != current:
        difference = sorted(set(expected) ^ set(current))
        example = difference[0] if difference else "row order"
        raise ValueError(f"library changes outside the supplied evidence, starting with {example}")
    rows = []
    for key, row in final.items():
        prior = original.get(key)
        if prior == row:
            continue
        old = prior["name"] if prior else ""
        if not prior:
            action = "new attribution"
        elif not old:
            action = "new name"
        elif old != row["name"]:
            action = "correction"
        else:
            action = "evidence update"
        trace = traces.get(key)
        rows.append((*key, row["library"], action, old, row["name"], row["how"],
                     tests.get(key, {}).get("suite", ""), row["source"], trace.definition if trace else ""))
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path, help="previous library.tsv from the same builds")
    args = parser.parse_args()
    current = source_traces.ROOT / "records/library.tsv"
    try:
        rows = changes(args.before.read_text().splitlines(), current.read_text().splitlines(),
                       source_traces.scan(), samples.cases())
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    writer = csv.writer(sys.stdout, delimiter="\t", lineterminator="\n")
    writer.writerow(HEADER)
    writer.writerows(rows)


if __name__ == "__main__":
    main()
