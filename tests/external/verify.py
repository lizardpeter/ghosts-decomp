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
from collections import Counter
from collections.abc import Callable, Iterable
from dataclasses import dataclass
from pathlib import Path

from listings import ROOT, load, map_bodies, read_bodies
import deflate
import flac
import inflate
import output
import jpeg_images
import speex_state
import decoder
import jpeg_io
import zlib_state
import buffers
import frames
import headers
import subframes
import zlib_extra
import residual
import speex_extra
import metadata
import jpeg_blocks
import jpeg
import packets
import modes
import readers
import refill
import speex_bits
import speex_filters
import streams
import words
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


@dataclass(frozen=True)
class Suite:
    library: str
    entries: Callable[[int], Iterable[tuple[str, str]]]
    compile: Callable[[Path], object]
    run: Callable
    dependencies: Callable[[int], dict[str, str]] | None = None


def pairs(routines, index, prefix=""):
    return [(pair[index], prefix + name) for name, pair in routines.items()]


def mp(routines, index, prefix=""):
    return [] if index else [(va, prefix + name) for va, name in routines.items()]


SUITES = {
    "image": Suite("stb_image", lambda i: mp({**ROWS, IDCT: "idct_block"}, i), compile_reference,
                   lambda m, ref, n, rng, i: images(m, ref, n, rng)),
    "bits": Suite("speex", lambda i: mp(speex_bits.FUNCTIONS, i, "speex_bits_"), speex_bits.compile_reference,
                  lambda m, ref, n, rng, i: speex_bits.compare(m, ref, n, rng, invoke)),
    "filters": Suite("speex", lambda i: mp(speex_filters.FUNCTIONS, i), speex_bits.compile_reference,
                     lambda m, ref, n, rng, i: speex_filters.compare(m, ref, n, rng, invoke)),
    "flac": Suite("flac", lambda i: pairs(flac.ROUTINES, i, "FLAC__"), flac.compile_reference,
                  lambda m, ref, n, rng, i: flac.compare(m, ref, n, rng, invoke, i)),
    "zlib": Suite("zlib", lambda i: pairs({**deflate.BLOCKS, "adler32": deflate.ADLER}, i),
                  deflate.compile_reference, lambda m, ref, n, rng, i: deflate.compare(m, ref, n, rng, invoke, i)),
    "inflate": Suite("zlib", inflate.entries, inflate.compile_reference, inflate.compare),
    "readers": Suite("flac", lambda i: [(r[i + 1], "FLAC__" + k) for k, r in readers.ROUTINES.items()],
                     readers.compile_reference, readers.compare),
    "words": Suite("flac", lambda i: pairs(words.ROUTINES, i), words.compile_reference,
                   lambda m, ref, n, rng, i: words.compare(m, ref, n, rng, invoke, i), words.selected),
    "modes": Suite("speex", modes.entries, modes.compile_reference, modes.compare),
    "packets": Suite("speex", packets.entries, packets.compile_reference, packets.compare,
                     lambda i: {"1407969B0": "speex", "140796C90": "speex"}),
    "jpeg": Suite("stb_image", jpeg.entries, jpeg.compile_reference, jpeg.compare),
    "jpeg_blocks": Suite("stb_image", jpeg_blocks.entries, jpeg_blocks.compile_reference, jpeg_blocks.compare, jpeg_blocks.dependencies),
    "metadata": Suite("flac", metadata.entries, metadata.compile_reference, metadata.compare, metadata.dependencies),
    "speex_extra": Suite("speex", speex_extra.entries, speex_extra.compile_reference, speex_extra.compare, speex_extra.dependencies),
    "residual": Suite("flac", residual.entries, residual.compile_reference, residual.compare, residual.dependencies),
    "zlib_extra": Suite("zlib", zlib_extra.entries, zlib_extra.compile_reference, zlib_extra.compare, zlib_extra.dependencies),
    "subframes": Suite("flac", subframes.entries, subframes.compile_reference, subframes.compare, subframes.dependencies),
    "headers": Suite("flac", headers.entries, headers.compile_reference, headers.compare, headers.dependencies),
    "frames": Suite("flac", frames.entries, frames.compile_reference, frames.compare, frames.dependencies),
    "buffers": Suite("flac", buffers.entries, buffers.compile_reference, buffers.compare),
    "zlib_state": Suite("zlib", zlib_state.entries, zlib_state.compile_reference, zlib_state.compare, zlib_state.dependencies),
    "jpeg_io": Suite("stb_image", jpeg_io.entries, jpeg_io.compile_reference, jpeg_io.compare),
    "decoder": Suite("flac", decoder.entries, decoder.compile_reference, decoder.compare, decoder.dependencies),
    "speex_state": Suite("speex", speex_state.entries, speex_state.compile_reference, speex_state.compare, speex_state.dependencies),
    "jpeg_images": Suite("stb_image", jpeg_images.entries, jpeg_images.compile_reference, jpeg_images.compare, jpeg_images.dependencies),
    "output": Suite("zlib", output.entries, output.compile_reference, output.compare),
    "streams": Suite("zlib", streams.entries, streams.compile_reference, streams.compare, streams.selected),
    "refill": Suite("flac", lambda i: [(refill.REFILL[i], "bitreader_read_from_client_")],
                    flac.compile_reference, refill.compare),
}


def check_records():
    """Require a unique test at every recorded address in the stated library and suite."""
    tested = samples.cases()
    expected = {}
    for index, build in enumerate(BUILDS):
        for key, suite in SUITES.items():
            for va, name in suite.entries(index):
                if (build, va) in expected:
                    raise ValueError(f"duplicate test for {build} {va}")
                expected[build, va] = key, suite.library, name
    recorded = {key: (row["suite"], row["library"], row["name"]) for key, row in tested.items()}
    if expected != recorded:
        raise ValueError(f"test and record disagree: {sorted(expected.items() ^ recorded.items())}")
    lines = (ROOT / "records/library.tsv").read_text().splitlines()
    if samples.overlay(lines, tested) != lines:
        raise ValueError("library names are stale. Run tools/external/samples.py --write")


def check_calls(suite, entries, calls, count):
    expected = Counter({va: count for va, _ in entries})
    if calls != expected:
        raise ValueError(f"{suite}: missing calls {expected - calls}, unexpected calls {calls - expected}")


def run(out, suites, count, seed):
    results = ["build\tva\tlibrary\tsuite\tname\tcases\tseed"]
    compiled = {}
    for index, build in enumerate(BUILDS):
        active, selected = {}, {}
        for key, suite in SUITES.items():
            if key not in suites:
                continue
            entries = list(suite.entries(index))
            if not entries:
                continue
            needed = {va: suite.library for va, _ in entries}
            if suite.dependencies:
                needed.update(suite.dependencies(index))
            for va, library in needed.items():
                if selected.setdefault(va, library) != library:
                    raise ValueError(f"{build} {va}: inconsistent library dependencies")
            active[key] = entries, needed
        if not selected:
            continue
        bodies = read_bodies(build, selected)
        for key, (entries, needed) in active.items():
            suite = SUITES[key]
            if suite.compile not in compiled:
                compiled[suite.compile] = suite.compile(out)
            machine = map_bodies(bodies, needed)
            suite.run(machine, compiled[suite.compile], count, random.Random(seed), index)
            check_calls(key, entries, machine.calls, count)
            for va, name in entries:
                results.append(f"{build}\t{va}\t{suite.library}\t{key}\t{name}\t{machine.calls[va]}\t{seed}")
    return "\n".join(results) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cases", type=int, default=128)
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--suite", choices=tuple(SUITES), action="append",
                        help="limit the run to one or more suites (default all)")
    parser.add_argument("--report", type=Path, help="write per-address TSV counts after every comparison passes")
    args = parser.parse_args()
    if args.cases < 1:
        parser.error("--cases must be positive")
    check_records()
    with tempfile.TemporaryDirectory() as tmp:
        report = run(Path(tmp), args.suite or SUITES, args.cases, args.seed)
    if args.report:
        args.report.write_text(report, encoding="utf-8")


if __name__ == "__main__":
    main()
