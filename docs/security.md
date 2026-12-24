# Security issues to fix in the enhanced build

Known vulnerabilities in Ghosts and in the IW-engine code it shares, for the enhanced build (docs/variants.md).
The faithful build keeps them. Sources: the community clients' fixes (docs/community-patches.md) and public
reports (surveyed 2026-10; verified facts and inferences are kept separate below).

## Public record

- **CVE-2018-20817** names Ghosts explicitly, together with MW2, MW3, AW, BO1 and BO2 before 2015-08-11:
  `SV_SteamAuthClient` copies the Steam `authBlob` from a connecting client into a fixed buffer without a size
  check, which allows remote code execution on the host. The Steam MP build (2018) postdates the fix date; the
  server references (2014) predate it, but console-host servers don't use Steam auth (the function is absent from
  the PS4 server PDB). Whether the Store build has the fixed version is to be checked once it is matched.
- **CVE-2019-20893** (MW2 2009): `PartyHost_HandleJoinPartyRequest` overflows on a crafted join-party packet. Ghosts
  has the same party-host lineage; inference, to verify in the client code.
- **CVE-2018-10718** (MW2 2009, unnamed function, crafted packets) and the id Tech 3 classics (`CL_ParseDownload`,
  CVE-2006-2875, server overflows client) are bug *classes* to audit in the netcode, not confirmed Ghosts bugs.
- Takedowns: MW2 (2009) PC multiplayer went offline in July 2023 over a self-spreading P2P exploit; WWII PC in July
  2025 over in-match RCE. No report of Ghosts PC being taken offline was found.

## Fix list

Location in the PS4 server reference where the function exists there (server-side code); `client` means the
function is client-only and will be located in the Store build by matching.

| # | Function | Bug | Vector | Fix (enhanced) | Where (PS4 server) | Source |
|---|---|---|---|---|---|---|
| S1 | `SV_SteamAuthClient` | unchecked `authBlob` copy (RCE) | connecting client → host | bound the copy | not in server; client/host | CVE-2018-20817 |
| S2 | `PartyHost_HandleJoinPartyRequest` (name from MW2) | overflow on join request (RCE in MW2) | lobby peer → host | bound/validate | client | CVE-2019-20893 (inferred for IW6) |
| S3 | `NET_DeferPacketToClient` | packet copy without length clamp | network peer | clamp to the destination size (iw6-mod: 1262) | 1401A11D0 `qcommon/net_chan_mp.cpp:1615` | iw6-mod network.cpp |
| S4 | `SV_ExecuteClientMessage` | negative `reliableSequence - reliableAcknowledge` hangs the server | client → server | reject/clamp | 1401F3680 `server_mp/sv_client_mp.cpp:5068` | iw6-mod security.cpp |
| S5 | `SV_AddBot`, `SV_AddTestClient` | `sprintf` into fixed name buffers | server config/script | bounded formatting | 1401F1890 `:5458`, 1401F1AF0 `:5276` (`sv_client_mp.cpp`) | iw6-mod security.cpp |
| S6 | `PlayerCards_SetCachedPlayerData` | unchecked indices | server/peer → client | bounds 0..17, 0..41 | client | iw6-mod security.cpp |
| S7 | `UI_ReplaceDirective` | unchecked source length | server HUD text → client | reject > 0x100 | client | iw6-mod security.cpp |
| S8 | HudElem enum-string `sprintf` | 0x800 buffer overflow | server/script → client | bounded formatting | client | iw6-mod security.cpp |
| S9 | OOB `print` handler | any internet host prints into the client | any host | accept only from the connected server | client | iw6-mod network.cpp |
| S10 | `Cmd_LUINotifyServer` | non-host sends `end_game` | client → server | host only | server-side handler, to locate | iw6-mod patches.cpp |
| S11 | server-pushed dvars | flags not enforced, saved dvars overwritten | server → client | enforce flags, refuse `DVAR_SAVED` | client | iw6-mod dvar_cheats.cpp |
| S12 | `fs_game` from the server | path traversal (`..`, `::`) | server → client | restrict to `mods/`, reject traversal | client | iw6-mod mods.cpp |
| S13 | PlayerData lookup strings | unvalidated reserved lookups crash the client | server/stats → client | validate | client | iw6-mod stats.cpp |
| S14 | Havok Script (LUI) | `io`, `os`, `package`, `debug`, `loadfile`/`dofile`/`load`, `string.dump`, `os.execute` reachable | malicious mod/fastfile/UI | don't open the libraries | client | iw6-mod ui_scripting.cpp |
| S15 | fastfile loading | signature check (kept in the original; the community clients disable it) | server-supplied/mod fastfiles | keep a signature check (our own key) | both | docs/community-patches.md §2 |
| S16 | crash fixes | null `g_entities` on "invalid password" kick; migrated-client reconnect with duplicate GUID; atexit crash | server/client | null checks, clean rejection | partly server-side, to locate | iw6-mod patches.cpp, network.cpp |
| S17 | `Key_StringToKeynum` + `Key_Bind_f`/`Key_Unbind_f`/`Key_SwapBind_f` | a one-byte key name >= 0x80 becomes keynum -128..-1; the binding is written up to 1.5 KB before `playerKeys` (command nodes' function pointers, dvar pointers) | console, config files; server-triggered only if a server can make the client run `bind` (to check) | reject keynums outside 0..255 | 1400AD4F0 `client/cl_keys.cpp:1731` (callers :2055, :2092, :2163) | found in reconstruction (records/bugs.tsv B0009) |
| S18 | `Sys_GetPacket` | a 0- or 1-byte datagram makes it read the checksum from before the receive buffer | any host | drop datagrams shorter than the checksum | Store 14054F960 `win32/win_net.cpp` | found in reconstruction (records/bugs.tsv B0028) |
| S19 | `Sys_SendPacket` | length not checked against the 1280-byte stack buffer before the checksum copy (no stack cookie) | local; depends on whether any caller can be made to send more than 1278 bytes (to check) | reject or clamp to the buffer | Store 14054FB70 `win32/win_net.cpp` | found in reconstruction (records/bugs.tsv B0027) |
| S20 | `NET_OpenSocks` | username/password copied into a 64-byte stack buffer with no bound; >61 bytes overwrite the return address (no stack cookie) | config/console (`net_socksUsername`/`net_socksPassword`) with a SOCKS server that picks password auth | bound both to 255 and the buffer to 513 bytes (RFC 1929), or drop SOCKS | Store 14054F5B0 `win32/win_net.cpp` | found in reconstruction (records/bugs.tsv B0025) |
| S21 | LUI's Lua `package` library | `package.loadlib` and `require`'s C loader are compiled in and registered (luaopen_package registers "loadlib"; 1401C6710 and 1401DAA90 call LoadLibraryA + GetProcAddress), so any Lua the UI runs can load a native DLL and call into it | whoever controls LUI scripts: fastfiles (signature-checked, S15), mods | don't open `loadlib` and the C searchers | Store 1401C6710, 1401DAA90 | found while mapping network paths (records/bugs.tsv B0031) |
| S22 | `Load_Texture` / texture streaming upload | faces × mips subresource entries written into a 4096-entry stack array with no bound | fastfiles (signature-checked, S15), mods | bound the count, or allocate | Store 14062BA80, 14062B580 `gfx_d3d/r_image.cpp` | found in reconstruction (records/bugs.tsv B0032) |
| S23 | `R_EnumDisplayModes` | driver-reported mode count used as the capacity of a 256-entry array | local system (many display modes) | clamp to the array | Store 14062FC90 `gfx_d3d/r_init.cpp` | found in reconstruction (records/bugs.tsv B0036) |
| S24 | stb_image's JPEG header reader | a Huffman table's codes (up to 4,080) written into room for 256 on the stack, over the return address (no stack cookie; RCE) | whoever answers for the services that send pictures → client | replace the decoder | Store 140699D30, 14069A620 `mjpeg/stb_image.c` | found in reconstruction (records/bugs.tsv B0136) |
| S25 | `CL_VoicePacket` | a voice message names its own talker, never compared with the sender: anyone can speak as any player and have it passed on (B0129); its sizes and counts are checked | network peer | compare the talker with the sender's address, or accept only what the host passes on | client, Store 14031DC80 | found in reconstruction (records/bugs.tsv B0129) |

## Audit targets (no known bug yet)

The community fixes are reactive. For a reconstruction, every function that parses network or file input gets a
bounds review as it is decompiled: `MSG_Read*` (e.g. `MSG_ReadData` 14019D1B0 `qcommon/msg.cpp:1030`), Huffman
decoding, gamestate/configstring/snapshot parsing, `SV_DirectConnect` (1401F25B0), `SV_PacketEvent` (1401FA920),
party/lobby messages, voice packets, stats/PlayerData, fastfile and asset parsing. Findings are recorded here with
a test that demonstrates the original behaviour.

## Enhanced build implementation status (2026-11-12)

This is **not** a claim that S1–S24 are all resolved. The list above is
the upstream risk inventory, not a completed implementation checklist.

| Surface | Status | Evidence and limits |
|---|---|---|
| Custom direct UDP ingress | **Hardened in enhanced** | `enhanced/direct/transport.cpp`: strict payload/frame length bounds (max 1262), drain budget, selected-peer checks, unauthenticated loopback-only v1, keyed SipHash-2-4 v3 with per-peer sequence/replay-window checks. `tests/direct/transport.py` exercises malformed datagrams and replay. |
| Custom direct UDP egress | **Hardened in enhanced** | Only an explicitly selected peer or a previously admitted listener peer may receive. Non-loopback traffic requires the configured shared network key. |
| Microsoft/GDK/Demonware detachment | **Already partially implemented** | The canonical enhanced package has independent vendor-denial and direct-transport code. This does **not** establish all original native process traffic is absent or safe; see `docs/vendor-disconnection.md` and `docs/native-launch.md`. |
| S3, S18 and S19 in the original engine | **Not verified fixed** | The private direct transport rejects malformed lengths before it forwards data, but unreconstructed original sockets and packet handlers may still exist and must be audited independently. |
| S1, S2, S4–S16, S21–S22 | **Outstanding** | Each needs a Store-build address/function match, correct ABI reconstruction, bounded enhanced replacement, and adversarial tests before it may be marked fixed. |
| S17 (signed keyname / bind OOB write) | **Store-match guards now integrated; native gameplay validation pending** | Three Store-specific candidate entrypoints from `analysis/iw6mp64_MSStore_ship/match/functions.tsv`: `1403106D0` (bind, 0.75 caller evidence), `140310D20` (bind_swap, 0.89 named registration), `140310EB0` (unbind, 0.89 named registration). The enhanced package now redirects all three to `enhanced/client/security_keys.cpp`, which rejects indices outside 0..255; `enhanced/client/cl_keys.cpp` also protects source-linked accessors. `tests/direct/security_bind_native.py` checks the cross-build evidence and package guard list; `tests/enhanced/test_security_keys.py` exercises invalid inputs and a valid unbind using the actual Store `cmd_args`. Independent native disassembly/launch checks are still outstanding. PS4 reference addresses must never be used as Store hooks. |
| S20 (legacy SOCKS5 credentials) | **Disabled in canonical direct package** | `enhanced/direct/security.cpp` provides a no-op for the vulnerable Store `NET_OpenSocks` entry 14054F5B0. `tools/offline/package.py` redirects that entry only in direct mode; no SOCKS proxy is supported. |
| S23 (display-mode enumeration overflow) | **Native enhanced redirect committed; awaiting validation** | Store 14062FC90 is mapped to `Iw6SecureEnumDisplayModes` in the canonical direct package. `enhanced/gfx_d3d/security_modes.cpp` limits untrusted DXGI mode-list writes, validates refresh denominators, and bounds mode name tables. P0040; `tests/enhanced/test_security_modes.py` and the independent packaged-entry audit are present. CI has not yet passed. |
| S24 (downloaded JPEGs) | **Fixed in enhanced** | libjpeg-turbo 3.2.2 replaces the decoder (P0067) in both packages. `tests/enhanced/test_jpeg.py` runs the exe's own caller with the overflowing file, 18 other bad ones and 240 damaged at random. Not run in the native game. |
| Fastfile, script, mod, and peer identity trust | **Outstanding** | Keep original signature checks; reject untrusted executable scripts. Shared-key authentication is not per-user identity, encryption, or a substitute for a fresh session handshake. |

**Important limitation:** the new v3 wire authenticates possession of one
shared 128-bit key, not individuals; its replay state is cleared when a socket
closes. This is an incremental protective boundary for the experimental
direct protocol, **not** full protection against hostile participants,
malicious signed assets or the retained native engine's other RCE surfaces.


**2026-11-12 direct-wire hardening:** v3 authenticates the sender role in
addition to packet bytes, so a captured client datagram cannot be replayed as
a server datagram (or vice versa). Keyed v2 is rejected outright; v1 remains
loopback-only and no-key. Tests verify reflection, tampering, replay, and
downgrade refusal. This is not a per-session handshake or a claim that native
Store lobby parsers have been hardened.

## P0043: socket-level loopback enforcement for no-key direct sessions

The original local-only v1 transport rejected non-loopback datagrams after
`recvfrom`, but still allowed a listener to bind `0.0.0.0` (all network
interfaces). P0043 moves the boundary to the OS socket: an unkeyed wildcard
bind is implemented as `127.0.0.1`, and any explicitly non-loopback bind
address without a key fails. Only configured shared-key v3 sessions can
listen on all interfaces. `tests/direct/transport.py` sends an otherwise
valid v1 packet to a second loopback destination (`127.0.0.2`) and asserts
it is not delivered, while `127.0.0.1` continues to work.

This complements—but does not replace—the receive-side MAC, packet-size and
replay checks. The shared network key must be configured on both parties
before non-local traffic is exposed; private transport authentication is not
a substitute for checking in-engine lobby/command authorization.

## P0044: replay history retained on same-host re-selection

Previously `Iw6DirectSelectPeer` cleared the entire client replay bitmap on
every successful selection, including repeated selection of the **same**
authenticated server. A captured valid server-to-client datagram could thus
be accepted again on the same live socket if the peer was re-selected.
The enhanced transport now remembers the endpoint associated with its
replay bitmap separately from the currently selected endpoint. A repeated
selection—or an invalid selection followed by the same server—preserves the
old bitmap; moving to a different server starts a fresh bitmap.

`tests/direct/reselect_replay.py` compiles the actual enhanced transport,
constructs valid v3 packets using the compiled directional MAC, and exercises
normal delivery, replay rejection, same-peer selection, invalid selection,
and a new endpoint. This protects only the lifetime of an open socket;
reopening a socket, changing keys and cross-process replay still need an
explicit fresh session handshake/nonce before network-wide exposure.
