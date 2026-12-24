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

- `content`, `order`: `tools/external/identify.py` knows which function of the library it is;
- `item`: it uses a string or table only that library has;
- `between`: it lies between two such functions, close together, with nothing of anybody else's among them;
- `callee`: only that library's functions refer to it.

| Library | Multiplayer | named | Campaign | named |
|---|---:|---:|---:|---:|
| xbox-live-api | 1,090 | 0 | 724 | 0 |
| libHttpClient | 626 | 0 | 548 | 0 |
| libtomcrypt | 146 | 96 | 146 | 93 |
| ode | 118 | 118 | 119 | 119 |
| speex | 104 | 54 | 0 | 0 |
| libtommath | 87 | 80 | 86 | 80 |
| zlib | 75 | 45 | 57 | 38 |
| flac | 50 | 19 | 47 | 19 |
| stb_image | 23 | 0 | 0 | 0 |
| **All** | **2,319** | **412** | **1,727** | **349** |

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

## What this does and doesn't show

- **The exe's copies aren't tested against this source yet.** That takes a differential test per function, so library
  functions are `named` in the status table, not `matches`.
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
Voice also leaves the Windows recording devices alone now (P0068): the original set them all to 100% while it ran.
Not tried yet: real microphones and sound cards, and a match between two machines; the test stands in for DirectSound and
the session.

What the others need:

- **LibTomCrypt / LibTomMath** 1.17 / 0.41 -> 1.18.2 / 1.3.0: RSA signature checks of fastfiles, and DemonWare's key
  exchange, which the enhanced build doesn't use online.
- **stb_image** -> libjpeg-turbo or a current stb_image: one caller (140514F40), for downloaded pictures.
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
