# Builds

The goal is the final retail build: the **Microsoft Store** release (product 9PJH49B6K7DD, Dec 2024),
reportedly without Arxan, multiplayer first. Its files are still being uploaded to R2 (`ghosts/DUMP/`); this
page is updated when they are in. Everything else is reference or supporting material.

## Reference builds: Windows dedicated servers with PDB and MAP

Ghosts' console matches were hosted on Windows x64 servers ("dh_server", dedicated host). There is one build
per console platform, each with its full private PDB and linker MAP. They are PC x64 binaries, unencrypted,
built by the same compiler family as the retail client. They are the source of names, prototypes, types,
source files and line numbers, as CoDMPServer was for BO1.

| Build | PDB name | Linked | Changelist | ProductVersion | sha256 (exe) |
|---|---|---|---|---|---|
| **iw6_ds_ps4** (primary) | iw6mp64_dh_server_orbis.pdb (age 108) | 2014-10-25 | 715098 | 3.15 | 46d92b7e…6d72 |
| iw6_ds_xb3 | iw6mp64_dh_server_durango.pdb (age 42) | 2014-02-22 | 665584 | 3.8 | 3d4781fd…0573 |
| iw6_ds_ps3 | iw6mp64_dh_server_ps3 | 2014-10-27 | 715098 | | e7e8b2bb…6636 |
| iw6_ds_xenon | iw6mp64_dh_server_xenon | 2014-10-27 | 715098 | | 1e6d1e31…3a |

R2 holds each file twice (`iw6_ds.*` and `iw6_ds_<platform>.*`, byte-identical by etag); target.toml uses
`iw6_ds.*`.

Why PS4 is primary: newest changelist (shared with PS3/360, whose hosts ran the same code) and the same
ProductVersion, 3.15, as the final Steam client. The Xbox One host is eight months older; as a second fully
symbolised build it is the ground-truth pair for validating the matcher (match it blind against PS4, score
against its own PDB), as CoDMPServer_s was for BO1.

### What the PS4 server PDB holds (tools/pdb/extract.py)

- 17,504 procedures (S_GPROC32/S_LPROC32), 1,090 of them without a type; 2,437 modules; 97,429 MAP publics;
  ~68k type records; line tables for 14,924 function starts.
- Source root `c:\trees\iw6\code_source\src\` (top-level folders: game, bgame, gfx_d3d, server_mp, qcommon,
  universal, game_mp, database, physics, win32, ui, effectscore, script, vehicle, xanim, ...). Beside it:
  `demonware\`, `libs\`, `speex-1.1.9\`, `common\`, plus Havok Script, NVIDIA and the VC11 CRT.
- VS2012 x64 PDBs carry no per-module primary source file. The extractor derives it from the module's own
  functions' line tables (the source with the object's stem, else the most common one).
- **Identical code folding** (/OPT:ICF) is on: tiny functions with identical bodies share one address, so a
  function's line-table entry can belong to a different function (e.g. `SV_GetMigrationDefaultFlags` carries
  `gfx_d3d/r_dvars.cpp`). The module is the reliable source attribution.
- **All types as C++** in `pdb/types.h` (resymc): ~10,800 types with field offsets and sizes, including the ones
  Ghidra's PDB loader struggles with (`bgs_t`, 0x55700 bytes, takes Ghidra ~57 min per pass and ends in "exceeded
  maximum allowed depth"). Only 4 fail (`pdb/types-errors.txt`): the SDK enum `D3D11_MESSAGE_ID` and three unnamed
  types. This is the type reference for reconstruction; Ghidra's `types.h` is secondary.
- `pdb/locals.tsv` is empty for now: x64 locals are RSP-relative after the prologue and need the frame size
  from the unwind data to become Ghidra stack offsets. Ghidra's own PDB analyzer applies them meanwhile.

### Ghidra pipeline on the PS4 server (first x64 run)

- Analysis with the PDB applied: **2 h 36 min** (13 GB heap). Almost all of it is Ghidra rebuilding a few deep
  PDB structs (`bgs_t` alone ~57 min per pass, ending in "exceeded maximum allowed depth"); the analyze step
  allows 330 min. `pdb/types.h` (resymc) has those types complete regardless.
- **17,913 functions**, 15,951 with their PDB name; **17,884 decompiled, 0 failures** (the other 29 are thunks),
  in six shards of about a minute and a half each.
- Call graph 77,981 edges, 18,392 strings, 75,860 other symbols; pseudocode and disassembly grouped into
  1,576 original source files (`analysis/iw6_ds_ps4/pseudocode/<source path>.c`); saved Ghidra project committed.
- Spot check: `AngleNormalize360` pseudocode agrees with the reconstruction in `src/universal/com_math.cpp`.

### Compared with BO1's servers

These are **ship builds** (config `ServerDH_ORBIS_Ship`): optimized, unlike BO1's effectively unoptimized
server builds. So byte-matching the reference is not realistic either; behavioural equivalence is the bar
throughout. The reference and the retail client should still be much closer in code generation than on BO1.

## Reference builds: Xbox 360 clients with full PDBs (Sep 2013)

The multiplayer and singleplayer Xbox 360 clients from a devkit dump labelled 2013-09-09, linked on Sep 8 2013,
two months before release. In R2 under `ghosts/exes/[X360] Call of Duty Ghosts [2013-09-09] (PE+MAP+PDB)/`, which
also holds the "fast server" and demo builds and the default launch images (not yet used).

| Build | File | Linked (UTC) | PDB GUID | Functions (PDB) | MAP publics | Modules |
|---|---|---|---|---|---|---|
| **x360_mp_0909** | 2-iw6mp | 2013-09-08 15:24:33 | 1477943A-2F6C-43EE-A4B7-D29F133331BC | 39,718 | 129,325 | 2,142 |
| x360_sp_0909 | 1-iw6sp | 2013-09-08 15:24:52 | BA954CC0-A098-4B43-A4C2-BE686AF0CB94 | 36,070 | 116,995 | 1,993 |

- **What they are.** IW's "Test" configuration (optimized, asserts kept), built by the Jenkins job
  `iw6_validate_code` (`E:\Jenkins\workspace\iw6_validate_code\iw6\code_source\src`) with the November 2012 XDK.
  PowerPC (Xenon, big-endian, PE machine 0x1F2) at 0x82000000. `exe` is the plain PE image (`.pe`); the packaged
  XEX2 beside it is not needed.
- **Full private PDBs**: not stripped, about 100,000 type records and 17,500 structs with sizes, globals, statics
  and line tables. One type each that resymc cannot rebuild (types-errors.txt).
- **Why they matter: they cover the client.** The server PDBs only hold what a dedicated server links. Functions
  per source folder, MP client against the PS4 server:

  | Folder | x360_mp_0909 | iw6_ds_ps4 |
  |---|---|---|
  | client_mp | 1,413 | 72 |
  | cgame / cgame_mp | 1,248 / 751 | 102 / 51 |
  | ui / LUI | 1,334 / 1,153 | 373 / 0 |
  | snd, snd.cpp | 367, 304 | 6, 30 |
  | EffectsCore | 1,098 | 0 |
  | gfx_d3d | 3,149 | 1,080 |

  Client structs are defined in full: `clientActive_t` (56,448 bytes), `cgs_t`, `UiContext`, `LUIElement`,
  `snd_local_t`, `GfxBackEndData`, `GfxCmdBufState` and the rest.
- **Limits.** Different CPU, so never compared by code: they give names, prototypes, source files and types, carried
  to the Store build by content-based matching (strings, constants, call graph). Two months before release and
  360-specific, so every layout taken from them is still checked against the Store exe. The renderer below the
  draw-list level is the 360's Direct3D 9 variant, not the PC's D3D11; platform folders (`xenon`) don't apply.
- **Ghidra.** The PE loader has no language for machine 0x1F2, so target.toml names one
  (`ghidra_language = "PowerPC:BE:64:A2ALT-32addr"`). Two things Ghidra can't do here, and what replaces them:
  - Its PDB importer stops on an Xbox GPU register struct (`ArrayIndexOutOfBoundsException` in
    `DefaultCompositeMember.isGoodAlignment`, on big-endian bitfields) and drops the whole PDB.
  - It has no exception-directory (.pdata) support for PowerPC, which is where it normally gets function bounds.
  - Its "Non-Returning Functions - Discovered" analyzer misreads PowerPC returns. It marked 38 functions no-return,
    among them `__savegprlr` and its entry points (the register-save chain nearly every prologue calls: each
    entry falls through to the next before the shared `blr`), `sprintf`, `Vec3Cross` and `MatrixTransformVector`
    (whose returns sit past undecodable VMX128 code). Its flow repair then cleared the code after every call to
    them: in the MP client 2,995 seeded functions lost their bodies and were deleted, and 12,555 more were cut
    below 90% of their PDB size.
  So these builds run with `ghidra_pdb = false` (and the PDB withheld from the import folder, where Ghidra would
  find it by GUID and load it anyway), `ghidra_seed_functions = true` (tools/ghidra/SeedFunctions.java creates
  and names every PDB function from analysis/<build>/pdb/functions.tsv before analysis) and
  `ghidra_disable_analyzers = ["Non-Returning Functions - Discovered"]`; the known no-return names (exit, abort,
  longjmp...) still apply. Types come from analysis/<build>/pdb/types.h (resymc), not Ghidra. Without seeding, a
  first run found 22,199 of the SP client's 36,070 functions, unnamed.
  Stock Ghidra does not decode the Xenon-only VMX128 instructions, so functions using them disassemble only partly.
- `locals.tsv` is empty for these builds, as for the x64 servers: tools/pdb/extract.py reads only 32-bit x86
  frame records.

## Related builds (no symbols): Steam exes from Plutonium's set

| Build | Linked | Notes | sha256 |
|---|---|---|---|
| iw6mp64_ship | 2018-04-25 | final Steam MP, ProductVersion 3.15; valid Activision Authenticode signature (digest recomputed and matched), so unmodified | 5a6a109b…1518 |
| iw6sp64_ship | 2015-02-10 | Steam SP, older tree `c:\trees\iw6`; unsigned, checksum zeroed, no `.reloc`: modified after release | 0134cbdc…50f5dd |

Both are Arxan-protected: `.text` is encrypted on disk (every 64 KB block at entropy 7.66 to 8.00) and the
entry stub decrypts it at startup. `tools/unpack/arxan.py` reproduces that (docs/arxan.md). They are the builds
iw6x-client and iw6-mod target (DWORD at 0x140001337: MP 0xDB0A33E7, SP 0xA6D147E7), so those projects' named
addresses apply to them directly (docs/prior-art.md).

Compiler (Rich headers): VS2012 linker 11.0; the MP client's objects mostly cl 17.00.61030 (Update 4), the
servers' and SP client's 17.00.60315 (Update 2).
