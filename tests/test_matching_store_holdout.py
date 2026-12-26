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


class ProspectiveTests(unittest.TestCase):
    def test_prior_name_address_or_suite_change_cannot_supply_a_new_pair(self):
        prior = [{"library": "lib", "name": "old", "build": hold.MP, "va": "used"}]
        labels = []
        for name, va in (("old", "moved"), ("renamed", "used"), ("new", "fresh")):
            key = ("lib", "suite2", "src", name)
            labels.extend([hold.Label("sample", key, hold.MP, va), hold.Label("sample", key, hold.SP, name)])
        labels.append(hold.Label("trace", ("independent",), hold.SP, "alone"))
        pairs, omitted = hold.pair_labels(labels, prior)
        self.assertEqual(pairs, [hold.Pair("sample-new", ("lib", "suite2", "src", "new"), "fresh", "new")])
        self.assertFalse(omitted)

    def test_filtering_old_cases_does_not_make_a_shared_address_unique(self):
        prior = [{"library": "lib", "name": "old", "build": hold.MP, "va": "moved"}]
        labels = [hold.Label("sample", ("lib", "suite", "file", n), hold.MP, "fold") for n in ("new", "old")]
        labels.append(hold.Label("sample", ("lib", "suite", "file", "new"), hold.SP, "other"))
        pairs, omitted = hold.pair_labels(labels, prior)
        self.assertFalse(pairs)
        self.assertEqual(omitted["sample-new"], {"ambiguous": 1})

    def test_empty_prior_inventory_cannot_classify_every_sample_as_new(self):
        with self.assertRaisesRegex(ValueError, "no Store rows"):
            hold.pair_labels([], previous=[])

    def test_manifest_mismatch_stops_before_reading_either_inventory(self):
        from contextlib import redirect_stderr

        argv = ["store_holdout.py", "--check-manifest", "old.tsv", "--new-since", "prior.tsv"]
        with (patch.object(hold, "load_graphs", return_value=({}, {})),
              patch.object(hold.Path, "read_bytes", return_value=b"different"),
              patch.object(hold.c.validate, "rd") as read,
              patch("sys.argv", argv), redirect_stderr(StringIO()),
              self.assertRaises(SystemExit)):
            hold.main()
        read.assert_not_called()


class UniquenessTests(unittest.TestCase):
    def test_duplicate_occurrences_and_distinct_owners_are_different(self):
        keys = [(("caller-site", "same"), "a"), (("caller-site", "same"), "a"),
                (("caller-site", "same"), "b")]
        with patch.object(hold.c, "fingerprints", return_value=keys):
            _, hits, owners = hold.key_index({})
        self.assertEqual(hits["caller-site", "same"], 3)
        self.assertEqual(owners["caller-site", "same"], 2)

    def test_unique_key_does_not_override_conflicting_evidence(self):
        def function(digest=""):
            return hold.c.Function(40, 10, digest)

        mp = {"R": function("same"), "child": function()}
        sp = {"T": function("same"), "other": function(), "child": function()}
        for f in (mp["R"], sp["other"]):
            f.calls = [(5, "call", "child"), (15, "tailcall", "child")]
        pair = hold.Pair("sample", ("conflict",), "R", "T")
        row, = hold.score(hold.predict(mp, sp), [pair], hold.key_index(mp), hold.key_index(sp))
        self.assertEqual((row.unique_keys, row.shape_signal), (1, "contested"))
        self.assertEqual((row.mp_to_sp, row.sp_to_mp), ("abstain", "abstain"))

    def test_graph_match_can_succeed_without_a_shared_shape_key(self):
        mp = {"R": hold.c.Function(40, 10, "")}
        sp = {"T": hold.c.Function(44, 11, "")}
        for i in range(3):
            mp[f"R{i}"] = hold.c.Function(65, 12, str(i))
            sp[f"T{i}"] = hold.c.Function(65, 12, str(i))
            mp["R"].calls.append((2 + 8 * i, "call", f"R{i}"))
            sp["T"].calls.append((4 + 8 * i, "call", f"T{i}"))
        pair = hold.Pair("sample", ("graph",), "R", "T")
        row, = hold.score(hold.predict(mp, sp), [pair], hold.key_index(mp), hold.key_index(sp))
        self.assertEqual((row.mp_methods, row.sp_methods), ("neighbors", "neighbors"))
        self.assertEqual((row.mp_to_sp, row.shape_signal), ("correct", "none"))


class ComparisonTests(unittest.TestCase):
    def test_shared_snapshot_separates_control_and_preserves_new_subset(self):
        def load(control):
            digest = "" if control else "unique"
            return {"R": hold.c.Function(50, 12, digest)}, {"T": hold.c.Function(50, 12, digest)}

        raw = [hold.Label("sample", ("lib", "suite", "src", "new"), hold.MP, "R"),
               hold.Label("sample", ("lib", "suite", "src", "new"), hold.SP, "T")]
        prior = [{"build": hold.MP, "va": "old", "library": "lib", "name": "old"}]
        regular = b"mp_va\tsp_va\tmethods\tanchors\nR\tT\tbytes\t0\n"
        control = b"mp_va\tsp_va\tmethods\tanchors\nR\t\tabstain\t0\n\tT\tabstain\t0\n"
        with (patch.object(hold, "load_graphs", side_effect=load),
              patch.object(hold.Path, "read_bytes", side_effect=[regular, control, regular, control]),
              patch.object(hold.c.validate, "rd", return_value=prior), patch.object(hold, "labels", return_value=raw) as labels):
            output = StringIO()
            with redirect_stdout(output):
                hold.compare(hold.Path("."), False)
            labels.assert_called_once()
            self.assertEqual(output.getvalue().count("precision_pct"), 1)
            self.assertIn("default\tsample-new\tmp_to_sp\t1\t1\t0\t0", output.getvalue())
            self.assertIn("no-digest\tsample\tmp_to_sp\t1\t0\t0\t1", output.getvalue())
            details = StringIO()
            with redirect_stdout(details):
                hold.compare(hold.Path("."), True)
            self.assertEqual(len(details.getvalue().splitlines()), 3)
            self.assertIn("default\t1\tsample", details.getvalue())
