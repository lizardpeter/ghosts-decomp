"""Run with python3 -m unittest discover -s tests -p test_matching_candidates.py."""
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.match import candidates


def function(size=50, instructions=12, digest=""):
    return candidates.Function(size, instructions, digest)


class DiscoveryTests(unittest.TestCase):
    def test_names_and_absolute_addresses_are_irrelevant(self):
        def build(caller, child, name):
            with tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                (root / "functions.tsv").write_text(
                    "va\tsize\tinstructions\tbytes_sha256\tthunk\tname\n"
                    f"{caller}\t50\t12\t\t\t{name}\n{child}\t9\t2\t\t\t{name}\n"
                    "140000004\t10\t2\t\tthunk\tstub\n140000008\t1\t0\t\t\tdata\n")
                (root / "callgraph.tsv").write_text(
                    "caller\tcallee\tkind\tsite\n"
                    f"{caller}\t{child}\tcall\t{int(caller, 16) + 24:09X}\n"
                    f"{caller}\t{child}\tcall\t{int(caller, 16) + 10:09X}\n"
                    f"{caller}\t{caller}\tcall\t{caller}\n{caller}\t140000004\tcall\t{caller}\n"
                    f"{caller}\t140000008\tcall\t{caller}\n{caller}\t140000010\tcall\t{caller}\n")
                result = candidates.graph(root)
                self.assertEqual(set(result), {caller, child})
                return result

        ref = build("140001000", "140009000", "known")
        tgt = build("140009000", "140001000", "anonymous")
        tgt["140009000"].calls.reverse()
        self.assertEqual(candidates.discover(ref, tgt), {
            ("140009000", "140001000"): {"sites", "callees"},
            ("140001000", "140009000"): {"callers", "caller-site"},
        })

    def test_same_size_or_tiny_body_alone_is_insufficient(self):
        a = {"A": function(), "B": function(8, 2, "tiny")}
        self.assertEqual(candidates.discover(a, a), {})

    def test_repeated_body_is_ambiguous_on_either_side(self):
        a = {"A": function(digest="body")}
        b = {"B": function(digest="body"), "C": function(digest="body")}
        self.assertEqual(candidates.discover(a, b), {})
        self.assertEqual(candidates.discover(b, a), {})

    def test_disagreement_discards_every_competing_pair(self):
        a = {"A": function(digest="body"), "helper": function()}
        b = {"B": function(digest="body"), "C": function(), "helper": function()}
        for f in (a["A"], b["C"]):
            f.calls = [(15, "call", "helper"), (27, "tailcall", "helper")]
        for first, second in ((a, b), (b, a)):
            self.assertEqual(candidates.discover(first, second), {("helper", "helper"): {"caller-site"}})

    def test_offsets_kinds_and_multiplicity_must_agree(self):
        a = {"a": function(), "child": function()}
        b = {"b": function(), "child": function()}
        a["a"].calls = [(10, "call", "child"), (30, "call", "child")]
        for changed in ([], [(31, "call", "child")], [(30, "tailcall", "child")]):
            b["b"].calls = [(10, "call", "child"), *changed]
            self.assertEqual(candidates.discover(a, b), {})


class EvaluationTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.enterContext(patch.object(candidates.validate, "ROOT", self.root))
        self.ref = self.root / "analysis" / "ref"
        self.tgt = self.root / "analysis" / "tgt"
        self.match = self.tgt / "match"
        self.rec = self.root / "records"
        self.ref.mkdir(parents=True)
        self.match.mkdir(parents=True)
        self.rec.mkdir()
        self.header = "va\tmap_name\tpdb_name\tsource\n"
        self.columns = "target_va\tref_build\tref_va\tref_name\n"
        (self.ref / "functions.tsv").write_text(
            self.header + "".join(f"R{i}\t?F{i}\tF{i}\titem.cpp\n" for i in range(10)))
        (self.tgt / "functions.tsv").write_text(self.header + "".join(f"T{i}\t\t\t\n" for i in range(10)))
        (self.rec / "names.tsv").write_text(
            "build\tva\tkind\tmethod\tname\tsymbol\n"
            "tgt\tT4\tfunction\tunnamed\tF4\t\n"
            "tgt\tT5\tfunction\ttest\tOther\t?F5\n"
            "tgt\tT6\tfunction\ttest\tSomethingElse\t\n"
            "tgt\tT9\tdata\ttest\tF9\t\n")
        (self.rec / "functions.tsv").write_text("build\tva\tstatus\ntgt\tT5\tmatches\ntgt\tT7\tcompiles\n")
        (self.rec / "library.tsv").write_text("build\tva\ntgt\tT8\nref\tT9\n")

    def test_reservations_do_not_inflate_the_review_queue(self):
        (self.match / "ref.tsv").write_text(
            self.columns + "T0\tref\tR0\tF0\nT1\tref\tRX\tX\nTX\tref\tR2\tF2\n")
        (self.match / "functions.tsv").write_text(self.columns + "T3\tother\tRY\tY\n")
        queue, groups = candidates.evaluate("ref", "tgt", [(f"T{i}", f"R{i}") for i in range(10)])
        self.assertEqual(queue, {("T9", "R9"): ("F9", "item.cpp")})
        self.assertEqual(groups["all"], {"agree": 1, "disagree": 1, "unknown": 8})
        self.assertEqual(groups["tested subset"], {"agree": 1})
        self.assertEqual(groups["already matched"].total(), 1)
        self.assertEqual(groups["endpoint conflict"].total(), 2)
        self.assertEqual(groups["other reference"].total(), 1)
        self.assertEqual(groups["authored"].total(), 4)
        self.assertEqual(groups["library"].total(), 1)

    def test_suppress_taken_alias_and_distinguish_nonunique_agreement(self):
        (self.match / "functions.tsv").write_text(self.columns + "TX\tother\tRY\t?F0\n")
        (self.ref / "functions.tsv").write_text(
            self.header + "R0\t?F0\tF0\titem.cpp\nR1\t?A\tCommon\titem.cpp\nR2\t?B\tCommon\titem.cpp\n")
        (self.tgt / "functions.tsv").write_text(
            self.header + "T0\t?F0\tF0\titem.cpp\nT1\t?Z\tCommon\titem.cpp\n")
        queue, groups = candidates.evaluate("ref", "tgt", [("T0", "R0"), ("T1", "R1")])
        self.assertEqual(queue, {("T1", "R1"): ("?A", "item.cpp")})
        self.assertEqual(groups["name unavailable"], {"agree": 1})
        self.assertEqual(groups["candidates"], {"ambiguous": 1})

    def test_shared_folded_body_can_score_but_cannot_supply_a_single_name(self):
        (self.ref / "pdb").mkdir()
        (self.ref / "pdb" / "functions.tsv").write_text("va\tname\nR0\tSecondIdentity\n")
        (self.tgt / "functions.tsv").write_text(self.header + "T0\t\tSecondIdentity\tother.cpp\n")
        queue, groups = candidates.evaluate("ref", "tgt", [("T0", "R0")])
        self.assertEqual(queue, {})
        self.assertEqual(groups["folded source"], {"agree": 1})

    def test_partial_symbols_use_authored_labels_only_for_missing_addresses(self):
        (self.tgt / "functions.tsv").write_text(self.header + "T0\t\t f0 \tother.cpp\n")
        _, groups = candidates.evaluate("ref", "tgt", [("T0", "R0"), ("T5", "R5")])
        self.assertEqual(groups["authored"], {"agree": 1})
        self.assertEqual(groups["candidates"], {"disagree": 1})

    def test_refuse_inconsistent_baseline(self):
        (self.match / "functions.tsv").write_text(self.columns + "T0\tref\tR0\tF0\n")
        with self.assertRaisesRegex(ValueError, "missing pairs"):
            candidates.existing("ref", "tgt")

    def test_read_only_report_separates_summary_and_candidates(self):
        for build, va in ((self.ref, "R9"), (self.tgt, "T9")):
            path = build / "ghidra"
            path.mkdir()
            (path / "functions.tsv").write_text(f"va\tsize\tinstructions\tbytes_sha256\tthunk\n{va}\t50\t12\tbody\t\n")
            (path / "callgraph.tsv").write_text("caller\tcallee\tkind\tsite\n")

        def snapshot():
            return {f: f.read_bytes() for f in self.root.rglob("*") if f.is_file()}

        before = snapshot()
        for summary_only in (False, True):
            out, err = StringIO(), StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                candidates.report("ref", "tgt", summary_only)
            self.assertIn("candidates", err.getvalue())
            if summary_only:
                self.assertEqual(out.getvalue(), "")
            else:
                self.assertIn("T9\tref\tR9\tF9\titem.cpp\tbytes\tlow\t", out.getvalue())
            self.assertEqual(snapshot(), before)


class NeighborhoodTests(unittest.TestCase):
    def setUp(self):
        self.anchors = {"ta": "ra", "tb": "rb", "tc": "rc"}
        self.ref = {"r": function()}
        self.tgt = {"t": function()}
        self.ref["r"].calls = [(10, "call", "ra"), (20, "call", "ra"), (30, "tailcall", "rb")]
        self.tgt["t"].calls = [(11, "tailcall", "tb"), (32, "call", "ta"), (42, "call", "ta")]
        self.ref["r"].callers = [(16, "call", "rc")]
        self.tgt["t"].callers = [(8, "call", "tc")]

    def predict(self):
        return candidates.neighbors(self.ref, self.tgt, self.anchors)

    def test_reordering_and_different_offsets_are_allowed(self):
        self.assertEqual(self.predict(), {("t", "r"): 3})

    def test_preserve_edge_kind_direction_and_multiplicity(self):
        f = self.tgt["t"]
        old = f.calls[0]
        f.calls[0] = (11, "call", "tb")
        self.assertEqual(self.predict(), {})
        f.calls[0] = old
        f.callers.append(f.calls.pop())
        self.assertEqual(self.predict(), {})
        f.callers.pop()
        self.assertEqual(self.predict(), {})

    def test_unanchored_callers_and_large_shape_changes_still_matter(self):
        self.tgt["t"].callers.append((18, "call", "unknown"))
        self.assertEqual(self.predict(), {})
        self.tgt["t"].callers.pop()
        self.tgt["t"].size *= 2
        self.assertEqual(self.predict(), {})

    def test_unique_in_each_whole_build_including_anchors(self):
        self.ref["ra"] = self.ref["r"]
        self.assertEqual(self.predict(), {})
        self.anchors["duplicate"] = "ra"
        with self.assertRaisesRegex(ValueError, "one-to-one"):
            self.predict()

    def test_two_anchors_require_both_directions_and_equal_shape(self):
        self.ref["r"].callers.clear()
        self.tgt["t"].callers.clear()
        self.assertEqual(self.predict(), {})
        self.ref["r"].callers.append((55, "call", "ra"))
        self.tgt["t"].callers.append((56, "call", "ta"))
        self.assertEqual(self.predict(), {("t", "r"): 2})
        self.tgt["t"].instructions += 1
        self.assertEqual(self.predict(), {})


class BridgeTests(unittest.TestCase):
    def test_duplicate_and_disagreeing_folded_aliases_do_not_anchor(self):
        left = {"A": {"plain", "decorated"}, "B": {"dup"}, "C": {"dup"}, "D": {"good", "good2"}}
        right = {"1": {"plain"}, "2": {"decorated"}, "3": {"dup"}, "4": {"good", "good2"}}
        self.assertEqual(candidates.bridge_links(left, right), {"4": "D"})
        self.assertEqual(candidates.bridge_links(right, left), {"D": "4"})

    def test_reject_folds_and_aliases_shared_with_excluded_thunks(self):
        left = {"r": {"A"}, "thunk": {"A"}, "s": {"B", "Other"}, "u": {"C"}, "v": {"D"}}
        right = {"a": {"A"}, "b": {"B"}, "c": {"C", "Alias"}, "d": {"D"}}
        indexes = [(left, {"s"}), (right, {"c"})]
        with patch.object(candidates.validate, "symbol_index", side_effect=indexes):
            result = candidates.reference_links("ref", "via", {"r", "s", "u", "v"}, right)
        self.assertEqual(result, {"d": "v"})

    def test_skip_earlier_shapes_and_mark_neighbor_overlap(self):
        def node(prefix):
            f = function()
            f.calls = [(10, "call", prefix + x) for x in "abc"]
            return f

        anchors = {"ta": "va", "tb": "vb", "tc": "vc"}
        links = {"va": "ra", "vb": "rb", "vc": "rc"}
        ref = {"r": node("r")}
        tgt = {"t": node("t")}
        via = {"v": node("v")}
        result = candidates.via_neighbors(ref, tgt, via, anchors, links)
        self.assertEqual(result, ({("t", "r"): 3}, {("t", "r")}, 3))
        anchors["t"] = "other"
        self.assertEqual(candidates.via_neighbors(ref, tgt, via, anchors, links), ({}, set(), 3))

    def test_cross_architecture_needs_three_distinct_neighbors(self):
        ref = {"r": function()}
        tgt = {"t": function()}
        anchors = {"ta": "ra", "tb": "rb", "tc": "rc"}
        for prefix, f in (("t", tgt["t"]), ("r", ref["r"])):
            f.callers = [(1, "call", prefix + "a")]
            f.calls = [(2, "call", prefix + "b"), (3, "call", prefix + "b")]
        self.assertEqual(candidates.neighbors(ref, tgt, anchors, cross_arch=True), {})
        for prefix, f in (("t", tgt["t"]), ("r", ref["r"])):
            f.calls.append((4, "call", prefix + "c"))
        tgt["t"].size *= 2
        self.assertEqual(candidates.neighbors(ref, tgt, anchors, cross_arch=True), {("t", "r"): 3})
