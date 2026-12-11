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


# ---- sub_1406312D0: a zone's constant buffer table, sharing buffers of the same size -----------------------------------

from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_RCX, UC_X86_REG_RDX  # noqa: E402

BUF = "ID3D11Resource"  # com.py models buffers as resources
CB_COUNTS, CB_TABLES = 0x60, 0x430
M = {}


def _create_buffer(mu):
    desc, init, out = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX), mu.reg_read(UC_X86_REG_R8)
    M["m"].observed.append(("R_CreateBufferInternal", bytes(mu.mem_read(desc, 0x18)), init))
    buffer = M["model"].new(BUF, mu)
    M["sizes"][buffer] = struct.unpack_from("<I", bytes(mu.mem_read(desc, 4)))[0]
    mu.mem_write(out, struct.pack("<Q", buffer))
    return 0


def _cb_table_input(r):
    stage, zone = r.randrange(3), r.choice([0, 1, 5, 40, 79, 80, r.randrange(81)])
    pool = [0x10, 0x20, 0x40, 0x80, 0x100, 0x300, 0x1000, 0x40 * r.randrange(1, 64)]
    count = r.choice([0, 1, 2, 4, r.randrange(1, 12)])
    sizes = [r.choice(pool) for _ in range(count)]
    others = [(z, [r.choice(pool) for _ in range(r.randrange(0, 5))])
              for z in r.sample(range(81), r.choice([0, 1, 3, 8]))]

    def get_desc(call):
        call.write(call.arg(0), struct.pack("<I", M["sizes"].get(call.obj, 0)) + bytes(0x14))

    def setup(w):
        M["m"] = w.m
        model = ComModel({(BUF, 10 * 8): "p", (BUF, 1 * 8): ""}, {(BUF, 10 * 8): get_desc})
        model.install(w.m)
        M["model"], M["sizes"] = model, {}
        dx = va("dx")
        w.write(dx + CB_COUNTS, bytes(3 * 81 * 4))
        w.write(dx + CB_TABLES, bytes(3 * 81 * 8))
        for z, zsizes in others:
            objs = []
            for size in zsizes:
                obj = model.new(BUF)
                M["sizes"][obj] = size
                objs.append(obj)
            w.u32(dx + CB_COUNTS + 4 * (81 * stage + z), len(objs))
            w.u64(dx + CB_TABLES + 8 * (81 * stage + z), w.alloc(struct.pack(f"<{len(objs)}Q", *objs) + bytes(8)))
    return {"args": [stage, zone, bytes(8 * count + 8), struct.pack(f"<{count}I", *sizes) + bytes(4), count],
            "setup": setup}


def _cb_case(symbol, seed, n=200):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "inputs": [_cb_table_input(r) for _ in range(n)],
            "fakes": {"?R_CreateBufferInternal@@YAJPEBUD3D11_BUFFER_DESC@@PEBUD3D11_SUBRESOURCE_DATA@@PEAPEAUID3D11Buffer@@@Z":
                      _create_buffer}}


CASES += [_cb_case("?sub_1406312D0@@YAXIEPEATGfxZoneTableEntry@@PEBII@Z", 0x12D0)]
