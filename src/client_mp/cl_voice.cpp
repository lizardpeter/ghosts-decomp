// client_mp/cl_voice.cpp (Store build): the local player's outgoing voice packets. Names from the 360 client's PDB.

#include <string.h>

#include "groupvoice/groupvoice.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#define VOICE_TRANSMIT_MSEC 200
#define MAX_VOICE_PACKETS 10
#define VOICE_MIN_RATE 5000

extern const dvar_t *cl_voice;

// Sends the queued packets once 200 ms have passed since the last time or ten wait; inlined
static inline bool CL_SendQueuedVoice(LocalClientNum_t localClientNum)
{
	voiceCommunication_t *voice = &cl_voiceCommunication[0];
	if (Sys_Milliseconds() - voice->voicePacketLastTransmit < VOICE_TRANSMIT_MSEC && voice->voicePacketCount < MAX_VOICE_PACKETS)
		return false;
	if (voice->voicePacketCount <= 0)
		return false;
	CL_WriteVoicePacket(localClientNum);
	voice->voicePacketCount = 0;
	voice->voicePacketLastTransmit = Sys_Milliseconds();
	return true;
}

// Store 14031DFC0 (360 PDB CL_VoiceTransmit)
int CL_VoiceTransmit(LocalClientNum_t localClientNum)
{
	return CL_SendQueuedVoice(localClientNum);
}

// Store 14031E6C0 (Black Ops 2 Client_SendVoiceData). Queues an encoded frame; more than a packet's 256 bytes would run
// into the next one (Speex at quality 3 gives 38 at the most)
int Client_SendVoiceData(int length, const void *data)
{
	if (length > 0)
	{
		ClientVoicePacket_s *packet = &cl_voiceCommunication[0].voicePackets[cl_voiceCommunication[0].voicePacketCount];
		memcpy(packet->data, data, length);
		packet->dataSize = length;
		++cl_voiceCommunication[0].voicePacketCount;
		CL_SendQueuedVoice(LOCAL_CLIENT_0);
	}
	return length;
}

// Store 14031E760 (360 PDB CL_IsUsingVoice): voice is on, the connection's rate allows it, and there is something to send
bool CL_IsUsingVoice(LocalClientNum_t)
{
	if (!cl_voice->current.enabled || Dvar_GetInt("rate") < VOICE_MIN_RATE)
		return false;
	return Voice_IsLocalClientTalking(nullptr, LOCAL_CLIENT_0) || cl_voiceCommunication[0].voicePacketCount;
}
