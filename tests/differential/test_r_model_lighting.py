"""Differential cases for R_AllocStaticModelLighting and the lighting image update sub_14063DCB0
(gfx_d3d/r_model_lighting.cpp) against the Store build (the update's notes are further down).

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


# ---- sub_14063DCB0, the lighting image update ----------------------------------------------------------------------
#
# The updates are passed by pointer (random texels, a mix of kinds, some zero). modelLightGlob's update buffer lives
# in s_backEndData, so the texel blocks the faked writer sub_140680790 puts there (bytes made from the texel) are
# compared, as are the toggled image index and the row ranges; the other image's range starts random, empty or wide.
# Map hands out a zeroed block with a row pitch of 0x100 and a depth pitch of 0x1000, and Unmap logs all four slices
# of it, so the rows copied are compared byte for byte; CopyResource and the lock are logged.

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX

ROW, DEPTH = 0x100, 0x1000
UPDATE = 0x78


def _writer(mu):
    update, dest = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX)
    texel, kind = struct.unpack("<HB", bytes(mu.mem_read(update, 3)))
    M["m"].observed.append(("sub_140680790", texel, kind, dest - M["buffer"]))
    mu.mem_write(dest, bytes((texel * 7 + i) & 0xFF for i in range(0x20)))
    return 0


def _pitches(mu):
    M["m"].observed.append(("sub_140685880", mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF,
                            mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF))
    return 0


def _image_map(call):
    block = call.model.alloc(bytes(4 * DEPTH), call.mu)
    call.model.mapped[call.arg(0)] = block
    call.mu.mem_write(call.arg(4), struct.pack("<QII", block, ROW, DEPTH))
    return 0


def _image_unmap(call):
    block = call.model.mapped.pop(call.arg(0), None)
    M["m"].observed.append(("ctx", "Unmap.data", bytes(call.mu.mem_read(block, 4 * DEPTH)) if block else None))


UPDATE_FAKES = {"?sub_140680790@@YAXPEBUGfxModelLightingUpdate@@PEAE@Z": _writer,
                "?sub_140685880@@YAXHH@Z": _pitches}


def _update_input(r):
    count = r.choice([0, 1, 2, 5, r.randrange(1, 20)])
    updates = bytearray(r.getrandbits(8) for _ in range(UPDATE * max(count, 1)))
    for i in range(count):
        struct.pack_into("<HB", updates, UPDATE * i, r.randrange(0, 512), r.choice([0, 1, 1, 2, r.getrandbits(8)]))
    current = r.choice([0, 1])
    height = r.choice([16, 4, 12])
    other = r.choice([(height, -1), (0, 12), (r.randrange(0, 8), r.randrange(0, 12)), (5, 2)])
    lock = (r.getrandbits(64), r.choice((0, 0, 1, 2)), r.getrandbits(32))
    buffer_bytes = bytes(r.getrandbits(8) for _ in range(4 * DEPTH))

    def setup(w):
        M["m"] = w.m
        model = d3dctx.install(w, extra_results={(d3dctx.CTX, 14 * 8): _image_map, (d3dctx.CTX, 15 * 8): _image_unmap})
        dx = va("dx")
        w.u64(dx + 0x10, model.ctx)
        w.u64(dx + 0x3B68, lock[0])
        w.u32(dx + 0x18, lock[1])
        w.u32(dx + 0x1C, lock[2])
        glob = va("modelLightGlob")
        images = [w.alloc(struct.pack("<Q", model.new(d3dctx.RES)) + bytes(0x28)) for _ in range(3)]
        buffer = va("s_backEndData") + 0x20000
        M["buffer"] = buffer
        w.write(buffer, buffer_bytes)
        w.u32(glob + 0x10, height)
        w.u64(glob + 0x18, images[0])
        w.write(glob + 0x20, struct.pack("<QQ", images[1], images[2]))
        rows = [0, 0, 0, 0]
        rows[current ^ 1], rows[2 + (current ^ 1)] = other
        w.write(glob + 0x30, struct.pack("<iiii", rows[0], rows[1], rows[2], rows[3]))
        w.u64(glob + 0x40, buffer)
        w.u32(glob + 0x48, current ^ 1)  # toggled to `current`
        w.write(glob + 0xD0, bytes(16))
    return {"args": [bytes(updates), count], "setup": setup}


def update_case(seed, n=300):
    r = random.Random(seed)
    return {"symbol": "?sub_14063DCB0@@YAXPEBUGfxModelLightingUpdate@@I@Z", "build": STORE, "ret": "void",
            "fakes": UPDATE_FAKES, "inputs": [_update_input(r) for _ in range(n)]}


CASES += [update_case(0xDCB0)]
