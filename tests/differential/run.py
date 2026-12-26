#!/usr/bin/env python3
"""Run the differential tests and check records/functions.tsv against the results.

    python3 tests/differential/run.py [--build <id>] [--check-records] [-k substring] [--cases test_x]

--cases reads the hand-written cases of one file only and runs just those functions (all files together take gigabytes).

Without --build, tests run against the reference build (MAP + PDB) with build/recon.dll; with --build, against
that build (the Store build) with build/<id>/recon.dll, addresses from tools/symbols.py. A hand-written case
applies to every build that has the function unless it says "build": "<id>".

Every function the reconstruction exports is tested. All applicable declarations in test_*.py must pass
for a symbol. Without a hand-written case, inputs are generated from the original prototype (auto.py).

For each input, the original and the reconstruction are called on identical arguments. Results must
match exactly: return value (floats bit-exact, NaN == NaN), every pointer buffer, and every byte the
call wrote into the original image's globals. Inputs on which the ORIGINAL itself crashes are skipped;
a function with too few usable inputs is reported as untestable, not passed.

Writes build/test-results.tsv. With --check-records, fails if records/ claims `matches` (or better)
for a function without a passing test.
"""
import csv
import importlib
from itertools import islice
import math
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from auto import auto_case  # noqa: E402
import syms  # noqa: E402
from harness import ROOT, Image, Machine, original_exe, reference_build  # noqa: E402

sys.path.insert(0, str(ROOT / "tools"))
import symbols  # noqa: E402

BUILD = sys.argv[sys.argv.index("--build") + 1] if "--build" in sys.argv else reference_build()
OUT = ROOT / "build" if BUILD == reference_build() else ROOT / "build" / BUILD
MATCHED = {"matches", "integrated"}
MIN_USABLE = 20
ENDLESS = 5  # an automatic case is given up once this many inputs ran into the limit and none was usable
csv.field_size_limit(1 << 30)


def same(a, b):
    if isinstance(a, float) and isinstance(b, float):
        if math.isnan(a) and math.isnan(b):
            return True
        return struct.pack("<d", a) == struct.pack("<d", b)
    return a == b


def canonical_code(v, m, recon, recon_to_orig):
    """An address in the reconstruction's code as the original address it stands for: one of its functions ->
    the original function, a hybrid-link thunk (`jmp [rip+0]; .quad target`) -> its target."""
    if not recon.base <= v < recon.base + recon.size:
        return v
    if v in recon_to_orig:
        return recon_to_orig[v]
    if v + 14 > recon.base + recon.size:
        return v  # A literal at the end of the image can be shorter than a thunk.
    code = bytes(m.mu.mem_read(v, 14))
    if code[:6] == b"\xff\x25\x00\x00\x00\x00":
        return struct.unpack("<Q", code[6:14])[0]
    return v


def write_difference(want, got, m, recon, recon_to_orig):
    """Return a differing aligned qword address or None, after normalizing stored pointers."""
    if want == got:
        return None

    def word(writes, start):
        v = struct.unpack("<Q", b"".join(writes[start + i] for i in range(8)))[0]
        code = canonical_code(v, m, recon, recon_to_orig)
        if code == v and any(lo <= v < hi for img in m.images for lo, hi in img.rdata):
            return ("str", m.read_cstr(v))
        return code

    checked = set()
    for address, byte in want.items():
        if got.get(address) == byte:
            continue
        start = address & ~7
        if start in checked:
            continue
        try:
            if word(want, start) != word(got, start):
                return start
        except KeyError:
            return start  # A partial or missing word cannot be a rebased pointer.
        checked.add(start)
    if len(got) > len(want):
        return next(a & ~7 for a in got if a not in want)
    return None


def word_preview(writes, start):
    # An absent qword means there was no net change. Its original bytes are unknown here.
    data = [writes.get(start + i) for i in range(8)]
    return " ".join(b.hex() if b else ".." for b in data) if any(data) else "unchanged"


def preview(value):
    if isinstance(value, (bytes, bytearray)) and len(value) > 32:
        return f"{value[:16]!r}... ({len(value)} bytes)"
    return repr(value)


def byte_difference(a, b):
    i = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
    return f"byte {i}: original={a[i:i+1]!r} recon={b[i:i+1]!r}"


def first_call_difference(want, got):
    for i, (a, b) in enumerate(zip(want, got)):
        if a != b:
            for j, (x, y) in enumerate(zip(a, b)):
                if x != y:
                    if isinstance(x, bytes) and isinstance(y, bytes):
                        return f"call {i} field {j} {byte_difference(x, y)}"
                    break
            return f"call {i}: original {fmt_call(a)} recon {fmt_call(b)}"
    return f"{len(want)} calls in the original, {len(got)} in the reconstruction"


def fmt_call(c):
    return "(" + ", ".join(f"{x:#x}" if isinstance(x, int) and x > 0xFFFF else preview(x) for x in c) + ")"


def mismatch(index, args, want, got, changed):
    details = [f"FAIL inputs[{index}] bufs_equal={want[1] == got[1]} "
               f"globals_equal={changed is None} calls_equal={want[3] == got[3]}",
               f"original={preview(want[0])}", f"recon   ={preview(got[0])}"]
    if isinstance(want[0], bytes) and isinstance(got[0], bytes) and want[0] != got[0]:
        details.append("return " + byte_difference(want[0], got[0]))
    for i, (a, b) in enumerate(zip(want[1], got[1])):
        if a != b:
            details.append(f"buffer {i} {byte_difference(a, b)}")
            break
    if changed is not None:
        details.append(f"global {changed:09X} original={word_preview(want[2], changed)} "
                       f"recon={word_preview(got[2], changed)}")
    if want[3] != got[3]:
        details.append(first_call_difference(want[3], got[3]))
    details.append("args=[" + ", ".join(map(preview, args)) + "]")
    return "\n       ".join(details)


def export_name(symbol):
    # x64: no leading underscore on extern "C" names, so MAP and export names agree
    return symbol


def read_tsv(path):
    with open(path, newline="") as f:
        return list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))


def matched_elsewhere():
    """The symbols that records/ claims for a build other than this one."""
    claimed = {}
    for r in read_tsv(ROOT / "records" / "functions.tsv"):
        if r["build"] != BUILD and r["status"] in MATCHED and not r["src"].startswith("enhanced/"):
            claimed.setdefault(r["build"], set()).add(int(r["va"], 16))
    return {name for build, vas in claimed.items()
            for name, (va, kind) in symbols.table(build).items() if va in vas}


def load_cases(pattern):
    """Keep all declarations. Use normal imports so a wrapper and its base share the same fixtures."""
    groups = {}
    already_loaded = set(sys.modules)
    for test in sorted(Path(__file__).parent.glob(pattern + ".py")):
        module = importlib.import_module(test.stem)
        if Path(module.__file__).resolve() != test.resolve():
            raise ImportError(f"expected {test}, got {module.__file__}")
        selected = False
        for index, case in enumerate(module.CASES):
            if case.get("build", BUILD) == BUILD:
                selected = True
                label = f"{test.stem}.CASES[{index}]"
                groups.setdefault(case["symbol"], []).append((label, case))
        # Most Store fixtures do not apply to the reference build. Do not keep
        # gigabytes of their buffers alive in the import cache for that run.
        if not selected and test.stem not in already_loaded:
            sys.modules.pop(test.stem, None)
    return groups


def input_fakes(case, inp):
    return {**case.get("fakes", {}), **(inp.get("fakes", {}) if isinstance(inp, dict) else {})}


def inherits(base, extended):
    """A wrapper may prepend the base fixtures, moving shared fakes onto each input."""
    if not 0 < len(base["inputs"]) < len(extended["inputs"]):
        return False
    if any(base.get(key) != extended.get(key) for key in ("ret", "instruction_limit")):
        return False
    # Mapping order matters when multiple names resolve to the same address.
    if list(base.get("observe", {}).items()) != list(extended.get("observe", {}).items()):
        return False
    for a, b in zip(base["inputs"], extended["inputs"]):
        # Equal argument values alone do not establish common provenance.
        if a is not b:
            if not isinstance(a, dict) or not isinstance(b, dict):
                return False
            if a["args"] is not b["args"] or a.get("setup") is not b.get("setup"):
                return False
        if list(input_fakes(base, a).items()) != list(input_fakes(extended, b).items()):
            return False
    return True


class Runner:
    """Compare a case using the symbol resolution and machine for one build."""

    def __init__(self, machine, recon, mapsyms):
        self.machine, self.recon, self.mapsyms = machine, recon, mapsyms
        self.recon_to_orig = {va: mapsyms[name] for name, va in recon.exports.items() if name in mapsyms}
        self.skipped_fakes = set()

    def canonical_call(self, call, observe):
        # A typed observation is (callee, *arguments). Only the address and
        # qword arguments can be pointers. Keep raw floating-point bits intact.
        # Fakes also append untyped tuples with callback addresses anywhere.
        spec = observe.get(call[0]) if call and isinstance(call[0], int) else None
        out = list(call)
        for i, value in enumerate(call):
            if spec is not None and 0 < i <= len(spec) and spec[i - 1] != "q":
                continue
            if isinstance(value, int):
                out[i] = canonical_code(value, self.machine, self.recon, self.recon_to_orig)
        return tuple(out)

    def compare_groups(self, sym, groups):
        """Each declaration must pass independently. Count reused comparisons only once."""
        passed = []
        total = reused = 0
        for label, case in groups:
            skip, carried = max(((len(prev["inputs"]), n) for prev, n in passed if inherits(prev, case)),
                                default=(0, 0))
            verdict, used = self.compare(sym, case, "explicit", skip, carried)
            reused += skip
            total += used - carried
            if verdict != "pass":
                if len(groups) > 1:
                    status, _, detail = verdict.partition(" ")
                    verdict = f"{status} {label} {detail}"
                return verdict, total, reused
            passed.append((case, used))
        return "pass", total, reused

    def compare(self, sym, case, how, skip=0, used=0):
        m, recon, mapsyms = self.machine, self.recon, self.mapsyms
        va = mapsyms[sym]
        target = recon.exports.get(export_name(sym))
        if target is None:
            return "missing: no export with the original decorated name", 0
        if not case["inputs"]:
            return "untestable: no inputs", 0
        verdict, endless = "pass", 0
        warned_entry = False
        # an observed function that is also reconstructed is reached at the reconstruction's own copy
        # when the reconstruction calls it: watch both, and report either as the original address
        observe = {}
        for name, spec in case.get("observe", {}).items():
            if name not in mapsyms:
                return f"untestable: no original address for observed function {name}", 0
            if not isinstance(spec, str) or set(spec) - set("biqfds"):
                return f"untestable: invalid observation {spec!r} for {name}", 0
            for address in (mapsyms[name], recon.exports.get(name)):
                if address is not None and observe.setdefault(address, spec) != spec:
                    return f"untestable: conflicting observations at {address:09X}", 0
        limit = case.get("instruction_limit", 2_000_000)
        # Unicorn takes a size_t. Zero (including a wrapped value) disables the limit.
        if not isinstance(limit, int) or not 0 < limit < 1 << (8 * struct.calcsize("P")):
            return f"untestable: invalid instruction_limit {limit!r}", 0
        for index, inp in enumerate(islice(case["inputs"], skip, None), start=skip):
            args, setup = (inp["args"], inp.get("setup")) if isinstance(inp, dict) else (inp, None)
            # a faked function that is also reconstructed is reached at the reconstruction's own copy when the
            # reconstruction calls it: fake both
            wanted = input_fakes(case, inp)
            # a case shared between builds may fake a function this build doesn't have as its own (the PS4
            # server inlines some loaders the Store build calls): its original never calls it, so there is
            # nothing to fake; the reconstruction's own copy, if it has one, runs for real
            for s in sorted(s for s in wanted if s not in mapsyms and s not in self.skipped_fakes):
                self.skipped_fakes.add(s)
                print(f"note: {BUILD} has no {s}; its fake is not used")
            fakes = {}
            for name, fn in wanted.items():
                if name not in mapsyms:
                    continue
                original, copy = mapsyms[name], recon.exports.get(name)
                # Shared fixtures can include the entry itself, even under a folded alias.
                # Replacing it would compare the fake to itself and hide a broken export.
                if original == va or copy == target:
                    if not warned_entry:
                        print(f"note: ignoring entry-point fake {name} while testing {sym}")
                        warned_entry = True
                    continue
                fakes[original] = fn
                if copy is not None:
                    fakes[copy] = fn
            want = m.call(va, args, case["ret"], setup, fakes, observe, limit)
            if isinstance(want[0], str) and want[0].startswith("fault"):
                endless += "instruction limit" in want[0]
                if how == "auto" and not used and endless == ENDLESS:
                    break  # it waits for something no generated input brings: each more costs millions of steps
                continue  # the original itself crashes on this input: not a usable case
            got = m.call(target, args, case["ret"], setup, fakes, observe, limit)
            got = (*got[:3], [self.canonical_call(c, observe) for c in got[3]])
            used += 1
            # recon globals live at the original's addresses (hybrid link), so writes compare 1:1
            changed = write_difference(want[2], got[2], m, recon, self.recon_to_orig)
            if not (same(want[0], got[0]) and want[1] == got[1] and changed is None and want[3] == got[3]):
                verdict = mismatch(index, args, want, got, changed)
                break
        if verdict == "pass" and used < min(MIN_USABLE, len(case["inputs"])):
            verdict = (f"untestable: original runs into the instruction limit on {ENDLESS} inputs, none usable"
                       if endless == ENDLESS and not used and how == "auto" else
                       f"untestable: original faults on {len(case['inputs']) - used}/{len(case['inputs'])} inputs")
        return verdict, used


def main():
    only = sys.argv[sys.argv.index("-k") + 1] if "-k" in sys.argv else None
    cases = sys.argv[sys.argv.index("--cases") + 1] if "--cases" in sys.argv else "test_*"
    mapsyms = {name: va for name, (va, kind) in symbols.table(BUILD).items()}
    linked = read_tsv(OUT / "recon.symbols.tsv")
    exported = [r["symbol"] for r in linked]
    # the build's own resolution of each export (it can name functions only a foreign reference identifies)
    mapsyms.update({r["symbol"]: int(r["va"], 16) for r in linked if r.get("va")})
    recon = Image(OUT / "recon.dll")
    m = Machine(Image(original_exe(BUILD)), recon)

    syms.BUILD = BUILD  # test setups look up this build's globals
    runner = Runner(m, recon, mapsyms)

    explicit = load_cases(cases)

    results, failed = [], 0
    for sym in sorted(exported, key=lambda s: mapsyms.get(s, 0)):
        if only and only not in sym or cases != "test_*" and sym not in explicit:
            continue
        va = mapsyms[sym]
        if sym in explicit:
            groups = explicit[sym]
            verdict, used, reused = runner.compare_groups(sym, groups)
            how = "explicit"
            if len(groups) > 1:
                how += f", {len(groups)} declarations, {reused} inherited inputs reused"
        else:
            case, note = auto_case(sym, va)
            how = "auto"
            if case is None:
                results.append([BUILD, f"{va:09X}", sym, 0, f"untestable: {note}"])
                failed += 1
                print(f"UNTESTABLE {va:09X} {sym}: {note}")
                continue
            verdict, used = runner.compare(sym, case, how)
        failed += verdict != "pass"
        results.append([BUILD, f"{va:09X}", sym, used, verdict])
        tag = "ok  " if verdict == "pass" else ("UNTESTABLE" if verdict.startswith("untestable") else "FAIL")
        print(f"{tag} {va:09X} {sym}  ({used} cases, {how})" + ("" if verdict == "pass" else f"\n     {verdict[:600]}"))

    out = OUT / "test-results.tsv"
    out.write_text("build\tva\tsymbol\tcases\tresult\n" +
                   "".join("\t".join(str(x).replace("\n", " ") for x in r) + "\n" for r in results))
    known = unsupported_claims = 0
    if "--check-records" in sys.argv:
        passed = {(r[0], r[1]) for r in results if r[4] == "pass"}
        records = {(r["build"], r["va"]): r for r in read_tsv(ROOT / "records" / "functions.tsv")
                   if r["build"] == BUILD and not r["src"].startswith("enhanced/")}  # tests/enhanced checks those
        for key, r in records.items():
            if r["status"] in MATCHED and key not in passed:
                print(f"FAIL records claim {r['status']} for {key[0]}:{key[1]} without a passing test")
                unsupported_claims += 1
        # A failure is expected, not fatal, only for a function records/ deliberately keeps below
        # `matches` with a note saying why (e.g. it stores its own code addresses in a global).
        for r in results:
            rec = records.get((r[0], r[1]))
            if r[4] != "pass" and rec and rec["status"] not in MATCHED and rec["note"]:
                print(f"known  {r[1]} {r[2]}: records keep it at {rec['status']}: {rec['note']}")
                failed -= 1
                known += 1
    unclaimed = 0
    if BUILD != reference_build():
        # A build without a MAP exports every function it has a name for, claimed or not. Only functions that
        # records/ claims for this build must pass; for the rest a failure is information (the function may
        # differ in this build, or need inputs and identifications nobody has written yet).
        claimed = {r["va"] for r in read_tsv(ROOT / "records" / "functions.tsv") if r["build"] == BUILD and not r["src"].startswith("enhanced/")}
        for r in results:
            if r[4] != "pass" and r[1] not in claimed:
                unclaimed += 1
        failed -= unclaimed
    elsewhere = 0
    if "--check-records" in sys.argv and BUILD == reference_build():
        # src/ follows the Store build, so a function may be reconstructed from and claimed for that one only: its own run
        # checks it there, and this build says nothing about it.
        mine = {r["va"] for r in read_tsv(ROOT / "records" / "functions.tsv") if r["build"] == BUILD}
        others = matched_elsewhere()
        for r in results:
            if r[4] != "pass" and r[1] not in mine and r[2] in others:
                elsewhere += 1
        failed -= elsewhere
    passed_count = sum(r[4] == "pass" for r in results)
    print(f"{passed_count}/{len(results)} passed" +
          (f", {unsupported_claims} record(s) without passing tests" if unsupported_claims else "") +
          (f", {known} known failure(s)" if known else "") +
          (f", {unclaimed} failing but not claimed for {BUILD}" if unclaimed else "") +
          (f", {elsewhere} claimed for and tested against another build only" if elsewhere else ""))
    if not results:
        print(f"FAIL no exports selected for {BUILD} (--cases {cases!r}, -k {only!r})")
        sys.exit(1)
    sys.exit(1 if failed or unsupported_claims else 0)


if __name__ == "__main__":
    main()
