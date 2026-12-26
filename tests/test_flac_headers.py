"""Ensure absent FLAC switch data cannot silently broaden header coverage."""
import random
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "external"))
import headers  # noqa: E402


class HeaderFixtures(unittest.TestCase):
    def setUp(self):
        self.lines = []
        for table, labels in enumerate(headers.LABELS):
            self.lines.append("switchD:")
            for label in sorted(labels):
                self.lines.extend([f"caseD_{label:x}:", f"  140000{table}{label:02X}  90  NOP"])

    def test_dispatch_requires_explicit_labels(self):
        groups = headers.targets(self.lines)
        self.assertEqual(groups[1][12], 0x14000010C)
        self.assertNotIn(7, groups[0])
        self.assertNotIn(14, groups[1])

    def test_incomplete_duplicate_or_detached_labels_fail(self):
        for broken in (self.lines[:-2], self.lines[:-1], self.lines + self.lines[-2:],
                       self.lines[:2] + [""] + self.lines[2:]):
            with self.assertRaises(ValueError):
                headers.targets(broken)

    def test_header_generator_uses_labelled_cases(self):
        class Tables:
            @staticmethod
            def FLAC__crc8(data, size):
                return 0

        rng = random.Random(24)
        for i in range(1024):
            body = headers.payload(rng, i, Tables)
            if body[2] == 255:
                continue  # Decoder returns before the first switch.
            self.assertIn(body[2] >> 4, headers.LABELS[0])
            self.assertIn(body[2] & 15, headers.LABELS[1])
            self.assertIn(body[3] >> 1 & 7, headers.LABELS[2])
