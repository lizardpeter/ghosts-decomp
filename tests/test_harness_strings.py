"""C-string results and CRT imports on synthetic, page-aligned memory."""
import struct
from types import SimpleNamespace
import unittest

from differential.harness import Machine, SCRATCH


BASE = 0x700000
END = BASE + 0x1000


class Strings(unittest.TestCase):
    def setUp(self):
        imports = ["strncmp", "strncpy", "strncpy_s", "__stdio_common_vsscanf", "atoi"]
        slots = {BASE + 128 + i * 8: "api-ms-win-crt-test!" + name for i, name in enumerate(imports)}
        image = SimpleNamespace(base=BASE, size=0x1000, data=b"\x48\x89\xc8\xc3",  # mov rax, rcx / ret
                                iat=slots, tls=None)
        self.machine = Machine(image)
        self.stubs = {name: int.from_bytes(self.machine.mu.mem_read(slot, 8), "little")
                      for name, slot in zip(imports, slots)}

    def test_nul_at_end_of_mapping(self):
        self.machine.poke(END - 4, b"end\0")
        self.assertEqual(self.machine.read_cstr(END - 4), b"end")
        self.assertEqual(self.machine.read_cstr(END - 4, limit=2), b"en")
        self.assertEqual(self.machine.call(BASE, [END - 4], ret="cstr")[0], b"end")

    def test_return_and_observation_compare_bytes_past_512(self):
        for suffix in (b"a", b"b"):
            text = b"x" * 512 + suffix
            result = self.machine.call(BASE, [text + b"\0"], ret="cstr", observe={BASE: "s"})
            self.assertEqual(result[0], text)
            self.assertEqual(result[3], [(BASE, text)])

    def test_invalid_return_does_not_match_an_unreadable_placeholder(self):
        self.assertIsNone(self.machine.call(BASE, [0], ret="cstr")[0])
        result = self.machine.call(BASE, [END], ret="cstr")
        self.assertTrue(result[0].startswith("fault:"), result[0])

    def test_atoi_reads_past_long_prefixes_and_saturates_without_host_digit_limits(self):
        for text, expected in ((b" " * 512 + b"+42suffix", 42),
                               (b"\t-" + b"0" * 5000 + b"123", -123),
                               (b"+2147483648", 2147483647), (b"-2147483648", -2147483648),
                               (b"-" + b"9" * 5000, -2147483648), (b"9" * 5000, 2147483647),
                               (b"  +", 0), (b"0x42", 0), (b"0000", 0)):
            with self.subTest(prefix=text[:10], expected=expected):
                self.assertEqual(self.machine.call(self.stubs["atoi"], [text + b"\0"])[0], expected)

    def test_strncmp_stops_at_count_even_without_a_terminator(self):
        self.machine.poke(END - 3, b"abc")
        for other, count, expected in ((b"abcde", 3, 0), (b"abcde", 2, 0), (b"abb", 3, 1), (b"abd", 3, -1)):
            self.assertEqual(self.machine.call(self.stubs["strncmp"], [END - 3, other, count])[0], expected)
        self.assertEqual(self.machine.call(self.stubs["strncmp"], [END, END, 0])[0], 0)

    def test_strncpy_does_not_require_a_terminator_within_count(self):
        self.machine.poke(END - 3, b"abc")
        result = self.machine.call(self.stubs["strncpy"], [b"----", END - 3, 3])
        self.assertEqual(result[1], [b"abc-"])
        result = self.machine.call(self.stubs["strncpy"], [b"----", b"a\0", 3])
        self.assertEqual(result[1][0], b"a\0\0-")

    def test_unterminated_large_prefix_is_not_a_matching_result(self):
        text = b"x" * (1 << 16)
        self.assertIn("fault: no string terminator", self.machine.call(BASE, [text], ret="cstr")[0])
        observed = self.machine.call(BASE, [text], observe={BASE: "s"})
        self.assertIn("fault: no string terminator", observed[0])
        self.assertEqual(self.machine.call(self.stubs["strncmp"], [text, text, len(text)])[0], 0)

    def test_strncpy_s_distinguishes_count_truncation_and_insufficient_space(self):
        stub = self.stubs["strncpy_s"]
        for src, n, status, expected in ((b"abc\0", -1, 0, b"abc\0"),
                                         (b"abcd\0", -1, 80, b"abc\0"),
                                         (b"abcd\0", 3, 0, b"abc\0"),
                                         (b"abcd\0", 4, 34, b"\0---"),
                                         (b"a\0", 20, 0, b"a\0--"),
                                         (0, 0, 0, b"\0---"),
                                         (0, 3, 22, b"\0---")):
            with self.subTest(src=src, n=n):
                result = self.machine.call(stub, [b"----", 4, src, n])
                self.assertEqual(result[0], status)
                self.assertEqual(result[1][0], expected)

    def test_strncpy_s_respects_both_pointer_bounds(self):
        self.machine.poke(END - 3, b"abc")
        stub = self.stubs["strncpy_s"]
        result = self.machine.call(stub, [b"----", 4, END - 3, 3])
        self.assertEqual(result[:2], (0, [b"abc\0"]))
        result = self.machine.call(stub, [b"----", 0, b"a\0", 1])
        self.assertEqual(result[:2], (22, [b"----", b"a\0"]))
        self.assertEqual(self.machine.call(stub, [0, 0, 0, 0])[0], 0)

    def scan(self, text, fmt, count=-1):
        def setup(w):
            w.write(SCRATCH, struct.pack("<QQ", BASE + 256, BASE + 260))

        args = [0, text, count, fmt + b"\0", 0, SCRATCH]
        status, _, writes, _ = self.machine.call(self.stubs["__stdio_common_vsscanf"], args, setup=setup)
        values = b"".join(writes.get(BASE + 256 + i, b"\0") for i in range(8))
        return status, values

    def test_scan_preserves_signed_results_and_detects_integer_base(self):
        for text, fmt, expected in ((b"-2147483648 -5", b"%d %i", (-2147483648, -5)),
                                    (b"-0x1f:017", b"%i:%i", (-31, 15)),
                                    (b"010 010", b"%d %i", (10, 8))):
            with self.subTest(text=text):
                status, values = self.scan(text + b"\0", fmt)
                self.assertEqual(status, 2)
                self.assertEqual(struct.unpack("<ii", values), expected)

    def test_scan_respects_count_and_reports_end_of_input(self):
        self.machine.poke(END - 4, b"1234")
        status, values = self.scan(END - 4, b"%d", count=3)
        self.assertEqual(status, 1)
        self.assertEqual(struct.unpack("<ii", values), (123, 0))
        self.assertEqual(self.scan(b"  \0", b"%i")[0], -1)
        self.assertEqual(self.scan(b"not a number\0", b"%i")[0], 0)
        self.assertEqual(self.scan(b"1  \0", b"%i %d")[0], 1)

    def test_scan_literal_percent_and_unmodelled_specifier(self):
        status, values = self.scan(b"25% 1.5e2\0", b"%i%% %g")
        self.assertEqual(status, 2)
        self.assertEqual(struct.unpack("<if", values), (25, 150.0))
        self.assertIn("fault: unsupported scanf", self.scan(b"123\0", b"%s")[0])

    def test_scan_rounds_large_floats_without_clipping_finite_values(self):
        status, values = self.scan(b"-3.401e38 1e40\0", b"%f %g")
        self.assertEqual(status, 2)
        self.assertEqual(values, struct.pack("<ff", -3.401e38, float("inf")))
