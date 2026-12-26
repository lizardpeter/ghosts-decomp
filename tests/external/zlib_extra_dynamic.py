"""Check a known difference on valid dynamic Deflate blocks, outside the sample inventory.

    python3 tests/external/zlib_extra_dynamic.py --cases 16 --seed 518

Store frees the bit-length array before allocating the decoder. The vendored
1.1.4 infblock.c allocates the decoder first. Check this exact discrepancy
and require the other events, output, state, scratch buffers and result to
agree. Use distinct allocation slots even when a prior slot has been freed.
"""
import argparse
import random
import tempfile
from pathlib import Path

from listings import callback_pages, load
from differential.harness import HEAP
from inflate import ALLOC, FREE
from output import MEMCPY
from tools.external.source_traces import BUILDS
import zlib_extra as extra
import zlib_extra_decode as decoder


def store_order(events, result):
    # A partially drained output window can keep the decoder live until
    # another call. A completed stream must have released it.
    expected = [ALLOC, ALLOC, FREE, ALLOC, FREE, ALLOC, FREE]
    if result == 1 or len(events) == 8:
        expected.append(FREE)
    if [event[0] for event in events] != expected:
        raise AssertionError(f"unexpected upstream dynamic sequence {events}")
    opaque = events[0][1]
    if events[5] != (ALLOC, opaque, 1, 48) or events[6] != (FREE, opaque, HEAP + decoder.WORK):
        raise AssertionError(f"expected decoder allocation and bit-length release, got {events[5:7]}")
    return [*events[:5], events[6], events[5], *events[7:]]


def compare(ref, count, seed):
    for index, build in enumerate(BUILDS):
        copies = (index, index + 2)
        selected = {group[j]: "zlib" for group in (extra.TREES | decoder.ROUTINES).values()
                    for j in copies if group[j]}
        machine = load(build, selected | decoder.dependencies(index))
        callback_pages(machine, [ALLOC, FREE, MEMCPY[index]])
        for j in copies:
            extra.load_tables(machine, ref, j)
        host_tables = decoder.load_constants(machine, ref, index, extra.FIXED)
        for j in copies:
            va = decoder.ROUTINES["inflate_blocks"][j]
            rng = random.Random(seed)
            for i in range(count):
                got, value, expected, events = decoder.compare(
                    machine, ref, rng, va, "inflate_blocks", i, j, extra.FIXED[j], host_tables, dynamic=True)
                extra.check_result(va, "dynamic block", i, got, value, expected, store_order(events, value))
            print(f"{build} {va}: {count} dynamic blocks, bit lengths released before code allocation")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cases", type=int, default=16)
    parser.add_argument("--seed", type=int, default=518)
    args = parser.parse_args()
    if args.cases < 1:
        parser.error("--cases must be positive")
    with tempfile.TemporaryDirectory() as tmp:
        compare(extra.compile_reference(Path(tmp)), args.cases, args.seed)
