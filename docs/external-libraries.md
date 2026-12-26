# External libraries

The Store exes statically link a set of open-source libraries. Their published source is in `external/`, at the versions
the exes contain, so nobody has to decompile them.

| Library | Version | Used for | Compiled in CI | Licence | How the version is known |
|---|---|---|---|---|---|
| [zlib](../external/zlib-1.1.4), minizip | 1.1.4, unzip 0.15 | fastfiles, `.iwd` files, network | yes | Zlib | Strings `deflate 1.1.4`, `unzip 0.15`; 36 of 38 distinctive tables and strings |
| [ODE](../external/ode-0.5.0) | 0.5.0 (2004-05-29) | rigid-body physics | yes | BSD-3-Clause or LGPL-2.1+ | Function names and line spacing in the PDBs, against every upstream revision (below) |
| [Speex](../external/speex-1.1.9) | 1.1.9 | voice chat (multiplayer only) | yes | BSD-3-Clause | Folder `speex-1.1.9` in the server PDB; 26 of 30 codebooks and strings |
| [FLAC](../external/flac-1.2.1) | 1.2.1, decoder | streamed sounds | yes | BSD-3-Clause; include/share/alloc.h LGPL-2.1+ | Vendor string `reference libFLAC 1.2.1 20070917` |
| [stb_image](../external/stb_image-1.33) | 1.x | downloaded JPEG pictures | yes | public domain | **Nearest public revision.** 1.33 is the first in upstream's repository and is newer than the game; 7 of 9 tables and strings |
| [LibTomCrypt](../external/libtomcrypt-1.17) | 1.17 | fastfile signatures, DemonWare | yes | public domain | Folder `libtomcrypt-1.17` in the server PDB |
| [LibTomMath](../external/libtommath-0.41) | 0.41 | LibTomCrypt's numbers | yes | public domain | Folder `libtommath-0.41` in the server PDB |
| [libnatpmp](../external/libnatpmp-20120821) | before 2012-08-21 | one function, `getdefaultgateway` | yes | BSD-3-Clause | **Nearest public revision**: the function is 28 lines earlier in the game's file |
| [libHttpClient](../external/libHttpClient) | e169f59 (2024-03-05) | Xbox Live | no | MIT | Same GDK library as Black Ops II's Store exe, where every 2022-2024 commit was compared |
| [xbox-live-api](../external/xbox-live-api) | 8744d20 (GDK 2406) | Xbox Live | no | MIT | **Nearest public revision.** The exe has build `2024.03.20240404.1`, which was never published |
| [rapidjson](../external/rapidjson) | bc90fbc (2023-08-02) | xbox-live-api's JSON | no | MIT | xbox-live-api's submodule at that revision; not checked against the exe |

## How much of the exes is theirs

`records/library.tsv` lists the functions, each with the reason (`how`):

- `sample` means that comparing upstream C with the Store listing supplied or corrected the name.
- `trace`: an upstream log message or compiler-emitted name has one owner in each Store listing (below).
- `content`, `order`: `tools/external/identify.py` knows which function of the library it is;
- `item`: it uses a string or table only that library has;
- `between`: it lies between two such functions, close together, with nothing of anybody else's among them;
- `callee`: only that library's functions refer to it.

| Library | Multiplayer | named | Campaign | named |
|---|---:|---:|---:|---:|
| xbox-live-api | 1,102 | 31 | 736 | 31 |
| libHttpClient | 627 | 50 | 548 | 50 |
| libtomcrypt | 146 | 96 | 146 | 93 |
| ode | 118 | 118 | 119 | 119 |
| speex | 104 | 70 | 0 | 0 |
| libtommath | 87 | 80 | 86 | 80 |
| zlib | 75 | 64 | 58 | 48 |
| flac | 50 | 32 | 47 | 32 |
| stb_image | 23 | 5 | 0 | 0 |
| **All** | **2,332** | **546** | **1,740** | **453** |

`STATUS.md` gives the total beside the reconstructed functions, never as part of them.

### Naming them

The linker keeps a library's functions together and in the same order in every build, so a library is found as a
sequence, not one function at a time. `identify.py` compares what each function's code uses (constants, structure
offsets, floats, strings, arithmetic) with a reference: the PS4 server, whose PDB names Speex, zlib, LibTomCrypt,
LibTomMath and ODE, or, for what only the client has, the library compiled here from `external/`. The campaign exe is
compared with the multiplayer one first. A pair needs content of its own that agrees. Only a wrapper too small to compare
is named by its neighbours, and then only between two named functions with nothing missing on either side.

- **Blind test:** the Xbox One server matched the same way against the PS4 server, then scored with its own PDB: 597 of
  597 names right. CI repeats this. Both servers came from the same compiler, so it is the easier case.
- **The Store exe itself:** of the calls between two named functions, 624 of 626 (campaign: 539 of 540) are calls the
  reference makes too. The pairing never looks at calls, so this is independent evidence. The exceptions are inlining:
  the Store build's `deflateInit2_` contains `deflateReset`, for one.

### Client library trace names

Run `python3 tools/external/source_traces.py --evidence` to print the address, source definition, trace line,
load instruction and string address for each identification. No exe or SDK is needed. The checked-in
`records/library_traces.tsv` ties each reviewed name to lines in the pinned copy under `external/`.
The script checks the full disassembly against the function inventory before testing uniqueness.
It verifies the RIP-relative displacement in each load and combines uses of all copies of the same string.
Two source definitions claiming the same function fail the check.

In each build 42 definitions use `__FUNCTION__` and 39 use distinctive messages. For example, the multiplayer
load at `1406D62A8` uses the name `XblInitialize` at `1408B3458`, corresponding to
[xbox_live_global_api.cpp](../external/xbox-live-api/Source/Services/Common/xbox_live_global_api.cpp#L75).
The campaign build independently supplies the same name at `1405F7668`. The multiplayer entry `1406D6240`
keeps its old test symbol. A library identification adds no linker aliases.

The two builds agree on code size and instruction count for all 81 entries, the number of
loads into each argument register and 22 calls across 21 distinct caller and callee pairs.
This checks correspondence across builds. Both compilers can still inline the same function.
In particular the message `HCWebSocketSendMessageAsync` appears in a different routine in WinHTTP,
and several URI parser methods share a single owner. Neither example supplies a name here.
The `trace` rows have no numeric alignment score. They do not claim binary equivalence.
After reviewing a new source site, use `python3 tools/external/source_traces.py --write` to merge
the results into the existing library record. The full `extent.py` run applies the same step.

### C++ exception handlers

`python3 tools/external/catch_sites.py` checks the two `analysis/<build>/library/catches.tsv` files.
Add `--write` to regenerate them. Each Store build contains 162 small functions previously
attributed to libHttpClient only because they sit between its other functions. These are
the three catch handlers for each of 54 public API entries. The [CATCH_RETURN macros](../external/libHttpClient/Source/Common/pch_common.h#L133)
pass the original file and line to one of three exception converters. The check requires a complete
set of all three handlers at each site, plus agreement between the listing and the encoded arguments
and call destinations.

In each build 105 line numbers agree exactly with the vendored files. The other 57 refer to
`httpcall_request.cpp`, where the corresponding macro is one or two lines later. The export keeps
both numbers. `compiled_line` is the number in the original instruction and `line` is the vendored
source location. The graph uses the latter. Handler addresses remain separate and unnamed.
A handler gives no address for the API body that owns it.

### Comparing the published C with Store code

On x64 Linux, install `unicorn==2.1.4` and `pefile` and use a system C compiler.

```sh
python3 tests/external/verify.py
python3 tests/external/verify.py --suite flac --cases 1024 --seed 35 --report flac.tsv
python3 tests/external/sweeps.py --report sweeps.tsv
```

The verifier builds the pinned C in a temporary directory. It maps only the selected upstream routines
from the Ghidra listings into Unicorn, checking each byte count, instruction count and body hash.
Only the vendored open-source C runs natively. Neither the original exe nor a reconstruction is needed.
The comparison includes return values, modified buffers, padding and caller-owned state.
Each suite checks the number of completed top-level calls at each listed address.
The optional `--report` writes a TSV of the observed counts and seed after all suites pass.
The default checks 128 inputs per address. The [test inventory](../records/library_tests.tsv)
lists every address and source. When adding a case, update the suite and inventory together,
run `python3 tools/external/samples.py --write` and rerun the verifier. The extent pipeline retains
an existing identification when it agrees, so counting only `sample` rows misses corroborations.

| Suite | MP | SP | Inputs and limits |
|---|---:|---:|---|
| `image` | 5 | 0 | JPEG resampling, including the width-one cases, and inverse DCT. The vertical filter uses widths below 16 to avoid a separate SIMD path. |
| `bits` | 8 | 0 | Speex bit packing, reads and cursor movement in caller-owned buffers, without allocation. |
| `filters` | 5 | 0 | Speex floating-point filters, quantization and delay state. |
| `flac` | 18 | 18 | Bitreader operations without refill, integer prediction and metadata. LPC orders 1–12 avoid the separate jump table. |
| `zlib` | 6 | 6 | Adler-32 including the 5,552-byte boundary, stored blocks and bit output. The host adapter accounts for 32-bit Windows `long`. |
| `inflate` | 10 | 5 | Allocation, cleanup on failure, checksum callbacks and state transitions. MP has a second copy called by `db_inflate` and `db_inflate_blocks`. The PS4 PDB folds each tested `db_` alias with its ordinary zlib name. |
| `readers` | 6 | 6 | FLAC allocation and cleanup, including null pointers, failed allocations and the no-assembly CPU setup. |
| `words` | 6 | 6 | FLAC CRC, unary and Rice decoding, with the vendored CRC and unary tables supplied at the addresses expected by each listing. The original data pages are unavailable here. |
| `refill` | 1 | 1 | FLAC input callbacks, short reads, partial tail words, buffer compaction and failure. |
| `modes` | 8 | 0 | Speex mode callbacks, request forwarding, and integer PCM to float conversion. The two indistinguishable decode wrappers are omitted. |
| `packets` | 6 | 0 | Speex allocation, ownership, in-band handlers, byte fills and overlapping moves. |
| `streams` | 6 | 3 | zlib inflate initialization and teardown, version checks, window sizes, allocator failure and cleanup. |
| `output` | 4 | 3 | zlib window wraparound, checksum callbacks, pending output and deflate buffer lifetime. |
| **All** | **89** | **48** | |

The main zlib entries accept an 80-byte stream. In MP, `db_inflateInit_` at `140695E80`
and `db_inflateInit2_` at `140695CC0` require 88 bytes. Passing the other size returns
`Z_VERSION_ERROR` in each case. The reference uses 32-bit zlib integer widths and translates
the size argument for the shared prefix. These checks supply the initial Adler callback and
custom allocators. They do not verify the missing database checksum body or the default heap.

The optional sweeps enumerate all 65,536 byte pairs in three JPEG resampling cases and every
bit pattern of lengths zero through 16 for zlib's `bi_flush`, `bi_windup` and `_tr_stored_block`.
The stored block runs with both final-bit values, a fixed payload and a fixed output offset.
Both FLAC UTF-8 readers also round-trip all 63,488 scalar values that encode in one to
three bytes, separately on each build. The three sweeps cover 1,499,128 comparisons.

### Reviewing library name changes

Export the previous table before changing the reviewed evidence. Use a revision with the same
underlying library extent. After regenerating the current table, run the comparison.

```sh
git show HEAD:records/library.tsv > .work/before.tsv
# Update the evidence, regenerate the table and run the tests.
python3 tools/external/review.py .work/before.tsv > .work/changes.tsv
```

The review command replays the traces and samples, checks every row including unchanged
entries, and reports each address with its evidence. It distinguishes an added attribution,
a new name on an existing entry, a corrected name and a change in supporting evidence.
It checks record consistency. Run the verifier separately to compare behavior.

The FLAC routine labelled `FLAC__bitreader_free` in each original content match also releases
the reader itself. Its allocator trace agrees with `FLAC__bitreader_delete`. The adjacent
function releases the buffer only. In both builds the proposed `FLAC__crc8_update_block`
returns a byte and leaves a nonzero third argument unchanged, agreeing with `FLAC__crc8`.

The MP and SP routines at `1406CFFF0` and `140656940` **restore** FLAC samples. The content matcher
had identified the opposite direction, `FLAC__lpc_compute_residual_from_qlp_coefficients_wide`.
The comparison checks the destination, including its preceding warm-up samples. Larger inputs
also distinguish the wide accumulator from `FLAC__lpc_restore_signal`. The campaign `adler32` at
`1404A31A0` lies outside the earlier library extent. All 362 instruction bytes match the multiplayer
library function, and its checksums agree independently with zlib.

## What this does and doesn't show

- The tests sample selected inputs. A named library function keeps its own provenance even when sampled.
- **ODE is heavily changed.** Infinity Ward replaced its allocation, rewrote the solver's inner loop and dropped the
  shapes the game doesn't use. A function counted here has the name of one in ODE 0.5.0; its body can differ a lot
  (`dxQuickStepper`, `dCollide`). The 38 functions they added to or renamed in ODE's files are named in the record with `upstream` =
  `no` and not counted, and neither is anything unnamed between them. ODE functions that matter to gameplay should still
  be compared with the exe before relying on upstream's text.
- **zlib is there twice**, both edited: `zlib/`, and `db_zlib/` with only inflate, for fastfiles, whose functions have the
  prefix `db_`.
- **libHttpClient and xbox-live-api are source only.** They need the GDK's headers, and xbox-live-api also needs XAL,
  which isn't open source. The enhanced build blocks these services, so it doesn't need them.
- **FLAC 1.2.1's `include/share/alloc.h` is LGPL**, unlike the rest of libFLAC.

### Not in the exes

- **libjpeg 6b.** All its messages and most of its tables are there, but no code refers to any of them: the linker removed
  the functions and kept their data. The PS4 server is the same (the strings, and no libjpeg function in its PDB). Only
  the Xbox 360 clients have its code.
- **libvpx.** The Xbox 360 multiplayer client has a changed VP8 encoder (`WebM_atvi_opt/`). None of libvpx 1.1.0's 277
  distinctive items is in the Store exes.
- **OpenSSL and libcurl** are in the servers only. The Store exes use curl through the GDK's `XCurl.dll`.

No public source: DemonWare, Havok Script, Umbra, NVAPI, Bink (`bink2w64.dll`), and NVIDIA's APEX, TXAA and GFSDK DLLs.

## Current releases in the enhanced build

The faithful build keeps the versions above. The enhanced build replaces them, one library at a time, with the current
release (`ENHANCED` in `tools/external/libraries.py`), compiled into the enhanced DLL by `tools/build_recon.py`:

| Library | Original | Enhanced | Patch |
|---|---|---|---|
| [zlib](../external/zlib-1.4), both copies | 1.1.4 | 1.4 | P0063 |
| [FLAC](../external/flac-1.5.0) (decoding only) | 1.2.1 | 1.5.0 | P0064 |
| [Opus](../external/opus-1.6.1), instead of Speex | 1.1.9 | 1.6.1 | P0065 |
| [LibTomCrypt](../external/libtomcrypt-1.18.2) (RSA and elliptic curve keys) | 1.17 | 1.18.2 | P0066 |
| [LibTomMath](../external/libtommath-1.3.0), under it | 0.41 | 1.3.0 | P0066 |
| [libjpeg-turbo](../external/libjpeg-turbo-3.2.2) (decoding only), instead of stb_image | 1.x | 3.2.2 | P0067 |

**zlib (P0063).** The game only calls `inflateInit_`, `inflateInit2_`, `inflate`, `inflateEnd`, `deflateInit_`, `deflate`
and `deflateEnd` and never looks into the state, so `enhanced/zlib/` and `enhanced/db_zlib/` replace the three functions
under each and nothing else. Two real signed zones (`mp_prisonbreak_load.ff`, `code_post_gfx_mp.ff`) load through the
game's own loader with either zlib to the same blocks, assets and strings, byte for byte. minizip's `unzip.c` is the
game's own changed copy and stays; what it unpacks goes through zlib 1.4.

**FLAC (P0064).** The game calls nine of the stream decoder's functions, from a header reader and the code that fills the
64 sound streams, and `enhanced/sound/flac_decoder.cpp` replaces eight; the ninth, which reads the state, still fits.
`external/config/flac-1.5.0/` holds the options, a stand-in for `share/compat.h` without the Windows file headers, and
`stream_decoder_iw6.c`, which compiles upstream's decoder and turns off its filling in of missing frames.

**Opus (P0065).** Speex's own authors replaced it with Opus. The build is the float one for SSE2, without the neural
`dnn/` parts; its options are `external/config/opus/config.h`. `enhanced/groupvoice/voice_codec.cpp` is all that calls it.
The packets are Opus's own, so voice works only between players on the enhanced build. The path, with the exe's numbers:

| Step | Original | Enhanced |
|---|---|---|
| Recording, playback | 8192 Hz, buffers of 51,200 bytes | 48 kHz, 96,000 bytes (1 s) |
| Gathering samples | 160 a frame, in a buffer of 640 (1469C4C40) | 960 a frame (20 ms), in a buffer of our own |
| Codec | Speex at 8 kbit/s, one decoder for everyone | Opus at 64 kbit/s, a decoder for each player |
| Packet | up to 256 bytes in the outgoing slot, 1 to 254 on the wire | up to 254: a sequence number and one frame |
| Message | 10 packets or 200 ms | what a game frame made, at most 10 packets and 1200 bytes |
| Messages a second, to all listeners together | 100; 20 for a host | 850; 3400 for a host (4 voices to 17 players) |
| Waiting before it plays | 366 ms | 80 ms; what would wait over 400 ms is dropped |

1200 bytes is because the direct connection carries 1262 and refuses more. In the emulated test it takes 86 ms from
microphone to speaker without the network, against 426. A listener costs the sender about 90 kbit/s with headers, and a
host pays that for every listener it passes a voice on to. The exe has no quality setting for voice (its code always
asks for Speex's 3), so there is none here. The talk key, talking detection, muting and the voice meter work as before.
Not tried yet: real microphones and sound cards, and a match between two machines; the test stands in for DirectSound and
the session.

**LibTomCrypt and LibTomMath (P0066).** `enhanced/libtomcrypt/` replaces the functions that handle a key, because they
share its numbers: four for RSA (reading, checking a signature, encrypting, freeing), which the fastfile check and
DemonWare's `bdRSAKey` call, and three for elliptic curves (making, writing, freeing), which `bdECCKey` calls. The exe has
no function that reads another player's key or works out a shared secret. The key structures of the two versions are laid
out the same. `external/config/libtom/` holds the options, the calls and the random numbers (`BCryptGenRandom`, through the
exe's own import). Checked with the game's own key and the signatures of two real fastfiles.

Left as the exe has them: SHA-256, SHA-1, MD5, Tiger and `hash_memory`, whose code is the same in 1.18.2 but for a check
that the data's 64-bit length doesn't wrap around, and Yarrow with its AES in counter mode. DemonWare still starts a Yarrow for each key, but
the replaced functions don't draw from it. Yarrow did change (it notes whether it is ready); nothing else uses it.

**libjpeg-turbo (P0067).** stb_image has one user, 140514F40, which draws a downloaded JPEG into a named image. It asks
for the size (140699D30), lends the decoder memory (14069A6E0), has it decode into a mapped copy of the texture (14069A620)
and takes the memory back (140699D10). `enhanced/mjpeg/jpeg_picture.cpp` replaces the first and the third; the other two
only note a pointer that nothing reads any more. The two functions the caller passes for a pixel's offset and for storing
it do just that, so the rows are written directly. Nothing yields to other work, in either version. The current stb_image
reads progressive files too, but by its own notes it is for programs that can avoid problematic images, and these come
from the network.
`external/config/libjpeg-turbo-3.2.2/` has the options and `iw6_jpeg.c`, which makes damage the library would go on after an
error. Compared with the exe's decoder on 21 pictures: within 3 of 255, but for the exe's own mistake at the right edge
(B0137) and pictures at most 4 pixels wide, whose color libjpeg-turbo doesn't smooth. Its encoder is there for the test.

What is left as it is:

- **ODE: no.** The game's copy is a fork of 0.5.0 with its own solver loop, memory and shapes. A current ODE (0.16.6) would
  change how every ragdoll, vehicle and dropped object moves and break the structures the engine reads directly.

## Dating ODE

ODE left no version string. `tools/external/date_ode.py` compares the 369 functions the PDBs place in `physics/ode/src`
(without those named `ODE_` and `Phys_`) with every upstream revision from 2003 to 2007: how many it has, and how many
neighbours are exactly as many lines apart as in the game's file. Both counts peak together at release 0.5.0 (325
functions, 161 spacings). Earlier revisions lack functions; later ones drift apart, to 130 spacings by the end of 2006.

## Tools

- `tools/external/libraries.py`: each library's upstream commit, the files copied and the compile flags; the original
  versions (`LIBRARIES`) and the enhanced build's (`ENHANCED`).
- `tools/external/vendor.py`: copies them. `--check` compares every file with upstream's git blob id
  (`external/manifest.tsv`). Never edit these files; build configuration goes in `external/config/`.
- `tools/external/check.py`: builds the libraries with mingw-w64 and looks for their constant tables and strings in the
  exes. The result is `records/external.tsv`, and CI fails if it changes.
- `tools/external/identify.py`: names the functions; `--validate` is the blind test.
- `tools/external/extent.py`: writes `records/library.tsv`. CI checks that every named function is still found.

`vendor.py`, `check.py` and the gap rules of `extent.py` come from `lizardpeter/black-ops-2-decomp`.
