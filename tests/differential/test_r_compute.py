"""Differential cases for the frame's compute commands against the Store build: sub_1401ACAD0 (gfx_d3d/r_compute.cpp).

backEndData points at one of s_backEndData's two buffers. Its async compute flag (0x150C68) is set or not, its
deferred context (0x150C70) is a COM model context whose FinishCommandList hands out a model command list, and its
compute command list (0x150C50) has a random base, count and heads offset. gfxCmdBufState's context is the immediate
context or another model context; the immediate context lock's state and r_flushAfterExecute (a dvar with the bool
set or not) are random. R_ProcessWorkerCmdsWithTimeout and sub_1401AC700 are faked and record their arguments (the
ComputeCmdBufState by value); the sub_1401AC700 fake can point the state's refGfxState at another draw state, whose
context is or isn't the immediate one, so the unlock that follows is decided by what the callee left there.
FinishCommandList, ExecuteCommandList, the Flush, the Release and the lock's state are compared.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, LIST = "ID3D11DeviceContext", "ID3D11CommandList"
DATA_SIZE = 0x645080
ASYNC, CONTEXT, CMDS = 0x150C68, 0x150C70, 0x150C50
DX_CONTEXT = 0x10

M = {}


def _model(w):
    def finish(call):
        call.out_object(1, LIST)
        return 0

    sigs = {(CTX, 114 * 8): "ip", (CTX, 58 * 8): "pi", (CTX, 111 * 8): "", (LIST, 2 * 8): ""}
    model = ComModel(sigs, {(CTX, 114 * 8): finish})
    model.install(w.m)
    return model


def _rec_worker_cmds(mu):
    M["m"].observed.append(("R_ProcessWorkerCmdsWithTimeout", mu.reg_read(UC_X86_REG_RCX),
                            mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF))
    return 0


def _rec_run(mu):
    state = mu.reg_read(UC_X86_REG_RCX)
    M["m"].observed.append(("sub_1401AC700", bytes(mu.mem_read(state, 0x20)), mu.reg_read(UC_X86_REG_RDX),
                            mu.reg_read(UC_X86_REG_R8)))
    if M["swap"] is not None:
        mu.mem_write(state + 8, struct.pack("<Q", M["swap"]))
    return 0


def _input(r):
    frame = r.randrange(2)
    async_compute = r.choice([0, 1])  # a bool (R_ToggleSmpFrame stores r_asyncCompute)
    used = r.choice([0, 0x6C, r.getrandbits(31), -r.randrange(1, 100)])
    base, heads = r.getrandbits(48), r.choice([0, 0x6C, r.getrandbits(31), -r.randrange(1, 0x1000)])
    draw_on_immediate = r.random() < 0.6
    swap = r.choice([None, None, "immediate", "other"])
    flush = r.choice([0, 1, 1])
    lock = (r.getrandbits(64), r.choice((0, 0, 1, 2)), r.getrandbits(32))
    data = va("s_backEndData") + frame * DATA_SIZE

    def setup(w):
        M["m"] = w.m
        model = _model(w)
        immediate, deferred, other = model.new(CTX), model.new(CTX), model.new(CTX)
        dx = va("dx")
        w.u64(dx + DX_CONTEXT, immediate)
        w.u64(dx + 0x3B68, lock[0])  # immediateContextMutex
        w.u32(dx + 0x18, lock[1])    # immediateContextLockCount
        w.u32(dx + 0x1C, lock[2])    # immediateContextThreadId
        w.u64(va("backEndData"), data)
        w.write(data + ASYNC, bytes([async_compute]))
        w.u64(data + CONTEXT, deferred)
        w.write(data + CMDS, struct.pack("<QIii", base, 0, used, heads))
        w.u64(va("gfxCmdBufState"), immediate if draw_on_immediate else other)
        w.u64(va("r_flushAfterExecute"), w.alloc(bytes(0x10) + bytes([flush]) + bytes(0x2F)))
        M["swap"] = None
        if swap:
            M["swap"] = w.alloc(struct.pack("<Q", immediate if swap == "immediate" else other) + bytes(0x38))
    return {"args": [], "setup": setup}


def case(symbol, seed, make, n, ret="void", fakes=None):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": fakes or {}, "inputs": [make(r) for _ in range(n)]}


CASES = [
    case("?sub_1401ACAD0@@YAXXZ", 0xACAD0, _input, 200,
         fakes={"?R_ProcessWorkerCmdsWithTimeout@@YAXP6AHXZH@Z": _rec_worker_cmds,
                "?sub_1401AC700@@YAXPEAUComputeCmdBufState@@PEAUGfxComputeCmdList@@PEBI@Z": _rec_run}),
]
