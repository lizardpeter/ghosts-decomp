"""Differential cases for CPU skinning's matrix product (gfx_d3d/r_model_skin.cpp) against the Store build: random
matrices of any scale, bone-like ones, signed zeros and infinities. The fourth column of the result is the caller's."""
import random
import struct

STORE = "iw6mp64_MSStore_ship"
SYMBOL = "?R_MultiplySkelMat@@YAXPEBUDObjSkelMat@@0PEAU1@@Z"


def matrix(r):
    kind = r.random()
    if kind < 0.5:
        values = [r.uniform(-1, 1) for _ in range(12)] + [r.uniform(-9000, 9000) for _ in range(4)]
    elif kind < 0.9:
        values = [r.uniform(-1, 1) * 10.0 ** r.randint(-20, 18) for _ in range(16)]
    else:
        values = [r.choice([0.0, -0.0, 1.0, -1.0, 1e-40, 3e38]) for _ in range(16)]
    return struct.pack("<16f", *values)


def _inputs(n, seed):
    r = random.Random(seed)
    return [{"args": [matrix(r), matrix(r), matrix(r)]} for _ in range(n)]


CASES = [{"symbol": SYMBOL, "build": STORE, "ret": "void", "inputs": _inputs(500, 1)}]
