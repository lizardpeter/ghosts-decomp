"""Diagnose the Speex narrowband decoder's state layout outside passing coverage.

Run this file directly with the verification Python environment. A zero exit
means the known differences are unchanged. No identity or case records are
produced. All allocations fail by construction and every release is a spy.
"""
import ctypes as ct
import struct
import subprocess
import tempfile
from pathlib import Path

from listings import callback_pages, load
from differential.harness import HEAP
from speex_bits import config_header
from tools.external.source_traces import BUILDS

INIT, DESTROY = "1407A1540", "1407A14C0"
ALLOC, FREE = 0x1407970B0, 0x1407970F0


def upstream(out, epic):
    src = config_header(out)
    path = out / ("epic.so" if epic else "default.so")
    flags = ["-DEPIC_48K"] if epic else []
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-DFLOATING_POINT", "-DRELEASE", *flags,
                    "-ffunction-sections", "-fdata-sections", "-fvisibility=hidden",
                    "-I", src / "include", "-I", out, "-I", src / "libspeex",
                    Path(__file__).with_suffix(".c"),
                    *(src / "libspeex" / f"{u}.c" for u in ("nb_celp", "filters", "speex_callbacks", "bits")),
                    "-Wl,--gc-sections,-z,defs", "-o", path, "-lm"], check=True)
    sample = ct.CDLL(str(path)).sample_decoder
    sample.argtypes = [ct.POINTER(ct.c_int)] * 3
    size, comb, offsets = ct.c_int(), ct.c_int(), (ct.c_int * 32)()
    n = sample(ct.byref(size), ct.byref(comb), offsets)
    if not 1 <= n <= len(offsets) or offsets[n - 1] != 0:
        raise AssertionError("unexpected reference release trace")
    return size.value, offsets[:n], comb.value


def listing(machine):
    callback_pages(machine, (ALLOC, FREE))
    mode = bytes(256)
    result = machine.call(int(INIT, 16), [mode], "int64", fakes={ALLOC: lambda mu: 0}, observe={ALLOC: "i"})
    if result[:3] != (0, [mode], {}) or len(result[3]) != 1:
        raise AssertionError("unexpected allocation failure behavior")
    size = result[3][0][1]

    state = b"".join(struct.pack("<Q", HEAP + offset) for offset in range(0, 1024, 8))
    result = machine.call(int(DESTROY, 16), [state], "void", fakes={FREE: lambda mu: None}, observe={FREE: "q"})
    offsets = [ptr - HEAP for _, ptr in result[3]]
    if (result[:3] != (None, [state], {}) or not offsets or offsets[-1] != 0
            or any(offset not in range(0, len(state), 8) for offset in offsets)):
        raise AssertionError("unexpected synthetic release behavior")
    return size, offsets


def differences(expected, actual):
    if len(expected) != len(actual):
        raise AssertionError("release count changed")
    return [(i, a, b) for i, (a, b) in enumerate(zip(expected, actual)) if a != b]


def main():
    machine = load(BUILDS[0], {INIT: "speex", DESTROY: "speex"})
    size, offsets = listing(machine)
    print(f"Listing requests {size:#x} bytes and releases slots {[hex(x) for x in offsets]}")
    with tempfile.TemporaryDirectory() as folder:
        for epic in (False, True):
            amount, slots, comb = upstream(Path(folder), epic)
            changed = differences(slots, offsets)
            label = "EPIC_48K" if epic else "default"
            print(f"{label} requests {amount:#x} bytes, comb_mem at {comb:#x}, "
                  f"differing release slots = {len(changed)}")
            if epic:
                other_fields = [(i, a, a - 8) for i, a in enumerate(slots) if a not in (0, comb)]
                if size != amount or changed != other_fields:
                    raise AssertionError("recheck the EPIC_48K layout")
            elif size - amount != 8 or changed != [(slots.index(comb), comb, comb + 8)]:
                raise AssertionError("recheck the default decoder layout")


if __name__ == "__main__":
    main()
