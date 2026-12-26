"""Compare the baseline JPEG reader on synthetic memory streams, without file I/O."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from listings import ROOT, callback_pages
from differential.harness import HEAP

FUNCTIONS = {
    "140696930": (0, "build_huffman"),
    "140697A90": (1, "get16"),
    "140697B30": (2, "get_marker"),
    "140697BE0": (3, "grow_buffer_unsafe"),
    "140699CC0": (4, "skip"),
    "140698C00": (5, "process_frame_header"),
    "140699140": (6, "process_marker"),
    "140699540": (7, "process_scan_header"),
    "140696F00": (8, "decode_jpeg_header"),
}
SET = 0x1407AC6DE
PAYLOAD = 0x3800


def entries(index):
    return [] if index else [(va, name) for va, (_, name) in FUNCTIONS.items()]


def compile_reference(out):
    path = out / "jpeg.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-fno-strict-aliasing",
                    "-I", ROOT / "external/stb_image-1.33", Path(__file__).with_name("jpeg_reference.c"),
                    "-o", path, "-lm"], check=True)
    fn = ct.CDLL(str(path)).jpeg_reference
    fn.argtypes = [ct.c_int, ct.c_void_p, ct.c_int, ct.c_uint64]
    fn.restype = ct.c_int
    return fn


def frame(width, height, channels, sampling):
    components = b"".join(bytes([j+1, sampling if j == 0 else 17, int(j > 0)]) for j in range(channels))
    return struct.pack(">HBHHB", 8 + 3 * channels, 8, height, width, channels) + components


def fixture(op, i, rng):
    if op == 0:
        data = bytearray(rng.randbytes(2144))
        # Single-length canonical tables with the all-ones code reserved.
        length = i % 16
        counts = [0] * 16
        counts[length] = rng.randint(1, min(255, (2 << length) - 1))
        struct.pack_into("<16i", data, 2048, *counts)
        return data, HEAP + 2048
    data = bytearray(PAYLOAD + 544)
    data[0x3798:PAYLOAD] = rng.randbytes(PAYLOAD - 0x3798)
    data[0x3770] = 255
    arg = 2
    payload = rng.randbytes(256)
    channels = 1 if i % 2 else 3
    if op == 2:
        marker = rng.choice((0xc0, 0xdb, 0xdd, 0xda, 0xd9))
        payload = b"\xff" * (1 + i % 5) + bytes([marker])
        if i % 3 == 1:
            data[0x3770] = marker
    elif op == 3:
        payload = (b"\xff\x00", b"\xff\xd9", b"\x41", b"\x00")[i % 4] + payload
        bits = i % 25
        struct.pack_into("<II", data, 0x3768, rng.getrandbits(bits) << (32 - bits), bits)
    elif op == 4:
        arg = i % 257
    elif op in (5, 8):
        payload = frame(rng.randint(1, 4096), rng.randint(1, 4096), channels, 17 if channels == 1 else 34)
        if op == 8:
            interval = struct.pack(">HH", 4, i % 65536)
            payload = b"\xff\xd8\xff\xdd" + interval + b"\xff\xc0" + payload
    elif op == 6:
        if i % 2:
            arg, payload = 0xdd, struct.pack(">HH", 4, i % 65536)
        else:
            arg = 0xfe
            payload = struct.pack(">H", len(payload) + 2) + payload
    elif op == 7:
        struct.pack_into("<I", data, 8, channels)
        for j in range(channels):
            struct.pack_into("<I", data, 0x3648 + j * 72, j + 1)
        components = b"".join(bytes([j + 1, 17 if j else 0]) for j in range(channels))
        payload = struct.pack(">HB", 6 + channels*2, channels) + components + b"\x00\x3f\x00"
    data[PAYLOAD:PAYLOAD + len(payload)] = payload
    struct.pack_into("<QQ", data, 0xa0, HEAP + PAYLOAD, HEAP + PAYLOAD + len(payload))
    return data, arg


def compare(machine, ref, count, rng, index):
    callback_pages(machine, [SET])
    for va, (op, name) in FUNCTIONS.items():
        ret = {2: "char", 3: "void", 4: "void"}.get(op, "int")
        for i in range(count):
            data, arg = fixture(op, i, rng)
            host = ct.create_string_buffer(bytes(data), len(data))
            value = ref(op, host, arg, HEAP)
            if ret == "char":
                value = ct.c_byte(value).value
            got = machine.call(int(va, 16), [data, arg], ret, fakes={SET: machine._memset})
            expected = (None if ret == "void" else value, [host.raw], {}, [])
            if got != expected:
                diff = [(hex(k), a, b) for k, (a, b) in enumerate(zip(got[1][0], host.raw)) if a != b]
                raise AssertionError(f"{va} {name} case {i}: {got[0]} vs {expected[0]}, {got[2]}, {diff[:8]}")
        print(f"{va} {name}: {count} cases", flush=True)
