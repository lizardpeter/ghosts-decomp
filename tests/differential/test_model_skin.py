"""Differential cases for CPU skinning (gfx_d3d/r_model_skin.cpp) against the Store build.

R_MultiplySkelMat: random matrices of any scale, bone-like ones, signed zeros and extremes; the fourth column of the
result is the caller's. R_SkinXModelCmd: lists of hidden, rigid and skinned surfaces with shared and separate bones and
random part bits. The vertex loop it ends in is a fake that logs its arguments and, of the bones in the part bits, the
matrix and the dual quaternion (the others are whatever was on the stack). sub_14063FB50, the same for the GPU: its
memory is handed out by the Store build's own functions and sometimes runs out; what is added to the list and what the
hair library gets is logged with its contents."""
import math
import random
import struct

from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RSP

from harness import SCRATCH
from syms import va
from win32_display import CURRENT, logged_fake

STORE = "iw6mp64_MSStore_ship"
SYMBOL = "?R_MultiplySkelMat@@YAXPEBUDObjSkelMat@@0PEAU1@@Z"
SKIN_CMD = "?R_SkinXModelCmd@@YAXPEAX@Z"
SKIN_SURFACE = "?R_SkinXSurfaceWeightDQB@@YAXPEBUGfxPackedVertex@@PEBUXSurface@@PEBUDObjSkelMat@@PEBUDObjSkelDQ@@PEAU1@@Z"
COMMAND, SURFS, POSES, BASES, XSURFS = SCRATCH + 0x10000, SCRATCH + 0x11000, SCRATCH + 0x20000, SCRATCH + 0x30000, SCRATCH + 0x40000
GPU_SKIN = "?sub_14063FB50@@YA_NPEAUGfxSkinBuffer@@PEAXHPEBUDObjAnimMat@@PEBHGG@Z"
GPU_BUFFER, GPU_MEMORY, HAIR = SCRATCH + 0x50000, SCRATCH + 0x60000, SCRATCH + 0x80000
DEVICE_LOST, CACHE = 0x7CC8, 0xB8  # in dx and gfxBuf


def matrix(r):
    kind = r.random()
    if kind < 0.5:
        values = [r.uniform(-1, 1) for _ in range(12)] + [r.uniform(-9000, 9000) for _ in range(4)]
    elif kind < 0.9:
        values = [r.uniform(-1, 1) * 10.0 ** r.randint(-20, 18) for _ in range(16)]
    else:
        values = [r.choice([0.0, -0.0, 1.0, -1.0, 1e-40, 3e38]) for _ in range(16)]
    return struct.pack("<16f", *values)


def bone(r):
    """A DObjAnimMat: mostly a unit quaternion or one of another length with the weight that makes up for it."""
    q = r.choice([[0.0, 0.0, 0.0, 1.0], [1.0, 0.0, 0.0, 0.0], [0.0, -1.0, 0.0, 0.0]]) if r.random() < 0.1 else [r.gauss(0, 1) for _ in range(4)]
    length = sum(c * c for c in q)
    scale = r.choice([1.0, 1.0, 0.3]) / math.sqrt(length)
    q = [c * scale for c in q]
    weight = 2.0 / sum(c * c for c in q) * (1.0 if r.random() < 0.95 else r.uniform(0, 1.2))
    return struct.pack("<8f", *q, *(r.uniform(-4000, 4000) for _ in range(3)), weight)


def surface_list(r, kinds=(-3, -4, -9, 0, 0x20, 0x4000, 0x123400)):
    surfaces, count = bytearray(), r.randrange(7)
    first, counts = r.randrange(200), {}  # a model's surfaces share their first bone and how many there are
    for i in range(count):
        if r.random() < 0.4:
            first = r.choice([0, 0, r.randrange(200), 253])
        bones = counts.setdefault(first, r.choice([0, 1, 254, r.randrange(1, 54), r.randrange(1, 9)]))
        bones = min(bones, 254 - first)
        offset = r.choice(kinds)
        if offset == -3:
            surfaces += struct.pack("<i", -3)
            continue
        entry = bytearray(r.randbytes(0x38 + (0x20 * (-3 - offset) if offset < -3 else 0)))
        struct.pack_into("<i4xQBB", entry, 0, offset, BASES + 0x20 * r.randrange(64), first, bones)
        struct.pack_into("<Q", entry, 0x28, XSURFS + 0x100 * i)
        surfaces += entry
    return bytes(surfaces), count


def _bones(r):
    bits = struct.pack("<8I", *(r.getrandbits(32) | (r.getrandbits(32) if r.random() < 0.5 else 0) for _ in range(8)))
    return bits, *(b"".join(bone(r) for _ in range(n)) for n in (254, 320))


def _write(w, surfaces, count, poses, bases):
    mu = w.m.mu
    mu.mem_write(SURFS, surfaces or b"\0")
    mu.mem_write(POSES, poses)
    mu.mem_write(BASES, bases)
    for i in range(count):
        mu.mem_write(XSURFS + 0x100 * i + 0x18, struct.pack("<Q", 0x9000000 + i))


def skin_command(r):
    surfaces, count = surface_list(r)
    bits, poses, bases = _bones(r)
    lost = r.random() < 0.03

    def used(bone_index):
        return struct.unpack_from("<I", bits, 4 * (bone_index >> 5))[0] >> (31 - (bone_index & 31)) & 1

    def skin_surface(mu):
        verts, surf, mats, quats = (mu.reg_read(x) for x in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9))
        out = struct.unpack("<Q", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RSP) + 0x28, 8)))[0]
        position = CURRENT["surfaces"][(surf - XSURFS) // 0x100]
        matrices = [bytes(mu.mem_read(mats + 0x40 * b, 0x40)) + bytes(mu.mem_read(quats + 0x20 * b, 0x20))
                    for b in range(position[1]) if used(position[0] + b)]
        CURRENT["m"].observed.append(("skin", verts, surf, out, matrices))

    # each skinned surface's first bone and bone count, by its index in the list
    ranges, at = {}, 0
    for i in range(count):
        offset, = struct.unpack_from("<i", surfaces, at)
        if offset != -3:
            ranges[i] = struct.unpack_from("<BB", surfaces, at + 0x10)
        at += 4 if offset == -3 else 0x38 + (0x20 * (-3 - offset) if offset < -3 else 0)

    def setup(w):
        CURRENT["m"], CURRENT["surfaces"] = w.m, ranges
        _write(w, surfaces, count, poses, bases)
        w.m.mu.mem_write(COMMAND, struct.pack("<QQ", SURFS, POSES) + bits + struct.pack("<H", count))
        w.write(va("dx") + DEVICE_LOST, bytes([lost]))
        w.u64(va("gfxBuf") + CACHE, 0x7000000000)
    return {"args": [COMMAND], "setup": setup, "fakes": {SKIN_SURFACE: skin_surface}}


def skin_for_gpu(r):
    surfaces, count = surface_list(r)
    bits, poses, bases = _bones(r)
    size, used, hair, full = r.choice([0x10000, 0x10000, 0x10000, 0x1000, 0x40]), r.randrange(0, 64, 4), r.choice([0, 1, 1]), r.random() < 0.05
    wanted = r.choice([0, HAIR])

    def add(mu):
        buffer, which, surface = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF, mu.reg_read(UC_X86_REG_R8)
        entry = bytes(mu.mem_read(surface, 0x18))
        _, bones, n = struct.unpack("<QQi4x", entry)
        CURRENT["m"].observed.append(("add", buffer, which, surface, entry, bytes(mu.mem_read(bones, 0x20 * n)) if n else b""))
        return 0 if full else 1

    def hair_bones(mu):
        n = mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF
        CURRENT["m"].observed.append(("hair", mu.reg_read(UC_X86_REG_RCX) & 0xFFFF, n, bytes(mu.mem_read(HAIR, 0x40 * 254))))

    def setup(w):
        CURRENT["m"] = w.m
        _write(w, surfaces, count, poses, bases)
        w.m.mu.mem_write(COMMAND, bits)
        w.m.mu.mem_write(GPU_BUFFER, struct.pack("<QiiQ", GPU_MEMORY, size, used, GPU_BUFFER))
        w.u64(va("frontEndDataOut"), GPU_BUFFER + 0x10 - 0x150C48)
    entity = r.randrange(0x1000)
    return {"args": [GPU_BUFFER, SURFS, len(surfaces), POSES, COMMAND, count, entity], "setup": setup, "fakes": {
        "?sub_1401AAE60@@YAHXZ": lambda mu: hair, "?sub_1401AFA60@@YAPEAUDObjSkelMat@@G@Z": lambda mu: wanted,
        "?sub_1401AF310@@YAXGH@Z": hair_bones, "?sub_1401ABF80@@YA_NPEAUGfxSkinBuffer@@HPEAUGfxSkinSurface@@@Z": add,
        "?R_WarnOncePerFrame@@YAXW4GfxWarningType@@ZZ": logged_fake("used up", "i")}}


def _inputs(make, n, seed):
    r = random.Random(seed)
    return [make(r) for _ in range(n)]


CASES = [
    {"symbol": SYMBOL, "build": STORE, "ret": "void", "inputs": _inputs(lambda r: {"args": [matrix(r) for _ in range(3)]}, 500, 1)},
    {"symbol": SKIN_CMD, "build": STORE, "ret": "void", "inputs": _inputs(skin_command, 150, 2)},
    {"symbol": GPU_SKIN, "build": STORE, "ret": "char", "inputs": _inputs(skin_for_gpu, 200, 3)},
]
