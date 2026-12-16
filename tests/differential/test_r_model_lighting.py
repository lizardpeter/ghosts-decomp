"""Differential cases for R_AllocStaticModelLighting (gfx_d3d/r_model_lighting.cpp) against the Store build.

The draw instance is passed by pointer and compared after the call (its lighting handle). smodelLightGlob starts
with random counts: handles still unassigned, or all assigned with a stack of freeable handles some of which were used
this frame (so the search skips them, and sometimes finds none). The models whose handles are taken back live in
g_worldDpvs->smodelDrawInsts in s_backEndData, so clearing them is compared with every other write to the globals.
Placements mix unit axes, random floats and special values, flags pick the model lighting texel or the lightmap, and
g_keepXYZ is usually the real mask. UpdateSubresource logs its arguments, the source data by its 0x50 bytes; the immediate
context lock's mutex, count and thread are random.
"""
import random
import struct

import d3dctx
from syms import va

STORE = "iw6mp64_MSStore_ship"
INST = 0xB0
M = {}


def _float(r):
    return r.choice([r.uniform(-1, 1), r.uniform(-1e4, 1e4), 0.0, -0.0, 1.0, float("inf"), float("nan"),
                     struct.unpack("<f", struct.pack("<I", r.getrandbits(32)))[0], 1e-40])


def _input(r):
    glob = va("smodelLightGlob")
    insts_at = va("s_backEndData") + 0x10000
    n_models = 64
    limit = r.choice([0, 8, 16, 7168])
    assigned = r.choice([0, 3, limit, limit, max(0, limit - 1)])
    frame = r.getrandbits(32)
    freeable = r.choice([0, 1, 3, 6])
    handles = [r.randrange(1, 17) for _ in range(freeable)]
    used = {h: (frame if r.random() < 0.4 else r.getrandbits(32)) for h in range(1, 17)}
    owners = {h: r.randrange(n_models) for h in range(1, 17)}
    inst = bytearray(r.getrandbits(8) for _ in range(INST))
    floats = [_float(r) for _ in range(13)] if r.random() < 0.3 else \
        [_float(r) for _ in range(3)] + [r.uniform(-1, 1) for _ in range(9)] + [r.choice([1.0, r.uniform(0.1, 4)])]
    struct.pack_into("<13f", inst, 0, *floats)
    struct.pack_into("<4f", inst, 0x88, *[_float(r) for _ in range(4)])
    struct.pack_into("<H", inst, 0x9C, r.choice([0, 0, 0, 1, r.randrange(1, 7169)]))
    struct.pack_into("<H", inst, 0xA0, r.getrandbits(16))
    index = r.randrange(n_models)
    mask = r.getrandbits(128) if r.random() < 0.15 else (1 << 96) - 1
    inv_height = r.choice([1 / 512, 1 / 1024, _float(r)])
    lock = (r.getrandbits(64), r.choice((0, 0, 1, 2)), r.getrandbits(32))
    any_new = r.getrandbits(32)
    bits = [r.getrandbits(32) for _ in range(4)]
    insts = bytes(r.getrandbits(8) for _ in range(INST * n_models))

    def setup(w):
        M["m"] = w.m
        model = d3dctx.install(w, extra_sigs={(d3dctx.CTX, 48 * 8): "pippii"},
                               dumps={(d3dctx.CTX, 48 * 8): {3: 0x50}})
        dx = va("dx")
        w.u64(dx + 0x10, model.ctx)
        w.u64(dx + 0x3B68, lock[0])
        w.u32(dx + 0x18, lock[1])
        w.u32(dx + 0x1C, lock[2])
        w.write(glob, struct.pack(f"<{freeable}H", *handles) if freeable else b"")
        for h in range(1, 17):
            w.u32(glob + 0x9000 + 4 * (h - 1), used[h])
            w.write(glob + 0x5800 + 2 * (h - 1), struct.pack("<H", owners[h]))
        w.write(glob + 0x3800 + 4 * (index >> 5), struct.pack("<I", bits[index >> 5 & 3]))
        w.write(glob + 0x10000, struct.pack("<IIIII", limit, assigned, freeable, frame, any_new))
        w.write(va("modelLightGlob"), struct.pack("<f", inv_height))
        w.write(va("g_keepXYZ"), mask.to_bytes(16, "little"))
        w.write(insts_at, insts)
        cbs = [model.new(d3dctx.RES) for _ in range(n_models)]
        dpvs = bytearray(0x118)
        struct.pack_into("<Q", dpvs, 0xD8, insts_at)
        struct.pack_into("<Q", dpvs, 0x100, w.alloc(struct.pack(f"<{n_models}Q", *cbs)))
        w.u64(va("g_worldDpvs"), w.alloc(bytes(dpvs)))
    return {"args": [bytes(inst), index], "setup": setup}


def case(seed, n=400):
    r = random.Random(seed)
    return {"symbol": "?R_AllocStaticModelLighting@@YA_NPEAUGfxStaticModelDrawInst@@I@Z", "build": STORE,
            "ret": "char", "inputs": [_input(r) for _ in range(n)]}


CASES = [case(0xE390)]
