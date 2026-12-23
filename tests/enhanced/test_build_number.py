"""P0074: the build number over the main menu is drawn only with ui_drawBuildNumber 1; the rest of UI_RefreshViewport is the
original's, call for call."""
import random
import struct

import test_dvar as td
import test_ui_main as ui
from syms import va

SYMBOL = f"?UI_RefreshViewport@@YAX{ui.LC}@Z"
BOOL = "?Dvar_RegisterBool@@YAPEBUdvar_t@@PEBD_NI0@Z"
OF_THE_NUMBER = {"UI_DrawText", "UI_FormattedBuildNumber", "ScrPlace_HiResGetScaleY"}


def _calls(env, seed, original, shown):
    asked = []

    def register(mu):
        asked.append((ui_text(mu, mu.reg_read(td._RCX)), mu.reg_read(td._RDX) & 0xFF, mu.reg_read(td.UC_X86_REG_R8) & 0xFFFFFFFF))
        mu.mem_write(0x5F0000, bytes(0x10) + bytes([shown]) + bytes(0x50))
        return 0x5F0000
    fakes = {**ui.FAKES, BOOL: register}
    if original:
        hooks = {env.table[s]: fn for s, fn in fakes.items() if s in env.table}
        ret, _, _, calls = env.machine.call(env.table[SYMBOL], [0], "void", ui.world(seed), hooks)
    else:
        ret, _, _, calls = env.call(SYMBOL, [0], "void", ui.world(seed), fakes)
    assert ret is None, ret
    return [c for c in calls], asked


ui_text = lambda mu, at: bytes(mu.mem_read(at, 40)).split(b"\0")[0]


def test_hidden_unless_asked_for(env):
    r, drawn = random.Random(5), 0
    for _ in range(300):
        seed = r.getrandbits(32)
        want, _ = _calls(env, seed, True, 0)
        with_it, asked = _calls(env, seed, False, 1)
        without, _ = _calls(env, seed, False, 0)
        assert with_it == want, (seed, with_it, want)
        at = [i for i, c in enumerate(want) if c[1] == "UI_DrawText"]
        if not at:
            assert without == want and not asked
            continue
        drawn += 1
        assert asked == [(b"ui_drawBuildNumber", 0, 1)], asked
        start = at[0] - 4  # the placement, the scale, the text, the placement, then the text drawn
        assert [c[1] for c in want[start:at[0]]] == ["ScrPlace_GetActivePlacement", "ScrPlace_HiResGetScaleY",
                                                    "UI_FormattedBuildNumber", "ScrPlace_GetActivePlacement"]
        assert without == want[:start] + want[at[-1] + 1:], (seed, without, want)
    assert drawn > 30
