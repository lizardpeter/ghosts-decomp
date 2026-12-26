"""Verify zlib window wrapping, partial output, and release order on the public stream prefix."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from listings import ROOT, callback_pages
from differential.harness import HEAP
from inflate import CHECK, FREE

MEMCPY = [0x1407AC6D8, 0x1406A69B0]
STATE, WINDOW, OUTPUT = 128, 6144, 6656
Release = ct.CFUNCTYPE(None, ct.c_uint64, ct.c_uint64)
Checksum = ct.CFUNCTYPE(ct.c_uint32, ct.c_uint32, ct.c_uint64, ct.c_uint32)


def entries(index):
    yield ("14056E110", "1404A6D90")[index], "inflate_flush"
    if index == 0:
        yield "140696600", "db_inflate_flush"
    yield ("14056BBA0", "1404A4820")[index], "flush_pending"
    yield ("14056B570", "1404A41F0")[index], "deflateEnd"


def compile_reference(out):
    src = ROOT / "external/zlib-1.1.4"
    path = out / "output.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fno-strict-aliasing", "-ffunction-sections",
                    "-fdata-sections", "-fvisibility=hidden", "-Wl,--gc-sections,-z,defs", "-I", src,
                    "-include", Path(__file__).with_name("stream_types.h"),
                    Path(__file__).with_name("output_reference.c"), src / "infutil.c", "-o", path], check=True)
    ref = ct.CDLL(str(path)).output_reference
    ref.argtypes = [ct.c_int, ct.c_void_p, ct.c_int]
    ref.restype = ct.c_int
    return ref


def compare(machine, ref, count, rng, index):
    memory_copy = MEMCPY[index]
    callback_pages(machine, (FREE, CHECK, memory_copy))
    observe = {FREE: "qq", CHECK: "iqi"}

    @Release
    def release(opaque, address):
        events.append((FREE, opaque, address - base + HEAP))

    @Checksum
    def update(seed, address, length):
        events.append((CHECK, seed, address - base + HEAP, length))
        return checksum

    for va, name in entries(index):
        op = {"inflate_flush": 0, "flush_pending": 1, "deflateEnd": 2}[name.removeprefix("db_")]
        for i in range(count):
            data = bytearray(OUTPUT + 528)
            data[WINDOW:] = rng.randbytes(len(data) - WINDOW)
            offset = i % 32
            avail = (0, 1, 511, rng.randrange(512))[i % 4]
            result = (-5, 0, 1, -3, 2)[i % 5]
            checksum = rng.getrandbits(32)
            struct.pack_into("<II", data, 24, avail, rng.getrandbits(32))
            struct.pack_into("<Q", data, 64, rng.getrandbits(64))
            struct.pack_into("<I", data, 76, rng.getrandbits(32))
            pointers = {16: OUTPUT, 40: STATE}
            callbacks = {56: (FREE, release)}
            if op == 0:
                size = rng.randint(1, 512)
                read = rng.randrange(size)
                write = size if i % 7 == 0 else rng.randrange(size)
                pointers.update({STATE + 64: WINDOW, STATE + 72: WINDOW + size,
                                 STATE + 80: WINDOW + read, STATE + 88: WINDOW + write})
                if i // 4 % 2:
                    callbacks[STATE + 96] = CHECK, update
                struct.pack_into("<I", data, STATE + 104, rng.getrandbits(32))
            elif op == 1:
                pointers.update({STATE + 16: WINDOW, STATE + 32: WINDOW + offset})
                struct.pack_into("<I", data, STATE + 40, rng.randrange(513 - offset))
            else:
                struct.pack_into("<I", data, STATE + 8, (42, 113, 666, 0)[i // 16 % 4])
                for bit, field in enumerate((16, 96, 88, 72)):
                    if i & (1 << bit):
                        pointers[STATE + field] = WINDOW + 64 * bit
            host = ct.create_string_buffer(bytes(data), len(data))
            base = ct.addressof(host)
            for field, target in pointers.items():
                struct.pack_into("<Q", data, field, HEAP + target)
                struct.pack_into("<Q", host, field, base + target)
            for field, (guest, func) in callbacks.items():
                struct.pack_into("<Q", data, field, guest)
                struct.pack_into("<Q", host, field, ct.cast(func, ct.c_void_p).value)
            events = []
            value = ref(op, host, result)
            for field in pointers:
                p, = struct.unpack_from("<Q", host, field)
                if p:
                    struct.pack_into("<Q", host, field, HEAP + p - base)
            for field, (guest, func) in callbacks.items():
                if struct.unpack_from("<Q", host, field)[0] != ct.cast(func, ct.c_void_p).value:
                    raise AssertionError("unexpected callback replacement")
                struct.pack_into("<Q", host, field, guest)
            fakes = {FREE: lambda mu: None, CHECK: lambda mu: checksum, memory_copy: machine._memmove}
            args = [HEAP + STATE, data, result] if op == 0 else [data]
            ret = "void" if op == 1 else "int"
            got = machine.call(int(va, 16), args, ret, fakes=fakes, observe=observe)
            expected = (None if op == 1 else value, [host.raw], {}, events)
            if got != expected:
                diff = [(k, a, b) for k, (a, b) in enumerate(zip(got[1][0], host.raw)) if a != b]
                raise AssertionError(f"{va} {name} case {i}: result {got[0]} vs {expected[0]}, "
                                     f"events {got[3]} vs {events}, globals {got[2]}, bytes {diff[:8]}")
        print(f"{va} {name}: {count} cases", flush=True)
