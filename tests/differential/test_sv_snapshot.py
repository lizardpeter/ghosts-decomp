"""Differential cases for the server's network loop and snapshot pacing against the Store build: Com_ServerPacketEvent
(qcommon/common.cpp), SV_SendMessageToClient and SV_UpdateArchiveSnapshot (server_mp/sv_snapshot_mp.cpp).

The packet sources hand out a random number of packets with distinct addresses; the packet handler, the client thinks
and the block test are fakes that log their arguments. A client is random memory with the fields SV_SendMessageToClient
decides by set to values around its limits (rates, the 0x4EE and 0x4000 sizes, the packet ring's 8 and 16, the backoff's
0x100). The compressors, SV_Netchan_Transmit and SV_DropClient are fakes that log what they are given and change what
the real ones can (the channel's sequence, unsent fragments, the drop's state); the archive writer fills the message
with a size around the archive buffer's end.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RCX, UC_X86_REG_RDX

import test_common
from syms import static, va
from test_common import LARGE_BUF, _log, _source, state
from win32_display import CURRENT, log_value

STORE = "iw6mp64_MSStore_ship"
CLIENT = 0x510000        # a client_t in scratch memory (0x83568 bytes)
GENT, PLAYER, MSGDATA = 0x5A0000, 0x5A1000, 0x5A8000
LARGE = {k: test_common.FAKES[k] for k in ("??0LargeLocal@@QEAA@_K@Z", "?GetBuf@LargeLocal@@QEAAPEAXXZ", "??1LargeLocal@@QEAA@XZ")}
CLOCK = "?Sys_Milliseconds@@YAHXZ"


def _i(mu, reg):
    return struct.unpack("<i", struct.pack("<I", mu.reg_read(reg) & 0xFFFFFFFF))[0]


def _dvar(w, name, value, fmt="<i"):
    d = w.alloc(bytes(0x60))
    w.write(d + 0x10, struct.pack(fmt, value))
    w.u64(va(name), d)


# --- Com_ServerPacketEvent -----------------------------------------------------------------------------------------

def _packet_event(mu):
    m = CURRENT["m"]
    adr, msg = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX)
    m.observed.append(("call", "SV_PacketEvent", bytes(mu.mem_read(adr, 16)), bytes(mu.mem_read(msg + 8, 8)),
                       bytes(mu.mem_read(msg + 0x18, 8))))
    return 0


def _loop(r):
    packets = {"NET_GetServerPacket": r.choice([0, 0, 1, 3]), "NET_GetLoopPacket": r.choice([0, 1, 2])}
    running, block = r.choice([0, 1, 1, 1]), r.choice([0, 0, 1])
    time = r.choice([0, 1000, 50000, r.getrandbits(30)])
    stop = time + r.choice([-1000, -1, 0, 1, 199, 200, 201, 5000])

    def setup(w):
        CURRENT["m"] = w.m
        state.clear()
        state.update(packets)
        _dvar(w, "com_sv_running", running)
        w.write(va("svs_time"), struct.pack("<ii", time, stop))
    fakes = {**LARGE,
             "?NET_GetServerPacket@@YAHPEAUnetadr_s@@PEAUmsg_t@@@Z": _source("NET_GetServerPacket", UC_X86_REG_RCX, UC_X86_REG_RDX),
             "?NET_GetLoopPacket@@YAHW4netsrc_t@@PEAUnetadr_s@@PEAUmsg_t@@@Z": _source("NET_GetLoopPacket", UC_X86_REG_RDX, UC_X86_REG_R8),
             "?SV_PacketEvent@@YAXUnetadr_s@@PEAUmsg_t@@@Z": _packet_event,
             "?SV_ShouldDoBlockTest@@YAHXZ": _log("SV_ShouldDoBlockTest", "", block),
             "?SV_ProcessClientThinks@@YAXXZ": _log("SV_ProcessClientThinks", "")}
    return {"args": [], "setup": setup, "fakes": fakes}


# --- SV_SendMessageToClient ----------------------------------------------------------------------------------------

def _send(r):
    size = r.choice([5, 60, 400, 1199, 1200, 1201, 0x3FFF, 0x4000, 0x5000])
    data = bytes(r.getrandbits(8) for _ in range(16))
    msg = bytearray(0x38)
    struct.pack_into("<QQii", msg, 8, MSGDATA, 0, 0x20000, size)
    struct.pack_into("<i", msg, 0x30, r.choice([0, 0, 1]))
    seq = r.choice([0, 7, 8, 15, 16, 1000, r.getrandbits(30)])
    delta = r.choice([-1, seq, seq - 1, seq - 7, seq - 8, seq - 9, seq - 16, seq - 30])
    count, mask = r.choice([(8, 7), (16, 15)])
    compressed = r.choice([0, 40, 300, 0x4E9, 0x4EA, 0x4EB, 9000])
    fields = {0: r.choice([5, 5, 5, 1, 3, 4]), 8: delta, 0xC: r.getrandbits(8), 0x18: seq,
              0x28: r.choice([2, 4, 4, 4, 0]), 0x54: r.choice([0, 0, 1]), 0x800: r.choice([0, 31, 32, r.getrandbits(32)]),
              0xC20: r.getrandbits(31), 0xC24: r.getrandbits(31), 0x41E88: r.getrandbits(31),
              0x41E9C: r.choice([1, 2, 64, 127, 128, 200, 256]), 0x41EA0: r.choice([0, 1000, 5000, 24999, 25000, 25001, 99999]),
              0x41ECC: r.choice([0, 0, 1])}
    drop, gent, killcam = r.random() < 0.2, r.random() < 0.8, r.choice([0, 0, 1, 7])
    time = r.choice([0, 1000, r.getrandbits(30)])
    local, remote = r.choice([-1, 0, 50]), r.choice([50, 100, 100, 10])
    after = r.choice([None, None, 0, 1])  # unsent fragments the transmit leaves

    def setup(w):
        CURRENT["m"] = w.m
        mu = w.m.mu
        mu.mem_write(MSGDATA, data)
        for at, v in fields.items():
            mu.mem_write(CLIENT + at, struct.pack("<I", v & 0xFFFFFFFF))
        mu.mem_write(CLIENT + 0x818, struct.pack("<Q", va("svs_time") if drop else 0))
        mu.mem_write(CLIENT + 0x41E68, struct.pack("<Q", GENT if gent else 0))
        mu.mem_write(GENT + 0x168, struct.pack("<Q", PLAYER))
        mu.mem_write(PLAYER + 0x3330, struct.pack("<i", killcam))
        w.u32(va("svs_time"), time)
        w.u32(va("svs_packetBackupCount"), count)
        w.u32(va("svs_packetBackupMask"), mask)
        _dvar(w, "sv_local_client_snapshot_msec", local)
        _dvar(w, "sv_remote_client_snapshot_msec", remote)
        _dvar(w, "sv_zlib_threshold", 1200)

    def transmit(mu):
        m = CURRENT["m"]
        m.observed.append(("call", "SV_Netchan_Transmit", mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX),
                           _i(mu, UC_X86_REG_R8), bytes(mu.mem_read(LARGE_BUF, 4)), m_client(mu)))
        m._emulated_write(CLIENT + 0x18, struct.pack("<i", seq + 1))
        if after is not None:
            m._emulated_write(CLIENT + 0x54, struct.pack("<i", after))
        return 1

    def dropped(mu):
        CURRENT["m"].observed.append(("call", "SV_DropClient", mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX),
                                      mu.reg_read(UC_X86_REG_R8) & 0xFF))
        CURRENT["m"]._emulated_write(CLIENT, struct.pack("<i", 1))
        return 0

    # the client is scratch memory, which the harness doesn't compare: its fields are read back at the end
    def m_client(mu):
        return (bytes(mu.mem_read(CLIENT, 0xC40)), bytes(mu.mem_read(CLIENT + 0x4E9C8, 16 * 0x34B8)))

    def done(mu):
        CURRENT["m"].observed.append(("client", *m_client(mu), bytes(mu.mem_read(CLIENT + 0x41E60, 0x80))))
        return 0

    fakes = {**LARGE, "??1LargeLocal@@QEAA@XZ": done, CLOCK: lambda mu: 123456,
             "?SV_Netchan_Transmit@@YA_NPEAUclient_t@@PEAEH@Z": transmit,
             "?SV_DropClient@@YAXPEAUclient_t@@PEBD_N@Z": dropped,
             "?MSG_WriteBitsCompress@@YAH_NPEBEPEAEH@Z": _log("MSG_WriteBitsCompress", "bqqi", compressed),
             "?MemFile_WriteCompressedData@@YAHPEAEH0H@Z": _log("MemFile_WriteCompressedData", "qiqi", compressed)}
    return {"args": [bytes(msg), CLIENT], "setup": setup, "fakes": fakes}


# --- SV_UpdateArchiveSnapshot --------------------------------------------------------------------------------------

HEADER = ["svsHeader_nextCachedSnapshotFrames", "svsHeader_nextCachedSnapshotEntities", "svsHeader_nextCachedSnapshotClients",
          "svsHeader_archivedEntityCount", "svsHeader_nextCachedSnapshotAgents", "svsHeader_scriptables_cachedSnapNextIndex"]
SIZE = 0x400000


def _archive(r):
    game, enabled = r.choice([2, 2, 2, 0, 1]), r.choice([1, 1, 1, 0])
    size = r.choice([0, 1, 300, 4000])
    at = r.choice([0, 100, SIZE - 300, SIZE - 1, SIZE - 4000, SIZE - 299, 40 * SIZE - 300, 40 * SIZE - 1, 3 * SIZE + 5])
    frames = r.choice([0, 1, 1199, 1200, 5000, 0x7FFFFFFC, 0x7FFFFFFD])
    overflowed = r.choice([0, 0, 0, 1])
    counts = [r.getrandbits(31) for _ in HEADER]
    data = bytes(r.getrandbits(8) for _ in range(size))

    def setup(w):
        CURRENT["m"] = w.m
        w.u32(va("sv_state"), game)
        w.write(va("svs_archive_nextArchivedSnapshotBuffer"), struct.pack("<ii", at, frames))
        for name, v in zip(HEADER, counts):
            w.u32(va(name), v)

    def archive(mu):
        m, msg = CURRENT["m"], mu.reg_read(UC_X86_REG_RCX)
        m.observed.append(("call", "SV_ArchiveSnapshot", msg, bytes(mu.mem_read(msg + 8, 0x30))))
        m._emulated_write(LARGE_BUF, data)
        m._emulated_write(msg, struct.pack("<i", overflowed))
        m._emulated_write(msg + 0x1C, struct.pack("<i", size))
        return 0
    return {"args": [], "setup": setup,
            "fakes": {**LARGE, "?SV_ArchiveEnabled@@YAHXZ": _log("SV_ArchiveEnabled", "", enabled),
                      "?SV_ArchiveSnapshot@@YAXPEAUmsg_t@@@Z": archive,
                      "?Com_Error@@YAXW4errorParm_t@@PEBDZZ": _log("Com_Error", "is")}}


def _case(symbol, make, n, seed):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": "void", "inputs": [make(r) for _ in range(n)]}


CASES = [
    _case("?Com_ServerPacketEvent@@YAXXZ", _loop, 400, 4189),
    _case("?SV_SendMessageToClient@@YAXPEAUmsg_t@@PEAUclient_t@@@Z", _send, 2500, 2406),
    _case("?SV_UpdateArchiveSnapshot@@YAXXZ", _archive, 500, 2994),
]
