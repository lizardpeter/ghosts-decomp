"""Differential cases for the subdivision draw helpers against the Store build (gfx_d3d/r_subdiv.cpp, the drawing
part): 1401B6170 (two vertex streams), 1401B6260 (the tessellation constants), 1401B6FB0 (the regular patch
bindings), 1401B7020 (the face index buffer and the subdivided vertex streams), their skinned versions 1401B6B40
(with the model motion blur constant) and 1401B6D80 (with the draw's primitive count), and 1401B32B0 (pixel shader
constant buffer 10 from a set of entries).

The skinned ones read the back end data (source->input.data, placed so its skinned cache pointers at +0x150C38 and
+0x150C40 land in scratch memory, pointing at two GfxVertexBufferStates there) and write the source's motion blur constant
and its version, which the buffer compares. The dvar values are random; the constant is the one it would write or
another (NaN included). 1401B32B0's set count is -1..16 and its indices random into a filled entry table; what it
copies into the mapped buffer is compared at Unmap (all 0x300 bytes).

Everything a helper reads or writes is in one buffer passed by pointer (so what it writes is compared): the
GfxCmdBufPrimState at +0 (its device a COM model context), or for 1401B6260 the GfxCmdBufContext at +0 with the
GfxCmdBufState at +0x40 and the source at +0x1000; the surface at +0x100, its subdivision info at +0x300, four
levels at +0x400 and a static model instance at +0x800. The prim state's streams and index buffer are the ones the
helper would set or others, so both the changed and unchanged paths run; counts are zero or not; the surface flags,
instance flags (0x80) and the latched subdivision mode (0, 1, 2 against the info's flag 0x1) are random. Every COM
call is compared with its arguments, the vertex stream arrays by content; Map hands out memory whose first 24 bytes
(the settings 1401B6260 writes: the last 8 bytes are copied from uninitialised stack) are compared at Unmap.
"""
import random
import struct

from com import ComModel, OBJECTS, OBJ_SIZE
from harness import HEAP

STORE = "iw6mp64_MSStore_ship"
CTX, RES, VIEW = "ID3D11DeviceContext", "ID3D11Resource", "ID3D11View"
SURF, INFO, LEVELS, INST, SOURCE = 0x100, 0x300, 0x400, 0x800, 0x1000
LEVEL_SIZE = 0xE8
CAMERA_VIEW = 0x2C80


def _obj(i):
    return OBJECTS + i * OBJ_SIZE


def _map(call):
    pdata = call.model.alloc(bytes(0x300), call.mu)
    call.model.mapped = pdata
    call.write(call.arg(4), struct.pack("<QII", pdata, 0x40, 0x40))
    return 0


def _unmap(call):
    data = bytes(call.mu.mem_read(call.model.mapped, getattr(call.model, "compare", 0x18)))
    call.model.machine.observed.append(("mapped", data))
    return 0


SIGS = {(CTX, 25 * 8): "iip", (CTX, 16 * 8): "iip", (CTX, 18 * 8): "iippp", (CTX, 19 * 8): "pii", (CTX, 59 * 8): "iip", (CTX, 62 * 8): "iip",
        (CTX, 14 * 8): "piiip", (CTX, 15 * 8): "pi"}
DUMPS = {(CTX, 25 * 8): {2: 8}, (CTX, 16 * 8): {2: 8}, (CTX, 18 * 8): {2: 24, 3: 12, 4: 12}, (CTX, 59 * 8): {2: 8}, (CTX, 62 * 8): {2: 8}}


def _model(w):
    model = ComModel(SIGS, {(CTX, 14 * 8): _map, (CTX, 15 * 8): _unmap}, DUMPS)
    model.install(w.m)
    for k in (CTX, RES, RES, RES, RES, VIEW, VIEW):
        model.new(k)
    return model


BUFFERS = [_obj(1), _obj(2), _obj(3), _obj(4), 0]


def _prim(r, buf, at=0):
    """A prim state: device the model context; index buffer and streams the model buffers or null at random."""
    struct.pack_into("<QQ", buf, at, _obj(0), r.choice(BUFFERS))
    for s in range(3):
        struct.pack_into("<I", buf, at + 0x18 + 4 * s, r.choice([0, 0x10, 0xC, 0x1C, 0x20, r.getrandbits(32)]))
        struct.pack_into("<Q", buf, at + 0x28 + 8 * s, r.choice(BUFFERS))
        struct.pack_into("<I", buf, at + 0x40 + 4 * s, r.choice([0, 0x10, r.getrandbits(16), r.getrandbits(32)]))


def _surface(r, buf):
    """The surface, its subdivision info and levels, and a static model instance."""
    struct.pack_into("<H", buf, SURF, r.getrandbits(16))
    struct.pack_into("<Q", buf, SURF + 0x80, HEAP + INFO)
    struct.pack_into("<QI", buf, INFO, HEAP + LEVELS, r.getrandbits(32))
    struct.pack_into("<I", buf, INFO + 0x18, r.choice([0, r.getrandbits(16), r.getrandbits(32)]))
    struct.pack_into("<Q", buf, INFO + 0x28, r.choice(BUFFERS))
    for i in range(4):
        at = LEVELS + i * LEVEL_SIZE
        struct.pack_into("<II", buf, at + 0x08, r.choice([0, 0, 1, r.getrandbits(32)]),
                         r.choice([0, 0, 1, r.getrandbits(32)]))
        struct.pack_into("<II", buf, at + 0x44, r.choice([0, r.getrandbits(12), r.getrandbits(32)]),
                         r.choice([0, r.getrandbits(12), r.getrandbits(32)]))
        struct.pack_into("<QQ", buf, at + 0x98, r.choice(BUFFERS), r.choice(BUFFERS))
        struct.pack_into("<Q", buf, at + 0xB0, r.choice([_obj(5), _obj(6), 0]))
    struct.pack_into("<H", buf, INST + 0xA0, r.getrandbits(16))
    struct.pack_into("<Q", buf, INST + 0x70, r.choice(BUFFERS))


def _streams(r):
    buf = bytearray(0x100)
    _prim(r, buf)
    # the streams already bound (so they're unchanged) or other ones
    args = []
    for s in range(2):
        same = r.random() < 0.4
        args += [struct.unpack_from("<Q", buf, 0x28 + 8 * s)[0] if same else r.choice(BUFFERS),
                 struct.unpack_from("<I", buf, 0x40 + 4 * s)[0] if same else r.getrandbits(32),
                 struct.unpack_from("<I", buf, 0x18 + 4 * s)[0] if same else r.choice([0x10, 0x20, r.getrandbits(32)])]
    if r.random() < 0.5:
        struct.pack_into("<QIQ", buf, 0x38, 0, 0, 0)  # stream 2 already clear
        struct.pack_into("<I", buf, 0x20, 0)
    return {"args": [bytes(buf), *args, 0xFFFF], "setup": _model}


def _patches(r):
    buf = bytearray(0x1000)
    _prim(r, buf)
    _surface(r, buf)
    lod = r.randrange(4)
    if r.random() < 0.3:  # the patch index buffer already bound
        struct.pack_into("<Q", buf, 8, struct.unpack_from("<Q", buf, LEVELS + lod * LEVEL_SIZE + 0x98)[0])
    return {"args": [bytes(buf), HEAP + SURF, lod], "setup": _model}


def _faces(r):
    buf = bytearray(0x1000)
    _prim(r, buf)
    _surface(r, buf)
    lod = r.randrange(4)
    if r.random() < 0.3:
        struct.pack_into("<Q", buf, 8, struct.unpack_from("<Q", buf, LEVELS + lod * LEVEL_SIZE + 0xA0)[0])
    return {"args": [bytes(buf), HEAP + SURF, lod, r.choice([0, HEAP + INST])], "setup": _model}


def _tess(r):
    buf = bytearray(SOURCE + CAMERA_VIEW + 0x10)
    struct.pack_into("<QQ", buf, 0, HEAP + SOURCE, HEAP + 0x40)
    _prim(r, buf, 0x40)
    _surface(r, buf)
    struct.pack_into("<I", buf, SOURCE + CAMERA_VIEW, r.choice([0, 1, r.getrandbits(32)]))
    lod = r.randrange(4)
    max_lod = r.randrange(lod, lod + 6)
    mode, scale = r.choice([0, 1, 1, 2, r.getrandbits(32)]), r.choice([1.0, 0.5, 30.0, r.uniform(0.01, 100)])

    def setup(w):
        _model(w)
        from syms import va
        w.write(va("unk_14A37D530"), struct.pack("<I", mode))
        w.write(va("unk_14A37D538"), struct.pack("<f", scale))
        w.u64(va("unk_1433EE580"), _obj(1))
    return {"args": [bytes(buf), HEAP + SURF, lod, max_lod, r.choice([0, r.getrandbits(31)])], "setup": setup}


CACHES = 0x5B0000  # the back end data's two skinned cache pointers, then the caches at +0x100 and +0x140
DATA = CACHES - 0x150C38
CONSTS = SOURCE + 0x1200 + 63 * 16  # source->input.consts[CONST_SRC_CODE_MODEL_MOTIONBLUR_VELOCITY_PARMS]
VERSION = SOURCE + 0x2900 + 63 * 2


def _skinned_buffer(r):
    """The GfxCmdBufContext at +0 (source at +0x1000, state at +0x40) with the source's data pointing at a back end
    data (DATA) whose skinned cache pointers are in scratch memory (_cache_setup)."""
    buf = bytearray(SOURCE + 0x2D10)
    struct.pack_into("<QQ", buf, 0, HEAP + SOURCE, HEAP + 0x40)
    _prim(r, buf, 0x40)
    _surface(r, buf)
    return buf


def _scales(r):
    return [struct.unpack("<f", struct.pack("<f", r.choice([0.0, 1.0, r.uniform(-4, 4)])))[0] for _ in range(2)]


def _cache_setup(r, extra=None, scales=None):
    """The back end data's skinned cache pointers and the two caches (GfxVertexBufferStates) and the dvars."""
    caches = [struct.pack("<iiQQQQQ", 0, 0, 0, 0, r.choice(BUFFERS), r.choice([_obj(5), _obj(6), 0]), 0)
              for _ in range(2)]
    scales = scales or _scales(r)

    def setup(w):
        _model(w)
        from syms import va
        w.write(CACHES, struct.pack("<QQ", CACHES + 0x100, CACHES + 0x140))
        w.write(CACHES + 0x100, caches[0] + bytes(0x10) + caches[1])
        for i, name in enumerate(("r_mbModelVelocityScalar", "r_mbViewModelVelocityScalar")):
            w.write(0x5B1000 + 0x100 * i + 0x10, struct.pack("<f", scales[i]))
            w.u64(va(name), 0x5B1000 + 0x100 * i)
        if extra:
            extra(w)
    return setup


def _skinned_args(r):
    """The source (with a back end data in the second buffer), the motion blur constant set to what the function
    would write or not, the surface, level and offsets."""
    buf = _skinned_buffer(r)
    lod = r.randrange(4)
    struct.pack_into("<Q", buf, SOURCE + 0x2698, DATA)
    consts = r.choice([(0.0, 0.0, 16.0, 0.0), (1.0, 0.0, 16.0, float(r.getrandbits(8))),
                       (float("nan"), 0.0, 16.0, 0.0), tuple(r.uniform(-4, 20) for _ in range(4))])
    struct.pack_into("<4f", buf, CONSTS, *consts)
    struct.pack_into("<H", buf, VERSION, r.getrandbits(16))
    return buf, lod


def _skinned_patches(r):
    buf, lod = _skinned_args(r)
    if r.random() < 0.3:
        struct.pack_into("<Q", buf, 0x48, struct.unpack_from("<Q", buf, LEVELS + lod * LEVEL_SIZE + 0x98)[0])
    struct.pack_into("<H", buf, SURF + 2, r.getrandbits(16))
    offset, prev = r.choice([0, r.getrandbits(16), r.getrandbits(32)]), r.choice([0, 1, r.getrandbits(8), r.getrandbits(32)])
    view_model, scales = r.choice([0, 1]), _scales(r)
    # the constant it would write, then that with one component changed (so each comparison is reached)
    w = prev
    if lod:
        flags = struct.unpack_from("<H", buf, SURF)[0]
        stride = ((~flags & 2) | 8) * 2 if flags & 0x10 else 0xC if flags & 0x40 else ((~flags & 2) | 4) * 2
        w = ((stride + 0x10) * struct.unpack_from("<I", buf, LEVELS + (lod - 1) * LEVEL_SIZE + 0x48)[0] + prev) & 0xFFFFFFFF
    want = [scales[view_model], 0.0, 16.0, float(w)]
    if r.random() < 0.6:
        k = r.randrange(5)
        if k < 4:
            want[k] = r.choice([want[k] + 1.0, -1.0, 15.0])
        struct.pack_into("<4f", buf, CONSTS, *want)
    return {"args": [bytes(buf), HEAP + SURF, lod, offset, prev, r.choice([0, 1, 1]), view_model],
            "setup": _cache_setup(r, scales=scales)}


def _skinned_faces(r):
    buf, lod = _skinned_args(r)
    if r.random() < 0.3:
        struct.pack_into("<Q", buf, 0x48, struct.unpack_from("<Q", buf, LEVELS + lod * LEVEL_SIZE + 0xA0)[0])
    out = struct.pack("<iii", *(r.getrandbits(31) for _ in range(3)))
    return {"args": [bytes(buf), HEAP + SURF, lod, r.choice([0, r.getrandbits(16), r.getrandbits(32)]),
                     out], "setup": _cache_setup(r)}


def _light_set(r):
    index = r.randrange(8)
    count = r.choice([-1, 0, 1, 2, 16, r.randrange(17)])
    indices = [r.randrange(64) for _ in range(16)]
    entries = bytes(r.getrandbits(8) for _ in range(64 * 48))
    state = bytearray(0x100)
    struct.pack_into("<Q", state, 0, _obj(0))

    def extra(w):
        from syms import va
        w.write(va("unk_1433EC360") + index * 0x44, struct.pack("<i16i", count, *indices))
        w.write(va("unk_1433E7B60"), entries)
        w.u64(va("unk_14A37D660"), _obj(2))

    def setup(w):
        model = _model(w)
        model.compare = 0x300
        extra(w)
    return {"args": [index, bytes(state)], "setup": setup}


def case(symbol, seed, make, n=150):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "inputs": [make(r) for _ in range(n)]}


CASES = [
    case("?sub_1401B6170@@YAXPEAUGfxCmdBufPrimState@@PEAUID3D11Buffer@@II1II@Z", 0xB6170, _streams),
    case("?sub_1401B6260@@YAXUGfxCmdBufContext@@PEBUXSurface@@IEH@Z", 0xB6260, _tess),
    case("?sub_1401B6FB0@@YAXPEAUGfxCmdBufPrimState@@PEBUXSurface@@I@Z", 0xB6FB0, _patches),
    case("?sub_1401B6B40@@YAXUGfxCmdBufContext@@PEBUXSurface@@HII_NH@Z", 0xB6B40, _skinned_patches),
    case("?sub_1401B6D80@@YAXUGfxCmdBufContext@@PEBUXSurface@@HIPEAUGfxDrawPrimArgs@@@Z", 0xB6D80, _skinned_faces),
    case("?sub_1401B32B0@@YAXHPEAUGfxCmdBufState@@@Z", 0xB32B0, _light_set, n=60),
    case("?sub_1401B7020@@YAXPEAUGfxCmdBufPrimState@@PEBUXSurface@@HPEBUGfxStaticModelDrawInst@@@Z", 0xB7020, _faces),
]
