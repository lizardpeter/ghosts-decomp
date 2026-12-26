"""Run with python3 -m unittest discover -s tests -p test_matching_store_holdout.py."""
from contextlib import redirect_stdout
from io import StringIO
import unittest
from unittest.mock import patch

from tools.match import store_holdout as hold


class PredictionTests(unittest.TestCase):
    def graph(self, build):
        keys = ("mp1", "mp2", "mp3") if build == hold.MP else ("sp1", "sp2", "sp3")
        return {va: hold.c.Function(60, 15, digest) for va, digest in zip(keys, ("unique", "tie", "tie"))}

    def test_manifest_has_one_entry_per_paired_or_unpaired_address(self):
        assignment = hold.predict(self.graph(hold.MP), self.graph(hold.SP))
        output = StringIO()
        with redirect_stdout(output):
            hold.write_predictions(assignment)
        self.assertEqual(output.getvalue().splitlines()[1:], [
            "mp1\tsp1\tbytes\t0", "mp2\t\tabstain\t0", "mp3\t\tabstain\t0",
            "\tsp2\tabstain\t0", "\tsp3\tabstain\t0",
        ])

    def test_prediction_input_cannot_contain_library_or_match_labels(self):
        def metadata(path):
            self.assertEqual(path.parent.name, "ghidra")
            self.assertIn(path.parent.parent.name, {hold.MP, hold.SP})
            if path.name == "callgraph.tsv":
                return []
            self.assertEqual(path.name, "functions.tsv")
            return [{"va": "140000111", "instructions": "9", "size": "35", "bytes_sha256": "unique",
                     "thunk": "", "name": path.parent.parent.name}]

        for control, n in ((False, 1), (True, 0)):
            with patch.object(hold.c.validate, "rd", side_effect=metadata) as read:
                assignment = hold.predict(*hold.load_graphs(control))
                self.assertEqual(read.call_count, 4)
                self.assertEqual(len(assignment.by_mp), n)

    def test_overlapping_graph_and_shape_predictions_are_rejected(self):
        with patch.object(hold.c, "neighbors", return_value={("sp1", "mp2"): 3}):
            with self.assertRaisesRegex(ValueError, "nonreciprocal"):
                hold.predict(self.graph(hold.MP), self.graph(hold.SP))
