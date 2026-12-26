"""Optional local smoke test of the manifest's Cypher against a disposable FalkorDB Lite database."""
import tempfile
import unittest
from importlib.util import find_spec
from pathlib import Path

from tools.graph import sync


@unittest.skipUnless(find_spec("redislite"), "requires the optional falkordblite wheel")
class GraphImportTests(unittest.TestCase):
    def test_reimport_preserves_both_call_kinds_and_each_builds_source(self):
        from redislite.falkordb_client import FalkorDB

        root = self.enterContext(tempfile.TemporaryDirectory())
        db = FalkorDB(str(Path(root) / "fixture.db"), serverconfig={"port": "0"})
        self.addCleanup(db.close)
        graph = db.select_graph("fixture")
        for query in sync.SCHEMA:
            graph.query(query)

        def load(kind, rows):
            graph.query(sync.CYPHER[kind].replace("{{ROWS}}", "$rows"), {"rows": rows})

        builds = [{"id": bid, "timestamp": "", "exe_sha256": "", "pdb_guid": ""} for bid in ("a", "b")]
        source = "ui/example.cpp"
        common = {"va": "140001000", "size": 16, "status": "named", "src": "", "type": "", "sha": "",
                  "key": "?Run@@YAXXZ", "symbol": "?Run@@YAXXZ", "source": source}
        first = dict(common, build="a", id="a:140001000", name="Run", line=23)
        second = dict(common, build="b", id="b:140001000", name="Alias", line=38)
        other = dict(common, build="a", va="140002000", id="a:140002000", name="FUN_140002000",
                     status="located", key="a:140002000", symbol="", source="", line=0)
        for _ in range(2):
            load("builds", builds)
            load("sourcefiles", [{"path": source, "subsystem": "ui"}])
            load("functions", [first, other])
            load("functions", [second])
            load("calls", [{"caller": first["id"], "callee": other["id"], "kind": k}
                           for k in ("call", "tailcall")])

        self.assertEqual(graph.query("MATCH ()-[e:CALLS]->() RETURN e.kind ORDER BY e.kind").result_set,
                         [["call"], ["tailcall"]])
        self.assertEqual(graph.query(
            "MATCH (fi:FunctionInstance)-[:INSTANCE_OF]->(f:Function)-[d:DEFINED_IN]->(s:SourceFile) "
            "WHERE d.instance=fi.id AND s.path=fi.source "
            "RETURN fi.build, fi.name, fi.line, d.line ORDER BY fi.build").result_set,
            [["a", "Run", 23, 23], ["b", "Alias", 38, 38]])
