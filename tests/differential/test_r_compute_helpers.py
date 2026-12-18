"""Differential cases for the compute command helpers against the Store build (gfx_d3d/r_compute.cpp): 1401AC0F0,
1401AC1F0, 1401AC5E0, 1401AC610, 1401AC640, 1401AC6E0, 1401ACD50, 1401ACD90, 1401ACDD0; and 1401ABDC0
(gfx_d3d/r_state_utils.cpp), which binds unk_1430D60B8 (a model buffer or null) as hull shader constant buffer 5 on a
draw state's context.

Each helper calls the context of a ComputeCmdBufState: refGfxState's (a GfxCmdBufState whose prim.device is one COM
model context) when refGfxState is set, else the state's own device (another model context). Both states are passed
in one buffer by pointer, so what a helper writes to them is compared. refGfxState is set or
null at random, so every case reaches both. Arguments are random (slots, counts, group counts); views, buffers and
shaders are model objects. Map hands out a random pData, which 1401AC0F0 returns. 1401ACD90's current shader (in the
draw state at 0x2338 or in the compute state) is the one passed or another, and what it leaves there is compared.
The release helpers get a pointer to a model view or to null. Every COM call is compared with its arguments, arrays
by content.
"""
import random
import struct

from com import ComModel

STORE = "iw6mp64_MSStore_ship"
CTX, VIEW, RES, SHADER = "ID3D11DeviceContext", "ID3D11View", "ID3D11Resource", "ID3D11Shader"
SHADER_ASSET, ARRAY = 0x5A3100, 0x5A3200
COMPUTE_SHADER = 0x2338  # GfxCmdBufState::computeShader


def _map(call):
    pdata = call.model.alloc(bytes(0x40), call.mu)
    call.write(call.arg(4), struct.pack("<QII", pdata, 0x40, 0x40))
    return 0


SIGS = {(CTX, 71 * 8): "iip", (CTX, 14 * 8): "piiip", (CTX, 68 * 8): "iipp", (CTX, 41 * 8): "iii",
        (CTX, 15 * 8): "pi", (CTX, 69 * 8): "ppi", (CTX, 67 * 8): "iip", (VIEW, 2 * 8): "", (CTX, 62 * 8): "iip"}
DUMPS = {(CTX, 71 * 8): {2: 8}, (CTX, 62 * 8): {2: 8}, (CTX, 68 * 8): {2: 64}, (CTX, 67 * 8): {2: 64}, (CTX, 69 * 8): {1: 8}}


HEAP = 0x300000  # where the harness puts the first bytes argument (harness.py)


def _model(w, seed):
    """The model: the draw state's context, the compute state's own, four views, two buffers and a shader, in that
    order (so their addresses are known before the call); the view array handed over by pointer."""
    r = random.Random(seed)
    model = ComModel(SIGS, {(CTX, 14 * 8): _map}, DUMPS)
    model.install(w.m)
    objects = [model.new(k) for k in (CTX, CTX, VIEW, VIEW, VIEW, VIEW, RES, RES, SHADER)]
    w.write(ARRAY, b"".join(struct.pack("<Q", r.choice([0] + objects[2:6])) for _ in range(8)))
    return model


def _first(i):
    """The i-th object a fresh model creates (com.py OBJECTS)."""
    from com import OBJECTS, OBJ_SIZE
    return OBJECTS + i * OBJ_SIZE


def _states(r, current=0):
    """The first argument, passed by pointer (so what the helpers write to it is compared): the ComputeCmdBufState
    at +0 (device: the own context; refGfxState: the GfxCmdBufState at +0x40 or null; computeShader: `current`),
    then the GfxCmdBufState (prim.device: the draw context; computeShader: `current`)."""
    shared = r.random() < 0.5
    compute = struct.pack("<QQQQ", _first(1), HEAP + 0x40 if shared else 0, current, r.getrandbits(47))
    draw = bytearray(0x23B0)
    draw[0:8] = struct.pack("<Q", _first(0))
    draw[COMPUTE_SHADER:COMPUTE_SHADER + 8] = struct.pack("<Q", current)
    return compute + bytes(0x20) + bytes(draw)


def _slots(r):
    return r.choice([0, 1, 7, r.randrange(8), r.getrandbits(32)]), r.choice([0, 1, 2, 8, r.getrandbits(32)])


def _setup(r):
    seed = r.getrandbits(32)
    return lambda w: _model(w, seed)


def _cb(r):
    slot = r.choice([0, 1, 13, r.getrandbits(32)])
    return {"args": [_states(r), slot, _first(6)], "setup": _setup(r)}


def _unbind(r):
    start, count = _slots(r)
    return {"args": [_states(r), start, count], "setup": _setup(r)}


def _bind(r):
    start, count = _slots(r)
    return {"args": [_states(r), start, count, ARRAY], "setup": _setup(r)}


def _dispatch(r):
    groups = [r.choice([0, 1, 64, r.getrandbits(32)]) for _ in range(3)]
    return {"args": [_states(r), *groups], "setup": _setup(r)}


def _unmap(r):
    return {"args": [_states(r), _first(6 + r.randrange(2))], "setup": _setup(r)}


def _shader(r):
    current = r.choice([SHADER_ASSET, 0x5A3140, 0])
    cs = r.choice([0, _first(8)])
    seed = r.getrandbits(32)

    def setup(w):
        _model(w, seed)
        w.write(SHADER_ASSET, struct.pack("<QQ", 0x5A3180, cs) + bytes(0x10))
    return {"args": [_states(r, current), SHADER_ASSET], "setup": setup}


def _release(r):
    held = r.random() < 0.8
    seed = r.getrandbits(32)
    return {"args": [struct.pack("<Q", _first(2) if held else 0)], "setup": lambda w: _model(w, seed)}


def _hs_buffer(r):
    seed, held = r.getrandbits(32), r.random() < 0.7

    def setup(w):
        _model(w, seed)
        from syms import va
        w.u64(va("unk_1430D60B8"), _first(6) if held else 0)
    return {"args": [_states(r)[0x40:]], "setup": setup}


def case(symbol, seed, make, n=60, ret="void"):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "inputs": [make(r) for _ in range(n)]}


CASES = [
    case("?sub_1401AC0F0@@YAPEAXPEBUComputeCmdBufState@@IPEAUID3D11Buffer@@@Z", 0xAC0F0, _cb, ret="int"),
    case("?sub_1401AC1F0@@YAXPEBUComputeCmdBufState@@II@Z", 0xAC1F0, _unbind),
    case("?sub_1401AC5E0@@YAXPEAPEAUID3D11ShaderResourceView@@@Z", 0xAC5E0, _release, 20),
    case("?sub_1401AC610@@YAXPEAPEAUID3D11UnorderedAccessView@@@Z", 0xAC610, _release, 20),
    case("?sub_1401AC640@@YAXPEBUComputeCmdBufState@@III@Z", 0xAC640, _dispatch),
    case("?sub_1401AC6E0@@YAXPEBUComputeCmdBufState@@PEAUID3D11Buffer@@@Z", 0xAC6E0, _unmap),
    case("?sub_1401ACD50@@YAXPEBUComputeCmdBufState@@IIPEBQEAUID3D11UnorderedAccessView@@@Z", 0xACD50, _bind),
    case("?sub_1401ACD90@@YAXPEAUComputeCmdBufState@@PEBUComputeShader@@@Z", 0xACD90, _shader),
    case("?sub_1401ACDD0@@YAXPEBUComputeCmdBufState@@IIPEBQEAUID3D11ShaderResourceView@@@Z", 0xACDD0, _bind),
    case("?sub_1401ABDC0@@YAXPEAUGfxCmdBufState@@@Z", 0xABDC0, _hs_buffer, 20),
]
