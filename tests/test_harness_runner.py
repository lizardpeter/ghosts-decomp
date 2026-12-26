"""Run the differential verdict and record checks on two synthetic images."""
import contextlib
import io
import struct
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from unicorn.x86_const import UC_X86_REG_RCX

from differential import run


def image(base, code):
    return SimpleNamespace(base=base, size=0x1000, data=code, iat={}, tls=None,
                           rdata=[], exports={"example": base})


class Verdicts(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "records").mkdir()
        (self.root / "recon.symbols.tsv").write_text("symbol\tva\nexample\t140000000\n")
        self.enterContext(patch.multiple(run, ROOT=self.root, OUT=self.root, BUILD="sample",
                                        __file__=str(self.root / "run.py"),
                                        reference_build=lambda: "sample", original_exe=lambda build: "example"))
        self.enterContext(patch.object(run.syms, "BUILD", None))
        self.enterContext(patch.object(run.symbols, "table", return_value={}))

    def check(self, inputs, code=b"\xc3", record="matches", extra_records="", options=("--check-records",),
              fixture="", note="", original=b"\xc3"):
        claim = f"sample\t140000000\t{record}\tsrc/example.cpp\t{note}\n" if record else ""
        (self.root / "records/functions.tsv").write_text(
            "build\tva\tstatus\tsrc\tnote\n" + claim + extra_records)
        case = {"symbol": "example", "inputs": inputs, "ret": "int"}
        (self.root / "test_example.py").write_text(f"CASES = {[case]!r}\n" + fixture)
        log = io.StringIO()
        images = [image(0x180000000, code), image(0x140000000, original)]
        with patch.object(run, "Image", side_effect=images), patch.object(sys, "argv", ["run.py", *options]), \
                patch.dict(sys.modules), patch.object(sys, "path", [str(self.root), *sys.path]), \
                contextlib.redirect_stdout(log), self.assertRaises(SystemExit) as exit:
            run.main()
        results = run.read_tsv(self.root / "test-results.tsv")
        return exit.exception.code, log.getvalue(), results

    def test_empty_input_list_cannot_substantiate_a_match(self):
        status, log, rows = self.check([])
        self.assertNotEqual(status, 0)
        self.assertIn("without a passing test", log)
        self.assertEqual(rows[0]["cases"], "0")
        self.assertIn("untestable", rows[0]["result"])

    def test_one_call_without_arguments_can_substantiate_a_match(self):
        status, log, rows = self.check([[]])
        self.assertEqual(status, 0, log)
        self.assertEqual(rows[0]["cases"], "1")
        self.assertEqual(rows[0]["result"], "pass")

    def test_empty_selection_is_reported(self):
        for options in (("--cases", "test_typo"), ("-k", "typo")):
            with self.subTest(options=options):
                status, log, rows = self.check([[]], options=options)
                self.assertNotEqual(status, 0)
                self.assertIn("no exports selected", log)
                self.assertEqual(rows, [])

    def test_failed_match_counts_as_one_failed_test(self):
        status, log, rows = self.check([[]], code=b"\xb8\x01\x00\x00\x00\xc3")  # mov eax, 1 / ret
        self.assertNotEqual(status, 0)
        self.assertIn("without a passing test", log)
        self.assertTrue(rows[0]["result"].startswith("FAIL"))
        self.assertTrue(log.splitlines()[-1].startswith("0/1 passed"), log)

    def test_failing_input_index_includes_faults_and_large_buffer_details(self):
        # The original reads byte zero. The copy reads byte one.
        original, code = b"\x0f\xb6\x01\xc3", b"\x0f\xb6\x41\x01\xc3"
        status, log, rows = self.check([[0], [b"xx"], [b"ab" + bytes(8190)]], original=original, code=code)
        self.assertNotEqual(status, 0, log)
        self.assertEqual(rows[0]["cases"], "2")
        for detail in ("inputs[2]", "8192 bytes", "original=97", "recon   =98"):
            self.assertIn(detail, log)
            self.assertIn(detail, rows[0]["result"])
        self.assertLess(len(rows[0]["result"]), 600)

    def test_mutated_output_reports_pointer_index_and_byte_offset(self):
        # The second pointer receives an incorrect byte at offset 256.
        code = b"\xc6\x82\x00\x01\x00\x00\x07\xc3"
        status, log, rows = self.check([[b"ok", bytes(1024)]], code=code)
        self.assertNotEqual(status, 0, log)
        self.assertIn("bufs_equal=False", log)
        self.assertIn("buffer 1 byte 256", rows[0]["result"])

    def test_returned_and_observed_string_details_include_late_bytes(self):
        left = b"x" * 1024
        right = left + b"!"
        want = left, [], {}, [("custom", left)]
        got = right, [], {}, [("custom", right)]
        report = run.mismatch(4, [], want, got, None)
        self.assertIn("return byte 1024", report)
        self.assertIn("call 0 field 1 byte 1024", report)
        self.assertLess(len(report), 600)

    def test_global_change_after_a_rebased_pointer_reports_the_affected_word(self):
        def stores(base, value):
            # Store the address of this function, then one byte in the following word.
            return (b"\x48\xb9" + struct.pack("<Q", 0x140000100)
                    + b"\x48\xb8" + struct.pack("<Q", base)
                    + b"\x48\x89\x01\xc6\x41\x08" + bytes([value]) + b"\x31\xc0\xc3")

        for a, b in ((1, 2), (0, 2), (1, 0)):
            with self.subTest(original=a, copy=b):
                status, log, rows = self.check([[]], original=stores(0x140000000, a), code=stores(0x180000000, b))
                self.assertNotEqual(status, 0, log)
                self.assertIn("globals_equal=False", log)
                self.assertIn("global 140000108", rows[0]["result"])
                self.assertIn("original=01 00" if a else "original=unchanged", log)
                self.assertIn("recon=02 00" if b else "recon=unchanged", log)

    def test_missing_claim_fails_verification_without_subtracting_a_real_pass(self):
        status, log, rows = self.check([[]], extra_records="sample\t140000010\tmatches\tsrc/other.cpp\t\n")
        self.assertNotEqual(status, 0)
        self.assertIn("140000010 without a passing test", log)
        self.assertEqual(rows[0]["result"], "pass")
        self.assertTrue(log.splitlines()[-1].startswith("1/1 passed"), log)

    def test_missing_fake_is_skipped_and_reported_only_once(self):
        inp = {"args": [], "fakes": {"missing": None}}
        status, log, rows = self.check([inp, inp])
        self.assertEqual(status, 0, log)
        self.assertEqual(log.count("has no missing"), 1)
        self.assertEqual(rows[0]["cases"], "2")

    def test_self_fake_cannot_hide_a_mutated_return(self):
        fixture = 'CASES[0]["fakes"] = {"example": lambda mu: 7}'
        status, log, rows = self.check([[]], code=b"\xb8\x01\x00\x00\x00\xc3", fixture=fixture)
        self.assertNotEqual(status, 0, log)
        self.assertIn("original=0", rows[0]["result"])
        self.assertIn("recon   =1", rows[0]["result"])

    def test_input_fake_cannot_replace_the_entry_through_an_alias(self):
        fixture = 'CASES[0]["inputs"][0]["fakes"] = {"alias": lambda mu: 1}'
        with patch.object(run.symbols, "table", return_value={"alias": (0x140000000, "function")}):
            status, log, rows = self.check([{"args": []}], code=b"\xb8\x01\x00\x00\x00\xc3", fixture=fixture)
        self.assertNotEqual(status, 0, log)
        self.assertTrue(rows[0]["result"].startswith("FAIL"))

    def test_documented_failure_is_neither_fatal_nor_a_pass(self):
        status, log, rows = self.check([[]], code=b"\x0f\x0b", record="compiles", note="stubbed in this build")
        self.assertEqual(status, 0, log)
        self.assertIn("0/1 passed, 1 known failure", log)
        self.assertTrue(rows[0]["result"].startswith("FAIL"))

    def test_reference_failure_claimed_only_for_another_build(self):
        claim = "other\t140000080\tmatches\tsrc/example.cpp\t\n"
        with patch.object(run.symbols, "table", return_value={"example": (0x140000080, "function")}):
            status, log, _ = self.check([[]], code=b"\x0f\x0b", record=None, extra_records=claim)
        self.assertEqual(status, 0, log)
        self.assertIn("0/1 passed, 1 claimed for and tested against another build only", log)

    def test_unclaimed_nonreference_failure_is_reported(self):
        with patch.object(run, "reference_build", return_value="reference"):
            status, log, _ = self.check([[]], code=b"\x0f\x0b", record=None)
        self.assertEqual(status, 0, log)
        self.assertIn("0/1 passed, 1 failing but not claimed for sample", log)

    def test_invalid_instruction_limit_cannot_disable_the_budget(self):
        # Use terminating code to avoid relying on an actual hang as the failure mode.
        for value in (0, -1, 1 << 64):
            with self.subTest(value=value):
                fixture = f'CASES[0]["instruction_limit"] = {value}'
                status, log, rows = self.check([[]], fixture=fixture)
                self.assertNotEqual(status, 0, log)
                self.assertIn("invalid instruction_limit", rows[0]["result"])
                self.assertEqual(rows[0]["cases"], "0")

    def test_unknown_observation_kind_cannot_silently_become_a_32_bit_integer(self):
        fixture = 'CASES[0]["observe"] = {"example": "x"}'
        status, log, rows = self.check([[1 << 40]], fixture=fixture)
        self.assertNotEqual(status, 0, log)
        self.assertIn("invalid observation", rows[0]["result"])

    def test_folded_observations_must_agree_on_the_signature(self):
        symbols = {"alias": (0x140000000, "function")}
        with patch.object(run.symbols, "table", return_value=symbols):
            fixture = 'CASES[0]["observe"] = {"example": "q", "alias": "i"}'
            status, log, rows = self.check([[1 << 40]], fixture=fixture)
            self.assertNotEqual(status, 0, log)
            self.assertIn("conflicting observations", rows[0]["result"])
            fixture = 'CASES[0]["observe"] = {"example": "q", "alias": "q"}  # same signature'
            status, log, rows = self.check([[1 << 40]], fixture=fixture)
            self.assertEqual(status, 0, log)

    def test_unresolved_observation_does_not_abort_other_results(self):
        fixture = 'CASES[0]["observe"] = {"missing": "q"}'
        status, log, rows = self.check([[]], fixture=fixture)
        self.assertNotEqual(status, 0, log)
        self.assertIn("untestable", rows[0]["result"])
        self.assertIn("missing", rows[0]["result"])

    def test_endless_automatic_inputs_are_untestable(self):
        case = {"inputs": [[]] * 30, "ret": "int", "instruction_limit": 4}
        with patch.object(run, "auto_case", return_value=(case, "generated")):
            status, log, rows = self.check([], original=b"\xeb\xfe", fixture="CASES = []")
        self.assertNotEqual(status, 0, log)
        self.assertEqual(rows[0]["cases"], "0")
        self.assertIn(f"instruction limit on {run.ENDLESS} inputs, none usable", rows[0]["result"])

    def test_multiple_declarations_contribute_to_one_result(self):
        fixture = 'CASES.extend([{**CASES[0], "inputs": [[1], [2]]}, {**CASES[0], "inputs": [[3]]}])'
        status, log, rows = self.check([[0]], fixture=fixture)
        self.assertEqual(status, 0, log)
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0]["cases"], "4")
        self.assertIn("3 declarations", log)

    def test_later_declaration_cannot_mask_a_failed_return_check(self):
        fixture = 'CASES.append({**CASES[0], "ret": "void"})'
        status, log, rows = self.check([[]], code=b"\xb8\x01\x00\x00\x00\xc3", fixture=fixture)
        self.assertNotEqual(status, 0, log)
        self.assertIn("test_example.CASES[0]", rows[0]["result"])
        self.assertIn("without a passing test", log)

    def test_duplicate_known_failure_is_exempted_only_once(self):
        fixture = 'CASES.append({**CASES[0], "ret": "void"})'
        status, log, rows = self.check([[]], code=b"\xb8\x01\x00\x00\x00\xc3", fixture=fixture,
                                       record="compiles", note="documented mismatch")
        self.assertEqual(status, 0, log)
        self.assertIn("0/1 passed, 1 known failure", log)
        self.assertIn("test_example.CASES[0]", rows[0]["result"])

    def test_later_declaration_has_its_own_instruction_limit_and_threshold(self):
        fixture = 'CASES.append({**CASES[0], "inputs": [[]], "instruction_limit": 1})'
        status, log, rows = self.check([[]] * 20, original=b"\x90\xc3", fixture=fixture)
        self.assertNotEqual(status, 0, log)
        self.assertIn("untestable", rows[0]["result"])
        self.assertIn("test_example.CASES[1]", rows[0]["result"])
        self.assertEqual(rows[0]["cases"], "20")

    def test_explicitly_inherited_inputs_are_counted_once(self):
        # The extension moves case-wide fakes onto shallow copies of the original input dicts.
        (self.root / "test_wrapper.py").write_text(
            'from test_example import CASES as BASE_CASES\n'
            'base = BASE_CASES[0]\n'
            'inputs = [{**inp, "fakes": base["fakes"]} for inp in base["inputs"]]\n'
            'CASES = [{**base, "fakes": {}, "inputs": inputs + [[b"more"]]}]\n')
        fixture = 'CASES[0]["fakes"] = {"helper": lambda mu: 0}'
        args = [{"args": [b"data"]} for _ in range(20)] + [{"args": [0]}]
        code = b"\x8b\x01\xc3"  # mov eax, [rcx] / ret. The null input faults.
        status, log, rows = self.check(args, code=code, original=code, fixture=fixture)
        self.assertEqual(status, 0, log)
        self.assertEqual(rows[0]["cases"], "21")
        self.assertIn("21 inherited inputs reused", log)

    def test_failure_in_wrapper_reports_absolute_input_index(self):
        fixture = 'CASES.append({**CASES[0], "inputs": CASES[0]["inputs"] + [[7]]})'
        code = b"\x89\xc8\xc3"  # mov eax, ecx / ret
        status, log, rows = self.check([[0]], code=code, fixture=fixture)
        self.assertNotEqual(status, 0, log)
        self.assertIn("test_example.CASES[1] inputs[1]", rows[0]["result"])

    def test_selecting_only_a_wrapper_runs_its_full_input_list(self):
        (self.root / "test_wrapper.py").write_text(
            'from test_example import CASES as BASE_CASES\n'
            'base = BASE_CASES[0]\n'
            'CASES = [{**base, "inputs": base["inputs"] + [[3]]}]\n')
        status, log, rows = self.check([[1], [2]], options=("--cases", "test_wrapper"))
        self.assertEqual(status, 0, log)
        self.assertEqual(rows[0]["cases"], "3")

    def test_extending_a_short_prefix_must_satisfy_the_new_threshold(self):
        fixture = 'CASES.append({**CASES[0], "inputs": CASES[0]["inputs"] + [[0]]})'
        code = b"\x8b\x01\xc3"
        status, log, rows = self.check([[b"data"]], code=code, original=code, fixture=fixture)
        self.assertNotEqual(status, 0, log)
        self.assertIn("test_example.CASES[1]", rows[0]["result"])
        self.assertIn("original faults on 1/2 inputs", rows[0]["result"])
        self.assertEqual(rows[0]["cases"], "1")

    def test_setup_and_alias_order_must_match_to_inherit(self):
        inp = {"args": [], "setup": lambda mu: None}
        base = {"inputs": [inp], "observe": {"helper": "i", "alias": "ii"}}
        longer = {**base, "inputs": [inp, []]}
        self.assertTrue(run.inherits(base, longer))
        longer["inputs"][0] = {**inp, "setup": lambda mu: None}
        self.assertFalse(run.inherits(base, longer))
        longer["inputs"][0] = inp
        longer["observe"] = {"alias": "ii", "helper": "i"}
        self.assertFalse(run.inherits(base, longer))

    def test_similar_inputs_with_distinct_settings_are_not_reused(self):
        fixture = (
            'base = CASES[0]\n'
            'longer = {**base, "inputs": base["inputs"] + [[2]]}\n'
            'CASES.append({**longer, "fakes": {"helper": lambda mu: 3}})\n'
            'CASES.append({**longer, "observe": {"example": "i"}})\n'
            'CASES.append({**longer, "inputs": [[1], [2]]})\n')
        status, log, rows = self.check([[1]], fixture=fixture)
        self.assertEqual(status, 0, log)
        self.assertEqual(rows[0]["cases"], "7")
        self.assertIn("0 inherited inputs reused", log)


class GlobalPointers(unittest.TestCase):
    def setUp(self):
        self.orig = image(0x140000000, bytes(4092) + b"end\0")
        self.recon = image(0x180000000, bytes(4092) + b"end\0")
        for img in (self.orig, self.recon):
            img.rdata = [(img.base + 4092, img.base + 4096)]
        self.machine = run.Machine(self.orig, self.recon)

    @staticmethod
    def pointer(va):
        return {i: bytes([v]) for i, v in enumerate(struct.pack("<Q", va))}

    def test_string_at_last_byte_of_image_does_not_require_a_thunk_read(self):
        want = self.pointer(self.orig.base + 4092)
        got = self.pointer(self.recon.base + 4092)
        self.assertIsNone(run.write_difference(want, got, self.machine, self.recon, {}))
        self.machine.mu.mem_write(self.recon.base + 4092, b"new")
        self.assertIsNotNone(run.write_difference(want, got, self.machine, self.recon, {}))

    def test_rebased_pointer_cannot_hide_missing_bytes_or_other_changes(self):
        want = self.pointer(self.orig.base)
        got = self.pointer(self.recon.base)
        mapping = {self.recon.base: self.orig.base}
        self.assertIsNone(run.write_difference(want, got, self.machine, self.recon, mapping))
        self.assertIsNotNone(run.write_difference(want, got, self.machine, self.recon, {}))
        want[8] = b"a"
        self.assertIsNotNone(run.write_difference(want, got, self.machine, self.recon, mapping))
        got[8] = b"b"
        self.assertIsNotNone(run.write_difference(want, got, self.machine, self.recon, mapping))
        got[8] = b"a"
        del want[7], got[7]
        self.assertIsNotNone(run.write_difference(want, got, self.machine, self.recon, mapping))

    def test_thunk_must_fit_but_an_export_can_be_the_last_byte(self):
        end = self.recon.base + self.recon.size
        self.machine.mu.mem_write(end - 14, b"\xff\x25" + bytes(4) + struct.pack("<Q", self.orig.base))
        self.assertEqual(run.canonical_code(end - 14, self.machine, self.recon, {}), self.orig.base)
        self.assertEqual(run.canonical_code(end - 13, self.machine, self.recon, {}), end - 13)
        self.assertEqual(run.canonical_code(end - 1, self.machine, self.recon, {end - 1: self.orig.base}),
                         self.orig.base)


class CalleeHooks(unittest.TestCase):
    def test_double_bits_are_not_rebased_as_callback_pointers(self):
        def caller(base):
            # mov rcx, base / movq xmm0, rcx / jmp helper / ... / ret
            code = b"\x48\xb9" + struct.pack("<Q", base) + b"\x66\x48\x0f\x6e\xc1\xeb\x0f"
            result = image(base, code.ljust(32, b"\x90") + b"\xc3")
            result.exports["helper"] = base + 32
            return result

        orig, recon = caller(0x140000000), caller(0x180000000)
        m = run.Machine(orig, recon)
        runner = run.Runner(m, recon, orig.exports)
        case = {"inputs": [[]], "ret": "void", "observe": {"helper": "q"}}
        self.assertEqual(runner.compare("example", case, "explicit"), ("pass", 1))
        case["observe"]["helper"] = "d"
        result, _ = runner.compare("example", case, "explicit")
        self.assertIn("calls_equal=False", result)
        self.assertIn("0x180000000", result)

        # Fixtures also record untyped callback pointers manually.
        case["observe"] = {}

        def hook(mu):
            m.observed.append(("helper", mu.reg_read(UC_X86_REG_RCX)))

        case["fakes"] = {"helper": hook}
        self.assertEqual(runner.compare("example", case, "explicit"), ("pass", 1))

    def test_callee_fake_and_observation_apply_to_both_copies(self):
        # The entry jumps to a helper. Without a fake the two helpers return different values.
        orig = image(0x140000000, b"\xeb\x0e" + bytes(14) + b"\xc3")
        recon = image(0x180000000, b"\xeb\x0e" + bytes(14) + b"\xb8\x01\x00\x00\x00\xc3")
        recon.exports["helper"] = recon.base + 16
        symbols = {"example": orig.base, "helper": orig.base + 16}
        runner = run.Runner(run.Machine(orig, recon), recon, symbols)
        called = []
        case = {"inputs": [[42]], "ret": "int", "observe": {"helper": "i"},
                "fakes": {"helper": lambda mu: called.append(1) or 73}}
        self.assertEqual(runner.compare("example", case, "explicit"), ("pass", 1))
        self.assertEqual(called, [1, 1])
        case["fakes"] = {}
        result, used = runner.compare("example", case, "explicit")
        self.assertTrue(result.startswith("FAIL"))
        self.assertEqual(used, 1)
