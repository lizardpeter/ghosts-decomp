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

The first run (October) was not fully blind: Ghidra finds a PDB by its GUID in the import folder and loads it on
its own, so `iw6_ds_xb3` got its PDB's names and function bounds anyway. The pipeline now moves the PDB out of the
import folder for `ghidra_pdb = false` builds, and the build was re-analysed (Ghidra alone found 15,635 of the PDB's
16,190 functions). The leak had made almost no difference:

| method | correct | wrong | precision |
|---|---:|---:|---:|
| string | 1,402 | 3 | 99.8% |
| constant | 69 | 0 | 100% |
| named | 155 | 0 | 100% |
| callee | 5,075 | 1 | 100.0% |
| caller | 4,927 | 5 | 99.9% |
| **all** | **11,628** | **9** | **99.9%** |

Coverage: 11,637 of 17,470 functions (66.6%); with the PDB leaked it was 11,917 of 18,093 (65.9%) at the same
99.9%. (BO1, same method: 97.6% precision, 32.6% coverage.) Both are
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

**Measured against hand identifications.** `records/names.tsv` holds the Store functions identified by hand, many
confirmed by differential tests; they are a ground truth the estimates above lacked. Before they were used as
anchors, the PS4 server's Store pairs agreed with them on 134 of 160 (83.8%: string 8/9, callee 51/60, caller
75/91), and the 360 MP client's on 39 of 50 (78%). The structural checks that hold on the server pair let through
wrong propagations on the Store build (one: `Load_MenuList` named a function the zone-loader tests show to be
`Load_GfxImage`).

So the matcher now starts from those records (method `record`): a named Store function anchors matching when the
reference has exactly one function of that name, and propagation runs from the anchors too. Scored on held-out
records (anchor on half by address hash, score on the other half, both ways):

| reference | correct | string | callee, matched-neighbour signature | callee, only unmatched | caller, signature | caller, only unmatched |
|---|---:|---:|---:|---:|---:|---:|
| PS4 server | 323/363 (89%) | 8/9 | 83/89 (93%) | 87/106 (82%) | 78/83 (94%) | 67/76 (88%) |
| 360 MP client | 140/182 (77%) | 9/11 | 45/49 (92%) | 38/58 (66%) | 14/21 (67%) | 33/42 (79%) |

The weak rule ("the only unmatched callee/caller") is where the errors are, and more so from the 360 client, whose
inlining differs most. Treat callee/caller pairs as leads until something else confirms them.

Anything a test relies on must have its identity in records/names.tsv, not only in the matcher's output, which
any change to the matcher regenerates: re-running it with anchors moved `Sys_LoadingKeepAlive`'s name off its tested
address, and dropped `Omnvar_GetDef` and seven other functions the jump tests fake, so the suite could not even
start, and lost three passing tests (`Vec3RotateTranspose`, `VectorAngleMultiply`, `YawVectors`). Recorded there
now: the 43 Store functions whose differential tests pass but whose identity came only from the matcher (method
`differential-test`; 19 of them recorded `matches`), and the 128 functions the Store tests fake or observe by name with the
same gap (method `test-dependency`; a fake at the wrong address would leave the original calling real code and the
test failing).

tools/build_recon.py writes each export's original address into build/<id>/recon.symbols.tsv and
tests/differential/run.py takes addresses from there, so the tests use exactly the resolution the link used,
including names only a foreign reference supplies (below).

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

Decorated names: the 360's are 32-bit MSVC manglings (no `__ptr64` qualifiers, 32-bit `size_t`), so
tools/symbols.py never makes them symbols of an x64 build. `symbols.foreign_names` resolves the x64 symbols a link
asks for instead: each is demangled and compared with the demangled 360 names, exactly or with 32- and 64-bit
integers equated, and resolves only when the 360 client has exactly one function of that signature. On the
11,728 functions the MP client shares with the PS4 server the signatures agree that way for 96.4% (93.2% exactly;
the rest changed parameters before release and stay unresolved). Tested on 199 Store functions only the 360 match
names, with x64 names from the PS4 MAP: 185 resolved, all to the right address. C names are the same on both.

## Additional review candidates from metadata

`tools/match/candidates.py` reads the checked-in tables. It needs Python 3.11+ and no game files.
Run it from the repository root. The summary goes to stderr. The optional TSV on stdout is
for review only. It does not feed the matcher, graph, build, tests or status.

```sh
mkdir -p .work
python3 tools/match/candidates.py iw6_ds_ps4 iw6_ds_xb3 --summary-only
python3 tools/match/candidates.py x360_mp_0909 x360_sp_0909 --summary-only
python3 tools/match/candidates.py iw6_ds_ps4 iw6mp64_MSStore_ship > .work/mp-candidates.tsv
python3 tools/match/candidates.py iw6_ds_ps4 iw6sp64_MSStore_ship > .work/sp-candidates.tsv
python3 -m unittest discover -s tests -p 'test_matching*.py'
```

### Exact shapes

The discovery pass reads just `ghidra/functions.tsv` and `ghidra/callgraph.tsv`, ignoring names,
signatures and symbol sources. It excludes thunks, empty bodies, recursion and unresolved edges.
A function's *shape* is its byte size and instruction count. Call sites use the offset within the
caller and the edge kind (call or tail call). Moving or reordering whole functions has no effect.

| Key | Required agreement in addition to the function's shape |
|---|---|
| `bytes` | Identical body digest, at least eight instructions |
| `sites` | All outgoing sites, at least two sites or one in a body of at least 20 instructions |
| `callees` | All outgoing sites with callee shapes, at least five instructions |
| `callers` | All incoming sites with caller shapes |
| `caller-site` | One site in a caller with the same shape and complete outgoing site layout |

Each key must occur exactly once in each build. If different keys disagree at either endpoint,
all competing pairs are discarded. Confidence is a review aid, low for one rule and medium for
several. These rules share evidence and their votes are correlated. No probabilities are implied.

Only after discovery does the script read the existing per-reference pairs, merged table,
records and symbol names. The queue excludes occupied endpoints, already authored or library
functions, names already taken elsewhere and functions lacking a unique reference name.
A body can have a unique name and still have several aliases due to identical code folding.
The queue also excludes reference addresses with multiple distinct names in either the MAP
or the PDB, even when those aliases might describe the same logical operation. A single
decorated MAP name plus a single PDB display name is ordinary.
The summary scores pairs against all MAP/PDB aliases, using authored function names and
symbols for target addresses without symbols. Comparisons trim surrounding whitespace and
preserve case, namespaces and exact type and pointer spellings. This can miss agreement across
ABIs. A shared alias counts as agreement only if unique to one address
in each build. Shared names that fail this test are ambiguous. Missing names are unknown.
The tested subset overlaps the other rows. It uses the target's `matches` and `integrated`
statuses and does not claim that a new pair passed a differential test.

| Reference → target | Eligible targets | Raw pairs | Unique agreement | Ambiguous | Disagree | Unknown | Review queue |
|---|---:|---:|---:|---:|---:|---:|---:|
| PS4 → Xbox One server | 17,470 | 13,941 | 13,914 | 25 | 2 | 0 | 2,836 |
| 360 MP → 360 SP | 34,669 | 18,876 | 18,666 | 68 | 96 | 46 | 18,715 |
| PS4 server → Store MP | 23,249 | 1,877 | 152 | 0 | 0 | 1,725 | 507 |
| PS4 server → Store SP | 18,812 | 1,233 | 0 | 0 | 0 | 1,233 | 907 |

The Xbox One server is the blind target. Its queue adds 2,836 pairs beyond the 11,637 already
in `match/iw6_ds_ps4.tsv`. All 2,836 share unique symbols. Before the multi-name filter, the
queue had 56 more pairs, one wrong. Two classes had byte-identical deleting destructors.
That filter was added during review, so these figures describe the development data.
The two 360 clients provide another check across different modes with private symbols. Ghidra
used PDB function bounds on those builds, so this comparison is less independent.

On Store MP, 137 of the 152 named agreements were already paired by this reference and 15 were
in authored records outside its pairs. Of 81 predictions on tested functions, 79 agree and two
lack named ground truth. Records overlap with earlier matcher work and cover a selected subset.
The 507 MP and 907 SP queue entries all lack independent target names. The server precision
cannot be assumed for them. In particular, identical wrappers can implement different operations.

### Call graph beyond the exact shapes

`--neighbors` freezes the exact pairs as anchors for one pass. Each remaining function is
indexed by the total number of incoming sites and a multiset of (direction, call or tail call,
anchored neighbor). The matcher ignores local instruction position and edge order while
retaining repeated calls. The index includes the anchors themselves when rejecting duplicate
keys. It drops other unanchored outgoing edges because inlining can change their count.

Three distinct anchored neighbors are required. Two suffice only with an anchored caller and
callee, identical shape and the same outgoing count. Size and instruction count must each
stay within a factor of 1.25. No graph guess becomes another anchor.

```sh
python3 tools/match/candidates.py iw6_ds_ps4 iw6_ds_xb3 --neighbors --summary-only
python3 tools/match/candidates.py x360_mp_0909 x360_sp_0909 --neighbors --summary-only
python3 tools/match/candidates.py iw6_ds_ps4 iw6mp64_MSStore_ship --neighbors > .work/mp-neighbors.tsv
python3 tools/match/candidates.py iw6_ds_ps4 iw6sp64_MSStore_ship --neighbors > .work/sp-neighbors.tsv
```

| Reference → target | Anchors | Additional pairs | Unique agreement | Ambiguous | Disagree | Unknown | Review queue |
|---|---:|---:|---:|---:|---:|---:|---:|
| PS4 → Xbox One server | 13,941 | 331 | 331 | 0 | 0 | 0 | 69 |
| 360 MP → 360 SP | 18,876 | 812 | 805 | 1 | 4 | 2 | 809 |
| PS4 server → Store MP | 1,877 | 332 | 9 | 0 | 0 | 323 | 27 |
| PS4 server → Store SP | 1,233 | 146 | 0 | 0 | 0 | 146 | 104 |

These measurements informed the thresholds. On Store MP, six graph pairs conflict at one
or both endpoints with the PS4 matcher. At `1404C56A0`, eight anchored neighbors agree
with `records/names.tsv` on `SV_ServerThread`. The original matcher's only-unmatched-caller
rule had supplied `Com_ServerPacketEvent`. Authored names retain priority. Conflicts never
enter the review queue.

### Comparing different instruction sets

`--via` first matches a reference of the target's architecture to the target by exact shapes.
An anchor transfers to the other reference only when a MAP or PDB alias is unique on both
references, its unique aliases agree in both directions and neither source address has
multiple MAP or PDB names. Uniqueness is checked before filtering thunks. This compares
**reference** symbols only. The target's labels are still held back for scoring.

The graph pass now requires at least three anchored neighbors, even on identical shapes.
It allows a factor of 2.5 in size and instruction count for the different architectures.
Pairs already supplied by the same-architecture shape pass are excluded. Earlier graph
proposals are scored for comparison and kept out of the cross-architecture queue.

```sh
python3 tools/match/candidates.py x360_mp_0909 iw6_ds_xb3 --via iw6_ds_ps4 --summary-only
python3 tools/match/candidates.py x360_sp_0909 iw6_ds_xb3 --via iw6_ds_ps4 --summary-only
python3 tools/match/candidates.py x360_mp_0909 iw6mp64_MSStore_ship --via iw6_ds_ps4 > .work/mp-via.tsv
python3 tools/match/candidates.py x360_sp_0909 iw6sp64_MSStore_ship --via iw6_ds_ps4 > .work/sp-via.tsv
```

| Reference → target via PS4 server | Projected anchors | Pairs | Unique agreement | Disagree | Unknown | Review queue |
|---|---:|---:|---:|---:|---:|---:|
| 360 MP → Xbox One server | 9,642 | 38 | 38 | 0 | 0 | 3 |
| 360 SP → Xbox One server | 7,834 | 19 | 18 | 1 | 0 | 3 |
| 360 MP → Store MP | 1,579 | 223 | 4 | 0 | 219 | 15 |
| 360 SP → Store SP | 958 | 130 | 0 | 0 | 130 | 43 |

The 360 SP → Xbox One server comparison was held out during graph threshold selection. It
was rerun after the multi-name filter excluded one previously correct prediction. Its one
disagreement had four anchored neighbors but paired two different file loaders. The samples
are small and the server comparisons overlap. All Store leads from this pass remain unverified.

### Consolidated Store review queues

To reproduce the combined queues, including reviewed MP names as another source for SP, run:

```sh
mkdir -p .work
python3 tools/match/store_queue.py iw6mp64_MSStore_ship > .work/store-mp.tsv
python3 tools/match/store_queue.py iw6sp64_MSStore_ship > .work/store-sp.tsv
```

The Store builds share a compiler and much of their code. Matching MP to SP by metadata
alone gives 10,688 exact shapes and 592 more pairs from their anchored edges. Only then
does the script look up MP records. Transfer requires a unique authored name on an MP
function marked `matches` or `integrated` and outside `records/library.tsv`. No generated
MP identity is used as a label. A source test says nothing about whether the SP function
has passed that test.

Of 45 eligible transfers overlapping the earlier 360 → SP matches, 42 share a unique
name and three disagree. None of these 45 goes into the queue. This is a consistency
check against another prediction, with no SP symbol ground truth. Of the transfers that
overlap other queued SP leads, 66 agree, recorded as additional evidence in the same row.
Disputed aliases and names already used elsewhere are suppressed across references.

| Target | PS4 server | 360 client | Tested MP source | Total | Medium | Low |
|---|---:|---:|---:|---:|---:|---:|
| Store MP | 534 | 15 | — | 549 | 128 | 421 |
| Store SP | 1,010 | 43 | 464 | 1,517 | 628 | 889 |

Rows are sorted by target address. Each has the candidate name, source, reference build
and address, methods, confidence and evidence. All 2,066 target identities await review.
None is counted in `STATUS.md`.

### Blind test on the Store pair

The production queue excludes library routines. `tools/match/store_holdout.py` scores the raw
MP to SP matcher **before** those exclusions. It searches every eligible function in both
graphs, including unlabelled distractors. As in `store_queue.py`, the only anchors are the
matcher’s own exact predictions. No library, name, source path, candidate list or earlier
match restricts the search. There is no training step.

The prediction-only command was committed at `5e4d33b1d075` before scoring. It writes every
selected pair and every unmatched endpoint. Freeze both the ordinary run and a control
that removes body digests before either pass. `--check-manifest` requires byte-for-byte
reproduction before it opens the labels.

```sh
mkdir -p .work
python3 tools/match/store_holdout.py --predictions > .work/store-predictions.tsv
python3 tools/match/store_holdout.py --predictions --without-bytes > .work/store-nobytes.tsv
sha256sum .work/store-predictions.tsv .work/store-nobytes.tsv
```

The original Linux manifests have these SHA-256 digests, so changes to the search or input
graph can be detected even if a fresh manifest has replaced the local one.

| Manifest | SHA-256 |
|---|---|
| `store-predictions.tsv` | `cb4fb6624c2ef027e17509703d5341a33cbf7fbcd8f165d5f8df401dfc90f0a6` |
| `store-nobytes.tsv` | `c9b42d5ea2415cfe7224e63b761002f1f0be2ede307e788afbf8f0cae4a6fc82` |

Generate current scores and the individual decisions. The test inventory grows separately
from the matcher, so the commands compute denominators from the checkout.

```sh
python3 tools/match/store_holdout.py --check-manifest .work/store-predictions.tsv
python3 tools/match/store_holdout.py --without-bytes --check-manifest .work/store-nobytes.tsv
python3 tools/match/store_holdout.py --details --check-manifest .work/store-predictions.tsv > .work/store-heldout.tsv
git show 5e4d33b1d075:records/library_tests.tsv > .work/labels-before.tsv
python3 tools/match/store_holdout.py --new-since .work/labels-before.tsv --check-manifest .work/store-predictions.tsv
```

To compare both frozen manifests on a single snapshot of the labels, use the three
inputs created above. The combined summary includes the newly sampled subset. In the
combined details, `new_sample` marks those cases without repeating the rows.

```sh
python3 tools/match/store_holdout.py --compare .work > .work/store-holdout-summary.tsv
python3 tools/match/store_holdout.py --compare .work --details > .work/store-holdout-details.tsv
```

| Cohort | Evidence and scope |
|---|---|
| `sample` | Same library, suite, source and function in both builds in `records/library_tests.tsv`. The [upstream comparisons](external-libraries.md) test sampled behavior. |
| `sample-new` | Subset of `sample` with neither the library/name nor either endpoint in the earlier inventory. This measures newly tested cases against already frozen predictions. |
| `trace` | Same library, source and name from reviewed source traces. The trace pipeline also checks cross-build counts and edges, which biases this sample toward structural agreement. |
| `handler` | Same source file, source line, API and exception type in the two catch tables. Repeated wrapper shapes test whether the matcher abstains. |

Only unique pairs are scored. One-sided labels and ambiguous keys or addresses are reported
separately. The same pair is queried from each side. Do not pool the directions or add
`sample-new` to `sample`. A selection outside the labelled pool is still wrong if a known
counterpart exists. Precision is correct selections divided by selections. Coverage counts
all selections divided by pairs. An abstention lowers coverage and contributes no evidence
about precision. A missing entry in the graph still appears in the denominator.

In the per-pair table, `shared_keys` counts exact fingerprints shared by the expected pair.
`unique_keys` requires a single occurrence in each complete inventory. A shared key can
repeat on one owner or occur across multiple owners. The `best_*_hits` and `best_*_owners`
columns describe the key minimizing the product of the two occurrence counts. These are
diagnostics only. They never break a tie. A `collision` means every shared key repeats.
A `contested` pair has a unique key but another vote blocks its direct selection. The graph
pass can resolve pairs without direct evidence, so the report counts graph picks separately.

These labels are selected, often related routines. Some were found through exact body
comparisons. The digest-free control checks reliance on that signal during discovery but
cannot remove selection bias. No result verifies unrelated Store leads, promotes a name or
changes a function's status.

## Next

- Fuzzy structural matching for the rest (instruction n-grams, constant sets, CFG shape), scored the same way.
- Record inlined server functions as inlined into their Store callers rather than unmatched.
- Bring in the client-side names (Xbox 360 prototype MAP, community address maps via the Steam build).
