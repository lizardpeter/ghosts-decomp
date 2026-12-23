"""Differential cases for universal/dvar.cpp against the Store build.

The dvar system runs for real on a pool of random dvars of every type, chained in the hash table, whose strings are shared
between current, latched and reset the ways the code shares them. Only its surroundings are faked: strings are handed out
from scratch memory and every copy and free is logged with its text, the data validation's two calls are logged with the
range they are given, and errors, the server wait and the thread test are logged. printf, scanf, atof and the rest of the C
library are the harness's models.
"""
import random
import struct

from logfakes import begin, log, text_at
from syms import va

STORE = "iw6mp64_MSStore_ship"
P = "iw6s@universal/dvar.cpp@@"
SIZE = 0x60
LIMITS = (0.0, 1.0, -1.0, 0.5, 100.0, 3.4028234663852886e38, -3.4028234663852886e38, float("inf"), float("nan"), 1e-6)
FLOATS = LIMITS + (0.25, 0.7, 2.0, 255.0, -0.0, 1.0000001, 0.1, 0.499, 1 / 510)
STRINGS = ["", "0", "1", "abc", "ABC", "2", "-1", "7", "0.5", "1.5 2 3 4", "0.1 0.2 0.3 1", "( 1, 2.5, 3 )", "ab", "on", "one",
           "99", "1e3", "x" * 40, "0.5 0.25", "  12", "-5", "Two", "12345678901"]
NAMES = ["cg_fov", "r_vsync", "abc", "name", "a", "sv_cheats", "Zed", "g_gametype", "ui_x", "com_maxfps", "bad name", "bad-x"]
FLAGS = [0, 1, 2, 4, 5, 8, 0x10, 0x11, 0x100, 0x101, 0x102, 0x200, 0x800, 0x1000, 0x2000, 0x8000, 3, 6, 0x1004, 0x105]
state = {}


def f32(x):
    return struct.pack("<f", x) if x == x and abs(x) != float("inf") else struct.pack(
        "<I", 0x7FC00000 if x != x else 0x7F800000 if x > 0 else 0xFF800000)


def value(r, w, kind, strings, count=3):
    """Sixteen bytes that hold a value of a type."""
    if kind == 0:
        return bytes([r.choice([0, 1])]) + bytes(15)
    if kind in (1, 2, 3, 4, 9):
        return b"".join(f32(r.choice(FLOATS)) for _ in range(4))
    if kind == 5:
        return struct.pack("<i", r.choice([0, 1, -1, 5, 85, 1000, 2**31 - 1, -2**31])) + bytes(12)
    if kind == 6:
        return struct.pack("<i", r.randint(0, max(count - 1, 0))) + bytes(12)
    if kind == 7:
        return struct.pack("<QQ", r.choice(strings), 0)
    return bytes(r.randrange(256) for _ in range(4)) + bytes(12)


def enum_list(r, w):
    words = r.sample(["one", "two", "abc", "on", "off", "Auto"], r.choice([0, 1, 3, 3, 5]))
    return len(words), w.alloc(b"".join(struct.pack("<Q", w.cstr(x)) for x in words) + bytes(8))


def domain(r, w, kind):
    if kind in (1, 2, 3, 4, 9):
        a, b = r.choice([(0.0, 1.0), (-1.0, 1.0), (0.5, 100.0), (-3.4028234663852886e38, 3.4028234663852886e38), (0.0, 0.0)])
        return f32(a) + f32(b) + bytes(8), 0
    if kind == 5:
        return struct.pack("<ii", *r.choice([(0, 1), (-2**31, 2**31 - 1), (30, 1000), (0, 0), (-5, 5), (-1, 1)])) + bytes(8), 0
    if kind == 6:
        n, p = enum_list(r, w)
        return struct.pack("<iiQ", n, 0, p), n
    return bytes(16), 0


def dvar_bytes(r, w, name, kind, flags, func=0, next_=0):
    d, n = domain(r, w, kind)
    if kind == 7:  # the sharing the code allows: any two, all three or none
        one, two, three = (w.cstr(r.choice(STRINGS)) for _ in range(3))
        cur, lat, res = r.choice([(one, one, one), (one, two, one), (one, one, two), (one, two, two), (one, two, three),
                                  (one, two, 0), (one, 0, one), (0, 0, 0)] if r.random() < 0.3 else
                                 [(one, one, one), (one, two, one), (one, one, two), (one, two, two), (one, two, three)])
        vals = b"".join(struct.pack("<QQ", x, 0) for x in (cur, lat, res))
    else:
        v = value(r, w, kind, [0], n)
        vals = v + (v if r.random() < 0.6 else value(r, w, kind, [0], n)) + (v if r.random() < 0.5 else value(r, w, kind, [0], n))
    return struct.pack("<QIBBH", name, flags, kind, r.choice([0, 1]), 0) + vals + d + struct.pack("<QQ", func, next_)


def name_hash(name):
    return sum((119 + i) * ord(c.lower()) for i, c in enumerate(name)) & 0x3FF


FUNC = "?Key_GetBindingForCmd@@YAHPEBD@Z"  # stands for a dvar's domain function


def build(r, w, kinds=None, flags=None, func=True, count=None):
    """The pool, the hash table and the counters. Returns the dvars' addresses by name."""
    pool, table = va(P + "dvarPool"), va(P + "dvarHashTable")
    names = r.sample(NAMES, r.randint(1, 8))
    w.write(table, bytes(8 * 1024))
    heads, out = {}, {}
    for i, name in enumerate(names):
        kind = r.choice(kinds or [0, 1, 2, 3, 4, 5, 6, 7, 7, 8, 9])
        fl = r.choice(flags or FLAGS)
        h = name_hash(name)
        w.write(pool + SIZE * i, dvar_bytes(r, w, w.cstr(name), kind, fl, va(FUNC) if func and r.random() < 0.15 else 0,
                                            heads.get(h, 0)))
        heads[h] = out[name] = pool + SIZE * i
        w.u64(table + 8 * h, heads[h])
    w.write(va(P + "sortedDvars"), b"".join(struct.pack("<Q", pool + SIZE * i) for i in range(len(names))))
    w.write(va("dvarCount"), struct.pack("<i", count if count is not None else len(names)))
    w.write(va(P + "g_dvarCritSect"), bytes(24))
    w.write(va(P + "isCheatOverride"), bytes([r.choice([0, 1])]))
    w.write(va(P + "areDvarsSorted"), bytes([r.choice([0, 1])]))
    w.write(va(P + "isLoadingAutoExecGlobalFlag"), bytes([r.choice([0, 0, 1])]))
    w.u64(va("sv_dvar_modifiedFlags"), w.alloc(bytes(8)))
    tls = 0x00410000
    w.write(tls + 0x90, struct.pack("<Ii", r.choice([0, 1, 0x40]), r.choice([-1, -1, -1, 0x1001, 0])))
    return out


def start(w, r):
    begin(w.m)
    state.clear()
    state.update(next=0x5A0000, main=r.choice([0, 1, 1]), domain=r.choice([0, 1]), error=r.choice([0, 1]))


def _copy(m, mu):
    text = text_at(mu, mu.reg_read(_RCX))
    at = state["next"]
    mu.mem_write(at, text + b"\0")
    state["next"] = (at + len(text) + 16) & ~15
    state["last"] = at
    return (text,)


from unicorn.x86_const import UC_X86_REG_R8  # noqa: E402
from unicorn.x86_const import UC_X86_REG_RCX as _RCX  # noqa: E402
from unicorn.x86_const import UC_X86_REG_RDX as _RDX  # noqa: E402


def _free(m, mu):
    p = mu.reg_read(_RCX)
    try:
        return (p, text_at(mu, p))
    except Exception:
        return (p,)


def _priority(m, mu):
    mu.mem_write(mu.reg_read(_RCX), struct.pack("<QQ", 0x1234, 7))


WIDTH = {0: 1, 1: 4, 2: 8, 3: 12, 4: 16, 5: 4, 6: 4, 7: 8, 8: 4, 9: 12}  # of a type's value; the rest is stack rubbish


def _tidy(m, mu):
    """After a change: the bytes of the dvar's values and limits that its type doesn't use are cleared, in both runs."""
    at = mu.reg_read(_RDX) + (mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF)
    kind = mu.mem_read(at + 0xC, 1)[0]
    n = WIDTH.get(kind, 16)
    for o in (0x10, 0x20, 0x30):
        m._emulated_write(at + o + n, bytes(16 - n))
    if kind == 6:
        m._emulated_write(at + 0x44, bytes(4))
    elif kind in (0, 7, 8):
        m._emulated_write(at + 0x40, bytes(16))
    else:
        m._emulated_write(at + 0x48, bytes(8))


def _used(m, mu):
    kind = mu.mem_read(mu.reg_read(_RCX) + 0xC, 1)[0]
    v = bytes(mu.mem_read(mu.reg_read(_RDX), WIDTH.get(kind, 16)))
    return (text_at(mu, struct.unpack("<Q", v)[0]) if kind == 7 and v != bytes(8) else v,)


FAKES = {
    "CopyStringInternal": log("CopyStringInternal", "", lambda mu: state["last"], _copy),
    "FreeStringInternal": log("FreeStringInternal", "", None, _free),
    "?sub_14017AB80@@YAXPEAUDataValidation@@PEBXHH_N@Z": log("validate", "ppii"),
    "?sub_14017AAE0@@YAXPEAUDataValidation@@PEBXHH@Z": log("record", "ppii", None, _tidy),
    "?Com_LogFileOpen@@YA_NXZ": log("Com_LogFileOpen", "", 0),
    "?Com_Error@@YAXW4errorParm_t@@PEBDZZ": log("Com_Error", "is"),
    "?SV_WaitServer@@YAXXZ": log("SV_WaitServer", ""),
    "?Com_CheckError@@YAXXZ": log("Com_CheckError", ""),
    "?Sys_IsMainThread@@YA_NXZ": log("Sys_IsMainThread", "", lambda mu: state["main"]),
    "?Sys_GetValue@@YAPEAXH@Z": lambda mu: 0x5D0000,  # va's two buffers
    "?Sys_Sleep@@YAXH@Z": log("Sys_Sleep", "i"),
    "?Sys_TempPriorityAtLeastNormalBegin@@YAXPEAUTempPriority@@@Z": log("PriorityBegin", "", None, _priority),
    "?Sys_TempPriorityEnd@@YAXPEAUTempPriority@@@Z": log("PriorityEnd", "p"),
    FUNC: log("domainFunc", "p", lambda mu: state["domain"], _used),
}

KINDS = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9]


def on_dvar(args, kinds=None, flags=None, n_strings=True):
    """A call on one dvar of the pool: args(r, w, dvar, kind) makes the arguments, in scratch memory where they point."""
    def make(r):
        seed = r.getrandbits(32)
        # arguments are fixed before the run, so the pool is built once here to know the addresses
        slot = r.randint(0, 0)
        dvar = va(P + "dvarPool") + SIZE * slot
        kind = r.choice(kinds or KINDS)
        fl = r.choice(flags or FLAGS)

        def setup(w):
            s = random.Random(seed)
            start(w, s)
            build(s, w)
            w.write(dvar, dvar_bytes(s, w, w.cstr("the_dvar"), kind, fl, va(FUNC) if s.random() < 0.15 else 0))
            args_setup = extra.get("setup")
            if args_setup:
                args_setup(s, w, dvar, kind)
        extra = {}
        return {"args": args(r, dvar, kind, extra), "setup": setup}
    return make


VAL, LIM = 0x5F0000, 0x5F0040  # values and limits passed by reference


def with_value(r, dvar, kind, extra, more=()):
    """(dvar, value by reference, ...)"""
    share = r.random()

    def setup(s, w, dvar, kind):
        cur, lat, res = (struct.unpack("<Q", bytes(w.m.mu.mem_read(dvar + o, 8)))[0] for o in (0x10, 0x20, 0x30))
        new = [w.cstr(s.choice(STRINGS)) for _ in range(3)]
        strings = [x for x in (cur, lat, res) if x] if share < 0.4 else new
        n = struct.unpack("<i", bytes(w.m.mu.mem_read(dvar + 0x40, 4)))[0] if kind == 6 else 3
        v = value(s, w, kind, strings or new, n)
        if kind == 6 and s.random() < 0.3:
            v = struct.pack("<i", s.choice([-1, n, 99, 0])) + bytes(12)
        elif share > 0.8 and kind != 7:  # the value it has
            v = bytes(w.m.mu.mem_read(dvar + s.choice([0x10, 0x30]), 16))
        w.m.mu.mem_write(VAL, v)
    extra["setup"] = setup
    return [dvar, VAL, *more]


def plain_value(kinds=KINDS):
    """(type, value, value or limits) for the functions without a dvar"""
    def make(r, second):
        kind = r.choice(kinds + [10, 200])
        seed = r.getrandbits(32)

        def setup(w):
            s = random.Random(seed)
            start(w, s)
            d, n = domain(s, w, kind)
            strings = [w.cstr(s.choice(STRINGS)) for _ in range(3)]
            v = value(s, w, kind, strings, n)
            if kind == 6 and s.random() < 0.4:
                v = struct.pack("<i", s.choice([-1, n, 99, 0])) + bytes(12)
            w.m.mu.mem_write(VAL, v)
            other = v if s.random() < 0.6 else value(s, w, kind, strings, n)
            if kind != 7 and s.random() < 0.4:  # the same but for one component
                at = 4 * s.randrange(4)
                other = other[:at] + f32(3.25) + other[at + 4:]
            w.m.mu.mem_write(VAL + 0x10, other)
            w.m.mu.mem_write(LIM, d)
        return kind, setup
    return make


def case(name, seed, n, inputs, ret="void", observe=None):
    r = random.Random(seed)
    return {"symbol": name, "build": STORE, "ret": ret, "fakes": FAKES, "observe": observe or {},
            "inputs": [inputs(r) for _ in range(n)]}


def cstr(s):
    return s.encode() + b"\0" * 8


def by_name(args=lambda r: [], **k):
    def make(r):
        seed = r.getrandbits(32)
        name = r.choice(NAMES + ["missing", "CG_FOV", "R_VSYNC"])

        def setup(w):
            s = random.Random(seed)
            start(w, s)
            build(s, w, **k)
        return {"args": [cstr(name), *args(r)], "setup": setup}
    return make


def _in_domain(r):
    kind, setup = plain_value()(r, None)
    return {"args": [kind, VAL, LIM], "setup": setup}


def _equal(r):
    kind, setup = plain_value()(r, None)
    return {"args": [kind, VAL, VAL + 0x10], "setup": setup}


def _clamp(r):
    kind, setup = plain_value()(r, None)
    return {"args": [bytes(16), kind, VAL, VAL + 0x10, LIM], "setup": setup}


def _to_value(r):
    kind, setup = plain_value()(r, None)
    # bytes the type leaves alone are whatever the stack held: the result is given a known start
    return {"args": [bytes(16), kind, LIM, cstr(r.choice(STRINGS))], "setup": setup}


def _to_enum(r):
    seed = r.getrandbits(32)

    def setup(w):
        s = random.Random(seed)
        start(w, s)
        w.m.mu.mem_write(LIM, domain(s, w, 6)[0])
    return {"args": [LIM, cstr(r.choice(STRINGS + ["o", "t", "AU", "of", "4", "3"]))], "setup": setup}


def f(x):
    return ("f", x)


def _register_new(r):
    seed, kind = r.getrandbits(32), r.choice(KINDS)
    count = r.choice([None, None, None, 4351, 4352])

    def setup(w):
        s = random.Random(seed)
        start(w, s)
        build(s, w, count=count)
        d, n = domain(s, w, kind)
        w.m.mu.mem_write(VAL, value(s, w, kind, [w.cstr("text")], n))
        w.m.mu.mem_write(LIM, d)
    return {"args": [cstr(r.choice(NAMES)), kind, r.choice(FLAGS), VAL, LIM, b"about\0"], "setup": setup}


def _reregister(r, explicit=False):
    """A dvar made by a config file (a string, DVAR_EXTERNAL) or by the code, registered again."""
    seed, kind = r.getrandbits(32), r.choice(KINDS)
    dvar = va(P + "dvarPool")
    outside = r.random() < 0.7
    old_kind = 7 if outside or explicit else kind if r.random() < 0.9 else r.choice(KINDS)
    old_flags = r.choice([0x100, 0x100, 0x101, 0x101, 0x102, 0x110]) if outside else r.choice([0, 1, 2, 4, 5, 0x10])
    flags = r.choice([0, 0, 1, 2, 3, 4, 5, 0x10, 0x100, 0x101, 0x2000, 0x40])

    def setup(w):
        s = random.Random(seed)
        start(w, s)
        build(s, w)
        w.write(dvar, dvar_bytes(s, w, w.cstr("cg_fov"), old_kind, old_flags))
        if old_kind == 7 and explicit:
            cur = w.cstr(s.choice(STRINGS))
            w.write(dvar + 0x10, struct.pack("<Q", cur))
        d, n = domain(s, w, kind)
        w.m.mu.mem_write(VAL, value(s, w, kind, [w.cstr("text"), w.cstr("abc")], n))
        w.m.mu.mem_write(LIM, d)
    args = [dvar, b"cg_fov\0", kind, flags, VAL, LIM]
    return {"args": args if explicit else args + [b"about\0"], "setup": setup}


def _set_int_args(r, dvar, kind, extra):
    return [dvar, r.choice([0, 1, 2, 5, -1, 100, 2**31 - 1]) & 0xFFFFFFFF]


def _lock(r):
    a, b = r.randint(-1, 3), r.randint(-1, 3)

    def setup(w):
        begin(w.m)
        w.write(va(P + "g_dvarCritSect"), struct.pack("<ii", a, b))
    return {"args": [], "setup": setup}


def _colour(r):
    return f(r.choice(FLOATS))


DV = "TDvarValue@@"
SETTER_KINDS = [0, 1, 5, 6, 7, 7, 8]
CASES = [
    case("?Dvar_DisableRegistration@@YAXXZ", 603, 20, lambda r: []),
    case("?Dvar_EnableRegistration@@YAXXZ", 597, 20, lambda r: []),
    case("?Dvar_CompareNames@@YA_NPEBUdvar_t@@0@Z", 619, 60, lambda r: (lambda a, b, s: {
        "args": [VAL, LIM], "setup": lambda w: (start(w, random.Random(1)), w.m.mu.mem_write(VAL, struct.pack("<Q", w.cstr(a))),
                                                w.m.mu.mem_write(LIM, struct.pack("<Q", w.cstr(b))))})(
        r.choice(NAMES + ["CG_FOV"]), r.choice(NAMES + ["CG_FOV"]), 0), ret="char"),
    case("?Dvar_ErrorCleanup@@YAXXZ", 714, 40, _lock),
    case("?Dvar_SetInAutoExec@@YAX_N@Z", 722, 20, lambda r: [r.choice([0, 1])]),
    case("?Dvar_OverrideCheatProtection@@YAX_N@Z", 729, 20, lambda r: [r.choice([0, 1])]),
    case("?Dvar_IsValidName@@YA_NPEBD@Z", 782, 80, lambda r: [cstr(r.choice(NAMES + STRINGS + ["a_b9", "\x7f"]))]
         if r.random() < 0.95 else [0], ret="char"),
    case(f"?Dvar_AssignCurrentStringValue@@YAXPEAUdvar_t@@PEA{DV}PEBD@Z", 851, 120,
         on_dvar(lambda r, d, k, e: [d, bytes(16), cstr(r.choice(STRINGS[:6]))], [7])),
    case(f"?Dvar_AssignResetStringValue@@YAXPEAUdvar_t@@PEA{DV}PEBD@Z", 875, 120,
         on_dvar(lambda r, d, k, e: [d, bytes(16), cstr(r.choice(STRINGS[:6]))], [7])),
    case("?Dvar_EnumToString@@YAPEBDPEBUdvar_t@@@Z", 887, 60, on_dvar(lambda r, d, k, e: [d], [6]), ret="cstr"),
    case("?Dvar_IndexStringToEnumString@@YAPEBDPEBUdvar_t@@PEBD@Z", 900, 120,
         on_dvar(lambda r, d, k, e: [d, cstr(r.choice(["0", "1", "2", "4", "", "a", "1a", "-1", "03", "99"]))], [6]),
         ret="cstr"),
    case(f"?Dvar_ValueToString@@YAPEBDPEBUdvar_t@@{DV}@Z", 997, 500, on_dvar(
        lambda r, d, k, e: [d, d + r.choice([0x10, 0x20])], KINDS + [10]), ret="cstr"),
    case("?Dvar_StringToEnum@@YAHPEBTDvarLimits@@PEBD@Z", 1150, 300, _to_enum, ret="int"),
    case("?Dvar_StringToColor@@YAXPEBDQEAE@Z", 1185, 100, lambda r: [cstr(" ".join(
        "%g" % r.choice([0, 0.1, 0.5, 1, 2, -1, 0.499, 0.0019, 0.00196, 0.998]) for _ in range(r.randint(0, 5)))), bytes(4)]),
    case("?Dvar_StringToValue@@YA?ATDvarValue@@ETDvarLimits@@PEBD@Z", 1198, 600, _to_value, ret="int64"),
    case("?Dvar_DisplayableValue@@YAPEBDPEBUdvar_t@@@Z", 1254, 60, on_dvar(lambda r, d, k, e: [d]), ret="cstr"),
    case("?Dvar_DisplayableLatchedValue@@YAPEBDPEBUdvar_t@@@Z", 1270, 60, on_dvar(lambda r, d, k, e: [d]), ret="cstr"),
    case("?Dvar_ClampValueToDomain@@YA?ATDvarValue@@ET1@T1@TDvarLimits@@@Z", 1307, 900, _clamp, ret="int64"),
    case(f"?Dvar_ValueInDomain@@YA_NE{DV}TDvarLimits@@@Z", 1372, 900, _in_domain, ret="char"),
    case(f"?Dvar_ValuesEqual@@YAHE{DV}0@Z", 1598, 600, _equal, ret="char"),
    case(f"?Dvar_SetLatchedValue@@YAXPEAUdvar_t@@{DV}@Z", 1640, 600, on_dvar(with_value)),
    case(f"?Dvar_SetVariant@@YAXPEAUdvar_t@@{DV}W4DvarSetSource@@@Z", 1718, 3000,
         on_dvar(lambda r, d, k, e: with_value(r, d, k, e, (r.randint(0, 4),)))),
    case("?Dvar_FindMalleableVar@@YAPEAUdvar_t@@PEBD@Z", 1962, 200, by_name(), ret="int64"),
    case("?Dvar_FindVar@@YAPEBUdvar_t@@PEBD@Z", 1995, 100, by_name(), ret="int64"),
    case("?Dvar_ClearModified@@YAXPEBUdvar_t@@@Z", 2001, 40, on_dvar(lambda r, d, k, e: [d])),
    case("?Dvar_SetModified@@YAXPEBUdvar_t@@@Z", 2032, 40, on_dvar(lambda r, d, k, e: [d])),
    case("?Dvar_GetBool@@YA_NPEBD@Z", 2137, 100, by_name(kinds=[0, 7]), ret="char"),
    case("?Dvar_GetInt@@YAHPEBD@Z", 2153, 100, by_name(kinds=[5, 6, 7]), ret="int"),
    case("?Dvar_GetFloat@@YAMPEBD@Z", 2169, 100, by_name(kinds=[1, 7]), ret="float"),
    case("?Dvar_GetString@@YAPEBDPEBD@Z", 2201, 100, by_name(kinds=[6, 7]), ret="cstr"),
    case("?Dvar_GetVariantString@@YAPEBDPEBD@Z", 2216, 100, by_name(), ret="cstr"),
    case("?Dvar_GetVariantStringWithDefault@@YAPEBDPEBD0@Z", 2246, 100, by_name(lambda r: [b"default\0"]), ret="cstr"),
    case(f"?Dvar_UpdateResetValue@@YAXPEAUdvar_t@@{DV}@Z", 2391, 400, on_dvar(with_value)),
    case(f"?Dvar_MakeExplicitType@@YAXPEAUdvar_t@@PEBDEI{DV}TDvarLimits@@@Z", 2522, 1000,
         lambda r: _reregister(r, True)),
    case(f"?Dvar_Reregister@@YAXPEAUdvar_t@@PEBDEI{DV}TDvarLimits@@1@Z", 2636, 3000, _reregister),
    case(f"?Dvar_RegisterNew@@YAPEBUdvar_t@@PEBDEITDvarValue@@TDvarLimits@@0@Z", 2752, 600, _register_new, ret="int64"),
    case("?Dvar_RegisterBool@@YAPEBUdvar_t@@PEBD_NI0@Z", 2914, 150,
         by_name(lambda r: [r.choice([0, 1]), r.choice(FLAGS), b"d\0"]), ret="int64"),
    case("?Dvar_RegisterInt@@YAPEBUdvar_t@@PEBDHHHI0@Z", 2926, 150,
         by_name(lambda r: [r.choice([0, 5]), 0, 9, r.choice(FLAGS), b"d\0"]), ret="int64"),
    case("?Dvar_RegisterFloat@@YAPEBUdvar_t@@PEBDMMMI0@Z", 2939, 150,
         by_name(lambda r: [f(65.0), f(1.0), f(80.0), r.choice(FLAGS), b"d\0"]), ret="int64"),
    case("?Dvar_RegisterVec2@@YAPEBUdvar_t@@PEBDMMMMI0@Z", 2952, 150,
         by_name(lambda r: [f(1.0), f(2.0), f(0.0), f(80.0), r.choice(FLAGS), b"d\0"]), ret="int64"),
    case("?Dvar_RegisterVec3@@YAPEBUdvar_t@@PEBDMMMMMI0@Z", 2973, 150,
         by_name(lambda r: [f(1.0), f(2.0), f(3.0), f(0.0), f(80.0), r.choice(FLAGS), b"d\0"]), ret="int64"),
    case("?Dvar_RegisterVec3Color@@YAPEBUdvar_t@@PEBDMMMMI0@Z", 2996, 150,
         by_name(lambda r: [f(0.5), f(0.25), f(1.0), f(4.0), r.choice(FLAGS), b"d\0"]), ret="int64"),
    case("?Dvar_RegisterVec4@@YAPEBUdvar_t@@PEBDMMMMMMI0@Z", 3013, 150,
         by_name(lambda r: [f(1.0), f(2.0), f(3.0), f(4.0), f(0.0), f(80.0), r.choice(FLAGS), b"d\0"]), ret="int64"),
    case("?Dvar_RegisterString@@YAPEBUdvar_t@@PEBD0I0@Z", 3037, 150,
         by_name(lambda r: [cstr(r.choice(STRINGS)), r.choice(FLAGS), b"d\0"]), ret="int64"),
    case("?Dvar_RegisterColor@@YAPEBUdvar_t@@PEBDMMMMI0@Z", 3073, 300,
         by_name(lambda r: [_colour(r), _colour(r), _colour(r), _colour(r), r.choice(FLAGS), b"d\0"]), ret="int64"),
    case("?Dvar_SetBoolFromSource@@YAXPEBUdvar_t@@_NW4DvarSetSource@@@Z", 3089, 200,
         on_dvar(lambda r, d, k, e: [d, r.choice([0, 1]), r.randint(0, 4)], [0, 7])),
    case("?Dvar_SetIntFromSource@@YAXPEBUdvar_t@@HW4DvarSetSource@@@Z", 3106, 200,
         on_dvar(lambda r, d, k, e: _set_int_args(r, d, k, e) + [r.randint(0, 4)], [5, 6, 7])),
    case("?Dvar_SetFloatFromSource@@YAXPEBUdvar_t@@MW4DvarSetSource@@@Z", 3129, 200,
         on_dvar(lambda r, d, k, e: [d, f(r.choice(FLOATS)), r.randint(0, 4)], [1, 7])),
    case("?Dvar_SetBool@@YAXPEBUdvar_t@@_N@Z", 3275, 100, on_dvar(lambda r, d, k, e: [d, r.choice([0, 1])], [0, 7])),
    case("?Dvar_SetInt@@YAXPEBUdvar_t@@H@Z", 3281, 100, on_dvar(_set_int_args, [5, 6, 7])),
    case("?Dvar_SetFloat@@YAXPEBUdvar_t@@M@Z", 3287, 100, on_dvar(lambda r, d, k, e: [d, f(r.choice(FLOATS))], [1, 7])),
    case("?Dvar_SetString@@YAXPEBUdvar_t@@PEBD@Z", 3311, 200,
         on_dvar(lambda r, d, k, e: [d, cstr(r.choice(STRINGS))], [6, 7])),
    case("?Dvar_SetFromStringFromSource@@YAXPEBUdvar_t@@PEBDW4DvarSetSource@@@Z", 3323, 600,
         on_dvar(lambda r, d, k, e: [d, cstr(r.choice(STRINGS)), r.randint(0, 4)], [0, 1, 4, 5, 6, 7])),
    case("?Dvar_SetFromString@@YAXPEBUdvar_t@@PEBD@Z", 3346, 100,
         on_dvar(lambda r, d, k, e: [d, cstr(r.choice(STRINGS))], [0, 1, 4, 5, 6, 7])),
    case("?Dvar_SetBoolByName@@YAXPEBD_N@Z", 3352, 100, by_name(lambda r: [r.choice([0, 1])], kinds=[0, 7])),
    case("?Dvar_SetIntByName@@YAXPEBDH@Z", 3364, 100, by_name(lambda r: [r.randint(-5, 50) & 0xFFFFFFFF], kinds=[5, 6, 7])),
    case("?Dvar_SetStringByName@@YAXPEBD0@Z", 3431, 100, by_name(lambda r: [cstr(r.choice(STRINGS))], kinds=[6, 7])),
    case("?Dvar_SetFromStringByNameFromSource@@YAPEBUdvar_t@@PEBD0W4DvarSetSource@@@Z", 3455, 200,
         by_name(lambda r: [cstr(r.choice(STRINGS)), r.randint(0, 4)], kinds=[0, 1, 5, 6, 7]), ret="int64"),
    case("?Dvar_SetCommand@@YAXPEBD0@Z", 3473, 400, by_name(lambda r: [cstr(r.choice(STRINGS))], kinds=[0, 1, 5, 6, 7])),
    case("?Dvar_SetDomainFunc@@YAXPEBUdvar_t@@P6A_NPEAU1@TDvarValue@@@Z@Z", 3517, 150,
         on_dvar(lambda r, d, k, e: [d, r.choice([0, va(FUNC), va(FUNC)])])),
    case("?Dvar_AddFlags@@YAXPEBUdvar_t@@H@Z", 3554, 60, on_dvar(lambda r, d, k, e: [d, r.choice(FLAGS)])),
    case("?Dvar_Reset@@YAXPEBUdvar_t@@W4DvarSetSource@@@Z", 3586, 300, on_dvar(lambda r, d, k, e: [d, r.randint(0, 4)])),
]


def _enum_args(r):
    seed = r.getrandbits(32)
    name = r.choice(NAMES)

    def setup(w):
        s = random.Random(seed)
        start(w, s)
        build(s, w)
        n, p = enum_list(s, w)
        w.m.mu.mem_write(LIM, bytes(w.m.mu.mem_read(p, 8 * n + 8)))
    return {"args": [cstr(name), LIM, 0, r.choice(FLAGS), b"d\0"], "setup": setup}


CASES.append(case("?Dvar_RegisterEnum@@YAPEBUdvar_t@@PEBDQEBQEBDHI0@Z", 3056, 150, _enum_args, ret="int64"))
