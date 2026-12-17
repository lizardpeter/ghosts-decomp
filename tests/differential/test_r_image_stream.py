"""Differential cases for the image streaming update against the Store build: sub_14062CE00 (gfx_d3d/r_image.cpp).

A few queued copies run for real (Com_Memcpy is the original's); their sources and destinations are in a buffer
passed by pointer, so what they copy is compared. The request bit set flags random image pool indices, some with a
request (load, drop or another type, at a random level) and some without; there are also requests for images that
aren't flagged. The flagged images in the pool (an image global, so compared) have a texture or not, pixel data, a
level count and stream levels. The texture helpers are faked and logged: sub_1401B0060, sub_14062B110 (which hands
out a texture made from its arguments), sub_14062AB70, sub_14062B580 (logging the texture it gets), sub_14062B500,
sub_14062DCD0 and sub_140377580. The pixel-memory flag is set or not; the fence pool holds COM model queries whose
GetData reports S_FALSE a random number of times, and GetDataSize, GetData and End are compared, as are the
requests, their count, the bit set, the flags and the lock.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RSP

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, QUERY = "ID3D11DeviceContext", "ID3D11Query"
HEAP = 0x00300000  # harness.py: the first buffer argument is placed here
POOL, IMAGE_SIZE = 0x145A48648, 0x68
WORDS = 0x18A0 // 32
DX_CONTEXT, DX_FENCES, DX_NEXT_FENCE = 0x10, 0x7B98, 0x7C98

M = {}


def _input(r):
    copies = []
    blob = bytearray()
    for _ in range(r.choice([0, 0, 1, 3])):
        n = r.randrange(1, 64)
        src = len(blob)
        blob += bytes(r.getrandbits(8) for _ in range(n))
        dst = len(blob)
        blob += bytes(n)
        copies.append((HEAP + dst, HEAP + src, n))
    base = r.randrange(WORDS) * 32  # clustered in one word as often as spread out, the last bit of a word included
    flagged = r.choice([r.sample(range(0x18A0), r.choice([0, 1, 2, 5, 9])),
                        sorted(set([base + 31, base] + [base + r.randrange(32) for _ in range(r.randrange(6))]))])
    requests = []
    for i in flagged:
        if r.random() < 0.85:
            t = r.choice([1, 1, 2, 2, 0, 3])
            requests.append((t, i, r.randrange(0 if t == 1 else 1, 4)))  # a drop from level 0 faults
    for _ in range(r.choice([0, 0, 2])):
        requests.append((r.choice([1, 2]), r.randrange(0x18A0), r.randrange(1, 4)))
    r.shuffle(requests)
    images = {i: (r.choice([0, 0x7100 + i]), r.getrandbits(40), r.randrange(1, 14),
                  [r.getrandbits(32) for _ in range(4)]) for i in flagged}
    freed = r.choice([0, 1, 1])
    next_fence = r.randrange(32)
    pending = r.choice([0, 1, 3])
    lock = (r.getrandbits(64), r.choice((0, 0, 1)), r.getrandbits(32))
    other = r.getrandbits(32)

    def setup(w):
        M["m"] = m = w.m
        state = {"pending": pending, "made": 0}

        def log(*a):
            m.observed.append(a)

        def simple(name, regs):
            def run(mu):
                vals = [mu.reg_read(x) for x in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9)]
                log(name, *[v & 0xFFFFFFFF if c == "i" else v for v, c in zip(vals, regs)])
                return 0
            return run

        def make(mu):
            image, level, out = (mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF,
                                 mu.reg_read(UC_X86_REG_R8))
            log("sub_14062B110", image, level)
            state["made"] += 1
            mu.mem_write(out, struct.pack("<QQQ", 0x8800 + state["made"], image ^ level, 0x9900 + level))
            return 0

        def copy(mu):
            sp = mu.reg_read(UC_X86_REG_RSP)
            dest = mu.reg_read(UC_X86_REG_RCX)
            log("sub_14062AB70", bytes(mu.mem_read(dest, 24)), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF,
                mu.reg_read(UC_X86_REG_R8), mu.reg_read(UC_X86_REG_R9) & 0xFFFFFFFF,
                struct.unpack("<i", bytes(mu.mem_read(sp + 0x28, 4)))[0])
            return 0

        def upload(mu):
            log("sub_14062B580", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RCX), 24)), mu.reg_read(UC_X86_REG_RDX),
                mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF, mu.reg_read(UC_X86_REG_R9))
            return 0

        FAKES_NOW.update({
            "?sub_1401B0060@@YAXPEAUGfxImage@@@Z": simple("sub_1401B0060", "q"),
            "?sub_14062B110@@YAXPEAUGfxImage@@IPEAUGfxTexture@@@Z": make,
            "?sub_14062AB70@@YAXPEAUGfxTexture@@IPEAUGfxImage@@IH@Z": copy,
            "?sub_14062B580@@YAXPEAUGfxTexture@@PEAUGfxImage@@IPEBE@Z": upload,
            "?sub_14062B500@@YAXPEAUGfxImage@@@Z": simple("sub_14062B500", "q"),
            "?sub_14062DCD0@@YAXPEAUGfxImage@@@Z": simple("sub_14062DCD0", "q"),
            "?sub_140377580@@YAXXZ": simple("sub_140377580", ""),
        })

        def get_data(call):
            if state["pending"]:
                state["pending"] -= 1
                return 1
            return 0

        model = ComModel({(QUERY, 7 * 8): "", (CTX, 29 * 8): "ppii", (CTX, 28 * 8): "p"}, {(CTX, 29 * 8): get_data})
        model.install(m)
        dx = va("dx")
        w.u64(dx + DX_CONTEXT, model.new(CTX))
        for i in range(32):
            w.u64(dx + DX_FENCES + 8 * i, model.new(QUERY))
        w.u32(dx + DX_NEXT_FENCE, next_fence)
        w.u64(dx + 0x3B68, lock[0])
        w.u32(dx + 0x18, lock[1])
        w.u32(dx + 0x1C, lock[2])
        for k, (d, s, n) in enumerate(copies):
            w.write(va("unk_14A344280") + 0x18 * k, struct.pack("<QQQ", d, s, n))
        w.u32(va("unk_14A3469A4"), len(copies))
        w.u32(va("unk_14A3469A0"), other)
        words = [0] * WORDS
        for i in flagged:
            words[i // 32] |= 0x80000000 >> (i % 32)
        w.write(va("unk_14A345A80"), struct.pack(f"<{WORDS}I", *words))
        for k, req in enumerate(requests):
            w.write(va("unk_14A345D94") + 0xC * k, struct.pack("<iII", *req))
        w.u32(va("unk_14A346994"), len(requests))
        w.u32(va("unk_14A3469B0"), freed)
        for i, (tex, data, levels, streams) in images.items():
            img = bytearray(IMAGE_SIZE)
            struct.pack_into("<Q", img, 0, tex)
            img[0x34] = levels
            struct.pack_into("<Q", img, 0x38, data)
            for k, v in enumerate(streams):
                struct.pack_into("<HHI", img, 0x40 + 8 * k, 64 >> k, 64 >> k, v)
            w.write(POOL + IMAGE_SIZE * i, bytes(img))
    return {"args": [bytes(blob)], "setup": setup}


FAKES_NOW = {}
FAKE_NAMES = ("?sub_1401B0060@@YAXPEAUGfxImage@@@Z", "?sub_14062B110@@YAXPEAUGfxImage@@IPEAUGfxTexture@@@Z",
              "?sub_14062AB70@@YAXPEAUGfxTexture@@IPEAUGfxImage@@IH@Z",
              "?sub_14062B580@@YAXPEAUGfxTexture@@PEAUGfxImage@@IPEBE@Z", "?sub_14062B500@@YAXPEAUGfxImage@@@Z",
              "?sub_14062DCD0@@YAXPEAUGfxImage@@@Z", "?sub_140377580@@YAXXZ")


def _dispatch(name):
    def run(mu):
        return FAKES_NOW[name](mu)
    return run


def case(symbol, seed, make, n, ret="void"):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": {n_: _dispatch(n_) for n_ in FAKE_NAMES},
            "inputs": [make(r) for _ in range(n)]}


CASES = [case("?sub_14062CE00@@YAXXZ", 0xCE00, _input, 200)]
