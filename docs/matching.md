# Matching the Store build to the reference

`tools/match/match.py <reference> <target>` gives target functions the identity of reference functions, with
method, confidence and evidence per pair, into `analysis/<target>/match/functions.tsv`. Content only, never
position (the Store build is LTCG-optimised and reordered).

## Stages (x64)

1. **string**: a string referenced by exactly one function in each build. x64 code reaches data RIP-relatively,
   so every function is disassembled and `[rip+disp]` operands are resolved (BO1's x86 matcher scanned for
   absolute addresses instead).
2. **constant**: at least two distinctive immediates, each unique to one function on both sides.
3. **named**: a string tied to exactly one function by a registration (a string and a function address loaded for
   the same call, `Cmd_AddCommand("name", Func)`) or by a `{name, ..., function}` data-table entry.
4. **callee / caller**: call-graph propagation from matched pairs, with structural checks (shared strings, size
   ratio, callee count).

## Validation on ground truth: Xbox One server vs PS4 server

The Xbox One server was analysed **blind** (Ghidra without its PDB, `ghidra_pdb = false`) and matched against the
PS4 server, then scored against its own PDB/MAP names (`tools/match/validate.py`; folded functions count as
correct when their name sets intersect).

**That analysis was not fully blind.** Ghidra finds a PDB by its GUID in the import folder and loads it on its own,
so the October run of `iw6_ds_xb3` applied its PDB anyway (17,583 of its 18,152 functions carry PDB names). The
matcher reads no names from the target side, so the names did not leak into matching; the PDB's function bounds
did, and the Store build has no such bounds, so the precision below is somewhat optimistic. The pipeline now moves
the PDB out of the import folder for `ghidra_pdb = false` builds; the table below stands until `iw6_ds_xb3` is
re-analysed and re-scored.

| method | correct | wrong | precision |
|---|---:|---:|---:|
| string | 1,407 | 3 | 99.8% |
| constant | 70 | 0 | 100% |
| named | 189 | 0 | 100% |
| callee | 5,200 | 1 | 100.0% |
| caller | 5,043 | 4 | 99.9% |
| **all** | **11,909** | **8** | **99.9%** |

Coverage: 11,917 of 18,093 functions (65.9%). (BO1, same method: 97.6% precision, 32.6% coverage.) Both are
VS2012 server builds, so this is the easy case; the Store build is harder.

## Store build (iw6mp64_MSStore_ship) against the PS4 server

**5,467 of 23,249 Store functions matched (23.5%)**: string 801, constant 29, named 120, callee 2,147, caller
2,370. That is about 31% of the server's functions.

There is no ground truth for the Store build, so precision is estimated two ways:

- **Call-graph consistency** (the share of a matched function's matched callees that are callees of its server
  counterpart): 90.8% overall (string 87.2%, named 87.4%, constant 83.7%, callee 91.3%, caller 92.2%). On the
  Xbox One pair the same measure reads 99.9%, equal to the true precision there. On the Store build, inlining under
  LTCG adds and removes call edges, so a lower figure is expected even for correct pairs (BO1 retail: 88 to 91%,
  confirmed correct by manual review).
- **Manual review** of 6 random propagated matches against the server pseudocode (`SV_BotCanTargetSentient`,
  `G_GetPlayerViewOrigin`, `Dvar_RegisterFloat`, `BG_GetPlayerEyePosition`, `BG_GetPlayerDamage`, a DemonWare
  `bdHashMap::next`): all 6 consistent (parameter counts and types, structure, and the matched callees agree).

Why coverage is lower than on the server pair: the Store build is a client (renderer, UI, Lua/LUI and client game
code the server lacks), compiled by VS2019 with LTCG (more inlining, different code shape), and the server
registers few named commands (315 against the client's 1,144).

## Several references, and the Xbox 360 clients (PowerPC)

Each run writes `analysis/<target>/match/<reference>.tsv`; `match/functions.tsv` merges them in target.toml order.
A target function keeps the first reference's pair, so the PS4 server's 5,467 Store pairs are unchanged (checked
byte for byte), and a later reference only fills functions nothing earlier matched. Where two references name the
same target function differently, both are listed in `match/conflicts.tsv`.

The Xbox 360 clients (`x360_mp_0909`, `x360_sp_0909`, docs/retail-builds.md) cover the client code no server has.
They are PowerPC, so the scan differs (`Build._scan_ppc`): addresses and 32-bit constants are built from
`lis` plus `addi`/`ori` or a load/store displacement, tracked per register through each function and cleared by
calls; data tables hold 32-bit big-endian pointers. Floats are loaded from memory there but are often immediates on
x64, so constants contribute little across the two.

**Inlining.** The 360 clients are IW's "Test" configuration, which keeps small helpers out of line that the final
builds inline. A string unique to such a helper on the 360 then belongs to its caller in the Store build:
`mp/cac/camos.csv` is `BG_Customization_RegisterCamos` on the 360 but is inlined into `BG_Customization_Init` on
the PS4 server and the Store build. Across architectures the matcher therefore refuses a pair whose target is more
than 2.5 times the reference's size, whatever the method.

Measured with the corrected Ghidra run (all but 3 PDB functions kept, docs/retail-builds.md):

| | MP: Store MP ← x360_mp_0909 | SP: Store SP ← x360_sp_0909 |
|---|---:|---:|
| pairs | 3,494 of 23,249 (string 860, named 703, callee 994, caller 930, constant 7) | 2,614 of 18,812 (string 739, named 451, callee 749, caller 671, constant 4) |
| new beyond the PS4 server | 1,936 (LUI 695, client_mp 263, social 145, cgame 134, cgame_mp 87, ui 79) | all: no other SP reference |
| merged match/functions.tsv | 7,403 (5,467 PS4 + 1,936 360), 122 conflicts | 2,614 |

Where both references matched the same Store MP function they agree on 1,436 of 1,545 (92.9%): string 469/484,
named 80/88, callee 446/486, caller 436/482. The disagreements are mostly the inlining case above, or a 360
helper's name against its caller's; the merge keeps the PS4 server's name for them, and refuses a 360 name the PS4
server already gave to another function. The 360 clients have no blind run, so their precision on functions only
they cover is estimated from this overlap.

Decorated names: tools/symbols.py takes a matched function's decorated name from the reference MAP, and the 360's
are 32-bit MSVC manglings (no `__ptr64` `E` qualifiers), so a C++ function with pointer parameters matched only
through a 360 client gets a symbol the x64 reconstruction will not ask for. C names are the same on both.

## Next

- Fuzzy structural matching for the rest (instruction n-grams, constant sets, CFG shape), scored the same way.
- Record inlined server functions as inlined into their Store callers rather than unmatched.
- Bring in the client-side names (Xbox 360 prototype MAP, community address maps via the Steam build).
