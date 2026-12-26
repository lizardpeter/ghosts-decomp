"""Check the evidence needed to associate a handler with an upstream catch site."""
import unittest

from tools.external.catch_sites import REQUESTS, line_argument, source_site


class SiteTests(unittest.TestCase):
    def test_shift_is_limited_to_the_observed_file(self):
        text = "STDAPI\nOne()\n{}\nCATCH_RETURN()\nSTDAPI_(int) Two()\n{}\nCATCH_RETURN_WITH(0)"
        self.assertEqual(source_site(text, REQUESTS, 2), (4, "One"))
        self.assertEqual(source_site(text, "other.cpp", 7), (7, "Two"))
        with self.assertRaisesRegex(ValueError, "no unique"):
            source_site(text, "other.cpp", 6)
        with self.assertRaisesRegex(ValueError, "no unique"):
            source_site(text, REQUESTS, 1)

    def test_no_assignment_by_proximity_alone(self):
        with self.assertRaisesRegex(ValueError, "no preceding"):
            source_site("int n;\nCATCH_RETURN()", "other.cpp", 2)
        with self.assertRaisesRegex(ValueError, "no unique"):
            source_site("STDAPI Foo()\nCATCH_RETURN()\nCATCH_RETURN()", REQUESTS, 2)

    def test_catch_all_checks_encoded_line_and_call_target(self):
        body = ["  140001000  BA20000000           MOV EDX,0x20",
                "  140001005  488D0D14000000       LEA RCX,[0x140001020]",
                "  14000100C  E8EFFFFFFF           CALL 0x140001000"]
        args = ("140001005", "14000100C", "140001000", "EDX")
        self.assertEqual(line_argument(body, *args), (32, "140001000"))
        with self.assertRaisesRegex(ValueError, "does not reach"):
            line_argument([*body[:2], body[2].replace("E8EF", "E8EE")], *args)
        with self.assertRaisesRegex(ValueError, "line number"):
            line_argument([body[0].replace("BA20", "BA21"), *body[1:]], *args)
        with self.assertRaisesRegex(ValueError, "noncontiguous"):
            line_argument([body[0].replace("140001000", "140000FFF"), *body[1:]], *args)

    def test_typed_catch_requires_exception_object(self):
        body = ["  140001000  41B820000000         MOV R8D,0x20",
                "  140001006  488D1513000000       LEA RDX,[0x140001020]",
                "  14000100D  488B4D28             MOV RCX,qword ptr [RBP + 0x28]",
                "  140001011  E8EAFFFFFF           CALL 0x140001000"]
        args = ("140001006", "140001011", "140001000", "R8D")
        self.assertEqual(line_argument(body, *args), (32, "140001000"))
        for original, wrong in [("RCX", "RDX"), ("488B4D", "488B55"), ("0x28", "0x20"), (" + ", " - ")]:
            with self.subTest(wrong=wrong), self.assertRaisesRegex(ValueError, "exception object"):
                line_argument([*body[:2], body[2].replace(original, wrong), body[3]], *args)
        with self.assertRaisesRegex(ValueError, "noncontiguous"):
            line_argument([*body[:2], body[2].replace("14000100D", "14000100E"), body[3]], *args)
        # Moving the call forward one byte while keeping its destination valid
        # would still leave one unaccounted byte after the RCX load.
        with self.assertRaisesRegex(ValueError, "noncontiguous"):
            line_argument([*body[:3], "  140001012  E8E9FFFFFF           CALL 0x140001000"],
                          "140001006", "140001012", "140001000", "R8D")


class HandlerIdentityTests(unittest.TestCase):
    def test_source_is_known_without_promoting_handler_to_enclosing_api(self):
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from unittest.mock import patch
        from tools import model

        with TemporaryDirectory() as temp, patch.object(model, "ROOT", Path(temp)):
            root = Path(temp) / "analysis/sample"
            (root / "library").mkdir(parents=True)
            (root / "functions.tsv").write_text(
                "va\tsize\tghidra_name\tpdb_name\tbytes_sha256\tdecompile\n"
                "140001000\t50\tFUN_140001000\t\t\tok\n")
            (root / "library/catches.tsv").write_text(
                "va\tsource\tline\tcompiled_line\tapi\n140001000\tlib/File.cpp\t30\t28\tOuter\n")
            fn = model.load("sample")["140001000"]
            self.assertEqual((fn.source, fn.line), ("lib/File.cpp", 30))
            self.assertEqual((fn.key, fn.name, fn.status), ("sample:140001000", "FUN_140001000", "located"))
