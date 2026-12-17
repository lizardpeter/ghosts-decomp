"""Differential cases for the watermark refresh against the Store build: sub_140186520 (cgame/cg_watermark.cpp).

Sys_Milliseconds is faked (a time at, before or past s_waterMark_lastUpdate + 333). sub_14054BBF0 is faked: it
records its flags and the values its outputs start with, then succeeds (with a 64- or 128-bit id) or fails.
Image_Register is faked and hands out an image whose texture is a COM model resource and whose size is 192x16 or not;
Com_Error is faked. Sys_IsMainThread is faked (main thread or not) and Sys_LoadingKeepAlive records its calls.
GetDesc writes a random description, CreateTexture2D records the description it gets and hands out a model texture,
Map hands out a block with a random row pitch; sub_140186050 is faked and records the draw state (its image pointer
as the mapping or not) and writes into the mapping, which Unmap logs. s_waterMark and its time are compared.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RSP

from com import ComModel
from syms import va

STORE = "iw6mp64_MSStore_ship"
DEVICE, CTX, RES = "ID3D11Device", "ID3D11DeviceContext", "ID3D11Resource"
DX_DEVICE, DX_CONTEXT = 0x08, 0x10
IMAGE = 0x00500000  # harness.py SCRATCH: the setup's first allocation

M = {}


def _u(mu, a, n):
    return bytes(mu.mem_read(a, n))


def _input(r):
    last = r.getrandbits(30)
    now = last + r.choice([333, 334, 332, 0, 5000, -100])
    ok = r.random() < 0.7
    ids = (r.getrandbits(32), r.getrandbits(32), r.getrandbits(64), r.choice([0, r.getrandbits(64)]), r.getrandbits(64))
    size = r.choice([(192, 16)] * 5 + [(192, 32), (128, 16)])
    pitch = r.choice([768, 768, 1024])
    main = r.random() < 0.5
    timeouts = r.choice([0, 0, 1, 3])
    old = bytes(r.getrandbits(8) for _ in range(0x20))
    desc = struct.pack("<11I", size[0], size[1], 1, 1, 87, 1, 0, 0, 8, 0, r.getrandbits(4))

    def setup(w):
        M["m"] = m = w.m

        def log(*a):
            m.observed.append(a)

        def millis(mu):
            log("Sys_Milliseconds")
            return now & 0xFFFFFFFF

        def info(mu):
            sp = mu.reg_read(UC_X86_REG_RSP)
            p5, p6 = struct.unpack("<QQ", _u(mu, sp + 0x28, 16))
            outs = (mu.reg_read(UC_X86_REG_RDX), mu.reg_read(UC_X86_REG_R8), mu.reg_read(UC_X86_REG_R9), p5, p6)
            log("sub_14054BBF0", mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF,
                _u(mu, outs[0], 4), _u(mu, outs[1], 4), _u(mu, outs[2], 8), _u(mu, outs[3], 8), _u(mu, outs[4], 8))
            if ok:
                mu.mem_write(outs[0], struct.pack("<I", ids[0]))
                mu.mem_write(outs[1], struct.pack("<I", ids[1]))
                mu.mem_write(outs[2], struct.pack("<Q", ids[2]))
                mu.mem_write(outs[3], struct.pack("<Q", ids[3]))
                mu.mem_write(outs[4], struct.pack("<Q", ids[4]))
            return 1 if ok else 0

        def register(mu):
            log("Image_Register", m.read_cstr(mu.reg_read(UC_X86_REG_RCX)), mu.reg_read(UC_X86_REG_RDX) & 0xFF,
                mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF)
            return IMAGE

        def com_error(mu):
            log("Com_Error", mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF, m.read_cstr(mu.reg_read(UC_X86_REG_RDX)))
            return 0

        def is_main(mu):
            log("Sys_IsMainThread")
            return 1 if main else 0

        waits = {"left": timeouts}

        def keep_alive(mu):
            log("Sys_LoadingKeepAlive")
            return 0

        def wait(mu):
            # not logged: the handler stays installed for later tests, where it is the default (returns 0) once
            # its timeouts are used up
            if (mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF) == 1 and waits["left"]:
                waits["left"] -= 1
                mu.reg_write(UC_X86_REG_RAX, 0x102)  # WAIT_TIMEOUT

        def draw(mu):
            state = mu.reg_read(UC_X86_REG_RCX)
            data, linear, pitch_, image = struct.unpack("<Q?3xIQ", _u(mu, state, 0x18))
            log("sub_140186050", data == M.get("block"), linear, pitch_, image)
            if data == M.get("block"):
                mu.mem_write(data, bytes((i * 7 + 3) & 0xFF for i in range(pitch * 16)))
            return 0

        M["fakes_state"] = (millis, info, register, com_error, is_main, keep_alive, draw)

        def get_desc(call):
            call.write(call.arg(0), desc)

        def create(call):
            log("CreateTexture2D.desc", _u(call.mu, call.arg(0), 0x2C), call.arg(1))
            call.out_object(2, RES)
            return 0

        def map_(call):
            block = call.model.alloc(bytes(pitch * 16), call.mu)
            M["block"] = block
            call.mu.mem_write(call.arg(4), struct.pack("<QII", block, pitch, pitch * 16))
            return 0

        def unmap(call):
            log("Unmap.data", _u(call.mu, M["block"], pitch * 16))
            return 0

        model = ComModel({(RES, 10 * 8): "p", (DEVICE, 5 * 8): "ppp", (CTX, 14 * 8): "piiip", (CTX, 15 * 8): "pi",
                          (CTX, 47 * 8): "pp", (RES, 2 * 8): ""},
                         {(RES, 10 * 8): get_desc, (DEVICE, 5 * 8): create, (CTX, 14 * 8): map_,
                          (CTX, 15 * 8): unmap})
        model.install(m)
        m.on_import("kernel32.dll!WaitForSingleObject", wait)
        w.u64(va("dx") + DX_DEVICE, model.new(DEVICE))
        w.u64(va("dx") + DX_CONTEXT, model.new(CTX))
        image = bytearray(0x68)
        struct.pack_into("<Q", image, 0, model.new(RES))
        struct.pack_into("<HH", image, 0x2C, *size)
        assert w.alloc(bytes(image)) == IMAGE
        w.u32(va("s_waterMark_lastUpdate"), last)
        w.write(va("s_waterMark"), old)
        M.pop("block", None)
        FAKES_NOW.update(zip(FAKE_NAMES, M["fakes_state"]))
    return {"args": [], "setup": setup}


FAKE_NAMES = ("?Sys_Milliseconds@@YAHXZ", "?sub_14054BBF0@@YAHHPEAI0PEA_K11@Z",
              "?Image_Register@@YAPEAUGfxImage@@PEBDEH@Z", "?Com_Error@@YAXW4errorParm_t@@PEBDZZ",
              "?Sys_IsMainThread@@YA_NXZ", "?Sys_LoadingKeepAlive@@YAXXZ",
              "?sub_140186050@@YAXPEAUWatermarkDrawState@@@Z")
FAKES_NOW = {}


def _dispatch(name):
    def run(mu):
        return FAKES_NOW[name](mu)
    return run


def case(symbol, seed, make, n, ret="void"):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": {n_: _dispatch(n_) for n_ in FAKE_NAMES},
            "inputs": [make(r) for _ in range(n)]}


CASES = [case("?sub_140186520@@YAXXZ", 0x6520, _input, 120)]
