#!/usr/bin/env python3
"""Compile the reconstruction into one x64 Windows DLL, hybrid-linked against the original exe.

    python3 tools/build_recon.py                 # -> build/recon.dll, build/recon.symbols.tsv (symbol, source, original va), build/hybrid.tsv
    python3 tools/build_recon.py --build <id>    # the same against another build -> build/<id>/
    python3 tools/build_recon.py --build <id> --enhanced   # the enhanced build -> build/<id>/enhanced/

    python3 tools/build_recon.py --build iw6mp64_MSStore_ship --offline  # isolated no-network diagnostic (not a game build)

    python3 tools/build_recon.py --build iw6mp64_MSStore_ship --direct   # legacy alias for --enhanced

    python3 tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced --vulkan  # the Vulkan build -> build/<id>/enhanced-vulkan/

  The default links against the reference build (MAP + PDB). Another build (the Store build) resolves names
  through tools/symbols.py: records/names.tsv and the matcher's identifications.

- Every file under src/ is compiled with clang targeting x86_64-pc-windows-msvc, so the Win64 calling convention
  and MSVC x64 C++ name mangling apply. tools/recon/include holds build-environment headers.
- Every defined function is exported under its decorated name, so tests find it by the ORIGINAL
  decorated name from the MAP: a wrong prototype simply isn't found.
- Hybrid link: any symbol the reconstruction uses but does not define yet is resolved to the original
  binary's address from the MAP (and original statics, declared with IW6_STATIC, from the PDB). Functions become a `jmp [rip+0]; .quad <va>` thunk into the original code,
  data becomes an absolute symbol at the original address. So a function can be reconstructed and tested
  before anything it calls is. build/hybrid.tsv lists every such dependency.
- Thread-local variables (`__declspec(thread)`, e.g. dvar_modifiedFlags) are reached through `_tls_index` and an
  offset into the TLS block, not an address. The original's `_tls_index` is linked like any data; each original
  TLS variable is placed in the DLL's own .tls section at the same offset it has in the original's, so the
  offsets the compiler emits are the original's. Nothing else in the reconstruction may use TLS.

The enhanced Store build (--enhanced) compiles src/ and ALL enhanced/ sources together, including offline service detachment and independent local/direct gameplay. No alternate enhanced game DLL is produced. A function defined in enhanced/ replaces the
src/ function of the same decorated name everywhere, calls from src/ included: enhanced objects link first and
the linker keeps the first definition (/force:multiple; any other duplicate is caught by the faithful build,
which links without it). enhanced/ functions are exported whether or not the original has them, for
tests/enhanced/.

--vulkan (with --enhanced, the Store build only) also links enhanced/gfx_vk/, the native Vulkan renderer
(docs/vulkan.md), with IW6_VULKAN defined for every enhanced/ source, into its own directory. Its versions of the
renderer's functions replace the Direct3D ones as any enhanced/ function does, the Direct3D enhancements of
enhanced/gfx_d3d/ included (gfx_vk/ objects link first). Until the Vulkan renderer draws the
whole game this is a second build: the enhanced build people run (--enhanced alone) stays Direct3D 11 and doesn't
change, because a renderer can't be half one API and half the other. Lineage: black-ops-2-decomp's --vulkan.

This is the `compiles` gate. It is not byte matching: that needs the original VC11 (VS2012) x64 compiler.

Ported from black-ops-1-decomp (x86). `-fms-compatibility-version=17.00` makes clang follow VS2012, the original
compiler: no thread-safe statics or TLS guards, which VS2012 didn't have and the original binary doesn't link.
"""
import csv
import os
import re
import subprocess
import tomllib
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import symbols  # noqa: E402

TRIPLE = "--target=x86_64-pc-windows-msvc"
CFLAGS = [TRIPLE, "-fms-compatibility-version=17.00", "-O0", "-ffp-contract=off", "-fno-exceptions",
          "-fms-extensions", "-fno-stack-protector", "-ffreestanding", "-fno-builtin", "-Wall", "-Werror",
          "-Wno-unused-function", "-Wno-unused-variable", f"-I{ROOT / 'include'}",
          f"-isystem{ROOT / 'tools' / 'recon' / 'include'}"]
csv.field_size_limit(1 << 30)


def out_dir(build: str) -> Path:
    """build/ for the reference build (the default), build/<build>/ for any other."""
    return ROOT / "build" if build == symbols.reference_build() else ROOT / "build" / build


def run(*cmd, quiet_duplicates=False):
    if not quiet_duplicates:
        subprocess.run([str(c) for c in cmd], check=True)
        return
    # the enhanced link: its intended duplicates (enhanced/ replacing src/) are not news
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    lines, skip = [], False
    for line in (r.stdout + r.stderr).splitlines():
        if "duplicate symbol" in line:
            skip = True
            continue
        if skip and line.startswith(">>>"):
            continue
        skip = False
        lines.append(line)
    if lines:
        print("\n".join(lines))
    if r.returncode:
        raise subprocess.CalledProcessError(r.returncode, cmd)


def external_objects(build_dir, unwind):
    """The current library releases the enhanced build links (tools/external/libraries.py, ENHANCED), as C: [object].
    Always -O2: upstream's code, not a reconstruction. Their globals are not exported or matched by name."""
    sys.path.insert(0, str(ROOT / "tools" / "external"))
    from libraries import ENHANCED
    objs = []
    for lib in ENHANCED:
        src = ROOT / "external" / lib["dir"]
        units = [f for u in lib.get("units", [])
                 for f in (sorted(str(p.relative_to(src)) for p in src.glob(u)) if "*" in u else [u])]
        for ref in lib.get("sources", []):  # "file.mk:VARIABLE", a make variable listing sources
            mk, var = ref.split(":")
            text = (src / mk).read_text().replace("\\\n", " ")
            units += re.search(rf"^{var}\s*=(.*)$", text, re.M).group(1).split()
        for unit in units:
            obj = build_dir / "obj" / "external" / lib["dir"] / Path(unit).with_suffix(".obj")
            obj.parent.mkdir(parents=True, exist_ok=True)
            flags = [f for f in CFLAGS if f not in ("-O0", "-Wall", "-Werror")]
            run("clang", "-std=c11", *flags, "-O2", "-w", "-ffunction-sections", *unwind, *lib["flags"],
                *[f"-I{ROOT / 'external' / i}" for i in lib["includes"]], "-c", src / unit, "-o", obj)
            objs.append(obj)
    return objs


def nm(obj, *flags):
    out = subprocess.run(["llvm-nm", *flags, str(obj)], check=True, capture_output=True, text=True).stdout
    return [line.split() for line in out.splitlines() if line.strip()]


def original_tls_section(build):
    """[start, end) of a symbol build's .tls section (analysis/<build>/pdb/sections.tsv)."""
    path = ROOT / "analysis" / build / "pdb" / "sections.tsv"
    if not path.exists():
        return 0, 0
    with open(path, newline="") as f:
        for r in csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE):
            if r["name"] == ".tls":
                lo = int(r["va"], 16)
                return lo, lo + int(r["vsize"], 16)
    return 0, 0


def exe_tls_section(build):
    """[start, end) of the TLS template in a build's exe (its TLS directory), for a build without a PDB: an
    identified TLS variable (records/names.tsv) is the template address plus its offset in the TLS block."""
    import pefile
    path = Path(os.environ.get("IW6_ORIGINALS", ROOT / ".work" / "originals")) / f"{build}.exe"
    if not path.exists():
        return 0, 0
    pe = pefile.PE(str(path), fast_load=True)
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_TLS"]])
    if not hasattr(pe, "DIRECTORY_ENTRY_TLS"):
        return 0, 0
    t = pe.DIRECTORY_ENTRY_TLS.struct
    return t.StartAddressOfRawData, t.EndAddressOfRawData + t.SizeOfZeroFill


def import_slots(build, required=True):
    """{import name: IAT slot va} of the build's exe (for CRT calls a build without a MAP makes through its
    import table: the Store build links the CRT dynamically)."""
    import pefile
    path = Path(os.environ.get("IW6_ORIGINALS", ROOT / ".work" / "originals")) / f"{build}.exe"
    if not path.exists() and not required:  # a build with a MAP finds everything but its imports there
        return {}
    if not path.exists():
        # Without them the build would still link, wrongly: Win32 calls to traps, tolower to whatever function the
        # matcher took for the reference's own copy of it.
        sys.exit(f"missing {path}: a build without a MAP takes its imports from its exe (tools/fetch_originals.py "
                 f"{build} {path.parent})")
    pe = pefile.PE(str(path), fast_load=True)
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"]])
    return {imp.name.decode(): imp.address for d in getattr(pe, "DIRECTORY_ENTRY_IMPORT", [])
            for imp in d.imports if imp.name}


# The optimised build. Strict aliasing off: the reconstruction reads the engine's structures through casts, as MSVC
# allows; signed overflow wraps, as MSVC compiles it.
OPTIMIZE = ["-O2", "-fno-strict-aliasing", "-fwrapv"]


# Keep the enhanced vector kernels optimised even in the default DLL.
# The faithful build and the rest of the differential test objects stay unchanged.
SIMD_UNITS = {
    "gfx_d3d/r_model_skin.cpp",
    "gfx_d3d/r_subdiv.cpp",
    "gfx_d3d/r_water.cpp",
    "gfx_d3d/r_model_lighting.cpp",
    "gfx_d3d/r_draw_staticmodel.cpp",
    "universal/com_matrix.cpp",
    "xanim/dobj_skel.cpp",
}


def compile_replaceable(src, obj, flags):
    """Compiles <src> optimised, with every function another object can see left replaceable.

    enhanced/ replaces a src/ function by linking first. An optimiser that sees both the function and its caller in one
    file would inline it, or rely on what it saw it do, and the caller would go on using the src/ version. The
    intermediate code says instead that a definition may be another one at run time (LLVM's semantic interposition,
    which clang only offers for ELF): the functions lose dso_local and the module gets the flag. File statics are
    still inlined."""
    ir = obj.with_suffix(".ll")
    run("clang++", "-std=c++17", *flags, *OPTIMIZE, "-Xclang", "-disable-llvm-passes", "-S", "-emit-llvm", src, "-o", ir)
    lines, ident = [], 0
    text = ir.read_text()
    for line in text.splitlines():
        if line.startswith("define dso_local "):
            line = line.replace("define dso_local ", "define ", 1)
        lines.append(line)
        if line.startswith("!") and line[1:].split(" ", 1)[0].isdigit():
            ident = max(ident, int(line[1:].split(" ", 1)[0]) + 1)
    k = next(i for i, line in enumerate(lines) if line.startswith("!llvm.module.flags = !{"))
    lines[k] = lines[k][:-1] + f", !{ident}}}"
    lines.append(f'!{ident} = !{{i32 1, !"SemanticInterposition", i32 1}}')
    ir.write_text("\n".join(lines) + "\n")
    run("clang++", TRIPLE, *OPTIMIZE, "-ffp-contract=off", "-Wno-override-module", "-c", "-x", "ir", ir, "-o", obj)
    ir.unlink()


def main():
    build = sys.argv[sys.argv.index("--build") + 1] if "--build" in sys.argv else symbols.reference_build()
    # One production enhanced Store build: local profile, independent UDP,
    # vendor detachment and all regular enhancement overrides together.
    # --direct remains an alias for older scripts, not a second build variant.
    offline_only = "--offline" in sys.argv
    canonical = "--enhanced" in sys.argv or "--direct" in sys.argv
    if offline_only and canonical:
        sys.exit("--offline is an isolated diagnostic build; use --enhanced for the game")
    if "--direct" in sys.argv and build != "iw6mp64_MSStore_ship":
        sys.exit("--direct supports only the pinned Store build")
    direct = canonical and build == "iw6mp64_MSStore_ship"
    offline = offline_only or direct
    enhanced = canonical or offline
    vulkan = "--vulkan" in sys.argv
    if vulkan and (build != "iw6mp64_MSStore_ship" or not canonical):
        sys.exit("--vulkan requires --build iw6mp64_MSStore_ship and --enhanced")
    if offline and build != "iw6mp64_MSStore_ship":
        sys.exit("offline/vendor-detached builds support only the pinned Store build")
    reference = symbols.has_map(build)
    BUILD = (out_dir(build) / ("offline" if offline_only else "enhanced-vulkan" if vulkan else "enhanced")
             if enhanced else out_dir(build))
    BUILD.mkdir(parents=True, exist_ok=True)
    # The Vulkan build is the one people play, and its renderer is the game's hottest code: always optimised.
    # --optimize does the same for the other enhanced builds (to run their tests on optimised code).
    optimize = vulkan or (enhanced and "--optimize" in sys.argv)
    # The Vulkan build runs in the game: Windows unwinds through its functions when the engine leaves an error
    # (Com_Error's longjmp) or handles an exception, which needs their unwind tables. -fno-exceptions drops them.
    unwind = ["-fasynchronous-unwind-tables"] if vulkan else []
    objs, sources = [], []
    for src in sorted((ROOT / "src").rglob("*.cpp")):
        rel = src.relative_to(ROOT / "src")
        obj = BUILD / "obj" / rel.with_suffix(".obj")
        obj.parent.mkdir(parents=True, exist_ok=True)
        if optimize:
            compile_replaceable(src, obj, [*CFLAGS, *unwind])
        else:
            run("clang++", "-std=c++17", *CFLAGS, *unwind, "-c", src, "-o", obj)
        objs.append(obj)
        sources.append(obj)
    if not objs:
        sys.exit("no sources")
    enhanced_defs = set()
    if enhanced:
        enhanced_objs = []
        for src in sorted((ROOT / "enhanced").rglob("*.cpp")):
            rel = src.relative_to(ROOT / "enhanced")
            if rel.parts[0] == "direct" and not direct:
                continue
            if rel.parts[0] == "offline" and not offline:
                continue
            # The native Vulkan renderer (docs/vulkan.md): linked only into the Vulkan build (--vulkan) until
            # switch-over; tests/vulkan builds it for this machine and for the game's target either way.
            if rel.parts[0] == "gfx_vk" and not vulkan:
                continue
            obj = BUILD / "obj" / "enhanced" / rel.with_suffix(".obj")
            obj.parent.mkdir(parents=True, exist_ok=True)
            flags = [f"-I{ROOT / 'enhanced' / 'include'}", *CFLAGS, *(["-DIW6_VULKAN"] if vulkan else []), *unwind]
            if (optimize or rel.as_posix() in SIMD_UNITS) and rel.parts[0] != "gfx_vk":  # gfx_vk/ replaces functions of the rest of enhanced/ too
                compile_replaceable(src, obj, flags)
            else:
                run("clang++", "-std=c++17", *flags, *(OPTIMIZE if optimize else []), "-c", src, "-o", obj)
            enhanced_objs.append(obj)
            enhanced_defs |= {p[2] for p in nm(obj, "--defined-only", "--extern-only") if len(p) == 3 and p[1] in ("T", "t")}
        # first definition wins: enhanced/ replaces src/, and in the Vulkan build gfx_vk/ also replaces the Direct3D
        # enhancements (enhanced/gfx_d3d/: flip model, frame latency) of the functions it has its own versions of
        enhanced_objs.sort(key=lambda o: o.relative_to(BUILD / "obj" / "enhanced").parts[0] != "gfx_vk")
        objs = enhanced_objs + objs
        sources = enhanced_objs + sources

    # build environment: the MSVC float marker
    (BUILD / "fltused.c").write_text("int _fltused = 0;\n")
    run("clang", *CFLAGS, "-c", BUILD / "fltused.c", "-o", BUILD / "fltused.obj")
    env_objs = [BUILD / "fltused.obj"]
    if enhanced:
        env_objs += external_objects(BUILD, unwind)

    defined, exports, rows = set(), [], []
    for obj in sources:
        for parts in nm(obj, "--defined-only", "--extern-only"):
            if len(parts) == 3:
                defined.add(parts[2])
                if parts[1] in ("T", "t"):
                    exports.append(parts[2])
                    rows.append(f"{parts[2]}\t{obj.relative_to(BUILD / 'obj').with_suffix('.cpp')}")
    for obj in env_objs:
        defined |= {p[2] for p in nm(obj, "--defined-only", "--extern-only") if len(p) == 3}
    undefined = sorted({p[-1] for o in objs + env_objs for p in nm(o, "--undefined-only")} - defined)

    table = dict(symbols.table(build))
    if not reference:
        table.update(symbols.foreign_names(build, set(undefined) | set(exports)))
    orig = {k: (va, kind == "function") for k, (va, kind) in table.items() if not k.startswith("iw6s@")}
    statics = {k: va for k, (va, kind) in table.items() if k.startswith("iw6s@")}
    # Only functions that exist in the original are exported (and tested). Anything else defined in src/
    # is an inline helper from a header; flag it so new names do not slip in unnoticed.
    stray = [e for e in exports if e not in orig and e not in ("_fltused",)]
    # A build whose PDB names each function's source file has the function only when it comes from the same file:
    # the PS4 server's ds/ds_net.cpp NET_Init is not the PC's win32/win_net.cpp NET_Init. Functions the PDB places
    # in a header (inline) are left alone.
    pdb_source = {}
    for r in symbols.read_tsv(ROOT / "analysis" / build / "pdb" / "functions.tsv"):
        pdb_source.setdefault(int(r["va"], 16), []).append((r["name"], r["module_source"], r["line_source"]))
    sources_of = {}
    for r in rows:
        sym, src = r.split("\t")
        sources_of.setdefault(sym, set()).add(src.replace("\\", "/"))
    other_file = set()
    for e in set(stray) | {e for e in exports if e in orig}:
        bn = e[1:].split("@", 1)[0] if e.startswith("?") else e
        vas = [orig[e][0]] if e in orig else [va for k, (va, _) in orig.items()
                                               if (k[1:].split("@", 1)[0] if k.startswith("?") else k) == bn]
        # by address and plain name: identical code folding puts several functions at one address
        known = [(ms, ls) for va in vas for name, ms, ls in pdb_source.get(va, []) if name == bn]
        if known and all(ls.endswith(".cpp") and not ({ms, ls} & sources_of.get(e, set())) for ms, ls in known):
            other_file.add(e)
    if other_file:
        print(f"note: {len(other_file)} function(s) in {build} come from another source file (not exported):",
              ", ".join(sorted(other_file)))
    stray = [e for e in stray if e not in other_file and e not in enhanced_defs]
    exports = list(dict.fromkeys(e for e in exports if (e in orig or e in enhanced_defs) and e not in other_file))
    rows = [r for r in rows if (r.split("\t")[0] in orig or r.split("\t")[0] in enhanced_defs)
            and r.split("\t")[0] not in other_file]
    # A stray symbol whose plain name matches an original function is a prototype mismatch (wrong parameter
    # or return type, constness, calling convention): the function would silently drop out of testing.
    def base_name(sym):
        return sym[1:].split("@", 1)[0] if sym.startswith("?") else sym
    orig_names = {}
    for o in orig:
        orig_names.setdefault(base_name(o), []).append(o)
    # A prototype that records/names.tsv gives some other build (the Store build's DB_LoadXFile has a third
    # parameter the servers' doesn't) is intended, not a mistake.
    named_elsewhere = {r["symbol"] for r in symbols.read_tsv(ROOT / "records" / "names.tsv") if r["build"] != build}
    mismatched = [f"{e}  (original: {', '.join(orig_names[base_name(e)])})" for e in stray
                  if base_name(e) in orig_names and e not in named_elsewhere]
    if mismatched:
        sys.exit("prototype differs from the original's decorated name:\n  " + "\n  ".join(mismatched))
    if stray and reference:
        print("note: defined in src/ but not in the original MAP (not exported):", ", ".join(stray))
    elif stray:
        print(f"note: {len(stray)} function(s) in src/ are not identified in {build} yet (not exported)")
    # Anything the reconstruction uses that this build doesn't have (a build without a MAP knows only what is
    # identified: records/names.tsv and the matcher; code for another build, such as client code against the
    # server) links to a trap: a function to ud2, data to address 0. A test that reaches it fails instead of
    # running the wrong code. Imports (Win32, and the CRT for a build that links it dynamically) go through the
    # exe's import address table.
    slots = import_slots(build, required=not reference)
    # The enhanced build may call Win32 functions the original exe doesn't import: real DLL imports, from
    # tools/recon/lib/*.def (the harness stubs recon.dll's imports like the original's)
    import_libs, dll_imports = [], set()
    if enhanced:
        for d in sorted((ROOT / "tools" / "recon" / "lib").glob("*.def")):
            lib = BUILD / f"{d.stem}.lib"
            run("llvm-dlltool", "-m", "i386:x86-64", "-d", d, "-l", lib)
            import_libs.append(lib)
            names = [l.strip() for l in d.read_text().splitlines()]
            dll_imports |= {n for n in names[names.index("EXPORTS") + 1:] if n and not n.startswith(";")}
    undefined = [u for u in undefined if not (
        (u in dll_imports and u not in slots) or
        (u.startswith("__imp_") and u[6:] in dll_imports))]
    asm = ["\t.text"]
    hybrid = ["symbol\tkind\tva"]
    # The Vulkan renderer runs in the game, not only under the harness: nothing it uses may link to a trap (below).
    renderer = {}
    for o in objs if vulkan else []:
        if "gfx_vk" in o.parts:
            for p in nm(o, "--undefined-only"):
                renderer.setdefault(p[-1], o.stem)
    ref_build = symbols.reference_build()
    # TLS: an original TLS variable sits at its offset in this build's TLS block. A build without a PDB knows the
    # block from its exe and its variables from identifications; a TLS variable it hasn't identified gets the
    # reference build's offset past the end of this build's block, which keeps the link valid without overlapping.
    tls_lo, tls_hi = original_tls_section(build) if reference else exe_tls_section(build)
    ref_lo, ref_hi = original_tls_section(ref_build)
    ref_table = symbols.table(ref_build)
    tls = []
    for u in undefined:
        q = '"' + u + '"'
        if u in slots and not reference:
            # an import of this build is authoritative: a matcher pair for a CRT name (statically linked in the
            # reference) can point at the wrong function in a build that imports it
            orig.pop(u, None)
        if u not in orig and u not in statics:
            if u in slots:
                asm += [f"\t.globl {q}", f"{q}:", f"\tmovabsq ${slots[u]:#x}, %rax", "\tjmpq *(%rax)"]
                hybrid.append(f"{u}\timport\t{slots[u]:09X}")
            elif u in ref_table and ref_lo <= ref_table[u][0] < ref_hi:
                tls.append((tls_hi - tls_lo + ref_table[u][0] - ref_lo, q))  # keeps the link valid; not this build's
                hybrid.append(f"{u}\tunresolved-tls\t")
            elif u in ref_table and ref_table[u][1] == "data" or u.startswith("iw6s@"):
                asm += [f"\t.globl {q}", f"\t.set {q}, 0"]
                hybrid.append(f"{u}\tunresolved-data\t")
            else:
                asm += [f"\t.globl {q}", f"{q}:", "\tud2"]
                hybrid.append(f"{u}\tunresolved-function\t")
            continue
        va, is_func = orig[u] if u in orig else (statics[u], False)
        if tls_lo <= va < tls_hi:
            tls.append((va - tls_lo, q))
            hybrid.append(f"{u}\ttls\t{va:09X}")
            continue
        if is_func:
            asm += [f"\t.globl {q}", f"{q}:", "\tjmpq *0(%rip)", f"\t.quad {va:#x}"]
        else:
            asm += [f"\t.globl {q}", f"\t.set {q}, {va:#x}"]
        hybrid.append(f"{u}\t{'function' if is_func else 'data'}\t{va:09X}")
    if tls:
        asm += ['\t.section .tls$, "dw"', "hybrid_tls_start:"]
        for off, q in sorted(tls):
            asm += [f"\t.skip {off} - (. - hybrid_tls_start)", f"\t.globl {q}", f"{q}:"]
        size = max([tls_hi - tls_lo] + [off + 8 for off, _ in tls])
        asm += [f"\t.skip {size} - (. - hybrid_tls_start)"]
    (BUILD / "hybrid.s").write_text("\n".join(asm) + "\n")
    run("clang", TRIPLE, "-c", BUILD / "hybrid.s", "-o", BUILD / "hybrid.obj")
    (BUILD / "hybrid.tsv").write_text("\n".join(hybrid) + "\n")
    traps = [(h.split("\t")[0], h.split("\t")[1]) for h in hybrid if "\tunresolved" in h]
    traps = [f"{name} ({kind}, used by {renderer[name]}.cpp)" for name, kind in traps if name in renderer]
    if traps:
        sys.exit("the Vulkan renderer uses symbols this build doesn't have (a Win32 function goes in "
                 "tools/recon/lib/*.def):\n  " + "\n  ".join(traps))

    dll = BUILD / "recon.dll"
    run("lld-link", "/dll", *( ["/entry:Iw6OfflineDllMain"] if offline else ["/noentry"] ), "/nodefaultlib", "/base:0x180000000", "/fixed", f"/out:{dll}",
        *(["/force:multiple", f"/map:{BUILD / 'recon.map'}"] if enhanced else []),
        *[f"/export:{e}" for e in exports],  # x64: no leading underscore on C names
        *objs, *env_objs, BUILD / "hybrid.obj", *import_libs, quiet_duplicates=enhanced)
    # the original address each export was resolved to: the build's own record of its resolution, which includes
    # names only a foreign reference identifies (symbols.foreign_names), so tests read addresses from here
    rows = [f"{r}\t{orig[r.split(chr(9))[0]][0]:09X}" if r.split("\t")[0] in orig else f"{r}\t" for r in rows]
    (BUILD / "recon.symbols.tsv").write_text("symbol\tsource\tva\n" + "\n".join(rows) + "\n")
    unresolved = sum(1 for h in hybrid if "\tunresolved" in h)
    if unresolved and reference:
        print(f"note: {unresolved} symbol(s) not in {build} (trap; build/hybrid.tsv):",
              ", ".join(h.split("\t")[0] for h in hybrid if "\tunresolved" in h))
    print(f"{dll}: {len(exports)} functions from {len(sources)} files; "
          f"{len(undefined) - unresolved} symbols resolved to {build}" +
          (f", {unresolved} not identified there yet (trap)" if unresolved else ""))


if __name__ == "__main__":
    main()
