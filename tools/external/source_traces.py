#!/usr/bin/env python3
"""Relate the Store listings' trace messages and protocol literals to the vendored client libraries.

Read only the checked-in Ghidra listings and string tables. The two Store builds
are searched independently. A reference in a caller can be an inlined function,
so this does not turn arbitrary occurrences of names into symbol definitions.
"""
import csv
import re
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BUILDS = ("iw6mp64_MSStore_ship", "iw6sp64_MSStore_ship")
HEADER = re.compile(r"^; ([0-9A-F]{9})  ")
INSTRUCTION = re.compile(r"^  ([0-9A-F]{9})  ((?:[0-9A-F]{2}){1,15}) +\S")
GPRS = ("RAX", "RCX", "RDX", "RBX", "RSP", "RBP", "RSI", "RDI", *(f"R{i}" for i in range(8, 16)))
LEA = re.compile(r"^  ([0-9A-F]{9})  ([0-9A-F]{14}) +LEA (\w+),\[0x([a-fA-F0-9]+)\]$")
TOKEN = re.compile(r'''//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|\b__FUNCTION__\b|[{};]''', re.S)


def read_rows(path):
    with path.open(newline="", encoding="utf-8") as stream:
        yield from csv.DictReader(stream, delimiter="\t", quoting=csv.QUOTE_NONE)


@dataclass(frozen=True)
class Reference:
    function: str
    site: str
    string: str
    register: str


def references(folder):
    """Index direct, byte-checked x64 RIP-relative string loads by literal text.

    Ghidra may list a string at multiple addresses. Keep all uses including
    repeated loads by one function, so uniqueness can be checked across the build.
    """
    strings = {r["va"]: r["value"] for r in read_rows(folder / "ghidra/strings.tsv")}
    expected = {r["va"]: int(r["instructions"]) for r in read_rows(folder / "functions.tsv")}
    seen = {}
    refs = defaultdict(list)
    for path in sorted((folder / "disasm").rglob("*.asm")):
        function = None
        with path.open(encoding="utf-8") as stream:
            for line in stream:
                if line.startswith("; "):
                    m = HEADER.match(line)
                    if not m or m[1] in seen:
                        raise ValueError(f"{path}: invalid or duplicate function header {line.strip()}")
                    function = m[1]
                    seen[function] = 0
                    continue
                if not line.startswith("  "):
                    continue
                if function is None or not INSTRUCTION.match(line):
                    raise ValueError(f"{path}: malformed instruction at {line[2:11]}")
                seen[function] += 1
                if "LEA " not in line or not (m := LEA.match(line)):
                    continue
                site, raw, register, address = m.groups()
                target = address.upper()
                if target not in strings:
                    continue
                code = bytes.fromhex(raw)
                if code[0] not in (0x48, 0x4c) or code[1] != 0x8d or code[2] & 0xc7 != 5:
                    continue
                displacement = int.from_bytes(code[3:], "little", signed=True)
                reg = ((code[2] >> 3) & 7) + (8 if code[0] == 0x4c else 0)
                if not function or register != GPRS[reg] or int(site, 16) + len(code) + displacement != int(target, 16):
                    raise ValueError(f"{path}: inconsistent string reference at {site}")
                refs[strings[target]].append(Reference(function, site, target, register))
    if not expected or seen.keys() != expected.keys():
        raise ValueError(f"{folder}: incomplete disassembly ({len(expected.keys() - seen.keys())} missing, "
                         f"{len(seen.keys() - expected.keys())} unexpected functions)")
    for va, count in expected.items():
        if seen[va] != count:
            raise ValueError(f"{folder}: {va} has {seen[va]} instructions, expected {count}")
    return refs


def unique_owner(refs, literals):
    """All clues must occur together in just one function. Never break ties by address."""
    owners = None
    for literal in literals:
        users = {ref.function for ref in refs.get(literal, ())}
        owners = users if owners is None else owners & users
        if not owners:
            return None
    return next(iter(owners)) if owners and len(owners) == 1 else None


@dataclass(frozen=True)
class Anchor:
    source: str
    definition: int
    name: str
    lines: tuple[int, ...]
    literals: tuple[str, ...]
    method: str

    @property
    def library(self):
        return self.source.split("/")[0]


def body_clues(lines, definition, locations):
    """Collect literal tokens inside this definition, stopping at its closing brace."""
    text = "\n".join(lines[definition - 1:max(locations)])
    clues = defaultdict(list)
    depth = 0
    initializer = False
    for match in TOKEN.finditer(text):
        token = match[0]
        if token == "{":
            if depth == 0:
                # Connection's constructor has one braced member initializer per
                # line before the body, e.g. ': m_user{ std::move(user) },'.
                prefix = text[text.rfind("\n", 0, match.start()) + 1:match.start()]
                initializer = bool(re.fullmatch(r"\s*:\s*\w+\s*", prefix) or
                                   (initializer and re.fullmatch(r"\s*\w+\s*", prefix)))
            depth += 1
        elif token == "}":
            depth -= 1
            if depth < 0 or (depth == 0 and not initializer):
                break
        elif token == ";" and depth == 0:
            break  # declaration, not a definition
        elif depth and not initializer and (token.startswith('"') or token == "__FUNCTION__"):
            line = definition + text.count("\n", 0, match.start())
            if line in locations:
                clues[line].append(token)
    return clues


def anchor(row, external):
    """Resolve reviewed source coordinates against the exact upstream copy.

    MSVC's __FUNCTION__ expands to a qualified name. Some hand-written
    messages use a different name, so the definition determines the identity.
    A trace position of LINE:N selects the Nth quoted literal on that line
    (1-based), e.g. the suffix after a common request path prefix.
    """
    source, name = row["source"], row["name"]
    definition = int(row["definition"])
    positions = []
    for position in row["trace"].split(","):
        match = re.fullmatch(r"([1-9][0-9]*)(?::([1-9][0-9]*))?", position)
        if not match:
            raise ValueError(f"{source}: invalid trace position {position!r} for {name}")
        positions.append((int(match[1]), int(match[2]) if match[2] else None))
    locations = tuple(line for line, _ in positions)
    path = external / source
    # A few vendored comments are in Windows-1252. The anchors are ASCII.
    lines = path.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    if not 0 < definition <= min(locations) <= max(locations) <= len(lines):
        raise ValueError(f"{source}: invalid locations for {name}")
    short = name.removeprefix("xbox::httpclient::detail::").removeprefix("xbox::httpclient::")
    short = "::".join(short.split("::")[-2:])
    signature = lines[definition - 1]
    if not re.search(r"(?<!\w)" + re.escape(short) + r"\s*\(", signature.split("//", 1)[0]):
        raise ValueError(f"{source}:{definition}: missing definition of {name}")
    clues = body_clues(lines, definition, locations)
    literals = []
    # Distinguish protocol strings such as request paths and JSON keys from
    # diagnostics in the evidence report. Some trace macros span two lines.
    method = "literal"
    for line, ordinal in positions:
        if ordinal is None and "__FUNCTION__" in clues[line]:
            method = "function"
            literals.append(name)
        else:
            if method == "literal" and re.search(
                    r"\b(?:HC_TRACE|LOGS?)_\w+\b", "\n".join(lines[max(0, line - 2):line])):
                method = "message"
            # ExportAll replaces control whitespace with spaces and doubles backslashes.
            quoted = [token[1:-1] for token in clues[line] if token.startswith('"')]
            index = (ordinal or 1) - 1
            literal = quoted[index] if index < len(quoted) else ""
            if not literal or re.search(r"\\[^nrt]", literal):
                raise ValueError(f"{source}:{line}: expected a simple trace literal inside {name}")
            literals.append(re.sub(r"\\[nrt]", " ", literal))
    return Anchor(source, definition, name, locations, tuple(literals), method)


def anchors(root=ROOT):
    return [anchor(r, root / "external") for r in read_rows(root / "records/library_traces.tsv")]


def identify(refs, specs):
    """Require independent, unambiguous evidence for every reviewed definition."""
    found = {}
    for spec in specs:
        va = unique_owner(refs, spec.literals)
        if not va:
            raise ValueError(f"{spec.source}:{spec.definition}: missing or ambiguous trace for {spec.name}")
        if va in found:
            raise ValueError(f"{va}: competing traces for {found[va].name} and {spec.name}")
        found[va] = spec
    return found


def scan(root=ROOT, report=None):
    """Resolve both builds, then independently compare function lengths and internal call edges."""
    specs = anchors(root)
    found = {}
    baseline = None
    if report:
        print("build\tva\tname\tmethod\tsource\tdefinition\ttrace\tload\tstring", file=report)
    for build in BUILDS:
        folder = root / "analysis" / build
        refs = references(folder)
        fns = identify(refs, specs)
        counts = {fns[r["va"]].name: (int(r["size"]), int(r["instructions"]))
                  for r in read_rows(folder / "functions.tsv") if r["va"] in fns}
        edges = Counter((fns[r["caller"]].name, fns[r["callee"]].name, r["kind"])
                        for r in read_rows(folder / "ghidra/callgraph.tsv")
                        if r["caller"] in fns and r["callee"] in fns)
        arguments = Counter((spec.name, i, ref.register) for va, spec in fns.items()
                            for i, lit in enumerate(spec.literals) for ref in refs[lit] if ref.function == va)
        if any(reg not in {"RCX", "RDX", "R8", "R9"} for _, _, reg in arguments):
            raise ValueError(f"{build}: trace outside Win64 argument registers")
        if len(counts) != len(specs) or not edges:
            raise ValueError(f"{build}: duplicate trace names or missing call graph evidence")
        if baseline is not None and (counts, edges, arguments) != baseline:
            different = sorted(n for n, count in counts.items() if baseline[0].get(n) != count)
            raise ValueError(f"{build}: review changed sizes or instruction counts {different} "
                             f"edges {sorted(edges.items() ^ baseline[1].items())} or arguments {sorted(arguments.items() ^ baseline[2].items())}")
        baseline = counts, edges, arguments
        for va, spec in sorted(fns.items()):
            found[build, va] = spec
            if report:
                for line, literal in zip(spec.lines, spec.literals, strict=True):
                    for ref in refs[literal]:
                        if ref.function == va:
                            print(build, va, spec.name, spec.method, spec.source, spec.definition,
                                  line, ref.site, ref.string, sep="\t", file=report)
    return found


def overlay(lines, found):
    """Add named trace rows to the extent result without changing other libraries."""
    rows = {}
    for line in lines[1:]:
        build, va, lib, how, name, *_ = line.split("\t")
        key = build, va
        if key in rows:
            raise ValueError(f"{key}: duplicate library row")
        spec = found.get(key)
        if how == "trace" and not spec:
            raise ValueError(f"{key}: stale trace identification {name}")
        if spec and (lib != spec.library or (name and name != spec.name)):
            raise ValueError(f"{key}: {lib} {name} conflicts with {spec.library} {spec.name}")
        rows[key] = line
    for (build, va), spec in found.items():
        rows[build, va] = f"{build}\t{va}\t{spec.library}\ttrace\t{spec.name}\t{spec.source}\t\tyes"
    return [lines[0], *[rows[key] for key in sorted(rows)]]


def main():
    import argparse
    import sys

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence", action="store_true", help="write evidence TSV to stdout")
    parser.add_argument("--write", action="store_true", help="merge trace rows into records/library.tsv")
    args = parser.parse_args()
    path = ROOT / "records/library.tsv"
    lines = path.read_text().splitlines()
    found = scan(report=sys.stdout if args.evidence else None)
    merged = overlay(lines, found)
    if args.write:
        path.write_text("\n".join(merged) + "\n")
    elif lines != merged:
        sys.exit("library.tsv is missing trace identifications. Run tools/external/source_traces.py --write")
    print(f"Verified {len(found)} library functions across {len(BUILDS)} builds.", file=sys.stderr)


if __name__ == "__main__":
    main()
