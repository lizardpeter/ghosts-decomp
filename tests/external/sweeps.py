#!/usr/bin/env python3
"""Finite input sweeps for tightly bounded upstream primitives. Run separately from smoke tests."""
import argparse
import ctypes as ct
import tempfile
from pathlib import Path

from verify import BUILDS, HEAP, ROWS, check_records, compile_reference, deflate, invoke, load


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
            print(f"{va} {name}: {count} bit buffer cases", flush=True)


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
        print(f"{va} {name}: 65536 pixel pairs", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--suite", choices=("pixels", "bit_buffers"), action="append")
    args = parser.parse_args()
    check_records()
    with tempfile.TemporaryDirectory() as tmp:
        for suite in args.suite or ("pixels", "bit_buffers"):
            {"pixels": pixels, "bit_buffers": bit_buffers}[suite](Path(tmp))
