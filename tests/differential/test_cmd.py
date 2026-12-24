"""Differential cases for qcommon/cmd.cpp (the command buffer, the tokenizer and the command dispatcher) against the Store
build.

The command lists are built in scratch memory with functions of the original that are faked: a call logs the command's
name and the whole of cmd_args as the command sees it. Every other thing a line can reach is faked and logged with its
arguments. Lines are random text over the characters the parsers treat specially, plus the edge lengths.
"""
import random
import struct

from logfakes import begin, log, text_at
from syms import va

STORE = "iw6mp64_MSStore_ship"
LC = "W4LocalClientNum_t@@"
ENTER, LEAVE = "?Sys_EnterCriticalSection@@YAXW4CriticalSection@@@Z", "?Sys_LeaveCriticalSection@@YAXW4CriticalSection@@@Z"
SINGLE = f"?Cmd_ExecuteSingleCommand@@YAX{LC}HPEBD@Z"
SERVER_TEXT = "iw6s@qcommon/cmd.cpp@@Cbuf_AddServerText_f"
CRIT = {ENTER: "i", LEAVE: "i"}
LARGE_BUF = 0x5E0000
PIECES = ['"', '"', ";", "\n", "\r", "//", "/*", "*/", "/", " ", "  ", "\\\"", "\\", "\t", "\x16", "\x17", "\x1e", "\x01",
          "\x0e", "\x1c", "\x7f", "\xe9", "a", "bc", "set", "p0 ", "P0", "bind x", "unbindall", "seta a b", "cmd1"]
FUNCS = ["?Key_Bind_f@@YAXXZ", "?Key_Unbind_f@@YAXXZ", "?Key_Unbindall_f@@YAXXZ", "?CL_InitKeyCommands@@YAXXZ"]
state = {}


def text(r, most=12):
    return "".join(r.choice(PIECES) for _ in range(r.randint(0, most))).encode("latin-1")


def cstr(b):
    return b + b"\0" * 8


def line_ish(r):
    roll = r.random()
    if roll < 0.12:  # around the longest line
        n = r.choice([4093, 4094, 4095, 4096, 4097, 5000])
        return b"x" * n + r.choice([b"", b";", b"\n", b"\ncmd1 a", b"y"])
    return text(r)


def args_seen(symbol):
    """What a command finds in the arguments."""
    def after(m, mu):
        base = va(symbol)
        d = bytes(mu.mem_read(base, 0xA8))
        nest = struct.unpack_from("<i", d)[0]
        if not 0 <= nest < 8:
            return ("nesting", nest)
        client, controller, argc = (struct.unpack_from("<i", d, o + 4 * nest)[0] for o in (4, 0x24, 0x44))
        argv = struct.unpack_from("<Q", d, 0x68 + 8 * nest)[0]
        ptrs = struct.unpack(f"<{argc}Q", bytes(mu.mem_read(argv, 8 * argc))) if 0 < argc <= 512 else ()
        return (nest, client, controller, argc, *(text_at(mu, p) for p in ptrs))
    return after


def args_state(r, w, symbol, priv, nesting):
    """Argument pools as nested lines leave them."""
    used_argv, used_text = r_choice(r, [0, 0, 3, 400, 505, 511]), r_choice(r, [0, 0, 17, 8000, 0x1FFC, 0x1FFE])
    base = va(symbol)
    w.write(base, struct.pack("<i", nesting))
    pool = va(priv)
    w.write(pool + 0x3000, struct.pack("<8i", *(r.randint(0, 100) for _ in range(8))))
    w.write(pool + 0x3020, struct.pack("<ii", used_argv, used_text))


def r_choice(r, xs):
    return xs[r.randrange(len(xs))]


def commands(r, w, symbol, names, server_text=True):
    """A command list; some functions are null, one is the "give it to the server" marker."""
    head = 0
    for n in names:
        fn = r.choice([va(f) for f in FUNCS] * 2 + [0] + ([va(SERVER_TEXT)] * 3 if server_text else []))
        head = w.alloc(struct.pack("<QQQ", head, w.cstr(n), fn))
    w.u64(va(symbol), head)
    return head


NAMES = ["bind", "Set", "cmd1", "a", "abc", "exec", "wait", "x"]


def world(r, nesting=None, lists=True):
    seed = r.getrandbits(32)

    def setup(w):
        s = random.Random(seed)
        begin(w.m)
        state.clear()
        state.update(dvar=s.choice([0, 0, 1]), game=s.choice([0, 0, 1]))
        args_state(s, w, "?cmd_args@@3UCmdArgs@@A", "iw6s@qcommon/cmd.cpp@@cmd_argsPrivate", s.randint(-1, 5))
        args_state(s, w, "?sv_cmd_args@@3UCmdArgs@@A", "iw6s@qcommon/cmd.cpp@@sv_cmd_argsPrivate", s.randint(-1, 5))
        if lists:
            commands(s, w, "iw6s@qcommon/cmd.cpp@@cmd_functions", s.sample(NAMES, s.randint(0, len(NAMES))))
            commands(s, w, "iw6s@qcommon/cmd.cpp@@sv_cmd_functions", s.sample(NAMES, s.randint(0, len(NAMES))), False)
        running = s.choice([None, 0, 1, 1])
        dvar = 0
        if running is not None:
            dvar = w.alloc(bytes(0x60))
            w.write(dvar + 0x10, bytes([running]))
        w.u64(va("com_sv_running"), dvar)
        w.write(va("cmd_wait"), struct.pack("<i", s.choice([0, 0, 0, 1, 5, -1])))
    return setup


def line(r):
    """A command line, mostly a known command's."""
    if r.random() < 0.75:
        name = r.choice(NAMES + ["ABC", "unknown", "BIND"])
        return (name + r.choice(["", " ", " 1", " x \"two words\" y", " \"\\\"q\\\"\""])).encode() + (
            text(r, 5) if r.random() < 0.5 else b"")
    return text(r)


BOTH = {f: log(f[1:].split("@")[0], "", after=lambda m, mu: args_seen("?cmd_args@@3UCmdArgs@@A")(m, mu) +
               args_seen("?sv_cmd_args@@3UCmdArgs@@A")(m, mu)) for f in FUNCS}
HANDLERS = {
    **BOTH,
    "?SV_WaitServer@@YAXXZ": log("SV_WaitServer", ""),
    "?Com_CheckError@@YAXXZ": log("Com_CheckError", ""),
    "?Dvar_Command@@YAHXZ": log("Dvar_Command", "", lambda mu: state.get("dvar", 0),
                                args_seen("?cmd_args@@3UCmdArgs@@A")),
    "?SV_GameCommand@@YAHXZ": log("SV_GameCommand", "", lambda mu: state.get("game", 0)),
    f"?CL_ForwardCommandToServer@@YAX{LC}PEBD@Z": log("CL_ForwardCommandToServer", "is"),
    "?UI_IncExpressionExecuteTime@@YAXXZ": log("UI_IncExpressionExecuteTime", ""),
}


def _add_more(m, mu):
    """A command that adds text or sets a wait, as real ones do. The log has the line's length and end as well."""
    from unicorn.x86_const import UC_X86_REG_R8
    whole = text_at(mu, mu.reg_read(UC_X86_REG_R8))
    if state.get("add"):
        extra = state.pop("add")
        arr = va("iw6s@qcommon/cmd.cpp@@cmd_textArray")
        data, maxsize, cmdsize = struct.unpack("<Qii", bytes(mu.mem_read(arr, 16)))
        m._emulated_write(data + cmdsize, extra + b"\0")
        m._emulated_write(arr + 12, struct.pack("<i", cmdsize + len(extra)))
    if "wait" in state:
        m._emulated_write(va("cmd_wait"), struct.pack("<i", state.pop("wait")))
    return len(whole), whole[-8:]


RUN_LINE = {SINGLE: log("Cmd_ExecuteSingleCommand", "iis", after=_add_more),
            "?UI_IncExpressionExecuteTime@@YAXXZ": HANDLERS["?UI_IncExpressionExecuteTime@@YAXXZ"]}


def buffer_state(r, content, maxsize=0x10000):
    funcs = [r.choice(FUNCS) for _ in range(r.choice([0, 0, 1, 3, 31, 32]))]
    wait = r.choice([0, 0, 0, 0, 2])
    later = {"add": text(r, 4)} if r.random() < 0.4 else {}
    if r.random() < 0.2:
        later["wait"] = r.choice([1, 3])

    def setup(w):
        begin(w.m)
        state.clear()
        state.update(later)
        p = "iw6s@qcommon/cmd.cpp@@"
        w.write(va(p + "cmd_textArray"), struct.pack("<Qii", va(p + "cmd_text_buf"), maxsize, len(content)))
        w.write(va(p + "cmd_text_buf"), content + b"\0")
        w.write(va(p + "cmd_funcCount"), struct.pack("<I", len(funcs)))
        w.write(va(p + "cmd_funcArray"), b"".join(struct.pack("<Q", va(f)) for f in funcs))
        w.write(va("cmd_wait"), struct.pack("<i", wait))
    return setup


def case(name, seed, n, inputs, ret="void", fakes=None, observe=None, limit=2_000_000):
    r = random.Random(seed)
    return {"symbol": name, "build": STORE, "ret": ret, "fakes": fakes or {}, "observe": observe or {},
            "instruction_limit": limit, "inputs": [inputs(r) for _ in range(n)]}


def _with_buffer(args):
    def make(r):
        content = b"".join(line_ish(r) for _ in range(r.randint(0, 4)))
        near = r.random() < 0.3
        a = args(r)
        room = len(content) + (len(a[1].rstrip(b"\0")) if len(a) > 1 and isinstance(a[1], bytes) else 0)
        maxsize = max(1, room + r.randint(-3, 4)) if near else 0x10000
        return {"args": a, "setup": buffer_state(r, content, maxsize)}
    return make


def _tokenize(r):
    pool = bytearray(0x3028)
    struct.pack_into("<ii", pool, 0x3020, r.randint(0, 511), r.choice([0, 0, 9, 8000, 0x1FFC, 0x1FFD, 0x1FFE]))
    max_tokens = r.choice([512, 512, 512, 1, 2, 3, 5, 0])
    line = text(r, 25) + (b"z" * r.choice([0, 0, 0, 9000]) if r.random() < 0.1 else b"")

    def setup(w):
        begin(w.m)
        w.write(ARGV, bytes(8 * 600))
        w.write(POOL, bytes(pool))
    ARGV, POOL = va("iw6s@qcommon/cmd.cpp@@cmd_argsPrivate") + 0x2000, va("iw6s@qcommon/cmd.cpp@@cmd_argsPrivate")
    return {"args": [cstr(line), max_tokens, ARGV, POOL], "setup": setup}


def _exec_file(r):
    """exec: the config files from disk, everything else from a rawfile."""
    name = r.choice(["config_mp.cfg", "players2/config_mp.cfg", "CONFIG_MP", "keys_mp", "keys_mp.cfg", "default_mp",
                     "mp/x.cfg", "a" * 70, "\\keys_mp.cfg", "gamedata"])
    argc = r.choice([2, 2, 2, 2, 2, 1, 3])
    files = {f: r.choice([None, b"bind a b\nseta c d\nquit", b"", text(r)]) for f in ("first", "second", "raw")}
    controller = r.randint(0, 3)

    def setup(w):
        begin(w.m)
        state.clear()
        state.update(files={k: (w.cstr(v) if v is not None else 0) for k, v in files.items()}, reads=["first", "second"])
        argv = w.alloc(struct.pack("<4Q", w.cstr("exec"), w.cstr(name), w.cstr("more"), 0))
        base = va("?cmd_args@@3UCmdArgs@@A")
        w.write(base, struct.pack("<i", 2))
        w.write(base + 0x24 + 8, struct.pack("<i", controller))
        w.write(base + 0x44 + 8, struct.pack("<i", argc))
        w.write(base + 0x68 + 16, struct.pack("<Q", argv))
    return {"args": [], "setup": setup}


def _read_file(m, mu):
    from unicorn.x86_const import UC_X86_REG_RDX
    which = state["reads"].pop(0) if state.get("reads") else None
    m._emulated_write(mu.reg_read(UC_X86_REG_RDX), struct.pack("<Q", state["files"].get(which, 0) if which else 0))


DISK = "?Cmd_ExecuteSingleCommandFromDisk@@YAXW4LocalClientNum_t@@HPEBD@Z"
FILES = {
    "FS_ReadFile": log("FS_ReadFile", "s", 0, _read_file),
    "FS_FreeFile": log("FS_FreeFile", "p"),
    "?DB_ReadRawFile@@YAPEADPEBDPEADH@Z": log("DB_ReadRawFile", "sqi", lambda mu: state["files"]["raw"]),
    "??0LargeLocal@@QEAA@_K@Z": lambda mu: None,
    "?GetBuf@LargeLocal@@QEAAPEAXXZ": lambda mu: LARGE_BUF,
    "??1LargeLocal@@QEAA@XZ": log("LargeLocal::~LargeLocal", ""),
    "?Dvar_OverrideCheatProtection@@YAX_N@Z": log("Dvar_OverrideCheatProtection", "b"),
    DISK: log("Cmd_ExecuteSingleCommandFromDisk", "iis"),
    SINGLE: log("Cmd_ExecuteSingleCommand", "iis"),
    "?UI_IncExpressionExecuteTime@@YAXXZ": log("UI_IncExpressionExecuteTime", ""),
}


def _buffer_text(r):
    def setup(w):
        begin(w.m)
        state.clear()
    body = b"".join(line_ish(r) for _ in range(r.randint(0, 5)))
    return {"args": [0, r.randint(0, 3), cstr(body), va(SINGLE)], "setup": setup}


def _add_command(symbol):
    def make(r):
        name = r.choice(NAMES + ["new", "Bind", "bin", "binds", ""])
        seed = r.getrandbits(32)

        def setup(w):
            s = random.Random(seed)
            begin(w.m)
            commands(s, w, symbol, s.sample(NAMES, s.randint(0, len(NAMES))))
        return {"args": [cstr(name.encode()), va(FUNCS[0]), 0x5F0000], "setup": setup}
    return make


def _simple(args=lambda r: []):
    return lambda r: {"args": args(r), "setup": world(r)}


def _args_out(r):
    size = r.choice([1, 2, 3, 8, 20, 64])
    return [r.randint(0, 6), b"\xcc" * 80, size]


def _tokenized(r):
    """cmd_args and sv_cmd_args holding a line."""
    argv = [text(r, 3).replace(b"\0", b"") for _ in range(r.randint(0, 5))]

    def setup(w):
        begin(w.m)
        for symbol in ("?cmd_args@@3UCmdArgs@@A", "?sv_cmd_args@@3UCmdArgs@@A"):
            base = va(symbol)
            p = w.alloc(b"".join(struct.pack("<Q", w.cstr(a)) for a in argv) + bytes(8))
            w.write(base, struct.pack("<i", 1))
            w.write(base + 0x44 + 4, struct.pack("<i", len(argv)))
            w.write(base + 0x68 + 8, struct.pack("<Q", p))
    return setup


def _wait(r):
    a = r.choice(["3", "0", "-2", "x", "12abc", ""])
    argc = r.choice([1, 2, 2, 2, 3])

    def setup(w):
        begin(w.m)
        base = va("?cmd_args@@3UCmdArgs@@A")
        w.write(base, struct.pack("<i", 0))
        w.write(base + 0x44, struct.pack("<i", argc))
        w.u64(base + 0x68, w.alloc(struct.pack("<3Q", w.cstr("wait"), w.cstr(a), w.cstr("z"))))
    return {"args": [], "setup": setup}


def _server_argv(r):
    """An argument of the server's command at some nesting, there or past the last."""
    nesting, words = r.randint(0, 7), [r.choice(["", "map", "a b", "x" * 40]) for _ in range(r.randint(0, 5))]

    def setup(w):
        base = va("?sv_cmd_args@@3UCmdArgs@@A")
        w.write(base, struct.pack("<i", nesting))
        w.write(base + 0x44 + 4 * nesting, struct.pack("<i", len(words)))
        w.u64(base + 0x68 + 8 * nesting, w.alloc(b"".join(struct.pack("<Q", w.cstr(x)) for x in words) + b"\0" * 8))
    return {"args": [r.randint(0, 6)], "setup": setup}


CF, SF = "iw6s@qcommon/cmd.cpp@@cmd_functions", "iw6s@qcommon/cmd.cpp@@sv_cmd_functions"
CASES = [
    case("?Cmd_Wait_f@@YAXXZ", 159, 40, _wait),
    case("?Cbuf_Init@@YAXXZ", 180, 20, lambda r: {"args": [], "setup": buffer_state(r, b"abc")}, observe=CRIT),
    case(f"?Cbuf_AddText@@YAX{LC}PEBD@Z", 247, 400, _with_buffer(lambda r: [0, cstr(line_ish(r))]), observe=CRIT),
    case(f"?Cbuf_AddCall@@YAX{LC}P6AX0@Z@Z", 287, 60, _with_buffer(lambda r: [0, va(FUNCS[1])]), observe=CRIT),
    case(f"?Cbuf_InsertText@@YAX{LC}PEBD@Z", 320, 300, _with_buffer(lambda r: [0, cstr(line_ish(r))]), observe=CRIT),
    case("?Cmd_AddServerCommandInternal@@YAXPEBDP6AXXZPEAUcmd_function_s@@@Z", 427, 100, _add_command(SF)),
    case(f"?Cbuf_ExecuteBufferInternal@@YAX{LC}HPEBDP6AX0H1@Z@Z", 481, 400, _buffer_text, fakes=RUN_LINE),
    case(f"?Cbuf_ExecuteBuffer@@YAX{LC}HPEBD@Z", 527, 100,
         lambda r: {**(i := _buffer_text(r)), "args": i["args"][:3]}, fakes=RUN_LINE),
    case(f"?Cbuf_Execute@@YAX{LC}H@Z", 637, 500, _with_buffer(lambda r: [0, r.randint(0, 3)]),
         fakes={**RUN_LINE, **HANDLERS}, observe=CRIT),
    case(f"?Cmd_ExecFromDisk@@YA_N{LC}HPEBD@Z", 679, 60,
         lambda r: {**_exec_file(r), "args": [0, r.randint(0, 3), b"keys.cfg\0"]}, ret="char", fakes=FILES),
    case("?Cmd_Exec_f@@YAXXZ", 754, 200, _exec_file, fakes=FILES),
    case("?Cmd_ArgsBuffer@@YAXHPEADH@Z", 800, 300, lambda r: {"args": _args_out(r), "setup": _tokenized(r)}),
    case("?SV_Cmd_ArgvBuffer@@YAXHPEADH@Z", 893, 100, lambda r: {"args": _args_out(r), "setup": _tokenized(r)}),
    case("?Cmd_TokenizeStringInternal@@YAHPEBDHQEAPEBDPEAUCmdArgsPrivate@@@Z", 987, 2000, _tokenize, ret="int"),
    case("?Cmd_TokenizeStringWithLimit@@YAXPEBDH@Z", 1167, 200,
         _simple(lambda r: [cstr(text(r)), r.choice([512, 1, 2, 4])])),
    case("?Cmd_TokenizeString@@YAXPEBD@Z", 1173, 200, _simple(lambda r: [cstr(text(r))])),
    case("?Cmd_EndTokenizedString@@YAXXZ", 1179, 60, _simple()),
    case("?SV_Cmd_TokenizeString@@YAXPEBD@Z", 1185, 200, _simple(lambda r: [cstr(text(r))])),
    case("?SV_Cmd_EndTokenizedString@@YAXXZ", 1191, 60, _simple()),
    case("?Cmd_AddCommandInternal@@YAXPEBDP6AXXZPEAUcmd_function_s@@@Z", 1210, 100, _add_command(CF)),
    case("?Cmd_RemoveCommand@@YAXPEBD@Z", 1235, 100, lambda r: {**(i := _add_command(CF)(r)), "args": i["args"][:1]}),
    case("?Cmd_Shutdown@@YAXXZ", 1284, 20, _simple()),
    case(SINGLE, 1502, 1500, lambda r: {"args": [0, r.randint(0, 3), cstr(line(r))], "setup": world(r)}, fakes=HANDLERS),
    case(DISK, 1612, 200, lambda r: {
        "args": [0, r.randint(0, 3), cstr(r.choice(["unbindall", "UNBINDALL x", "bind a b", "bin", "bind", "seta x y",
                                                    "set x y", "seta", " seta x y", "quit", "Seta q", ""]).encode())],
        "setup": world(r)}, fakes={SINGLE: log("Cmd_ExecuteSingleCommand", "iis")}),
    case("?Cmd_Init@@YAXXZ", 1708, 60, _simple()),
    # cmd.h's inline, which the PS4 server has a function of its own for (the Store build has none)
    {"symbol": "?SV_Cmd_Argv@@YAPEBDH@Z", "ret": "cstr", "build": "iw6_ds_ps4",
     "inputs": [_server_argv(random.Random(i)) for i in range(300)]},
]
