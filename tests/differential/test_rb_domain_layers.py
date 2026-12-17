"""Differential cases for the domain shader's layers against the Store build: sub_14068FEA0 (gfx_d3d/rb_tess.cpp).

The layers (passed by pointer, compared after) have a mode byte of 1 or not and eight images (some NULL) with random
parameters. The context's state is a heap block with a COM model context, a pass whose stable arguments mix domain
texture arguments for random layers (type 5, shader bit 8) with other types, shader bits and name hashes, and a
material whose technique's constant buffer index is 0xFF or one of its buffers; that buffer has data or none, and
the material's constants mix the eight layer hashes with others, with offsets into the buffer or 0xFFFF. A
constant only names a layer some texture argument named (otherwise the original reads its slot uninitialized).
R_ClearDomainTexture and R_SetDomainTexture are faked and record their arguments; Map, the copied and written
constants (logged at Unmap) and Unmap are compared.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8

import d3dctx
from syms import va

STORE = "iw6mp64_MSStore_ship"
TEXTURE_HASHES = (0x62F1F09A, 0x62F1F099, 0x62F1F098, 0x62F1F09F, 0x62F1F09E, 0x62F1F09D, 0x62F1F09C, 0x62F1F093)
CONSTANT_HASHES = (0xB6006D1B, 0xB6006D18, 0xB6006D19, 0xB6006D1E, 0xB6006D1F, 0xB6006D1C, 0xB6006D1D, 0xB6006D12)
OTHER_TEXTURE = (0x62F1F094, 0x62F1F097, 0x62F1F09B, 0x62F1F092, 0x62F1F0A0, 0x12345678)
OTHER_CONSTANT = (0xB6006D13, 0xB6006D1A, 0xB6006D11, 0xB6006D20, 0x0BADF00D)
MATERIAL, TECH_TYPE, PASS = 0x1B90, 0x1B98, 0x1BA8
TECHNIQUE_COUNT = 0x1A0  # constantBufferIndex[] runs 0x1F0..0x390

M = {}


def _rec(name, with_image):
    def run(mu):
        image = (mu.reg_read(UC_X86_REG_R8),) if with_image else ()
        M["m"].observed.append((name, mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF, *image))
        return 0
    return run


def _input(r):
    mode = r.choice([1, 1, 1, 1, 0, 2, 3])
    images = [r.choice([0, r.getrandbits(40) << 4]) for _ in range(8)]
    params = [r.getrandbits(32) for _ in range(32)]
    layers = bytearray(0xE8)
    for i in range(8):
        struct.pack_into("<Q4I", layers, 0x18 * i, images[i], *params[4 * i:4 * i + 4])
    layers[0xE2] = mode

    named = set(r.sample(range(8), r.randrange(9)))
    stable = []
    for i in sorted(named) + [None] * r.randrange(4):
        if i is not None:
            stable.append((5, r.choice([8, 8, 0x18, 0xFF]), r.randrange(64), TEXTURE_HASHES[i]))
            if r.random() < 0.2:  # the same layer named twice: the later slot wins
                stable.append((5, 8, r.randrange(64), TEXTURE_HASHES[i]))
        else:
            stable.append((r.choice([5, 3, 6, 1]), r.choice([8, 7, 0, 0xF7]), r.randrange(64),
                           r.choice(TEXTURE_HASHES + OTHER_TEXTURE)))
    # anything not a domain texture argument for a layer must not be one by accident
    stable = [a if (a[0] == 5 and a[1] & 8 and a[3] in TEXTURE_HASHES and
                    TEXTURE_HASHES.index(a[3]) in named) or not (a[0] == 5 and a[1] & 8 and a[3] in TEXTURE_HASHES)
              else (a[0], a[1], a[2], OTHER_TEXTURE[0]) for a in stable]
    r.shuffle(stable)
    pre = [(r.choice([5, 3]), 8, r.randrange(64), r.choice(TEXTURE_HASHES)) for _ in range(r.randrange(3))]
    obj = [(5, 8, r.randrange(64), r.choice(TEXTURE_HASHES)) for _ in range(r.randrange(3))]

    tech = r.randrange(TECHNIQUE_COUNT)
    has_buffer = r.random() < 0.85
    buffers = r.randrange(1, 4)
    buffer_index = r.randrange(buffers) if has_buffer else 0xFF
    data_size = r.choice([0x100, 0x200, 0x40, 0x5F0, 0, 0]) if r.random() < 0.9 else 0
    data = bytes(r.getrandbits(8) for _ in range(data_size))
    consts = []
    for _ in range(r.randrange(10)):
        if named and r.random() < 0.6:
            h = CONSTANT_HASHES[r.choice(sorted(named))]
        else:
            h = r.choice(OTHER_CONSTANT)
        off = r.choice([0xFFFF, r.randrange(0, max(data_size, 0x10) - 0x10 + 1, 4)])
        if not data_size and h in CONSTANT_HASHES and images[CONSTANT_HASHES.index(h)]:
            off = 0xFFFF  # with no data the original writes through NULL
        consts.append((h, off))

    other_sizes = [r.getrandbits(8) for _ in range(buffers)]
    tech_bytes = bytes(r.randrange(256) for _ in range(TECHNIQUE_COUNT))
    state_va = va("gfxCmdBufState")

    def setup(w):
        M["m"] = w.m
        model = d3dctx.install(w)
        args = pre + obj + stable
        arg_block = b"".join(struct.pack("<BBH4xI4x", t, s, d, h) for t, s, d, h in args)
        pass_ = bytearray(0x48)
        struct.pack_into("<BBB", pass_, 0x29, len(pre), len(obj), len(stable))
        struct.pack_into("<Q", pass_, 0x40, w.alloc(arg_block + bytes(16)))
        defs = bytearray(0x80 * buffers)
        offsets = struct.pack(f"<{max(len(consts), 1)}H", *([o for _, o in consts] or [0]))
        for b in range(buffers):
            cb = model.new(d3dctx.RES)
            struct.pack_into("<I", defs, 0x80 * b, data_size if b == buffer_index else other_sizes[b])
            struct.pack_into("<Q", defs, 0x80 * b + 0x20, w.alloc(data + bytes(16)))
            struct.pack_into("<Q", defs, 0x80 * b + 0x40, w.alloc(offsets))
            struct.pack_into("<Q", defs, 0x80 * b + 0x60, cb)
        material = bytearray(0x3A8)
        material[0x1C5] = len(consts)
        table = b"".join(struct.pack("<I12x16x", h) for h, _ in consts) or bytes(0x20)
        struct.pack_into("<Q", material, 0x1E0, w.alloc(table))
        material[0x1F0:0x1F0 + TECHNIQUE_COUNT] = tech_bytes
        material[0x1F0 + tech] = buffer_index
        struct.pack_into("<Q", material, 0x390, w.alloc(bytes(defs)))
        w.u64(state_va, model.ctx)
        w.u64(state_va + MATERIAL, w.alloc(bytes(material)))
        w.u32(state_va + TECH_TYPE, tech)
        w.u64(state_va + PASS, w.alloc(bytes(pass_)))
    return {"args": [bytes(layers), struct.pack("<QQ", va("gfxCmdBufSourceState"), state_va)], "setup": setup}


def case(symbol, seed, make, n, ret="void", fakes=None):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": fakes or {}, "inputs": [make(r) for _ in range(n)]}


CASES = [case("?sub_14068FEA0@@YAXPEBUGfxDomainLayers@@UGfxCmdBufContext@@@Z", 0xFEA0, _input, 300,
              fakes={"?R_ClearDomainTexture@@YAXPEAUGfxCmdBufState@@I@Z": _rec("R_ClearDomainTexture", False),
                     "?R_SetDomainTexture@@YAXPEAUGfxCmdBufState@@IPEBUGfxImage@@@Z": _rec("R_SetDomainTexture", True)})]
