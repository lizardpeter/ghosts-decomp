#!/usr/bin/env python3
"""Relate the Store builds' trace messages to the vendored client libraries.

Read only the checked-in Ghidra listings and string tables. The two Store builds
are searched independently. A reference in a caller can be an inlined function,
so this does not turn arbitrary occurrences of names into symbol definitions.
"""
import csv
import re
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BUILDS = ("iw6mp64_MSStore_ship", "iw6sp64_MSStore_ship")
HEADER = re.compile(r"^; ([0-9A-F]{9})  ")
LEA = re.compile(r"^  ([0-9A-F]{9})  ([0-9A-F]{14}) +LEA (\w+),\[0x([a-fA-F0-9]+)\]$")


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
    expected = {r["va"] for r in read_rows(folder / "functions.tsv")}
    seen = set()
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
                    seen.add(function)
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
                if not function or int(site, 16) + len(code) + displacement != int(target, 16):
                    raise ValueError(f"{path}: inconsistent string reference at {site}")
                refs[strings[target]].append(Reference(function, site, target, register))
    if not expected or seen != expected:
        raise ValueError(f"{folder}: incomplete disassembly ({len(expected - seen)} missing, "
                         f"{len(seen - expected)} unexpected functions)")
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


def anchor(row, external):
    """Resolve reviewed source coordinates against the exact upstream copy.

    MSVC's __FUNCTION__ expands to a qualified name. Some hand-written
    messages use a different name, so the definition determines the identity.
    """
    source, name = row["source"], row["name"]
    definition = int(row["definition"])
    locations = tuple(map(int, row["trace"].split(",")))
    path = external / source
    # A few vendored comments are in Windows-1252. The anchors are ASCII.
    lines = path.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    if not 0 < definition <= min(locations) <= max(locations) <= len(lines):
        raise ValueError(f"{source}: invalid locations for {name}")
    short = name.removeprefix("xbox::httpclient::detail::")
    short = "::".join(short.split("::")[-2:])
    signature = lines[definition - 1]
    if not re.search(r"(?<!\w)" + re.escape(short) + r"\s*\(", signature):
        raise ValueError(f"{source}:{definition}: missing definition of {name}")
    literals = []
    method = "message"
    for line in locations:
        text = lines[line - 1]
        if "__FUNCTION__" in text:
            method = "function"
            literals.append(name)
        else:
            # ExportAll replaces control whitespace with spaces and doubles backslashes.
            match = re.search(r'"((?:[^"\\]|\\.)+)"', text)
            if not match or re.search(r"\\[^nrt]", match[1]):
                raise ValueError(f"{source}:{line}: expected a simple trace literal")
            literals.append(re.sub(r"\\[nrt]", " ", match[1]))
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
