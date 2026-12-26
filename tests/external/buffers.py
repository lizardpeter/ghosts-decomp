"""FLAC allocation, no-op resize and first/second allocation failure paths."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from listings import ROOT, callback_pages
from differential.harness import HEAP
from metadata import SET
from readers import IMPORTS, Word
from residual import ENSURE

ARRAY = ("1406D17C0", "140658110")
REALLOC = (0x1407AC840, 0x1406A6B12)


def entries(index):
    return [(ARRAY[index], "FLAC__memory_alloc_aligned_int32_array"),
            (ENSURE[index], "FLAC__format_entropy_coding_method_partitioned_rice_contents_ensure_size")]


def compile_reference(out):
    lib = ROOT / "external/flac-1.2.1"
    src = lib / "src/libFLAC"
    path = out / "buffers.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-std=gnu99", "-fgnu89-inline", '-DVERSION="1.2.1"',
                    "-DNDEBUG", "-DFLAC__NO_ASM", "-I", lib / "include", "-I", src / "include",
                    "-O2", "-fno-strict-aliasing", "-Wl,--wrap=malloc,--wrap=realloc,--wrap=free,-z,defs",
                    Path(__file__).with_name("buffers_reference.c"), src / "memory.c",
                    src / "format.c", src / "bitmath.c", "-o", path, "-lm"], check=True)
    fn = ct.CDLL(str(path)).buffers_reference
    fn.argtypes = [ct.c_void_p, Word, ct.c_uint, ct.c_uint, ct.c_uint, ct.POINTER(Word)]
    fn.restype = ct.c_int
    return fn


def compare(machine, ref, count, rng, index):
    malloc, _, free = IMPORTS[index]
    realloc, clear = REALLOC[index], SET[index]
    observe = {malloc: "q", free: "q", realloc: "qq"}
    callback_pages(machine, [*observe, clear])
    for resize, (va, name) in enumerate(entries(index)):
        for i in range(count):
            data = bytearray(b"\xa5" * 8384)
            old = HEAP + 16384 if (i // 3) % 2 else 0
            if resize:
                capacity = rng.randint(1, 10) if old else 0
                struct.pack_into("<QQI", data, 0, old, old + 4096 if old else 0, capacity)
                size = rng.randint(1, 10)
                args = [data, size]
            else:
                struct.pack_into("<QQ", data, 0, old, old)
                size = rng.randint(1, 1024)
                args = [size, HEAP, HEAP + 8, data]
            failure = i % 3
            host = ct.create_string_buffer(bytes(data), len(data))
            log = (Word * 10)()
            result = ref(host, HEAP, resize, size, failure, log)
            trace = []
            pos = 0
            while log[pos]:
                target = (malloc, free, realloc)[log[pos] - 1]
                end = pos + 1 + len(observe[target])
                trace.append((target, *log[pos + 1:end]))
                pos = end
            slots = iter([0 if failure == n else HEAP + 128 + (n - 1) * 4096 for n in (1, 2)])
            fakes = {malloc: lambda mu: next(slots), free: lambda mu: None,
                     realloc: lambda mu: next(slots), clear: machine._memset}
            got = machine.call(int(va, 16), args, "int", fakes=fakes, observe=observe)
            if got != (result, [host.raw], {}, trace):
                raise AssertionError(f"{va} {name} case {i}: {got[0]} vs {result}, {got[3]} vs {trace}")
        print(f"{va} {name}: {count} cases", flush=True)
