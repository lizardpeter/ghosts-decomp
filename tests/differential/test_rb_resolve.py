"""Differential cases for the resolves and a deferred context's command list against the Store build: R_Resolve and
sub_14067B450 (gfx_d3d/rb_backend.cpp), sub_1406050B0.

R_Resolve: the context's state (gfxCmdBufState) has a render target id whose resolved colour view is a COM model
view; GetResource hands out a model resource and GetDesc a random format, and the image's base map is a model
resource or NULL. ResolveSubresource on dx.immediateContext and the Release of the view's resource are compared.
sub_14067B450 does the same from a target passed by pointer (its multisampled colour view) on a context passed in.
sub_1406050B0: FinishCommandList on the entry's deferred context hands out a model command list, written into the
entry, which is passed by pointer and compared after the call.
sub_14067D8B0: one of s_backEndData's two buffers, a list index whose recorded count is zero or not and whose
command list is a model object, the immediate context lock's state and r_flushAfterExecute (a dvar with the bool
set or not); sub_14066C9C0 is faked and records its arguments, so ExecuteCommandList, the Flush, the Release and
the cleared list are compared.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, RES, VIEW, LIST = "ID3D11DeviceContext", "ID3D11Resource", "ID3D11View", "ID3D11CommandList"
TARGET_SIZE, PAIR_SIZE, COLOR = 0x50, 0x20, 0x08
RENDER_TARGET_ID = 0x2364
DX_CONTEXT = 0x10
OBJECTS = 0x008A0000  # com.py: objects are handed out from here, 0x40 bytes each, in creation order
FORMATS = (2, 10, 24, 26, 28, 29, 87, 91, 0x60)

M = {}


def _model(w, fmt):
    def get_desc(call):
        call.write(call.arg(0), struct.pack("<II", fmt, 4) + bytes(12))
        return None

    def finish(call):
        call.out_object(1, LIST)
        return 0

    sigs = {(VIEW, 7 * 8): "p", (VIEW, 8 * 8): "p", (RES, 2 * 8): "", (CTX, 57 * 8): "pipii", (CTX, 114 * 8): "ip",
            (CTX, 58 * 8): "pi", (CTX, 111 * 8): "", (LIST, 2 * 8): ""}
    results = {(VIEW, 7 * 8): lambda call: call.out_object(0, RES) and None, (VIEW, 8 * 8): get_desc,
               (CTX, 114 * 8): finish}
    model = ComModel(sigs, results)
    model.install(w.m)
    return model


def _image(r, first_object):
    base = r.choice([first_object, first_object, 0])
    return struct.pack("<3Q", base, r.getrandbits(48), 0) + bytes(r.getrandbits(8) for _ in range(0x68 - 0x18)), base


def _resolve_input(r):
    target = r.choice([1, 3, 6, 13, 72, r.randrange(387)])
    fmt = r.choice(FORMATS)
    image, base = _image(r, OBJECTS + 0x40 * 2)  # objects: the immediate context, the view, then the image's base map
    context = struct.pack("<QQ", va("gfxCmdBufSourceState"), va("gfxCmdBufState"))

    def setup(w):
        model = _model(w, fmt)
        w.u64(va("dx") + DX_CONTEXT, model.new(CTX))
        w.u64(va("gfxRenderTargets") + target * TARGET_SIZE + COLOR, model.new(VIEW))
        if base:
            model.new(RES)
        w.u32(va("gfxCmdBufState") + RENDER_TARGET_ID, target)
    return {"args": [context, image], "setup": setup}


def _resolve_ms_input(r):
    fmt = r.choice(FORMATS)
    image, base = _image(r, OBJECTS + 0x40 * 2)  # objects: the context, the multisampled view, the image's base map
    target = bytearray(r.getrandbits(8) for _ in range(TARGET_SIZE))
    struct.pack_into("<Q", target, PAIR_SIZE + COLOR, OBJECTS + 0x40)

    def setup(w):
        model = _model(w, fmt)
        model.new(CTX)
        model.new(VIEW)
        if base:
            model.new(RES)
    return {"args": [OBJECTS, bytes(target), image], "setup": setup}


def _finish_input(r):
    entry = struct.pack("<QQ", OBJECTS, r.choice([0, r.getrandbits(48)])) + bytes(r.getrandbits(8) for _ in range(8))

    def setup(w):
        _model(w, 0).new(CTX)
    return {"args": [entry], "setup": setup}


DATA_SIZE, DYNAMIC, COUNTS, LISTS = 0x645080, 0x1508E0, 0x448, 0x550


def _rec_list(mu):
    M["m"].observed.append(("sub_14066C9C0", mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF))
    return 0


def _execute_input(r):
    frame = r.randrange(2)
    index = r.choice([0, 13, 16, 49, 50, 64, r.randrange(65)])
    count = r.choice([0, 0, 1, r.randrange(1, 4000)])
    flush = r.choice([0, 1, 1])
    lock = (r.getrandbits(64), r.choice((0, 0, 1, 2)), r.getrandbits(32))
    data = va("s_backEndData") + frame * DATA_SIZE

    def setup(w):
        M["m"] = w.m
        model = _model(w, 0)
        dx = va("dx")
        w.u64(dx + DX_CONTEXT, model.new(CTX))
        w.u64(dx + 0x3B68, lock[0])  # immediateContextMutex
        w.u32(dx + 0x18, lock[1])    # immediateContextLockCount
        w.u32(dx + 0x1C, lock[2])    # immediateContextThreadId
        w.u32(data + DYNAMIC + COUNTS + 4 * index, count)
        w.u64(data + DYNAMIC + LISTS + 0x18 * index + 8, model.new(LIST))
        w.u64(va("r_flushAfterExecute"), w.alloc(bytes(0x10) + bytes([flush]) + bytes(0x2F)))
    return {"args": [data, index], "setup": setup}


def case(symbol, seed, make, n, ret="void", fakes=None):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": fakes or {}, "inputs": [make(r) for _ in range(n)]}


CASES = [
    case("?R_Resolve@@YAXUGfxCmdBufContext@@PEAUGfxImage@@@Z", 0x9260, _resolve_input, 120),
    case("?sub_14067B450@@YAXPEAUID3D11DeviceContext@@PEAUGfxRenderTarget@@PEAUGfxImage@@@Z", 0xB450,
         _resolve_ms_input, 120),
    case("?sub_1406050B0@@YAXPEAUGfxDeferredContext@@@Z", 0x50B0, _finish_input, 40),
    case("?sub_14067D8B0@@YA_NPEAUGfxBackEndData@@I@Z", 0xD8B0, _execute_input, 120, ret="char",
         fakes={"?sub_14066C9C0@@YAXPEAUGfxBackEndData@@I@Z": _rec_list}),
]


# ---- sub_14067D9A0: bind a render target on the back end's state and clear it --------------------------------------

def _rec_set_target(mu):
    source, state = struct.unpack("<QQ", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RCX), 16)))
    M["m"].observed.append(("R_SetRenderTarget", source, state, mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF))
    return 0


def _clear_target_input(r):
    import d3dctx
    target = r.choice([1, 3, 6, 13, 72, r.randrange(387)])
    flags = r.choice([0, 1, 2, 3, 4, 5, 6, 7, 0x10, 0x17, r.getrandbits(32)])
    color = struct.pack("<4I", *(r.getrandbits(32) for _ in range(4)))
    depth = r.choice((0.0, 1.0, r.uniform(-2, 2)))
    stencil = r.getrandbits(8)
    rtv_on, dsv_on = r.random() < 0.7, r.random() < 0.7

    def setup(w):
        model = d3dctx.install(w)
        rtv, dsv = model.new(d3dctx.VIEW), model.new(d3dctx.VIEW)
        model.bound_rtv = rtv if rtv_on else 0
        model.bound_dsv = dsv if dsv_on else 0
        w.u64(va("gfxCmdBufState"), model.ctx)
        M["m"] = w.m
    return {"args": [target, flags, color, ("f", depth), stencil], "setup": setup}


CASES += [case("?sub_14067D9A0@@YAXW4GfxRenderTargetId@@IPEBMME@Z", 0xD9A0, _clear_target_input, 200,
               fakes={"?R_SetRenderTarget@@YAXUGfxCmdBufContext@@W4GfxRenderTargetId@@@Z": _rec_set_target})]


# ---- sub_1406967E0: the frame read back instead of presented --------------------------------------------------------

DEVICE = "ID3D11Device"


def _readback_input(r):
    import d3dctx
    desc = struct.pack("<5I", r.randrange(1, 4096), r.randrange(1, 4096), r.choice([1, 1, 3]), 1,
                       r.choice([28, 29, 87, 91, 10, 24])) + struct.pack("<2I", r.choice([1, 4]), 0) + \
        struct.pack("<4I", r.choice([0, 1]), r.choice([0x20, 0x28, 0xA8]), r.getrandbits(32), r.getrandbits(32))
    staged = r.random() < 0.4
    create_fails = r.random() < 0.1
    handles = (r.getrandbits(32), r.getrandbits(32))
    stale = r.getrandbits(48)

    def get_desc(call):
        call.write(call.arg(0), desc)

    def create(call):
        M["m"].observed.append(("CreateTexture2D.desc", bytes(call.mu.mem_read(call.arg(0), 0x2C)), call.arg(1)))
        if create_fails:
            return 0x8007000E
        call.out_object(2, d3dctx.RES)
        return 0

    def setup(w):
        M["m"] = w.m
        model = d3dctx.install(w, extra_sigs={(d3dctx.VIEW, 7 * 8): "p", (d3dctx.RES, 10 * 8): "p",
                                              (DEVICE, 5 * 8): "ppp", (DEVICE, 2 * 8): ""},
                               extra_results={(d3dctx.VIEW, 7 * 8): lambda call: call.out_object(0, d3dctx.RES) and None,
                                              (d3dctx.RES, 10 * 8): get_desc, (DEVICE, 5 * 8): create})
        M["rtv"] = model.new(d3dctx.VIEW)
        for name in ("SetEvent", "WaitForSingleObject"):
            w.m.on_import(f"kernel32.dll!{name}", lambda mu, name=name: M["m"].observed.append(
                (name, mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF)))
        w.u64(va("dx") + 0x08, model.new(DEVICE))
        w.u64(va("unk_14BAD7080"), model.new(d3dctx.RES) if staged else 0)
        w.u64(va("unk_14BAD7070"), handles[0])
        w.u64(va("unk_14BAD7078"), handles[1])
        w.u64(va("unk_14BAD7090"), stale)
    return {"args": [OBJECTS, OBJECTS + 0x40], "setup": setup}


CASES += [case("?sub_1406967E0@@YAXPEAUID3D11DeviceContext@@PEAUID3D11RenderTargetView@@@Z", 0x67E0,
               _readback_input, 150)]


# ---- sub_140696900: the read-back frame's staging copy released ------------------------------------------------------

def _release_input(r):
    import d3dctx

    def setup(w):
        M["m"] = w.m
        model = d3dctx.install(w)
        model.new(d3dctx.VIEW)
        w.u64(va("unk_14BAD7080"), model.new(d3dctx.RES))
    return {"args": [r.choice([OBJECTS, 0, r.getrandbits(47)]), r.choice([OBJECTS + 0x40, 0, r.getrandbits(47)])],
            "setup": setup}


CASES += [case("?sub_140696900@@YAXPEAUID3D11DeviceContext@@PEAUID3D11RenderTargetView@@@Z", 0x6900,
               _release_input, 20)]
