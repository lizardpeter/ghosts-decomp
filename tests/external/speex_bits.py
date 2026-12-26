"""Exercise the public Speex bit-stream API with bounded, caller-owned buffers."""
import ctypes as ct
import struct
import subprocess

from listings import ROOT
from differential.harness import HEAP

FUNCTIONS = {"1407969B0": "advance", "140796A40": "pack", "140796B40": "peek",
             "140796B90": "read_from", "140796C50": "remaining", "140796C70": "reset",
             "140796C90": "unpack_unsigned", "140796D20": "write"}
VOID = {"advance", "pack", "read_from", "reset"}
COPIES = {"read_from", "write"}
# SpeexBits: chars pointer, counts and flags, reserved integer, padding, reserved pointer.
STATE = struct.Struct("<Q7i4xQ")
CAPACITY = 64


def config_header(out):
    speex = ROOT / "external/speex-1.1.9"
    config = out / "speex/speex_config_types.h"
    config.parent.mkdir(exist_ok=True)
    source = (speex / "include/speex/speex_config_types.h.in").read_text()
    config.write_text(source.replace("@SIZE16@", "short").replace("@SIZE32@", "int"))
    return speex


def compile_reference(out):
    speex = config_header(out)
    path = out / "bits.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-DFLOATING_POINT", "-DRELEASE",
                    "-I", speex / "include", "-I", out, "-ffp-contract=off",
                    *(speex / "libspeex" / f"{unit}.c" for unit in ("bits", "misc", "filters", "vq")),
                    "-o", path, "-lm"], check=True)
    return ct.CDLL(str(path))


def compare(machine, ref, count, rng, invoke):
    for va, name in FUNCTIONS.items():
        api = "speex_bits_" + name
        fn = getattr(ref, api)
        fn.restype = None if name in VOID else ct.c_int
        args = [ct.c_void_p]
        if name in COPIES:
            args += [ct.c_void_p, ct.c_int]
        elif name == "pack":
            args += [ct.c_int, ct.c_int]
        elif name in ("advance", "unpack_unsigned"):
            args += [ct.c_int]
        fn.argtypes = args
        for i in range(count):
            # Always leave room for a terminator and an additional 32 bits.
            length = rng.randrange((CAPACITY - 6) * 8)
            cursor = length if name in ("write", "pack") else rng.randint(0, length)
            overflow = int(i % 13 == 0 and name not in ("write", "pack"))
            values = (length, cursor // 8, cursor % 8, 0, overflow, CAPACITY, 0x1234, 0)
            payload = rng.randbytes(CAPACITY + 16)
            if name in ("write", "pack"):
                partial = payload[cursor // 8] & (0xff00 >> (cursor % 8))
                payload = payload[:cursor // 8] + bytes([partial]) + payload[cursor // 8 + 1:]
            host = ct.create_string_buffer(payload, len(payload))
            state = ct.create_string_buffer(STATE.pack(ct.addressof(host), *values), STATE.size)
            extra = []
            if name in COPIES:
                data = rng.randbytes(CAPACITY + 16)
                extra = [ct.create_string_buffer(data, len(data)), i % (CAPACITY + 1)]
            elif name == "pack":
                extra = [rng.randint(-(1 << 31), (1 << 31) - 1), i % 33]
            elif name in ("advance", "unpack_unsigned"):
                extra = [i % 33]
            result = fn(state, *extra)
            if STATE.unpack(state.raw)[0] != ct.addressof(host):
                raise AssertionError(f"{api}: reference replaced caller-owned storage")
            # The harness allocates one page per small argument. Pass the backing
            # array last as an unused argument so all of its writes are compared.
            chars = HEAP + (2 if name in COPIES else 1) * 4096
            initial = STATE.pack(chars, *values)
            final = struct.pack("<Q", chars) + state.raw[8:]
            buffers = [final]
            if name in COPIES:
                buffers.append(extra[0].raw)
                extra[0] = data
            buffers.append(host.raw)
            invoke(machine, va, [initial, *extra, payload], "void" if name in VOID else "int",
                   (result, buffers), f"{api} case {i}")
        print(f"{va} {api}: {count} cases", flush=True)
