"""Run with python3 -m unittest discover -s tests -p test_matching_store_queue.py."""
import unittest
from unittest.mock import patch

from tools.match import store_queue as sq


def proposal(target, build, va, name):
    return sq.c.Candidate(target, build, va, name, "source.cpp", "sites", "low", "evidence")


class StoreQueueTests(unittest.TestCase):
    def setUp(self):
        self.mp = {"M1": {"First", "?First"}, "M2": {"Second"}, "M3": {"Third"}}
        self.server = {"R1": {"First"}, "R2": {"Second"}, "R3": {"Third"}}
        self.client = {"C1": {"First"}}
        self.old = []
        self.enterContext(patch.object(sq.c.validate, "names", side_effect={
            sq.SERVER: self.server, sq.CLIENT[sq.SP]: self.client,
        }.__getitem__))
        self.enterContext(patch.object(sq.c, "records", side_effect={
            sq.MP: (self.mp, set(self.mp), {"M1", "M2"}, {"M2"}),
            sq.SP: ({}, {"author"}, set(), {"lib"}),
        }.__getitem__))
        self.enterContext(patch.object(sq.c, "existing", return_value=(set(), self.old)))

    def test_only_unique_tested_nonlibrary_source_names(self):
        rows = [dict(va=v, name=n, symbol="", source="source.cpp", build=sq.MP, kind="function", method="test")
                for v, n in (("M1", "First"), ("M2", "Second"), ("M3", "Third"))]
        with patch.object(sq.c.validate, "rd", return_value=rows):
            self.assertEqual(sq.tested_identities(), {"M1": ("First", "source.cpp")})
            self.mp["M2"].add("First")
            self.assertEqual(sq.tested_identities(), {})
            self.mp["M2"].remove("First")
            rows.append(dict(rows[0], symbol="?DifferentOverload"))
            self.assertEqual(sq.tested_identities(), {})
            rows.pop()
            rows[0]["method"] = "unnamed"
            self.assertEqual(sq.tested_identities(), {})

    def test_existing_target_comparison_and_reservations(self):
        self.old.extend(dict(target_va=v, ref_build=sq.CLIENT[sq.SP], ref_va="C1", ref_name="First")
                        for v in ("old1", "old2"))
        rows = [proposal("old1", sq.MP, "M1", "First"), proposal("old2", sq.MP, "M2", "Second"),
                proposal("other", sq.MP, "M1", "First"), proposal("lib", sq.SERVER, "R2", "Second"),
                proposal("author", sq.SERVER, "R3", "Third")]
        queue, stats = sq.consolidate(sq.SP, rows)
        self.assertEqual(queue, [])
        self.assertEqual(stats, {"existing agreement": 1, "existing disagreement": 1,
                                 "reserved target": 2, "reserved name": 1})

    def test_no_address_tiebreak_or_duplicate_names(self):
        rows = [proposal("A", sq.SERVER, "R1", "First"), proposal("B", sq.MP, "M1", "First"),
                proposal("C", sq.SERVER, "R2", "Second"), proposal("C", sq.MP, "M3", "Third")]
        for order in (rows, reversed(rows)):
            queue, stats = sq.consolidate(sq.SP, order)
            self.assertEqual(queue, [])
            self.assertEqual(stats, {"alias conflict": 2, "target conflict": 1})

    def test_corroboration_keeps_reference_and_records_extra_evidence(self):
        rows = [proposal("T", sq.SERVER, "R1", "First"), proposal("T", sq.MP, "M1", "First")]
        queue, stats = sq.consolidate(sq.SP, rows)
        self.assertEqual(stats, {"corroborated": 1})
        self.assertEqual(len(queue), 1)
        self.assertEqual(queue[0].ref_build, sq.SERVER)
        self.assertIn(sq.MP + " M1", queue[0].evidence)
