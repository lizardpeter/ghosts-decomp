"""Compare Speex stateful routines with deterministic, caller-supplied inputs."""
import ctypes as ct
import math
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_READ
from unicorn.x86_const import UC_X86_REG_RAX, UC_X86_REG_XMM1

from listings import callback_pages
from differential.harness import CRT_IMPORTS, MASK64, _ret_double, _xmm_double
from speex_bits import config_header
from speex_extra import guest_end, reference
from speex_filters import vector
import speex_state_pitch as pitch
import speex_state_init as init

RANDOM = {"140797120": "speex_rand", "140797170": "speex_rand_vec"}
VBR = {"14079FAB0": "vbr_init", "14079F2A0": "vbr_analysis"}
SIGNAL = {"1407A3BA0": "mix_and_saturate", "1407A75D0": "comb_filter", "140797490": "open_loop_nbest_pitch"}
SQRT, SET = 0x1407AC83A, 0x1407AC6DE
RAND, POW, LOG = 0x1407AC798, 0x1407AC7F2, 0x1407AC84C


def entries(index):
    return [] if index else list((RANDOM | VBR | SIGNAL | pitch.PITCH | init.INIT).items())


def dependencies(index):
    # compute_rms, bit unpack/pack, syn_percep_zero and its two filters.
    needed = ("1407A81D0", "140796C90", "140796A40", "1407A9430", "1407A8AF0", "1407A82D0")
    return {} if index else {va: "speex" for va in needed}


def compile_reference(out):
    src = config_header(out)
    path = out / "speex_state.so"
    flags = ["cc", "-fPIC", "-O2", "-fwrapv", "-DFLOATING_POINT", "-DRELEASE",
             "-ffp-contract=off", "-I", src / "include", "-I", out, "-I", src / "libspeex"]
    # Expose only the wrapper for sb_celp.c's local mixer. Discard the
    # unreferenced codec functions and their transitive dependencies.
    obj = out / "speex_state_signal.o"
    subprocess.run([*flags, "-ffunction-sections", "-fdata-sections", "-fvisibility=hidden", "-c",
                    Path(__file__).with_name("speex_state_signal.c"), "-o", obj], check=True)
    subprocess.run([*flags, "-shared", obj, Path(__file__).with_name("speex_state_reference.c"),
                    Path(__file__).with_name("speex_state_pitch.c"),
                    *(src / "libspeex" / f"{name}.c" for name in ("vbr", "filters", "bits")),
                    "-Wl,--gc-sections,-z,defs", "-o", path, "-lm"], check=True)
    ref = ct.CDLL(str(path))
    ref.sample_random_input.argtypes = [ct.POINTER(ct.c_int), ct.c_uint]
    ref.sample_random_input.restype = None
    ref.sample_random_count.restype = ct.c_uint
    ref.speex_rand.restype = ct.c_float
    ref.speex_rand_vec.restype = None
    ref.vbr_analysis.restype = ct.c_float
    ref.vbr_init.restype = None
    ref.sample_mix_and_saturate.restype = None
    ref.sample_comb_filter.restype = None
    ref.sample_open_loop_nbest_pitch.restype = None
    ref.sample_pitch_unquant_3tap.restype = None
    ref.sample_pitch_gain_search_3tap.restype = ct.c_float
    ref.sample_pitch_search_3tap.restype = ct.c_int
    return ref, init.compile_init(flags, src, out)


def constants(machine):
    # Only the fixtures at these operands are supplied. misc.c scales by 3
    # (float for scalar, double for SIG_SCALING * 3), then centers on 0.5.
    values = {
        0x140809400: ("f", 3.0),
        0x140816458: ("f", 32767.0),  # Microsoft CRT RAND_MAX
        0x14081BF90: ("d", 0.5),
        0x1408736B0: ("d", 3.0),
    }
    # vbr.c initialization, energy thresholds, pitch smoothing, noise
    # tracking and quality bounds. The first two 0.7 decrements in the
    # low-energy branch are folded with a float rounding after each step.
    values.update({
        0x140806C84: ("f", 0.05), 0x140806CA4: ("f", 1.0), 0x140806CE4: ("f", -1.0),
        0x140806D80: ("f", 10.0), 0x14080875C: ("f", 4.0), 0x140808768: ("f", 30 * 5),
        0x14080D3F8: ("f", 2.0), 0x14080D3FC: ("f", 5.0), 0x140816490: ("Q", (1 << 63) - 1),
        0x14082322C: ("f", 7.0), 0x140826268: ("f", 10000), 0x14082A20C: ("f", 3000),
        0x140833FB0: ("f", -5.0), 0x1408546B4: ("f", 6000), 0x140866B90: ("d", 0.7),
        0x140877730: ("f", 60000), 0x1408D03C0: ("d", 0.4), 0x1408D03C8: ("d", 0.95),
        0x1408D0798: ("d", 0.05), 0x1408D07A0: ("d", 0.06), 0x1408D07A8: ("d", 0.2),
        0x1408D07B0: ("d", 0.3), 0x1408D07B8: ("d", 0.6), 0x1408D07C0: ("d", 1.2),
        0x1408D07C8: ("d", 1.5), 0x1408D07D0: ("d", 1.6), 0x1408D07D8: ("d", 2.2),
        0x1408D07E0: ("d", 7.0), 0x1408D07E8: ("f", ct.c_float(7.0 - 0.7).value - 0.7),
        0x1408D07F0: ("d", 6000), 0x1408D07F8: ("f", 7.0 - 0.7),
        0x1408D0800: ("d", 60000), 0x1408D0808: ("f", 30000),
    })
    # sb_celp.c uses symmetric clipping at +/-32767. The scalar and
    # four-wide paths access separate operands for the same limits.
    for addr, value in ((0x1408D04A0, 2), (0x1408D0C50, 32767), (0x1408D0C60, -32767)):
        for lane in range(4):
            values[addr + 4 * lane] = ("f", value)
    values[0x1408D09F8] = ("f", -32767)
    # filters.c comb gains, clipping limits and compute_rms bias. The
    # sign bit and -0.5 implement gain_3tap_to_1tap in ltp.h.
    values.update({
        0x140806C98: ("f", 0.5), 0x140806D00: ("f", -0.0), 0x1408203C0: ("d", 1.0),
        0x140866B80: ("d", 0.1), 0x1408D03E0: ("d", -0.5), 0x1408D0428: ("d", 0.04),
        0x1408D0C70: ("d", 0.96), 0x1408D0C78: ("d", 1.3),
    })
    # ltp.c scores use a unit energy offset and clamp gains to +/-16.
    for addr, value in ((0x14080CCA0, 1), (0x1408D0400, -16), (0x1408B2290, 16)):
        for lane in range(4):
            values[addr + 4 * lane] = ("f", value)
    values[0x140826278] = ("f", -16)
    values[0x140807968] = ("f", 16)
    values.update(pitch.constants())
    values.update(init.constants())
    for page in {address & ~4095 for address in values}:
        machine.mu.mem_map(page, 4096, UC_PROT_READ)
    for address, (fmt, value) in values.items():
        machine.poke(address, struct.pack("<" + fmt, value))


def check(machine, va, name, i, fn, args, ret, fakes, offsets=None, backing=()):
    guest, value, buffers = reference(fn, args, backing)
    if offsets:
        # Position signal pointers inside their histories. Passing all buffers
        # as trailing arguments preserves the order assumed by struct links.
        params, storage = [], []
        for j, arg in enumerate(guest):
            if isinstance(arg, bytes):
                params.append(guest_end(storage) + offsets.get(j, 0) * 4)
                storage.append(arg)
            else:
                params.append(arg)
        guest = params[:len(args)] + storage
    got = machine.call(int(va, 16), guest, ret, fakes=fakes)
    if ret == "float":
        same = isinstance(got[0], float) and struct.pack("<f", got[0]) == struct.pack("<f", value)
    else:
        same = got[0] == value
    if not same or got[1:] != (buffers, {}, []):
        diff = [(j, next((k for k, (x, y) in enumerate(zip(a, b)) if x != y), None))
                for j, (a, b) in enumerate(zip(got[1], buffers)) if a != b]
        raise AssertionError(f"{va} {name} case {i}: {got[0]} vs {value}, differing offsets {diff}, "
                             f"global writes {len(got[2])}, observed calls {len(got[3])}")
    return buffers


def noise(machine, ref, va, name, count, rng):
    scalar = name == "speex_rand"
    fn = getattr(ref, name)
    for i in range(count):
        n = 1 if scalar else (i * 17) % 65
        values = [rng.randrange(32768) for _ in range(n)]
        if n:
            values[0] = (0, 16383, 16384, 32767, values[0])[i % 5]
        sequence = (ct.c_int * n)(*values)
        ref.sample_random_input(sequence, n)
        calls = 0

        def draw(mu):
            nonlocal calls
            if calls >= n:
                raise AssertionError(f"{name} case {i}: unexpected rand() call")
            mu.reg_write(UC_X86_REG_RAX, values[calls])
            calls += 1

        std = (0.0, 1.0, rng.uniform(0, 100))[i % 3]
        args = [("f", std)]
        if not scalar:
            args.extend([vector(rng, n + 4), n])
        check(machine, va, name, i, fn, args, "float" if scalar else "void", {RAND: draw})
        if calls != n or ref.sample_random_count() != n:
            raise AssertionError(f"{name} case {i}: expected {n} rand() draws on each side")


def power(mu):
    exponent = struct.unpack("<d", struct.pack("<Q", mu.reg_read(UC_X86_REG_XMM1) & MASK64))[0]
    _ret_double(mu, math.pow(_xmm_double(mu), exponent))


def logarithm(mu):
    x = _xmm_double(mu)
    # Silence produces log(0), which C returns as negative infinity.
    _ret_double(mu, -math.inf if x == 0 else math.log(x))


def rate(machine, ref, va, name, count, rng):
    callbacks = {POW: power, LOG: logarithm}
    for i in range(count):
        if name == "vbr_init":
            check(machine, va, name, i, ref.vbr_init, [rng.randbytes(64 + 16)], "void", callbacks)
            continue

        # Reuse the checked output for 32-frame sequences. Include quiet
        # stretches, transients, changes of voicing and odd half-frame splits.
        frame = i % 32
        if not frame:
            host = ct.create_string_buffer(rng.randbytes(80), 80)
            ref.vbr_init(host)
            state = host.raw
        n = 160 if frame < 16 else rng.randint(1, 320)
        amplitude = 0 if frame < 5 else rng.choice((1, 6, 15, 24, 40, 1000, 30000))
        signal = struct.pack(f"<{n}f", *(rng.uniform(-amplitude, amplitude) for _ in range(n)))
        pitch = 0.0 if frame < 5 else rng.random()
        args = [state, signal, n, rng.randint(17, 144), ("f", pitch)]
        state = check(machine, va, name, i, ref.vbr_analysis, args, "float", callbacks)[0]


def mix(machine, ref, va, name, count, rng):
    for i in range(count):
        n = (0, 1, 15, 16, 17, 31, 32, 33, rng.randrange(321))[i % 9]
        low = [rng.uniform(-32768, 32768) for _ in range(n)]
        high = [rng.uniform(-32768, 32768) for _ in range(n)]
        if n:
            low[-1] = (-16384, -16383.5, -16383, -0.0, 16383, 16383.5, 16384)[i % 7]
            high[-1] = 0.0
        args = [struct.pack(f"<{n}f", *x) + rng.randbytes(16) for x in (low, high)]
        args.extend([rng.randbytes(4 * n + 16), n])
        check(machine, va, name, i, ref.sample_mix_and_saturate, args, "void", {})


def comb_filter(machine, ref, va, name, count, rng):
    for i in range(count):
        n, order = 1 + (i * 37) % 160, 1 + i % 16
        pitch, previous = rng.randint(17, 144), rng.randint(17, 144)
        history = max(pitch, previous) + 1
        # Vary the current and previous three-tap gains across both branches
        # of the unvoiced and high-pitch gain correction.
        scale = (0.1, 0.5, 1.0, 2.0)[i % 4]
        gains = [rng.uniform(-scale, scale) for _ in range(6)]
        state = struct.pack("<i4f", previous, *gains[:3], rng.random()) + rng.randbytes(16)
        signal = bytes((history + n + 4) * 4) if i % 13 == 0 else vector(rng, history + n + 4)
        args = [signal, rng.randbytes(4 * n + 16), vector(rng, order), order, n, pitch,
                struct.pack("<3f", *gains[3:]), ("f", rng.random()), state]
        check(machine, va, name, i, ref.sample_comb_filter, args, "void", {}, {0: history})


def open_loop(machine, ref, va, name, count, rng):
    for i in range(count):
        # inner_prod accumulates groups of four samples. The rolling energy
        # update reads sw[-end-1], including on the final candidate.
        length = 4 * (1 + i % 40)
        start = rng.randint(17, 96)
        candidates = rng.randint(1, 145 - start)
        end = start + candidates - 1
        keep = rng.randint(1, min(candidates, 10))
        history = end + 1
        signal = bytes(4 * (length + history)) if i % 11 == 0 else vector(rng, length + history)
        stack = rng.randbytes(4 * (keep + 3 * candidates + 1) + 16)
        gain = rng.randbytes(4 * keep + 16) if i % 3 else 0
        args = [signal, start, end, length, rng.randbytes(4 * keep + 16), gain, keep, stack]
        check(machine, va, name, i, ref.sample_open_loop_nbest_pitch, args, "void",
              {SQRT: CRT_IMPORTS["sqrt"]}, {0: history})


def three_tap(machine, ref, va, name, count, rng):
    fn = getattr(ref, "sample_" + name)
    fakes = {SET: machine._memset, SQRT: CRT_IMPORTS["sqrt"]}
    for i in range(count):
        if name == "pitch_unquant_3tap":
            args, links, offsets = pitch.unquant(i, rng)
            ret = "void"
        else:
            gains_only = name == "pitch_gain_search_3tap"
            args, links, offsets = pitch.search(i, rng, gains_only=gains_only)
            ret = "float" if gains_only else "int"
        check(machine, va, name, i, fn, args, ret, fakes, offsets, links)


def compare(machine, ref, count, rng, index):
    if index:
        return
    ref, init_fn = ref
    constants(machine)
    callback_pages(machine, [RAND, POW, LOG, SQRT, SET])
    signal = {"mix_and_saturate": mix, "comb_filter": comb_filter, "open_loop_nbest_pitch": open_loop,
              **dict.fromkeys(pitch.PITCH.values(), three_tap)}
    for va, name in entries(index):
        if va in init.INIT:
            init.compare(machine, init_fn, va, name, count, rng, {POW: power, LOG: logarithm})
        else:
            run = noise if va in RANDOM else rate if va in VBR else signal[name]
            run(machine, ref, va, name, count, rng)
        print(f"{va} {name}: {count} cases", flush=True)
