#!/usr/bin/env python3
"""Optional full import and replay check in a temporary local FalkorDB Lite database.

    python3 tools/graph/pilot.py

No server argument or live credentials. Only the statements defined in sync.py run.
"""
import tempfile
from contextlib import closing
from itertools import islice
from pathlib import Path

if __package__:
    from . import sync, validate
else:
    import sync
    import validate


def load(graph, directory, imports):
    for path in imports:
        name = Path(path).stem
        query = sync.CYPHER[name.split("-")[0]].replace("{{ROWS}}", "$rows")
        rows = validate.read_rows(directory, imports, name)
        while batch := list(islice(rows, 500)):
            graph.query(query, {"rows": batch})


def compare(graph, label, expected, query, params=None):
    """Check the actual rows, including duplicates. Equal counts can conceal wrong keys."""
    pending = set(expected)
    count = len(pending)
    for row in graph.query(query, params).result_set:
        key = tuple(row)
        if key not in pending:
            raise ValueError(f"{label}: unexpected or duplicate row {key}")
        pending.remove(key)
    if pending:
        raise ValueError(f"{label}: {len(pending)} missing rows, including {min(pending)}")
    return count


def verify(graph, directory, imports):
    """Compare every node and edge to a fresh import, one build at a time."""
    def rows(name):
        return validate.read_rows(directory, imports, name)

    builds = compare(graph, "Build", ((r["id"], r["timestamp"], r["exe_sha256"], r["pdb_guid"])
                                     for r in rows("builds")),
                     "MATCH (b:Build) RETURN b.id, b.timestamp, b.exe_sha256, b.pdb_guid")
    sources = list(rows("sourcefiles"))
    compare(graph, "PART_OF", ((r["path"], r["subsystem"]) for r in sources),
            "MATCH (s:SourceFile)-[:PART_OF]->(p:Subsystem) RETURN s.path, p.name")
    subsystems = {r["subsystem"] for r in sources}
    names, symbols, definitions = {}, {}, []
    instances = calls = 0
    for path in imports:
        name = Path(path).stem
        kind, _, bid = name.partition("-")
        if kind == "functions":
            entries = list(rows(name))
            for r in entries:
                names.setdefault(r["key"], r["name"])
                symbols[r["key"]] = r["symbol"]
                if r["source"]:
                    definitions.append((r["id"], r["key"], r["source"], r["line"]))
            instances += compare(graph, name, (
                (r["id"], r["build"], r["key"], r["va"], r["size"], r["status"], r["name"],
                 r["source"], r["line"], r["type"], r["src"], r["sha"]) for r in entries),
                "MATCH (f:Function)<-[:INSTANCE_OF]-(i:FunctionInstance)-[:IN_BUILD]->(b:Build) "
                "WHERE i.build=$build RETURN i.id,b.id,f.key,i.va,i.size,i.status,i.name,"
                "i.source,i.line,i.type,i.src,i.bytes_sha256", {"build": bid})
            del entries
        elif kind == "calls":
            calls += compare(graph, name, ((r["caller"], r["callee"], r["kind"]) for r in rows(name)),
                             "MATCH (a:FunctionInstance)-[e:CALLS]->(b:FunctionInstance) "
                             "WHERE a.build=$build RETURN a.id, b.id, e.kind", {"build": bid})

    compare(graph, "Function", ((key, name, symbols[key]) for key, name in names.items()),
            "MATCH (f:Function) RETURN f.key, f.name, f.symbol")
    compare(graph, "DEFINED_IN", definitions,
            "MATCH (f:Function)-[d:DEFINED_IN]->(s:SourceFile) RETURN d.instance, f.key, s.path, d.line")
    # Also catch orphan nodes and edges outside the per-build joins.
    nodes = builds + len(sources) + len(subsystems) + len(names) + instances
    edges = len(sources) + 2 * instances + len(definitions) + calls
    compare(graph, "node count", [(nodes,)], "MATCH (n) RETURN count(n)")
    compare(graph, "relationship count", [(edges,)], "MATCH ()-[r]->() RETURN count(r)")
    return {"instances": instances, "functions": len(names), "calls": calls, "definitions": len(definitions),
            "nodes": nodes, "relationships": edges}


def main():
    try:
        from redislite.falkordb_client import FalkorDB
    except ImportError:
        raise SystemExit("The offline pilot requires falkordblite. See docs/graph.md.") from None
    directory = sync.OUT
    validate.validate(directory)
    imports = validate.read_manifest(directory, sync.config()["graph"])
    with tempfile.TemporaryDirectory() as tmp:
        config = {"port": "0", "save": '""'}
        with closing(FalkorDB(str(Path(tmp) / "pilot.db"), serverconfig=config)) as db:
            if not db.client.socket_file or str(db.client.config_get("port")["port"]) != "0" or db.list_graphs():
                raise RuntimeError("expected an empty local database with TCP disabled")
            graph = db.select_graph("pilot")
            for query in sync.SCHEMA:
                graph.query(query)
            for label in ("fresh import", "identical replay"):
                load(graph, directory, imports)
                print(label, verify(graph, directory, imports), flush=True)


if __name__ == "__main__":
    main()
