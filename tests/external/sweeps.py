#!/usr/bin/env python3
"""Finite input sweeps for tightly bounded upstream primitives. Run separately from smoke tests."""
import argparse
import ctypes as ct
import random
import tempfile
from pathlib import Path

from verify import BUILDS, HEAP, ROWS, check_calls, check_records, compile_reference, deflate, flac, invoke, load


def bit_buffers(out):
    ref = deflate.compile_reference(out)
    names = ("bi_flush", "bi_windup", "_tr_stored_block")
    for index, build in enumerate(BUILDS):
        machine = load(build, {deflate.BLOCKS[name][index]: "zlib" for name in names})
        for name in names:
            va = deflate.BLOCKS[name][index]
            count = 0
            for final in range(2 if name == "_tr_stored_block" else 1):
                for valid in range(17):
                    for bits in range(1 << valid):
                        state = bytearray(b"\xa5" * 0x1720)
                        block = bytes(range(32))
                        deflate.block_case(machine, ref, invoke, va, name, count, state, 7, valid,
                                           bits, block, 16, final, b"\x5a" * 64)
                        count += 1
            expected = 131071 * (2 if name == "_tr_stored_block" else 1)
            yield completed(machine, build, va, name, expected, "bit buffers")


def pixels(out):
    ref = compile_reference(out)
    machine = load(BUILDS[0], {va: "stb_image" for va in ROWS})
    for kind, (va, name) in enumerate(ROWS.items()):
        if not kind:
            continue
        # Horizontal uses two neighboring samples. Vertical and combined
        # filters receive one near and one far sample in a one-pixel row.
        for pair in range(65536):
            raw = pair.to_bytes(2, "big")
            near, far = (raw, b"\x5a\xa5") if kind == 1 else (raw[:1], raw[1:])
            output = b"\xa5" * 20
            dest = ct.create_string_buffer(output, len(output))
            which = ref.resample(kind, dest, near, far, len(near))
            args = [output, near, far, len(near), 1 if kind == 3 else 2]
            invoke(machine, va, args, "int64", (HEAP + 4096 * which, [dest.raw, near, far]),
                   f"{name} pair {raw.hex()}")
        yield completed(machine, BUILDS[0], va, name, 65536, "pixel pairs")


def completed(machine, build, va, name, count, domain):
    check_calls(domain, [(va, name)], machine.calls, count)
    machine.calls.clear()
    print(f"{va} {name}: {count} {domain}", flush=True)
    return f"{build}\t{va}\t{name}\t{domain}\t{count}"


def utf8(out):
    ref = flac.compile_reference(out)
    names = ("bitreader_read_utf8_uint32", "bitreader_read_utf8_uint64")
    for index, build in enumerate(BUILDS):
        selected = {flac.ROUTINES[name][index]: "flac" for name in (*names, "bitreader_read_raw_uint32")}
        machine = load(build, selected)
        for name in names:
            va = flac.ROUTINES[name][index]
            fn = getattr(ref, "FLAC__" + name)
            rng = random.Random(0)
            for codepoint in range(0x10000):
                if 0xd800 <= codepoint < 0xe000:
                    continue
                args, expected = flac.read_word(name, fn, codepoint, rng, scalar_value=codepoint)
                # In addition to comparing the two decoders, check the round trip.
                width = 8 if name.endswith("64") else 4
                decoded = int.from_bytes(expected[1][1][:width], "little")
                if expected[0] != 1 or decoded != codepoint:
                    raise AssertionError(f"upstream failed round trip for U+{codepoint:04X}")
                invoke(machine, va, args, "int", expected, f"{name} U+{codepoint:04X}")
            yield completed(machine, build, va, "FLAC__" + name, 63488, "UTF-8 scalars")


SWEEPS = {"pixels": pixels, "bit_buffers": bit_buffers, "utf8": utf8}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--suite", choices=tuple(SWEEPS), action="append")
    parser.add_argument("--report", type=Path, help="write per-address TSV counts after all sweeps pass")
    args = parser.parse_args()
    check_records()
    results = ["build\tva\tname\tdomain\tcases"]
    with tempfile.TemporaryDirectory() as tmp:
        for suite in dict.fromkeys(args.suite or SWEEPS):
            results.extend(SWEEPS[suite](Path(tmp)))
    if args.report:
        args.report.write_text("\n".join(results) + "\n", encoding="utf-8")
