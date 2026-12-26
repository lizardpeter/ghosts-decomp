# Black Ops 2's engine enhancements in Ghosts

Which of the Black Ops 2 project's fixes for timing, networking pace, the renderer's front end, limits, speed and voice
apply to Ghosts' Store build, and what became of each. "BO2" ids are rows of that project's `records/patches.tsv`; the
ids in bold are rows of ours. Addresses are the Store build's.

Nothing here is in a package table yet. Functions that have to be installed together are named in their row of
`records/patches.tsv`.

## Timing

| BO2 | What it fixed | Ghosts' functions | State |
|---|---|---|---|
| P0096 | weapon delays rounded up to a whole frame | PM_Weapon_WeaponTimeAdjust 140284D50, PmoveSingle 140273A90 | **P0090**. With 5 ms commands (P0016) a delay still ended up to 4 ms late, and perks that shorten a time lost the fraction of every step |
| P0097 | recoil by frame rate | | already P0014, P0015, P0027 |
| P0088 | melee charge lost between frames | AimAssist_UpdateMouseInput 140178B60 | not needed: it copies the charge to its output before anything can be skipped |

## Network pace

| BO2 | What it fixed | Ghosts' functions | State |
|---|---|---|---|
| P0036 | "connection interrupted" at high frame rates | | not needed: the Store build has no such display (the Xbox 360 client had) |
| P0058 | packets by the frame, not the clock | CL_SendCmd 14030E370 | **P0091**: every 8 ms at any frame rate |
| P0059 | one command a millisecond | | covered by P0016 (fixed 5 ms commands) |
| P0060 | snapshots between game frames | SV_SendMessageToClient 1404D0F30, SV_UpdateArchiveSnapshot 1404D1970, Com_ServerPacketEvent 140462020 | **P0092**: 20 snapshots a second instead of 10 for remote clients, up to 100 with `sv_snapshotRate` |

Ghosts sent a remote client every second game frame only, so its players saw the world at 10 Hz. Above 20 a second only
players move: bots and vehicles are simulated once per 50 ms game frame. BO2 moves those between frames as well (its
P0163); that is the next step here.

## Renderer's front end

| BO2 | What it fixed | Ghosts' functions | State |
|---|---|---|---|
| P0043 | dynamic vertex buffer written past its end | R_SetVertexData 14065D0B0 | **P0093** |
| P0044 | shader constants left standing | 14065C170 (the up-to-date check that R_SetPassShaderPrimArguments 14065C6C0, R_SetPassShaderObjectArguments 14065C460 and R_SetPassShaderStableArguments 14065C920 use) | **P0094**, with a search for a missing texture that ran past the material's table |
| P0045 | texture upload pitch | | not needed: the pitch comes from Image_GetCardMemoryAmountForMipLevel for every format |
| P0049 | draw batches merged across objects | | not needed: the comparison covers the object, all render flags, the material time and the material's data |
| P0050, P0051 | batches and effects of Treyarch's renderer | | not needed: those functions aren't in Ghosts |
| P0125 | material time left standing | R_UpdateMaterialTime | not needed: every draw group sets it again |
| P0124, P0116 | bloom above 720 lines, wasted passes | | Treyarch's bloom isn't in Ghosts. Ghosts' own bloom, drawn through materials, has not been examined |

## Limits and setup

| BO2 | What it fixed | Ghosts' functions | State |
|---|---|---|---|
| P0030 | memory size capped at 4 GB | Sys_SystemMemoryMB 140549F40 | not needed: the cap is 64 GB |
| P0048 | script child variables run out | | not needed as far as read: two pools of 51200 with 16-bit links, by design. Their start-up loop was not read |
| P0041 | WM_MOVE guards | MainWndProc | not examined here: it belongs to the window work |

## Speed

| BO2 | What it sped up | Ghosts' functions | State |
|---|---|---|---|
| P0054 | main thread polling while jobs run | R_ToggleSmpFrame | not needed: it runs queued jobs itself while it waits |
| P0072, P0073 | skinning matrices from quaternions, and their product | R_MultiplySkelMat 140640610, R_SkinXModelCmd 1406408A0 (skinning on the processor), 14063FB50 (the bones of models the GPU skins) | **P0096**, **P0097**, **P0098**: SSE, the same bits. **P0123** pairs adjacent bones on AVX2 hosts |
| P0069 | model lighting samples | 140680790 | the update loop calls this writer, which is only declared in src/gfx_d3d/r_model_lighting.cpp and faked in tests/differential/test_r_model_lighting.py |
| P0070 | culling boxes against planes | not found yet | still to rebuild |
| P0071 | static models drawn one by one | | not needed: Ghosts draws them in instanced arrays |
| P0074 | traces through brushes | not found yet | still to rebuild |

R_MultiplySkelMat's callers were compiled knowing which registers it uses: R_SkinXModelCmd goes on using r8 and r10
after the call. Whatever replaces it must leave them alone, and `tests/enhanced/test_skin_matrix.py` checks that. The
product alone gained 3 to 4 ns of about 24 a bone in a native benchmark. The two whole functions were not timed.

P0123 keeps the standalone matrix product unchanged. For adjacent active bones the low and high halves of
each YMM register compute separate matrices. The SSE path handles isolated bones, odd tails and machines
without OS support for YMM state or AVX2. Both paths use the same Axis4ToQuat and dual quaternion calculation.
The compiler may select AVX instructions for the floating-point operations within the AVX2 target.

P0124 converts eight consecutive active bones within a mask word together. Each lane selects the first
passing Axis4ToQuat candidate in the original order. Normalization uses square root and division with
contraction disabled. Pairs and single bones handle shorter runs and word boundaries. Only enhanced units
listed in SIMD_UNITS receive optimization by default in the Direct3D build. The feature probe checks CPU
and operating system support before calling AVX2 code.

Run `python3 tests/enhanced/skin_native.py` on x86-64 Linux with GCC (exit 77 if unsupported). It compares
SSE, pairs and batches against an independent SSE walk for 4,000 inputs in each of three modes, then reports median ns per
128-slot range. Modes 0, 1 and 2 mean CPU, GPU preparation and GPU preparation with hair matrices.
Masks cover dense, grouped and isolated active bones. Timings include quaternion conversion and exclude
surface traversal, vertex processing and rendering. They do not predict frame rate.

P0131 replaces four gathers per 32 lighting updates with byte loads and a single AVX2 mask comparison.
The first 32 headers still select the mixed path with 13 to 19 activity transitions. Mixed lists from
3,072 to 6,143 records use the packed mask. At 6,144 and above they use a sequential loop that prefetches
two locations 24 records ahead. Those thresholds are empirical. The native driver exercises every
nonzero activity byte at every mask position and checks both renderers around the size thresholds.
Performance depends on list reuse, distribution and writer cost. The real writer is still external.

P0126 speeds up the preparation of **already visible static instances** in both renderers. Unlit and ambient
draws use AVX2 for at least eight instances, with SSE for shorter runs, other processors and nonstandard XYZ
masks. The two 256-bit stores write the same four columns in order. Lit draws keep the individual lighting
calls and reflection-probe boundaries. Each draw fits in the mapped buffers (128 matrices and 128 lighting rows).

Build and run `tests/enhanced/smodel_native.cpp` with the command in its header. The mock Direct3D device checks
matrix and lighting bytes, probe changes and draw boundaries through 513 instances. Its separate timing loop
measures matrix and optional ambient fills only. It excludes visibility determination, mapping and GPU work.

P0127 covers general 4-by-4 matrix arithmetic, including the view-projection transforms used by TXAA.
It leaves the brush trace path unchanged. Both inputs are read before stores so overlapping matrices work.

Run `python3 tests/test_simd_native.py -v` for native comparisons on Linux x86-64. The standalone drivers
also time their loops. The enhanced emulator checks skinning with the CPU cache set for SSE because Unicorn
cannot execute the wide path. The native tests check dispatch against the compiler's CPU feature detection.

P0128 also groups eight active bones from the same mask word when their slots are separated.
Only selected inputs are gathered and only the corresponding outputs are written. Short tails keep
the pair and SSE paths. The native test compares four paths, including the contiguous-only version.

P0129 extends the same AVX2 fill to lit instance lists. It considers AVX2 when at least 16 instances remain
in a batch and the first two share a probe or the pass ignores probes. Every probe change still ends the draw.
The lighting call follows each individual matrix write before any subsequent matrix is written.

The native test exercises 13,312 streams including probe index 255, short runs, mixed probe lists and multiple
128-instance batches. Its benchmark reports CPU time per instance for lit, unlit and ambient fills (modes 1,
2 and 3). Lit timings use one shared probe and a stand-in lighting callback. They exclude mapping, GPU
work and visibility determination.

P0130 uses eight phase indices per gather and packs 16 water pixels at a time. The cosine offset stays
at 255. Both renderer workers check scratch capacity before multiplying dimensions and validate the
staging copy. The worker test substitutes an identity transform for the FFT and mocks image mapping.
The benchmark covers spectrum and pixel conversion only.

The Store package selects the enhanced lighting, instance, matrix and water entries in addition to the
existing skinning entries. The Vulkan build resolves the renderer entries to its own exports.

With GCC, `python3 tests/enhanced/skin_native.py --ms-abi -DIW6_VERIFY_ONLY` builds the skinning
object separately using the Microsoft x64 calling convention. This catches accidental Linux runtime
dependencies in freestanding code. The shared bit count uses ordinary unsigned arithmetic so it needs
neither a compiler runtime helper nor a global POPCNT target. The test runs on Linux and does not
exercise the Windows loader or graphics driver.

P0132 routes the origin into unused lanes of the scaled axes before the final column permutations.
It uses three AVX2 permutations per matrix in place of four. The native check covers all four rounding
modes and signed-zero origins. Benchmark locality 0 reads contiguous models, 1 reuses one random list,
and 2 cycles through 32 random lists. The gains vary with cache locality and draw length.

P0133 handles geometry loading. Load_XSurface calls 1401B3DC0, which passes the surface to the buffer
loader at 1401B4100. Large regular-patch lists use an AVX2 byte lookup for the first level before calling
the same loader. Its shared conversion bit still suppresses subsequent levels. The native test compares
flags and upload observations for 12,000 cases on an AVX2 host with both CPU paths selected. Run
`python3 tests/enhanced/subdiv_native.py` to time the conversion with GPU resources mocked. This measures
load-time work only and excludes draw-time culling.

P0134 processes eight bones per vector from the base and pose quaternions through matrix multiplication,
rotation extraction and dual quaternion construction. It writes the matrices only when the CPU or hair
simulation needs them. The two-bone and eight-bone paths reject nonfinite inputs and magnitudes above
256 for quaternion components and weights or 2^30 for translations. These conservative cutoffs keep
intermediate products in range. A rejected group falls back to smaller groups or SSE. The 2,304 stress
comparisons per ABI use the same ABI's SSE result because overflow-generated NaNs can differ in sign
between independently compiled copies. The 48,000 ordinary comparisons still use an independent SSE walk.

P0135 checks that an instance stream is nonempty before looking up the first probe. If either buffer
cannot be mapped, the draw stops before filling that batch. Any successful maps are released. Completed
draws and the last bound probe remain valid. The Direct3D and Vulkan mocks exercise 13,312 streams and
20 failure and retry scenarios each. The native build uses dynamic rounding because the tests change
MXCSR and compare the sign of zero.

P0136 advances the staging image only after mapping succeeds with writable data and sufficient row and
slice pitches. A rejected update is dropped. The previous successful frame's dirty rows still participate
in the next upload. The mock checks map, unmap, copy and lock order for both renderers. Linux guard pages
check scan boundaries. Add `-DIW6_CHECK_PREFETCH` to the lighting test to check hint addresses separately.
These checks cover the upload and update list. The actual sample writer is still a test double.

P0137 extends P0128 across mask words within the current model. A full group in one word retains the
shorter gather. With at least eight slots left, a final group of four to seven selected bones can repeat
its last input to fill the vector. Only selected destinations are written. Pairs and SSE handle smaller
tails and rejected lanes. The normal test adds 960 boundary and 576 extreme comparisons per ABI.
Run `python3 tests/enhanced/skin_native.py --guard` on Linux to end the input and output ranges at guard
pages. It checks 207,540 results against an independent SSE walk. GCC also supports `--guard --ms-abi`.

On an EPYC 9V74 Linux host, the 128-slot range took 64% less CPU time with GCC 14 and 69% less with
Clang 19 for a repeated 0x10101010 mask versus P0134. For 0x80008000 the reductions were 63% and 67%.
The all-active mask stayed within 2% in both comparisons. The benchmark alternated separately compiled
old and new Microsoft ABI entry points with contraction disabled and checked all output bytes. Reported
percentages are medians across four runs, random and identity poses and the three output modes.

P0138 applies AVX2 to CalcSkelNonRootBones at 1405561D0. The skeleton walk considers groups of eight
ordinary active bones in one word on models with at least 16 non-root bones. Every parent must precede
the group. Earlier pending bones are resolved in order before the batch reads its parents. Controls,
unscaled bones, dependencies and NaN results keep sequential evaluation. The enhanced package uses
the same entry point for both renderers.

Run `python3 tests/enhanced/skel_native.py` to compare 8,000 skeletons against the separately compiled
faithful implementation and time synthetic layouts. Clang 19 on the same host measured 2.60× for
128 siblings, 2.54× for a 128-bone breadth-first tree and 1.15× for mixed controls. Groups of four
measured 0.92× and a 32-bone chain measured 0.97×. Mask checks cost time on layouts without suitable
batches. The timings include restoring the pose for each call. No game frame time or GPU time was measured.

P0139 chooses the non-root walk from the parent distances. If every distance is below four, even
the last child in a four-bone group would depend on a bone inside the group. That case goes straight
to the sequential walk. A maximum distance of four through seven selects four-bone groups. Larger
distances keep the eight-bone walk. The width check is only a filter. Each group must still pass its
mask, control and parent checks. Four-bone batches repeat the low half and store only those four results.

Compared with P0138, 75 interleaved samples per layout on an EPYC 9V74 gave 1.84× and 1.78× speedups
for 32 and 128 bones in groups of four with Clang 19. GCC 14 measured 1.89× and 1.87×. Chains were
slightly faster and groups of eight stayed close to parity. The 128-bone mixed layout was 5% slower
with GCC. The benchmark copies the pose each call.

P0140 handles root weights at 140556990. A single selected root needs no batch scan. Groups of eight
selected roots use AVX2 where available. Independent remaining roots use the baseline arithmetic.
The original processes any selected bits before the starting index in its first word, so the enhanced
path does too. `python3 tests/enhanced/skel_native.py` compares 12,000 root walks and 8,000 non-root
walks with the faithful object, then times the layouts. In one Clang 19 run, one active root took
4.44 ns versus 5.97 ns and eight active roots took 11.97 ns versus 19.63 ns. These figures include
resetting the masks. The known model in docs/assets/models.md has one root. Large root counts are
synthetic, and some sparse or empty lists were slower.

P0141 resolves the indices of four already-visible unlit instances together. The helper still writes
one matrix per model. Lit and ambient draws retain their ordering. The two mocked renderers each
exercise 17,408 streams including all unlit tail lengths and 20 mapping failure and retry cases.
Against P0132 with contraction disabled, median unlit fill time across 27 combinations of length
and locality fell 12.7% with Clang 19 and 8.2% with GCC 14. GCC lost up to 4.1% on rotating lists
of 9 to 11 models. With dynamic rounding enabled for the stress test the median gains were 10.1%
and 2.1% respectively and a short rotating GCC case lost 10.4%.

P0142 reads the next 32 immutable lighting headers before the current block's writer calls. Lists
of 6,144 or more with mixed activity prefetch two addresses 64 records ahead until the final 64,
which use ordered masks. The tests check the exact hints, guard pages, callback order and dirty
rows. For random 25%, 50% and 75% activity, rotating 2, 4 or 16 lists of 3,072 to 7,168 entries
gave median speedups over P0131 of 1.076× with GCC and 1.051× with Clang. Predictable patterns
were close to parity. Rotating 64 lists to stress the cache cost 2–3% overall. These are CPU tests
with mock writers and devices. They do not measure visibility determination, GPU work or game FPS.

The item-list experiment in `tests/enhanced/item_filter_native.py` compares predicted pickup candidates
on fixed and rotating snapshots. The results varied by item density, so it stays outside the game build.
The Store frustum test, brush trace and lighting sample writer still need verified implementations.

## Voice

| BO2 | What it fixed | Ghosts' functions | State |
|---|---|---|---|
| P0001 | the game changed Windows' recording levels | Mixer_InitWaveInLineInfo 140550C40, Mixer_SetWaveInRecordLevels 140551240, Mixer_SetRecordLevel 140551100, Mixer_SetMuteState 140550FC0 | **P0095** |
| P0055, P0056 | gain wrapping, mute | Record_QueueAudioDataForEncoding 140436470 | **P0095** |
| P0102, P0103 | Opus at 48 kHz instead of Speex | see below | capture and encode side rebuilt |

### What Opus needs

Ghosts' voice is worse than BO2's was: Voice_Init 140551B60 asks for bandwidth 0, Speex **narrowband**, 160 samples a
frame. The encoder is told 8000 Hz while the microphone is recorded at 8192 Hz.

| Step | Function | Rebuilt |
|---|---|---|
| start, per frame | Voice_Init 140551B60, 1405514A0 | no |
| record (DirectSoundCapture) | 140436740, 140436A30, sample description 140436970 | no |
| queue and encode | Record_QueueAudioDataForEncoding 140436470, Encode_Sample 140435D20, Encode_Init 140435BF0, Encode_Shutdown 140435DB0 | yes |
| send | CL_VoiceTransmit 14031DFC0, Client_SendVoiceData 14031E6C0 | yes |
| decode and play | Decode_Init 140435A20, 140435AD0, Voice_IncomingVoiceData 140551A10, playback 140435EF0, 1404362A0 | no |

- **Rate:** recording and playback both take it from 140997D8C (8192), the encoder from g_encoder_samplerate
  140997D6C (8000). All of them have to become 48000, and the capture buffer (51200 bytes) grows with them.
- **Packets:** one holds at most 256 bytes and goes out when 10 are waiting or after 200 ms. A 20 ms Opus frame at
  64 kbit/s is 160 bytes, so the size fits; the wait has to go.
- **Decoder:** there is one for all players, so two people talking at once disturb each other. Opus needs one each.
- **Compatibility:** nobody with the original's Speex can hear it. Every player needs the new build.
- **Library:** BO2 uses Opus 1.6.1, unmodified. It isn't added here: that is a decision for the project first.
