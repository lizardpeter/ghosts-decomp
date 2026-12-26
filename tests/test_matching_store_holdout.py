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


class LabelTests(unittest.TestCase):
    def test_unique_keys_only_and_never_join_by_address(self):
        rows = [
            hold.Label("sample", ("fn",), hold.MP, "same"),
            hold.Label("sample", ("other",), hold.SP, "same"),
            hold.Label("sample", ("fn",), hold.SP, "moved"),
            hold.Label("sample", ("Fn",), hold.MP, "unrelated"),
        ]
        pairs, omitted = hold.pair_labels(rows)
        self.assertEqual(pairs, [hold.Pair("sample", ("fn",), "same", "moved")])
        self.assertEqual(omitted["sample"], {"MP only": 1, "SP only": 1})

    def test_folding_duplicates_and_multiple_addresses_do_not_break_ties(self):
        rows = [
            hold.Label("sample", ("a",), hold.MP, "one"),
            hold.Label("sample", ("b",), hold.MP, "one"),
            hold.Label("sample", ("a",), hold.SP, "two"),
            hold.Label("sample", ("b",), hold.SP, "three"),
            hold.Label("trace", ("c",), hold.SP, "four"),
            hold.Label("trace", ("c",), hold.SP, "five"),
            hold.Label("trace", ("c",), hold.MP, "six"),
        ]
        for order in (rows, reversed(rows)):
            pairs, omitted = hold.pair_labels(order)
            self.assertFalse(pairs)
            self.assertEqual(omitted["sample"]["ambiguous"], 2)
            self.assertEqual(omitted["trace"]["ambiguous"], 1)

    def test_order_and_content_names_are_never_used_for_scoring(self):
        def read(path):
            if path.name == "library.tsv":
                return [{"how": how} for how in ("order", "content", "sample", "item")]
            return []

        with patch.object(hold.c.validate, "rd", side_effect=read):
            self.assertFalse(list(hold.labels(hold.c.validate.ROOT)))


class ScoringTests(unittest.TestCase):
    def score(self, mp_digests, sp_digests):
        def graph(digests):
            return {va: hold.c.Function(40, 10, key) for va, key in digests.items()}

        mp, sp = graph(mp_digests), graph(sp_digests)
        expected = hold.Pair("test", ("held out",), "R", "T")
        return hold.score(hold.predict(mp, sp), [expected], hold.key_index(mp), hold.key_index(sp))[0]

    def test_unlabelled_distractors_still_force_abstention(self):
        row = self.score({"R": "body", "extra": "body"}, {"T": "body"})
        self.assertEqual((row.mp_to_sp, row.sp_to_mp), ("abstain", "abstain"))
        self.assertEqual(row.shape_signal, "collision")
        self.assertEqual((row.shared_keys, row.unique_keys, row.best_mp_hits, row.best_sp_hits), (1, 0, 2, 1))

    def test_picking_an_unlabelled_address_is_wrong_even_if_reverse_abstains(self):
        row = self.score({"R": "body"}, {"T": "different", "wrong": "body"})
        self.assertEqual((row.mp_to_sp, row.sp_to_mp), ("wrong", "abstain"))
        self.assertEqual((row.predicted_sp, row.predicted_mp), ("wrong", ""))
        self.assertEqual(row.shape_signal, "none")

    def test_missing_metadata_and_zero_predictions_remain_visible(self):
        row = self.score({}, {"T": "body"})
        self.assertEqual(row.shape_signal, "missing")
        output = StringIO()
        with redirect_stdout(output):
            hold.summary([row], {}, "default")
        self.assertIn("mp_to_sp\t1\t0\t0\t1\tn/a\t0.00", output.getvalue())

    def test_abstention_is_not_an_error_or_a_hit(self):
        correct = self.score({"R": "A"}, {"T": "A"})
        wrong = self.score({"R": "A"}, {"T": "B", "extra": "A"})
        abstain = self.score({"R": "A"}, {"T": "B"})
        output = StringIO()
        with redirect_stdout(output):
            hold.summary([correct, wrong, abstain], {}, "default")
        self.assertIn("mp_to_sp\t3\t1\t1\t1\t50.00\t66.67", output.getvalue())
        self.assertIn("sp_to_mp\t3\t1\t0\t2\t100.00\t33.33", output.getvalue())

    def test_predictions_freeze_before_labels_are_opened(self):
        calls = []

        def predict(mp, sp):
            calls.append("predict")
            return hold.Assignment(set(), set(), {}, {})

        def labels(root):
            calls.append("labels")
            return []

        with (patch.object(hold, "load_graphs", return_value=({}, {})),
              patch.object(hold, "predict", side_effect=predict), patch.object(hold, "labels", side_effect=labels),
              redirect_stdout(StringIO())):
            with patch("sys.argv", ["store_holdout.py", "--predictions"]):
                hold.main()
            self.assertEqual(calls, ["predict"])
            calls.clear()
            with patch("sys.argv", ["store_holdout.py"]):
                hold.main()
            self.assertEqual(calls, ["predict", "labels"])
