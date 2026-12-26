"""Run with python3 -m unittest discover -s tests -p test_graph_identity.py."""
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools import model


class GraphIdentityTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.enterContext(patch.object(model, "ROOT", root))
        self.records = root / "records"
        self.records.mkdir()
        for build in ("first", "second"):
            folder = root / "analysis" / build
            folder.mkdir(parents=True)
            (folder / "functions.tsv").write_text(
                "va\tsize\tghidra_name\tpdb_name\tbytes_sha256\tdecompile\n"
                "140001000\t16\tFUN_140001000\t\t\tok\n"
                "140001010\t32\tthunk_FUN_140001000\t\t\tok\n")

    def test_labels_are_local_to_each_build(self):
        first, second = model.load("first"), model.load("second")
        for va in first:
            self.assertEqual(first[va].name, second[va].name)
            self.assertEqual(first[va].key, f"first:{va}")
            self.assertEqual(second[va].key, f"second:{va}")

    def test_verified_implementation_does_not_establish_a_name(self):
        (self.records / "names.tsv").write_text(
            "build\tva\tkind\tsymbol\tname\tsource\n"
            "first\t140001000\tfunction\t?sub_140001000@@YAXXZ\tsub_140001000\t\n")
        (self.records / "functions.tsv").write_text(
            "build\tva\tstatus\tsrc\n"
            "first\t140001000\tmatches\tsrc/example.cpp\n"
            "first\t140001010\tcompiles\tsrc/example.cpp\n")
        first = model.load("first")
        self.assertEqual(first["140001000"].status, "matches")
        self.assertEqual(first["140001000"].key, "first:140001000")
        self.assertEqual(first["140001010"].key, "first:140001010")

    def test_identified_functions_still_share_a_key(self):
        (self.records / "names.tsv").write_text(
            "build\tva\tkind\tsymbol\tname\tsource\n"
            "first\t140001000\tfunction\t?Run@@YAXXZ\tRun\tui/example.cpp\n"
            "second\t140001010\tfunction\t?Run@@YAXXZ\tRun\tui/example.cpp\n"
            "first\t140001010\tfunction\t\tHelper\tui/example.cpp\n")
        first, second = model.load("first"), model.load("second")
        self.assertEqual(first["140001000"].key, "?Run@@YAXXZ")
        self.assertEqual(first["140001000"].key, second["140001010"].key)
        self.assertEqual(first["140001010"].key, "ui/example.cpp::Helper")

    def test_folded_functions_keep_the_source_of_the_higher_status(self):
        high = "first\t140001000\tcompiles\tsrc/first.cpp\tcompiled\n"
        low = "first\t140001000\tdecompiled\tsrc/second.cpp\tfolded\n"
        for records in (high + low, low + high):
            with self.subTest(records=records):
                (self.records / "functions.tsv").write_text("build\tva\tstatus\tsrc\tnote\n" + records)
                f = model.load("first")["140001000"]
                self.assertEqual((f.status, f.src, f.note), ("compiles", "src/first.cpp", "compiled"))
