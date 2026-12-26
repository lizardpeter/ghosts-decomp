"""Keep sampled upstream identities in the library table, independent of matcher scores.

The cases in tests/external/verify.py use these exact addresses. A record here
establishes neither an exhaustive equivalence proof nor a reconstruction.
"""
import re
from pathlib import Path
from collections import Counter

if __package__:
    from .source_traces import ROOT, read_rows
else:
    from source_traces import ROOT, read_rows


def database_pair(symbols, modules, name, source):
    """A folded alias or two separate implementations in corresponding zlib modules."""
    plain = name.removeprefix("db_")
    if symbols.get(name, set()) & symbols.get(plain, set()):
        return True
    filename = Path(source).name
    return (source == f"zlib-1.1.4/{filename}"
            and len(symbols.get(name, ())) == len(symbols.get(plain, ())) == 1
            and modules.get(name) == {f"db_zlib/db_{filename}"}
            and modules.get(plain) == {f"zlib/{filename}"})


def cases(root=ROOT):
    result = {}
    symbols = None
    for r in read_rows(root / "records/library_tests.tsv"):
        key = r["build"], r["va"]
        if key in result:
            raise ValueError(f"duplicate test address {key}")
        text = (root / "external" / r["source"]).read_text(errors="replace")
        name = r["name"]
        if r["library"] == "zlib" and name.startswith("db_"):
            if symbols is None:
                symbols, modules = {}, {}
                for symbol in read_rows(root / "analysis/iw6_ds_ps4/pdb/functions.tsv"):
                    symbols.setdefault(symbol["name"], set()).add(symbol["va"])
                    modules.setdefault(symbol["name"], set()).add(symbol.get("module_source"))
            plain = name.removeprefix("db_")
            if not database_pair(symbols, modules, name, r["source"]):
                raise ValueError(f"{key}: no folded reference alias or matching database module for {name}")
            name = plain
        if not re.search(r'\b' + re.escape(name) + r'\s*\(', text):
            raise ValueError(f"{key}: {r['name']} absent from {r['source']}")
        result[key] = r
    return result


def same_body(key, case, tests, present, root):
    """A second build can lack the surrounding library cluster. Require an identical known body."""
    def signature(build, va):
        path = root / "analysis" / build / "functions.tsv"
        row = next(r for r in read_rows(path) if r["va"] == va)
        return row["size"], row["instructions"], row["bytes_sha256"]

    for other in present:
        if other[0] == key[0] or tests[other]["name"] != case["name"]:
            continue
        if tests[other]["source"] != case["source"] or tests[other]["library"] != case["library"]:
            continue
        size, count, digest = signature(*other)
        if int(count) >= 8 and digest and signature(*key) == (size, count, digest):
            return True
    return False


def jpeg_block(key, case, tests, present, root):
    """The MP block decoder is absent from the initial library extent.
    Require both scan loops to call it and the inverse DCT, and all four
    refill sites to point at the tested entropy reader.
    """
    build, va = key
    if (case["name"] != "decode_block" or case["library"] != "stb_image"
            or case["source"] != "stb_image-1.33/stb_image.c"):
        return False
    neighbors = {"parse_entropy_coded_data", "idct_block", "grow_buffer_unsafe"}
    anchors = {r["name"]: v for (b, v), r in tests.items()
               if b == build and (b, v) in present and r["source"] == case["source"] and r["name"] in neighbors}
    if anchors.keys() != neighbors:
        return False
    scan = anchors["parse_entropy_coded_data"]
    refill = anchors["grow_buffer_unsafe"]
    idct = anchors["idct_block"]
    calls = Counter((r["caller"], r["callee"], r["kind"]) for r in
                    read_rows(root / "analysis" / build / "ghidra/callgraph.tsv")
                    if r["caller"] in (va, scan) or r["callee"] == va)
    return calls == Counter({(scan, va, "call"): 2, (scan, idct, "call"): 2,
                             (scan, refill, "call"): 2, (va, refill, "call"): 4})


# Exact outgoing calls to separately sampled bitreader functions. The
# stream decoder entry points lie outside the original cluster in both builds.
DECODER_CALLS = {
    "FLAC__stream_decoder_get_decode_position": {"is_consumed_byte_aligned": 1,
                                                 "get_input_bits_unconsumed": 1},
    "find_metadata_": {"read_raw_uint32": 4, "skip_byte_block_aligned_no_crc": 1},
    "frame_sync_": {"is_consumed_byte_aligned": 1, "bits_left_for_byte_alignment": 1,
                    "read_raw_uint32": 3},
}


def decoder_anchors(tests, present, root):
    """Require the complete pattern, including multiplicity and edge kind."""
    accepted = set()
    for build in {b for (b, v), case in tests.items() if case["name"] in DECODER_CALLS}:
        readers = {v: r["name"].removeprefix("FLAC__bitreader_") for (b, v), r in tests.items()
                   if b == build and (b, v) in present and r["library"] == "flac"
                   and r["source"] == "flac-1.2.1/src/libFLAC/bitreader.c"
                   and r["name"].startswith("FLAC__bitreader_")}
        expected = {v: DECODER_CALLS[r["name"]] for (b, v), r in tests.items()
                    if b == build and r["name"] in DECODER_CALLS and r["library"] == "flac"
                    and r["source"] == "flac-1.2.1/src/libFLAC/stream_decoder.c"}
        observed = {v: Counter() for v in expected}
        for row in read_rows(root / "analysis" / build / "ghidra/callgraph.tsv"):
            if row["caller"] in observed:
                target = readers.get(row["callee"]) if row["kind"] == "call" else None
                observed[row["caller"]][target] += 1
        accepted.update((build, v) for v in observed if observed[v] == expected[v])
    return accepted


# The original content score can conflate nearby functions. Keep this
# allowlist narrow so future discrepancies continue to stop regeneration.
CORRECTIONS = {
    "FLAC__crc8_update_block": "FLAC__crc8",
    "FLAC__lpc_compute_residual_from_qlp_coefficients_wide": "FLAC__lpc_restore_signal_wide",
    "FLAC__bitreader_free": "FLAC__bitreader_delete",
}


def overlay(lines, tests, root=ROOT):
    """Keep corroborating identifications, fill gaps and correct reviewed FLAC misidentifications."""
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
            if name and name != case["name"] and CORRECTIONS.get(name) != case["name"]:
                raise ValueError(f"{build} {va}: review {name} vs {case['name']}")
            if name != case["name"] or how == "sample":
                row = "\t".join((build, va, library, "sample", case["name"], case["source"], "", upstream))
        output.append(row)
    present = tests.keys() - remaining.keys()
    anchored = decoder_anchors(tests, present, root)
    for key, case in tests.items():
        if case["name"] in DECODER_CALLS and key not in anchored:
            raise ValueError(f"{key}: missing bitreader call evidence")
    for key, case in remaining.items():
        if not (key in anchored or same_body(key, case, tests, present, root)
                or jpeg_block(key, case, tests, present, root)):
            raise ValueError(f"missing independent library attribution for {key}")
        output.append("\t".join((*key, case["library"], "sample", case["name"], case["source"], "", "yes")))
    return [output[0], *sorted(output[1:])]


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
