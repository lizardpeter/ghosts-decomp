"""Compare Speex stateful routines with deterministic, caller-supplied inputs."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_READ
from unicorn.x86_const import UC_X86_REG_RAX

from listings import callback_pages
from speex_bits import config_header
from speex_extra import reference
from speex_filters import vector

RANDOM = {"140797120": "speex_rand", "140797170": "speex_rand_vec"}
RAND = 0x1407AC798


def entries(index):
    return [] if index else list(RANDOM.items())


def compile_reference(out):
    src = config_header(out)
    path = out / "speex_state.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-DFLOATING_POINT", "-DRELEASE",
                    "-ffp-contract=off", "-I", src / "include", "-I", out, "-I", src / "libspeex",
                    Path(__file__).with_name("speex_state_reference.c"), "-Wl,-z,defs", "-o", path, "-lm"],
                   check=True)
    ref = ct.CDLL(str(path))
    ref.sample_random_input.argtypes = [ct.POINTER(ct.c_int), ct.c_uint]
    ref.sample_random_input.restype = None
    ref.sample_random_count.restype = ct.c_uint
    ref.speex_rand.restype = ct.c_float
    ref.speex_rand_vec.restype = None
    return ref


def constants(machine):
    # Only the fixtures at these operands are supplied. misc.c scales by 3
    # (float for scalar, double for SIG_SCALING * 3), then centers on 0.5.
    values = {
        0x140809400: ("f", 3.0),
        0x140816458: ("f", 32767.0),  # Microsoft CRT RAND_MAX
        0x14081BF90: ("d", 0.5),
        0x1408736B0: ("d", 3.0),
    }
    for page in {address & ~4095 for address in values}:
        machine.mu.mem_map(page, 4096, UC_PROT_READ)
    for address, (fmt, value) in values.items():
        machine.poke(address, struct.pack("<" + fmt, value))


def check(machine, va, name, i, fn, args, ret, fakes):
    guest, value, buffers = reference(fn, args, ())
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


def compare(machine, ref, count, rng, index):
    if index:
        return
    constants(machine)
    callback_pages(machine, [RAND])
    for va, name in entries(index):
        noise(machine, ref, va, name, count, rng)
        print(f"{va} {name}: {count} cases", flush=True)
