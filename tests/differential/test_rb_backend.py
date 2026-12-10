"""Differential cases for gfx_d3d/rb_backend.cpp against the Store build: R_InsertGpuFence ends dx.flushGpuFence
on the immediate context (a d3dctx.py model; the query is a model object, or NULL) and sets the issued flag."""
import random

import d3dctx

STORE = "iw6mp64_MSStore_ship"
DX = 0x14A37D620
DX_CONTEXT, DX_FENCE, DX_FENCE_ISSUED = 0x10, 0x7CF8, 0x7D00
QUERY = "ID3D11Query"


def _fence(r):
    present, issued = r.random() < 0.8, r.choice([0, 1, 0xA5])

    def setup(w):
        model = d3dctx.install(w, {(d3dctx.CTX, 28 * 8): "p"})  # End(query)
        w.u64(DX + DX_CONTEXT, model.ctx)
        w.u64(DX + DX_FENCE, model.new(QUERY) if present else 0)
        w.write(DX + DX_FENCE_ISSUED, bytes([issued]))
    return {"args": [], "setup": setup}


rnd = random.Random(0x790E0)
CASES = [{"symbol": "?R_InsertGpuFence@@YAXXZ", "build": STORE, "ret": "void", "inputs": [_fence(rnd) for _ in range(20)]}]
