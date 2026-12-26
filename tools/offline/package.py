#!/usr/bin/env python3
"""Experimental Store MP startup package; never modifies the supplied original.

Imports keep their original IAT slots. New ILTs/descriptors split each original
provider into contiguous runs, so call sites and pointers need no rewriting.
"""
import argparse
import csv
import hashlib
import json
import re
import shutil
import struct
import sys
import tomllib
from pathlib import Path

import pefile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import symbols

BUILD = 'iw6mp64_MSStore_ship'
MAGIC = b'IW6OFFLINE1\0\0\x01\0\0\0'
PATCHES = {'P0005', 'P0006', 'P0007', 'P0008', 'P0010'}
# Vendor integrity/reporting service boundaries, independent of game UDP.
# These are startup-only removals, not successful integrity-response emulation.
VENDOR_TASKS = {
    0x1405F0A80: 'Iw6VendorTasksDisabled',  # LiveAntiCheat_Init
    0x1405EFD60: 'Iw6VendorTasksDisabled',  # banCheck command / service query
    0x1405F0AB0: 'Iw6VendorTasksDisabled',  # challenge queue ingestion
    0x1405EFAC0: 'Iw6VendorChallengeUnavailable',  # memory-hash collector
    0x1405F0D50: 'Iw6VendorChallengeUnavailable',  # challenge processing
    0x1405F10E0: 'Iw6VendorTasksDisabled',  # pump
    0x1405F1AB0: 'Iw6VendorTasksDisabled',  # validation-infraction reporting
    0x1405F2230: 'Iw6VendorTasksDisabled',  # automatic update/query
    0x1405F2280: 'Iw6VendorTasksDisabled',  # response blob construction
    0x1405F24F0: 'Iw6VendorTasksDisabled',  # pending SDK submissions
}
LOCAL_FILES = {0x140548F90: 'Iw6LocalGameDirectory'}
# C exports adapt the reviewed Win64 ABI without claiming original source names.
DIRECT = {
    # S23/B0036: Store R_EnumDisplayModes trusts oversized DXGI mode counts.
    0x14062FC90: 'Iw6SecureEnumDisplayModes',
    # S17/B0009: verified cross-build Store match candidates, NOT reference VAs.
    # Matcher: analysis/iw6mp64_MSStore_ship/match/functions.tsv.
    # bind_swap and unbind are registered by name (0.89 confidence);
    # bind is the only unmatched caller of Key_StringToKeynum (0.75).
    # Native redirect does not use the PS4 reference addresses.
    0x1403106D0: 'Iw6SecureBind',
    0x140310D20: 'Iw6SecureSwapBind',
    0x140310EB0: 'Iw6SecureUnbind',
    # S20/B0025: never enter the original fixed-buffer SOCKS credential parser.
    0x14054F5B0: 'Iw6DirectDisableSocks',
    0x140245440: 'Iw6DirectNoXboxLicenseRefresh',  # Store LUI callback
    # P0024: local-session eligibility, not Xbox account/licence eligibility.
    0x14054B1B0: 'Iw6DirectLocalPlayReady',
    0x14054B290: 'Iw6DirectLocalPlayReady',
    0x1401A7DB0: 'Iw6DirectPlayerName',
    0x1401A7E10: 'Iw6DirectPlayerId',
    0x14054C360: 'Iw6DirectPlayerId',
    0x14054C0F0: 'Iw6DirectPlayerIdText',
    0x14054F200: 'Iw6DirectInit',
    0x14054F960: 'Iw6DirectGetPacket',
    0x14054FB70: 'Iw6DirectSendPacket',
    0x140469E70: 'Iw6DirectCompare',
    0x140469EC0: 'Iw6DirectCompare',
    0x140469F20: 'Iw6DirectCompare',
    0x1405A8830: 'Iw6DirectHandleState',
    0x1405A8980: 'Iw6DirectAddressState',
    0x1405A9E50: 'Iw6DirectIgnoreHandle',
    0x1405A87E0: 'Iw6DirectIgnoreHandle',
    # P0061: the player's stats are local files; Demonware's user storage never answers here.
    0x14045DC40: 'Iw6LocalDownloadStats',
    0x1405D9200: 'Iw6LocalFetchFileComplete',
    0x14044EF90: 'Iw6LocalGetStats',
    0x14044B8A0: 'Iw6LocalCacheStats',
    0x14045E9B0: 'Iw6LocalSaveStats',
    0x140548F80: 'Iw6DirectHomePath',  # P0062
}
# The enhancements the game runs (records/patches.tsv). An enhanced function that isn't here is only linked: the
# game goes on calling the original.
ENHANCED = {
    # P0001, P0002: aim with raw input only, in MW2019 units. All of them or none: with some missing, the view turns
    # with the cursor or at the wrong rate.
    0x14054ACD0: '?IN_Init@@YAXXZ',   # starts raw input, registers m_sens and m_invertPitch
    0x14054A790: '?IN_Frame@@YAXXZ',  # the faithful function; the IN_MouseMove inlined in the original is the enhanced one
    0x14030DC20: '?CL_MouseMove@@YAXW4LocalClientNum_t@@PEAUusercmd_s@@M@Z',
    0x14030D3C0: '?CL_GetMouseMovement@@YAXPEAUclientActive_t@@PEAM1@Z',
    # P0013: com_maxfps up to 1000. P0026: the clock, from microseconds.
    0x140460F80: '?Com_InitDvars@@YAXXZ',
    0x14054FE20: '?Sys_Milliseconds@@YAHXZ',
    # P0080: the frame cap to the microsecond (on P0026's clock, with P0013's range)
    0x140460400: '?Com_Frame_Try_Block_Function@@YAXXZ',
    # P0014 to P0017, P0026 to P0028: the client in 5 ms ticks at any frame rate, drawn at the render time. All of them
    # or none: they hand each other the tick's state.
    0x14030BB00: '?CL_CreateNewCommands@@YAXW4LocalClientNum_t@@@Z',
    0x140316290: '?sub_140316290@@YAXHM@Z',  # the client's clock (cls.realtime)
    0x1402E7860: '?CG_DrawActiveFrame@@YAHW4LocalClientNum_t@@HW4DemoType@@W4CubemapShot@@HHH@Z',
    0x1402B5B70: '?CG_SetFrameInterpolation@@YAXW4LocalClientNum_t@@@Z',
    0x1402D2480: '?CG_PredictPlayerState@@YAXW4LocalClientNum_t@@@Z',
    0x1402D3170: '?CG_SavePlayerState@@YAXW4LocalClientNum_t@@@Z',
    0x1402D2410: '?sub_1402D2410@@YAXXZ',
    0x1402F38B0: '?CG_AddViewWeapon@@YAXW4LocalClientNum_t@@@Z',
    0x1402FB790: '?sub_1402FB790@@YAXXZ',
    0x1402AA2A0: '?sub_1402AA2A0@@YAXW4LocalClientNum_t@@@Z',
    0x1406AD9E0: '?sub_1406AD9E0@@YAXH@Z',   # the doppler's smoothing
    # P0063: zlib 1.4 for both copies of zlib 1.1.4. All three of a copy or none: they share the stream's state.
    0x140695CC0: 'db_inflateInit2_',  # fastfiles
    0x140695810: 'db_inflate',
    0x140695C60: 'db_inflateEnd',
    0x14056D7D0: 'inflateInit2_',     # .iwd files, saves, network messages
    0x14056D320: 'inflate',
    0x14056D770: 'inflateEnd',
    0x14056B640: 'deflateInit2_',
    0x14056B220: 'deflate',
    0x14056B570: 'deflateEnd',
    # P0064: FLAC 1.5.0 for streamed sounds. All of them or none: a decoder belongs to the library that made it.
    0x1406CADC0: 'FLAC__stream_decoder_new',
    0x1406CA750: 'FLAC__stream_decoder_delete',
    0x1406CAA70: 'FLAC__stream_decoder_init_stream',
    0x1406CB340: 'FLAC__stream_decoder_set_metadata_respond',
    0x1406CB160: 'FLAC__stream_decoder_process_until_end_of_metadata',
    0x1406CB090: 'FLAC__stream_decoder_process_single',
    0x1406CA9F0: 'FLAC__stream_decoder_get_decode_position',
    0x1406CB1F0: 'FLAC__stream_decoder_reset',
    # P0066: libtomcrypt 1.18.2 and libtommath 1.3.0 for RSA and elliptic curve keys. All of a kind or none: they share
    # the key.
    0x14078A070: 'rsa_import',        # signed fastfiles, bdRSAKey
    0x140789D70: 'rsa_verify_hash_ex',
    0x1407E27F0: 'rsa_encrypt_key_ex',
    0x140789D20: 'rsa_free',
    0x1407E29A0: 'ecc_make_key',      # bdECCKey
    0x1407E2CC0: 'ecc_export',
    0x1407E2C90: 'ecc_free',
    # P0067: libjpeg-turbo 3.2.2 for downloaded pictures. Both: the size decides whether the picture is decoded.
    0x140699D30: '?sub_140699D30@@YAHPEBXHPEAH11@Z',  # the size
    0x14069A620: '?sub_14069A620@@YAPEAXPEBXHPEAXHHHHHIHHP6AXXZ2@Z',  # into the texture
    # P0065: voice chat is Opus at 48 kHz. All of them or none, with the two calls below: the packets, the buffers and
    # the format are one.
    0x140435A20: '?Decode_Init@@YA_NH@Z',
    0x140435BF0: '?Encode_Init@@YA_NH@Z',
    0x140436470: '?Record_QueueAudioDataForEncoding@@YAHPEAUaudioSample_t@@@Z',
    0x140551A10: '?Voice_IncomingVoiceData@@YAHPEBUSessionData@@HPEAEH@Z',
    0x140436970: '?DSOUNDRecord_NewSample@@YAPEAUdsound_sample_t@@XZ',
    0x140435EF0: '?DSound_NewSample@@YAPEAUdsound_sample_t@@XZ',
    0x140435FF0: '?DSound_SampleFrame@@YAXPEAUdsound_sample_t@@@Z',
    0x140436A30: '?sub_140436A30@@YAHPEAUdsound_sample_t@@@Z',  # starts the microphone
    0x140436740: '?sub_140436740@@YAXXZ',                       # takes what it recorded
    # P0090: weapon delays exact at any step length
    0x140284D50: '?PM_Weapon_WeaponTimeAdjust@@YAHPEAUpmove_t@@PEAUpml_t@@W4PlayerHandIndex@@@Z',
    0x140273A90: '?Pmove@@YAXPEAUpmove_t@@@Z',
    # P0091: a packet every 8 ms at any frame rate
    0x14030E370: '?CL_SendCmd@@YAXW4LocalClientNum_t@@@Z',
    # P0092: 20 snapshots a second to remote clients, up to 100 with sv_snapshotRate (with Com_InitDvars above)
    0x1404D0F30: '?SV_SendMessageToClient@@YAXPEAUmsg_t@@PEAUclient_t@@@Z',
    0x1404D1970: '?SV_UpdateArchiveSnapshot@@YAXXZ',
    0x140462020: '?Com_ServerPacketEvent@@YAXXZ',
    # P0093, P0094: the dynamic vertex buffer's end, stale shader constants, a missing material texture
    0x14065D0B0: '?R_SetVertexData@@YAHPEAUGfxCmdBufState@@PEBXHH@Z',
    0x14065C170: '?sub_14065C170@@YA_NUGfxCmdBufContext@@PEBUMaterialShaderArgument@@PEA_K@Z',
    0x14065C920: '?R_SetPassShaderStableArguments@@YA_NUGfxCmdBufContext@@PEIBUMaterialShaderArgument@@I@Z',
    # P0095: Windows' recording levels are left alone (the gain and the mute: 140436470, with P0065)
    0x140550C40: '?Mixer_InitWaveInLineInfo@@YAXXZ',
    # P0096 to P0098: skinning matrices with SSE. All three: the original callers of 140640610 count on registers it leaves
    # alone, and compiled code doesn't promise that
    0x140640610: '?R_MultiplySkelMat@@YAXPEBUDObjSkelMat@@0PEAU1@@Z',
    0x1406408A0: '?R_SkinXModelCmd@@YAXPEAX@Z',
    0x14063FB50: '?sub_14063FB50@@YA_NPEAUGfxSkinBuffer@@PEAXHPEBUDObjAnimMat@@PEBHGG@Z',
    # P0138-P0140: skeleton transforms and root weights.
    0x140556990: '?CalcSkelRootBonesNoParentOrDuplicate@@YAXPEBUXModel@@PEAUDSkel@@HQEAH@Z',
    0x1405561D0: '?CalcSkelNonRootBones@@YAXPEBUXModel@@PEAUDSkel@@HQEAHQEBH3@Z',
    # P0133: regular subdivision patch preparation shared by both renderer builds.
    0x1401B3DC0: '?sub_1401B3DC0@@YAXPEAPEAUXSurfaceSubdivInfo@@PEAUXSurface@@@Z',
    # P0125-P0127, P0129-P0130: verified Store lighting, instances, matrix math and water.
    # The Vulkan build exports its own device implementations under the same names.
    0x1405316F0: '?MatrixMultiply44@@YAXQEAY03$$CBM0QEAY03M@Z',
    0x140531BD0: '?MatrixTranspose44@@YAXQEBMQEAM@Z',
    0x1406175F0: '??$R_DrawStaticModelArray_Instanced@$00@@YAXPEIAUGfxStaticModelDrawStream@@PEIAUGfxCmdBufPrimState@@@Z',
    0x1406178B0: '??$R_DrawStaticModelArray_Instanced@$01@@YAXPEIAUGfxStaticModelDrawStream@@PEIAUGfxCmdBufPrimState@@@Z',
    0x140617D10: '??$R_DrawStaticModelArray_Instanced@$02@@YAXPEIAUGfxStaticModelDrawStream@@PEIAUGfxCmdBufPrimState@@@Z',
    0x14063DCB0: '?sub_14063DCB0@@YAXPEBUGfxModelLightingUpdate@@I@Z',
    0x14066ABE0: '?R_UploadWaterTextureInternal@@YAXPEAX@Z',
    # P0070, P0071: the settings' ranges, defaults and what is saved
    0x14053D490: '?Dvar_RegisterBool@@YAPEBUdvar_t@@PEBD_NI0@Z',
    0x14053D570: '?Dvar_RegisterColor@@YAPEBUdvar_t@@PEBDMMMMI0@Z',
    0x14053D770: '?Dvar_RegisterEnum@@YAPEBUdvar_t@@PEBDQEBQEBDHI0@Z',
    0x14053D870: '?Dvar_RegisterFloat@@YAPEBUdvar_t@@PEBDMMMI0@Z',
    0x14053D9A0: '?Dvar_RegisterInt@@YAPEBUdvar_t@@PEBDHHHI0@Z',
    0x14053DDA0: '?Dvar_RegisterString@@YAPEBUdvar_t@@PEBD0I0@Z',
    0x14053DE70: '?Dvar_RegisterVec2@@YAPEBUdvar_t@@PEBDMMMMI0@Z',
    0x14053DF90: '?Dvar_RegisterVec3@@YAPEBUdvar_t@@PEBDMMMMMI0@Z',
    0x14053E0C0: '?Dvar_RegisterVec3Color@@YAPEBUdvar_t@@PEBDMMMMI0@Z',
    0x14053E1E0: '?Dvar_RegisterVec4@@YAPEBUdvar_t@@PEBDMMMMMMI0@Z',
    # P0077: the GDK isn't started, so it isn't shut down either (the game crashed as it closed)
    0x1401A1A30: '?sub_1401A1A30@@YAXXZ',
    # P0076: a match doesn't change the player's field of view scale
    0x14053EF60: '?Dvar_SetFromStringByNameFromSource@@YAPEBUdvar_t@@PEBD0W4DvarSetSource@@@Z',
    0x1402E8D20: '?CG_GetViewFov@@YAMW4LocalClientNum_t@@@Z',
    0x1402E9060: '?sub_1402E9060@@YAMXZ',
    # P0120: the font texture made for the screen's size (its texels are kept by the Vulkan build's Load_Texture)
    0x140629C70: '?R_RegisterFont@@YAPEAUFont_s@@PEBDH@Z',
    # P0072: frame caps for the menus and loading screens; P0073: the console (~), with P0070's descriptions
    0x14031B6A0: '?SCR_UpdateScreen@@YAXXZ',
    0x14030F710: '?CL_KeyEvent@@YAXW4LocalClientNum_t@@HHI@Z',
    0x14030F4B0: '?CL_CharEvent@@YAXW4LocalClientNum_t@@H@Z',
    0x140463CE0: '?Dvar_Command@@YAHXZ',
    0x140313C80: '?CL_ForwardCommandToServer@@YAXW4LocalClientNum_t@@PEBD@Z',
    # P0074: no build number over the menu; P0075: the enhanced settings in the options menus
    0x14050B110: '?UI_RefreshViewport@@YAXW4LocalClientNum_t@@@Z',
    0x140218A20: '?LUI_LoadLuaFile@@YA_NPEBDPEAUlua_State@@@Z',
    # Not 14030D4A0 (movement scaled by `sensitivity`): the enhanced CL_MouseMove calls its own version, and the
    # original's other caller, the remote-control input 14030DF50, needs the scaled one.
}
# P0062: Com_Init's command-line parser (inlined at 1404615DE) blanks every +command that doesn't start with one of
# the four prefixes in this table, so neither +set nor any other command was ever run. The last prefix becomes the
# empty string (140807245), which every command starts with. (va, original pointer, replacement pointer)
# fs_homepath's default (3 bytes, then padding) is the command line's.
STARTUP_COMMANDS = (0x1409991B0, 0x14085D550, 0x140807245)
# P0062: single calls sent to a function of ours, which calls the original itself. {call: (original target, export)}
CALLS = {
    0x14052E6AE: (0x14052C1A0, 'Iw6DirectAddHomeDirectory'),  # FS_Startup: fs_homepath's players2 is searched too
    # P0065: Live_Init's Dvar_RegisterInt calls for the voice messages a second, 100 and 20
    0x14054C49F: (0x14053D9A0, 'Iw6VoiceRegisterMessageLimit'),      # maxVoicePacketsPerSec
    0x14054C4CE: (0x14053D9A0, 'Iw6VoiceRegisterHostMessageLimit'),  # maxVoicePacketsPerSecForServer
}



def sha(data):
    return hashlib.sha256(data).hexdigest()


def align(n, a):
    return (n + a - 1) // a * a


def adapter(dll, name, ordinal=None, mode='offline'):
    dll = dll.lower()
    # P0035: two exact Win32 I/O forwards for the enhanced game, used for
    # opt-in native diagnostics. Offline-only diagnostic remains unchanged.
    if mode == 'direct' and dll == 'kernel32.dll':
        if name == 'CreateFileA': return 'Iw6TraceCreateFileA'
        if name == 'ReadFileEx': return 'Iw6TraceReadFileEx'
    if dll == 'xinput1_3.dll':
        # The pinned EXE imports these by ordinal. The XInput 1.3 export table
        # maps 2=GetState, 3=SetState, 4=GetCapabilities (not 1,2,3).
        return {2:'Iw6NoControllerState',3:'Iw6NoControllerVibration',
                4:'Iw6NoControllerCapabilities'}.get(ordinal) if name is None else {
                'XInputGetState':'Iw6NoControllerState',
                'XInputGetCapabilities':'Iw6NoControllerCapabilities',
                'XInputSetState':'Iw6NoControllerVibration'}.get(name)
    if dll == 'winhttp.dll':
        return 'Iw6DenyMinusOne' if name == 'WinHttpSetStatusCallback' else 'Iw6DenyNull'
    if dll == 'xcurl.dll':
        if name == 'curl_easy_strerror': return 'Iw6OfflineErrorText'
        if name in {'curl_global_init', 'curl_easy_setopt', 'curl_easy_getinfo'}: return 'Iw6DenyCurl'
        if name in {'curl_multi_add_handle', 'curl_multi_remove_handle', 'curl_multi_perform', 'curl_multi_poll'}: return 'Iw6DenyCurlMulti'
        return 'Iw6DenyNull'
    if dll == 'ws2_32.dll':
        if name in {'socket', 'WSASocketA', 'connect', 'send', 'sendto', 'WSASendTo', 'WSAIoctl'}: return 'Iw6DenySocket'
        if name == 'gethostbyname': return 'Iw6DenyDns'
        if name == 'getaddrinfo': return 'Iw6DenyAddrInfo'
    if dll == 'kernel32.dll':
        if name in {'LoadLibraryA', 'LoadLibraryW', 'LoadLibraryExA', 'LoadLibraryExW', 'GetProcAddress'}: return 'Iw6Offline' + name
        if name == 'LoadPackagedLibrary': return 'Iw6DenyNull'
        if name == 'CreateProcessA': return 'Iw6DenyNull'
    if dll == 'ole32.dll' and name == 'CoCreateInstance': return 'Iw6DenyCom'
    if dll == 'shell32.dll' and name == 'ShellExecuteA': return 'Iw6DenyStatus'
    if dll == 'advapi32.dll':
        if name == 'EventRegister': return 'Iw6DenyEventRegister'
        if name in {'EventWriteTransfer', 'EventSetInformation'}: return 'Iw6DenyStatus'
    if dll.startswith('api-ms-win-crt-'):
        if name == 'system': return 'Iw6DenyMinusOne'
        if name == '_popen': return 'Iw6DenyNull'
    return None


def guards():
    """Only the explicitly reviewed vendor patches; never redirect all exports."""
    rows = list(csv.DictReader((ROOT / 'records/patches.tsv').open(), delimiter='\t'))
    addresses = set()
    for row in rows:
        if row['id'] in PATCHES:
            addresses.update(int(s, 16) for s in re.findall(r'\b140[0-9A-F]{6}\b', '\t'.join(row.values())))
    if len(addresses) != 31:
        raise ValueError('vendor guard profile changed; review the 31 entries')
    table = symbols.table(BUILD)
    return [(va, name) for va in sorted(addresses)
            for name, (addr, kind) in table.items() if addr == va and kind == 'function']


def transform(original, dll_bytes, mode='direct'):
    if mode not in {'offline', 'direct'}: raise ValueError('unknown package mode')
    cfg = tomllib.loads((ROOT / 'target.toml').read_text())
    expected = next(b['exe']['sha256'] for b in cfg['build'] if b['id'] == BUILD)
    if sha(original) != expected:
        raise ValueError('original does not match the pinned Store MP SHA-256')
    pe = pefile.PE(data=original)
    dll = pefile.PE(data=dll_bytes)
    if pe.OPTIONAL_HEADER.ImageBase != 0x140000000 or dll.OPTIONAL_HEADER.ImageBase != 0x180000000:
        raise ValueError('fixed image bases required')
    if dll.OPTIONAL_HEADER.AddressOfEntryPoint == 0 or dll.OPTIONAL_HEADER.DllCharacteristics & 0x40:
        raise ValueError('build the DLL using --offline (fixed base and bootstrap required)')
    exports = {e.name.decode(): dll.OPTIONAL_HEADER.ImageBase + e.address for e in dll.DIRECTORY_ENTRY_EXPORT.symbols if e.name}
    if not {'Iw6OfflineBootstrap', 'Iw6OfflineDllMain', 'Iw6DenySocket'} <= exports.keys():
        raise ValueError('offline exports missing')
    if ('Iw6DirectProfile' in exports) != (mode == 'direct'):
        raise ValueError('DLL build does not match requested offline/direct mode')
    if mode == 'direct' and 'Iw6DirectWireVersion' not in exports:
        raise ValueError('direct DLL lacks the custom wire-protocol boundary')
    if exports['Iw6OfflineDllMain'] != dll.OPTIONAL_HEADER.ImageBase + dll.OPTIONAL_HEADER.AddressOfEntryPoint:
        raise ValueError('DLL entry must be the offline attach guard')
    if any(d.VirtualAddress for d in [pe.OPTIONAL_HEADER.DATA_DIRECTORY[13]]):
        raise ValueError('unreviewed delay imports')
    data = bytearray(original)
    rva = align(max(s.VirtualAddress + max(s.Misc_VirtualSize, s.SizeOfRawData) for s in pe.sections), pe.OPTIONAL_HEADER.SectionAlignment)
    raw = align(len(data), pe.OPTIONAL_HEADER.FileAlignment)
    section_header = pe.sections[-1].get_file_offset() + 40
    if section_header + 40 > min(s.PointerToRawData for s in pe.sections if s.SizeOfRawData):
        raise ValueError('no section header space')
    payload = bytearray(MAGIC)
    def add(blob, alignment=1):
        payload.extend(b'\0' * (align(len(payload), alignment) - len(payload)))
        result = rva + len(payload)
        payload.extend(blob)
        return result
    def text(s): return add(s.encode('ascii') + b'\0')
    runs, redirected = [], []
    for desc in pe.DIRECTORY_ENTRY_IMPORT:
        provider = desc.dll.decode('ascii')
        current = None
        for imp in desc.imports:
            name = imp.name.decode('ascii') if imp.name else None
            replacement = adapter(provider, name, imp.ordinal, mode=mode)
            dest = 'recon.dll' if replacement else provider
            if current is None or current[0] != dest:
                current = [dest, imp.address - pe.OPTIONAL_HEADER.ImageBase, []]
                runs.append(current)
            if replacement:
                if replacement not in exports: raise ValueError('missing adapter ' + replacement)
                redirected.append({'provider': provider, 'name': name, 'ordinal': imp.ordinal,
                                   'iat_rva': imp.address - pe.OPTIONAL_HEADER.ImageBase, 'export': replacement})
            target = replacement or name
            thunk = add(b'\0\0' + target.encode('ascii') + b'\0', 2) if target else (1 << 63) | imp.ordinal
            current[2].append(thunk)
    # Explicit bootstrap import ensures recon.dll is loaded even if no guarded call runs.
    bootstrap_iat = add(b'\0' * 16, 8)
    runs.append(['recon.dll', bootstrap_iat, [add(b'\0\0Iw6OfflineBootstrap\0', 2)]])
    descriptors = bytearray()
    for provider, iat, thunks in runs:
        ilt = add(struct.pack('<' + 'Q' * (len(thunks) + 1), *thunks, 0), 8)
        descriptors.extend(struct.pack('<IIIII', ilt, 0, 0, text(provider), iat))
    imports_rva = add(descriptors + b'\0' * 20, 4)
    changes = []
    functions = {int(row['va'],16): int(row['size']) for row in csv.DictReader((ROOT / 'analysis' / BUILD / 'functions.tsv').open(), delimiter='\t')}
    targets = [(va, name) for va, name in guards() if name in exports]
    if len(targets) != 31 or len({va for va, _ in targets}) != 31:
        raise ValueError('missing or ambiguous guard symbols')
    targets.extend(sorted(VENDOR_TASKS.items()))
    targets.extend(sorted(LOCAL_FILES.items()))
    if mode == 'direct': targets.extend(sorted(DIRECT.items()))
    enhanced, installed = [], sorted(ENHANCED.items()) if mode == 'direct' else []
    for va, symbol in targets + installed:
        offset = pe.get_offset_from_rva(va - pe.OPTIONAL_HEADER.ImageBase)
        # A function shorter than the jump will do when only padding follows it.
        room = functions[va] >= 5 or not data[offset + functions[va]:offset + 5].strip(b'\xcc')
        if symbol not in exports or not room: raise ValueError('invalid guard ' + symbol)
        patch = b'\xe9' + struct.pack('<i', exports[symbol] - va - 5)
        (enhanced if (va, symbol) in installed else changes).append({'va': f'{va:09X}', 'symbol': symbol, 'export_va': f'{exports[symbol]:09X}', 'before': data[offset:offset+5].hex(), 'after': patch.hex()})
        data[offset:offset+5] = patch
    data_changes = []
    if mode == 'direct':
        va, before, after = STARTUP_COMMANDS
        offset = pe.get_offset_from_rva(va - pe.OPTIONAL_HEADER.ImageBase)
        if struct.unpack_from('<Q', data, offset)[0] != before or pe.get_data(after - pe.OPTIONAL_HEADER.ImageBase, 1) != b'\0':
            raise ValueError('unexpected start-up command table')
        struct.pack_into('<Q', data, offset, after)
        data_changes.append({'va': f'{va:09X}', 'before': f'{before:09X}', 'after': f'{after:09X}'})
    calls = []
    for va, (target, symbol) in sorted(CALLS.items()) if mode == 'direct' else ():
        offset = pe.get_offset_from_rva(va - pe.OPTIONAL_HEADER.ImageBase)
        if data[offset:offset+5] != b'\xe8' + struct.pack('<i', target - va - 5) or symbol not in exports:
            raise ValueError('unexpected call for ' + symbol)
        patch = b'\xe8' + struct.pack('<i', exports[symbol] - va - 5)
        calls.append({'va': f'{va:09X}', 'symbol': symbol, 'export_va': f'{exports[symbol]:09X}', 'before': data[offset:offset+5].hex(), 'after': patch.hex()})
        data[offset:offset+5] = patch
    raw_size = align(len(payload), pe.OPTIONAL_HEADER.FileAlignment)
    data.extend(b'\0' * (raw - len(data)))
    data.extend(payload + b'\0' * (raw_size - len(payload)))
    struct.pack_into('<8sIIIIIIHHI', data, section_header, b'.iw6off\0', len(payload), rva, raw_size, raw, 0, 0, 0, 0, 0xC0000040)
    def put(field, value, fmt='<I'):
        struct.pack_into(fmt, data, field, value)
    put(pe.FILE_HEADER.get_field_absolute_offset('NumberOfSections'), len(pe.sections)+1, '<H')
    put(pe.OPTIONAL_HEADER.get_field_absolute_offset('SizeOfImage'), align(rva + len(payload), pe.OPTIONAL_HEADER.SectionAlignment))
    put(pe.OPTIONAL_HEADER.get_field_absolute_offset('SizeOfInitializedData'), pe.OPTIONAL_HEADER.SizeOfInitializedData + raw_size)
    put(pe.OPTIONAL_HEADER.get_field_absolute_offset('DllCharacteristics'), pe.OPTIONAL_HEADER.DllCharacteristics & ~0x60, '<H')
    for index in (4, 11): # signature and bound imports no longer describe this copy
        put(pe.OPTIONAL_HEADER.DATA_DIRECTORY[index].get_file_offset(), 0, '<Q')
    struct.pack_into('<II', data, pe.OPTIONAL_HEADER.DATA_DIRECTORY[1].get_file_offset(), imports_rva, len(descriptors)+20)
    put(pe.OPTIONAL_HEADER.get_field_absolute_offset('CheckSum'), 0)
    put(pe.OPTIONAL_HEADER.get_field_absolute_offset('CheckSum'), pefile.PE(data=bytes(data)).generate_checksum())
    manifest = {'format': 1, 'mode': mode, 'build': BUILD, 'original_sha256': expected,
                'exe_name': 'iw6mp64_enhanced.exe' if mode == 'direct' else 'iw6mp64_offline.exe',
                'exe_sha256': sha(data), 'dll_sha256': sha(dll_bytes),
                'guards': changes, 'enhanced': enhanced, 'calls': calls, 'data': data_changes, 'imports': redirected,
                'native_launch_verified': False, 'whole_process_egress_verified': False,
                'game_join_verified': False,
                'wire_protocol': {'tag':'IW6D','version':1,'authenticated_version':3,'remote_requires_key':True} if mode == 'direct' else None}
    # Verify the final PE, not only the transformation plan. A missed IAT
    # redirect or lost GDK guard must fail before a package is published.
    from offline.detachment_audit import audit_package
    errors = audit_package(bytes(data), manifest, dll_bytes)
    if errors:
        raise ValueError('Known vendor boundary regression:\n' + '\n'.join(errors))
    return bytes(data), manifest


def package(original, dll, output, mode='direct'):
    dll_bytes = dll.read_bytes()
    patched, manifest = transform(original.read_bytes(), dll_bytes, mode)
    output.mkdir(parents=True, exist_ok=False)
    try:
        (output / manifest['exe_name']).write_bytes(patched)
        (output / 'recon.dll').write_bytes(dll_bytes)
        (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        for name in (() if mode == 'direct' else ('ConfigureSandbox.ps1', 'LaunchSandbox.ps1')):
            shutil.copyfile(ROOT / 'tools/offline' / name, output / name)
        if mode == 'direct':
            for name in ('LaunchDirect.ps1', 'ProbeStartup.ps1', 'native_smoke.py'):
                shutil.copyfile(ROOT / 'tools/direct' / name, output / name)
    except BaseException:
        shutil.rmtree(output)
        raise
    return manifest


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original', type=Path, required=True)
    parser.add_argument('--mode', choices=['offline','direct'], default='direct',
                        help='direct = canonical enhanced game; offline = isolated diagnostic')
    parser.add_argument('--dll', type=Path)
    parser.add_argument('--output', type=Path, required=True, help='new directory; must not exist')
    args = parser.parse_args()
    result = package(args.original, args.dll or ROOT / 'build' / BUILD /
                     ('enhanced' if args.mode == 'direct' else 'offline') / 'recon.dll',
                     args.output, args.mode)
    print(f"Packaged {len(result['guards'])} guard jumps, {len(result['enhanced'])} enhancement jumps and {len(result['imports'])} import redirects; native verification pending")
