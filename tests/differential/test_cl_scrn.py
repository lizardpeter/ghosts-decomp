"""Differential cases for client_mp/cl_scrn_mp.cpp (SCR_UpdateScreen) against the Store build: every connection state, times
round the 16 and 33 ms limits, the reentry flag, an error and an uninitialised screen; every call the frame makes is faked
and logged."""
import random
import struct

from logfakes import begin, log
from syms import va

STORE = "iw6mp64_MSStore_ship"
LC = "W4LocalClientNum_t@@"
state = {}


def _ret(key):
    return lambda mu: state[key]


FAKES = {
    "?Sys_Milliseconds@@YAHXZ": log("Sys_Milliseconds", "", _ret("now")),
    "?Com_ErrorEntered@@YA_NXZ": log("Com_ErrorEntered", "", _ret("error")),
    "?R_BeginFrame@@YAXXZ": log("R_BeginFrame", ""),
    "?SND_InitFXSounds@@YAXXZ": log("SND_InitFXSounds", "", after=lambda m, mu: tuple(mu.mem_read(va("g_inFrontEnd"), 1))),
    f"?CL_DrawSingleFrame@@YAH{LC}I@Z": log("CL_DrawSingleFrame", "ii", _ret("refreshed"),
                                            lambda m, mu: tuple(mu.mem_read(va("updateScreenCalled"), 1))),
    f"?SCR_DrawScreenField@@YAX{LC}H@Z": log("SCR_DrawScreenField", "ii"),
    f"?CG_DrawFullScreenUI@@YAX{LC}@Z": log("CG_DrawFullScreenUI", "i"),
    f"?UI_RefreshFullscreen@@YAX{LC}@Z": log("UI_RefreshFullscreen", "i"),
    "?CG_CharacterSceneActive@@YA_NXZ": log("CG_CharacterSceneActive", "", _ret("scene")),
    "?R_DrawCharacterSceneDebug@@YAXXZ": log("R_DrawCharacterSceneDebug", ""),
    "?R_DrawBlurSceneDebug@@YAXXZ": log("R_DrawBlurSceneDebug", ""),
    "?ScrPlace_EndFrame@@YAXXZ": log("ScrPlace_EndFrame", ""),
    "?R_EndFrame@@YAXXZ": log("R_EndFrame", ""),
    "?sub_14064D030@@YAXXZ": log("sub_14064D030", ""),
    "?R_SkinCacheReachedThreshold@@YAHXZ": log("R_SkinCacheReachedThreshold", "", _ret("threshold")),
    f"?CG_FreeClientCorpse@@YAX{LC}@Z": log("CG_FreeClientCorpse", "i"),
}


def world(r):
    last = r.choice([0, 1000, -20, 2**31 - 5])
    values = {"now": last + r.choice([0, 1, 15, 16, 17, 32, 33, 34, 500, -3]), "error": r.choice([0, 0, 0, 1]),
              "refreshed": r.choice([0, 1, 7]), "scene": r.choice([0, 1]), "threshold": r.choice([0, 1])}
    conn, called = r.choice([0, 1, 5, 7, 8, 9, 10, 10, 11, -1]), r.choice([0, 0, 0, 0, 0, 1])
    init, renderer = r.choice([0, 1, 1, 1, 1]), r.choice([0, 1, 1, 1])

    def setup(w):
        begin(w.m)
        state.clear()
        state.update(values)
        w.write(va("clientUIActives") + 8, struct.pack("<i", conn))
        w.write(va("updateScreenCalled"), bytes([called]))
        w.write(va("scr_initialized"), struct.pack("<i", init))
        w.write(va("cls") + 0x108, struct.pack("<i", renderer))
        w.write(va("g_inFrontEnd"), b"\x05")
        w.write(va("iw6s@client_mp/cl_scrn_mp.cpp@@s_lastUpdateScreenTime"), struct.pack("<I", last & 0xFFFFFFFF))
    return setup


def cases(n):
    r = random.Random(972)
    return [{"args": [], "setup": world(r)} for _ in range(n)]


CASES = [{"symbol": "?SCR_UpdateScreen@@YAXXZ", "build": STORE, "ret": "void", "fakes": FAKES, "inputs": cases(800)}]
