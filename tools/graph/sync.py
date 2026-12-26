#!/usr/bin/env python3
"""Generate the graph import set for re_iw6 from analysis/ + records/.

    python3 tools/graph/sync.py

Writes analysis/graph/:
  *.jsonl         one JSON object per row
  manifest.json   ordered list of {file, sha256, cypher}; each cypher has one {{ROWS}} placeholder

To load: put the folder in the Graph DB server's import directory as iw6/ and run every manifest entry,
in order, with the bulk_import_file tool (graph = target.toml `graph`). Every statement is
MERGE-by-key, so re-running is safe and the graph can be dropped and rebuilt at any time.
When function or relationship keys change, load into a fresh graph. MERGE leaves old edges in place.
See docs/graph.md for verification and the changes to INSTANCE_OF, DEFINED_IN and CALLS.

Schema (the whole of it; change it only here):
  (:Build {id, timestamp, exe_sha256, pdb_guid})
  (:Subsystem {name})                       top-level source folder, or _lib:<name> / _external
  (:SourceFile {path})-[:PART_OF]->(:Subsystem)
  (:Function {key, name, symbol})           shared identity when known, otherwise build:va
  (:Function)-[:DEFINED_IN {instance, line}]->(:SourceFile)
  (:FunctionInstance {id, build, va, name, source, line, size, status, type, src, bytes_sha256})
  (:FunctionInstance)-[:INSTANCE_OF]->(:Function)
  (:FunctionInstance)-[:IN_BUILD]->(:Build)
  (:FunctionInstance)-[:CALLS {kind}]->(:FunctionInstance)   from Ghidra's call graph, once available
No code text is ever stored in the graph.
"""
import csv
import hashlib
import json
import re
import sys
from collections import Counter
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from model import ROOT, config, load  # noqa: E402

OUT = ROOT / "analysis" / "graph"

SCHEMA = [
    "CREATE INDEX FOR (n:Build) ON (n.id)",
    "CREATE INDEX FOR (n:Subsystem) ON (n.name)",
    "CREATE INDEX FOR (n:SourceFile) ON (n.path)",
    "CREATE INDEX FOR (n:Function) ON (n.key)",
    "CREATE INDEX FOR (n:FunctionInstance) ON (n.id)",
]

CYPHER = {
    "builds": "UNWIND {{ROWS}} AS r MERGE (b:Build {id:r.id}) "
              "SET b.timestamp=r.timestamp, b.exe_sha256=r.exe_sha256, b.pdb_guid=r.pdb_guid",
    "sourcefiles": "UNWIND {{ROWS}} AS r MERGE (s:Subsystem {name:r.subsystem}) "
                   "MERGE (f:SourceFile {path:r.path}) MERGE (f)-[:PART_OF]->(s)",
    "functions": "UNWIND {{ROWS}} AS r MATCH (b:Build {id:r.build}) "
                 "MERGE (fn:Function {key:r.key}) SET fn.name = coalesce(fn.name, r.name), fn.symbol = r.symbol "
                 "MERGE (fi:FunctionInstance {id:r.id}) SET fi.build=r.build, fi.va=r.va, fi.size=r.size, "
                 "fi.name=r.name, fi.source=r.source, fi.line=r.line, "
                 "fi.status=r.status, fi.type=r.type, fi.src=r.src, fi.bytes_sha256=r.sha "
                 "MERGE (fi)-[:INSTANCE_OF]->(fn) MERGE (fi)-[:IN_BUILD]->(b) "
                 "WITH fn, r WHERE r.source <> '' "
                 "MATCH (sf:SourceFile {path:r.source}) "
                 "MERGE (fn)-[d:DEFINED_IN {instance:r.id}]->(sf) SET d.line=r.line",
    "calls": "UNWIND {{ROWS}} AS r MATCH (a:FunctionInstance {id:r.caller}) "
             "MATCH (c:FunctionInstance {id:r.callee}) MERGE (a)-[:CALLS {kind:r.kind}]->(c)",
}


def write_jsonl(directory, name, rows):
    path = directory / f"{name}.jsonl"
    digest, count = hashlib.sha256(), 0
    with path.open("wb") as f:
        for count, row in enumerate(rows, 1):
            data = (json.dumps(row, ensure_ascii=False, sort_keys=True) + "\n").encode("utf-8")
            f.write(data)
            digest.update(data)
    return {"file": f"iw6/{path.name}", "sha256": digest.hexdigest(),
            "rows": count, "cypher": CYPHER[name.split("-")[0]]}


def map_scopes(builds):
    """Find symbols that occur at multiple addresses within any one linker MAP.

    A static function or initializer can appear in more than one translation
    unit, even with the same decorated name. Qualify these names consistently
    across builds, including a build that has just one copy.
    """
    repeated, owners = set(), {}
    for b in builds:
        bid = b["id"]
        path = ROOT / "analysis" / bid / "map" / "publics.tsv"
        if not path.exists():
            continue
        first = {}
        with path.open(encoding="utf-8", newline="") as stream:
            for r in csv.DictReader(stream, delimiter="\t", quoting=csv.QUOTE_NONE):
                if "f" not in r["flags"] or not r["name"]:
                    continue
                symbol, va = r["name"], r["va"]
                if first.setdefault(symbol, va) != va:
                    repeated.add(symbol)
                key = symbol, bid, va
                owner = r["lib"], r.get("obj", "")
                if owners.setdefault(key, owner) != owner:
                    owners[key] = None  # conflicting records for one address
    scopes = {symbol: {} for symbol in repeated}
    for (symbol, bid, va), owner in owners.items():
        if symbol in repeated and owner and owner[1]:
            lib, obj = owner
            scopes[symbol][bid, va] = f"{lib}:{obj}::{symbol}" if lib else f"{obj}::{symbol}"
    return scopes


def graph_keys(fns, scopes):
    """If the object is unknown or still ambiguous, keep the instance local."""
    keys = {}
    for va, f in fns.items():
        if f.symbol in scopes:
            keys[va] = scopes[f.symbol].get((f.build, va), f"{f.build}:{va}")
        else:
            keys[va] = f.key
    counts = Counter(keys.values())
    for va, key in keys.items():
        if counts[key] > 1:
            keys[va] = f"{fns[va].build}:{va}"
    return keys


def call_sites(path):
    if path.exists():
        with path.open(encoding="utf-8", newline="") as f:
            rows = csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE)
            if not {"caller", "callee", "kind"}.issubset(rows.fieldnames or ()):
                raise ValueError(f"{path}: missing callgraph columns")
            yield from rows


def call_edges(bid, functions):
    """Collapse repeated sites of each kind, separating Ghidra's external offsets."""
    edges, unresolved = set(), set()
    path = ROOT / "analysis" / bid / "ghidra" / "callgraph.tsv"
    for line, e in enumerate(call_sites(path), 2):
        caller, callee, kind = e["caller"], e["callee"], e["kind"]
        if kind not in ("call", "tailcall"):
            raise ValueError(f"{path}:{line}: unknown call kind {kind!r}")
        if caller not in functions:
            raise ValueError(f"{path}:{line}: missing caller {caller}")
        edge = caller, callee, kind
        if callee in functions:
            edges.add(edge)
        # ExportAll skips external functions but writes their zero-based address-space
        # offsets as callees. The low 64 KiB is outside every image in target.toml.
        elif re.fullmatch(r"00000[0-9A-F]{4}", callee or ""):
            unresolved.add(edge)
        else:
            raise ValueError(f"{path}:{line}: missing callee {callee}")
    return edges, unresolved


def generate(directory):
    cfg = config()
    scopes = map_scopes(cfg["build"])
    builds, files = [], set()
    functions, calls = [], []
    for b in cfg["build"]:
        bid = b["id"]
        fns = load(bid)
        if not fns:
            continue
        builds.append({"id": bid, "timestamp": b.get("timestamp", ""), "exe_sha256": b["exe"]["sha256"],
                       "pdb_guid": b.get("pdb_guid", "")})
        files.update((f.source, f.subsystem) for f in fns.values() if f.source)
        keys = graph_keys(fns, scopes)
        rows = ({"id": f"{bid}:{f.va}", "build": bid, "va": f.va, "size": f.size, "status": f.status,
                 "type": f.type, "src": f.src, "sha": f.extra.get("bytes_sha256", ""), "key": keys[f.va],
                 "name": f.name, "symbol": f.symbol, "source": f.source, "line": f.line}
                for f in sorted(fns.values(), key=lambda f: f.va))
        functions.append(write_jsonl(directory, f"functions-{bid}", rows))
        edges, unresolved = call_edges(bid, fns)
        if unresolved:
            print(f"{bid}: omitted {len(unresolved)} edges to {len({c for _, c, _ in unresolved})} "
                  "unresolved external offsets")
        if edges:
            calls.append(write_jsonl(directory, f"calls-{bid}", (
                {"caller": f"{bid}:{a}", "callee": f"{bid}:{c}", "kind": k} for a, c, k in sorted(edges))))
        del fns, edges  # release the previous build before loading the next PDB
    # Process one build at a time, but import nodes before relationships.
    sources = ({"path": p, "subsystem": s} for p, s in sorted(files))
    imports = [write_jsonl(directory, "builds", builds), write_jsonl(directory, "sourcefiles", sources),
               *functions, *calls]
    manifest = {"graph": cfg["graph"], "schema": SCHEMA, "imports": imports}
    (directory / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8", newline="\n")
    return manifest


def main():
    # A bad export in the last build must not erase a previous complete import set.
    OUT.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=OUT) as tmp:
        directory = Path(tmp)
        manifest = generate(directory)
        stale = set(OUT.glob("*.jsonl"))
        for path in directory.glob("*.jsonl"):
            target = OUT / path.name
            path.replace(target)
            stale.discard(target)
        (directory / "manifest.json").replace(OUT / "manifest.json")
        for old in stale:
            old.unlink()
    for m in manifest["imports"]:
        print(f"{m['rows']:>8}  {m['file']}")


if __name__ == "__main__":
    main()
