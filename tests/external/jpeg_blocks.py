"""Compare JPEG coefficient decoding and single-component 8x8 scan processing."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from unicorn import UC_PROT_READ

from listings import ROOT
from differential.harness import HEAP

BLOCK, SCAN = "140696B70", "1406987B0"
START = 0x3800
DEST = 0x3900


def entries(index):
    return [] if index else [(BLOCK, "decode_block"), (SCAN, "parse_entropy_coded_data")]


def dependencies(index):
    return {va: "stb_image" for va in ("140697BE0", "140697CC0")}


def compile_reference(out):
    path = out / "blocks.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fwrapv", "-fno-strict-aliasing",
                    "-I", ROOT / "external/stb_image-1.33", Path(__file__).with_name("jpeg_reference.c"),
                    "-o", path, "-lm"], check=True)
    ref = ct.CDLL(str(path))
    ref.jpeg_reference.argtypes = [ct.c_int, ct.c_void_p, ct.c_int, ct.c_uint64]
    ref.jpeg_reference.restype = ct.c_int
    ref.jpeg_tables.argtypes = [ct.c_void_p, ct.c_void_p]
    ref.jpeg_tables.restype = None
    return ref


def prepare(machine, ref):
    table = ct.create_string_buffer(159)
    template = ct.create_string_buffer(DEST + 144)
    ref.jpeg_tables(template, table)
    machine.mu.mem_map(0x140BDA000, 4096, UC_PROT_READ)
    machine.poke(0x140BDA330, table.raw)
    data = bytearray(template.raw)
    data[0x3770] = 255
    struct.pack_into("<I", data, 0x3778, 1)
    struct.pack_into("<I", data, 8, 1)
    struct.pack_into("<4I", data, 0x3664, 8, 8, 8, 8)
    struct.pack_into("<Q", data, 0x3678, HEAP + DEST)
    data[0x3530:0x3570] = bytes([1]) * 64
    data[DEST:] = b"\x5a" * 144
    return data


def symbol(value):
    width = abs(value).bit_length()
    magnitude = value if value >= 0 else value + (1 << width) - 1
    return (width << width) | magnitude, width + 4


def packet(dc, ac):
    bits, length = symbol(dc)
    if ac:
        extra, size = symbol(ac)
        bits = (bits << size) | extra
        length += size
    bits <<= 4  # end of block
    length += 4
    padding = -length % 8
    bits = (bits << padding) | ((1 << padding) - 1)
    return bits.to_bytes((length + 7) // 8, "big").replace(b"\xff", b"\xff\x00") + b"\xff\xd9"


def check(machine, ref, data, va, dc, ac):
    payload = packet(dc, ac)
    data[START:START + len(payload)] = payload
    struct.pack_into("<QQ", data, 0xa0, HEAP + START, HEAP + START + len(payload))
    host = ct.create_string_buffer(bytes(data), len(data))
    value = ref.jpeg_reference(9 if va == BLOCK else 10, host, 0, HEAP)
    if value != 1:
        raise AssertionError(f"upstream rejected {dc}, {ac}")
    if va == BLOCK and struct.unpack_from("<hh", host, DEST) != (dc, ac):
        raise AssertionError(f"round trip failed for {dc}, {ac}")
    args = [data]
    if va == BLOCK:
        args.extend([HEAP + DEST, HEAP + 0xb0, HEAP + 0xb0 + 4*1680, 0])
    got = machine.call(int(va, 16), args, "int")
    if got != (value, [host.raw], {}, []):
        diff = [(hex(k), a, b) for k, (a, b) in enumerate(zip(got[1][0], host.raw)) if a != b]
        raise AssertionError(f"{va} ({dc}, {ac}): {got[0]}, {got[2]}, {diff[:10]}")


def compare(machine, ref, count, rng, index):
    data = prepare(machine, ref)
    for va, name in entries(index):
        for i in range(count):
            check(machine, ref, data, va, rng.randint(-1023, 1023), rng.randint(-1023, 1023) if i % 9 else 0)
        print(f"{va} {name}: {count} cases", flush=True)


def sweep(out, which):
    """All pairs in a bounded coefficient domain with a fixed unit quantization table."""
    from verify import BUILDS, check_calls, load

    va, name = entries(0)[which]
    machine = load(BUILDS[0], {**dependencies(0), BLOCK: "stb_image", va: "stb_image"})
    ref = compile_reference(out)
    data = prepare(machine, ref)
    for dc in range(-1024, 1024):
        for ac in range(-1023, 1024):
            check(machine, ref, data, va, dc, ac)
        if dc % 64 == 63:
            print(f"{name}: through DC {dc}, {machine.calls[va]} comparisons", flush=True)
    check_calls(name, [(va, name)], machine.calls, 2048 * 2047)
    return f"{BUILDS[0]}\t{va}\t{name}\tDC and first AC\t{machine.calls[va]}"


if __name__ == "__main__":
    import argparse
    import tempfile
    from verify import check_records

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", choices=("coefficients", "pixels"))
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    check_records()
    with tempfile.TemporaryDirectory() as tmp:
        result = sweep(Path(tmp), int(args.stage == "pixels"))
    if args.report:
        args.report.write_text("build\tva\tname\tdomain\tcases\n" + result + "\n")
