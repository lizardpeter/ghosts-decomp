"""Differential cases for the shader prewarm against the Store build: sub_140693CB0 (gfx_d3d/r_material.cpp).

The queue (unk_14BAD2830, head unk_14BAD7030 and tail unk_14BAD7034, wrapping past 0x900 in some cases) holds a few
technique sets, some already prewarmed (flag 1) and some with flag 2. Each set has techniques in random slots of its
0x19C, some already prewarmed (0x8000), some without passes, with up to three passes whose pixel shaders were loaded
for r_rendererInUse or another renderer and whose hull and domain shaders are set or not. unk_14A2E2590 is 0 or not
and sub_14063CD00 is faked (a random answer per technique, logged). Sys_Milliseconds is faked: it advances by a
random step per call, so the 5 ms budget ends the run at different sets. R_SetVertexShader, R_SetHullAndDomainShaders,
R_SetPixelShader and Sys_Sleep are faked and logged. The event query is a COM model object whose GetData reports
S_FALSE a random number of times; CreateQuery's description, End, GetData and the Release are compared, as are the
flags written into the sets and techniques and the queue's head.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
DEVICE, CTX, QUERY = "ID3D11Device", "ID3D11DeviceContext", "ID3D11Query"
TECHNIQUE_COUNT, QUEUE = 0x19C, 0x900
TECHSET_SIZE, PASS_SIZE = 0xCF0, 0x48
HEAP = 0x00300000  # harness.py: the first buffer argument is placed here

M = {}


def _input(r):
    renderer = r.choice([0, 1, 2])
    dvar = r.choice([0, 0, 1])
    head = r.choice([0, 5, QUEUE - 2, 0x1234, 0xFFFFFFFE])
    sets = []
    for _ in range(r.choice([0, 1, 2, 3, 5])):
        techniques = {}
        for slot in r.sample(range(TECHNIQUE_COUNT), r.choice([0, 1, 3, 8])):
            passes = [(r.random() < 0.8, r.random() < 0.3, r.random() < 0.8) for _ in range(r.choice([0, 1, 1, 2, 3]))]
            techniques[slot] = (r.choice([0, 0, 0x8000, 0x10, 0x8010]), passes,
                                r.choice([renderer, renderer, renderer + 1]), r.random() < 0.3)
        sets.append((r.choice([0, 0, 1, 2, 3]), techniques))
    steps = [r.choice([0, 1, 2, 3, 6]) for _ in range(64)]
    # the sets, techniques and pixel shaders live in one buffer passed by pointer (at the harness's HEAP), so the
    # flags written into them are compared after the call
    blob = bytearray()

    def put(data):
        at = len(blob)
        blob.extend(data)
        blob.extend(bytes(-len(blob) % 16))
        return HEAP + at

    set_addrs, answers = [], {}
    for flags, techniques in sets:
        body = bytearray(TECHSET_SIZE)
        struct.pack_into("<H", body, 8, flags)
        for slot, (tflags, passes, ps_renderer, answer) in techniques.items():
            tech = bytearray(0x10 + PASS_SIZE * max(len(passes), 1))
            struct.pack_into("<HH", tech, 8, tflags, len(passes))
            for p, (hull, domain, other) in enumerate(passes):
                pixel = put(bytes(0x1C) + struct.pack("<H", ps_renderer if p == 0 else 9) + bytes(0xA))
                struct.pack_into("<QQQQQ", tech, 0x10 + p * PASS_SIZE, 0x5100 + p, 0x5200 + p,
                                 0x5300 + p if hull else 0, 0x5400 + p if domain else 0, pixel)
            t = put(tech)
            answers[t] = answer
            struct.pack_into("<Q", body, 0x10 + 8 * slot, t)
        set_addrs.append(put(body))
    pending = r.choice([0, 0, 1, 3])

    def setup(w):
        M["m"] = m = w.m
        state = {"t": 1000, "i": 0, "pending": pending, "answers": {}}

        def log(*a):
            m.observed.append(a)

        def millis(mu):
            log("Sys_Milliseconds")
            state["t"] += steps[state["i"] % len(steps)]
            state["i"] += 1
            return state["t"]

        def shader(name, n):
            def run(mu):
                regs = (mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX), mu.reg_read(UC_X86_REG_R8))
                log(name, *regs[:n])
                return 0
            return run

        def stage_config(mu):
            t = mu.reg_read(UC_X86_REG_RCX)
            log("sub_14063CD00", t)
            return 1 if state["answers"].get(t) else 0

        def sleep(mu):
            log("Sys_Sleep", mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF)
            return 0

        FAKES_NOW.update(zip(FAKE_NAMES, (millis, shader("R_SetVertexShader", 2),
                                          shader("R_SetHullAndDomainShaders", 3), shader("R_SetPixelShader", 2),
                                          stage_config, sleep)))

        def create(call):
            log("CreateQuery.desc", bytes(call.mu.mem_read(call.arg(0), 8)))
            call.out_object(1, QUERY)
            return 0

        def get_data(call):
            if state["pending"]:
                state["pending"] -= 1
                return 1
            return 0

        model = ComModel({(DEVICE, 24 * 8): "pp", (CTX, 28 * 8): "p", (CTX, 29 * 8): "ppii", (QUERY, 2 * 8): ""},
                         {(DEVICE, 24 * 8): create, (CTX, 29 * 8): get_data})
        model.install(m)
        w.u64(va("dx") + 0x08, model.new(DEVICE))
        w.u64(va("dx") + 0x10, model.new(CTX))
        w.u64(va("r_rendererInUse"), w.alloc(bytes(0x10) + struct.pack("<i", renderer) + bytes(0x2C)))
        w.u64(va("unk_14A2E2590"), w.alloc(bytes(0x10) + struct.pack("<i", dvar) + bytes(0x2C)))
        w.u32(va("unk_14BAD7030"), head)
        w.u32(va("unk_14BAD7034"), (head + len(sets)) & 0xFFFFFFFF)
        for k, t in enumerate(set_addrs):
            w.u64(va("unk_14BAD2830") + 8 * (((head + k) & 0xFFFFFFFF) % QUEUE), t)
        state["answers"].update(answers)
    return {"args": [bytes(blob)], "setup": setup}


FAKE_NAMES = ("?Sys_Milliseconds@@YAHXZ", "?R_SetVertexShader@@YAXPEAUGfxCmdBufState@@PEBUMaterialVertexShader@@@Z",
              "?R_SetHullAndDomainShaders@@YAXPEAUGfxCmdBufState@@PEBUMaterialHullShader@@PEBUMaterialDomainShader@@@Z",
              "?R_SetPixelShader@@YAXPEAUGfxCmdBufState@@PEBUMaterialPixelShader@@@Z",
              "?sub_14063CD00@@YA_NPEBUMaterialTechnique@@@Z", "?Sys_Sleep@@YAXH@Z")
FAKES_NOW = {}


def _dispatch(name):
    def run(mu):
        return FAKES_NOW[name](mu)
    return run


def case(symbol, seed, make, n, ret="void"):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": {n_: _dispatch(n_) for n_ in FAKE_NAMES},
            "inputs": [make(r) for _ in range(n)]}


CASES = [case("?sub_140693CB0@@YAHXZ", 0x3CB0, _input, 200, ret="int")]
