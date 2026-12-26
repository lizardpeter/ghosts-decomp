"""Exercise the baseline JPEG decoder with synthetic grayscale and YCbCr images."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_READ
from listings import ROOT, callback_pages
from differential.harness import HEAP
import jpeg
import jpeg_blocks

DECODE = "140697150"
ALLOC = 0x180004000


def entries(index):
    return [] if index else [(DECODE, "decode_jpeg_image")]


def dependencies(index):
    return {va: "stb_image" for va in (*jpeg.FUNCTIONS, jpeg_blocks.BLOCK, jpeg_blocks.SCAN, "140697CC0")}


def compile_reference(out):
    path = out / "jpeg_images.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-fno-strict-aliasing",
                    "-I", ROOT / "external/stb_image-1.33", Path(__file__).with_name("jpeg_images_reference.c"),
                    "-Wl,--wrap=malloc,-z,defs", "-o", path, "-lm"], check=True)
    ref = ct.CDLL(str(path))
    ref.jpeg_tables.argtypes = [ct.c_void_p, ct.c_void_p]
    ref.jpeg_tables.restype = None
    ref.decode_reference.argtypes = [ct.c_void_p, ct.c_uint64, ct.c_int, ct.POINTER(ct.c_uint64)]
    ref.decode_reference.restype = ct.c_int
    return ref


def segment(tag, payload):
    return struct.pack(">BBH", 255, tag, len(payload) + 2) + payload


def image(i, rng):
    channels, h, v = [(1, 1, 1), (3, 1, 1), (3, 2, 1), (3, 2, 2)][i % 4]
    w, height = rng.randint(1, 32), rng.randint(1, 32)
    frame = struct.pack(">BHHB", 8, height, w, channels)
    frame += b"".join(bytes((c + 1, h * 16 + v if not c else 17, 0)) for c in range(channels))
    sof = segment(0xc0, frame)
    dqt = segment(0xdb, b"\0" + bytes(rng.randint(1, 16) for _ in range(64)))
    dht = b""
    for selector, n in ((0, 12), (16, 11)):
        dht += bytes([selector, 0, 0, 0, n]) + bytes(12) + bytes(range(n))
    sos = segment(0xda, bytes([channels]) + b"".join(bytes((c + 1, 0)) for c in range(channels)) + b"\0?\0")
    mcus = ((w + 8*h - 1) // (8*h)) * ((height + 8*v - 1) // (8*v))
    interval = (0, 1, 2, 3)[(i // 4) % 4]
    dri = segment(0xdd, struct.pack(">H", interval)) if interval else b""
    payload = bytearray()
    bits = ""
    for mcu in range(1, mcus + 1):
        for _ in range(h * v + channels - 1):
            dc = rng.randint(-32, 32)
            ac = rng.choice((0, rng.randint(-24, 24)))
            for value in (dc, ac):
                code, size = jpeg_blocks.symbol(value)
                bits += f"{code:0{size}b}"
            if ac:
                bits += "0000"
        if mcu == mcus or (interval and mcu % interval == 0):
            bits += "1" * (-len(bits) % 8)
            payload += int(bits, 2).to_bytes(len(bits) // 8, "big").replace(b"\xff", b"\xff\0")
            bits = ""
            if mcu != mcus:
                payload += bytes((255, 0xd0 + (mcu // interval - 1) % 8))
    return b"\xff\xd8" + dqt + sof + segment(0xc4, dht) + dri + sos + payload + b"\xff\xd9"


def compare(machine, ref, count, rng, index):
    jpeg_blocks.prepare(machine, ref)
    callback_pages(machine, [ALLOC, jpeg.SET])
    machine.mu.mem_map(0x14BAD7000, 4096, UC_PROT_READ)
    machine.poke(0x14BAD70B8, struct.pack("<Q", ALLOC))
    for i in range(count):
        raw = image(i, rng)
        assert len(raw) <= 2048
        data = bytearray(0x4000 + 8 * 1088)
        data[0x4000:] = b"\x5a" * (8 * 1088)
        data[0x3800:0x3800 + len(raw)] = raw
        struct.pack_into("<QQ", data, 0xa0, HEAP + 0x3800, HEAP + 0x3800 + len(raw))
        host = ct.create_string_buffer(bytes(data), len(data))
        sizes = (ct.c_uint64 * 8)()
        result = ref.decode_reference(host, HEAP, len(raw), sizes)
        if result != 1:
            raise AssertionError(f"upstream rejected image {i}: {result}")
        slots = iter(HEAP + 0x4003 + k * 1088 for k in range(8))
        fakes = {ALLOC: lambda mu: next(slots), jpeg.SET: machine._memset}
        trace = [(ALLOC, n) for n in sizes if n]
        got = machine.call(int(DECODE, 16), [data], "int", observe={ALLOC: "q"}, fakes=fakes)
        if got != (result, [host.raw], {}, trace):
            if not got[1]:
                raise AssertionError((i, got))
            diff = [(hex(k), a, b) for k, (a, b) in enumerate(zip(got[1][0], host.raw)) if a != b]
            raise AssertionError(f"image {i}: {got[0]}, {got[3]} vs {trace}, {diff[:12]}")
    print(f"{DECODE} decode_jpeg_image: {count} cases", flush=True)
