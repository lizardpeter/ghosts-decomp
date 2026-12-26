"""Use an independent vendored raw inflater at MiniZip's nested inflate call.

The Store inflate switch lacks an unambiguous dispatch table in its listing.
The caller's I/O, buffer movement and result are under test here. The nested
inflate implementation is supplied by the same pinned source on both sides.
"""
import ctypes as ct
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX

INFLATE = (0x14056D320, 0x1404A5FA0)
HOST_STREAM = 88
STORE_PREFIX = 80


def configure(ref):
    p, u, i = ct.c_void_p, ct.c_uint, ct.c_int
    ref.encode_member.argtypes = [p, u, i, p, u]
    ref.encode_member.restype = i
    ref.inflateInit2_.argtypes = [p, i, ct.c_char_p, i]
    ref.inflateInit2_.restype = i
    ref.inflate.argtypes = [p, i]
    ref.inflate.restype = i
    ref.inflateEnd.argtypes = [p]
    ref.inflateEnd.restype = i


def encode(ref, payload, level):
    out = ct.create_string_buffer(2 * len(payload) + 256)
    n = ref.encode_member(payload, len(payload), level, out, len(out))
    if n <= 0:
        raise AssertionError(f"reference compression failed ({n})")
    return out[:n]


class Inflater:
    """Retain decoder progress across the 16 KiB refills of one deflated archive member."""
    def __init__(self, ref, file, stream, buffer, output, end):
        self.ref, self.events = ref, file.events
        self.address, self.buffer, self.output, self.end = stream, buffer, output, end
        self.native = ct.create_string_buffer(HOST_STREAM)
        if ref.inflateInit2_(self.native, -15, b"1.1.4", HOST_STREAM) != 0:
            raise AssertionError("raw inflater initialization failed")

    def close(self):
        if self.ref.inflateEnd(self.native) != 0:
            raise AssertionError("raw inflater teardown failed")

    def __call__(self, mu):
        address = mu.reg_read(UC_X86_REG_RCX)
        flush = mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF
        if address != self.address or flush != 2:
            raise AssertionError("unexpected inflate arguments")
        stream = bytearray(mu.mem_read(address, STORE_PREFIX))
        src, n, consumed, dst, m, produced = struct.unpack_from("<QIIQII", stream)
        if not (self.buffer <= src <= src + n <= self.output and self.output <= dst <= dst + m <= self.end):
            raise AssertionError("unexpected MiniZip buffer")
        if (consumed, produced) != struct.unpack_from("<I12xI", self.native, 12):
            raise AssertionError("unexpected stream totals")
        self.events.append((5, flush, n, m))
        source = ct.create_string_buffer(bytes(mu.mem_read(src, n)))
        dest = ct.create_string_buffer(m)
        struct.pack_into("<QIIQII", self.native, 0, ct.addressof(source), n, consumed,
                         ct.addressof(dest), m, produced)
        result = self.ref.inflate(self.native, flush)
        if result not in (0, 1):
            raise AssertionError(f"reference inflate returned {result}")
        p, left, total_in, q, remaining, total_out = struct.unpack_from("<QIIQII", self.native)
        used, written = p - ct.addressof(source), q - ct.addressof(dest)
        if not (0 <= used <= n and 0 <= written <= m):
            raise AssertionError("unexpected stream cursors")
        struct.pack_into("<QIIQII", stream, 0, src + used, left, total_in, dst + written, remaining, total_out)
        stream[72:80] = self.native[72:80]
        mu.mem_write(address, bytes(stream))
        if written:
            mu.mem_write(dst, dest[:written])
        return result
