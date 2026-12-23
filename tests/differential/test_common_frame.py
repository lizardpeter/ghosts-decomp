"""Differential cases for the frame (qcommon/common.cpp: Com_Frame, Com_Frame_Try_Block_Function, Com_StartHunkUsers)
against the Store build.

Every callee is a logged fake, so the cases compare which subsystems run, in what order and with what times. Inputs
vary com_maxfps (all of its range), com_maxFrameTime, sv_running, fixedtime, the clock (backwards and past the int wrap
too), the smoothing window, the time scale and slow motion, the configuration flags, the controller cheat's state and
its buttons, what Com_UpdateMenu asks, a pending invitation, and for Com_Frame the jumps back from Com_Error
(setjmp's second return).
"""
import random
import struct

from harness import TLS_BLOCK
from syms import static, va
from win32_display import CURRENT, _ret, logged_fake

STORE = "iw6mp64_MSStore_ship"
SRC = "qcommon/common.cpp"
MODIFIED_FLAGS, TLS_GUARD = 0x90, 0xD0  # dvar_modifiedFlags and the thread's dynamic-initialization guard
CHEAT_FUNCTION = 0x140223CE0            # any original function, faked
FRAME = "?Com_Frame_Try_Block_Function@@YAXXZ"


def f32(x):
    return struct.pack("<f", x)


def _dvar(w, value, size=4):
    p = w.alloc(bytes(0x60))
    w.write(p + 0x10, (value & 0xFFFFFFFF).to_bytes(4, "little")[:size])
    return p


def _slowmo(r):
    a, b = r.choice([(1.0, 0.25), (0.25, 1.0), (1.0, 1.0), (0.5, 0.05), (1.0, 0.0),
                     (0.99999994, 1.0), (0.99999994, 1.0)])  # reaches the end exactly
    t0 = r.choice([0, 5000, 0x7FFFFFF0])
    t1 = (t0 + r.choice([0, 200, 1000, 5000, 1])) & 0xFFFFFFFF
    return struct.pack("<iiffII", r.choice([0, 1, 1]), 0, a, b, t0, t1)


def _state(r):
    base = r.choice([0, 1000, 123456, 0x7FFFFFF8, -40, r.getrandbits(30)])
    maxfps = r.choice([0, 1, 30, 60, 85, 99, 100, 144, 250, 1000, 1001, -1, r.randint(1, 1000)])
    scale = r.choice([1.0, 1.0, 1.0, 0.5, 0.25, 0.09, 0.1, 0.05, 0.001, 2.0, 0.0])
    s = {
        "last": base, "now": base + r.choice([0, 1, 3, 9, 10, 11, 12, 16, 33, 39, 40, 41, 42, 100, 101, 6000, -7]),
        "maxfps": maxfps, "maxFrameTime": r.choice([100, 50, 5000]), "sv": r.random() < 0.5,
        "fixed": r.choice([0, 0, 0, 0, 16, 1, 1000]), "scale": scale, "codeScale": r.choice([scale, scale, 1.0, 0.3]),
        "accum": r.choice([0.0, 0.25, 0.999, 1.5]), "index": r.choice([0, 1, 2, 3, 4, 5, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF]),
        "frames": struct.pack("<3i", *(r.choice([0, 1, 11, 22, 33, -5, r.randint(0, 100)]) for _ in range(3))),
        "times": struct.pack("<3f", *(r.choice([0.0, 0.011, 0.02, r.random() * 0.1]) for _ in range(3))),
        "slowmo": _slowmo(r), "init": r.choice([0, 1, 1]), "corrupt": r.random() < 0.1,
        "flags": r.choice([0, 1, 1, 0x200, 0x3FF, 0xFFFFFFFF]), "file": [r.choice([0, 0x7777]), r.choice([0, 0x8888])],
        "animCheck": r.choice([0, 1]), "connection": r.choice([0, 0, 1, 10]), "invite": r.choice([0, 0, 1]),
        "frametime": r.choice([0, 16, 390, 401, 5000]),
    }
    buttons = [r.randint(1, 200) for _ in range(r.choice([0, 1, 2, 5, 10]))]
    s["index_cheat"] = r.randint(0, max(0, len(buttons) - 1))
    if buttons and r.random() < 0.5:
        s["index_cheat"] = len(buttons) - 1
    s["buttons"] = struct.pack("<10i", *(buttons + [0] * (10 - len(buttons))))
    s["held"] = struct.pack("<2i", r.choice([0, 5]), r.choice([0, 6]))
    s["cheat"] = (r.random() < 0.7, r.random() < 0.6, r.choice([None, b"", b"menu_x"]), r.random() < 0.5)
    s["cheatTime"] = r.choice([0, 10, 399, 400])
    s["block"] = r.random() < 0.1
    return s


def _setup(s):
    def setup(w):
        CURRENT["m"] = w.m
        for name, value in (("com_maxfps", s["maxfps"]), ("com_maxFrameTime", s["maxFrameTime"]),
                            ("com_fixedtime", s["fixed"])):
            w.u64(va(name), _dvar(w, value))
        w.u64(va("com_sv_running"), _dvar(w, s["sv"], 1))
        w.u64(va("com_animCheck"), _dvar(w, s["animCheck"], 1))
        w.u32(va("com_frameTime"), s["last"] & 0xFFFFFFFF)
        w.write(va("com_timescaleValue"), f32(s["scale"]))
        w.write(static(SRC, "com_codeTimeScale"), f32(s["codeScale"]))
        w.write(static(SRC, "g_acculMsec"), f32(s["accum"]))
        w.write(va("g_slowmoCommon"), s["slowmo"])
        w.u32(va("com_frameIndex"), s["index"])
        w.write(va("com_lastFrameTime"), s["frames"])
        w.write(va("com_lastFrameTimeFloat"), s["times"])
        w.u32(va("com_fullyInitialized"), s["init"])
        w.write(static(SRC, "g_configCorrupted"), bytes([s["corrupt"]]))
        w.write(TLS_BLOCK + TLS_GUARD, b"\1")
        w.u32(TLS_BLOCK + MODIFIED_FLAGS, s["flags"])
        w.u32(va("clientUIActives") + 8, s["connection"])
        w.u32(va("unk_1442B53B8"), s["invite"])
        w.u32(va("cl_multi_gamepads_enabled"), s["block"])
        w.u32(va("cls") + 0x118, s["frametime"])
        cheat = static(SRC, "s_gamePadCheat")
        function, command, menu, sound = s["cheat"]
        w.write(cheat, s["buttons"] + s["held"])
        w.u64(cheat + 0x30, CHEAT_FUNCTION if function else 0)
        w.u64(cheat + 0x38, w.cstr(b"god") if command else 0)
        w.u64(cheat + 0x40, w.cstr(menu) if menu is not None else 0)
        w.u64(cheat + 0x48, w.cstr(b"snd") if sound else 0)
        w.u32(cheat + 0x50, s["cheatTime"])
        w.u32(cheat + 0x54, s["index_cheat"])
        w.m.fs_files = list(s["file"])
    return setup


def _answers(r):
    """What the engine answers to Com_UpdateMenu and the cheat: mostly what lets them go on."""
    yes, no = r.choice([1, 1, 1, 0]), lambda: r.choice([0, 0, 0, 0, 1])
    return {
        "?sub_140222950@@YAEXZ": logged_fake("LUI_CoD_InFrontend", "", yes),
        "?LUI_IsMenuOpenAndVisible@@YAHW4LocalClientNum_t@@PEBD@Z": logged_fake("LUI_IsMenuOpenAndVisible", "is",
                                                                                r.choice([1, 1, 0])),
        "?GPad_GetButton@@YAMHW4GamePadButton@@@Z": _button(r.choice([1.0, 1.0, 0.0])),
        "?GPad_IsButtonPressed@@YA_NHW4GamePadButton@@@Z": logged_fake("GPad_IsButtonPressed", "ii", r.choice([1, 1, 0])),
        "?PartyHost_IsServerRunning@@YAHPEAUPartyData_s@@@Z": logged_fake("PartyHost_IsServerRunning", "q", no()),
        "?PartyAtomic_IsJoiningActive@@YAHPEAX@Z": logged_fake("PartyAtomic_IsJoiningActive", "q", no()),
        "?Live_AcceptingInvite@@YA_NXZ": logged_fake("Live_AcceptingInvite", "", no()),
        "?UI_IsFullscreen@@YAHW4LocalClientNum_t@@@Z": logged_fake("UI_IsFullscreen", "i", no()),
        "?LUI_COD_AnyActiveMenus@@YAHW4LocalClientNum_t@@@Z": logged_fake("LUI_COD_AnyActiveMenus", "i", no()),
        "?SND_ExistsPendingRestore@@YA_NXZ": logged_fake("SND_ExistsPendingRestore", "", no()),
    }


def _button(value):
    from unicorn.x86_const import UC_X86_REG_XMM0
    log = logged_fake("GPad_GetButton", "ii")

    def run(mu):
        log(mu)
        mu.reg_write(UC_X86_REG_XMM0, struct.unpack("<I", f32(value))[0])
    return run


def _open(mu):
    files = CURRENT["m"].fs_files
    return files.pop(0) if files else 0


FAKES = {
    "?Com_Error@@YAXW4errorParm_t@@PEBDZZ": logged_fake("Com_Error", "is"),
    "?FS_DeleteInDir@@YAHPEBD0@Z": logged_fake("FS_DeleteInDir", "ss"),
    "?FS_FOpenFileWriteToDir@@YA_JPEBD0@Z": logged_fake("FS_FOpenFileWriteToDir", "ss", _open),
    "?FS_Printf@@YAH_JPEBDZZ": logged_fake("FS_Printf", "qs"),
    "?FS_FCloseFile@@YAX_J@Z": logged_fake("FS_FCloseFile", "q"),
    "?Dvar_WriteVariables@@YAX_J@Z": logged_fake("Dvar_WriteVariables", "q"),
    "?Key_WriteBindings@@YAXW4LocalClientNum_t@@_J@Z": logged_fake("Key_WriteBindings", "iq"),
    "?Sys_UpdateHotkeyBlock@@YAXXZ": logged_fake("Sys_UpdateHotkeyBlock", ""),
    "?SetAnimCheck@@YAXH@Z": logged_fake("SetAnimCheck", "i"),
    "?Win_UpdateThreadLock@@YAXXZ": logged_fake("Win_UpdateThreadLock", ""),
    "?Com_EventLoop@@YAXXZ": logged_fake("Com_EventLoop", ""),
    "?CL_ControllerIndexFromClientNum@@YAHW4LocalClientNum_t@@@Z": logged_fake("CL_ControllerIndexFromClientNum", "i", 3),
    "?Cbuf_Execute@@YAXW4LocalClientNum_t@@H@Z": logged_fake("Cbuf_Execute", "ii"),
    "?Cbuf_InsertText@@YAXW4LocalClientNum_t@@PEBD@Z": logged_fake("Cbuf_InsertText", "is"),
    "?GamerProfile_UpdateSystemDvars@@YAXXZ": logged_fake("GamerProfile_UpdateSystemDvars", ""),
    "?SV_Frame@@YAXH@Z": logged_fake("SV_Frame", "i"),
    "?sub_140193A70@@YAXXZ": logged_fake("sub_140193A70", ""),
    "?sub_140194450@@YAXXZ": logged_fake("sub_140194450", ""),
    "?sub_140316290@@YAXHM@Z": logged_fake("sub_140316290", "if"),
    "?sub_140223CE0@@YAXXZ": logged_fake("cheat function", ""),
    "?SND_PlayLocalSoundAliasByName@@YAXW4LocalClientNum_t@@PEBDH@Z": logged_fake("SND_PlayLocalSoundAliasByName", "isi"),
    "?RMsg_SendMessages@@YAXXZ": logged_fake("RMsg_SendMessages", ""),
    "?CL_Frame@@YAXW4LocalClientNum_t@@@Z": logged_fake("CL_Frame", "i"),
    "?Lobby_GetPartyData@@YAPEAUPartyData_s@@XZ": logged_fake("Lobby_GetPartyData", "", 0x1440000),
    "?sub_140527D90@@YAHW4LocalClientNum_t@@@Z": logged_fake("UI_GetMenuScreen", "i", 17),
    "?UI_SetActiveMenu@@YAHW4LocalClientNum_t@@H@Z": logged_fake("UI_SetActiveMenu", "ii"),
    "?sub_140316AD0@@YAXH@Z": logged_fake("sub_140316AD0", "i"),
    "?SCR_UpdateScreen@@YAXXZ": logged_fake("SCR_UpdateScreen", ""),
    "?SCR_UpdateRumble@@YAXXZ": logged_fake("SCR_UpdateRumble", ""),
    "?Live_ConfirmAcceptInvitation_ReinitNeeded@@YAXXZ": logged_fake("Live_ConfirmAcceptInvitation_ReinitNeeded", ""),
    "?Live_ConfirmAcceptInvitation@@YAXXZ": logged_fake("Live_ConfirmAcceptInvitation", ""),
}


def _frame_inputs(seed, n=1200):
    r = random.Random(seed)
    out = []
    for _ in range(n):
        s = _state(r)
        out.append({"args": [], "setup": _setup(s), "fakes": {
            **FAKES, **_answers(r), "?Sys_Milliseconds@@YAHXZ": logged_fake("Sys_Milliseconds", "", s["now"] & 0xFFFFFFFF)}})
    return out


ERROR_FAKES = {
    "?Sys_GetValue@@YAPEAXH@Z": logged_fake("Sys_GetValue", "i", 0x500E00),
    "?DB_Update@@YAXXZ": logged_fake("DB_Update", ""),
    FRAME: logged_fake("Com_Frame_Try_Block_Function", ""),
    "?Com_EnterError@@YAXXZ": logged_fake("Com_EnterError", ""),
    "?Com_ErrorCleanup@@YAXXZ": logged_fake("Com_ErrorCleanup", ""),
    "?Sys_LeaveCriticalSection@@YAXW4CriticalSection@@@Z": logged_fake("Sys_LeaveCriticalSection", "i"),
    "?R_ComErrorCleanup@@YAXH@Z": logged_fake("R_ComErrorCleanup", "i"),
    "?R_PushRemoteScreenUpdate@@YAXH@Z": logged_fake("R_PushRemoteScreenUpdate", "i"),
    "?CL_InitRenderer@@YAXXZ": logged_fake("CL_InitRenderer", ""),
    "?sub_14045F6C0@@YAXH@Z": logged_fake("sub_14045F6C0", "i"),
    "?UI_SetActiveMenu@@YAHW4LocalClientNum_t@@H@Z": logged_fake("UI_SetActiveMenu", "ii"),
    "?IN_Frame@@YAXXZ": logged_fake("IN_Frame", ""),
    "?Com_EventLoop@@YAXXZ": logged_fake("Com_EventLoop", ""),
}


def _error_inputs(seed, start_hunk_users, n=80):
    r = random.Random(seed)
    out = []
    for _ in range(n):
        jumps = [r.choice([0, 0, 1]) for _ in range(3)] if not start_hunk_users else [0, r.choice([0, 1])]
        s = {"error": r.choice([0, 1, 2]), "entering": r.choice([0, 1, 5]), "number": r.getrandbits(32),
             "nesting": r.randint(0, 3), "sv": r.random() < 0.2, "renderer": r.choice([0, 1])}

        def setup(w, s=s, jumps=jumps):
            CURRENT["m"] = w.m
            left = list(jumps)

            def setjmp(mu):
                w.m.observed.append(("import", "setjmp"))
                _ret(mu, left.pop(0) if left else 0)
            w.m.on_import("vcruntime140.dll!__intrinsic_setjmp", setjmp)
            w.u32(va("com_errorEntered"), s["error"])
            w.u32(va("com_errorEnteringCount"), s["entering"])
            w.u32(va("com_frameNumber"), s["number"])
            w.u32(static(SRC, "g_comErrorRemoteScreenUpdateNesting"), s["nesting"])
            w.u64(va("com_sv_running"), _dvar(w, s["sv"], 1))
            w.u32(va("cls") + 0x108, s["renderer"])
        # a jump back into Com_StartHunkUsers ends in Sys_Error, which doesn't return: not a case here
        fakes = {**ERROR_FAKES, "?Sys_IsMainThread@@YA_NXZ": logged_fake("Sys_IsMainThread", "", r.choice([1, 1, 0]))}
        if not start_hunk_users:
            fakes["?Com_StartHunkUsers@@YAXXZ"] = logged_fake("Com_StartHunkUsers", "")
        out.append({"args": [], "setup": setup, "fakes": fakes})
    return out


CASES = [
    {"symbol": FRAME, "build": STORE, "ret": "void", "inputs": _frame_inputs(0x400)},
    {"symbol": "?Com_Frame@@YAXXZ", "build": STORE, "ret": "void", "inputs": _error_inputs(0x380, False)},
    {"symbol": "?Com_StartHunkUsers@@YAXXZ", "build": STORE, "ret": "void", "inputs": _error_inputs(0x320, True)},
]
