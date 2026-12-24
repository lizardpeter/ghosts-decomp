// server_mp/server_mp.h: the server's client, with the PS4 server PDB's field names at the Store build's offsets; only
// the fields the reconstructed code uses are spelled out. The Store build's svs and sv are not the PS4 server's structs
// (their fields are apart in memory), so their fields are separate globals here, named after them (svs_time is svs.time).
#pragma once

#include "bgame/bg_public.h"
#include "client_mp/client_mp.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

enum clientConnectState_t  // clientHeader_t::state
{
	CS_FREE = 0x0,
	CS_ZOMBIE = 0x1,
	CS_RECONNECTING = 0x2,
	CS_CONNECTED = 0x3,
	CS_CLIENTLOADING = 0x4,
	CS_ACTIVE = 0x5,
};

struct serverClientPlayer_t  // gclient_s: starts with the player state
{
	unsigned char unknown0[0x3330];
	int inKillcam;  // 0x3330: copied to client_t::wasKillcam for each message (name unknown; the PS4 PDB: sess.enterTime)
};

struct serverEntity_t  // gentity_s
{
	unsigned char unknown0[0x168];
	serverClientPlayer_t *client;
};

struct serverFrame_t  // clientSnapshot_t, 0x34B8 bytes
{
	unsigned char unknown0[0x3488];
	int messageSent;   // Sys_Milliseconds
	int messageOut;    // the sequence it went out with (names from the sizes' order in the PS4 PDB, *unverified*)
	int messageAcked;  // -1 until it is
	int messageSize;
	unsigned char unknown3498[0x34B8 - 0x3498];
};

struct client_t
{
	int state;  // clientConnectState_t
	int unknown4;
	int deltaMessage;
	int rateDelayed;
	int hasAckedBaselineData;
	int unknown14;
	int netchan_outgoingSequence;    // 0x18: netchan starts here
	unsigned char unknown1C[0x28 - 0x1C];
	netadrtype_t netchan_remoteAddress_type;
	unsigned char unknown2C[0x54 - 0x2C];
	int netchan_unsentFragments;
	unsigned char unknown58[0x700 - 0x58];
	int sentMessage[32];
	int wasKillcam[32];
	unsigned int sendMessageCount;
	unsigned char unknown804[0x818 - 0x804];
	const char *dropReason;
	unsigned char unknown820[0xC20 - 0x820];
	int reliableSequence;
	int reliableAcknowledge;
	unsigned char unknownC28[0x41E68 - 0xC28];
	serverEntity_t *gentity;
	unsigned char unknown41E70[0x41E88 - 0x41E70];
	int nextSnapshotTime;
	unsigned char unknown41E8C[0x41E9C - 0x41E8C];
	int snapshotBackoffCount;
	int rate;  // bytes a second, from the client's userinfo; 0: no limit
	unsigned char unknown41EA4[0x41ECC - 0x41EA4];
	int testClient;
	unsigned char unknown41ED0[0x4E9C8 - 0x41ED0];
	serverFrame_t frames[16];
	unsigned char unknown83548[0x83568 - 0x83548];
};
static_assert(__builtin_offsetof(client_t, sentMessage) == 0x700, "client_t layout (Store build)");
static_assert(__builtin_offsetof(client_t, dropReason) == 0x818, "client_t layout");
static_assert(__builtin_offsetof(client_t, nextSnapshotTime) == 0x41E88, "client_t layout");
static_assert(__builtin_offsetof(client_t, rate) == 0x41EA0, "client_t layout");
static_assert(__builtin_offsetof(client_t, frames) + 0x3488 == 0x14794 * 4, "client_t layout");
static_assert(sizeof(serverFrame_t) == 0xD2E * 4, "client_t layout");
static_assert(sizeof(client_t) == 0x83568, "client_t layout");

extern int svs_time;
extern int svs_loopbackProcessStopTime;
extern int svs_packetBackupCount;
extern int svs_packetBackupMask;
extern int sv_state;  // serverState_t: 2 SS_GAME

extern const dvar_t *sv_local_client_snapshot_msec;
extern const dvar_t *sv_remote_client_snapshot_msec;
extern const dvar_t *sv_zlib_threshold;
extern const dvar_t *com_sv_running;  // qcommon/common.cpp

void SV_DropClient(client_t *drop, const char *reason, bool tellThem);
bool SV_Netchan_Transmit(client_t *client, unsigned char *data, int length);
int MemFile_WriteCompressedData(unsigned char *from, int fromSize, unsigned char *to, int toSize);  // universal/memfile.cpp
