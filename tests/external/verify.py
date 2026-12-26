#!/usr/bin/env python3
"""Compare selected Store library routines with the pinned upstream C, without any game images.

    python3 tests/external/verify.py
"""
import argparse
import ctypes as ct
import random
import struct
import subprocess
import tempfile
from pathlib import Path

from listings import ROOT, load
import deflate
import flac
import inflate
import readers
import speex_bits
import speex_filters
import words
import streams
from differential.harness import HEAP
from tools.external.source_traces import BUILDS
from tools.external import samples

HERE = Path(__file__).resolve().parent
ROWS = {"140699890": "resample_row_1", "1406998E0": "resample_row_h_2",
        "1406999D0": "resample_row_hv_2", "140699A90": "resample_row_v_2"}
IDCT = "140697CC0"


def compile_reference(out):
    external = ROOT / "external"
    path = out / "reference.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-I", external / "stb_image-1.33",
                    HERE / "reference.c", "-o", path, "-lm"], check=True)
    ref = ct.CDLL(str(path))
    ref.resample.argtypes = [ct.c_int, ct.c_void_p, ct.c_void_p, ct.c_void_p, ct.c_int]
    ref.resample.restype = ct.c_int
    ref.idct.argtypes = [ct.c_void_p, ct.c_int, ct.c_void_p, ct.c_void_p]
    ref.idct.restype = None
    return ref


def invoke(machine, va, args, ret, expected, label):
    value, buffers, writes, _ = machine.call(int(va, 16), args, ret)
    if (value, buffers) != expected or writes:
        raise AssertionError(f"{va} {label}: value {value}, expected {expected[0]}, "
                             f"changed buffers {[i for i, (a,b) in enumerate(zip(buffers, expected[1])) if a != b]}, "
                             f"unexpected global writes {len(writes)}")


def images(machine, ref, count, rng):
    for kind, (va, name) in enumerate(ROWS.items()):
        for i in range(count):
            width = i + 1 if i < 16 else rng.randint(1, 127)
            # The vertical resampler has a separate SIMD path for >=16 pixels.
            # Exercise the scalar path without supplying an artificial CPU dispatch flag.
            if kind == 3:
                width = 1 + i % 15
            near = rng.randbytes(width)
            far = rng.randbytes(width)
            if i % 11 == 0:
                near, far = bytes(width), b"\xff" * width
            output = rng.randbytes(width * 2 + 16)
            dest = ct.create_string_buffer(output, len(output))
            which = ref.resample(kind, dest, near, far, width)
            args = [output, near, far, width, 1 if kind in (0, 3) else 2]
            invoke(machine, va, args, "int64", (HEAP + 4096 * which, [dest.raw, near, far]), f"{name} case {i}")
        print(f"{va} {name}: {count} cases", flush=True)
    for i in range(count):
        stride = rng.randint(8, 48)
        output = rng.randbytes(stride * 8 + 16)
        coeff = [rng.randint(-50, 50) for _ in range(64)]
        if i % 3 == 0:
            coeff[1:] = [0] * 63
        data = struct.pack("<64h", *coeff)
        quant = bytes(rng.randint(1, 16) for _ in range(64))
        dest = ct.create_string_buffer(output, len(output))
        ref.idct(dest, stride, data, quant)
        invoke(machine, IDCT, [output, stride, data, quant], "void",
               (None, [dest.raw, data, quant]), f"idct_block case {i}")
    print(f"{IDCT} idct_block: {count} cases", flush=True)


def check_records():
    """Each upstream test in the record must run at the stated address in the default suite."""
    tested = samples.cases()
    expected = {}
    for va, name in {**ROWS, IDCT: "idct_block"}.items():
        expected[BUILDS[0], va] = "image", name
    for va, name in speex_bits.FUNCTIONS.items():
        expected[BUILDS[0], va] = "bits", "speex_bits_" + name
    for va, name in speex_filters.FUNCTIONS.items():
        expected[BUILDS[0], va] = "filters", name
    for name, pair in flac.ROUTINES.items():
        for build, va in zip(BUILDS, pair, strict=True):
            expected[build, va] = "flac", "FLAC__" + name
    for name, pair in {**deflate.BLOCKS, "adler32": deflate.ADLER}.items():
        for build, va in zip(BUILDS, pair, strict=True):
            expected[build, va] = "zlib", name
    for index, build in enumerate(BUILDS):
        for va, name in inflate.entries(index):
            expected[build, va] = "inflate", name
    for name, (_, *pair) in readers.ROUTINES.items():
        for build, va in zip(BUILDS, pair, strict=True):
            expected[build, va] = "readers", "FLAC__" + name
    for name, pair in words.ROUTINES.items():
        for build, va in zip(BUILDS, pair, strict=True):
            expected[build, va] = "words", name
    for index, build in enumerate(BUILDS):
        for va, name in streams.entries(index):
            expected[build, va] = "streams", name
    recorded = {key: (row["suite"], row["name"]) for key, row in tested.items()}
    if expected != recorded:
        raise ValueError(f"test and record disagree: {sorted(expected.items() ^ recorded.items())}")
    lines = (ROOT / "records/library.tsv").read_text().splitlines()
    if samples.overlay(lines, tested) != lines:
        raise ValueError("library names are stale. Run tools/external/samples.py --write")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cases", type=int, default=128)
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--suite", choices=("image", "bits", "filters", "flac", "zlib", "inflate", "readers", "words", "streams"), action="append",
                        help="limit the run to one or more suites (default all)")
    args = parser.parse_args()
    if args.cases < 1:
        parser.error("--cases must be positive")
    check_records()
    suites = args.suite or ("image", "bits", "filters", "flac", "zlib", "inflate", "readers", "words", "streams")
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        image = compile_reference(out) if "image" in suites else None
        speex = speex_bits.compile_reference(out) if {"bits", "filters"}.intersection(suites) else None
        decoder = flac.compile_reference(out) if "flac" in suites else None
        zlib = deflate.compile_reference(out) if "zlib" in suites else None
        inflater = inflate.compile_reference(out) if "inflate" in suites else None
        reader = readers.compile_reference(out) if "readers" in suites else None
        word = words.compile_reference(out) if "words" in suites else None
        stream = streams.compile_reference(out) if "streams" in suites else None
        for index, build in enumerate(BUILDS):
            selected = {}
            if index == 0 and image:
                selected.update({va: "stb_image" for va in [*ROWS, IDCT]})
            if index == 0 and speex:
                selected.update({va: "speex" for va in speex_bits.FUNCTIONS | speex_filters.FUNCTIONS})
            if decoder:
                selected.update({pair[index]: "flac" for pair in flac.ROUTINES.values()})
            if zlib:
                selected.update({pair[index]: "zlib" for pair in [*deflate.BLOCKS.values(), deflate.ADLER]})
            if inflater:
                selected.update({va: "zlib" for va, _ in inflate.entries(index)})
            if reader:
                selected.update({row[index + 1]: "flac" for row in readers.ROUTINES.values()})
            if word:
                selected.update(words.selected(index))
            if stream:
                selected.update(streams.selected(index))
            if not selected:
                continue
            machine = load(build, selected)
            if index == 0 and image:
                images(machine, image, args.cases, random.Random(args.seed))
            if index == 0 and "bits" in suites:
                speex_bits.compare(machine, speex, args.cases, random.Random(args.seed), invoke)
            if index == 0 and "filters" in suites:
                speex_filters.compare(machine, speex, args.cases, random.Random(args.seed), invoke)
            if decoder:
                flac.compare(machine, decoder, args.cases, random.Random(args.seed), invoke, index)
            if zlib:
                deflate.compare(machine, zlib, args.cases, random.Random(args.seed), invoke, index)
            if inflater:
                inflate.compare(machine, inflater, args.cases, random.Random(args.seed), index)
            if reader:
                readers.compare(machine, reader, args.cases, random.Random(args.seed), index)
            if word:
                words.compare(machine, word, args.cases, random.Random(args.seed), invoke, index)
            if stream:
                streams.compare(machine, stream, args.cases, random.Random(args.seed), index)


if __name__ == "__main__":
    main()
