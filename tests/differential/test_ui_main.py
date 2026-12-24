"""Differential cases for ui_mp/ui_main_mp.cpp (UI_RefreshViewport, with UI_DrawBuildNumber in it) against the Store build:
everything it calls is faked and logged."""
import random
import struct

from logfakes import begin, log
from syms import va

STORE = "iw6mp64_MSStore_ship"
LC = "W4LocalClientNum_t@@"
CTX = va("unk_149A9A380", STORE)
state = {}
_ret = lambda key: lambda mu: state[key]
FAKES = {
    f"?sub_140345280@@YA_N{LC}@Z": log("sub_140345280", "i", _ret("removed")),
    f"?LUI_IsMenuOpenAndVisible@@YAH{LC}PEBD@Z": log("LUI_IsMenuOpenAndVisible", "is", _ret("luiOpen")),
    f"?LUI_CoD_IsLUIKeyCatcherActive@@YA_N{LC}@Z": log("LUI_CoD_IsLUIKeyCatcherActive", "i", _ret("luiKeys")),
    "?LUI_OpenModalPopup@@YAXHPEBDPEAUlua_State@@@Z": log("LUI_OpenModalPopup", "isq"),
    "?Menus_FindByName@@YAPEAUmenuDef_t@@PEBUUiContext@@PEBD@Z": log("Menus_FindByName", "qs", _ret("menu")),
    "?Menus_MenuIsInStack@@YAHPEAUUiContext@@PEAUmenuDef_t@@@Z": log("Menus_MenuIsInStack", "qq", _ret("inStack")),
    "?Menus_OpenByName@@YAHPEAUUiContext@@PEBD@Z": log("Menus_OpenByName", "qs", 1),
    "?Menu_IsVisible@@YA_NPEAUUiContext@@PEAUmenuDef_t@@@Z": log("Menu_IsVisible", "qq", _ret("visible")),
    "?Menu_GetFocused@@YAPEAUmenuDef_t@@PEAUUiContext@@@Z": log("Menu_GetFocused", "q", _ret("focused")),
    "?Menu_PaintViewport@@YAXPEAUUiContext@@@Z": log("Menu_PaintViewport", "q"),
    "?CL_AllLocalClientsDisconnected@@YA_NXZ": log("CL_AllLocalClientsDisconnected", "", _ret("disconnected")),
    f"?CL_ControllerIndexFromClientNum@@YAH{LC}@Z": log("CL_ControllerIndexFromClientNum", "i", 3),
    f"?Key_AddCatcher@@YAX{LC}H@Z": log("Key_AddCatcher", "ii"),
    f"?Key_RemoveCatcher@@YAX{LC}H@Z": log("Key_RemoveCatcher", "ii"),
    f"?Key_IsCatcherActive@@YA_N{LC}H@Z": log("Key_IsCatcherActive", "ii", _ret("catcher")),
    "?UI_FormattedBuildNumber@@YAPEBDXZ": log("UI_FormattedBuildNumber", "", 0x140807245),
    "?ScrPlace_HiResGetScaleY@@YAMXZ": log("ScrPlace_HiResGetScaleY", "", lambda mu: _float(mu, state["hires"])),
    f"?ScrPlace_GetActivePlacement@@YAPEBUScreenPlacement@@{LC}@Z": log("ScrPlace_GetActivePlacement", "i", lambda mu: state["place"]),
    "?Dvar_GetBool@@YA_NPEBD@Z": log("Dvar_GetBool", "s", _ret("bypass")),
}


def _float(mu, x):
    from unicorn.x86_const import UC_X86_REG_XMM0
    mu.reg_write(UC_X86_REG_XMM0, struct.unpack("<I", struct.pack("<f", x))[0])


def _stack(kinds):
    """The arguments from the fifth on (f float, i int, q pointer) and the floats in registers, as text for the log."""
    def read(m, mu):
        from unicorn.x86_const import UC_X86_REG_RSP, UC_X86_REG_XMM1, UC_X86_REG_XMM2, UC_X86_REG_XMM3
        sp = mu.reg_read(UC_X86_REG_RSP)
        out = [mu.reg_read(r) & 0xFFFFFFFF for r in (UC_X86_REG_XMM1, UC_X86_REG_XMM2, UC_X86_REG_XMM3)] if kinds[0] == "r" else []
        for i, k in enumerate(kinds.lstrip("r")):
            raw = bytes(mu.mem_read(sp + 0x28 + 8 * i, 8))
            out.append(raw.hex() if k == "q" else raw[:4].hex())
        return tuple(out)
    return read


FAKES["?UI_DrawText@@YAXPEBUScreenPlacement@@PEBDHPEAUFont_s@@MMHHMQEBMH@Z"] = log("UI_DrawText", "qsiq", None, _stack("ffiifqi"))
FAKES["?UI_DrawHandlePic@@YAXPEBUScreenPlacement@@MMMMHHQEBMPEAUMaterial@@@Z"] = log("UI_DrawHandlePic", "q", None, _stack("rfiiqq"))


def world(seed):
    def setup(w):
        r = random.Random(seed)
        begin(w.m)
        state.clear()
        for key in ("luiOpen", "luiKeys", "inStack", "visible", "focused", "catcher", "bypass"):
            state[key] = r.choice([0, 1])
        state.update(removed=r.choice([0, 1, 1]), menu=r.choice([0, 0x777, 0x777]), disconnected=r.choice([0, 1, 1]),
                     hires=r.choice([1.0, 1.5]), place=w.alloc(struct.pack("<28f", *(r.uniform(0.5, 3) for _ in range(28)))))
        w.write(va("unk_149A9A375"), bytes([r.choice([0, 1, 1])]))
        w.write(CTX, struct.pack("<ifiiffii", 0, 1.0, 5, 6, r.uniform(0, 640), r.uniform(0, 480), 7, r.choice([0, 1, 1])))
        w.write(CTX + 0x1438, struct.pack("<i", r.choice([0, 1, 5, -1])))
        w.write(va("unk_149A9E878"), struct.pack("<i", r.choice([0, 6, 1])))
        w.write(va("clientUIActives") + 8, struct.pack("<i", r.choice([0, 0, 0, 10])))
        w.u64(va("unk_143AF5CF0"), 0x4444)
        dvar = lambda *v: w.alloc(bytes(0x10) + struct.pack("<4f", *(v + (0.0,) * 4)[:4]) + bytes(64))
        w.u64(va("ui_buildLocation"), dvar(-60.0, r.choice([460.0, 1.0])))
        w.u64(va("ui_buildSize"), dvar(r.choice([0.3, 0.1, 0.6, 0.0])))
        for name, value in (("ui_smallFont", 0.25), ("ui_bigFont", 0.4), ("ui_extraBigFont", 0.55)):
            w.u64(va(name), dvar(value * r.choice([1.0, 1.0, 3.0])))
        for i, name in enumerate(("unk_1499EF790", "unk_1499EF798", "unk_1499EF7B0", "unk_1499EF7B8", "unk_1499EF758")):
            w.u64(va(name), 0x9000 + i)
    return setup


_r = random.Random(1171)
CASES = [{"symbol": f"?UI_RefreshViewport@@YAX{LC}@Z", "build": STORE, "ret": "void", "fakes": FAKES,
          "inputs": [{"args": [0], "setup": world(_r.getrandbits(32))} for _ in range(1500)]}]
