// server_mp/sv_snapshot_mp.cpp (Store build): how a snapshot goes out and when the client's next one is due, and the
// archive the kill cam plays from. Names, prototypes and line numbers from the PS4 server's PDB, whose code is the same.

#include <string.h>

#include "server_mp/server_mp.h"

#include "iw6_static.h"
#define IW6_SOURCE "server_mp/sv_snapshot_mp.cpp"

#define MAX_SNAPSHOT_RATE 25000        // bytes a second, whatever the client asks for
#define MAX_PACKET_PAYLOAD 0x4EE       // a fragment's size: a longer message counts as one fragment
#define PACKET_OVERHEAD 48
#define MAX_UNCOMPRESSED_ZLIB 0x4000   // longer messages go out Huffman-coded (name unknown)

// SV_RateMsec, inlined: the milliseconds a message takes at the client's rate
static inline int SV_RateMsec(const client_t *client, int messageSize)
{
	if (!client->rate)
		return 0;
	if (messageSize > MAX_PACKET_PAYLOAD)
		messageSize = MAX_PACKET_PAYLOAD;
	const int rate = client->rate > MAX_SNAPSHOT_RATE ? MAX_SNAPSHOT_RATE : client->rate;
	return (messageSize + PACKET_OVERHEAD) * 1000 / rate;
}

// Store 1404D0F30 (PS4 PDB SV_SendMessageToClient, server_mp/sv_snapshot_mp.cpp:2406). Compresses and sends a message,
// and sets when the client's next one is due: a local client's sv_local_client_snapshot_msec later (-1: every frame),
// another's sv_remote_client_snapshot_msec (100 by default, so 10 a second) or as long as its rate needs, twice as long
// each time while it acknowledges nothing, and at least a second while it isn't in the game.
void SV_SendMessageToClient(msg_t *msg, client_t *client)
{
	LargeLocal compressedBuf_large_local(0x20000);
	unsigned char *compressedBuf = (unsigned char *)compressedBuf_large_local.GetBuf();
	const bool active = client->state == CS_ACTIVE;

	// the first long (the last client command) goes out as it is; its top bit says how the rest is compressed
	const unsigned int lastClientCommand = *(const unsigned int *)msg->data;
	int compressedSize;
	if ((msg->useZlib || msg->cursize > sv_zlib_threshold->current.integer) && msg->cursize < MAX_UNCOMPRESSED_ZLIB)
	{
		*(unsigned int *)compressedBuf = lastClientCommand | 0x80000000;
		msg->useZlib = 1;
		compressedSize = MemFile_WriteCompressedData(msg->data + 4, msg->cursize - 4, compressedBuf + 4, 0x1FFFC);
	}
	else
	{
		*(unsigned int *)compressedBuf = lastClientCommand & 0x7FFFFFFF;
		msg->useZlib = 0;
		compressedSize = MSG_WriteBitsCompress(active, msg->data + 4, compressedBuf + 4, msg->cursize - 4);
	}
	compressedSize += 4;

	serverFrame_t *frame = &client->frames[client->netchan_outgoingSequence & svs_packetBackupMask];
	if (client->dropReason)
		SV_DropClient(client, client->dropReason, true);

	// record information about the message
	frame->messageSize = compressedSize;
	frame->messageSent = Sys_Milliseconds();
	frame->messageOut = client->netchan_outgoingSequence;
	frame->messageAcked = -1;
	const unsigned int sent = client->sendMessageCount & 31;
	client->sentMessage[sent] = client->netchan_outgoingSequence;
	client->wasKillcam[sent] = client->gentity && client->gentity->client->inKillcam;
	const int unacknowledged = client->netchan_outgoingSequence - client->deltaMessage;
	++client->sendMessageCount;

	// send the datagram
	SV_Netchan_Transmit(client, compressedBuf, compressedSize);
	if (client->testClient)
		client->reliableAcknowledge = client->reliableSequence;

	// set nextSnapshotTime based on rate and requested number of updates
	const int interval = sv_remote_client_snapshot_msec->current.integer;
	if (client->netchan_remoteAddress_type == NA_LOOPBACK)
	{
		client->nextSnapshotTime = sv_local_client_snapshot_msec->current.integer + svs_time;
	}
	else if (client->state == CS_ACTIVE && client->deltaMessage >= 0 && unacknowledged >= svs_packetBackupCount)
	{
		client->nextSnapshotTime = svs_time + (client->netchan_unsentFragments ? interval : client->snapshotBackoffCount * interval);
		client->snapshotBackoffCount = client->snapshotBackoffCount * 2 > 0xFF ? 0x100 : client->snapshotBackoffCount * 2;
	}
	else
	{
		client->snapshotBackoffCount = 1;
		const int rateMsec = SV_RateMsec(client, compressedSize);
		client->rateDelayed = rateMsec >= interval;
		client->nextSnapshotTime = svs_time + (rateMsec >= interval ? rateMsec : interval);
		if (client->state != CS_ACTIVE && client->nextSnapshotTime < svs_time + 1000)
			client->nextSnapshotTime = svs_time + 1000;
	}
}

// ==== the archive ====

#define ARCHIVED_SNAPSHOT_FRAMES 1200          // 60 seconds at 20 a second
#define ARCHIVED_SNAPSHOT_BUFFER_SIZE 0x400000

struct archivedSnapshot_t
{
	int start;
	int size;
};

IW6_STATIC msg_t g_archiveMsg IW6_AT("", "g_archiveMsg");
extern int svs_archive_nextArchivedSnapshotBuffer;
extern int svs_archive_nextArchivedSnapshotFrames;
extern archivedSnapshot_t svs_archive_archivedSnapshotFrames[ARCHIVED_SNAPSHOT_FRAMES];
extern unsigned char svs_archive_archivedSnapshotBuffer[ARCHIVED_SNAPSHOT_BUFFER_SIZE];
extern int svs_nextCachedSnapshotFrames, svs_nextCachedSnapshotEntities, svs_nextCachedSnapshotClients;
extern int svs_archivedEntityCount, svs_nextCachedSnapshotAgents, svs_scriptableSnapshots_cachedSnapNextIndex;
extern int svsHeader_nextCachedSnapshotFrames, svsHeader_nextCachedSnapshotEntities, svsHeader_nextCachedSnapshotClients;
extern int svsHeader_archivedEntityCount, svsHeader_nextCachedSnapshotAgents, svsHeader_scriptables_cachedSnapNextIndex;

int SV_ArchiveEnabled();             // server_mp/sv_snapshot_caching.cpp
void SV_ArchiveSnapshot(msg_t *msg);  // server_mp/sv_archive_mp.cpp

// PS4 PDB SV_AddArchiveSnapshot (server_mp/sv_snapshot_mp.cpp), inlined in the Store build
static inline void SV_AddArchiveSnapshot(const msg_t *msg)
{
	if (sv_state != 2 || !SV_ArchiveEnabled() || msg->overflowed)
		return;
	archivedSnapshot_t *frame = &svs_archive_archivedSnapshotFrames[svs_archive_nextArchivedSnapshotFrames % ARCHIVED_SNAPSHOT_FRAMES];
	frame->start = svs_archive_nextArchivedSnapshotBuffer;
	frame->size = msg->cursize;

	const int at = svs_archive_nextArchivedSnapshotBuffer % ARCHIVED_SNAPSHOT_BUFFER_SIZE;
	svs_archive_nextArchivedSnapshotBuffer = (msg->cursize + svs_archive_nextArchivedSnapshotBuffer) % (40 * ARCHIVED_SNAPSHOT_BUFFER_SIZE);
	const int room = ARCHIVED_SNAPSHOT_BUFFER_SIZE - at;
	if (msg->cursize > room)
	{
		memcpy(&svs_archive_archivedSnapshotBuffer[at], msg->data, room);
		memcpy(svs_archive_archivedSnapshotBuffer, msg->data + room, msg->cursize - room);
	}
	else
	{
		memcpy(&svs_archive_archivedSnapshotBuffer[at], msg->data, msg->cursize);
	}
	if (++svs_archive_nextArchivedSnapshotFrames >= 0x7FFFFFFE)
		Com_Error(ERR_FATAL, "\x1f" "svs.nextArchivedSnapshotFrames wrapped");
}

// Store 1404D1970 (PS4 PDB SV_UpdateArchiveSnapshot, server_mp/sv_snapshot_mp.cpp:2994). Writes the game frame into the
// archive the kill cam plays from (its readers count 20 frames a second), and takes back the counts of what the
// snapshots just sent have cached (SV_SetServerStaticHeader copied them out).
void SV_UpdateArchiveSnapshot()
{
	LargeLocal msgBuf_large_local(0x20000);
	unsigned char *msgBuf = (unsigned char *)msgBuf_large_local.GetBuf();
	if (sv_state == 2 && SV_ArchiveEnabled())
	{
		MSG_Init(&g_archiveMsg, msgBuf, 0x20000);
		SV_ArchiveSnapshot(&g_archiveMsg);
	}
	svs_nextCachedSnapshotFrames = svsHeader_nextCachedSnapshotFrames;
	svs_nextCachedSnapshotEntities = svsHeader_nextCachedSnapshotEntities;
	svs_nextCachedSnapshotClients = svsHeader_nextCachedSnapshotClients;
	svs_archivedEntityCount = svsHeader_archivedEntityCount;
	svs_nextCachedSnapshotAgents = svsHeader_nextCachedSnapshotAgents;
	svs_scriptableSnapshots_cachedSnapNextIndex = svsHeader_scriptables_cachedSnapNextIndex;
	SV_AddArchiveSnapshot(&g_archiveMsg);
}
