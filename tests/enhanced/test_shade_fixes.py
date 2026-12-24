"""P0093 (B0175): vertices that don't fit start the dynamic vertex buffer over. P0094 (B0176, B0177): a constant of several
rows doesn't leave the tags of the registers it overwrites, and a texture the material doesn't have is skipped."""
import random
import struct

from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_RSP

import test_r_shade_arguments as A  # tests/differential
from syms import va
from win32_display import CURRENT

VERTICES = "?R_SetVertexData@@YAHPEAUGfxCmdBufState@@PEBXHH@Z"
LOCK = "?R_LockVertexBuffer@@YAPEAXPEAUID3D11DeviceContext@@PEAUID3D11Buffer@@HHW4D3D11_MAP@@@Z"
UNLOCK = "?R_UnlockVertexBuffer@@YAXPEAUID3D11DeviceContext@@PEAUID3D11Buffer@@@Z"
CODE_CONST = "?sub_14065C170@@YA_NUGfxCmdBufContext@@PEBUMaterialShaderArgument@@PEA_K@Z"
STABLE = "?R_SetPassShaderStableArguments" + A.ARGUMENTS
DISCARD, NO_OVERWRITE = 4, 5
VB, MAPPED, DATA = A.SCRATCH + 0x1000, A.SCRATCH + 0x20000, A.SCRATCH + 0x30000


def _vertices(env, used, total, count, size):
    locks = []

    def setup(w):
        CURRENT["m"] = w.m
        w.m.mu.mem_write(VB, struct.pack("<iiQ", used, total, 0x7777))
        w.u64(va("gfxBuf") + 0x1BF9F0, VB)
        w.m.mu.mem_write(DATA, bytes(range(256)) * 4)
        w.m.mu.mem_write(MAPPED, bytes(0x1000))

    def lock(mu):
        rsp = mu.reg_read(UC_X86_REG_RSP)
        flags = struct.unpack("<I", bytes(mu.mem_read(rsp + 0x28, 4)))[0]
        locks.append((mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF, flags))
        return MAPPED
    value, _, _, _ = env.call(VERTICES, [0, DATA, count, size], "int", setup, {LOCK: lock, UNLOCK: lambda mu: 0})
    mu = env.machine.mu
    return value, locks, struct.unpack("<i", bytes(mu.mem_read(VB, 4)))[0], bytes(mu.mem_read(MAPPED, count * size))


def test_vertices_that_fit_are_appended(env):
    value, locks, used, data = _vertices(env, 320, 1000, 10, 32)
    assert (value, locks, used) == (320, [(320, NO_OVERWRITE)], 640) and data == (bytes(range(256)) * 4)[:320]
    assert _vertices(env, 0, 1000, 10, 32)[:3] == (0, [(0, DISCARD)], 320)
    assert _vertices(env, 680, 1000, 10, 32)[:3] == (680, [(680, NO_OVERWRITE)], 1000), "exactly full"


def test_a_full_buffer_starts_over(env):
    value, locks, used, data = _vertices(env, 681, 1000, 10, 32)
    assert (value, locks, used) == (0, [(0, DISCARD)], 320) and data == (bytes(range(256)) * 4)[:320]
    assert _vertices(env, 0, 300, 10, 32)[:3] == (0, [], 0), "larger than the whole buffer: not written"


def _tags(env, arg, before, dest):
    r = random.Random(4)

    def setup(w):
        A._setup(r, [arg], A.STABLE)(w)
        w.write(va("gfxCmdBufSourceState") + 0x2900, struct.pack("<H", 7))
        w.write(va("gfxCmdBufState") + 0x2040 + 8 * dest, struct.pack(f"<{len(before)}Q", *before))
    at = va("gfxCmdBufState") + 0x2040 + 8 * dest
    value, _, written, _ = env.call(CODE_CONST, [A.CONTEXT, A.ARGS, at], "char", setup)
    old = struct.pack(f"<{len(before)}Q", *before)
    now = b"".join(written.get(at + i, old[i:i + 1]) for i in range(len(old)))
    return value, struct.unpack(f"<{len(before)}Q", now)


def test_rows_lose_their_tags(env):
    wide = struct.pack("<BBHIQ", 0, 2, 10, 0, 0 | 3 << 24)  # constant 0, three rows, at register 10
    tag = 7 << 34 | 3 << 24
    value, tags = _tags(env, wide, [1, 2, 3, 4], 10)
    assert value == 1 and tags == (tag, A.NONE, A.NONE, 4), [hex(t) for t in tags]
    assert _tags(env, wide, [tag, 2, 3, 4], 10) == (0, (tag, 2, 3, 4)), "still there: nothing to do"


def test_the_rest_is_the_original(env):
    r = random.Random(5)
    for i in range(150):
        case = A.walker(A.STABLE, (0, 1, 2, 3, 4, 5, 6))(r)
        out = []
        for fn in (env.table[STABLE], env.dll.exports[STABLE]):
            fakes = {}
            for s, fake in case["fakes"].items():
                for a in (env.table.get(s), env.dll.exports.get(s)):
                    if a:
                        fakes[a] = fake
            value, _, written, observed = env.machine.call(fn, case["args"], "char", case["setup"], fakes, {})
            assert not isinstance(value, str), value
            state = va("gfxCmdBufState")
            out.append((value, {a: b for a, b in written.items() if not state + 0x2040 <= a < state + 0x2300}, observed))
        assert out[0] == out[1], i


def test_a_missing_texture_is_skipped(env):
    r = random.Random(6)
    missing, first, last = 0x12345678, A.HASHES[0], A.HASHES[11]
    arg = lambda kind, name: struct.pack("<BBHIQ", kind, 0x10, 3, 0, name)
    for kind in (5, 6):
        args = [arg(kind, last), arg(kind, missing), arg(kind, first)]  # out of order too
        setup0 = A._setup(r, args, A.STABLE)

        def setup(w):
            setup0(w)
            w.m.mu.mem_write(A.MATERIAL + 0x1C4, bytes([12]))
        value, _, _, observed = env.call(STABLE, [A.CONTEXT, A.ARGS, 3], "char", setup, A._fakes(1))
        assert value == 0, value
        assert [c[1] for c in observed].count("R_SetPixelTexture" if kind == 5 else "R_SetPixelSampler") == 2, observed
