"""Run with python3 -m unittest discover -s tests -p test_matching_validate.py."""
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.match import validate


class ValidateTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.enterContext(patch.object(validate, "ROOT", root))
        self.match = root / "analysis" / "target" / "match"
        self.match.mkdir(parents=True)
        ref = root / "analysis" / "second"
        ref.mkdir()
        header = "va\tmap_name\tpdb_name\n"
        (ref / "functions.tsv").write_text(header + "140001000\tAlpha\t\n140001010\tBeta\t\n")
        (self.match.parent / "functions.tsv").write_text(
            header + "140002000\tAlpha\t\n140002010\tBeta\t\n")
        self.columns = "target_va\tref_build\tref_va\tmethod\n"

    def test_scores_even_pairs_superseded_by_an_earlier_reference(self):
        # The first reference won both slots in the merged table. Its addresses
        # also happen to exist in the second build, with different names.
        (self.match / "functions.tsv").write_text(
            self.columns + "140002000\tfirst\t140001010\tcaller\n140002010\tfirst\t140001000\tcaller\n")
        (self.match / "second.tsv").write_text(
            self.columns + "140002000\tsecond\t140001000\tstring\n140002010\tsecond\t140001010\tcallee\n")
        self.assertEqual(validate.score("second", "target"), {"string": [1, 0, 0], "callee": [1, 0, 0]})

    def test_rejects_mislabeled_reference(self):
        (self.match / "second.tsv").write_text(self.columns + "140002000\tfirst\t140001000\tstring\n")
        with self.assertRaisesRegex(ValueError, "first"):
            validate.score("second", "target")

    def test_folded_aliases_require_nonempty_function_names(self):
        target = self.match.parent
        ref = target.parent / "second"
        (target / "map").mkdir()
        (target / "map" / "publics.tsv").write_text(
            "va\tname\tflags\n140002000\tShared\tf\n140002010\tAlpha\t\n140002020\t\tf\n")
        (ref / "pdb").mkdir()
        (ref / "pdb" / "functions.tsv").write_text(
            "va\tname\n140001010\tShared\n140001020\t\n")
        (self.match / "second.tsv").write_text(
            self.columns + "140002000\tsecond\t140001010\tstring\n"
            "140002010\tsecond\t140001000\tstring\n140002020\tsecond\t140001020\tstring\n")
        self.assertEqual(validate.score("second", "target"), {"string": [1, 1, 1]})

    def test_symbol_index_distinguishes_alternate_spellings_from_folding(self):
        ref = self.match.parent.parent / "second"
        (ref / "functions.tsv").write_text(
            "va\tmap_name\tpdb_name\nR0\t?Alpha\tAlpha\nR1\t?Beta\tBeta\nR2\t?Gamma\tGamma\n")
        (ref / "map").mkdir()
        (ref / "map" / "publics.tsv").write_text(
            "va\tname\tflags\nR0\t ?Alpha \tf\nR0\tData\t\nR1\t?Fold\tf\n")
        (ref / "pdb").mkdir()
        (ref / "pdb" / "functions.tsv").write_text(
            "va\tname\nR0\t Alpha \nR1\t    \nR2\tgamma\n")
        aliases, folded = validate.symbol_index("second")
        self.assertEqual(folded, {"R1", "R2"})
        self.assertEqual(aliases["R0"], {"?Alpha", "Alpha"})
        self.assertEqual(aliases["R1"], {"?Beta", "?Fold", "Beta"})
        self.assertEqual(aliases["R2"], {"?Gamma", "Gamma", "gamma"})
