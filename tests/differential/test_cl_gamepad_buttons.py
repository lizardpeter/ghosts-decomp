"""Differential cases for the gamepad buttons against the Store build (client/cl_gamepad.cpp: CL_GamepadButtonEvent; its
caller Key_ClearStates, client/cl_keys.cpp). The state and the logged fakes are test_cl_keys_events.py's, with the
d-pad's and the menus' repeat times, what the cgame does with a button, and CL_KeyEvent, which takes every other key.
"""
import random
import struct

import test_cl_keys_events as keys
from syms import static, va

STORE = "iw6mp64_MSStore_ship"
BUTTONS = [1, 2, 3, 4, 5, 6, 0xE, 0xF, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x1C, 0x1D, 0x1E, 0x1F]
CLIENT = "W4LocalClientNum_t@@"



def _event_input(r):
    base = keys._state(r)
    now = r.randint(0, 5000)
    ui = struct.pack("<iii", now + r.choice([-10, 0, 10]), now + r.choice([-10, 0, 1, 10]),
                     r.choice([0, 0x14, 0x15, 0x16, 0x17, 5]))
    multi, debounce = r.choice([0, 0, 1]), r.choice([0, 100, 250, -5])
    delays = {b"gpad_menu_scroll_delay_first": r.choice([420, 0]), b"gpad_menu_scroll_delay_rest_start": r.choice([210, 50]),
              b"gpad_menu_scroll_delay_rest_end": r.choice([50, 0]), b"gpad_menu_scroll_delay_rest_accel": r.choice([2, 30])}
    key = r.choice(BUTTONS) if r.random() < 0.9 else r.randint(0, 255)

    def setup(w):
        base(w)
        w.write(va("clientUIActives") + 0xC, ui)  # nextScrollTime, dpadNextTime, dpadLatestKey
        w.u32(va("cl_multi_gamepads_enabled"), multi)
        dvar = w.alloc(bytes(0x60))
        w.write(dvar + 0x10, struct.pack("<i", debounce))
        w.u64(va("gpad_dpadDebounceTime"), dvar)
        w.u32(static("client/cl_gamepad.cpp", "lastGamepadEventTimeGlobal"), 77)

    def dvar_int(mu):
        from unicorn.x86_const import UC_X86_REG_RCX
        return delays[keys.CURRENT["m"].read_cstr(mu.reg_read(UC_X86_REG_RCX))] & 0xFFFFFFFF
    fakes = {
        "?Sys_Milliseconds@@YAHXZ": keys._fake("Sys_Milliseconds", "", now),
        "?Dvar_GetInt@@YAHPEBD@Z": dvar_int,
        "?CL_KeyEvent@@YAX" + CLIENT + "HHI@Z": keys._fake("CL_KeyEvent", "iiii"),
        "?CG_TranslateGamepadButton@@YA_N" + CLIENT + "HH@Z": keys._fake("CG_TranslateGamepadButton", "iii",
                                                                        r.choice([0, 0, 1])),
        "?sub_1402D5F10@@YA_N" + CLIENT + "H@Z": keys._fake("sub_1402D5F10", "ii", r.choice([0, 1])),
        "?sub_1405038E0@@YAH" + CLIENT + "@Z": keys._fake("sub_1405038E0", "i", r.choice([0, 0, 1]))}
    args = [0, r.randint(0, 3), key, r.choice([0, 0, 1, 1, 1, 2, -1]), now + r.choice([0, 0, 5, 20, -now])]
    return {"args": args, "setup": setup, "fakes": fakes}


def _clear_input(r):
    error = r.choice([0, 0, 0, 1])
    return {"args": [0], "setup": keys._state(r), "fakes": {
        "?Com_ErrorEntering@@YA_NXZ": keys._fake("Com_ErrorEntering", "", error),
        "?CL_GamepadButtonEvent@@YAX" + CLIENT + "HHHI@Z": keys._fake("CL_GamepadButtonEvent", "iiiii")}}


def _case(symbol, seed, make, n):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "fakes": keys.FAKES, "inputs": [make(r) for _ in range(n)]}


CASES = [
    _case("?CL_GamepadButtonEvent@@YAX" + CLIENT + "HHHI@Z", 0xAB0, _event_input, 3000),
    _case("?Key_ClearStates@@YAX" + CLIENT + "@Z", 0x760, _clear_input, 60),
]
