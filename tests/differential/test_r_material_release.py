"""Differential cases for the shader and vertex declaration releases (gfx_d3d/r_material.cpp, database/
db_registry.cpp's DB_Remove* jumps) against the Store build.

Each shader or declaration is a buffer passed by pointer, its object slots holding COM model objects (com.py) or
NULL: the Release calls (which objects, in which order) and the cleared slots are compared. Material_ReleaseAll's
callee DB_EnumXAssetsForLostDevice is faked and records the asset type, the callback (reconstruction addresses
are reported as the original functions they stand for, so the callback is checked by identity) and the data
pointer.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_RCX, UC_X86_REG_RDX

from com import OBJ_SIZE, OBJECTS, ComModel

STORE = "iw6mp64_MSStore_ship"
UNK = "IUnknown"
RELEASE = 2 * 8
DECL_SLOTS, DECL_SIZE, DECL_FIRST = 249, 0x838, 0x70

M = {}


def _model(w, count, r):
    """A model with `count` objects whose Release returns varying counts."""
    M["m"] = w.m
    counts = [r.choice([0, 1, 2, 5]) for _ in range(64)]
    state = {"i": 0}

    def release(call):
        state["i"] += 1
        return counts[state["i"] % len(counts)]
    model = ComModel({(UNK, RELEASE): ""}, {(UNK, RELEASE): release})
    model.install(w.m)
    for _ in range(count):
        model.new(UNK)
    return model


def _object(i):
    return OBJECTS + i * OBJ_SIZE


def _shader(size):
    """A shader asset (0x20 or 0x28 bytes): junk around the object slot at +8, which holds an object or NULL."""
    def make(r):
        present = r.random() < 0.75
        junk = bytearray(r.getrandbits(8) for _ in range(size))
        junk[8:16] = struct.pack("<Q", _object(0) if present else 0)
        seed = r.getrandbits(32)
        return {"args": [bytes(junk)], "setup": lambda w: _model(w, 1, random.Random(seed))}
    return make


def _callback(size):
    """The DB_EnumXAssetsForLostDevice callbacks: (header, data)."""
    inner = _shader(size)

    def make(r):
        case = inner(r)
        case["args"].append(r.choice([0, r.getrandbits(64)]))
        return case
    return make


def _decl(r, callback=False):
    """A vertex declaration: 249 input layout slots from +0x70, each an object or NULL."""
    junk = bytearray(r.getrandbits(8) for _ in range(DECL_SIZE))
    fill = r.choice([0.0, 0.1, 0.5, 1.0])
    count = 0
    for i in range(DECL_SLOTS):
        present = r.random() < fill
        junk[DECL_FIRST + 8 * i:DECL_FIRST + 8 * i + 8] = struct.pack("<Q", _object(count) if present else 0)
        count += present
    seed = r.getrandbits(32)
    args = [bytes(junk)] + ([r.getrandbits(64)] if callback else [])
    return {"args": args, "setup": lambda w: _model(w, count, random.Random(seed))}


def _enum(mu):
    M["m"].observed.append(("DB_EnumXAssetsForLostDevice", mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF,
                            mu.reg_read(UC_X86_REG_RDX), mu.reg_read(UC_X86_REG_R8)))
    return 0


def _release_all(r):
    def setup(w):
        M["m"] = w.m
    return {"args": [], "setup": setup}


def case(symbol, seed, make, n=120, fakes=None):
    rnd = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": fakes or {},
            "inputs": [make(rnd) for _ in range(n)]}


SHADERS = [("Compute", "UComputeShader", 0x20), ("Domain", "UMaterialDomainShader", 0x20),
           ("Hull", "UMaterialHullShader", 0x20), ("Pixel", "UMaterialPixelShader", 0x28),
           ("Vertex", "UMaterialVertexShader", 0x28)]
CASES = []
for k, (name, struct_name, size) in enumerate(SHADERS):
    CASES += [
        case(f"?Material_Release{name}ShaderResources@@YAXPEA{struct_name}@@@Z", 0x100 + k, _shader(size)),
        case(f"?Material_Release{name}Shader@@YAXTXAssetHeader@@PEAX@Z", 0x200 + k, _callback(size)),
        case(f"?DB_Remove{name}Shader@@YAXTXAssetHeader@@@Z", 0x300 + k, _shader(size)),
    ]
CASES += [
    case("?Material_ReleaseVertexDeclResources@@YAXPEAUMaterialVertexDeclaration@@@Z", 0x400, _decl, n=60),
    case("?Material_ReleaseVertexDecl@@YAXTXAssetHeader@@PEAX@Z", 0x401, lambda r: _decl(r, True), n=60),
    case("?DB_RemoveVertexDecl@@YAXTXAssetHeader@@@Z", 0x402, _decl, n=60),
    case("?Material_ReleaseAll@@YAXXZ", 0x403, _release_all, n=1,
         fakes={"?DB_EnumXAssetsForLostDevice@@YAXW4XAssetType@@P6AXTXAssetHeader@@PEAX@Z2@Z": _enum}),
]
