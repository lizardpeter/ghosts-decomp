"""P0070 and P0071: the settings a player may change, and their defaults (enhanced/universal/dvar.cpp).

Registrations run in the original and the enhanced build on the same pool: nothing there, a dvar a config file made, or
one the code made before. What must hold: the named settings get exactly the flags, limits and default the patches say (the
original called with those gives the same dvar, byte for byte), everything else registers as in the original, and a value
from the config file survives the registration.
"""
import random
import struct

import test_dvar as td
from syms import va

FLOAT = "?Dvar_RegisterFloat@@YAPEBUdvar_t@@PEBDMMMI0@Z"
INT = "?Dvar_RegisterInt@@YAPEBUdvar_t@@PEBDHHHI0@Z"
POOL = "iw6s@universal/dvar.cpp@@dvarPool"
CHEAT, ARCHIVE, SCRIPT, EXTERNAL = 4, 1, 0x10, 0x100


def _dvar(env, name, before, call, args, original):
    """The registered dvar's bytes with its strings read, and the calls made."""
    out = {}

    def setup(w):
        r = random.Random(7)
        td.start(w, r)
        td.build(r, w)
        pool, table = va(POOL), va("iw6s@universal/dvar.cpp@@dvarHashTable")
        w.write(table, bytes(8 * 1024))
        w.write(pool, bytes(96 * 10))
        w.write(va("dvarCount"), struct.pack("<i", 0))
        if before is not None:
            flags, text = before
            s = w.cstr(text)
            w.write(pool, struct.pack("<QIBBH", w.cstr(name), flags, 7, 0, 0) + struct.pack("<QQ", s, 0) * 3 + bytes(32))
            w.u64(table + 8 * td.name_hash(name), pool)
            w.write(va("dvarCount"), struct.pack("<i", 1))
        w.m._emulated_write = w.m.__class__._emulated_write.__get__(w.m)
    fakes = dict(td.FAKES)
    record = fakes["?sub_14017AAE0@@YAXPEAUDataValidation@@PEBXHH@Z"]

    def keep(mu):
        value = record(mu)
        out["dvar"] = bytes(mu.mem_read(va(POOL), 0x60))
        return value
    fakes["?sub_14017AAE0@@YAXPEAUDataValidation@@PEBXHH@Z"] = keep
    if original:
        hooks = {}
        for s, fn in fakes.items():
            for a in (env.dll.exports.get(s), env.table.get(s)):
                if a:
                    hooks[a] = fn
        ret, _, _, calls = env.machine.call(env.table[call], [name.encode() + b"\0", *args, b"about\0"], "int64", setup, hooks)
    else:
        ret, _, _, calls = env.call(call, [name.encode() + b"\0", *args, b"about\0"], "int64", setup, fakes)
    assert not isinstance(ret, str), ret
    d = out["dvar"]
    kind = d[0xC]
    fmt = {1: "<f", 5: "<i"}[kind]
    return {"flags": struct.unpack_from("<I", d, 8)[0], "type": kind,
            "values": [struct.unpack_from(fmt, d, o)[0] for o in (0x10, 0x20, 0x30)],
            "limits": struct.unpack_from("<" + fmt[1] * 2, d, 0x40),
            "errors": [c for c in calls if c[:2] == ("call", "Com_Error")]}


f = td.f
BEFORE = [None, (EXTERNAL | ARCHIVE, "1.25"), (EXTERNAL | ARCHIVE, "75"), (EXTERNAL, "90"), (EXTERNAL | ARCHIVE, "abc")]


def _same(env, name, call, asked, granted):
    for before in BEFORE:
        want = _dvar(env, name, (before[0] | (granted[-1] & SCRIPT), before[1]) if before else None, call, granted, True)
        got = _dvar(env, name, before, call, asked, False)
        assert got == want, (name, before, got, want)
        assert not got["errors"], got


def test_fov(env):
    _same(env, "cg_fov", FLOAT, [f(65.0), f(65.0), f(80.0), 1], [f(65.0), f(40.0), f(120.0), 1])


def test_fov_scale(env):
    # registered as a script cheat (0x14): kept, no cheat, and 1.6
    for name in ("cg_fovScale", "CG_FOVSCALE"):
        _same(env, name, FLOAT, [f(1.0), f(0.2), f(2.0), 0x14], [f(1.6), f(0.2), f(2.0), 0x11])


def test_max_fps_is_kept(env):
    _same(env, "com_maxfps", INT, [85, 0, 1000, 0], [85, 0, 1000, 1])


def test_vsync(env):
    _same(env, "r_vsync", INT, [1, 0, 4, 1], [0, 0, 4, 1])


def test_config_value_survives(env):
    got = _dvar(env, "cg_fovScale", (EXTERNAL | ARCHIVE, "1.25"), FLOAT, [f(1.0), f(0.2), f(2.0), 0x14], False)
    assert got["values"] == [1.25, 1.25, struct.unpack("<f", struct.pack("<f", 1.6))[0]], got
    lost = _dvar(env, "cg_fovScale", (EXTERNAL | ARCHIVE, "1.25"), FLOAT, [f(1.0), f(0.2), f(2.0), 0x14], True)
    assert lost["values"][0] == 1.0, lost  # the original throws it away
    got = _dvar(env, "r_vsync", (EXTERNAL | ARCHIVE, "1"), INT, [1, 0, 4, 1], False)
    assert got["values"] == [1, 1, 0], got


def test_everything_else(env):
    for name, call, args in (("cg_fovMin", FLOAT, [f(1.0), f(1.0), f(160.0), 4]), ("cg_fo", FLOAT, [f(1.0), f(0.0), f(2.0), 0x14]),
                             ("r_vsync", FLOAT, [f(1.0), f(0.0), f(4.0), 1]), ("cg_fov", INT, [65, 65, 80, 1]),
                             ("com_maxfp", INT, [85, 0, 100, 0]), ("sv_fps", INT, [20, 10, 1000, 4])):
        for before in BEFORE:
            assert _dvar(env, name, before, call, args, False) == _dvar(env, name, before, call, args, True), (name, before)
