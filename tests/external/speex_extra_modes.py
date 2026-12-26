"""Compare Speex mode queries, destruction order and excitation history."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from listings import callback_pages
from differential.harness import HEAP
from speex_filters import vector

QUERIES = {"140796DE0": "nb_mode_query", "140797030": "wb_mode_query"}
DESTROY = {"1407A3530": "nb_encoder_destroy",
           "1407A6FA0": "sb_encoder_destroy", "1407A5000": "sb_decoder_destroy"}
PITCH = {"1407972A0": "forced_pitch_quant"}
# Call targets stand in for speex_free, vbr_destroy and the lower-band encoder and decoder teardown callbacks.
CALLBACKS = (0x1407970F0, 0x14079FAA0, 0x140797010, 0x140796E80)


def compile_modes(src, out):
    path = out / "speex_extra_modes.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-DFLOATING_POINT", "-DRELEASE",
                    "-ffunction-sections", "-fdata-sections", "-fvisibility=hidden", "-ffp-contract=off",
                    "-Wl,--gc-sections,-z,defs,--wrap=speex_encoder_destroy,--wrap=speex_decoder_destroy",
                    "-I", src / "include", "-I", out, "-I", src / "libspeex",
                    Path(__file__).with_name("speex_extra_modes.c"),
                    *(src / "libspeex" / f"{u}.c" for u in ("nb_celp", "sb_celp", "speex", "ltp")),
                    "-o", path, "-lm"], check=True)
    ref = ct.CDLL(str(path))
    ref.state_size.argtypes = [ct.c_int]
    ref.state_size.restype = ct.c_size_t
    ref.destroy_reference.argtypes = [ct.c_int, ct.c_void_p, ct.c_size_t, ct.POINTER(ct.c_uint64)]
    ref.destroy_reference.restype = ct.c_uint
    ref.sample_nb_mode_query.argtypes = ref.sample_wb_mode_query.argtypes = [ct.c_void_p, ct.c_int, ct.c_void_p]
    ref.sample_forced_pitch_quant.argtypes = [ct.c_void_p, ct.c_int, ct.c_float, ct.c_int]
    return ref


def query_args(name, i, rng):
    # Field offsets and array lengths are checked against modes.h at compile time.
    wide = name == "wb_mode_query"
    mode = bytearray(320)
    struct.pack_into("<i", mode, 8 if wide else 0, rng.randint(1, 2048))
    request = int(i % 4 != 0)
    index = rng.randint(1, 7 if wide else 15) if i % 4 != 1 else 0
    backing = []
    if i % 4 == 3:
        submode = bytearray(128)
        struct.pack_into("<i", submode, 96, rng.randint(1, 4096))
        backing.append((0, (48 if wide else 40) + index * 8, bytes(submode)))
    return [bytes(mode), request, struct.pack("<i", index) + rng.randbytes(16)], backing


def destroy(machine, ref, va, name, count, rng):
    op = ("nb_encoder_destroy", "sb_encoder_destroy", "sb_decoder_destroy").index(name)
    callback_pages(machine, CALLBACKS)
    observe = {target: "q" for target in CALLBACKS}
    fakes = {target: lambda mu: None for target in CALLBACKS}
    size = ref.state_size(op)
    for i in range(count):
        # Each field has a separate opaque token. Also exercise null fields.
        state = b"".join(struct.pack("<Q", rng.getrandbits(46) if (i + j) % 13 else 0)
                         for j in range((size + 7) // 8 + 2))
        host = ct.create_string_buffer(state, len(state))
        log = (ct.c_uint64 * 64)()
        events = ref.destroy_reference(op, host, HEAP, log)
        if events > 32:
            raise AssertionError("Speex cleanup log exceeded capacity")
        expected = [(CALLBACKS[log[2 * j]], log[2 * j + 1]) for j in range(events)]
        got = machine.call(int(va, 16), [state], "void", fakes=fakes, observe=observe)
        if got != (None, [host.raw], {}, expected):
            raise AssertionError(f"{va} {name} case {i}: {got[0]}, calls {got[3]} vs {expected}")


def pitch(machine, ref, va, name, count, rng):
    for i in range(count):
        n, delay = 1 + (i * 37) % 160, 1 + (i * 7) % 120
        gain = (0.99, 1.1, 0.0, rng.uniform(-1, 1))[i % 4]
        history = vector(rng, n + delay + 4)
        host = ct.create_string_buffer(history, len(history))
        value = ref.sample_forced_pitch_quant(host, delay, gain, n)
        # exc[-delay] points at the start of the history. The final unused
        # argument lets the harness observe all excitation and guard samples.
        args = [0, 0, 0, 0, 0, HEAP + 4 * delay, 0, delay, delay, ("f", gain), 0, n,
                0, 0, 0, 0, 0, 0, 0, history]
        got = machine.call(int(va, 16), args, "int")
        if got != (value, [host.raw], {}, []):
            raise AssertionError(f"{va} {name} case {i}: {got[0]} vs {value}, history equal {got[1] == [host.raw]}")
