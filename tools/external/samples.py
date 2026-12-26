"""Keep sampled upstream identities in the library table, independent of matcher scores.

The cases in tests/external/verify.py use these exact addresses. A record here
establishes neither an exhaustive equivalence proof nor a reconstruction.
"""
import re

if __package__:
    from .source_traces import ROOT, read_rows
else:
    from source_traces import ROOT, read_rows


def cases(root=ROOT):
    result = {}
    for r in read_rows(root / "records/library_tests.tsv"):
        key = r["build"], r["va"]
        if key in result:
            raise ValueError(f"duplicate test address {key}")
        text = (root / "external" / r["source"]).read_text(errors="replace")
        if not re.search(r'\b' + re.escape(r["name"]) + r'\s*\(', text):
            raise ValueError(f"{key}: {r['name']} absent from {r['source']}")
        result[key] = r
    return result


def overlay(lines, tests):
    """Keep corroborating identifications, fill gaps and correct the known FLAC direction error."""
    remaining = dict(tests)
    output = [lines[0]]
    for row in lines[1:]:
        build, va, library, how, name, source, score, upstream = row.split("\t")
        case = remaining.pop((build, va), None)
        if not case:
            if how == "sample":
                raise ValueError(f"{build} {va}: sampled function without a test")
        else:
            if case["library"] != library or upstream != "yes":
                raise ValueError(f"{build} {va}: wrong library for {case['name']}")
            if name and name != case["name"] and not (
                    name == "FLAC__lpc_compute_residual_from_qlp_coefficients_wide"
                    and case["name"] == "FLAC__lpc_restore_signal_wide"):
                raise ValueError(f"{build} {va}: review {name} vs {case['name']}")
            if name != case["name"] or how == "sample":
                row = "\t".join((build, va, library, "sample", case["name"], case["source"], "", upstream))
        output.append(row)
    if remaining:
        raise ValueError(f"missing library attributions for {sorted(remaining)}")
    return output


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    path = ROOT / "records/library.tsv"
    lines = path.read_text().splitlines()
    updated = overlay(lines, cases())
    if args.write:
        path.write_text("\n".join(updated) + "\n")
    elif lines != updated:
        raise SystemExit("stale library test names. Run tools/external/samples.py --write")
