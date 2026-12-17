"""Differential cases for the colorization tables (gfx_d3d/r_macroclut.cpp), against the Store build and the PS4
server alike (the same code; only dx.immediateContextMutex moves).

R_Macroclut_Generate: a cache (passed by pointer) whose image's base map is a COM model resource. Map hands out a
16x16x16 block with the packed pitches (64 and 1024 bytes) or wider rows and slices; R_Macroclut_Gen_LowMidHighColorize
is faked: it records whether it was handed the mapping or s_Macroclut.intermediateBuffer, the source texels, count and
colorization set, and fills its destination with a pattern, so the repacking into the mapping is compared (Unmap logs
the whole block). The immediate context lock's state is random. R_Macroclut_ExecuteGenerateCmd: a cache index;
R_Macroclut_Generate is faked and records the cache it gets.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9

from com import ComModel
import syms
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, RES = "ID3D11DeviceContext", "ID3D11Resource"
DX_CONTEXT, DX_LOCK_COUNT, DX_THREAD = 0x10, 0x18, 0x1C
DX_MUTEX = {STORE: 0x3B68}.get(syms.BUILD, 0x3B60)  # dx.immediateContextMutex (0x3B60 in the servers' DxGlobals)
SRC_TEXELS, INTERMEDIATE, CACHES = 0x668, 0xC668, 0x8
TEXELS = 4096
IMAGE = 0x00500000  # harness.py SCRATCH: the setup's first allocation

M = {}


def _rec_gen(mu):
    dest = mu.reg_read(UC_X86_REG_RCX)
    base = va("s_Macroclut")
    where = "intermediate" if dest == base + INTERMEDIATE else ("mapping" if dest == M["block"][0] else dest)
    M["m"].observed.append(("R_Macroclut_Gen_LowMidHighColorize", where, mu.reg_read(UC_X86_REG_RDX) - base,
                            mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF, mu.reg_read(UC_X86_REG_R9)))
    mu.mem_write(dest, struct.pack(f"<{TEXELS}I", *((M["seed"] + i * 0x9E3779B1) & 0xFFFFFFFF for i in range(TEXELS))))
    return 0


def _generate_input(r):
    row = r.choice([64, 64, 80, 128, 256])
    depth = r.choice([1024, row * 16, row * 16 + 64, row * 20])
    lock = (r.getrandbits(64), r.choice((0, 0, 1, 2)), r.getrandbits(32))
    cache = bytearray(r.getrandbits(8) for _ in range(0x110))
    seed = r.getrandbits(32)

    def setup(w):
        M["m"], M["seed"] = w.m, seed

        def map_(call):
            block = call.model.alloc(bytes(depth * 16 + 0x100), call.mu)
            M["block"] = (block, depth * 16)
            call.mu.mem_write(call.arg(4), struct.pack("<QII", block, row, depth))
            return 0

        def unmap(call):
            block, size = M["block"]
            M["m"].observed.append(("Unmap.data", bytes(call.mu.mem_read(block, size))))
            return 0

        model = ComModel({(CTX, 14 * 8): "piiip", (CTX, 15 * 8): "pi"}, {(CTX, 14 * 8): map_, (CTX, 15 * 8): unmap})
        model.install(w.m)
        dx = va("dx")
        w.u64(dx + DX_CONTEXT, model.new(CTX))
        w.u64(dx + DX_MUTEX, lock[0])
        w.u32(dx + DX_LOCK_COUNT, lock[1])
        w.u32(dx + DX_THREAD, lock[2])
        assert w.alloc(struct.pack("<Q", model.new(RES)) + bytes(0x60)) == IMAGE
    struct.pack_into("<Q", cache, 8, IMAGE)
    return {"args": [bytes(cache)], "setup": setup}


def _cmd_input(r):
    index = r.choice([0, 1, 2, 3, 4, 5])

    def setup(w):
        M["m"] = w.m
    return {"args": [bytes([index])], "setup": setup}


def _rec_generate(mu):
    M["m"].observed.append(("R_Macroclut_Generate", mu.reg_read(UC_X86_REG_RCX) - va("s_Macroclut")))
    return 0


def case(symbol, seed, make, n, ret="void", fakes=None):
    r = random.Random(seed)
    return {"symbol": symbol, "build": syms.BUILD, "ret": ret, "fakes": fakes or {}, "inputs": [make(r) for _ in range(n)]}


CASES = [
    case("?R_Macroclut_Generate@@YAPEBUGfxImage@@PEBUR_Macroclut_Cache@@@Z", 0xF00, _generate_input, 40, ret="int64",
         fakes={"?R_Macroclut_Gen_LowMidHighColorize@@YAXPEAIPEBUR_Macroclut_SrcColor@@IPEBUGfxColorizationSet@@@Z":
                _rec_gen}),
    case("?R_Macroclut_ExecuteGenerateCmd@@YAXPEBUR_Macroclut_GenerateCmd@@@Z", 0x6E0, _cmd_input, 12,
         fakes={"?R_Macroclut_Generate@@YAPEBUGfxImage@@PEBUR_Macroclut_Cache@@@Z": _rec_generate}),
]
