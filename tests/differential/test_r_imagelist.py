"""Differential cases for the "imagelist" command against the Store build: R_ImageList_f (gfx_d3d/r_image.cpp).

cmd_args has a random nesting level whose argument count is 1, 2 or 3 and whose first argument is "all" in some
case or something else. DB_EnumXAssets_FastFile is faked: it records its type, callback and flag and appends a
random number of GfxImages (up to the list's 0x2000 entries; R_AddImageToList has no bound, so more would overrun it in both) to the list it is given, as R_AddImageToList would.
Some of g_imageProgs have a map type, so "all" adds them. The sort (sub_14062A800) is faked: it records its count, the
distance between its first and last pointers and its predicate, then orders the list by cardMemory.platform[0] as
imagesort would (stable), so the descriptions read afterwards follow the sorted order. Each image's base map is a COM
model resource or NULL and its map type 1D, 2D, 3D, cube, array or another value; the GetDesc calls are compared.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
RES = "ID3D11Resource"
IMAGE_SIZE, MAP_TYPE, CARD_MEMORY = 0x68, 0x1C, 0x24
PROG_COUNT, LIST_MAX = 0x19E, 0x2000
NESTING, ARGC, ARGV = 0x00, 0x44, 0x68

M = {}


def _rec_enum(mu):
    lst = mu.reg_read(UC_X86_REG_R8)
    M["m"].observed.append(("DB_EnumXAssets_FastFile", mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF,
                            mu.reg_read(UC_X86_REG_RDX), mu.reg_read(UC_X86_REG_R9) & 0xFF))
    count = struct.unpack("<I", bytes(mu.mem_read(lst, 4)))[0]
    for image in M["images"]:
        mu.mem_write(lst + 8 + 8 * count, struct.pack("<Q", image))
        count += 1
    mu.mem_write(lst, struct.pack("<I", count))
    return 0


def _rec_sort(mu):
    first, last = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX)
    count = mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF
    M["m"].observed.append(("sub_14062A800", (last - first) & 0xFFFFFFFFFFFFFFFF, count, mu.reg_read(UC_X86_REG_R9)))
    n = (last - first) // 8
    images = list(struct.unpack(f"<{n}Q", bytes(mu.mem_read(first, 8 * n))))
    images.sort(key=lambda p: struct.unpack("<i", bytes(mu.mem_read(p + CARD_MEMORY, 4)))[0])
    mu.mem_write(first, struct.pack(f"<{n}Q", *images))
    return 0


def _image(r, resource):
    data = bytearray(r.getrandbits(8) for _ in range(IMAGE_SIZE))
    struct.pack_into("<Q", data, 0, resource)
    data[MAP_TYPE] = r.choice([2, 3, 3, 4, 5, 6, 0, 7])
    struct.pack_into("<i", data, CARD_MEMORY, r.choice([0, 0x1000, r.getrandbits(31), -r.getrandbits(20)]))
    return data


def _input(r):
    nesting = r.randrange(8)
    argc = r.choice([1, 2, 2, 2, 3])
    arg = r.choice([b"all", b"ALL", b"All", b"al", b"allx", b"", b"images"])
    loaded = r.choice([0, 1, 3, 12, r.randrange(40), r.choice([LIST_MAX - 5, LIST_MAX - 1, LIST_MAX])])
    dense = loaded > 100  # past a hundred images: plain ones, so the case stays small
    progs = {i: r.choice([3, 4, 5, 2]) for i in r.sample(range(PROG_COUNT), r.choice([0, 1, 4, 20]))}
    prog_resources = {i for i in progs if r.random() < 0.7}
    seeds = [r.getrandbits(32) for _ in range(min(loaded, 64))]

    def setup(w):
        M["m"] = w.m
        model = ComModel({(RES, 10 * 8): ""}, {})
        model.install(w.m)
        images = []
        for i in range(loaded):
            ir = random.Random(seeds[i % len(seeds)] + i)
            resource = model.new(RES) if not dense and ir.random() < 0.8 else 0
            images.append(w.alloc(bytes(_image(ir, resource))) if not dense or i < 64 else images[i % 64])
        M["images"] = images
        progs_va = va("g_imageProgs")
        for i, map_type in progs.items():
            w.write(progs_va + i * IMAGE_SIZE + MAP_TYPE, bytes([map_type]))
            if i in prog_resources:
                w.u64(progs_va + i * IMAGE_SIZE, model.new(RES))
            w.u32(progs_va + i * IMAGE_SIZE + CARD_MEMORY, (i * 0x9E3779B1) & 0x7FFFFFFF)
        args = va("cmd_args")
        argv = w.alloc(struct.pack("<3Q", w.cstr(b"imagelist"), w.cstr(arg), w.cstr(b"x")))
        w.u32(args + NESTING, nesting)
        w.u32(args + ARGC + 4 * nesting, argc)
        w.u64(args + ARGV + 8 * nesting, argv)
    return {"args": [], "setup": setup}


def case(symbol, seed, make, n, ret="void", fakes=None):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": fakes or {}, "inputs": [make(r) for _ in range(n)]}


CASES = [
    case("?R_ImageList_f@@YAXXZ", 0xBED0, _input, 150,
         fakes={"?DB_EnumXAssets_FastFile@@YAXW4XAssetType@@P6AXTXAssetHeader@@PEAX@ZPEBX_N@Z": _rec_enum,
                "?sub_14062A800@@YAXPEAPEAUGfxImage@@0HP6A_NPEAU1@1@Z@Z": _rec_sort}),
]
