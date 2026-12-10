"""Differential cases for R_ShutdownZoneState (Store 140632700, gfx_d3d/r_init.cpp) against the Store build.

The zone's depth-stencil and blend state counts and tables are set (tables of COM model objects, the other zones'
entries junk), so the releases, their order and the cleared counts and tables are compared.
"""
import random
import struct

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
RES = "ID3D11Resource"
DS_COUNTS, BLEND_COUNTS, DS_TABLES, BLEND_TABLES = 0xBC8, 0xD0C, 0xE50, 0x10D8


def _input(r):
    zone = r.choice([0, 0, 1, r.randrange(81), 80])
    counts = [r.choice([0, 1, 2, r.randint(3, 12)]) for _ in range(2)]
    junk = bytes(r.getrandbits(8) for _ in range(81 * 4 * 2 + 81 * 8 * 2))

    def setup(w):
        model = ComModel({(RES, 2 * 8): ""})
        model.install(w.m)
        dx = va("dx")
        w.write(dx + DS_COUNTS, junk[:81 * 4])
        w.write(dx + BLEND_COUNTS, junk[81 * 4:81 * 8])
        w.write(dx + DS_TABLES, junk[81 * 8:81 * 16])
        w.write(dx + BLEND_TABLES, junk[81 * 16:81 * 24])
        for counts_at, tables_at, count in ((DS_COUNTS, DS_TABLES, counts[0]), (BLEND_COUNTS, BLEND_TABLES, counts[1])):
            objs = [model.new(RES) for _ in range(count)]
            table = w.alloc(b"".join(struct.pack("<Q", o) for o in objs) + bytes(8))
            w.u32(dx + counts_at + 4 * zone, count)
            w.u64(dx + tables_at + 8 * zone, table)
    return {"args": [zone], "setup": setup}


def case(symbol, seed, n=150):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "inputs": [_input(r) for _ in range(n)]}


CASES = [case("?R_ShutdownZoneState@@YAXE@Z", 0x2700)]
