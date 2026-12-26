#!/usr/bin/env python3
"""Locate libHttpClient exception handlers in the Store Ghidra exports.

    python3 tools/external/catch_sites.py [--write]

A CATCH_RETURN expansion emits three separate funclets. Each loads __FILE__
and __LINE__ as arguments to one of three named exception converters. The
handler addresses belong to those funclets, never to the enclosing API.
"""
import argparse
import re
from collections import defaultdict

if __package__:
    from . import source_traces as traces
else:
    import source_traces as traces

ROOT = traces.ROOT
CONVERTERS = {
    "StdBadAllocToResult": ("std::bad_alloc", "RDX", "R8D"),
    "StdExceptionToResult": ("std::exception", "RDX", "R8D"),
    "UnknownExceptionToResult": ("...", "RCX", "EDX"),
}
DECL = re.compile(r"^STDAPI(?:_\([^)]*\))?\s+(\w+)\s*\(", re.M)
CATCH = re.compile(r"^CATCH_RETURN(?:_WITH)?\(")
REQUESTS = "libHttpClient/Source/HTTP/httpcall_request.cpp"
IMMEDIATE = re.compile(r"  ([0-9A-F]{9})  ((?:41B8|BA)[0-9A-F]{8}) +MOV (R8D|EDX),0x([0-9a-f]+)")
EXCEPTION_OBJECT = re.compile(
    r"  [0-9A-F]{9}  488B4D([0-9A-F]{2}) +MOV RCX,qword ptr \[RBP ([+-]) 0x([0-9a-f]+)\]")
COLUMNS = "va\tsource\tline\tcompiled_line\tapi\tcatch\tconverter\tcall_site\tfile_load\tline_load"


def source_site(text, source, compiled_line):
    """Return (vendored macro line, public API). One source file differs by 1–2 lines."""
    lines = text.splitlines()
    deltas = (0, 1, 2) if source == REQUESTS else (0,)
    sites = [compiled_line + d for d in deltas
             if 0 < compiled_line + d <= len(lines) and CATCH.match(lines[compiled_line + d - 1])]
    if len(sites) != 1:
        raise ValueError(f"{source}:{compiled_line}: no unique CATCH_RETURN")
    line = sites[0]
    # Match a declaration after the previous catch, including split STDAPI signatures.
    start = max((i for i, s in enumerate(lines[:line-1], 1) if CATCH.match(s)), default=0)
    names = DECL.findall("\n".join(lines[start:line-1]))
    if not names:
        raise ValueError(f"{source}:{line}: no preceding public function")
    return line, names[-1]


def instructions(folder, wanted):
    for path in sorted((folder / "disasm").rglob("*.asm")):
        current = None
        with path.open(encoding="utf-8") as stream:
            for line in stream:
                if line.startswith("; "):
                    current = line[2:11]
                elif current in wanted and line.startswith("  "):
                    wanted[current].append(line.rstrip())


def line_argument(body, file_site, call_site, converter, register):
    """Check the direct call and argument loads, rejecting clobbers between them."""
    sites = [row[2:11] for row in body]
    i, j = sites.index(file_site), sites.index(call_site)
    # Two layouts in these builds. A typed catch loads its exception object
    # into RCX after the file pointer. A catch-all passes only file and line.
    if i < 1 or j != i + (2 if register == "R8D" else 1):
        raise ValueError(f"{file_site}: unexpected argument sequence")
    if register == "R8D":
        obj = EXCEPTION_OBJECT.fullmatch(body[i+1])
        if not obj or int.from_bytes(bytes.fromhex(obj[1]), "little", signed=True) != int(obj[2] + obj[3], 16):
            raise ValueError(f"{file_site}: unexpected exception object load")
    # Adjacent rows in a Ghidra listing need not be adjacent in memory.
    for pos in range(i-1, j):
        insn = traces.INSTRUCTION.match(body[pos])
        if not insn or int(insn[1], 16) + len(insn[2]) // 2 != int(sites[pos+1], 16):
            raise ValueError(f"{file_site}: noncontiguous argument sequence")
    call = re.fullmatch(r"  [0-9A-F]{9}  E8([0-9A-F]{8}) +CALL 0x([0-9a-f]+)", body[j])
    if not call or call[2].upper() != converter or int(call_site, 16) + 5 + int.from_bytes(
            bytes.fromhex(call[1]), "little", signed=True) != int(converter, 16):
        raise ValueError(f"{call_site}: call does not reach {converter}")
    imm = IMMEDIATE.fullmatch(body[i-1])
    if not imm or imm[3] != register or imm[2].startswith("41B8") != (register == "R8D"):
        raise ValueError(f"{file_site}: missing line number in {register}")
    line = int(imm[4], 16)
    if line != int.from_bytes(bytes.fromhex(imm[2][-8:]), "little"):
        raise ValueError(f"{file_site}: inconsistent line number")
    return line, imm[1]


def handlers(folder, external):
    refs = traces.references(folder)
    specs = [s for s in traces.anchors() if s.name.rsplit("::", 1)[-1] in CONVERTERS]
    converters = {va: CONVERTERS[s.name.rsplit("::", 1)[-1]]
                  for va, s in traces.identify(refs, specs).items()}
    files = {}
    for literal, uses in refs.items():
        path = literal.replace("\\\\", "/")
        if "/libHttpClient/Source/" not in path:
            continue
        source = "libHttpClient/Source/" + path.rsplit("/libHttpClient/Source/", 1)[1]
        for ref in uses:
            files.setdefault(ref.function, []).append((source, ref))
    calls = [r for r in traces.read_rows(folder / "ghidra/callgraph.tsv") if r["callee"] in converters]
    bodies = {r["caller"]: [] for r in calls}
    instructions(folder, bodies)
    groups = defaultdict(set)
    rows = {}
    for r in calls:
        va, target, site = r["caller"], r["callee"], r["site"]
        kind, file_reg, line_reg = converters[target]
        if va in rows or len(files.get(va, [])) != 1:
            raise ValueError(f"{va}: expected one converter call and one source file")
        source, ref = files[va][0]
        if ref.register != file_reg or not re.fullmatch(r"libHttpClient/Source/(?:\w+/)+\w+\.cpp", source):
            raise ValueError(f"{va}: unexpected __FILE__ argument")
        number, load = line_argument(bodies[va], ref.site, site, target, line_reg)
        text = (external / source).read_text(encoding="utf-8-sig", errors="replace")
        line, api = source_site(text, source, number)
        key = source, line, number, api
        if kind in groups[key]:
            raise ValueError(f"{key}: repeated catch for {kind}")
        groups[key].add(kind)
        rows[va] = (*key, kind, target, site, ref.site, load)
    if not rows or any(len(group) != 3 for group in groups.values()):
        raise ValueError(f"{folder}: incomplete catch groups")
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    outputs = {}
    previous = None
    for build in traces.BUILDS:
        folder = ROOT / "analysis" / build
        rows = handlers(folder, ROOT / "external")
        keys = {row[:5] for row in rows.values()}
        if previous is not None and previous != keys:
            raise ValueError("different source sites across Store builds")
        previous = keys
        lines = [COLUMNS] + ["\t".join(map(str, (va, *rows[va]))) for va in sorted(rows)]
        outputs[folder / "library/catches.tsv"] = "\n".join(lines) + "\n"
        exact = sum(line == number for _, line, number, *_ in rows.values())
        print(f"{build}: {len(rows)} handlers, {exact} exact source lines, {len(rows)-exact} shifted")
    for path, content in outputs.items():
        if args.write:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        elif not path.exists() or path.read_text() != content:
            raise SystemExit(f"{path}: regenerate with --write")


if __name__ == "__main__":
    main()
