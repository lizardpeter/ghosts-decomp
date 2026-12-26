"""Small, synthetic Ghidra exports for the external library trace lookup."""
import tempfile
import unittest
from pathlib import Path

from tools.external import source_traces as traces


class ReferenceTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        (self.folder / "ghidra").mkdir()
        (self.folder / "disasm").mkdir()
        (self.folder / "functions.tsv").write_text("va\n140001000\n140002000\n")
        (self.folder / "ghidra/strings.tsv").write_text(
            "va\tvalue\n140001020\tShared\n140001030\tUnique\n140001040\tShared\n")
        self.asm = self.folder / "disasm/sample.asm"
        self.asm.write_text(
            "; 140001000  first\n"
            "  140001000  488D0D19000000       LEA RCX,[0x140001020]\n"
            "  140001007  4C8D0D22000000       LEA R9,[0x140001030]\n"
            "; 140002000  second\n"
            "  140002000  488D1539F0FFFF       LEA RDX,[0x140001040]\n")

    def test_duplicate_strings_and_negative_displacement(self):
        refs = traces.references(self.folder)
        self.assertEqual([r.string for r in refs["Shared"]], ["140001020", "140001040"])
        self.assertIsNone(traces.unique_owner(refs, ["Shared"]))
        self.assertEqual(traces.unique_owner(refs, ["Shared", "Unique"]), "140001000")
        self.assertIsNone(traces.unique_owner(refs, ["Unique", "Missing"]))
        self.assertIsNone(traces.unique_owner(refs, []))

    def test_disagreement_between_bytes_and_printed_address(self):
        self.asm.write_text(self.asm.read_text().replace("1539F0", "1538F0"))
        with self.assertRaisesRegex(ValueError, "140002000"):
            traces.references(self.folder)

    def test_missing_file_cannot_make_a_string_unique(self):
        self.asm.write_text(self.asm.read_text().split("; 140002000")[0])
        with self.assertRaisesRegex(ValueError, "1 missing"):
            traces.references(self.folder)
