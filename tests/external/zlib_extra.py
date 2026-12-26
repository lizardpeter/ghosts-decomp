"""Compare zlib's table builders with complete, synthetic Huffman alphabets."""
import ctypes as ct
import struct
import subprocess
from pathlib import Path

from listings import ROOT, callback_pages
from differential.harness import HEAP
from inflate import ALLOC, FREE, Word
import zlib_extra_blocks as blocks
import zlib_extra_decode as decoder
import zlib_extra_deflate as encoder

# MP, SP, MP db_, SP db_. SP shares the first two entry points between copies.
TREES = {
    "huft_build": ("14056D9A0", "1404A6620", "140695E90", None),
    "inflate_trees_bits": ("14056DE40", "1404A6AC0", "140696330", None),
    "inflate_trees_dynamic": ("14056DF20", "1404A6BA0", "140696410", "1405C8270"),
    "inflate_trees_fixed": ("14056E0E0", "1404A6D60", "1406965D0", "1405C8430"),
}
# Data references in inflate_trees_dynamic and inflate_trees_fixed respectively.
DYNAMIC = (0x140874EB0, 0x14074FD90, 0x1408AF2B0, 0x1407904C0)
FIXED = (0x140BC7BB0, 0x140A66B10, 0x140BD88D0, 0x140A77FD0)
LENGTHS, WORK, TABLE = 156, 1420, 2572
MANY = 1440


def entries(index):
    for name, pair in encoder.ROUTINES.items():
        yield pair[index], name
    for name, pair in blocks.ROUTINES.items():
        yield pair[index], name
    for name, group in (TREES | decoder.ROUTINES).items():
        yield group[index], name
        if group[index + 2]:
            yield group[index + 2], "db_" + name


def dependencies(index):
    return blocks.dependencies(index) | encoder.dependencies(index) | decoder.dependencies(index)


def compile_reference(out):
    src = ROOT / "external/zlib-1.1.4"
    path = out / "zlib_extra.so"
    here = Path(__file__).parent
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-fno-strict-aliasing", "-ffunction-sections",
                    "-fvisibility=hidden", "-Wl,--gc-sections,-z,defs", "-I", src,
                    "-include", here / "stream_types.h", here / "zlib_extra_reference.c",
                    here / "zlib_extra_trees.c", here / "zlib_extra_deflate.c",
                    src / "adler32.c", src / "zutil.c", here / "zlib_extra_decode.c",
                    src / "infutil.c", src / "inffast.c", src / "infcodes.c", "-o", path],
                   check=True)
    ref = ct.CDLL(str(path))
    ref.table_data.argtypes = [ct.c_uint, ct.c_void_p]
    ref.table_data.restype = ct.c_size_t
    ref.build_tables.argtypes = [ct.c_void_p, ct.c_int, ct.c_uint, ct.c_uint, Word, Word, ct.POINTER(Word)]
    ref.build_tables.restype = ct.c_int
    blocks.configure(ref)
    encoder.configure(ref)
    decoder.configure(ref)
    return ref


def load_tables(machine, ref, copy):
    base = FIXED[copy]
    addresses = [*(DYNAMIC[copy] + 128 * j for j in range(4)), base, base + 4, base + 16, base + 4112]
    buffer = ct.create_string_buffer(4096)
    for i, address in enumerate(addresses):
        size = ref.table_data(i, buffer)
        callback_pages(machine, [address, address + size - 1])
        machine.poke(address, buffer[:size])


def lengths(rng, size, active, limit):
    """Splitting a leaf preserves completeness. Zero entries are unused symbols."""
    depths = [0]
    while len(depths) < active:
        j = rng.choice([j for j, d in enumerate(depths) if d < limit])
        depths[j] += 1
        depths.append(depths[j])
    depths.extend([0] * (size - active))
    rng.shuffle(depths)
    return depths


def table_case(rng, op):
    data = bytearray(rng.randbytes(TABLE) + b"\xff" * (8 * MANY) + rng.randbytes(20))
    struct.pack_into("<QQQ", data, 48, ALLOC, FREE, rng.getrandbits(64))
    nl, nd = 19, 0
    if op == 2:
        nl, nd = rng.randint(257, 286), rng.randint(2, 30)
        # All symbols, including the end-of-block code, have nonzero lengths.
        codes = lengths(rng, nl, nl, 12) + lengths(rng, nd, nd, 9)
        bl, bd = 9, 6
    else:
        codes = lengths(rng, 19, rng.randint(2, 19), 7)
        bl, bd = rng.randint(3, 7), rng.randint(1, 9)
    struct.pack_into("<II", data, 128, bl, bd)
    struct.pack_into("<I", data, 152, rng.randrange(10) if op == 0 else 0)
    struct.pack_into(f"<{len(codes)}I", data, LENGTHS, *codes)
    return data, nl, nd


def check_result(va, name, i, got, value, expected, events):
    result, buffers, writes, observed = got
    if got != (value, [expected], {}, events):
        diff = [j for j, (a, b) in enumerate(zip(buffers[0], expected)) if a != b] if buffers else []
        raise AssertionError(f"{va} {name} case {i}: result {result} vs {value}, "
                             f"events {observed} vs {events}, globals {writes}, byte offsets {diff[:12]}")


def compare_table(machine, ref, rng, va, name, i, copy):
    op = list(TREES).index(name.removeprefix("db_"))
    data, nl, nd = table_case(rng, op)
    host = ct.create_string_buffer(bytes(data), len(data))
    log = (Word * 8)()
    result = ref.build_tables(host, op, nl, nd, HEAP, FIXED[copy], log)
    if result != 0:
        raise AssertionError(f"{name} case {i}: reference tree construction failed ({result})")
    events = []
    if log[0]:
        if (log[0], log[4]) != (1, 2):
            raise AssertionError(f"{name} case {i}: unexpected reference callbacks")
        events = [(ALLOC, *log[1:4]), (FREE, log[5], HEAP + log[6])]
    bl, bd, tl, td, used = (HEAP + offset for offset in (128, 132, 136, 144, 152))
    codes, hp = HEAP + LENGTHS, HEAP + TABLE
    args = ([codes, 19, 19, 0, 0, tl, bl, hp, used, HEAP + WORK],
            [codes, bl, tl, hp, HEAP], [nl, nd, codes, bl, bd, tl, td, hp, HEAP],
            [bl, bd, tl, td, HEAP])[op]
    got = machine.call(int(va, 16), [*args, data], "int", observe={ALLOC: "qii", FREE: "qq"},
                       fakes={ALLOC: lambda mu: HEAP + WORK, FREE: lambda mu: None})
    expected = bytearray(host.raw)
    if got[1]:
        # inflate_huft.word.what uses only two of the union's four bytes.
        # Ignore padding only in written entries (Exop cannot be 255).
        for off in range(TABLE, TABLE + 8 * MANY, 8):
            if expected[off] != 255:
                expected[off + 2:off + 4] = got[1][0][off + 2:off + 4]
    check_result(va, name, i, got, result, expected, events)


def compare(machine, ref, count, rng, index):
    callback_pages(machine, [ALLOC, FREE])
    blocks.load_constants(machine, ref, index)
    encoder.load_constants(machine, ref, index)
    for copy in (index, index + 2):
        load_tables(machine, ref, copy)
    host_tables = decoder.load_constants(machine, ref, index, FIXED)
    for va, name in entries(index):
        copy = index + (2 if name.startswith("db_") else 0)
        for i in range(count):
            if name in encoder.ROUTINES:
                check_result(va, name, i, *encoder.compare(machine, ref, rng, va, name, i, index))
            elif name in blocks.ROUTINES:
                check_result(va, name, i, *blocks.compare(machine, ref, rng, va, name, i, index))
            elif name.removeprefix("db_") in decoder.ROUTINES:
                check_result(va, name, i, *decoder.compare(machine, ref, rng, va, name, i, copy, FIXED[copy], host_tables))
            else:
                compare_table(machine, ref, rng, va, name, i, copy)
        print(f"{va} {name}: {count} cases", flush=True)
