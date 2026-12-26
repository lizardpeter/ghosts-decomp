"""The write journal must restore every touched image byte, including on faults."""
from types import SimpleNamespace
import unittest

from differential.harness import HEAP_SIZE, Machine, SENTINEL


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

    def test_overlaps_and_no_op_writes_report_only_net_changed_qwords(self):
        m = machine(page(DATA))
        initial = b"0123456789abcdefABCDEFGH"
        m.poke(DATA, initial)

        def stores(mu):
            m._emulated_write(DATA + 4, b"!" * 14)
            m._emulated_write(DATA + 4, initial[4:12])
            m._emulated_write(DATA + 16, initial[16:])
            m._emulated_write(DATA + 20, b"")

        result = m.call(CODE, [], fakes={CODE: stores})
        writes = result[2]
        self.assertEqual(sorted(writes), list(range(DATA + 8, DATA + 16)))
        self.assertEqual(b"".join(writes[a] for a in sorted(writes)), b"89ab!!!!")
        self.assertEqual(m.mu.mem_read(DATA, len(initial)), initial)

    def test_instruction_and_import_writes_share_the_first_snapshot(self):
        m = machine(page(DATA))

        def restore(mu):
            m._emulated_write(DATA + 1, b"\0" * 8)

        m.poke(CODE + 32, b"\x48\x89\x11\x90\xc3")  # store / nop / ret
        result = m.call(CODE + 32, [DATA + 1, -1], fakes={CODE + 35: restore})
        self.assertEqual(result[0], 0)
        self.assertEqual(result[2], {})
        self.assertEqual(m.mu.mem_read(DATA, 16), bytes(16))

    def test_raw_callback_writes_are_compared_and_rolled_back(self):
        m = machine(page(DATA))
        m.poke(DATA, b"original")

        def direct_write(mu):
            mu.mem_write(DATA, b"callback")

        result = m.call(CODE, [], fakes={CODE: direct_write})
        self.assertEqual(b"".join(result[2][a] for a in sorted(result[2])), b"callback")
        self.assertEqual(m.mu.mem_read(DATA, 8), b"original")
        m.poke(DATA, b"new base")
        self.assertEqual(m.call(CODE, [], fakes={CODE: lambda mu: 0})[2], {})
        self.assertEqual(m.mu.mem_read(DATA, 8), b"new base")

    def test_store_past_the_stack_cannot_persist_in_the_return_page(self):
        m = machine()
        for address in (SENTINEL - 4, SENTINEL, SENTINEL + 0xff8):
            for direct in (False, True):
                with self.subTest(address=address, direct=direct):
                    hooks = {CODE: lambda mu: mu.mem_write(address, b"!" * 8)} if direct else {}
                    result = m.call(CODE, [address, -1], fakes=hooks)
                    self.assertEqual(m.mu.mem_read(SENTINEL, 4096), bytes(4096))
                    self.assertTrue(isinstance(result[0], str) and result[0].startswith("fault:"), result)
        self.assertEqual(m.call(CODE, [], fakes={CODE: lambda mu: 7})[0], 7)

    def test_import_cannot_overwrite_its_own_read_only_stub(self):
        image = page(DATA)
        image.iat = {DATA: "sample!memset"}
        m = machine(image)
        stub = int.from_bytes(m.mu.mem_read(DATA, 8), "little")
        initial = m.mu.mem_read(stub, 3)
        fault = m.call(stub, [stub, 0, 3])[0]
        self.assertTrue(isinstance(fault, str) and fault.startswith("fault:"), fault)
        self.assertEqual(m.mu.mem_read(stub, 3), initial)
        self.assertEqual(m.call(stub, [b"---", 65, 3])[1], [b"AAA"])

    def test_argument_buffers_cannot_spill_out_of_the_heap(self):
        m = machine(page(DATA))
        with self.assertRaisesRegex(ValueError, "heap"):
            m.call(CODE, [bytes(HEAP_SIZE + 1), 1])
        # Each argument also has alignment and guard space before the next.
        with self.assertRaisesRegex(ValueError, "heap"):
            m.call(CODE, [bytes(HEAP_SIZE - 16), b"!"])

    def test_invalid_transfer_lengths_fault_without_a_host_allocation(self):
        image = page(DATA)
        image.iat = {DATA: "sample!memset", DATA + 8: "sample!memmove", DATA + 16: "sample!strncpy"}
        m = machine(image)
        for slot in image.iat:
            with self.subTest(name=image.iat[slot]):
                stub = int.from_bytes(m.mu.mem_read(slot, 8), "little")
                status = m.call(stub, [DATA + 128, DATA + 256, -1])[0]
                self.assertTrue(isinstance(status, str) and status.startswith("fault:"), status)
                self.assertEqual(m.mu.mem_read(DATA + 128, 8), bytes(8))

    def test_large_transfer_can_span_adjacent_mappings(self):
        image = page(DATA)
        image.iat = {DATA: "sample!memset"}
        m = machine(image)
        stub = int.from_bytes(m.mu.mem_read(DATA, 8), "little")
        destination = 0x900000
        m.mu.mem_map(destination, HEAP_SIZE)
        m.mu.mem_map(destination + HEAP_SIZE, 0x1000)
        result = m.call(stub, [destination, 65, HEAP_SIZE + 1])
        self.assertEqual(result[0], destination)
        self.assertEqual(m.mu.mem_read(destination + HEAP_SIZE - 1, 3), b"AA\0")
