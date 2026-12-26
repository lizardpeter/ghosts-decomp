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

    def test_decoder_needs_exact_calls_to_independent_bitreader_entries(self):
        def case(name, file):
            return {"library": "flac", "source": f"flac-1.2.1/src/libFLAC/{file}.c", "name": name}

        tests = {("mp", "A"): case("find_metadata_", "stream_decoder"),
                 ("mp", "B"): case("FLAC__bitreader_read_raw_uint32", "bitreader"),
                 ("mp", "C"): case("FLAC__bitreader_skip_byte_block_aligned_no_crc", "bitreader")}
        rows = ["header", *[f"mp\t{v}\tflac\tbetween\t\t\t\tyes" for v in "BC"]]
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = root / "analysis/mp/ghidra/callgraph.tsv"
            path.parent.mkdir(parents=True)
            header = "caller\tcallee\tkind\n"
            calls = "A\tB\tcall\n" * 4 + "A\tC\tcall\n"
            path.write_text(header + calls)
            populated = samples.overlay(rows, tests, root)
            self.assertEqual(len(populated), 4)
            self.assertEqual(samples.overlay(populated, tests, root), populated)
            for wrong in (calls.replace("call", "jump", 1), calls + "A\tD\tcall\n",
                          calls.replace("B", "C", 1), calls.replace("A", "X", 1)):
                path.write_text(header + wrong)
                with self.assertRaisesRegex(ValueError, "bitreader call evidence"):
                    samples.overlay(populated, tests, root)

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

    def test_review_counts_new_names_separately_from_new_attributions(self):
        from tools.external import review, source_traces

        header = "build\tva\tlibrary\thow\tname\tsource\tscore\tupstream"
        before = [header, "mp\tA\tflac\tbetween\t\t\t\tyes", "mp\tB\tflac\titem\t\t\t\tyes"]
        current = [header, "mp\tA\tflac\tsample\tdecoder\tflac/read.c\t\tyes", before[-1],
                   "mp\tC\tclient\ttrace\topen\tclient/api.cpp\t\tyes"]
        samples_by_va = {("mp", "A"): dict(name="decoder", library="flac", source="flac/read.c", suite="reader")}
        traces = {("mp", "C"): source_traces.Anchor("client/api.cpp", 3, "open", (4,), ("open",), "log")}
        rows = review.changes(before, current, traces, samples_by_va)
        self.assertEqual([r[3] for r in rows], ["new name", "new attribution"])
        self.assertEqual((rows[0][7], rows[1][9]), ("reader", 3))
        self.assertEqual(review.changes(current, current, traces, samples_by_va), [])
        with self.assertRaisesRegex(ValueError, "outside the supplied evidence"):
            review.changes(before, [*current[:2], current[3]], traces, samples_by_va)
        with self.assertRaisesRegex(ValueError, "duplicate library address"):
            review.changes(before, [*current, current[-1]], traces, samples_by_va)

    def test_utf8_sweep_is_limited_to_scalars_shorter_than_one_word(self):
        import random
        import flac
        for value in (-1, 0xd800, 0xdfff, 0x10000):
            with self.assertRaisesRegex(ValueError, "scalar"):
                flac.read_word("bitreader_read_utf8_uint32", None, 0, random.Random(0), scalar_value=value)

    def test_distinct_database_implementations_need_unique_symbols_and_paired_modules(self):
        symbols = {"inflate": {"A"}, "db_inflate": {"B"}}
        modules = {"inflate": {"zlib/inflate.c"}, "db_inflate": {"db_zlib/db_inflate.c"}}
        source = "zlib-1.1.4/inflate.c"
        self.assertTrue(samples.database_pair(symbols, modules, "db_inflate", source))
        self.assertFalse(samples.database_pair(symbols, modules, "db_inflate", "zlib-1.1.4/trees.c"))
        self.assertFalse(samples.database_pair(symbols, {}, "db_inflate", source))
        symbols["db_inflate"].add("C")
        self.assertFalse(samples.database_pair(symbols, modules, "db_inflate", source))

    def test_suite_isolation_even_with_functions_on_the_same_page(self):
        from listings import map_bodies

        bodies = {"140001000": [(0x140001000, b"\xc3")],
                  "140001020": [(0x140001020, b"\x90\xc3")]}
        first = map_bodies(bodies, ["140001000"])
        second = map_bodies(bodies, ["140001020"])
        self.assertEqual(bytes(first.mu.mem_read(0x140001020, 2)), b"\xcc\xcc")
        self.assertEqual(bytes(second.mu.mem_read(0x140001020, 2)), b"\x90\xc3")
        self.assertEqual(bytes(second.mu.mem_read(0x140001000, 1)), b"\xcc")

    def test_missing_jpeg_entry_requires_both_loops_and_all_refill_sites(self):
        source = "stb_image-1.33/stb_image.c"
        names = ["decode_block", "parse_entropy_coded_data", "idct_block", "grow_buffer_unsafe"]
        tests = {("mp", str(i)): dict(source=source, library="stb_image", name=name)
                 for i, name in enumerate(names)}
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp) / "analysis/mp/ghidra"
            folder.mkdir(parents=True)
            graph = folder / "callgraph.tsv"
            edges = "1\t0\tcall\n1\t2\tcall\n1\t3\tcall\n" * 2 + "0\t3\tcall\n" * 4
            key = "mp", "0"
            for ok, body in [(True, edges), (False, edges[9:]), (False, edges + "4\t0\tcall\n")]:
                graph.write_text("caller\tcallee\tkind\n" + body)
                self.assertEqual(samples.jpeg_block(key, tests[key], tests, tests.keys() - {key}, Path(tmp)), ok)
