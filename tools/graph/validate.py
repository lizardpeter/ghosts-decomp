#!/usr/bin/env python3
"""Check a local graph import set against analysis/ and records/ without modifying it."""
import argparse
import hashlib
import json
import re
from itertools import zip_longest
from pathlib import Path

if __package__:
    from . import sync
else:
    import sync


def read_manifest(directory, graph):
    manifest = json.loads((directory / "manifest.json").read_text(encoding="utf-8"))
    if not isinstance(manifest, dict) or manifest.get("graph") != graph or manifest.get("schema") != sync.SCHEMA:
        raise ValueError("manifest.json: wrong graph or schema")
    imports = {}
    for entry in manifest["imports"]:
        if not isinstance(entry, dict) or set(entry) != {"file", "rows", "sha256", "cypher"}:
            raise ValueError("manifest.json: invalid import entry")
        if entry["file"] in imports:
            raise ValueError(f"manifest.json: duplicate import {entry['file']}")
        imports[entry["file"]] = entry
    return imports


def check_rows(directory, imports, name, expected):
    """Check one shard without retaining its JSON rows. Report the first differing field."""
    path = directory / f"{name}.jsonl"
    entry = imports.get(f"iw6/{path.name}")
    if not entry:
        raise ValueError(f"manifest.json: missing import for {path.name}")
    if entry["cypher"] != sync.CYPHER[name.split("-")[0]]:
        raise ValueError(f"{path.name}: wrong import statement")
    digest, count = hashlib.sha256(), 0
    with path.open("rb") as stream:
        for count, (raw, want) in enumerate(zip_longest(stream, expected), 1):
            where = f"{path.name}:{count}"
            if raw is None:
                raise ValueError(f"{where}: missing row {want}")
            if want is None:
                raise ValueError(f"{where}: extra row")
            digest.update(raw)
            try:
                row = json.loads(raw.decode("utf-8"))
            except ValueError as error:
                raise ValueError(f"{where}: invalid JSON: {error}") from error
            if not isinstance(row, dict) or row.keys() != want.keys():
                raise ValueError(f"{where}: expected fields {sorted(want)}")
            for field, value in want.items():
                if row[field] != value or type(row[field]) is not type(value):
                    raise ValueError(f"{where}: {field} is {row[field]!r}, expected {value!r}")
    if type(entry["rows"]) is not int or entry["rows"] != count:
        raise ValueError(f"{path.name}: manifest row count {entry['rows']!r}, found {count}")
    if entry["sha256"] != digest.hexdigest():
        raise ValueError(f"{path.name}: SHA-256 mismatch")


def function_rows(bid, fns, keys):
    for va, f in sorted(fns.items()):
        instance = f"{bid}:{va}"
        if not re.fullmatch(r"[0-9A-F]{9}", va):
            raise ValueError(f"{instance}: invalid address")
        if (f.status == "located" or f.extra.get("label_only")) and keys[va] != instance:
            raise ValueError(f"{instance}: unidentified function has shared key {keys[va]}")
        yield {"id": instance, "build": bid, "va": va, "key": keys[va], "status": f.status,
               "name": f.name, "symbol": f.symbol, "size": f.size, "type": f.type,
               "source": f.source, "line": f.line, "src": f.src, "sha": f.extra.get("bytes_sha256", "")}


def validate(directory):
    cfg = sync.config()
    imports = read_manifest(directory, cfg["graph"])
    scopes = sync.map_scopes(cfg["build"])
    builds, sources, keys, counts = [], set(), set(), []
    function_files, call_files = [], []
    for build in cfg["build"]:
        bid = build["id"]
        fns = sync.load(bid)
        if not fns:
            continue
        builds.append({"id": bid, "timestamp": build.get("timestamp", ""), "exe_sha256": build["exe"]["sha256"],
                       "pdb_guid": build.get("pdb_guid", "")})
        sources.update((f.source, f.subsystem) for f in fns.values() if f.source)
        build_keys = sync.graph_keys(fns, scopes)
        if len(set(build_keys.values())) != len(fns):
            raise ValueError(f"{bid}: duplicate function identities within a build")
        keys.update(build_keys.values())
        function_files.append(f"functions-{bid}")
        check_rows(directory, imports, function_files[-1], function_rows(bid, fns, build_keys))
        edges, external = sync.call_edges(bid, fns)
        if edges:
            call_files.append(f"calls-{bid}")
            check_rows(directory, imports, call_files[-1], (
                {"caller": f"{bid}:{a}", "callee": f"{bid}:{c}", "kind": k} for a, c, k in sorted(edges)))
        counts.append({"build": bid, "instances": len(fns), "calls": len(edges),
                       "both_kinds": sum(k == "call" and (a, c, "tailcall") in edges for a, c, k in edges),
                       "omitted": len(external), "offsets": len({c for _, c, _ in external})})
        del fns, edges

    check_rows(directory, imports, "builds", builds)
    check_rows(directory, imports, "sourcefiles",
               ({"path": path, "subsystem": subsystem} for path, subsystem in sorted(sources)))
    expected = [f"iw6/{name}.jsonl" for name in ["builds", "sourcefiles", *function_files, *call_files]]
    if list(imports) != expected:
        raise ValueError("manifest.json: unexpected imports or wrong dependency order")
    extra = sorted(p.name for p in directory.glob("*.jsonl") if f"iw6/{p.name}" not in imports)
    if extra:
        raise ValueError(f"unlisted JSONL files: {', '.join(extra)}")
    return {"builds": counts, "keys": len(keys), "sourcefiles": len(sources)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", nargs="?", type=Path, default=sync.OUT)
    parser.add_argument("--json", action="store_true", help="print machine-readable counts")
    args = parser.parse_args()
    try:
        report = validate(args.directory)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, f"graph validation failed: {error}\n")
    if args.json:
        print(json.dumps(report, indent=2))
        return
    print(f"{'build':<24} instances    calls   both kinds   omitted  offsets")
    for b in report["builds"]:
        print("{build:<24} {instances:>9} {calls:>8} {both_kinds:>12} {omitted:>9} {offsets:>8}".format(**b))
    print(f"Verified {report['keys']:,} function identities and {report['sourcefiles']:,} source files.")


if __name__ == "__main__":
    main()
