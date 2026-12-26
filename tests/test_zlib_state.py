"""Sanity-check in-memory ZIP fixtures independently of either MiniZip implementation."""
import binascii
import io
import random
import struct
import sys
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "external"))
import zlib_state_archive as archive  # noqa: E402
from differential.harness import HEAP  # noqa: E402
from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8  # noqa: E402


class ZipState(unittest.TestCase):
    def test_complete_stored_archives(self):
        rng = random.Random(716)
        for i in range(16):
            payload = rng.randbytes((0, 1, 255, 16384, 16385)[i % 5])
            checksum = binascii.crc32(payload)
            data, prefix, directory = archive.archive(rng, i, payload, checksum)
            self.assertEqual(data[prefix:prefix + 4], b"PK\x03\x04")
            self.assertEqual(data[prefix + directory:prefix + directory + 4], b"PK\x01\x02")
            with zipfile.ZipFile(io.BytesIO(data)) as fixture:
                member, = fixture.infolist()
                self.assertEqual(member.CRC, checksum)
                self.assertEqual(member.header_offset, prefix)
                self.assertEqual(member.compress_type, zipfile.ZIP_STORED)
                self.assertEqual(member.flag_bits & 8, 8 if i // 2 % 2 else 0)
                self.assertEqual(fixture.read(member), payload)
            if i // 2 % 2:
                trailer = struct.unpack_from("<4I", data, prefix + directory - 16)
                self.assertEqual(trailer, (0x08074B50, checksum, len(payload), len(payload)))

    def test_deflated_members_keep_distinct_compressed_lengths(self):
        rng = random.Random(215)
        for i in range(4):
            payload = rng.randbytes(300 + i)
            # One valid raw Deflate block of type 0 has a five-byte header.
            encoded = struct.pack("<BHH", 1, len(payload), 65535 - len(payload)) + payload
            data, _, _ = archive.archive(rng, i, payload, binascii.crc32(payload), encoded)
            with zipfile.ZipFile(io.BytesIO(data)) as fixture:
                member, = fixture.infolist()
                self.assertEqual(member.compress_type, zipfile.ZIP_DEFLATED)
                self.assertEqual(member.file_size, len(payload))
                self.assertEqual(member.compress_size, len(encoded))
                self.assertEqual(fixture.read(member), payload)

    def test_position_and_handle_are_checked_at_each_callback(self):
        file = archive.MemoryFile(b"0123456789", 8, 0)
        regs = {UC_X86_REG_RCX: HEAP + archive.HANDLE, UC_X86_REG_RDX: 2, UC_X86_REG_R8: 2}
        memory = bytearray(8)
        self.reg_read = regs.__getitem__

        def write(address, data):
            memory[address:address + len(data)] = data

        self.mem_write = write
        file.seek(self)
        self.assertEqual(file.cursor, 2)
        regs[UC_X86_REG_R8] = 0
        file.seek(self)
        self.assertEqual(file.cursor, 4)
        regs[UC_X86_REG_RCX] = 1
        with self.assertRaisesRegex(AssertionError, "read"):
            file.read(self)
        regs[UC_X86_REG_R8] = HEAP + archive.HANDLE
        self.assertEqual(file.read(self), 2)
        self.assertEqual(memory[1:3], b"45")
        self.assertEqual(file.cursor, 6)
        self.assertEqual(file.events, [(1, 8, 2, 2), (1, 2, 2, 0)])


if __name__ == "__main__":
    unittest.main()
