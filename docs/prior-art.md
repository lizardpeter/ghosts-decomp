# Prior art and symbol sources

What exists for IW6 outside this repo, and what it is worth to us. Surveyed 2026-10 (see git history);
re-check before relying on availability.

## No decomp exists

No Hex-Rays-style reimplementation (like KisakBlack for BO1 or KisakCOD for CoD4) exists for IW6, nor for
IW5, S1, H1 or IW7. The community work on Ghosts is runtime clients that hook the retail exe.

## Hook clients

| Project | License | Targets | Contents |
|---|---|---|---|
| AlterWare **iw6-mod** (git.alterware.dev/alterware/iw6-mod) | GPL-3.0 | Steam `iw6mp64_ship.exe` / `iw6sp64_ship.exe`; identifies them by the DWORD at 0x140001337 (`0xDB0A33E7`, `0xA6D147E7`) | `symbols.hpp`: 258 named functions/variables with MP and SP addresses; ~990 hard-coded addresses in total; `structs.hpp`: ~218 struct/enum definitions, few size checks. Hooks and helpers, not decompiled game code. |
| XLabs **iw6x-client** (taken down; archive.org snapshot, forks incl. lizardpeter/iw6x-client) | GPL-3.0 (to confirm from the source) | Same Steam builds | Predecessor of iw6-mod; same kind of data. |

**Our targets are exactly these builds:** `iw6mp64_ship` has 0xDB0A33E7 and `iw6sp64_ship` has 0xA6D147E7 at
0x140001337. iw6-mod's addresses therefore apply to our analysis without any matching step.

How we use it: names and addresses are facts, and enter `records/` as identifications with method
`iw6-mod symbols.hpp` and that evidence, to be checked against our own analysis (strings, call graph).
Its *code* is not imported: that would make this repo GPL-3.0, which is the user's decision.

Arxan: these clients patch at runtime and let the stub decrypt `.text` first; they do not publish a
decrypted exe. We decrypt by emulation instead (`docs/arxan.md`).

## Symbol builds

- **Xbox 360 clients, Sep 2013, with full private PDBs** (in use: builds `x360_mp_0909`, `x360_sp_0909`, see
  docs/retail-builds.md). A devkit dump labelled 2013-09-09 carries every exe with its PDB and MAP: the MP and
  SP clients, two "fast server" builds, two demo builds and the default launch images.
- **Xbox 360 prototypes with linker MAPs.** The May 9 2013 (build 507466) and May 21 2013 (build 515054)
  prototypes on archive.org contain `1-iw6sp.exe` with **`1-iw6sp.map`** (35,899 named functions in the May 9
  MAP). Superseded by the September PDBs above, which are later and carry types.
- Other 360 prototypes (Jul 19, Aug 29, Sep 2 2013, Sep 23 MP beta): symbol status unknown.
- No PC PDB or MAP is known publicly. (The user mentioned a PC server build with EXE and MAP; R2 key
  pending.) Ghosts has no separate dedicated-server exe; servers ran `iw6mp64_ship.exe`.

## Microsoft Store build

"Call of Duty: Ghosts (Windows)" (Store product 9PJH49B6K7DD) was released on 2024-12-16 with other older
CoD titles on the Xbox app. Whether it is Arxan-free and which code it carries is not public; the user is
uploading a copy (reportedly without Arxan). To check when it arrives: PE timestamp, PDB path/GUID, Rich
header (compiler), and how much code it shares with the 2018 Steam build.

## Engine relatives

Ghosts descends from IW5 (MW3), which descends from IW4/IW3. KisakCOD (CoD4) and KisakBlack (BO1), both
GPL-3.0, are structural models and name sources for shared engine code, not code to import.
