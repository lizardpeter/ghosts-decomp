"""Differential cases for the back end's command list step against the Store build: sub_140670A10
(gfx_d3d/rb_backend.cpp).

backEndData points at a block holding only the fields from +0x150C00 on: the reactive motion pool (its constants and
buffers placed in scratch memory 0xD9000 apart, a random count up to 4), the skinned cache (used or not, with a total
above or below it), the compute skinning flag, the debug view flags and index, the view infos and finishReady. The
immediate context is a COM model object: each Map hands out a block whose contents Unmap logs, and the skinned
cache copy is compared with its box. Every callee is a logged fake; sub_140679040 takes the lock when the state draws
on the immediate context as the real one does, and Sys_Sleep, after a random number of calls, releases the spin lock
and the 0x2B waiters the way the other threads would. The spin lock, the streaming update state, the frame pointer,
the waiter count, unk_140BCB000 and dx's lock count are compared as image globals.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
CTX, RES = "ID3D11DeviceContext", "ID3D11Resource"
DATA_BASE = 0x150C00
MOTION = 0x00520000  # in harness.py's SCRATCH (0x500000-0x600000), past the setup's small allocations
MOTION_CBS = MOTION + 0xD9000
VIEW_INFOS = 0x6E6E0000

M = {}


def _input(r):
    count = r.choice([0, 1, 2, 4])
    constants = bytes(r.getrandbits(8) for _ in range(count * 0x100))
    used = r.choice([0, 0, r.randint(1, 5000)])
    total = r.choice([used, used + r.randint(1, 100), max(1, used - r.randint(0, used))])
    compute = r.choice([0, 0, 1])
    debug = (r.choice([0, 0, 1]), r.randint(0, 9), r.choice([0, 0, 1]))
    multi_gpu = r.choice([0, 1])
    finish = r.choice([0, 1, 1, 1])
    immediate = r.choice([True, True, False])
    frame = r.choice([0, 0x4D4D0000])
    lock = r.choice([0, 0, 1])
    stream = r.choice([0, 1, 1, 2])
    waiters = r.choice([0, 0, 1])
    libraries = (r.choice([0, 1]), r.choice([0, 1]))
    sleeps = [r.randint(1, 3) for _ in range(4)]

    def setup(w):
        M["m"] = m = w.m

        def log(*a):
            m.observed.append(a)

        def simple(name, ret=0, regs=()):
            def run(mu):
                log(name, *(mu.reg_read(x) for x in regs))
                return ret
            return run

        def begin_state(mu):
            state = mu.reg_read(UC_X86_REG_RCX)
            log("sub_140679040", state)
            device = struct.unpack("<Q", bytes(mu.mem_read(state, 8)))[0]
            if device == struct.unpack("<Q", bytes(mu.mem_read(va("dx") + 0x10, 8)))[0]:
                lock_count = struct.unpack("<i", bytes(mu.mem_read(va("dx") + 0x18, 4)))[0]
                mu.mem_write(va("dx") + 0x18, struct.pack("<i", lock_count + 1))
            return 0

        budget = {"left": list(sleeps)}

        def sleep(mu):
            log("Sys_Sleep", mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF)
            left = budget["left"]
            left[0] -= 1
            if left[0] <= 0:
                left.pop(0)
                if not left:
                    left.append(1)
                mu.mem_write(va("unk_14A37D5A8"), struct.pack("<i", 0))
                mu.mem_write(va("unk_14BACB588"), struct.pack("<i", 0))
            return 0

        M["fakes_state"] = {
            "?sub_140679040@@YAXPEAUGfxCmdBufState@@@Z": begin_state,
            "?R_ShutdownCmdBufState@@YAXPEAUGfxCmdBufState@@@Z": simple("R_ShutdownCmdBufState", 0, (UC_X86_REG_RCX,)),
            "?sub_14067BAD0@@YAXPEAUGfxViewInfo@@@Z": simple("sub_14067BAD0", 0, (UC_X86_REG_RCX,)),
            "?sub_14067CB90@@YAXXZ": simple("sub_14067CB90"),
            "?sub_140602980@@YAXXZ": simple("sub_140602980"),
            "?sub_14062CE00@@YAXXZ": simple("sub_14062CE00"),
            "?R_ProcessWorkerCmdsWithTimeout@@YAXP6AHXZH@Z":
                simple("R_ProcessWorkerCmdsWithTimeout", 0, (UC_X86_REG_RCX, UC_X86_REG_RDX)),
            "?sub_1401AAE40@@YAHXZ": simple("sub_1401AAE40", libraries[0]),
            "?sub_1401AA5E0@@YAXXZ": simple("sub_1401AA5E0"),
            "?sub_1401AAE60@@YAHXZ": simple("sub_1401AAE60", libraries[1]),
            "?sub_1401AEF60@@YAXXZ": simple("sub_1401AEF60"),
            "?sub_14046F660@@YAXXZ": simple("sub_14046F660"),
            "?sub_14046F720@@YAXXZ": simple("sub_14046F720"),
            "?Sys_Sleep@@YAXH@Z": sleep,
        }
        FAKES_NOW.update(M["fakes_state"])

        def map_(call):
            block = call.model.alloc(bytes(0x100), call.mu)
            M["block"] = block
            call.mu.mem_write(call.arg(4), struct.pack("<QII", block, 0x100, 0x100))
            return 0

        def unmap(call):
            log("Unmap.data", bytes(call.mu.mem_read(M["block"], 0x100)))
            return 0

        model = ComModel({(CTX, 14 * 8): "piiip", (CTX, 15 * 8): "pi", (CTX, 46 * 8): "piiiipip"},
                         {(CTX, 14 * 8): map_, (CTX, 15 * 8): unmap}, {(CTX, 46 * 8): {7: 24}})
        model.install(m)
        context = model.new(CTX)
        w.u64(va("dx") + 0x10, context)
        w.u64(va("gfxCmdBufState"), context if immediate else model.new(CTX))

        w.write(MOTION, constants)
        for i in range(count):
            w.u64(MOTION_CBS + 8 * i, model.new(RES))
        cache = w.alloc(struct.pack("<iiQQQQQ", used, total, model.new(RES), 0, model.new(RES), 0, 0))
        block = bytearray(0x900)
        struct.pack_into("<Q", block, 0x150C40 - DATA_BASE, cache)
        struct.pack_into("<B", block, 0x150C69 - DATA_BASE, compute)
        struct.pack_into("<Qi", block, 0x150C80 - DATA_BASE, MOTION, count)
        struct.pack_into("<Ii", block, 0x150CE8 - DATA_BASE, debug[1], debug[0])
        struct.pack_into("<i", block, 0x150CFC - DATA_BASE, debug[2])
        struct.pack_into("<Q", block, 0x150D08 - DATA_BASE, VIEW_INFOS)
        struct.pack_into("<i", block, 0x151460 - DATA_BASE, finish)
        base = w.alloc(bytes(block))
        w.u64(va("backEndData"), base - DATA_BASE)
        w.u64(va("r_multiGPU"), w.alloc(bytes(0x10) + bytes([multi_gpu]) + bytes(0x2F)))
        w.u64(va("unk_14A37D5A0"), frame)
        w.u32(va("unk_14A37D5A8"), lock)
        w.u32(va("unk_14A2ED208"), stream)
        w.u32(va("unk_14BACB588"), waiters)
        w.u32(va("unk_140BCB000"), 7)
    return {"args": [], "setup": setup}


FAKE_NAMES = ("?sub_140679040@@YAXPEAUGfxCmdBufState@@@Z", "?R_ShutdownCmdBufState@@YAXPEAUGfxCmdBufState@@@Z",
              "?sub_14067BAD0@@YAXPEAUGfxViewInfo@@@Z", "?sub_14067CB90@@YAXXZ", "?sub_140602980@@YAXXZ",
              "?sub_14062CE00@@YAXXZ", "?R_ProcessWorkerCmdsWithTimeout@@YAXP6AHXZH@Z", "?sub_1401AAE40@@YAHXZ",
              "?sub_1401AA5E0@@YAXXZ", "?sub_1401AAE60@@YAHXZ", "?sub_1401AEF60@@YAXXZ", "?sub_14046F660@@YAXXZ",
              "?sub_14046F720@@YAXXZ", "?Sys_Sleep@@YAXH@Z")
FAKES_NOW = {}


def _dispatch(name):
    def run(mu):
        return FAKES_NOW[name](mu)
    return run


def case(symbol, seed, make, n, ret="void"):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": {n_: _dispatch(n_) for n_ in FAKE_NAMES},
            "inputs": [make(r) for _ in range(n)]}


CASES = [case("?sub_140670A10@@YAXXZ", 0x0A10, _input, 200)]
