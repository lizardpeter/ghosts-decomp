"""Check the link and differential-test symbol views against small MAP and match tables."""
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools import symbols


class SymbolTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.enterContext(patch.object(symbols, "ROOT", root))
        symbols.table.cache_clear()
        self.addCleanup(symbols.table.cache_clear)
        (root / "target.toml").write_text('[[build]]\nid="ref"\n')
        ref = root / "analysis/ref/map"
        ref.mkdir(parents=True)
        (ref / "publics.tsv").write_text(
            "va\tflags\tname\n140001000\tf\t?Inner@@YAXXZ\n140001010\tf\t?Other@@YAXXZ\n")
        target = root / "analysis/target/match"
        target.mkdir(parents=True)
        (target / "functions.tsv").write_text(
            "ref_build\tref_va\tref_name\ttarget_va\n"
            "ref\t140001000\tInner\t140002000\nref\t140001010\tOther\t140002010\n")
        (root / "records").mkdir()
        self.names = root / "records/names.tsv"
        self.header = "build\tva\tkind\tsymbol\tname\n"

    def test_recorded_caller_does_not_also_resolve_as_inlined_callee(self):
        self.names.write_text(self.header + "target\t140002000\tfunction\t?Outer@@YAXXZ\tOuter\n")
        table = symbols.table("target")
        self.assertNotIn("?Inner@@YAXXZ", table)
        self.assertNotIn("Inner", symbols.by_plain_name("target"))
        self.assertEqual(table["?Outer@@YAXXZ"], (0x140002000, "function"))
        self.assertEqual(table["?Other@@YAXXZ"], (0x140002010, "function"))

    def test_placeholder_and_other_build_do_not_hide_a_match(self):
        self.names.write_text(self.header +
                              "target\t140002000\tfunction\tsub_140002000\tsub_140002000\n"
                              "elsewhere\t140002000\tfunction\t?Outer@@YAXXZ\tOuter\n")
        self.assertEqual(symbols.table("target")["?Inner@@YAXXZ"], (0x140002000, "function"))

    def test_foreign_lookup_accepts_any_recorded_alias_and_rejects_conflicts(self):
        (symbols.ROOT / "target.toml").write_text('[[build]]\nid="ref"\nghidra_language="PowerPC"\n')
        self.names.write_text(self.header +
                              "target\t140002000\tfunction\tAliasA\tInner\n"
                              "target\t140002000\tfunction\tAliasB\tOuter\n"
                              "target\t140002010\tfunction\tAliasC\tUnrelated\n")
        # Simulate an ABI difference that disappears on demangling.
        def demangle(names):
            return {n: n.split("@", 1)[0] for n in names}

        wanted = ["?Inner@@x64", "?Other@@x64"]
        with patch.object(symbols, "demangle", demangle):
            self.assertEqual(symbols.foreign_names("target", wanted),
                             {"?Inner@@x64": (0x140002000, "function")})
