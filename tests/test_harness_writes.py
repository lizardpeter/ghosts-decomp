"""The write journal must restore every touched image byte, including on faults."""
from types import SimpleNamespace
import unittest

from differential.harness import Machine


CODE = 0x700000
DATA = CODE + 0x1000
END = DATA + 0x1000


def page(base):
    return SimpleNamespace(base=base, size=0x1000, data=b"", tls=None, iat={})


def machine(*pages):
    m = Machine(*pages)
    m.mu.mem_map(CODE, 0x1000)
    m.poke(CODE, b"\x48\x89\x11\xc3")  # mov [rcx], rdx / ret
    return m


class Journal(unittest.TestCase):
    def test_partial_store_on_fault_cannot_pollute_the_next_call(self):
        m = machine(page(DATA))
        m.poke(END - 4, b"orig")
        result = m.call(CODE, [END - 4, 0x0102030405060708])
        self.assertTrue(result[0].startswith("fault:"), result)
        self.assertEqual(m.mu.mem_read(END - 4, 4), b"orig")

    def test_store_starting_before_image_is_counted_only_inside_image(self):
        m = machine(page(DATA))
        result = m.call(CODE, [DATA - 4, 0x0102030405060708])
        self.assertEqual(result[0], 0)
        self.assertEqual(sorted(result[2]), list(range(DATA, DATA + 8)))
        self.assertEqual(result[2][DATA], b"\x04")
        self.assertEqual(m.mu.mem_read(DATA, 8), bytes(8))

    def test_unaligned_store_across_two_mapped_images(self):
        m = machine(page(DATA), page(END))
        result = m.call(CODE, [END - 4, 0x0102030405060708])
        self.assertEqual(result[0], 0)
        self.assertEqual(sorted(result[2]), list(range(END - 8, END + 8)))
        self.assertEqual(m.mu.mem_read(END - 8, 16), bytes(16))
