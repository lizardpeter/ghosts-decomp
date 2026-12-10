"""Differential cases for R_ShutdownRenderBuffers (Store 14064D450, gfx_d3d/r_init.cpp) against the Store build.

Every mesh R_InitRenderBuffers made (the two back-end data sets' six, gfxMeshGlob's full-screen, spot shadow, sun
shadow and cache meshes, the two flare meshes) gets a COM model index buffer or NULL and junk in its vertex buffer
state; the worker and compute contexts are COM model objects (a compute context may be NULL), and the compute
command memory a random pointer. The callees are faked and record their arguments (the accounting sub_1401B0000,
R_DestroyDynamicVertexBufferState, the VirtualFree jump sub_14066A630), so the releases, their order and the
cleared fields are compared.
"""
import random

from unicorn.x86_const import UC_X86_REG_RCX

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
RES = "ID3D11Resource"
DATA_SIZE = 0x645080
MESH_SIZE = 0x50
MESH_IB = 0x08
COMPUTE_DATA, COMPUTE_CONTEXT, UNK_398, WORKERS = 0x370, 0x390, 0x398, 0x550
QUAD_SIZE, QUAD_MESH = 0x60, 0x10
FLARE_SIZE = 0x4858

M = {}


def _rec(name):
    def fake(mu):
        M["m"].observed.append((name, mu.reg_read(UC_X86_REG_RCX)))
        return 0
    return fake


FAKES = {
    "?sub_1401B0000@@YAXPEAUID3D11Buffer@@@Z": _rec("sub_1401B0000"),
    "?R_DestroyDynamicVertexBufferState@@YAXPEAUGfxVertexBufferState@@@Z": _rec("R_DestroyDynamicVertexBufferState"),
    "?sub_14066A630@@YAXPEAX@Z": _rec("sub_14066A630"),
}


def _meshes():
    """Addresses of every GfxMeshData R_ShutdownRenderBuffers releases."""
    out = []
    data = va("unk_14A4FEAE0")
    for d in range(2):
        out += [data + d * DATA_SIZE + i * MESH_SIZE for i in range(6)]
    glob = va("gfxMeshGlob")
    out += [glob + i * QUAD_SIZE + QUAD_MESH for i in range(8)]  # fullSceneViewMesh[6], spot shadow small/large
    batched = glob + 8 * QUAD_SIZE
    out += [batched + i * MESH_SIZE for i in range(24)]
    sun = batched + 24 * MESH_SIZE
    cache = sun + 108 * MESH_SIZE
    out += [sun + i * MESH_SIZE for i in range(108)]
    out += [cache + i * QUAD_SIZE + QUAD_MESH for i in range(108)]
    flare = va("unk_14B076500")
    out += [flare + i * FLARE_SIZE for i in range(2)]
    return out


def _input(r):
    present = [r.random() < 0.7 for _ in range(262)]
    junk = [bytes(r.getrandbits(8) for _ in range(MESH_SIZE)) for _ in range(8)]
    compute = [r.random() < 0.8 for _ in range(2)]
    cmd_data = [r.choice([0, 0x7F0000, r.getrandbits(47) & ~0xF]) for _ in range(2)]
    unk = [r.getrandbits(64) for _ in range(2)]
    fence = r.getrandbits(64)

    def setup(w):
        M["m"] = w.m
        model = ComModel({(RES, 2 * 8): ""})
        model.install(w.m)
        for i, (mesh, on) in enumerate(zip(_meshes(), present)):
            w.write(mesh, junk[i % len(junk)])
            w.u64(mesh + MESH_IB, model.new(RES) if on else 0)
        data = va("unk_14A4FEAE0")
        for d in range(2):
            base = data + d * DATA_SIZE
            w.u64(base + COMPUTE_DATA, cmd_data[d])
            w.u64(base + COMPUTE_CONTEXT, model.new(RES) if compute[d] else 0)
            w.u64(base + UNK_398, unk[d])
            for c in range(65):
                w.u64(base + WORKERS + c * 0x18, model.new(RES))
        w.u64(va("unk_14A385398"), fence)
    return {"args": [], "setup": setup}


def case(symbol, seed, n=40):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": FAKES, "inputs": [_input(r) for _ in range(n)]}


CASES = [case("?R_ShutdownRenderBuffers@@YAXXZ", 0xD450)]
