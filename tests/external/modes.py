"""Compare Speex mode dispatch and the signed 16-bit to float encoder adapter."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8

from listings import ROOT, callback_pages
from differential.harness import HEAP
from speex_bits import config_header

# Two identical decode wrappers could correspond to either float or native
# entry points. Neither is counted here. Each tested wrapper has a unique role.
FUNCTIONS = {
    "140797020": (0, "speex_encoder_init"),
    "140796E90": (1, "speex_decoder_init"),
    "140797010": (2, "speex_encoder_destroy"),
    "140796E80": (3, "speex_decoder_destroy"),
    "140797000": (4, "speex_encoder_ctl"),
    "140796E70": (5, "speex_decoder_ctl"),
    "1407970A0": (6, "speex_mode_query"),
    "140796EA0": (7, "speex_encode_int"),
}
BASE = 0x720000
SLOTS = (8, 32, 40, 48, 56, 64, 72, 80, 88)
Word = ct.c_uint64


def entries(index):
    return [] if index else [(va, name) for va, (_, name) in FUNCTIONS.items()]


def compile_reference(out):
    src = config_header(out)
    path = out / "modes.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-DFLOATING_POINT", "-DRELEASE",
                    "-ffunction-sections", "-fdata-sections", "-fvisibility=hidden", "-Wl,--gc-sections,-z,defs",
                    "-I", src / "include", "-I", out, Path(__file__).with_name("mode_reference.c"),
                    src / "libspeex/speex.c", src / "libspeex/modes.c", "-o", path], check=True)
    ref = ct.CDLL(str(path)).mode_reference
    ref.argtypes = [ct.c_uint, ct.POINTER(Word), ct.c_void_p, ct.c_void_p, ct.POINTER(Word)]
    ref.restype = ct.c_int64
    return ref


def compare(machine, ref, count, rng, index):
    callback_pages(machine, [BASE])

    def callback(slot):
        def call(mu):
            first, second, third = (mu.reg_read(reg) for reg in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8))
            if slot == 80 and op == 7:
                mu.mem_write(third, struct.pack("<I", length))
                third = 0
            if slot == 48:
                converted.extend(mu.mem_read(second, length * 4))
                second = 0
            if slot in (32, 40, 56, 64):
                second = third = 0
            actual.extend((slot, first, second & 0xffffffff, third))
            return outcome
        return call

    fakes = {BASE + slot: callback(slot) for slot in SLOTS}
    for va, (op, name) in FUNCTIONS.items():
        for i in range(count):
            outcome = rng.getrandbits(47 if op < 2 else 32)
            length = (1, 15, 16, 17, 160, 320, 640, rng.randint(1, 640))[i % 8]
            request = rng.getrandbits(32)
            data, low = rng.getrandbits(47), rng.getrandbits(47)
            pcm = rng.randbytes(length * 2) if op == 7 else b""
            state = struct.pack("<Q", HEAP + 4096) + rng.randbytes(16)
            mode = bytearray(rng.randbytes(96))
            struct.pack_into("<Q", mode, 0, low)
            for slot in SLOTS:
                struct.pack_into("<Q", mode, slot, BASE + slot)
            args = [HEAP + 4096 if op in (0, 1, 6) else HEAP]
            if op >= 4:
                args.extend([HEAP + 8192 if op == 7 else request, data])
            buffers = [state, mode] + ([pcm] if op == 7 else [])
            out = ct.create_string_buffer(length * 4 if op == 7 else 0)
            log = (Word * 8)()
            result = ref(op, (Word * 6)(HEAP, outcome, length, request, data, low), pcm, out, log)
            actual, converted = [], bytearray()
            ret = "int64" if op < 2 else "void" if op < 4 else "int"
            got = machine.call(int(va, 16), [*args, *buffers], ret, fakes=fakes)
            expected = (None if ret == "void" else result, buffers, {}, [])
            if got != expected or actual != log[:8 if op == 7 else 4] or converted != out.raw:
                raise AssertionError(f"{va} {name} case {i}: result {got[0]} vs {result}, events {actual} vs {list(log)}")
        print(f"{va} {name}: {count} cases", flush=True)
