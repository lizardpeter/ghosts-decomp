"""The symbol table of a build: decorated name -> (address, kind), for linking and testing the reconstruction.

- A reference build (MAP + PDB) has its own: MAP publics (kind function/data from the MAP flags) and PDB statics
  (as `iw6s@<source>@<scope>@<name>`, see tools/recon/include/iw6_static.h).
- Any other build (the Store build, the Steam builds) gets one from identifications:
  1. records/names.tsv: authored identifications for that build (functions and data), each with its method,
     evidence and confidence;
  2. analysis/<build>/match/functions.tsv: the matcher's reference -> target pairs, taking the reference
     function's decorated name from the reference MAP. A reference address that carries several names (identical
     code folding: an empty function folded with another empty function) is skipped, since the target build need
     not have folded the same functions.
  records/names.tsv wins when a match disagrees about a symbol or the name at a target address.
  A foreign reference's C++ names (the Xbox 360 clients: 32-bit PowerPC manglings) are not symbols of an x64
  build; foreign_names resolves the x64 symbols a link asks for against them by demangled signature.
"""
import csv
import tomllib
from functools import lru_cache
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
csv.field_size_limit(1 << 30)


def read_tsv(path):
    if not Path(path).exists():
        return []
    with open(path, newline="") as f:
        return list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))


def config():
    return tomllib.loads((ROOT / "target.toml").read_text())


def reference_build() -> str:
    """The first reference build with a MAP: tests and the default hybrid link use it."""
    return next(b["id"] for b in config()["build"] if b.get("kind") == "reference" and "map" in b)


def build_spec(build: str) -> dict:
    return next(b for b in config()["build"] if b["id"] == build)


def has_map(build: str) -> bool:
    return (ROOT / "analysis" / build / "map" / "publics.tsv").exists()


def _matches(build):
    """A match may name an inlined callee at its caller's address. Respect all recorded aliases there."""
    named = {}
    for r in read_tsv(ROOT / "records" / "names.tsv"):
        if r["build"] == build and not r["name"].startswith("sub_"):
            named.setdefault(r["va"], set()).add(r["name"])
    return [r for r in read_tsv(ROOT / "analysis" / build / "match" / "functions.tsv")
            if r["target_va"] not in named or r["ref_name"] in named[r["target_va"]]]


@lru_cache(maxsize=None)
def table(build: str) -> dict:
    """{symbol: (va, kind)} with kind 'function' or 'data'."""
    out = {}
    if has_map(build):
        for r in read_tsv(ROOT / "analysis" / build / "map" / "publics.tsv"):
            out.setdefault(r["name"], (int(r["va"], 16), "function" if "f" in r["flags"] else "data"))
        for r in read_tsv(ROOT / "analysis" / build / "pdb" / "statics.tsv"):
            if r["va"]:
                out.setdefault(f"iw6s@{r['source']}@{r['scope']}@{r['name']}", (int(r["va"], 16), "data"))
        return out

    matched = _matches(build)
    for ref in sorted({r["ref_build"] for r in matched}):
        foreign = is_foreign(ref)
        names_at = {}
        for r in read_tsv(ROOT / "analysis" / ref / "map" / "publics.tsv"):
            if "f" in r["flags"]:
                names_at.setdefault(r["va"], []).append(r["name"])
        targets = {}
        for r in matched:
            if r["ref_build"] != ref or len(names_at.get(r["ref_va"], [])) != 1:
                continue
            targets.setdefault(names_at[r["ref_va"]][0], set()).add(int(r["target_va"], 16))
        for name, vas in targets.items():
            # a foreign reference's C++ names are decorated for another ABI: never a symbol here (see foreign_names);
            # its C names are the same on both
            if len(vas) == 1 and not (foreign and name.startswith("?")):
                out[name] = (vas.pop(), "function")
    for r in read_tsv(ROOT / "records" / "names.tsv"):
        if r["build"] == build:
            out[r["symbol"]] = (int(r["va"], 16), r["kind"])
    return out


def is_foreign(build: str) -> bool:
    """A reference whose decorated names are for another ABI: the Xbox 360 clients (32-bit PowerPC), whose MSVC
    manglings lack x64's __ptr64 qualifiers and use 32-bit size_t."""
    return build_spec(build).get("ghidra_language", "").startswith("PowerPC")


def demangle(names) -> dict:
    """{decorated: undecorated} via llvm-undname, which leaves out __ptr64."""
    import subprocess
    names = [n for n in names if n.startswith("?")]
    if not names:
        return {}
    text = subprocess.run(["llvm-undname"], input="\n".join(names) + "\n", capture_output=True, text=True).stdout
    out = {}
    for block in text.split("\n\n"):
        lines = block.strip().split("\n")
        if len(lines) >= 2 and not lines[1].startswith("error"):
            out[lines[0]] = lines[1]
    return out


def _signature_keys(undecorated: str):
    """The exact signature, and the same with 64- and 32-bit integers equated (size_t, ptrdiff_t)."""
    exact = " ".join(undecorated.replace("__ptr64", "").split())
    return exact, exact.replace("unsigned __int64", "unsigned int").replace("__int64", "int")


def foreign_names(build: str, wanted) -> dict:
    """{symbol: (va, 'function')} for wanted x64 symbols that only a foreign reference's matches name.

    A foreign reference (is_foreign) cannot supply x64 decorated names, so each wanted symbol is demangled and
    compared with the demangled names of that reference's matched functions. It resolves when the reference has
    exactly one function of that signature, compared exactly or with 32- and 64-bit integers equated (size_t is
    32-bit there). A function whose parameters changed between the builds stays unresolved. On the functions the
    MP client shares with the PS4 server, 96.4% of signatures agree this way (docs/matching.md)."""
    matched = _matches(build)
    have = table(build)
    wanted = [w for w in wanted if w.startswith("?") and w not in have]
    refs = sorted({r["ref_build"] for r in matched if is_foreign(r["ref_build"])})
    if not wanted or not refs:
        return {}
    want_keys = {w: _signature_keys(d) for w, d in demangle(wanted).items()}
    out = {}
    for ref in refs:
        names_at = {}
        for r in read_tsv(ROOT / "analysis" / ref / "map" / "publics.tsv"):
            if "f" in r["flags"]:
                names_at.setdefault(r["va"], []).append(r["name"])
        by_key = [{}, {}]  # exact / integers equated -> {target va}, from every function the reference names
        all_names = [n for ns in names_at.values() for n in ns]
        dm = demangle(all_names)
        count = [{}, {}]
        for n in all_names:
            if n in dm:
                for i, k in enumerate(_signature_keys(dm[n])):
                    count[i][k] = count[i].get(k, 0) + 1
        for r in matched:
            ns = names_at.get(r["ref_va"], [])
            if r["ref_build"] != ref or len(ns) != 1 or ns[0] not in dm:
                continue
            for i, k in enumerate(_signature_keys(dm[ns[0]])):
                if count[i].get(k) == 1:
                    by_key[i].setdefault(k, set()).add(int(r["target_va"], 16))
        for w, keys in want_keys.items():
            if w in out:
                continue
            for i in (0, 1):
                vas = by_key[i].get(keys[i])
                if vas and len(vas) == 1:
                    out[w] = (next(iter(vas)), "function")
                    break
    return out


def by_plain_name(build: str) -> dict:
    """{plain name: va}: a decorated name's leading identifier, a static's name, or records/names.tsv's name."""
    out = {}
    for sym, (va, _) in table(build).items():
        if sym.startswith("iw6s@"):
            out.setdefault(sym.rsplit("@", 1)[1], va)
        elif sym.startswith("?"):
            out.setdefault(sym[1:].split("@", 1)[0], va)
        else:
            out.setdefault(sym, va)
        out.setdefault(sym, va)
    for r in read_tsv(ROOT / "records" / "names.tsv"):
        if r["build"] == build:
            out[r["name"]] = int(r["va"], 16)
    return out
