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
import hashlib
import json
import re
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from model import ROOT, config, load, read_tsv  # noqa: E402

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
    with open(path, "w", newline="\n") as f:
        for r in rows:
            f.write(json.dumps(r, ensure_ascii=False, sort_keys=True) + "\n")
    return {"file": f"iw6/{path.name}", "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
            "rows": len(rows), "cypher": CYPHER[name.split("-")[0]]}


def call_edges(bid, functions):
    """Collapse repeated sites of each kind, separating Ghidra's external offsets."""
    edges, unresolved = set(), set()
    path = ROOT / "analysis" / bid / "ghidra" / "callgraph.tsv"
    for line, e in enumerate(read_tsv(path), 2):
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
    manifest = {"graph": cfg["graph"], "schema": SCHEMA, "imports": []}
    builds, files = [], set()
    per_build = {}
    for b in cfg["build"]:
        fns = load(b["id"])
        if not fns:
            continue
        per_build[b["id"]] = fns
        builds.append({"id": b["id"], "timestamp": b.get("timestamp", ""), "exe_sha256": b["exe"]["sha256"],
                       "pdb_guid": b.get("pdb_guid", "")})
        files |= {(f.source, f.subsystem) for f in fns.values() if f.source}
    manifest["imports"].append(write_jsonl(directory, "builds", builds))
    manifest["imports"].append(write_jsonl(directory, "sourcefiles",
                                          [{"path": p, "subsystem": s} for p, s in sorted(files)]))
    for bid, fns in per_build.items():
        rows = [{"id": f"{bid}:{f.va}", "build": bid, "va": f.va, "size": f.size, "status": f.status,
                 "type": f.type, "src": f.src, "sha": f.extra.get("bytes_sha256", ""), "key": f.key,
                 "name": f.name, "symbol": f.symbol, "source": f.source, "line": f.line}
                for f in sorted(fns.values(), key=lambda f: f.va)]
        manifest["imports"].append(write_jsonl(directory, f"functions-{bid}", rows))
    for bid, fns in per_build.items():
        edges, unresolved = call_edges(bid, fns)
        if unresolved:
            print(f"{bid}: omitted {len(unresolved)} edges to {len({c for _, c, _ in unresolved})} "
                  "unresolved external offsets")
        if edges:
            manifest["imports"].append(write_jsonl(directory, f"calls-{bid}", [
                {"caller": f"{bid}:{a}", "callee": f"{bid}:{c}", "kind": k} for a, c, k in sorted(edges)]))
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
