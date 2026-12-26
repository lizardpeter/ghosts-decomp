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
