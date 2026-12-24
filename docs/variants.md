# Faithful and enhanced builds

The repo produces two builds from one source tree (decomp-project skill, principle 8).

| | **faithful** | **enhanced** |
|---|---|---|
| Purpose | the decomp: reproduces the original exactly, bugs included; the ground truth | the faithful code plus deliberate, documented changes: security fixes, bug fixes, modernization, features |
| Source | `src/`, `include/` | `src/` + `enhanced/` (same layout as `src/`) |
| Tests | strict: `matches` means identical behaviour to the original binary | each change's intended effect, and identical to faithful everywhere else |
| Online use | not safe: it keeps the original's known vulnerabilities (docs/security.md) | intended |

## Rules

1. **`src/` contains only original behaviour.** Never "improve" a faithful function, even for an obvious bug:
   the bug is part of the original. Record it as a finding and fix it in `enhanced/`.
2. **A function defined in `enhanced/` overrides the faithful one in the enhanced build only.** This uses the same
   per-function linking as the hybrid link, so there are no conditionals in `src/`. Faithful fixes reach the
   enhanced build automatically because it shares that code.
3. **`records/patches.tsv` lists every change:** id, functions changed (build + VA), kind (`bugfix`, `security`,
   `modernize` such as frame rate, widescreen, platform ports, or `feature`), description, test reference.
4. **Two build targets; CI builds and tests both.**
5. **Changes go on verified faithful code** wherever possible. Patching unverified code makes it impossible to
   tell a fix from a decompilation error. Security-critical functions are therefore good early decomp targets.
6. **Created with the first enhancement** (raw mouse input, P0001): `enhanced/`, `records/patches.tsv`, the
   enhanced build target and tests/enhanced/.
7. **One repo** unless licensing or contributors differ (e.g. importing GPL code from iw6-mod/iw6x-client, which
   the faithful repo should not take on). A separate enhanced repo would use this one as a submodule, never a
   copy, and needs the user's decision first.

Arxan and DRM are in neither build: they aren't game source.

## Building and testing

    python3 tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced   # -> build/iw6mp64_MSStore_ship/enhanced/
    python3 tests/enhanced/run.py
    python3 tools/trap_calls.py <package>/manifest.json   # nothing the package installs may reach an unidentified symbol

- The canonical Store enhanced DLL compiles `src/` and **all** `enhanced/` components together, including
`enhanced/offline/` vendor-detachment boundaries and `enhanced/direct/` local identity, custom UDP,
local-match readiness and host/join commands. `--direct` is a compatibility alias, not a separate
build product. `--offline` remains an isolated network-disabled diagnostic, **not** another enhanced game.
The enhanced DLL compiles `src/` and `enhanced/` together. Enhanced objects link first and the linker keeps the
  first definition, so a function in `enhanced/` replaces the faithful one everywhere, calls from `src/`
  included. A function the original inlines (no address of its own) can be replaced too, as long as `src/`
  reconstructs it as a function.
- **Linking a function doesn't install it.** The game is still the original exe: it runs an enhanced function only when
  the package puts a jump at the original's entry (`tools/offline/package.py`: the vendor and direct-play tables, and
  `ENHANCED` for the rest), or when an installed function calls it. `ENHANCED` holds the raw mouse input (P0001, P0002),
  the clock, `com_maxfps` and the exact frame cap (P0013, P0026, P0080) and the 5 ms ticks (P0014 to P0017, P0026 to P0028), all of them run in a
  Prison Break match (Vulkan build): moving, firing, reloading, aiming, jumping, crouching, changing weapon. That run
  drew about 3 frames a second, and a frame runs at most 20 ticks (100 ms), so below 10 frames a second the player is
  slower than real time; how it plays at a normal frame rate hasn't been seen. The engine set
  (P0090 to P0098: weapon delays, packets, snapshots, buffers and constants, microphone, skinning) runs too, and so do the console, the settings and
  the menus' new options (P0070 to P0076). The Vulkan package also
  runs P0081 to P0084 (waits before the input is read, exclusive fullscreen, refresh rate, key times). **Not installed
  yet:** the key-table checks in `enhanced/client/cl_keys.cpp`, whose table of key names isn't identified in the Store
  build, and in the Direct3D package the frame-latency wait and late key input (P0004, P0009, in R_SyncGpu).
- **Some memory is under the game's own integrity check** (`data_validation_enabled`; 14017AB80 compares it with checksums
  and ends the game with "TAMPER DETECTED"): every dvar (149B85150, 0x66000 bytes) and the view angles, among others.
  Change a dvar with `Dvar_Set*`, never through a cast. The emulated tests don't run the check; only the game does.
- `enhanced/include/` holds headers only the enhanced build uses. Win32 functions the original exe doesn't import
  are real imports of the enhanced DLL (tools/recon/lib/*.def).
- tests/enhanced/ runs in the same emulator as the differential tests, but checks each change's intended
  behaviour instead of comparing with the original. Every patch names its tests in records/patches.tsv, and its
  tests must fail when the change is undone.
- A link map (recon.map) lets tests reach the enhanced build's own statics.

## Known bugs

Every bug found in the original is listed in `records/bugs.tsv` (security issues too, with the detail in
docs/security.md). That list is the work queue for `bugfix` and `security` changes in the enhanced build.

## Planned enhancements

- `security`: docs/security.md (community fixes, CVE-2018-20817 and related public reports, audit targets).
- Replacements for the online protections the community clients disable (docs/community-patches.md section 2):
  identity and connection security against our own backend instead of Demonware/Steam, and fastfile signature
  checking kept or replaced with our own signing.
- `modernize`/`feature`: candidates in docs/community-patches.md section 6 (FPS, FOV, ultrawide, ...), picked one
  by one, runtime-switchable where it makes sense.
