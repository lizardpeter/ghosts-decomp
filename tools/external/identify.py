#!/usr/bin/env python3
"""Name the Store exes' functions that come from the open-source libraries in external/.

    python3 tools/external/identify.py                what it finds; tools/external/extent.py writes the record
    python3 tools/external/identify.py --validate     score the method on the Xbox One server, whose names are known

Needs the exes (tools/fetch_originals.py <build> .work/originals --only exe) of both Store builds and the PS4 server
(--validate: the Xbox One server too), mingw-w64, capstone, numpy and pefile.

A library's functions are linked together and in the same order in every build: the linker takes a static library's files
one after the other, and the game's own source files' functions alphabetically. So a library is identified as a sequence:

1. Content. Every function gets the constants, structure offsets, floats, strings and arithmetic it uses. How alike two
   functions are is the share of that content they have in common, rare content counting for more.
2. Place. Functions with rare content find where a library lies in the target exe.
3. Order. There, the best order-preserving pairing of the library's functions with the exe's is found.
4. A pair is kept only if its content agrees (`content`: alike enough, and neither function is more like another one of
   the block), or if it says too little to compare (a wrapper of a few instructions) but the functions right before and
   after it are kept pairs, next to each other in both builds, and its size is the reference's (`order`).

Position alone never identifies a function. What is left in a block between two of a library's functions is recorded
without a name (`between`), as is a function only that library calls (`callee`): tools/external/extent.py.

References, in the order they are tried: the PS4 server (its PDB names Speex, zlib, LibTomCrypt, LibTomMath and ODE); the
libraries compiled here from external/, for what only the client has (FLAC, stb_image); and for the campaign
exe the multiplayer one, which the same compiler built.
"""
import math
import os
import pickle
import re
import struct
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

import capstone
import numpy as np
import pefile
from capstone import x86

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import model  # noqa: E402
from libraries import LIBRARIES  # noqa: E402

ROOT = check.ROOT
SERVER, XB3 = "iw6_ds_ps4", "iw6_ds_xb3"
MP, SP = check.BUILDS
COMPILED = ("flac", "stb_image")  # not in the server
MARGIN = 0x1800      # how far past its seeds a block may reach
CLUSTER_GAP = 0x5000
CONTENT, STRONG = 0.45, 0.75

# original source folders (as the PDBs give them) -> library
SOURCES = [(r"libHttpClient/", "libHttpClient"), (r"xbox-live-api/", "xbox-live-api"),
           (r"((db_)?zlib|zlib-1\.1\.4)/", "zlib"), (r"flac-1\.2\.1/", "flac"), (r"physics/ode/src/", "ode"),
           (r"(mjpeg|stb_image-1\.33)/stb_image\.c", "stb_image"), (r"(.*/)?speex(-1\.1\.9)?(/|$)", "speex"),
           (r".*/libtomcrypt-1\.17/", "libtomcrypt"), (r".*/libtommath-0\.41/", "libtommath"),
           (r".*/libs/libnatpmp/", "libnatpmp")]


def library_of(source):
    return next((name for pattern, name in SOURCES if re.match(pattern, source or "")), None)


class Fn:
    __slots__ = ("va", "size", "n", "content", "calls", "name", "source", "library")

    def __init__(self, va, size, name="", source="", library=None):
        self.va, self.size, self.name, self.source, self.library = va, size, name, source, library


def read(path, functions):
    """Fill in the content of functions (sorted by address) of a PE file."""
    pe = pefile.PE(str(path), fast_load=True)
    base, image = pe.OPTIONAL_HEADER.ImageBase, pe.get_memory_mapped_image()
    end = pe.sections[0].VirtualAddress + pe.sections[0].Misc_VirtualSize
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True
    for f in functions:
        c, f.n, f.calls = Counter(), 0, []
        lo, hi = f.va, f.va + f.size
        for ins in md.disasm(bytes(image[lo - base:hi - base]), lo):
            f.n += 1
            m, ops = ins.mnemonic, ins.operands
            immediate = bool(ops) and ops[0].type == x86.X86_OP_IMM
            if m == "call" or m == "jmp" and immediate and not lo <= ops[0].imm < hi:
                f.calls.append(ops[0].imm if immediate else 0)
                continue
            if m[0] == "j":
                continue
            for o in ops:
                if o.type == x86.X86_OP_IMM and not (m in ("sub", "add") and ins.op_str.startswith("rsp")):
                    c["i%x" % (o.imm & 0xffffffff)] += 1
                elif o.type == x86.X86_OP_MEM and o.mem.base == x86.X86_REG_RIP:
                    at = ins.address + ins.size + o.mem.disp - base
                    if not end <= at < len(image) - 16:
                        continue
                    text = image[at:at + 64].split(b"\0")[0]
                    if o.size in (4, 8, 16) and m[-2:] in ("ss", "sd", "ps", "pd"):
                        c["f" + image[at:at + o.size].hex()] += 1
                    elif len(text) >= 5 and all(32 <= b < 127 or b in (9, 10) for b in text):
                        c["s" + text.decode()] += 2
                    elif m == "lea" and at + 32 <= len(image) and len(set(image[at:at + 32])) >= 6:
                        c["t" + bytes(image[at:at + 32]).hex()] += 1  # a constant table (or data, which differs)
                elif o.type == x86.X86_OP_MEM and o.mem.base not in (x86.X86_REG_RSP, x86.X86_REG_RBP, 0) and o.mem.disp:
                    c["d%x" % (o.mem.disp & 0xffffffff)] += 1
            op = re.sub(r"(ss|sd|ps|pd)$", "F", m)
            if op in ("mulF", "addF", "subF", "divF", "sqrtF", "imul", "idiv", "div", "xor", "shl", "shr", "sar", "rol",
                      "ror", "bswap"):
                c["m" + op] += 1
        f.content = c
    return functions


def cached(key, path, make):
    """Disassembling an exe takes half a minute: keep it in .work/ until the exe or the function table changes."""
    store = ROOT / ".work" / "external" / f"identify-{key}.pkl"
    stamp = [(str(p), p.stat().st_mtime) for p in path if p.exists()]
    if store.exists():
        old, rows = pickle.loads(store.read_bytes())
        if old == stamp:
            functions = []
            for va, size, name, source, library, n, content, calls in rows:
                f = Fn(va, size, name, source, library)
                f.n, f.content, f.calls = n, content, calls
                functions.append(f)
            return functions
    functions = make()
    store.parent.mkdir(parents=True, exist_ok=True)
    store.write_bytes(pickle.dumps((stamp, [(f.va, f.size, f.name, f.source, f.library, f.n, f.content, f.calls)
                                            for f in functions])))
    return functions


def exe(build):
    path = Path(os.environ.get("IW6_ORIGINALS", ROOT / ".work" / "originals")) / f"{build}.exe"

    def make():
        table = [Fn(int(va, 16), f.size, f.name if f.source else "", f.source, library_of(f.source))
                 for va, f in sorted(model.load(build).items()) if f.size]
        return read(path, table)
    return cached(build, [path, ROOT / "analysis" / build / "functions.tsv", Path(__file__)], make)


def compiled(name):
    """A library of external/, built for Windows x64 as one DLL, as a reference whose names are its symbols."""
    lib = next(l for l in LIBRARIES if l["name"] == name)
    objects = check.build(lib)
    dll = check.OUT / f"{name}.dll"
    check.run([check.CC, "-shared", "-Wl,--unresolved-symbols=ignore-all", *objects.values(), "-o", dll, "-lws2_32"])
    unit = {}
    for u, o in objects.items():
        for _, _, _, symbols, flags in check.coff(o):
            if flags & 0x20:
                unit.update({s: u for _, s in symbols if not s.startswith(".")})
    base = pefile.PE(str(dll), fast_load=True).OPTIONAL_HEADER.ImageBase
    out = subprocess.run([check.CC[:-3] + "nm", "-n", str(dll)], capture_output=True, text=True, check=True).stdout
    symbols = [(int(a, 16), s) for a, t, s in (l.split() for l in out.splitlines() if len(l.split()) == 3) if t in "tT"]
    functions = [Fn(va, nxt - va, s, f"{lib['dir']}/{unit[s]}", name)
                 for (va, s), (nxt, _) in zip(symbols, symbols[1:]) if s in unit and 0 < nxt - va < 0x8000]
    # the game compiled these among its own files: alphabetical within a file
    functions.sort(key=lambda f: (f.source, f.name))
    assert base
    order = {id(f): i for i, f in enumerate(functions)}
    read(dll, functions)
    return sorted(functions, key=lambda f: order[id(f)])


def weigh(*builds):
    seen, n = Counter(), 0
    for functions in builds:
        for f in functions:
            seen.update(f.content.keys())
            n += 1
    return {k: math.log(n / v) for k, v in seen.items()}


def alike(a, b, rare):
    """(0..1, how much rare content they share)"""
    ratio = min(a.n, b.n) / max(a.n, b.n, 1)
    if ratio < 0.3:
        return 0.0, 0.0
    both = every = 0.0
    for k in dict.fromkeys((*a.content, *b.content)):  # in a fixed order: the sums must not depend on hashing
        x, y, w = a.content.get(k, 0) ** 0.5, b.content.get(k, 0) ** 0.5, rare.get(k, 9.0)
        both += w * min(x, y)
        every += w * max(x, y)
    if not every:
        return (0.5 * ratio if ratio > 0.8 else 0.0), 0.0
    return both / every * (0.5 + 0.5 * ratio), both


def blocks(reference, target, rare):
    """The places in the target where the reference's functions with rare content are found."""
    index = defaultdict(list)
    for j, t in enumerate(target):
        for k in t.content:
            if rare[k] > 4.5:
                index[k].append(j)
    seeds = []
    for r in reference:
        votes = Counter()
        for k in r.content:
            for j in index.get(k, ()):
                votes[j] += rare[k]
        for j, _ in votes.most_common(4):
            score, shared = alike(r, target[j], rare)
            if score > 0.6 and shared > 20:
                seeds.append(j)
    seeds = sorted(set(seeds))
    group, out = [], []
    for j in seeds + [None]:
        if j is None or group and target[j].va - target[group[-1]].va > CLUSTER_GAP:
            if len(group) >= 3:
                lo, hi = target[group[0]].va - MARGIN, target[group[-1]].va + MARGIN
                out.append([k for k in range(group[0], -1, -1) if target[k].va >= lo][::-1] +
                           [k for k in range(group[0] + 1, len(target)) if target[k].va <= hi])
            group = []
        if j is not None:
            group.append(j)
    return out


def pair(reference, target, rare):
    """[(reference function, target function, how, score, the weight of its block)] of one library in one exe."""
    found, total = {}, {}
    for block in blocks(reference, target, rare):
        T = [target[j] for j in block]
        n, m = len(reference), len(T)
        S, W = np.zeros((n, m)), np.zeros((n, m))
        for i, r in enumerate(reference):
            for j, t in enumerate(T):
                S[i, j], W[i, j] = alike(r, t, rare)
        D = np.zeros((n + 1, m + 1))
        for i in range(1, n + 1):
            for j in range(1, m + 1):
                D[i, j] = max(D[i - 1, j], D[i, j - 1], D[i - 1, j - 1] + S[i - 1, j - 1] - 0.12)
        i, j, path = n, m, []
        while i and j:
            if D[i, j] == D[i - 1, j]:
                i -= 1
            elif D[i, j] == D[i, j - 1]:
                j -= 1
            else:
                i, j = i - 1, j - 1
                path.append((i, j))
        path.reverse()
        paired = set(path)
        kept = {}
        for i, j in path:
            s, w = S[i, j], W[i, j]
            if w >= 4 and s >= CONTENT and (s >= STRONG or s >= max(S[i].max(), S[:, j].max()) - 1e-9):
                kept[i] = (j, "content")
        # what says too little, between two kept neighbours
        while True:
            by_target = {j: i for i, (j, _) in kept.items()}
            new = {}
            for i, j in path:
                if i in kept or not 0.8 <= reference[i].size / T[j].size <= 1.25 or S[i, j] < CONTENT:
                    continue
                before = kept.get(i - 1, (None,))[0] == j - 1 and by_target.get(j - 1) == i - 1
                after = kept.get(i + 1, (None,))[0] == j + 1
                run = [k for k in range(i, n) if (k, j + k - i) in paired]
                if before and after or before and closes(run, i, j, kept):
                    new[i] = (j, "order")
            if not new:
                break
            kept.update(new)
        # an isolated pair in a block is chance
        if len(kept) < 3:
            continue
        weight = sum(S[i, j] for i, (j, _) in kept.items())
        for i, (j, how) in kept.items():
            va = T[j].va
            if va not in found or found[va][3] < S[i, j]:
                found[va] = (reference[i], T[j], how, float(S[i, j]))
                total[va] = weight
    # one target for one reference function
    best = {}
    for va, row in found.items():
        k = id(row[0])
        if k not in best or (total[best[k][1].va], best[k][3]) < (total[va], row[3]):
            best[k] = row
    return sorted(((*row, total[row[1].va]) for row in best.values()), key=lambda r: r[1].va)


def closes(run, i, j, kept):
    """Whether the consecutive pairs from i on reach a kept pair without a gap in either build."""
    for step, k in enumerate(run):
        if k != i + step:
            return False
        if k in kept:
            return kept[k][0] == j + step
    return False


def libraries(functions):
    """{sequence: functions}. The game has two edited copies of zlib, each a sequence of its own."""
    out = defaultdict(list)
    for f in functions:
        if f.library:
            out[f.library + ("/db" if f.source.startswith("db_") else "")].append(f)
    return out


def identify(references, target, rare):
    """{target va: (library, how, name, source, score)}; the first reference that names a function wins."""
    names = {}
    for reference in references:
        here = {}
        for functions in libraries(reference).values():
            for r, t, how, score, weight in pair(functions, target, rare):
                if t.va not in here or here[t.va][0] < weight:
                    here[t.va] = weight, (r.library, how, r.name, r.source, score)
        for va, (_, row) in here.items():
            names.setdefault(va, row)
    return names


def agreement(names, target, references):
    """Of the calls between named functions, the share that the reference's functions of those names also make: evidence
    the pairing never used."""
    calls = defaultdict(set)
    for reference in references:
        at = {f.va: f.name for f in reference}
        for f in reference:
            if f.library:
                calls[f.name] |= {at.get(c) for c in f.calls}
    good = all_ = 0
    bad = []
    for t in target:
        if t.va in names:
            for c in set(t.calls):
                if c in names:
                    all_ += 1
                    ok = names[c][2] in calls[names[t.va][2]]
                    good += ok
                    if not ok:
                        bad.append((names[t.va][2], names[c][2]))
    return good, all_, bad


def validate():
    reference, target = exe(SERVER), exe(XB3)
    rare = weigh(reference, target)
    truth = {f.va: f.name for f in target}
    result = Counter()
    for va, (library, how, name, _, _) in identify([reference], target, rare).items():
        result[how, name == truth[va]] += 1
        if name != truth[va]:
            print(f"  {library} {va:09X}: {name}, is {truth[va]} ({how})")
    for how in ("content", "order"):
        ok, no = result[how, True], result[how, False]
        print(f"{how}: {ok} right, {no} wrong ({ok / max(ok + no, 1):.1%})")


def upstream(library, name):
    """Whether the library's published source has a function of this name (the game's authors added some of their own, and
    gave their second copy of zlib's functions the prefix db_)."""
    name = re.sub(r"^db_", "", name)
    if library not in upstream.text:
        lib = next(l for l in LIBRARIES if l["name"] == library)
        upstream.text[library] = "\n".join(
            p.read_text(errors="replace") for p in sorted((check.EXTERNAL / lib["dir"]).rglob("*"))
            if p.suffix in (".c", ".cpp", ".h"))
    text = upstream.text[library]
    method = re.match(r"(\w+)::(~?\w+)$", name)
    if method and method[1] == method[2].lstrip("~"):  # a constructor or destructor
        return bool(re.search(rf"\b{re.escape(method[1])}\s*::\s*{re.escape(method[2])}\s*\(", text))
    return bool(re.search(rf"\b{re.escape(name.split('::')[-1])}\s*\(", text))


upstream.text = {}


def all_names():
    """{build: names} of both Store exes."""
    server, compiled_ones, mp, sp = exe(SERVER), [compiled(n) for n in COMPILED], exe(MP), exe(SP)
    rare = weigh(server, mp)
    out = {MP: identify([server, *compiled_ones], mp, rare)}
    named = []
    for f in mp:
        g = Fn(f.va, f.size)
        g.n, g.content, g.calls = f.n, f.content, f.calls
        if f.va in out[MP]:
            g.library, _, g.name, g.source, _ = out[MP][f.va]
        named.append(g)
    out[SP] = identify([named, server, *compiled_ones], sp, weigh(server, mp, sp))
    for build, references, target in ((MP, [server, *compiled_ones], mp), (SP, [server, *compiled_ones, named], sp)):
        good, every, bad = agreement(out[build], target, references)
        print(f"{build}: {len(out[build])} functions named; {good} of {every} calls between them are the reference's"
              + "".join(f"\n  not: {a} -> {b}" for a, b in bad))
    return out


if __name__ == "__main__":
    if "--validate" in sys.argv:
        validate()
    else:
        for build, names in all_names().items():
            print(build, dict(Counter(v[0] for v in names.values())), dict(Counter(v[1] for v in names.values())))
