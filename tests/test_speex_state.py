"""Self-contained guards for the stateful Speex comparison fixtures."""
import math
import random
import struct
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock

from unicorn.x86_const import UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8

sys.path.insert(0, str(Path(__file__).resolve().parent / "external"))
import speex_state as state  # noqa: E402
import speex_state_decoder as decoder  # noqa: E402
from differential.harness import HEAP, Machine, _ret_double, _xmm_double  # noqa: E402


class SpeexState(unittest.TestCase):
    def test_passing_coverage_excludes_dependencies_and_decoder_diagnostics(self):
        addresses = [va for va, _ in state.entries(0)]
        self.assertEqual(len(addresses), len(set(addresses)))
        self.assertTrue(set(addresses).isdisjoint(state.dependencies(0)))
        self.assertTrue(set(addresses).isdisjoint((decoder.INIT, decoder.DESTROY)))
        self.assertFalse(state.entries(1))
        self.assertFalse(state.dependencies(1))

    def test_interior_signal_pointers_preserve_nested_struct_addresses(self):
        machine = Mock()
        payload = b"data"
        first, second = bytes(4096), bytes(24)
        header = struct.pack("<Q", HEAP + 4 * 4096)
        buffers = [first, second, header, payload]
        machine.call.return_value = (None, buffers, {}, [])
        state.check(machine, "700000", "history", 0, lambda *args: None,
                    [first, 1, second, bytes(8)], "void", {}, {0: 3, 2: 1}, [(3, 0, payload)])
        args = machine.call.call_args.args[1]
        self.assertEqual(args, [HEAP + 12, 1, HEAP + 8192 + 4, HEAP + 12288, *buffers])

    def test_draw_count_is_checked_even_when_zero_scale_hides_missing_draws(self):
        machine = Mock()
        machine.call.return_value = (0.0, [], {}, [])
        ref = SimpleNamespace(speex_rand=lambda std: 0.0, sample_random_input=lambda *args: None,
                              sample_random_count=lambda: 1)
        with self.assertRaisesRegex(AssertionError, "expected 1 rand"):
            state.noise(machine, ref, "700000", "speex_rand", 1, random.Random(2))

    def test_silence_uses_negative_infinity(self):
        mu = Machine().mu
        _ret_double(mu, 0.0)
        state.logarithm(mu)
        self.assertEqual(_xmm_double(mu), -math.inf)

    def test_pitch_books_include_two_banks_and_frame_history(self):
        rng = random.Random(10)
        for i in range(128):
            args, links, offsets = state.pitch.search(i, rng, gains_only=False)
            bank = args[17]
            _, gain_bits, pitch_bits = struct.unpack("<Qii", args[6])
            self.assertEqual(len(links[0][2]), 6 << gain_bits)
            self.assertIn(bank, (0, 1))
            self.assertEqual(args[8] - args[7] + 1, 0 if i % 17 == 16 else 1 << pitch_bits)
            self.assertEqual(offsets, {1: args[8] + 1, 14: args[8] + 1})
            self.assertEqual(len(args[1]), 4 * (offsets[1] + args[11]))
            self.assertEqual(len(args[14]), 4 * offsets[14])

    def test_allocator_handles_failure_alignment_and_capacity(self):
        init = state.init
        mu = Machine().mu
        trace = []
        mu.reg_write(UC_X86_REG_RCX, 17)
        init.callbacks(8000, True, trace)[init.ALLOC](mu)
        self.assertEqual(mu.reg_read(UC_X86_REG_RAX), 0)
        self.assertEqual(trace, [17])

        alloc = init.callbacks(8000, False, [])[init.ALLOC]
        alloc(mu)
        self.assertEqual(mu.reg_read(UC_X86_REG_RAX), HEAP + init.HEADER)
        alloc(mu)
        self.assertEqual(mu.reg_read(UC_X86_REG_RAX), HEAP + init.HEADER + 32)
        mu.reg_write(UC_X86_REG_RCX, init.SPACE)
        with self.assertRaisesRegex(AssertionError, "invalid fixture allocation"):
            alloc(mu)

    def test_lower_band_control_checks_owner_and_writes_requested_rate(self):
        init = state.init
        mu = Machine().mu
        trace = []
        control = init.callbacks(16000, False, trace)[init.CTL_DEC]
        mu.reg_write(UC_X86_REG_RDX, 25)
        mu.reg_write(UC_X86_REG_R8, HEAP + 32)
        with self.assertRaisesRegex(AssertionError, "lower-band state"):
            control(mu)
        mu.reg_write(UC_X86_REG_RCX, HEAP + 768)
        control(mu)
        self.assertEqual(struct.unpack("<i", mu.mem_read(HEAP + 32, 4))[0], 16000)
        self.assertEqual(trace, [-5])

    def test_release_order_and_count_are_observable(self):
        self.assertEqual(decoder.differences([8, 16, 0], [16, 8, 0]), [(0, 8, 16), (1, 16, 8)])
        with self.assertRaisesRegex(AssertionError, "release count"):
            decoder.differences([8, 0], [8])
