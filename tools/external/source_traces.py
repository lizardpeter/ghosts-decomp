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
CALL = re.compile(r"^  ([0-9A-F]{9})  E8([0-9A-F]{8}) +CALL 0x([a-fA-F0-9]+)$")
QUOTES = ('"', 'L"')
TOKEN = re.compile(r'''//[^\n]*|/\*.*?\*/|L?"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|\b__FUNCTION__\b|[{};]'''
                   r'''|(?P<call>\b\w+)(?=\s*\()''', re.S)


def read_rows(path):
    with path.open(newline="", encoding="utf-8") as stream:
        yield from csv.DictReader(stream, delimiter="\t", quoting=csv.QUOTE_NONE)


@dataclass(frozen=True)
class Reference:
    function: str
    site: str
    string: str
    register: str
    string_type: str = "string"


def references(folder, direct=None, pointers=None):
    """Index direct, byte-checked x64 RIP-relative string loads by literal text.

    Ghidra may list a string at multiple addresses. Keep all uses including
    repeated loads by one function, so uniqueness can be checked across the build.
    Optionally index direct calls and function addresses whose rel32 bytes
    agree with the printed target.
    """
    strings = {r["va"]: (r["value"], r.get("type", "string")) for r in read_rows(folder / "ghidra/strings.tsv")}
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
                if direct is not None and "CALL " in line and (m := CALL.match(line)):
                    site, raw, address = m.groups()
                    delta = int.from_bytes(bytes.fromhex(raw), "little", signed=True)
                    if int(site, 16) + 5 + delta == int(address, 16):
                        direct[function, site] = address.upper()
                    continue
                if "LEA " not in line or not (m := LEA.match(line)):
                    continue
                site, raw, register, address = m.groups()
                target = address.upper()
                if target not in strings and (pointers is None or target not in expected):
                    continue
                code = bytes.fromhex(raw)
                if code[0] not in (0x48, 0x4c) or code[1] != 0x8d or code[2] & 0xc7 != 5:
                    continue
                displacement = int.from_bytes(code[3:], "little", signed=True)
                reg = ((code[2] >> 3) & 7) + (8 if code[0] == 0x4c else 0)
                if not function or register != GPRS[reg] or int(site, 16) + len(code) + displacement != int(target, 16):
                    raise ValueError(f"{path}: inconsistent string reference at {site}")
                if pointers is not None and target in expected:
                    pointers[function, site] = target
                if target in strings:
                    text, string_type = strings[target]
                    refs[text].append(Reference(function, site, target, register, string_type))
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
    calls: tuple[tuple[int, tuple[str, ...]], ...] = ()
    string_types: tuple[str, ...] = ()
    json_keys: tuple[int, ...] = ()
    forward: tuple[str, str] | None = None

    @property
    def library(self):
        return self.source.split("/")[0]


def body_clues(lines, definition, locations, fields=None):
    """Collect literals and call names inside this definition, stopping at its closing brace."""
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
                initializer = bool(re.search(r"\)\s*(?:noexcept\s*)?:\s*\w+\s*$", text[:match.start()]) or
                                   (initializer and re.fullmatch(r"\s*\w+\s*", prefix)))
            depth += 1
        elif token == "}":
            depth -= 1
            if depth < 0 or (depth == 0 and not initializer):
                break
        elif token == ";" and depth == 0:
            break  # declaration, not a definition
        elif depth and not initializer and (token.startswith(QUOTES) or token == "__FUNCTION__" or match["call"]):
            line = definition + text.count("\n", 0, match.start())
            if line in locations:
                clues[line].append(token)
                if fields is not None and token.startswith('"') and re.search(
                        r"\.(?:Add|Has)Member\(\s*$", text[:match.start()]):
                    fields.add((line, token))
    return clues


def anchor(row, external):
    """Resolve reviewed source coordinates against the exact upstream copy.

    MSVC's __FUNCTION__ expands to a qualified name. Some hand-written
    messages use a different name, so the definition determines the identity.
    A trace position of LINE:N selects the Nth quoted literal on that line
    (1-based), e.g. the suffix after a common request path prefix.
    identity:LINE and provider:LINE refer to a reviewed XAsyncBegin caller.
    callee:LINE requires a reviewed caller in addition to the literal load.
    forward:LINE passes a known API pointer but no name to XAsyncBegin.
    """
    source, name = row["source"], row["name"]
    definition = int(row["definition"])
    pointer = re.fullmatch(r"(identity|provider|forward):([1-9][0-9]*)", row["trace"])
    callee = row["trace"].startswith("callee:")
    trace = row["trace"].removeprefix("callee:")
    positions = []
    for position in (() if pointer else trace.split(",")):
        match = re.fullmatch(r"([1-9][0-9]*)(?::([1-9][0-9]*))?", position)
        if not match:
            raise ValueError(f"{source}: invalid trace position {position!r} for {name}")
        positions.append((int(match[1]), int(match[2]) if match[2] else None))
    locations = tuple(line for line, _ in positions)
    selected = row.get("calls", "-")
    if not selected or not re.fullmatch(r"-|[1-9][0-9]*(?:,[1-9][0-9]*)*", selected):
        raise ValueError(f"{source}: invalid call lines for {name}")
    call_lines = () if selected == "-" else tuple(map(int, selected.split(",")))
    if len(set(call_lines)) != len(call_lines):
        raise ValueError(f"{source}: duplicate call line for {name}")
    path = external / source
    # A few vendored comments are in Windows-1252. The anchors are ASCII.
    lines = path.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    local = (definition,) + locations + call_lines
    if pointer and pointer[1] == "forward":
        local += (int(pointer[2]),)
    if not 0 < definition <= min(local) <= max(local) <= len(lines):
        raise ValueError(f"{source}: invalid locations for {name}")
    short = name.removeprefix("xbox::httpclient::detail::").removeprefix("xbox::httpclient::")
    short = "::".join(short.split("::")[-2:])
    signature = lines[definition - 1]
    if not re.search(r"(?<!\w)" + re.escape(short) + r"\s*\(", signature.split("//", 1)[0]):
        raise ValueError(f"{source}:{definition}: missing definition of {name}")
    fields = set()
    clues = body_clues(lines, definition, local, fields)
    literals, string_types, json_keys = [], [], []
    # Distinguish protocol strings such as request paths and JSON keys from
    # diagnostics in the evidence report. Some trace macros span two lines.
    method = "literal"
    for line, ordinal in positions:
        if ordinal is None and "__FUNCTION__" in clues[line]:
            method = "function"
            literals.append(name)
            string_types.append("string")
        else:
            if method == "literal" and re.search(
                    r"\b(?:HC_TRACE|LOGS?)_\w+\b", "\n".join(lines[max(0, line - 2):line])):
                method = "message"
            # ExportAll replaces control whitespace with spaces and doubles backslashes.
            quoted = [token for token in clues[line] if token.startswith(QUOTES)]
            index = (ordinal or 1) - 1
            token = quoted[index] if index < len(quoted) else ""
            literal = token.removeprefix("L")[1:-1]
            if not literal or re.search(r"\\[^nrt]", literal):
                raise ValueError(f"{source}:{line}: expected a simple trace literal inside {name}")
            if re.fullmatch(r"\w+", literal, re.ASCII) and (line, token) in fields:
                json_keys.append(len(literals))
            literals.append(re.sub(r"\\[nrt]", " ", literal))
            string_types.append("unicode" if token.startswith('L"') else "string")
    calls = tuple((line, tuple(t for t in clues[line] if t != "__FUNCTION__" and not t.startswith(QUOTES)))
                  for line in call_lines)
    if pointer and pointer[1] == "forward":
        line = int(pointer[2])
        begin = re.fullmatch(r"\s*RETURN_IF_FAILED\(XAsyncBegin\(\w+, \w+\.get\(\), \(void\*\)(\w+), "
                             r"nullptr, (\w+)\)\);", lines[line-1])
        if not begin or "XAsyncBegin" not in clues[line]:
            raise ValueError(f"{source}:{line}: expected unnamed XAsyncBegin in {name}")
        return Anchor(source, definition, name, (line,), (), "forward", calls,
                      forward=(begin[1], name.rsplit("::", 1)[0] + "::" + begin[2]))
    if pointer:
        prefix = "STDAPI " if pointer[1] == "identity" else "HRESULT CALLBACK "
        if not signature.startswith(prefix + short + "(") or not re.match(
                r"[^{};]+\{", "\n".join(lines[definition - 1:definition + 12])):
            raise ValueError(f"{source}:{definition}: expected {pointer[1]} definition for {name}")
        return Anchor(source, definition, name, (int(pointer[2]),), (), pointer[1], calls)
    return Anchor(source, definition, name, locations, tuple(literals), "callee" if callee else method, calls,
                  tuple(string_types), tuple(json_keys))


def anchors(root=ROOT):
    return [anchor(r, root / "external") for r in read_rows(root / "records/library_traces.tsv")]


def identify(refs, specs):
    """Require independent, unambiguous evidence for every reviewed definition."""
    found = {}
    for spec in specs:
        va = unique_owner(refs, spec.literals)
        if not va:
            raise ValueError(f"{spec.source}:{spec.definition}: missing or ambiguous trace for {spec.name}")
        # Never resolve a tie by discarding copies with a different character width.
        # Check width only once the text has established a unique owner.
        types = spec.string_types or ("string",) * len(spec.literals)
        for literal, kind in zip(spec.literals, types, strict=True):
            if any(ref.string_type != kind for ref in refs[literal] if ref.function == va):
                raise ValueError(f"{va}: expected {kind} literal {literal!r} in {spec.name}")
        if va in found:
            raise ValueError(f"{va}: competing traces for {found[va].name} and {spec.name}")
        found[va] = spec
    return found


def source_calls(specs):
    """Resolve reviewed call lines to unique names, normally in the same file.

    Only an explicitly marked callee may reside in another file of the library.
    """
    names = defaultdict(list)
    for spec in specs:
        names[spec.library, spec.name.rsplit("::", 1)[-1]].append(spec)
    for spec in specs:
        for line, candidates in spec.calls:
            targets = [t for name in candidates for t in names[spec.library, name]
                       if t.source == spec.source or t.method in {"callee", "forward"}]
            if len(targets) != 1 or targets[0] == spec:
                raise ValueError(f"{spec.source}:{line}: expected one other reviewed callee in {spec.name}")
            yield spec, targets[0], line


def identify_callees(specs, refs, fns, direct):
    """A shared message must have exactly one owner called from the reviewed routine.

    Use only primary matches as callers, never another inferred callee. Do not
    exclude an already named owner to force a match. call_evidence checks the
    exact counts and the independently exported callgraph after identification.
    """
    primary = {spec.name: va for va, spec in fns.items()}
    calls = list(source_calls(specs))
    for spec in specs:
        if spec.method != "callee":
            continue
        parents = {c.name for c, t, _ in calls if t == spec}
        if len(parents) != 1 or not parents <= primary.keys():
            raise ValueError(f"{spec.name}: expected one independently identified caller")
        caller = primary[parents.pop()]
        eligible = {target for (va, _), target in direct.items() if va == caller}
        subset = {s: [r for r in refs.get(s, ()) if r.function in eligible] for s in spec.literals}
        result = identify(subset, [spec])
        if result.keys() & fns.keys():
            raise ValueError(f"{spec.name}: conflicting callee identification")
        fns.update(result)


def call_evidence(fns, graph, direct):
    """Check exact direct call counts in the listing and the exported graph.

    Code motion can reorder sites, so don't assign individual instructions
    to individual source lines.
    """
    addresses = {spec.name: va for va, spec in fns.items()}
    expected = defaultdict(list)
    for caller, callee, line in source_calls(fns.values()):
        expected[addresses[caller.name], addresses[callee.name]].append(line)
    sites = defaultdict(list)
    listed = defaultdict(set)
    for (caller, site), callee in direct.items():
        if (caller, callee) in expected:
            listed[caller, callee].add(site)
    for row in graph:
        pair = row["caller"], row["callee"]
        if pair in expected and row["kind"] == "call":
            site = row["site"]
            if direct.get((pair[0], site)) != pair[1]:
                raise ValueError(f"{site}: no matching direct call in {pair[0]} to {pair[1]}")
            sites[pair].append(site)
    for (caller, callee), lines in sorted(expected.items()):
        actual = sites[caller, callee]
        if len(actual) != len(lines) or len(set(actual)) != len(actual):
            raise ValueError(f"{caller} to {callee}: expected {len(lines)} distinct direct calls, got {actual}")
        if listed[caller, callee] != set(actual):
            raise ValueError(f"{caller} to {callee}: callgraph omitted direct calls from the listing")
        yield caller, callee, lines, sorted(actual)


def key_store(body, site, literal):
    """Verify adjacent stores of an AddMember key address and its exact byte length.

    The checked LEA into RAX is seven bytes. Accept the two observed layouts
    only: pointer/length at RBP offsets, or a packed pointer retaining the top
    16 bits of an RSP slot, with its length eight bytes before the pointer.
    """
    length = len(literal).to_bytes(4, "little")
    after = site + 7
    store = body.get(after, b"")
    for prefix, width, move in ((b"\x48\x89\x45", 1, b"\xc7\x45"), (b"\x48\x89\x85", 4, b"\xc7\x85")):
        if store.startswith(prefix) and len(store) == len(prefix) + width:
            offset = int.from_bytes(store[-width:], "little", signed=True)
            second = body.get(after + len(store), b"")
            if (second.startswith(move) and len(second) == len(move) + width + 4 and second[-4:] == length
                    and int.from_bytes(second[len(move):-4], "little", signed=True) == offset + 8):
                return "RBP"
    # MOV RCX,[RSP+n]; MOV RAX,mask; AND RCX,RAX; LEA RAX,key;
    # OR RCX,RAX; MOV [RSP+n],RCX; MOV dword ptr [RSP+n-8],length
    slot = body.get(site - 18, b"")
    if (len(slot) == 5 and slot.startswith(bytes.fromhex("488B4C24")) and 8 <= slot[4] < 128
            and body.get(site - 13) == bytes.fromhex("48B8000000000000FFFF")
            and body.get(site - 3) == bytes.fromhex("4823C8") and store == bytes.fromhex("480BC8")
            and body.get(after + 3) == bytes.fromhex("48894C24") + slot[4:]
            and body.get(after + 8) == bytes.fromhex("C74424") + bytes([slot[4] - 8]) + length):
        return "RSP"
    raise ValueError(f"{site:X}: no adjacent key and length stores for {literal!r}")


def instruction_bytes(folder, wanted):
    """Collect instruction encodings for the entries requiring additional checks."""
    bodies = defaultdict(dict)
    for path in sorted((folder / "disasm").rglob("*.asm")):
        va = None
        with path.open(encoding="utf-8") as stream:
            for line in stream:
                if line.startswith("; "):
                    va = line[2:11]
                elif va in wanted and (m := INSTRUCTION.match(line)):
                    if int(m[1], 16) in bodies[va]:
                        raise ValueError(f"{va}: repeated instruction at {m[1]}")
                    bodies[va][int(m[1], 16)] = bytes.fromhex(m[2])
    return bodies


def load_evidence(bodies, fns, refs):
    """Require argument-register loads, optionally corroborated by stored JSON keys."""
    arguments = Counter()
    pending = defaultdict(list)
    for va, spec in fns.items():
        has_argument = False
        for i, literal in enumerate(spec.literals):
            for ref in refs[literal]:
                if ref.function != va:
                    continue
                if ref.register in {"RCX", "RDX", "R8", "R9"}:
                    arguments[spec.name, i, ref.register] += 1
                    has_argument = True
                elif ref.register == "RAX" and spec.method == "literal" and i in spec.json_keys:
                    pending[va].append((ref.site, i, literal))
                elif ref.register == "RSI" and spec.method == "literal" and i in spec.json_keys:
                    # The lookup scans a nonempty key for its length. Check
                    # MOV RCX,RSI; NOP; INC RCX; CMP byte [RCX],0; JNZ INC.
                    cursor = int(ref.site, 16) + 7
                    for op in ("488BCE", "0F1F00", "48FFC1", "803900", "75F8"):
                        if bodies[va].get(cursor) != bytes.fromhex(op):
                            raise ValueError(f"{ref.site}: expected key length scan for {literal!r}")
                        cursor += len(op) // 2
                    arguments[spec.name, i, "RSI/length"] += 1
                else:
                    raise ValueError(f"{ref.site}: trace outside Win64 argument registers")
        if not has_argument:
            raise ValueError(f"{va}: no argument-register evidence")
    for va, uses in pending.items():
        for site, i, literal in uses:
            layout = key_store(bodies[va], int(site, 16), literal)
            arguments[fns[va].name, i, f"RAX/{layout}"] += 1
    return arguments


def async_source(text, owner, literal, spec):
    """Check the identity (third), name (fourth) and callback (fifth) arguments."""
    match = re.search(r'\bXAsyncBegin\(\w+, (?:this|\w+\.get\(\)), (\w+), (__FUNCTION__|"\w+"), '
                      r'((?:\w+::)?\w+)\)', text.split("//", 1)[0])
    if not match or owner.library != spec.library:
        raise ValueError(f"{spec.name}: expected XAsyncBegin in {owner.name}")
    identity, label, callback = match.groups()
    if label == "__FUNCTION__":
        if literal != owner.name or identity not in ("__FUNCTION__", "nullptr"):
            raise ValueError(f"{owner.name}: inconsistent function identity")
    elif identity != literal or label != f'"{literal}"':
        raise ValueError(f"{owner.name}: inconsistent API name")
    scope = owner.name.rsplit("::", 1)[0]
    prefix, _, method = callback.rpartition("::")
    if spec.method == "provider":
        if (owner.source != spec.source or spec.name != f"{scope}::{method}" or
                (prefix and prefix != scope.rsplit("::", 1)[-1])):
            raise ValueError(f"{spec.name}: wrong provider for {owner.name}")
    elif spec.name != identity:
        raise ValueError(f"{spec.name}: wrong API for {owner.name}")
    return identity


def async_arguments(body, ref, identity):
    """Recognize contiguous Win64 argument setup around the verified name load."""
    site = int(ref.site, 16)

    def address(at, opcode):
        insn = body.get(at, b"")
        if len(insn) != 7 or not insn.startswith(bytes.fromhex(opcode)):
            raise ValueError(f"{at:X}: expected RIP-relative LEA")
        return f"{at + 7 + int.from_bytes(insn[3:], 'little', signed=True):09X}"

    if ref.register != "R9" or address(site, "4C8D0D") != ref.string:
        raise ValueError(f"{site:X}: expected XAsyncBegin name in R9")
    # The callback pointer is passed at [RSP+20h], via RAX or RCX.
    stores = {bytes.fromhex("4889442420"): "488D05", bytes.fromhex("48894C2420"): "488D0D"}
    register = stores.get(body.get(site - 5))
    if not register:
        raise ValueError(f"{site:X}: missing provider argument")
    provider = address(site - 12, register)
    if identity == "nullptr":
        if body.get(site + 7) != bytes.fromhex("4533C0"):  # XOR R8D,R8D
            raise ValueError(f"{site:X}: expected null identity")
        api, cursor = None, site + 10
    else:
        api, cursor = address(site + 7, "4C8D05"), site + 14
        if (identity == "__FUNCTION__") != (api == ref.string):
            raise ValueError(f"{site:X}: wrong identity argument")
    # Only the observed MOVs setting RDX and RCX may intervene before CALL.
    rdx = body.get(cursor, b"")
    cursor += len(rdx)
    rcx = body.get(cursor, b"")
    if (rdx.hex() not in {"488bd3", "498bd6", "488b5308"} or
            rcx.hex() not in {"488bcf", "498bcf", "498bcc", "488bc8"}):
        raise ValueError(f"{site:X}: unexpected instructions before XAsyncBegin")
    return api, provider, f"{cursor + len(rcx):09X}"


@dataclass(frozen=True)
class AsyncEvidence:
    owner: str
    pointer: str
    call: str
    load: str = "-"
    string: str = "-"


def async_targets(root, linked, fns, refs, bodies, direct, pointers):
    """Name function pointers only from independently identified XAsyncBegin callers."""
    evidence = {}
    for spec in linked:
        line, = spec.lines
        matches = [(va, owner, literal) for va, owner in fns.items() if owner.literals
                   for n, literal in zip(owner.lines, owner.literals, strict=True)
                   if line == n and (literal == spec.name if spec.method == "identity" else owner.source == spec.source)]
        if len(matches) != 1:
            raise ValueError(f"{spec.name}: missing or ambiguous XAsyncBegin caller")
        va, owner, literal = matches[0]
        text = (root / "external" / owner.source).read_text(encoding="utf-8-sig", errors="replace")
        identity = async_source(text.splitlines()[line - 1], owner, literal, spec)
        loads = [r for r in refs[literal] if r.function == va and r.register == "R9"]
        if len(loads) != 1:
            raise ValueError(f"{va}: expected one XAsyncBegin name load")
        ref = loads[0]
        api, provider, call = async_arguments(bodies[va], ref, identity)
        target = api if spec.method == "identity" else provider
        load = int(ref.site, 16) + (7 if spec.method == "identity" else -12)
        if not target or target in fns or pointers.get((va, f"{load:09X}")) != target or (va, call) not in direct:
            raise ValueError(f"{va}: missing direct call or conflicting {spec.method} target {target}")
        evidence[target] = AsyncEvidence(va, f"{load:09X}", call, ref.site, ref.string)
        fns[target] = spec
    if len({direct[e.owner, e.call] for e in evidence.values()}) > 1:
        raise ValueError("inconsistent XAsyncBegin destinations")
    return evidence


def forwarded_arguments(body, site):
    """Verify fifth argument, null name, R8 identity and call are contiguous."""
    # LEA RAX,callback; MOV [RSP+20h],RAX; XOR R9D,R9D; LEA R8,api.
    if (not body.get(site - 15, b"").startswith(bytes.fromhex("488D05"))
            or body.get(site - 8) != bytes.fromhex("4889442420")
            or body.get(site - 3) != bytes.fromhex("4533C9")
            or not body.get(site, b"").startswith(bytes.fromhex("4C8D05"))):
        raise ValueError(f"{site:X}: expected callback and null name before API address")
    cursor = site + 7
    if body.get(cursor) == bytes.fromhex("488BD7"):  # MOV RDX,RDI; MOV RCX,R14
        if body.get(cursor + 3) != bytes.fromhex("498BCE"):
            raise ValueError(f"{site:X}: unexpected instructions before XAsyncBegin")
        cursor += 6
    return f"{cursor:09X}"


def forwarded_targets(specs, fns, bodies, direct, pointers, evidence):
    """Check unnamed async operations using both their caller and the API address.

    Resolve only from a proven identity or callback. Each forwarding function
    must itself call the same XAsyncBegin destination as the named operations.
    """
    pending = [s for s in specs if s.forward]
    if not pending:
        return
    begin = {direct[e.owner, e.call] for e in evidence.values()}
    addresses = {spec.name: va for va, spec in fns.items()}
    calls = list(source_calls(specs))
    while pending:
        for spec in pending:
            api, provider = spec.forward
            parents = [c for c, t, _ in calls if t == spec and c.method in {"identity", "provider"}]
            if len(parents) != 1 or parents[0].name not in addresses:
                continue
            caller = addresses[parents[0].name]
            callback = [s for s in specs if s.method == "provider" and s.source == spec.source
                        and s.lines == spec.lines and s.name == provider]
            api_va = addresses.get(api)
            if not api_va or fns[api_va].method != "identity" or len(callback) != 1:
                raise ValueError(f"{spec.name}: missing identity or callback definition")
            callees = {target for (va, _), target in direct.items() if va == caller}
            uses = [(va, site) for (va, site), target in pointers.items() if va in callees and target == api_va]
            if len(uses) != 1:
                raise ValueError(f"{caller}: expected one callee loading {api}")
            va, site = uses[0]
            call = forwarded_arguments(bodies[va], int(site, 16))
            load = f"{int(site, 16) - 15:09X}"
            target = pointers.get((va, load))
            if (not target or target == va or va in fns or target in fns or
                    direct.get((va, call)) not in begin):
                raise ValueError(f"{va}: missing XAsyncBegin or conflicting callback address")
            for address, item, pointer in ((va, spec, site), (target, callback[0], load)):
                fns[address] = item
                addresses[item.name] = address
                evidence[address] = AsyncEvidence(va, pointer, call)
            pending.remove(spec)
            break
        else:
            raise ValueError(f"missing or ambiguous callers of {[s.name for s in pending]}")


def scan(root=ROOT, report=None, call_report=None):
    """Resolve both builds, then independently compare function lengths and internal call edges."""
    specs = anchors(root)
    forwards = {(s.source, s.lines) for s in specs if s.forward}
    linked = [s for s in specs if not s.literals and (s.source, s.lines) not in forwards]
    found = {}
    baseline = None
    if report:
        print("build\tva\tname\tmethod\tsource\tdefinition\ttrace\tload\tstring"
              "\towner\ttrace_source\tpointer_load\tcall_site", file=report)
    if call_report:
        print("build\tcaller\tcallee\tfrom_name\tto_name\tsource\tlines\tsites", file=call_report)
    for build in BUILDS:
        folder = root / "analysis" / build
        direct, pointers = {}, {}
        refs = references(folder, direct, pointers)
        fns = identify(refs, [s for s in specs if s.literals and s.method != "callee"])
        identify_callees(specs, refs, fns, direct)
        wanted = set(fns)
        if forwards:
            apis = {pointers.get((r.function, f"{int(r.site, 16)+7:09X}")) for s in linked
                    if s.method == "identity" for r in refs[s.name] if r.register == "R9"}
            wanted.update(va for (va, _), target in pointers.items() if target in apis)
        bodies = instruction_bytes(folder, wanted)
        arguments = load_evidence(bodies, fns, refs)
        evidence = async_targets(root, linked, fns, refs, bodies, direct, pointers)
        forwarded_targets(specs, fns, bodies, direct, pointers, evidence)
        counts = {fns[r["va"]].name: (int(r["size"]), int(r["instructions"]))
                  for r in read_rows(folder / "functions.tsv") if r["va"] in fns}
        graph = [r for r in read_rows(folder / "ghidra/callgraph.tsv") if r["caller"] in fns]
        if evidence:
            calls = {(r["caller"], r["site"], r["callee"]) for r in graph if r["kind"] == "call"}
            for e in evidence.values():
                if (e.owner, e.call, direct[e.owner, e.call]) not in calls:
                    raise ValueError(f"{e.call}: missing XAsyncBegin edge")
        graph = [r for r in graph if r["callee"] in fns]
        edges = Counter((fns[r["caller"]].name, fns[r["callee"]].name, r["kind"]) for r in graph)
        for caller, callee, lines, sites in call_evidence(fns, graph, direct):
            if call_report:
                print(build, caller, callee, fns[caller].name, fns[callee].name, fns[caller].source,
                      ",".join(map(str, lines)), ",".join(sites), sep="\t", file=call_report)
        if len(counts) != len(specs) or not edges:
            raise ValueError(f"{build}: duplicate trace names or missing call graph evidence")
        if baseline is not None and (counts, edges, arguments) != baseline:
            different = sorted(n for n, count in counts.items() if baseline[0].get(n) != count)
            raise ValueError(f"{build}: review changed sizes or instruction counts {different} "
                             f"edges {sorted(edges.items() ^ baseline[1].items())} or arguments {sorted(arguments.items() ^ baseline[2].items())}")
        baseline = counts, edges, arguments
        for va, spec in sorted(fns.items()):
            found[build, va] = spec
            if report and va in evidence:
                e = evidence[va]
                print(build, va, spec.name, spec.method, spec.source, spec.definition,
                      spec.lines[0], e.load, e.string, e.owner, fns[e.owner].source,
                      e.pointer, e.call, sep="\t", file=report)
            elif report:
                for line, literal in zip(spec.lines, spec.literals, strict=True):
                    for ref in refs[literal]:
                        if ref.function == va:
                            print(build, va, spec.name, spec.method, spec.source, spec.definition,
                                  line, ref.site, ref.string, va, spec.source, "-", "-", sep="\t", file=report)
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
    reports = parser.add_mutually_exclusive_group()
    reports.add_argument("--evidence", action="store_true", help="write literal evidence TSV to stdout")
    reports.add_argument("--calls", action="store_true", help="write reviewed direct calls TSV to stdout")
    parser.add_argument("--write", action="store_true", help="merge trace rows into records/library.tsv")
    args = parser.parse_args()
    path = ROOT / "records/library.tsv"
    lines = path.read_text().splitlines()
    found = scan(report=sys.stdout if args.evidence else None, call_report=sys.stdout if args.calls else None)
    merged = overlay(lines, found)
    if args.write:
        path.write_text("\n".join(merged) + "\n")
    elif lines != merged:
        sys.exit("library.tsv is missing trace identifications. Run tools/external/source_traces.py --write")
    print(f"Verified {len(found)} library functions across {len(BUILDS)} builds.", file=sys.stderr)


if __name__ == "__main__":
    main()
