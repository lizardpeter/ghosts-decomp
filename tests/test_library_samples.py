"""Consistency of the source and address evidence used by the library sample suite."""
import hashlib
import sys
import tempfile
import unittest
from pathlib import Path

from tools.external import samples

sys.path.insert(0, str(Path(__file__).resolve().parent / "external"))
from listings import check_body  # noqa: E402


class LibrarySampleTests(unittest.TestCase):
    def test_only_supported_corrections_displace_content_evidence(self):
        case = {"library": "flac", "name": "FLAC__lpc_restore_signal_wide", "source": "lpc.c"}
        tests = {("mp", "A"): case}
        original = "mp\tA\tflac\tcontent\tFLAC__lpc_compute_residual_from_qlp_coefficients_wide\tlpc.c\t0.53\tyes"
        corrected = samples.overlay(["header", original], tests)
        self.assertEqual(corrected[1], "mp\tA\tflac\tsample\tFLAC__lpc_restore_signal_wide\tlpc.c\t\tyes")
        self.assertEqual(samples.overlay(corrected, tests), corrected)
        with self.assertRaisesRegex(ValueError, "without a test"):
            samples.overlay(corrected, {})
        with self.assertRaisesRegex(ValueError, "review"):
            samples.overlay(["header", original.replace("wide", "another")], tests)
        with self.assertRaisesRegex(ValueError, "wrong library"):
            samples.overlay(["header", original.replace("flac", "other")], tests)

    def test_prior_cluster_can_be_absent_only_with_independent_byte_evidence(self):
        case = {"library": "lib", "name": "example", "source": "lib/file.c"}
        tests = {("mp", "A"): case, ("sp", "B"): case}
        base = ["header", "mp\tA\tlib\tbetween\t\t\t\tyes"]
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for build, va in tests:
                folder = root / "analysis" / build
                folder.mkdir(parents=True)
                (folder / "functions.tsv").write_text(
                    "va\tsize\tinstructions\tbytes_sha256\n" + va + "\t48\t12\tsame\n")
            self.assertEqual(len(samples.overlay(base, tests, root)), 3)
            p = root / "analysis/sp/functions.tsv"
            p.write_text(p.read_text().replace("same", "different"))
            with self.assertRaisesRegex(ValueError, "missing independent"):
                samples.overlay(base, tests, root)
            with self.assertRaisesRegex(ValueError, "missing independent"):
                samples.overlay(["header"], tests, root)

    def test_listing_requires_complete_nonoverlapping_bytes(self):
        body = [(0x100, b"ab"), (0x104, b"c")]
        row = dict(size="3", instructions="2", bytes_sha256=hashlib.sha256(b"abc").hexdigest())
        check_body("100", body, row)
        for invalid in [body[:1], [body[0], (0x101, b"c")], [body[0], (0x104, b"x")]]:
            with self.assertRaises(ValueError):
                check_body("100", invalid, row)

    def test_every_address_needs_the_requested_number_of_calls(self):
        from collections import Counter
        from verify import check_calls

        entries = [("A", "first"), ("B", "second")]
        check_calls("example", entries, Counter(A=2, B=2), 2)
        for incorrect in [Counter(A=4), Counter(A=2, B=1), Counter(A=2, B=2, C=1)]:
            with self.assertRaisesRegex(ValueError, "missing calls"):
                check_calls("example", entries, incorrect, 2)

    def test_callback_registration_preserves_existing_code(self):
        from listings import SampleMachine, callback_pages

        machine = SampleMachine()
        target = 0x760000
        callback_pages(machine, [target])
        machine.poke(target, bytes.fromhex("b807000000c3"))
        callback_pages(machine, [target + 32, target + 4096])
        self.assertEqual(machine.call(target, [], "int")[0], 7)
        self.assertEqual(machine.calls, {"000760000": 1})
        self.assertEqual(bytes(machine.mu.mem_read(target + 4096, 4)), b"\xcc" * 4)

    def test_database_prefix_requires_reference_alias_at_one_address(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for folder in ["analysis/iw6_ds_ps4/pdb", "records", "external"]:
                (root / folder).mkdir(parents=True)
            (root / "external/stream.c").write_text("void entry(void) {}")
            (root / "records/library_tests.tsv").write_text(
                "build\tva\tlibrary\tsuite\tname\tsource\nmp\tA\tzlib\tstreams\tdb_entry\tstream.c\n")
            symbols = root / "analysis/iw6_ds_ps4/pdb/functions.tsv"
            symbols.write_text("va\tname\n1\tdb_entry\n2\tentry\n")
            with self.assertRaisesRegex(ValueError, "folded reference"):
                samples.cases(root)
            symbols.write_text("va\tname\n1\tdb_entry\n1\tentry\n")
            self.assertEqual(samples.cases(root)["mp", "A"]["name"], "db_entry")
