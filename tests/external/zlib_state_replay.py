"""Check two consecutive reads on one live MiniZip reader, outside inventory counts.

    python3 tests/external/zlib_state_replay.py --cases 16 --seed 257

The second call receives exactly the first call's reader, buffers, file cursor
and nested inflater. The native reference independently replays the first
request before producing its second snapshot. Check both snapshots at the
join so a fresh state cannot accidentally substitute for the live reader.
"""
import argparse
import ctypes as ct
import random
import tempfile
from pathlib import Path

from listings import callback_pages, load
from differential.harness import HEAP
from tools.external.source_traces import BUILDS
from zlib_extra import check_result
import zlib_state as state
import zlib_state_archive as archive
import zlib_state_stream as streams


def reference(ref, index, fixture, template, consumed, requested):
    content, prefix, directory = fixture
    params = (archive.Word * 12)(HEAP, index, len(content), prefix, directory, 1, consumed, requested)
    host = ct.create_string_buffer(template, len(template))
    before, after = (ct.create_string_buffer(archive.SPACE) for _ in range(2))
    log = (archive.Word * 64)()
    value = ref.zip_case(3, host, before, after, content, params, log)
    if value <= 0:
        raise AssertionError(f"expected a nonempty reference read, got {value}")
    events = [tuple(log[j:j + 4]) for j in range(2, 62, 4) if log[j]]
    return before.raw, after.raw, value, log[0], log[1], events


def pair(machine, ref, index, va, i, rng):
    size = (2, 16383, 16384, 16385, 17280, rng.randint(32, 8000))[i % 6]
    payload = rng.randbytes(size)
    if i % 3 == 2:
        payload = (payload[:15] * (size // 15 + 1))[:size]
    encoded = streams.encode(ref, payload, i % 10)
    fixture = archive.archive(rng, i, payload, ref.crc32(0, payload, size), encoded)
    template = bytes(archive.SIZES) + rng.randbytes(archive.SPACE - archive.SIZES)
    split = rng.randint(1, min(size - 1, 512))
    first = reference(ref, index, fixture, template, 0, split)
    second = reference(ref, index, fixture, template, split, size)
    file = archive.MemoryFile(fixture[0], first[3], index)
    inflater = streams.Inflater(ref, file, HEAP + archive.READER + 8, HEAP + archive.BUFFER,
                                HEAP + archive.OUTPUT, HEAP + archive.SPACE)
    file.fakes[streams.INFLATE[index]] = inflater
    current = first[0]
    decoded = bytearray()
    try:
        for requested, (before, after, expected, start, end, events) in ((split, first), (size, second)):
            if current != before or file.cursor != start:
                raise AssertionError(f"{va} pair {i}: reader state diverged between calls")
            file.events.clear()
            value, buffers, writes, _ = machine.call(
                int(va, 16), [current, HEAP + archive.OUTPUT, requested], "int", fakes=file.fakes)
            got = value, buffers, writes, file.events
            check_result(va, "unzReadCurrentFile continuation", i, got, expected, after, events)
            if file.cursor != end:
                raise AssertionError(f"{va} pair {i}: cursor {file.cursor} vs {end}")
            current = buffers[0]
            decoded.extend(current[archive.OUTPUT:archive.OUTPUT + value])
    finally:
        inflater.close()
    if decoded != payload:
        raise AssertionError(f"{va} pair {i}: output differs from original member")
    return len(encoded) > 16384


def compare(ref, count, seed):
    for index, build in enumerate(BUILDS):
        va = archive.ROUTINES["unzReadCurrentFile"][index]
        selected = {va: "zlib"}
        if index == 0:
            selected[state.CRC] = "zlib"
        machine = load(build, selected)
        if index == 0:
            callback_pages(machine, [state.CRC_TABLE, state.CRC_TABLE + 1023])
            machine.poke(state.CRC_TABLE, ct.string_at(ref.get_crc_table(), 1024))
        archive.setup(machine, index)
        rng = random.Random(seed)
        refills = sum(pair(machine, ref, index, va, i, rng) for i in range(count))
        print(f"{build} {va}: {count} read pairs, {refills} crossed the 16 KiB input boundary")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cases", type=int, default=16)
    parser.add_argument("--seed", type=int, default=257)
    args = parser.parse_args()
    if args.cases < 1:
        parser.error("--cases must be positive")
    with tempfile.TemporaryDirectory() as tmp:
        compare(state.compile_reference(Path(tmp)), args.cases, args.seed)
