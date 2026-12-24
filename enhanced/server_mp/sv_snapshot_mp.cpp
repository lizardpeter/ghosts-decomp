// enhanced/server_mp/sv_snapshot_mp.cpp: more snapshots (records/patches.tsv P0092; docs/enhancement-engine.md).
//
// The original sends another machine's client a snapshot every sv_remote_client_snapshot_msec, 100 ms and never less
// than 50, at no more than 25000 bytes a second (B0172, B0173), though the game runs 20 frames a second and moves
// players on every command between them. Here:
// - a remote client gets a snapshot every game frame, 20 a second, as a local one does;
// - sv_snapshotRate above 20 adds rounds between game frames, sent by the server thread's network loop
//   (SV_SnapshotsBetweenFrames, from the enhanced Com_ServerPacketEvent) at frame time + k * 1000 / rate for each k the
//   time since the frame has passed, stamped with that time. A round is the original's SV_SendClientMessages without
//   the kill cam's archive, whose readers count 20 frames a second. A client watching a kill cam stays on game frames.
// - a client whose snapshots have half the ring (8 or 16) on their way unacknowledged gets game frames' snapshots only,
//   so a long round trip never runs out of snapshots to delta from;
// - the 25000 bytes a second cap is gone: a client's own rate below it still holds.
// What moves only in game frames (bots, vehicles) stands still between them, so the default rate stays 20.

#define SV_SendMessageToClient SV_SendMessageToClient_Original
#define SV_UpdateArchiveSnapshot SV_UpdateArchiveSnapshot_Original
#include "../../src/server_mp/sv_snapshot_mp.cpp"
#undef SV_SendMessageToClient
#undef SV_UpdateArchiveSnapshot

#define SV_FRAME_MSEC 50

extern int sv_levelTime;
extern int sv_timeResidual;
extern int svs_clientCount;
extern client_t svs_clients[];
extern int com_frameTime;
extern const dvar_t *sv_network_fps;

int G_GetClientArchiveTime(int clientNum);  // game_mp/g_main_mp.cpp
bool SV_IsMigrating();
void SV_SendClientMessages();

const dvar_t *sv_snapshotRate;

struct SnapshotRounds
{
	int frameTime;  // the game frame whose rounds these are
	int sent;       // the last round sent after it
	int sending;    // a round is being sent now
};
SnapshotRounds sv_snapshotRounds;

// On the main thread, from the enhanced Com_InitDvars
void SV_RegisterSnapshotRate()
{
	sv_snapshotRate = Dvar_RegisterInt("sv_snapshotRate", 20, 20, 100, DVAR_ARCHIVE,
		"Snapshots a second the host sends: 20 is one a game frame, more are sent between frames");
}

void SV_SendMessageToClient(msg_t *msg, client_t *client)
{
	const serverFrame_t *frame = &client->frames[client->netchan_outgoingSequence & svs_packetBackupMask];
	SV_SendMessageToClient_Original(msg, client);
	// the original's own rules for a local client, one that isn't in the game and one that acknowledges nothing
	if (client->netchan_remoteAddress_type == NA_LOOPBACK || client->state != CS_ACTIVE || client->snapshotBackoffCount != 1)
		return;

	const int frameTime = sv_snapshotRounds.sending ? sv_snapshotRounds.frameTime : svs_time;
	const bool everyRound = client->netchan_outgoingSequence - client->deltaMessage <= svs_packetBackupCount / 2;
	client->nextSnapshotTime = everyRound ? svs_time + 1 : frameTime + SV_FRAME_MSEC;
	client->rateDelayed = 0;
	if (client->rate && client->rate < MAX_SNAPSHOT_RATE)
	{
		const int rateMsec = SV_RateMsec(client, frame->messageSize);
		client->rateDelayed = rateMsec >= SV_FRAME_MSEC;
		if (client->nextSnapshotTime < svs_time + rateMsec)
			client->nextSnapshotTime = svs_time + rateMsec;
	}
}

void SV_UpdateArchiveSnapshot()
{
	if (!sv_snapshotRounds.sending)
	{
		SV_UpdateArchiveSnapshot_Original();
		return;
	}
	svs_nextCachedSnapshotFrames = svsHeader_nextCachedSnapshotFrames;
	svs_nextCachedSnapshotEntities = svsHeader_nextCachedSnapshotEntities;
	svs_nextCachedSnapshotClients = svsHeader_nextCachedSnapshotClients;
	svs_archivedEntityCount = svsHeader_archivedEntityCount;
	svs_nextCachedSnapshotAgents = svsHeader_nextCachedSnapshotAgents;
	svs_scriptableSnapshots_cachedSnapNextIndex = svsHeader_scriptables_cachedSnapNextIndex;
}

// The round due between game frames, if any. On the server thread, in its network loop: the main thread is outside
// SV_Frame's hand-over, and svs.time has caught up with sv.levelTime, so no game frame is due.
void SV_SnapshotsBetweenFrames()
{
	if (!sv_snapshotRate || !com_sv_running->current.enabled || sv_state != 2 || SV_IsMigrating() || svs_time != sv_levelTime)
		return;
	const int rate = sv_snapshotRate->current.integer;
	if (rate <= 1000 / SV_FRAME_MSEC)
		return;
	if (sv_snapshotRounds.frameTime != svs_time)
	{
		sv_snapshotRounds.frameTime = svs_time;
		sv_snapshotRounds.sent = 0;
	}
	// The main thread counts time into sv.timeResidual once a frame of its own; the real time since then comes on top
	int elapsed = sv_timeResidual + (Sys_Milliseconds() - com_frameTime);
	if (elapsed > SV_FRAME_MSEC - 1)
		elapsed = SV_FRAME_MSEC - 1;
	if (elapsed <= 0)
		return;
	const int due = elapsed * rate / 1000;
	const int offset = due * 1000 / rate;
	if (due <= sv_snapshotRounds.sent || offset <= 0)
		return;
	sv_snapshotRounds.sent = due;

	const int frameTime = svs_time;
	for (int i = 0; i < svs_clientCount; ++i)
	{
		client_t *client = &svs_clients[i];
		if (client->state == CS_ACTIVE && client->nextSnapshotTime < frameTime + SV_FRAME_MSEC && G_GetClientArchiveTime(i))
			client->nextSnapshotTime = frameTime + SV_FRAME_MSEC;
	}
	sv_snapshotRounds.sending = 1;
	svs_time = frameTime + offset;
	SV_SendClientMessages();
	svs_time = frameTime;
	sv_snapshotRounds.sending = 0;
}

// The network loop runs sv_network_fps times a second (50 by default, 200 at most), so a remote player's command waited
// up to 20 ms to be run and rounds above 50 a second had no turn. The server thread reads the value every time round.
// Set through the engine: the dvars are under its integrity check (data_validation_enabled, 14017AB80), which ends the
// game when one changes any other way.
void SV_FastNetworkLoop()
{
	if (sv_network_fps->current.integer < 200)
		Dvar_SetInt(sv_network_fps, 200);
}
