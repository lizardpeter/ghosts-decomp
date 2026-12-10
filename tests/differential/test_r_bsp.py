"""Differential cases for the world's device buffers against the Store build: R_ReleaseWorld and sub_140600CB0
(gfx_d3d/r_bsp.cpp) and R_UnloadWorld (gfx_d3d/r_init.cpp).

s_world.draw's vertex, layer and index buffers are COM model objects (com.py) or NULL, its vertex count and layer
data size zero or not; rgp.world (unk_14A34B558) and dx.deviceLost vary. The callees are faked and record their
arguments (R_FreeStaticVertexBuffer, the accounting sub_1401B0000, the lighting releases, Sys_Error), so the
releases, their order and the cleared fields are compared. For sub_140600CB0 the database sync and the wait before
it are faked and recorded too, and the globals it clears (g_drawConsts and others) hold junk first.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
RES = "ID3D11Resource"
DX_DEVICE_LOST = 0x7CC8
DRAW = 0x88  # GfxWorld.draw
VERTEX_COUNT, WORLD_VB, LAYER_SIZE, LAYER_VB, INDEX_BUFFER = 0x6C, 0x78, 0x80, 0x90, 0xA8

M = {}


def _rec(name):
    def fake(mu):
        M["m"].observed.append((name, mu.reg_read(UC_X86_REG_RCX)))
        return 0
    return fake


FAKES = {
    "?R_ResetModelLighting@@YAXXZ": _rec("R_ResetModelLighting"),
    "?R_ReleaseStaticConstantBuffers@@YAXXZ": _rec("R_ReleaseStaticConstantBuffers"),
    "?R_ReleaseSModelVertexLighting@@YAXXZ": _rec("R_ReleaseSModelVertexLighting"),
    "?R_FreeStaticVertexBuffer@@YAXPEAUID3D11Buffer@@@Z": _rec("R_FreeStaticVertexBuffer"),
    "?sub_1401B0000@@YAXPEAUID3D11Buffer@@@Z": _rec("sub_1401B0000"),
    "?sub_14046F520@@YA_NXZ": _rec("sub_14046F520"),
    "?DB_SyncXAssets@@YAXXZ": _rec("DB_SyncXAssets"),
    "?Sys_Error@@YAXPEBDZZ": lambda mu: M["m"].observed.append(("Sys_Error", M["m"].read_cstr(mu.reg_read(UC_X86_REG_RCX)))),
}


def _world(r, with_reset):
    world = r.random() < 0.4
    lost = r.choice([0, 0, 1])
    counts = [r.choice([0, 0, 1, r.getrandbits(32)]) for _ in range(2)]
    present = [r.random() < 0.75 for _ in range(3)]
    junk = bytes(r.getrandbits(8) for _ in range(0xB0))
    args = [r.choice([0, 0, 1, 2])] if with_reset else []

    def setup(w):
        M["m"] = w.m
        model = ComModel({(RES, 2 * 8): ""})
        model.install(w.m)
        objs = [model.new(RES) if p else 0 for p in present]
        base = va("s_world") + DRAW
        w.write(base, junk)
        w.u32(base + VERTEX_COUNT, counts[0])
        w.u32(base + LAYER_SIZE, counts[1])
        w.u64(base + WORLD_VB, objs[0])
        w.u64(base + LAYER_VB, objs[1])
        w.u64(base + INDEX_BUFFER, objs[2])
        w.u64(va("unk_14A34B558"), 0x5F1230 if world else 0)
        w.write(va("dx") + DX_DEVICE_LOST, bytes([lost]))
        for name, size in (("unk_14B89E280", 0x40), ("unk_14A37D5B8", 0x18), ("unk_14A346A94", 4), ("unk_14A37D5D0", 0x10)):
            w.write(va(name), junk[:size])
    return {"args": args, "setup": setup}


def case(symbol, seed, with_reset):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": FAKES,
            "inputs": [_world(r, with_reset) for _ in range(200)]}


CASES = [
    case("?R_ReleaseWorld@@YAXH@Z", 0x6B0, True),
    case("?R_UnloadWorld@@YAXXZ", 0x2AD0, False),
    case("?sub_140600CB0@@YAXH@Z", 0xCB0, True),
]
