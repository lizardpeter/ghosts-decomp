"""Exercise the CRT formatting stubs through the emulated Win64 argument list."""
import struct
from types import SimpleNamespace
import unittest

from differential.harness import MASK64, Machine, SCRATCH


BASE = 0x700000
END = BASE + 0x1000


class Formatting(unittest.TestCase):
    def setUp(self):
        imports = ["__stdio_common_vsprintf", "__stdio_common_vsnprintf_s"]
        slots = {BASE + i * 8: "api-ms-win-crt-test!" + name for i, name in enumerate(imports)}
        image = SimpleNamespace(base=BASE, size=0x1000, data=b"", iat=slots, tls=None)
        self.machine = Machine(image)
        self.normal, self.secure = [int.from_bytes(self.machine.mu.mem_read(slot, 8), "little") for slot in slots]

    def render(self, fmt, *values, size=64, options=0, most=None):
        def setup(w):
            for i, value in enumerate(values):
                if isinstance(value, bytes):
                    w.write(SCRATCH + 512 + 128 * i, value + b"\0")
                    value = SCRATCH + 512 + 128 * i
                if isinstance(value, float):
                    w.write(SCRATCH + 8 * i, struct.pack("<d", value))
                else:
                    w.u64(SCRATCH + 8 * i, value & MASK64)

        args = [options, b"!" * 64, size]
        if most is not None:
            args.append(most)
        args.extend([fmt + b"\0", 0, SCRATCH])
        status, buffers, _, _ = self.machine.call(self.normal if most is None else self.secure, args, setup=setup)
        return status, buffers[0] if buffers else None

    def test_width_precision_and_value_consume_separate_slots(self):
        status, data = self.render(b"%*.*s %d", 6, 3, b"sample", -7)
        self.assertEqual(status, 9)
        self.assertEqual(data[:10], b"   sam -7\0")
        status, data = self.render(b"%*.*f %%", -6, 1, 1.5)
        self.assertEqual(status, 8)
        self.assertEqual(data[:9], b"1.5    %\0")

    def test_precision_bounds_the_read_at_a_page_boundary(self):
        self.machine.poke(END - 3, b"end")
        for fmt, values in ((b"%.3s", (END - 3,)), (b"%.*s", (3, END - 3))):
            status, data = self.render(fmt, *values)
            self.assertEqual(status, 3)
            self.assertEqual(data[:4], b"end\0")
        self.assertEqual(self.render(b"%.0s", END)[0], 0)

    def test_negative_precision_is_omitted(self):
        status, data = self.render(b"%.*s", -1, b"complete")
        self.assertEqual(status, 8)
        self.assertEqual(data[:9], b"complete\0")

    def test_existing_numeric_and_pointer_formats(self):
        fmt = b"%08x %u %I64d %p %%"
        status, data = self.render(fmt, 42, -1, -4294967297, 0xabcdef)
        expected = b"0000002a 4294967295 -4294967297 0000000000ABCDEF %"
        self.assertEqual(status, len(expected))
        self.assertEqual(data[:status + 1], expected + b"\0")

    def test_short_and_char_integers_narrow_after_vararg_promotion(self):
        status, data = self.render(b"%hhd %hhu %hd %hu", 0xff, -1, 0xffff, -1)
        self.assertEqual(data[:status + 1], b"-1 255 -1 65535\0")

    def test_unsupported_or_excessive_formats_fault_without_host_errors(self):
        for fmt, values in ((b"%Q", (1,)), (b"%*d", (1 << 30, 7)), (b"%.9999999999s", (b"one",))):
            with self.subTest(fmt=fmt):
                status, data = self.render(fmt, *values)
                self.assertTrue(isinstance(status, str) and status.startswith("fault:"), status)
                self.assertIsNone(data)

    def test_integer_precision_takes_precedence_over_field_zero_padding(self):
        status, data = self.render(b"%05.4d %08.4d %#08x", 2, -1, 42)
        self.assertEqual(data[:status + 1], b" 0002    -0001 0x00002a\0")

    def test_zero_with_zero_precision_and_alternate_forms(self):
        status, data = self.render(b"[%.0d][%+.0i][%#.0o][%#X][%#o]", 0, 0, 0, 0, 8)
        self.assertEqual(data[:status + 1], b"[][+][0][0][010]\0")

    def test_secure_zero_size_cannot_modify_the_destination(self):
        status, data = self.render(b"longer", size=0, most=-1)
        self.assertEqual(status, -1)
        self.assertEqual(data, b"!" * 64)
        self.assertEqual(self.machine.call(self.secure, [0, 0, 0, 0, b"ok\0", 0, 0])[0], 0)
        self.assertEqual(self.machine.call(self.secure, [0, 0, 8, 8, b"ok\0", 0, 0])[0], -1)

    def test_secure_count_limit_truncation_and_insufficient_space(self):
        for size, most, status, expected in ((4, -1, -1, b"abc\0!"),
                                             (4, 2, -1, b"ab\0!!"),
                                             (4, 3, -1, b"abc\0!"),
                                             (4, 4, -1, b"\0!!!!"),
                                             (4, 8, -1, b"\0!!!!"),
                                             (5, 4, 4, b"abcd\0"),
                                             (5, -1, 4, b"abcd\0")):
            with self.subTest(size=size, most=most):
                result, data = self.render(b"abcd", size=size, most=most)
                self.assertEqual(result, status)
                self.assertEqual(data[:5], expected)

    def test_normal_count_options_preserve_legacy_and_standard_truncation(self):
        for options, size, status, expected in ((1, 4, 4, b"abcd!"),
                                                (1, 3, -1, b"abc!!"),
                                                (2, 3, 4, b"ab\0!!"),
                                                (0, 3, -1, b"ab\0!!"),
                                                (0, 5, 4, b"abcd\0")):
            with self.subTest(options=options, size=size):
                result, data = self.render(b"abcd", options=options, size=size)
                self.assertEqual(result, status)
                self.assertEqual(data[:5], expected)
