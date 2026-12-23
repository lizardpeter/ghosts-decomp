#!/usr/bin/env python3
"""Fails when code a package installs into the game can reach a symbol the build doesn't have, or a reconstructed
function that isn't known to match the Store build.

    python3 tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced [--vulkan]
    python3 tools/trap_calls.py <package>/manifest.json [--all]

tools/build_recon.py links a name nobody has identified in the Store build to a trap: a function to ud2, data to
address 0 (hybrid.tsv, "unresolved"). That is right for a test, which must fail rather than run the wrong code, and
fatal in the game. This walks what the linked objects refer to (their relocations, so function pointers, tables and
initialised data count as well as calls), starting from what the package's manifest says the game enters: the entry
jumps, the import redirects and the DLL's own start-up. A name several objects define is the first one linked, as the
linker takes it (enhanced/ before src/, gfx_vk/ before both).

The second check is for functions src/ has from the PS4 server: the linker takes them before the original's, although
the Store build's may differ (its key bindings are numbered differently, for one). Such a function has an address in
records/names.tsv and no line in records/functions.tsv; call the original by its address, or reconstruct the Store
version. A src/ function without an address (inlined everywhere in the Store build) is tested through its callers.

--all also lists the traps that only code outside the package reaches.
"""
import json
import struct
import sys
from bisect import bisect_right
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "iw6mp64_MSStore_ship"
EXTERNAL = 2


class Object:
    """A COFF object's symbols and relocations: refs[symbol] = the symbols its code or data refers to."""

    def __init__(self, path):
        b = path.read_bytes()
        nsections, _, symtab, nsymbols, optional = struct.unpack_from("<HIIIH", b, 2)
        strings = symtab + 18 * nsymbols

        def text(at):
            return b[at:b.index(b"\0", at)].decode("latin1")

        self.names, self.external, starts = {}, {}, {}
        i = 0
        while i < nsymbols:
            at = symtab + 18 * i
            value, section, _, storage, aux = struct.unpack_from("<IhHBB", b, at + 8)
            zero, offset = struct.unpack_from("<II", b, at)
            name = text(strings + offset) if zero == 0 else b[at:at + 8].rstrip(b"\0").decode("latin1")
            self.names[i] = name
            if storage == EXTERNAL and section != 0:
                self.external[name] = i
            is_section_symbol = storage == 3 and aux and value == 0 and name.startswith(".")
            if section > 0 and not is_section_symbol:
                starts.setdefault(section, []).append((value, i))
            i += 1 + aux
        self.refs = {}
        for s in range(nsections):
            at = 20 + optional + 40 * s
            relocations, count, flags = (struct.unpack_from("<I", b, at + 24)[0], struct.unpack_from("<H", b, at + 32)[0],
                                         struct.unpack_from("<I", b, at + 36)[0])
            name = b[at:at + 8].rstrip(b"\0").decode("latin1")
            if name.startswith((".debug", ".pdata", ".xdata", "/")):
                continue
            if flags & 0x01000000:  # more than 0xFFFF relocations: the first one holds the count
                count = struct.unpack_from("<I", b, relocations)[0]
            order = sorted(starts.get(s + 1, []))
            for r in range(count):
                va, symbol, _ = struct.unpack_from("<IIH", b, relocations + 10 * r)
                k = bisect_right(order, (va, 1 << 31)) - 1
                if k >= 0:
                    for value, owner in order:
                        if value == order[k][0]:
                            self.refs.setdefault(owner, set()).add(symbol)


def load(build):
    """[(source, Object)] in link order: tools/build_recon.py's."""
    obj = build / "obj"
    enhanced = sorted((obj / "enhanced").rglob("*.obj"))
    enhanced.sort(key=lambda o: o.relative_to(obj / "enhanced").parts[0] != "gfx_vk")
    faithful = [p for p in sorted(obj.rglob("*.obj")) if p.relative_to(obj).parts[0] != "enhanced"]
    # objects of sources since deleted stay in the build folder: the build's own list says what was linked
    linked = {line.split("\t")[1] for line in (build / "recon.symbols.tsv").read_text().splitlines()[1:]}
    out = []
    for path in enhanced + faithful:
        source = path.relative_to(obj).with_suffix(".cpp").as_posix()
        if source in linked or (ROOT / (source if source.startswith("enhanced/") else f"src/{source}")).exists():
            out.append((source, Object(path)))
    return out


def main():
    manifest = json.loads(Path(sys.argv[1]).read_text())
    build = BUILD / ("enhanced-vulkan" if manifest.get("renderer") == "vulkan" else
                     "enhanced" if manifest["mode"] == "direct" else "offline")
    traps = {}
    for line in (build / "hybrid.tsv").read_text().splitlines()[1:]:
        name, kind, _ = line.split("\t")
        if kind.startswith("unresolved"):
            traps[name] = kind
    objects = load(build)
    defined = {}
    for n, (_, o) in enumerate(objects):
        for name, i in o.external.items():
            defined.setdefault(name, (n, i))

    entries = {g["symbol"] for g in manifest["guards"] + manifest.get("enhanced", []) + manifest.get("calls", [])
               + manifest.get("vulkan", [])}
    entries |= {i["export"] for i in manifest["imports"]} | {"Iw6OfflineBootstrap", "Iw6OfflineDllMain"}
    missing = sorted(entries - defined.keys())
    if missing:
        sys.exit(f"{build}: not the package's build, it doesn't define {', '.join(missing[:5])}")

    def walk(roots):
        """{node: the node it was reached from}, {trap: the node that refers to it}"""
        came, found, stack = {r: None for r in roots}, {}, list(roots)
        while stack:
            node = stack.pop()
            n, i = node
            o = objects[n][1]
            for s in o.refs.get(i, ()):
                name = o.names[s]
                # a name defined here only for this object (a static), else the first definition linked
                target = (n, s) if name not in o.external and s in o.refs else defined.get(name)
                if name in traps and target is None:
                    found.setdefault(name, node)
                elif target and target not in came:
                    came[target] = node
                    stack.append(target)
        return came, found

    def path(came, node):
        out = []
        while node is not None:
            out.append(f"{objects[node[0]][1].names[node[1]]} [{objects[node[0]][0]}]")
            node = came[node]
        return " <- ".join(out)

    came, found = walk([defined[e] for e in sorted(entries)])
    for name, node in sorted(found.items()):
        print(f"{name} ({traps[name]}): {path(came, node)}")
    if "--all" in sys.argv:
        for name in sorted(traps.keys() - found.keys()):
            users = sorted({source for source, o in objects for i, refs in o.refs.items()
                            if any(o.names[s] == name for s in refs)})
            print(f"not reached: {name} ({traps[name]}), used by {', '.join(users) or 'nothing'}")
    addresses, matching = {}, set()
    for line in (ROOT / "records" / "names.tsv").read_text().splitlines():
        f = line.split("\t")
        if f[0] == BUILD.name and f[2] == "function":
            addresses[f[3]] = f[1]
    for line in (ROOT / "records" / "functions.tsv").read_text().splitlines():
        f = line.split("\t")
        if f[0] == BUILD.name and f[2] == "matches":
            matching.add(f[1])
    unchecked = 0
    for node in sorted(came):
        source, o = objects[node[0]]
        name = o.names[node[1]]
        if not source.startswith("enhanced/") and name in addresses and addresses[name] not in matching:
            unchecked += 1
            print(f"{name} ({addresses[name]}, not known to match the Store build): {path(came, node)}")
    print(f"{len(entries)} entries, {len(came)} symbols reached, {len(found)} of {len(traps)} traps and {unchecked} "
          "functions not checked against the Store build among them")
    sys.exit(1 if found or unchecked else 0)


if __name__ == "__main__":
    main()
