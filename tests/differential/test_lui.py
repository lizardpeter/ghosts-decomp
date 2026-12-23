"""Differential cases for LUI/LUI.cpp (LUI_LoadLuaFile) against the Store build: a made-up Lua state whose functions are faked
and logged with the values they are given, for modules that load and modules that don't."""
import random
import struct

from logfakes import begin, log
from syms import va

STORE = "iw6mp64_MSStore_ship"
STATE = va("iw6s@gfx_d3d/r_rendercmds.cpp@@s_backEndData") + 0x100  # in the image, so what is written to it is compared
STACK = STATE + 0x200
L = "PEAUlua_State@@"
state = {}


def _regs(mu):
    from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RCX, UC_X86_REG_RDX
    return [mu.reg_read(r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9)]


def _push(m, mu):
    _, text, size, _ = _regs(mu)
    top = struct.unpack("<Q", bytes(mu.mem_read(STATE + 0x48, 8)))[0]
    m._emulated_write(top, struct.pack("<IIQ", 4, 0, 0xAAAA0000 + state["n"]))
    m._emulated_write(STATE + 0x48, struct.pack("<Q", top + 16))
    state["n"] += 1
    return (bytes(mu.mem_read(text, size)), size)


def _getfield(m, mu):
    out, _, table, key = _regs(mu)
    mu.mem_write(out, struct.pack("<IIQ", 10, 7, 0x5EED))
    return (bytes(mu.mem_read(table, 16)), bytes(mu.mem_read(key, 16)))


def _result(mu):
    return _regs(mu)[0]


FAKES = {
    "?Sys_EnterCriticalSection@@YAXW4CriticalSection@@@Z": log("enter", "i", None, lambda m, mu: _flags(mu)),
    "?Sys_LeaveCriticalSection@@YAXW4CriticalSection@@@Z": log("leave", "i", None, lambda m, mu: _flags(mu)),
    "?Sys_IsMainThread@@YA_NXZ": log("main", "", lambda mu: state["main"]),
    "?Sys_IsServerThread@@YA_NXZ": log("server", "", lambda mu: state["server"]),
    f"?hksi_lua_pushlstring@@YAX{L}PEBD_K@Z": log("push", "q", None, _push),
    f"?hks_obj_getfield@@YA?AUHksObject@@{L}U1@1@Z": log("getfield", "", _result, _getfield),
    f"?lua_pcall@@YAH{L}HHH@Z": log("pcall", "qiii", lambda mu: state["fails"],
                                   lambda m, mu: (bytes(mu.mem_read(STATE + 0x48, 8)), bytes(mu.mem_read(STACK, 0x80)))),
    f"?hks_obj_tolstring@@YAPEBD{L}PEAUHksObject@@PEA_K@Z": log("tolstring", "qqq", 0x140807245),
    "?LUI_ReportMemoryUsage@@YAXXZ": log("memory", ""),
    "?sub_140226040@@YAXPEBD@Z": log("print", "s"),
    "?sub_140226050@@YAXPEBD@Z": log("error", "s"),
}


def _flags(mu):
    return (bytes(mu.mem_read(va("unk_143AF5D08"), 4)), bytes(mu.mem_read(va("unk_143BB99CA"), 2)))


def world(seed):
    def setup(w):
        r = random.Random(seed)
        begin(w.m)
        state.clear()
        state.update(n=0, main=r.choice([0, 1]), server=r.choice([0, 1]), fails=r.choice([0, 0, 1, -100]))
        used = r.choice([0, 1, 3])
        w.write(STATE, bytes(0x100))
        w.write(STATE + 0x48, struct.pack("<3Q", STACK + 16 * used, STACK + 16 * r.choice([0, used, used + 1, used + 1, used + 3]), STACK + 0x100))
        w.write(STATE + 0x70, struct.pack("<IIQ", 5, 0, 0x61000))
        w.write(STACK, bytes(0x100))
        w.write(va("unk_143AF5D08"), struct.pack("<i", r.choice([0, 0, 1, 2])))
        w.write(va("unk_143BB99CA"), bytes([r.choice([0, 1]), r.choice([0, 1])]))
    return setup


_r = random.Random(2542)
CASES = [{"symbol": f"?LUI_LoadLuaFile@@YA_NPEBD{L}@Z", "build": STORE, "ret": "char", "fakes": FAKES,
          "inputs": [{"args": [_r.choice([b"LUI.mp_menus.main\0", b"\0", b"x" * 300 + b"\0", 0]), STATE],
                      "setup": world(_r.getrandbits(32))} for _ in range(300)]}]
