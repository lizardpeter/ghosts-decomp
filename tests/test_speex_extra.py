"""Self-contained checks on the Speex sample comparator and its synthetic inputs."""
import ctypes as ct
import random
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "external"))
import speex_extra as extra  # noqa: E402
from differential.harness import HEAP, Machine  # noqa: E402


class SpeexSamples(unittest.TestCase):
    def test_only_top_level_calls_count_as_coverage(self):
        addresses = [va for va, name in extra.entries(0)]
        self.assertEqual(len(set(addresses)), len(addresses))
        self.assertTrue(set(addresses).isdisjoint(extra.dependencies(0)))
        self.assertFalse(extra.entries(1))
        self.assertFalse(extra.dependencies(1))

    def test_polyphase_inputs_include_the_full_delay_and_scratch_ranges(self):
        rng = random.Random(173)
        for i in range(128):
            for name in ("fir_mem_up", "qmf_decomp"):
                args = extra.filter_args(name, i, rng)
                n, taps, delay, scratch = args[-4:]
                self.assertEqual((n % 4, taps % 4), (0, 0))
                self.assertGreaterEqual(n, taps)
                self.assertGreaterEqual(len(delay), 4 * taps + 16)
                self.assertGreaterEqual(len(scratch), 4 * (n + 2 * taps - 1) + 16)
                self.assertEqual(len(args[0]), (2 if name == "fir_mem_up" else 4) * n)

    def test_attached_packet_is_mutable_and_uses_guest_page_alignment(self):
        def change(header):
            pointer = struct.unpack_from("<Q", header, 8)[0]
            ct.c_char.from_address(pointer).value = b"x"
            return 3

        # The guard bytes after the header move the payload to the next page.
        args = [bytes(4096)]
        guest, value, buffers = extra.reference(change, args, [(0, 8, b"test")])
        self.assertEqual(struct.unpack_from("<Q", guest[0], 8)[0], HEAP + 8192)
        self.assertEqual(value, 3)
        self.assertEqual(guest[1], b"test")
        self.assertEqual(buffers, [guest[0], b"xest"])

    def test_the_reference_cannot_replace_attached_storage(self):
        def replace(header):
            struct.pack_into("<Q", header, 0, 0)

        with self.assertRaisesRegex(AssertionError, "replaced"):
            extra.reference(replace, [bytes(16)], [(0, 0, b"abc")])

    def test_split_search_rebases_only_valid_scratch_pointers(self):
        def link(buf):
            struct.pack_into("<QQ", buf, 0, ct.addressof(buf) + 16, ct.addressof(buf) + 24)

        guest, _, buffers = extra.reference(link, [bytes(32)], [], [(0, 2)])
        self.assertEqual(guest[0], bytes(32))
        self.assertEqual(struct.unpack_from("<QQ", buffers[0]), (HEAP + 16, HEAP + 24))
        with self.assertRaisesRegex(AssertionError, "outside scratch"):
            extra.reference(link, [bytes(24)], [], [(0, 2)])

    def test_signed_zero_and_guard_writes_fail_the_comparison(self):
        machine = Machine()
        machine.mu.mem_map(0x700000, 4096)
        machine.poke(0x700000, b"\x0f\x57\xc0\xc3")  # xorps xmm0, xmm0 / ret
        machine.poke(0x700010, b"\xc6\x41\x04\x01\xc3")  # mov byte [rcx+4], 1 / ret
        extra.check(machine, "700000", "zero", lambda: 0.0, [], "float", 0)
        with self.assertRaisesRegex(AssertionError, "zero case 1"):
            extra.check(machine, "700000", "zero", lambda: -0.0, [], "float", 1)
        with self.assertRaisesRegex(AssertionError, r"\(0, 4\)"):
            extra.check(machine, "700010", "guard", lambda x: None, [bytes(20)], "void", 2)
