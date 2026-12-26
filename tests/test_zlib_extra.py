"""Regression tests for the synthetic inputs and scope of the zlib comparisons."""
import random
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "external"))
import zlib_extra as extra  # noqa: E402
from zlib_extra_decode import WORK, case_targets  # noqa: E402
from zlib_extra_dynamic import store_order  # noqa: E402
from differential.harness import HEAP  # noqa: E402
from inflate import ALLOC, FREE  # noqa: E402


class ZlibExtra(unittest.TestCase):
    def test_entries_do_not_count_nested_calls(self):
        for index in range(2):
            addresses = [va for va, _ in extra.entries(index)]
            self.assertEqual(len(set(addresses)), len(addresses))
            self.assertTrue(set(addresses).isdisjoint(extra.dependencies(index)))

    def test_switch_dispatch_requires_complete_distinct_labels(self):
        def switch(numbers):
            return [line for n in numbers for line in
                    (f"caseD_{n}:\n", f"  1400010{n:02X}  90  NOP\n")]

        lines = switch(reversed(range(10)))
        self.assertEqual(case_targets(lines), list(range(0x140001000, 0x14000100A)))
        for invalid in [lines[2:], lines + lines[:2], lines[:-1], ["caseD_a:", *lines],
                        [lines[0], "unrelated:", *lines[1:]], [lines[0], lines[3], *lines[2:]]]:
            with self.assertRaises(ValueError):
                case_targets(invalid)

    def test_generated_huffman_alphabets_are_complete(self):
        rng = random.Random(75)
        for op in (0, 1, 2):
            for _ in range(20):
                data, nl, nd = extra.table_case(rng, op)
                codes = struct.unpack_from(f"<{nl + nd}I", data, extra.LENGTHS)
                for tree in (codes[:nl], codes[nl:]):
                    if tree:
                        self.assertTrue(all(0 <= n <= 15 for n in tree))
                        self.assertEqual(sum(1 << (15 - n) for n in tree if n), 1 << 15)
                if op == 2:
                    self.assertGreater(codes[256], 0)

    def test_lz77_matches_refer_to_available_history(self):
        rng = random.Random(29)
        seen_match = False
        for i in range(32):
            distances, symbols, raw = extra.blocks.tokens(rng, i)
            expanded = bytearray()
            for distance, symbol in zip(distances, symbols, strict=True):
                if distance == 0:
                    expanded.append(symbol)
                else:
                    seen_match = True
                    self.assertLessEqual(distance, len(expanded))
                    for _ in range(symbol + 3):
                        expanded.append(expanded[-distance])
            self.assertEqual(raw, expanded)
            self.assertLess(len(raw), 32768)
        self.assertTrue(seen_match)

    def test_dynamic_diagnostic_requires_the_specific_callback_difference(self):
        alloc = (ALLOC, 7, 1, 48)
        release = (FREE, 7, HEAP + WORK)
        events = [(ALLOC, 7, 278, 4), (ALLOC, 7, 19, 4), (FREE, 7, HEAP + WORK + 1536),
                  (ALLOC, 7, 288, 4), (FREE, 7, HEAP + WORK + 3072), alloc, release,
                  (FREE, 7, HEAP + WORK + 4608)]
        actual = store_order(events, 1)
        self.assertEqual(store_order(events[:-1], 0), actual[:-1])
        self.assertEqual(actual, [*events[:5], release, alloc, events[7]])
        for other in [events[:-1], actual, [*events[:5], (ALLOC, 7, 1, 96), *events[6:]]]:
            with self.assertRaises(AssertionError):
                store_order(other, 1)
        with self.assertRaisesRegex(AssertionError, "events"):
            extra.check_result("140000000", "blocks", 0, (1, [b"abc"], {}, actual), 1, b"abc", events)

    def test_return_buffers_and_guard_regions_are_observable(self):
        expected = b"abc123"
        for got in [(0, [expected], {}, []), (1, [b"abc124"], {}, []),
                    (1, [expected], {1: b"x"}, []), ("fault", [], {}, [])]:
            with self.assertRaises(AssertionError):
                extra.check_result("140000000", "block", 0, got, 1, expected, [])
