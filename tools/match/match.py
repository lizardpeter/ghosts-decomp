#!/usr/bin/env python3
"""Match functions of a target build (retail, no symbols) to a reference build (with PDB/MAP).

    python3 tools/match/match.py <reference-build> <target-build> [--originals DIR] [--same-compiler]

--same-compiler tightens the size check for two builds compiled the same way (e.g. the two server
builds, which is how the matcher is validated against ground truth: tools/match/validate.py).

Reads analysis/<build>/functions.tsv and ghidra/callgraph.tsv for both builds, and the two original exes
(from DIR, default .work/originals, fetched with tools/fetch_originals.py; an Arxan-protected build must be its
unpacked image) and disassembles every function to find its references to strings and its distinctive
immediates: x64, or PowerPC for the Xbox 360 references (machine 0x1F2), where addresses and 32-bit constants
are built from lis plus addi/ori or a load's displacement and tables hold 32-bit big-endian pointers.

Writes analysis/<target>/match/<reference>.tsv (generated; never hand-edit), then merges every reference's file
into analysis/<target>/match/functions.tsv in target.toml order (a later reference only fills functions no earlier
one matched; disagreements go to match/conflicts.tsv):
  target_va  ref_build  ref_va  ref_name  source  method  confidence  evidence

Methods, in the order they run:
  record     records/names.tsv: a target function already identified by hand, when the reference has exactly one
             function of that name (anchors propagation; not structurally checked)
  string     the pair are the only functions in their builds referencing a given string
             (several such strings strengthen the match; conflicting candidates are dropped)
  constant   the same with distinctive numeric immediates (at least two shared, each unique on both sides)
  named      a string registered or tabled together with exactly one function on each side: a string and a
             function address loaded for the same call (Cmd_AddCommand("name", Func)), or a {name, ..., function}
             entry in a data table (script built-ins, callbacks)
  callee     propagation: a matched pair's unmatched callees pair up when each side has exactly one
             candidate with the same matched-callee signature, or exactly one unmatched callee
  caller     the same, upwards through callers
Propagated pairs must also pass structural checks (shared strings when both reference any, size
ratio, callee count). Every match records its evidence. Nothing is matched on position: the retail build is linked with
whole-program optimization and reordered (docs/retail-builds.md).
"""
import bisect
import collections
import csv
import re
import struct
import sys
from pathlib import Path

import pefile

ROOT = Path(__file__).resolve().parents[2]
csv.field_size_limit(1 << 30)


def read_tsv(path):
    with open(path, newline="") as f:
        return list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))


class Build:
    def __init__(self, build_id, exe):
        self.id = build_id
        a = ROOT / "analysis" / build_id
        rows = read_tsv(a / "functions.tsv")
        self.fn = {}
        for r in rows:
            if r.get("thunk_of"):
                continue
            va = int(r["va"], 16)
            self.fn[va] = {"va": va, "size": int(r["size"] or 0),
                           "name": r.get("pdb_name") or r.get("ghidra_name", ""), "source": r.get("source", "")}
        self.starts = sorted(self.fn)
        self.callees = collections.defaultdict(set)
        self.callers = collections.defaultdict(set)
        for e in read_tsv(a / "ghidra" / "callgraph.tsv"):
            c, d = int(e["caller"], 16), int(e["callee"], 16)
            if c in self.fn and d in self.fn and c != d:
                self.callees[c].add(d)
                self.callers[d].add(c)
        self._scan(exe)

    def owner(self, addr):
        i = bisect.bisect_right(self.starts, addr) - 1
        if i < 0:
            return None
        f = self.fn[self.starts[i]]
        return f["va"] if addr < f["va"] + max(f["size"], 1) else None

    def _scan(self, exe):
        pe = pefile.PE(str(exe), fast_load=True)
        self.machine = pe.FILE_HEADER.Machine
        if pe.FILE_HEADER.Machine == 0x1F2:
            self._scan_ppc(pe)
        else:
            self._scan_x64(exe)

    def _scan_x64(self, exe):
        """One x64 disassembly pass over every function: the C strings it references and its distinctive
        immediates. x64 code reaches data RIP-relatively (lea rcx, [rip+disp]), so references are resolved from
        the decoded operands rather than by scanning for absolute addresses as on x86."""
        import capstone
        pe = pefile.PE(str(exe), fast_load=True)
        base = pe.OPTIONAL_HEADER.ImageBase
        size = pe.OPTIONAL_HEADER.SizeOfImage
        secs = {s.Name.rstrip(b"\0"): s for s in pe.sections}
        strs = {}
        for name in (b".rdata", b".data"):
            s = secs.get(name)
            if not s:
                continue
            d, va = s.get_data(), base + s.VirtualAddress
            for m in re.finditer(rb"[\x20-\x7e\t\n\r]{5,}\x00", d):
                strs[va + m.start()] = m.group()[:-1]
        text = secs[b".text"]
        tva, tdata = base + text.VirtualAddress, text.get_data()
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        md.detail = True
        rip = capstone.x86.X86_REG_RIP
        self.str_refs = collections.defaultdict(set)    # string -> {function}
        self.fn_strs = collections.defaultdict(set)     # function -> {string}
        self.const_refs = collections.defaultdict(set)  # immediate -> {function}
        self.fn_consts = collections.defaultdict(set)
        self.named = collections.defaultdict(set)      # string -> {function it names}: registrations, tables
        for va, f in self.fn.items():
            off = va - tva
            if off < 0 or off >= len(tdata) or f["size"] <= 0:
                continue
            recent = []  # last few RIP-relative targets: ("s", string) or ("f", function)
            for ins in md.disasm(tdata[off:off + f["size"]], va):
                if ins.mnemonic.startswith("call") or ins.mnemonic.startswith("j"):
                    recent = []  # a registration's arguments are loaded between two calls
                for op in ins.operands:
                    if op.type == capstone.x86.X86_OP_MEM and op.mem.base == rip and op.mem.index == 0:
                        target = ins.address + ins.size + op.mem.disp
                        s = strs.get(target)
                        if s is not None:
                            self.str_refs[s].add(va)
                            self.fn_strs[va].add(s)
                            recent.append(("s", s))
                        elif ins.mnemonic == "lea" and target in self.fn:
                            recent.append(("f", target))
                        kinds = {k for k, _ in recent[-4:]}
                        if kinds == {"s", "f"}:
                            names = [x for k, x in recent[-4:] if k == "s"]
                            funcs = [x for k, x in recent[-4:] if k == "f"]
                            if len(names) == 1 and len(funcs) == 1:
                                self.named[names[0]].add(funcs[0])
                                recent = []
                    elif op.type == capstone.x86.X86_OP_IMM:
                        v = op.imm & 0xFFFFFFFFFFFFFFFF
                        if v < 0x10000 or v > 0xFFFFFFFFFFFF0000 or base <= v < base + size:
                            continue
                        if 0xFFFF0000 <= v <= 0xFFFFFFFF:
                            continue  # small negative 32-bit values
                        if v & (v - 1) == 0 or (v + 1) & v == 0:
                            continue  # powers of two and low-bit masks are everywhere
                        self.const_refs[v].add(va)
                        self.fn_consts[va].add(v)
        # data tables of {const char *name; ...; function pointer} (script built-ins, command and callback tables)
        for name in (b".rdata", b".data"):
            sec = secs.get(name)
            if not sec:
                continue
            d = sec.get_data()
            for i in range(0, len(d) - 32, 8):
                sv = struct.unpack_from("<Q", d, i)[0]
                st = strs.get(sv)
                if st is None:
                    continue
                for k in (8, 16, 24):
                    fv = struct.unpack_from("<Q", d, i + k)[0]
                    if fv in self.fn:
                        self.named[st].add(fv)
                        break
                    if strs.get(fv) is not None:
                        break  # next entry's name: no function in this entry


    # PowerPC D-form loads and stores (lwz..stfdu) and DS-form ld/std: base register + 16-bit displacement
    _PPC_MEM = set(range(32, 56)) | {58, 62}
    _PPC_GPR_LOADS = {32, 33, 34, 35, 40, 41, 42, 43, 46, 58}
    # opcode-31 forms whose destination is rA (logical, shift, sign-extend, count) rather than rD
    # opcode-31 forms that write no general register: compares, stores, cache and sync, vector and float indexed
    _PPC_XO_NO_GPR_DEST = {0, 32, 4, 68, 151, 183, 215, 247, 407, 439, 149, 181, 662, 918, 150, 214, 54, 86, 246,
                           278, 470, 1014, 598, 854, 982, 144, 467, 7, 39, 71, 103, 135, 167, 199, 231, 359, 487,
                           519, 551, 535, 567, 599, 631, 663, 695, 727, 759, 983}
    _PPC_XO_DEST_RA = {28, 60, 444, 412, 316, 476, 124, 284, 24, 536, 792, 824, 26, 922, 954, 986, 27, 539, 794,
                       58, 413}

    def _scan_ppc(self, pe):
        """The same pass for Xbox 360 PowerPC (big-endian, 32-bit addresses). An address or a 32-bit constant is
        built in two instructions: lis rX,hi then addi/ori rY,rX,lo, or a load/store with displacement lo off rX.
        Register values are tracked linearly through each function: a value is known from its lis until the
        register is written by anything else, and calls (bl) clear the volatile registers r0, r3-r12."""
        base = pe.OPTIONAL_HEADER.ImageBase
        size = pe.OPTIONAL_HEADER.SizeOfImage
        secs = {s.Name.rstrip(b"\0"): s for s in pe.sections}
        strs = {}
        for name in (b".rdata", b".data"):
            s = secs.get(name)
            if not s:
                continue
            d, va = s.get_data(), base + s.VirtualAddress
            for m in re.finditer(rb"[\x20-\x7e\t\n\r]{5,}\x00", d):
                strs[va + m.start()] = m.group()[:-1]
        text = secs[b".text"]
        tva, tdata = base + text.VirtualAddress, text.get_data()
        self.str_refs = collections.defaultdict(set)
        self.fn_strs = collections.defaultdict(set)
        self.const_refs = collections.defaultdict(set)
        self.fn_consts = collections.defaultdict(set)
        self.named = collections.defaultdict(set)

        def sext16(v):
            return v - 0x10000 if v & 0x8000 else v

        for va, f in self.fn.items():
            off = va - tva
            if off < 0 or off >= len(tdata) or f["size"] <= 0:
                continue
            regs = {}
            recent = []
            end = min(off + f["size"], len(tdata)) & ~3
            for o in range(off, end, 4):
                w = struct.unpack_from(">I", tdata, o)[0]
                op, rd, ra, imm = w >> 26, (w >> 21) & 31, (w >> 16) & 31, w & 0xFFFF
                value = None  # an address or constant this instruction completes
                if op == 15:  # addis; lis when rA = 0
                    regs[rd] = ((imm << 16) & 0xFFFFFFFF) if ra == 0 else None
                    continue
                if op == 14 and ra:  # addi rD, rA, simm
                    hi = regs.get(ra)
                    value = None if hi is None else (hi + sext16(imm)) & 0xFFFFFFFF
                    regs[rd] = value
                elif op == 24:  # ori rA, rS, uimm
                    hi = regs.get(rd)
                    value = None if hi is None else hi | imm
                    regs[ra] = value
                elif op in self._PPC_MEM and ra:
                    hi = regs.get(ra)
                    disp = sext16(imm & ~3 if op in (58, 62) else imm)
                    value = None if hi is None else (hi + disp) & 0xFFFFFFFF
                    if op in self._PPC_GPR_LOADS:
                        regs[rd] = None  # lfs/lfd write a float register
                    if op in (33, 35, 37, 39, 41, 43, 45, 49, 51, 53, 55):
                        regs[ra] = None  # update forms write the base back
                elif op == 18:  # b / bl
                    if w & 1:
                        for r in (0, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12):
                            regs.pop(r, None)
                        recent = []
                    continue
                elif op == 31:
                    xo = (w >> 1) & 0x3FF
                    if xo in self._PPC_XO_DEST_RA:
                        regs[ra] = None
                    elif xo not in self._PPC_XO_NO_GPR_DEST:
                        regs[rd] = None
                    continue
                elif op in (20, 21, 23, 25, 26, 27, 28, 29, 30):  # rotates and the other logical immediates
                    regs[ra] = None
                    continue
                elif op in (7, 8, 12, 13, 14) or op in self._PPC_GPR_LOADS:  # mulli subfic addic li, loads off r0
                    regs[rd] = None
                    continue
                else:
                    continue
                if value is None:
                    continue
                st = strs.get(value)
                if st is not None:
                    self.str_refs[st].add(va)
                    self.fn_strs[va].add(st)
                    recent.append(("s", st))
                elif op == 14 and value in self.fn:
                    recent.append(("f", value))
                elif not (base <= value < base + size):
                    v = value
                    if v >= 0x10000 and v < 0xFFFF0000 and v & (v - 1) and (v + 1) & v:
                        self.const_refs[v].add(va)
                        self.fn_consts[va].add(v)
                    continue
                else:
                    continue
                kinds = {k for k, _ in recent[-4:]}
                if kinds == {"s", "f"}:
                    names = [x for k, x in recent[-4:] if k == "s"]
                    funcs = [x for k, x in recent[-4:] if k == "f"]
                    if len(names) == 1 and len(funcs) == 1:
                        self.named[names[0]].add(funcs[0])
                        recent = []
        # data tables of {const char *name; ...; function pointer}, 32-bit big-endian pointers
        for name in (b".rdata", b".data"):
            sec = secs.get(name)
            if not sec:
                continue
            d = sec.get_data()
            for i in range(0, len(d) - 16, 4):
                st = strs.get(struct.unpack_from(">I", d, i)[0])
                if st is None:
                    continue
                for k in (4, 8, 12):
                    fv = struct.unpack_from(">I", d, i + k)[0]
                    if fv in self.fn:
                        self.named[st].add(fv)
                        break
                    if strs.get(fv) is not None:
                        break

def main():
    ref_id, tgt_id = sys.argv[1], sys.argv[2]
    originals = Path(sys.argv[sys.argv.index("--originals") + 1]) if "--originals" in sys.argv \
        else ROOT / ".work" / "originals"
    ref = Build(ref_id, originals / f"{ref_id}.exe")
    tgt = Build(tgt_id, originals / f"{tgt_id}.exe")

    match = {}       # tgt va -> (ref va, method, confidence, evidence)
    matched_ref = {}  # ref va -> tgt va

    size_lo, size_hi = (0.5, 2.0) if "--same-compiler" in sys.argv else (0.15, 6.0)

    def compatible(t, r):
        """Cheap structural checks a propagated pair must pass."""
        ts, rs = tgt.fn_strs.get(t, set()), ref.fn_strs.get(r, set())
        if ts and rs and not (ts & rs):
            return False  # both reference strings, none in common
        if ts and not rs:
            return False  # target has strings the reference function never references
        tz, rz = tgt.fn[t]["size"], ref.fn[r]["size"]
        if tz and rz and not (size_lo <= tz / rz <= size_hi):
            return False
        tc, rc = len(tgt.callees[t]), len(ref.callees[r])
        if max(tc, rc) >= 4 and min(tc, rc) * 4 < max(tc, rc):
            return False
        return True

    # Across architectures (an Xbox 360 PowerPC reference for an x64 target) the reference is IW's "Test"
    # configuration, which keeps small helpers out of line that the final builds inline: a string unique to the
    # helper then sits in its caller in the target. Such a caller is much larger than the helper, so a pair whose
    # target is more than 2.5 times the reference's size is refused, whatever the method. Measured on the Store
    # build against the PS4 server's matches: this drops 14 of the 66 pairs the two references disagree on and 24
    # of the 482 they agree on (docs/matching.md).
    cross_arch = ref.machine != tgt.machine

    def accept(t, r, method, conf, ev):
        if t in match or r in matched_ref:
            return False
        if method != "record" and cross_arch and ref.fn[r]["size"] and tgt.fn[t]["size"] > 2.5 * ref.fn[r]["size"]:
            return False
        if method not in ("string", "record") and not compatible(t, r):
            return False
        match[t] = (r, method, conf, ev)
        matched_ref[r] = t
        return True

    # 0. records/names.tsv: functions already identified in the target by hand (authored, each with its method and
    # evidence) anchor the matching when the reference has exactly one function of that name; propagation then
    # starts from them as well
    ref_by_name = collections.defaultdict(list)
    for va, f in ref.fn.items():
        ref_by_name[f["name"]].append(va)
    for rec in read_tsv(ROOT / "records" / "names.tsv"):
        if rec["build"] != tgt_id or rec["kind"] != "function" or rec["method"] == "unnamed":
            continue
        t, cands = int(rec["va"], 16), ref_by_name.get(rec["name"], [])
        if t in tgt.fn and len(cands) == 1:
            accept(t, cands[0], "record", 1.0, f"records/names.tsv ({rec['method']})")

    # 1. unique strings
    votes = collections.defaultdict(lambda: collections.defaultdict(list))  # tgt -> ref -> [strings]
    for s, rfs in ref.str_refs.items():
        tfs = tgt.str_refs.get(s)
        if len(rfs) == 1 and tfs and len(tfs) == 1:
            votes[next(iter(tfs))][next(iter(rfs))].append(s)
    by_ref = collections.defaultdict(set)
    for t, cands in votes.items():
        for r in cands:
            by_ref[r].add(t)
    for t, cands in votes.items():
        if len(cands) != 1:
            continue  # target function pulled toward several reference functions: inlining, skip
        r, ss = next(iter(cands.items()))
        if len(by_ref[r]) != 1:
            continue  # reference function's strings spread over several target functions
        conf = min(0.99, 0.80 + 0.05 * len(ss))
        accept(t, r, "string", conf, f"{len(ss)} unique string(s): " + repr(ss[0][:60].decode("latin1")))
    n_string = len(match)

    # 1b. unique numeric constants: same rules as strings, but a pair needs two constants (one is too weak)
    cvotes = collections.defaultdict(lambda: collections.defaultdict(list))
    for v, rfs in ref.const_refs.items():
        tfs = tgt.const_refs.get(v)
        if len(rfs) == 1 and tfs and len(tfs) == 1:
            cvotes[next(iter(tfs))][next(iter(rfs))].append(v)
    cby_ref = collections.defaultdict(set)
    for t, cands in cvotes.items():
        for r in cands:
            cby_ref[r].add(t)
    for t, cands in cvotes.items():
        if len(cands) != 1:
            continue
        r, vs = next(iter(cands.items()))
        if len(cby_ref[r]) != 1 or len(vs) < 2:
            continue
        accept(t, r, "constant", min(0.95, 0.75 + 0.05 * len(vs)),
               f"{len(vs)} unique constant(s): " + ", ".join(f"{v:#x}" for v in vs[:4]))

    # 1c. names attached to functions by registrations (Cmd_AddCommand("name", Func)) and data tables
    nvotes = collections.defaultdict(lambda: collections.defaultdict(list))
    for st, rfs in ref.named.items():
        tfs = tgt.named.get(st)
        if len(rfs) == 1 and tfs and len(tfs) == 1:
            nvotes[next(iter(tfs))][next(iter(rfs))].append(st)
    nby_ref = collections.defaultdict(set)
    for t, cands in nvotes.items():
        for r in cands:
            nby_ref[r].add(t)
    for t, cands in nvotes.items():
        if len(cands) != 1:
            continue
        r, ss = next(iter(cands.items()))
        if len(nby_ref[r]) != 1:
            continue
        accept(t, r, "named", min(0.97, 0.85 + 0.04 * len(ss)),
               f"registered/tabled under {len(ss)} name(s): " + repr(ss[0][:60].decode("latin1")))

    # 2./3. call-graph propagation until nothing changes
    def signature(build, va, mapping):
        """Matched neighbours of a function, expressed in reference addresses."""
        return (frozenset(mapping(x) for x in build.callees[va] if mapping(x) is not None),
                frozenset(mapping(x) for x in build.callers[va] if mapping(x) is not None))

    rounds = 0
    while True:
        rounds += 1
        added = 0
        for direction in ("callee", "caller"):
            for t, (r, *_rest) in list(match.items()):
                tn = [x for x in (tgt.callees[t] if direction == "callee" else tgt.callers[t]) if x not in match]
                rn = [x for x in (ref.callees[r] if direction == "callee" else ref.callers[r]) if x not in matched_ref]
                if not tn or not rn:
                    continue
                if len(tn) == 1 and len(rn) == 1:
                    if accept(tn[0], rn[0], direction, 0.75, f"only unmatched {direction} of {ref.fn[r]['name']}"):
                        added += 1
                    continue
                # pair by matched-neighbour signature when it is unique on both sides
                tsig = collections.defaultdict(list)
                for x in tn:
                    tsig[signature(tgt, x, lambda v: match[v][0] if v in match else None)].append(x)
                rsig = collections.defaultdict(list)
                for x in rn:
                    rsig[signature(ref, x, lambda v: v if v in matched_ref else None)].append(x)
                for sig, txs in tsig.items():
                    if len(txs) == 1 and len(rsig.get(sig, [])) == 1 and (sig[0] or len(sig[1]) > 1):
                        if accept(txs[0], rsig[sig][0], direction, 0.85,
                                  f"{direction} of {ref.fn[r]['name']} with the same {len(sig[0])} matched callees "
                                  f"and {len(sig[1])} matched callers"):
                            added += 1
        if not added:
            break

    out = ROOT / "analysis" / tgt_id / "match"
    out.mkdir(parents=True, exist_ok=True)
    with open(out / f"{ref_id}.tsv", "w", newline="\n") as f:
        f.write(HEADER)
        for t in sorted(match):
            r, method, conf, ev = match[t]
            rf = ref.fn[r]
            f.write(f"{t:09X}\t{ref_id}\t{r:09X}\t{rf['name']}\t{rf['source']}\t{method}\t{conf:.2f}\t"
                    f"{ev.replace(chr(9), ' ').replace(chr(10), ' ')}\n")
    methods = collections.Counter(m[1] for m in match.values())
    print(f"{tgt_id} <- {ref_id}: {len(match):,} of {len(tgt.fn):,} target functions matched "
          f"({100 * len(match) / len(tgt.fn):.1f}%); by method {dict(methods)}; propagation rounds {rounds}")
    merge(tgt_id)


HEADER = "target_va\tref_build\tref_va\tref_name\tsource\tmethod\tconfidence\tevidence\n"


def merge(tgt_id):
    """match/functions.tsv: every reference's pairs (match/<reference>.tsv), the references taken in target.toml
    order. A target function keeps the pair from the first reference that matched it; a later reference only
    fills functions nothing earlier matched, and never with a name an earlier reference gave another function.
    Disagreements (same function, another name; same name, another function) are listed in match/conflicts.tsv
    rather than resolved."""
    import tomllib
    out = ROOT / "analysis" / tgt_id / "match"
    order = [b["id"] for b in tomllib.load(open(ROOT / "target.toml", "rb"))["build"]]
    refs = sorted((p for p in out.glob("*.tsv") if p.stem in order and p.stem != tgt_id),
                  key=lambda p: order.index(p.stem))
    rows, conflicts = {}, []
    named = {}  # name -> target function, from the references already merged
    for p in refs:
        mine = {}
        for r in read_tsv(p):
            t, name = r["target_va"], r["ref_name"]
            if t in rows:
                if name != rows[t]["ref_name"]:
                    conflicts.append((t, rows[t], r))
            elif name in named and named[name] != t:
                conflicts.append((t, rows[named[name]], r))  # an earlier reference put this name elsewhere
            else:
                rows[t] = r
                mine.setdefault(name, t)
        for name, t in mine.items():
            named.setdefault(name, t)
    cols = HEADER.rstrip("\n").split("\t")
    with open(out / "functions.tsv", "w", newline="\n") as f:
        f.write(HEADER)
        for t in sorted(rows, key=lambda v: int(v, 16)):
            f.write("\t".join(rows[t][c] for c in cols) + "\n")
    with open(out / "conflicts.tsv", "w", newline="\n") as f:
        f.write("target_va\tkept_build\tkept_name\tkept_method\tother_build\tother_name\tother_method\n")
        for t, a, b in conflicts:
            f.write(f"{t}\t{a['ref_build']}\t{a['ref_name']}\t{a['method']}\t{b['ref_build']}\t{b['ref_name']}\t"
                    f"{b['method']}\n")
    print(f"{tgt_id}: match/functions.tsv merges {', '.join(p.stem for p in refs)}: {len(rows):,} functions, "
          f"{len(conflicts):,} conflicts")


if __name__ == "__main__":
    main()
