"""Graph edges correspond to internal caller, callee and kind triples."""
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.graph import sync


class GraphCallTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.enterContext(patch.object(sync, "ROOT", root))
        self.path = root / "analysis" / "target" / "ghidra" / "callgraph.tsv"
        self.path.parent.mkdir(parents=True)
        self.functions = {"140001000", "140002000"}

    def edges(self, rows):
        self.path.write_text("caller\tcallee\tkind\tsite\n" + rows)
        return sync.call_edges("target", self.functions)

    def test_distinct_kinds_survive_site_deduplication_and_import(self):
        edges, unresolved = self.edges(
            "140001000\t140002000\tcall\t140001013\n"
            "140001000\t140002000\tcall\t140001024\n"
            "140001000\t140002000\ttailcall\t140001030\n"
            "140002000\t140002000\tcall\t140002030\n")
        self.assertEqual(edges, {("140001000", "140002000", "call"),
                                 ("140001000", "140002000", "tailcall"),
                                 ("140002000", "140002000", "call")})
        self.assertEqual(unresolved, set())
        self.assertIn("MERGE (a)-[:CALLS {kind:r.kind}]->(c)", sync.CYPHER["calls"])

    def test_unresolved_external_offsets_are_counted_separately(self):
        edges, unresolved = self.edges(
            "140001000\t000000010\tcall\t140001013\n"
            "140001000\t000000010\tcall\t140001024\n"
            "140001000\t000000010\ttailcall\t140001030\n")
        self.assertEqual(edges, set())
        self.assertEqual(unresolved, {("140001000", "000000010", "call"),
                                      ("140001000", "000000010", "tailcall")})

    def test_invalid_exports_are_not_treated_as_external_calls(self):
        for problem, row in [
            ("missing caller", "000000010\t140002000\tcall"),
            ("missing callee", "140001000\t140009000\tcall"),
            ("missing callee", "140001000\t00000000G\tcall"),
            ("unknown call kind", "140001000\t140002000\tjump"),
        ]:
            with self.subTest(row=row), self.assertRaisesRegex(ValueError, f"callgraph.tsv:2: {problem}"):
                self.edges(row + "\t140001010\n")

    def test_missing_export_differs_from_corrupt_header(self):
        self.assertEqual(sync.call_edges("target", self.functions), (set(), set()))
        self.path.write_text("caller\tcallee\tsite\n")
        with self.assertRaisesRegex(ValueError, "missing callgraph columns"):
            sync.call_edges("target", self.functions)
