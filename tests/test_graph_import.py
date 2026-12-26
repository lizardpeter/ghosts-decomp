"""Optional local smoke test of the manifest's Cypher against a disposable FalkorDB Lite database."""
import tempfile
import unittest
from contextlib import closing
from importlib.util import find_spec
from pathlib import Path
from unittest.mock import Mock

from tools.graph import pilot, sync


class ComparisonTests(unittest.TestCase):
    def test_equal_counts_do_not_mask_stale_or_duplicate_relationships(self):
        graph = Mock()
        expected = [("a", "first"), ("b", "second")]
        for wrong in (("b", "first"), ("a", "first")):
            graph.query.return_value.result_set = [expected[0], wrong]
            with self.subTest(wrong=wrong), self.assertRaisesRegex(ValueError, "unexpected or duplicate"):
                pilot.compare(graph, "INSTANCE_OF", expected, "query")


@unittest.skipUnless(find_spec("redislite") and find_spec("redislite.falkordb_client"),
                     "requires the optional falkordblite wheel")
class GraphImportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from redislite.falkordb_client import FalkorDB

        root = cls.enterClassContext(tempfile.TemporaryDirectory())
        cls.db = cls.enterClassContext(closing(FalkorDB(str(Path(root) / "fixture.db"), serverconfig={"port": "0"})))

    def setUp(self):
        self.directory = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.graph = self.db.select_graph(self._testMethodName)
        for query in sync.SCHEMA:
            self.graph.query(query)

        builds = [{"id": bid, "timestamp": "", "exe_sha256": "", "pdb_guid": ""} for bid in ("a", "b")]
        source = "ui/example.cpp"
        common = {"va": "140001000", "size": 16, "status": "named", "src": "", "type": "", "sha": "",
                  "key": "?Run@@YAXXZ", "symbol": "?Run@@YAXXZ", "source": source}
        first = dict(common, build="a", id="a:140001000", name="Run", line=23)
        second = dict(common, build="b", id="b:140001000", name="Alias", line=38)
        other = dict(common, build="a", va="140002000", id="a:140002000", name="FUN_140002000",
                     status="located", key="a:140002000", symbol="", source="", line=0)
        self.rows = {
            "builds": builds, "sourcefiles": [{"path": source, "subsystem": "ui"}],
            "functions-a": [first, other], "functions-b": [second],
            "calls-a": [{"caller": first["id"], "callee": other["id"], "kind": k}
                        for k in ("call", "tailcall")],
        }

    def replay(self):
        entries = [sync.write_jsonl(self.directory, name, rows) for name, rows in self.rows.items()]
        imports = {entry["file"]: entry for entry in entries}
        pilot.load(self.graph, self.directory, imports)
        return pilot.verify(self.graph, self.directory, imports)

    def test_reimport_preserves_both_kinds_and_updates_definition_and_status(self):
        before = self.replay()
        self.rows["functions-a"][0].update(line=44, status="matches")
        self.assertEqual(self.replay(), before)
        self.assertEqual((before["functions"], before["instances"], before["calls"]), (2, 3, 2))

    def test_detects_stale_function_scope(self):
        self.replay()
        self.rows["functions-a"][0]["key"] = "ui:common.obj::?Run@@YAXXZ"
        with self.assertRaisesRegex(ValueError, "functions-a"):
            self.replay()

    def test_detects_retired_call_kind(self):
        self.replay()
        self.rows["calls-a"].pop()
        with self.assertRaisesRegex(ValueError, "calls-a"):
            self.replay()

    def test_detects_sticky_display_name(self):
        self.replay()
        self.rows["functions-a"][0]["name"] = "Renamed"
        with self.assertRaisesRegex(ValueError, "Function:"):
            self.replay()
