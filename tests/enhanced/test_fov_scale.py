"""P0076: a match's scripts don't change the player's cg_fovScale (enhanced/universal/dvar.cpp, enhanced/cgame/cg_camera.cpp).

What the server asks for is a second factor of the view: with none asked the enhanced CG_GetViewFov gives the original's view
bit for bit, with one asked the original's view for the product. Everything else set by name is as in the original."""
import random
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "differential"))
import test_cg_camera as camera  # noqa: E402
import test_dvar as td  # noqa: E402
from syms import va  # noqa: E402

SET = "?Dvar_SetFromStringByNameFromSource@@YAPEBUdvar_t@@PEBD0W4DvarSetSource@@@Z"
VIEW = "?CG_GetViewFov@@YAMW4LocalClientNum_t@@@Z"
DISTANCE = "?sub_1402E9060@@YAMXZ"
POOL = "iw6s@universal/dvar.cpp@@dvarPool"
EXTERNAL, SERVERCMD = 1, 4


def _set(env, name, text, source, original=False, flags=0x11):
    """Sets a float dvar (now 1.5, 0.2 to 2) by name. Its bytes after, and what the DLL keeps of the call."""
    def setup(w):
        r = random.Random(3)
        td.start(w, r)
        td.build(r, w)
        pool, table = va(POOL), va("iw6s@universal/dvar.cpp@@dvarHashTable")
        w.write(table, bytes(8 * 1024))
        w.write(pool, struct.pack("<QIBBH", w.cstr(name), flags, 1, 0, 0) + struct.pack("<f12x", 1.5) * 3 +
                struct.pack("<ff", 0.2, 2.0) + bytes(24))
        w.u64(table + 8 * td.name_hash(name), pool)
        w.write(va("dvarCount"), struct.pack("<i", 1))
        w.write(0x00410000 + 0x90, struct.pack("<Ii", 0, -1))  # this thread may change every dvar
        td.state.update(main=1, domain=1)
    hooks = {}
    for s, fn in td.FAKES.items():
        for a in (env.dll.exports.get(s), env.table.get(s)):
            if a:
                hooks[a] = fn
    at = env.table[SET] if original else env.va(SET)
    ret, _, written, _ = env.machine.call(at, [name.encode() + b"\0", text.encode() + b"\0", source], "int64", setup, hooks)
    assert ret == va(POOL), ret
    pool = {a - va(POOL): v for a, v in written.items() if va(POOL) <= a < va(POOL) + 0x60}
    return pool, {a: v for a, v in written.items() if env.dll.base <= a < env.dll.base + 0x4000000}


def _current(pool):
    return struct.unpack("<f", b"".join(pool[0x10 + i] for i in range(4)))[0] if 0x10 in pool else 1.5


def test_the_players_value_stays(env):
    for name in ("cg_fovScale", "CG_FOVSCALE"):
        pool, _ = _set(env, name, "1", SERVERCMD)
        assert _current(pool) == 1.5, pool
        pool, _ = _set(env, name, "1", EXTERNAL)
        assert _current(pool) == 1.0, pool
    original, _ = _set(env, "cg_fovScale", "1", SERVERCMD, original=True)
    assert _current(original) == 1.0


def test_other_dvars_as_in_the_original(env):
    for name, text, source in (("cg_fov", "1", SERVERCMD), ("cg_fovMin", "0.5", SERVERCMD), ("cg_fovScale", "0.5", EXTERNAL),
                               ("cg_fovScale", "9", EXTERNAL), ("com_x", "0.25", 0), ("com_x", "0.25", 2)):
        want = _set(env, name, text, source, original=True)[0]
        assert _set(env, name, text, source)[0] == want, (name, text, source)
        assert _current(want) == (1.5 if text == "9" else float(text)), (name, text, source, want)


def _scaled(case, factor, kept):
    def setup(w):
        case["setup"](w)
        for a, v in kept.items():
            w.write(a, v)
        at = struct.unpack("<Q", w.m.mu.mem_read(va("cg_fovScale"), 8))[0] + 0x10
        w.write(at, struct.pack("<f", struct.unpack("<f", w.m.mu.mem_read(at, 4))[0] * factor))
    return setup


def test_view_is_scaled_by_both(env):
    r = random.Random(76)
    for text, factor in ((None, 1), ("1", 1), ("0.5", 0.5), ("2", 2), ("7", 1), ("junk", 1)):
        kept = _set(env, "cg_fovScale", text, SERVERCMD)[1] if text else {}
        for symbol, cases in ((VIEW, [camera._view_fov(r) for _ in range(60)]),
                              (DISTANCE, [{"args": [], "setup": camera._setup(r), "fakes": {}} for _ in range(20)])):
            for case in cases:
                hooks = {}
                for s, fn in case["fakes"].items():
                    for a in (env.dll.exports.get(s), env.table.get(s)):
                        if a:
                            hooks[a] = fn
                want = env.machine.call(env.table[symbol], case["args"], "float", _scaled(case, factor, {}), hooks)[0]
                got = env.machine.call(env.va(symbol), case["args"], "float", _scaled(case, 1, kept), hooks)[0]
                assert got == want or (got != got and want != want), (symbol, text, got, want)
