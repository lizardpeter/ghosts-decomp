"""Run with python3 -m unittest discover -s tests -p test_matching_candidates.py."""
import tempfile
import unittest
from pathlib import Path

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
