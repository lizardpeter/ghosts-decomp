// groupvoice/record.cpp, enhanced (P0065): the microphone's samples, encoded by Opus and sent as soon as they are.
//
// The exe's function has Client_SendVoiceData and Encode_GetFrameSize as calls and keeps up to 10 packets, or 200 ms,
// before CL_WriteVoicePacket sends them (B0124). CL_WriteVoicePacket stays the exe's: "v", the talker, the players it
// is for, the number of packets, then each packet's size in a byte and the packet.
#include <stddef.h>
#include <string.h>

#include "client/client.h"
#include "groupvoice/dsound_voice.h"
#include "groupvoice/voice_codec.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

struct SessionData;

struct ClientVoicePacket_t
{
	unsigned char data[256];
	int dataSize;
};
static_assert(sizeof(ClientVoicePacket_t) == 0x104, "ClientVoicePacket_t");

// The local player's outgoing voice (voiceCommunication_t in the Xbox 360 client's PDB; the PC's packets are larger)
struct voiceCommunication_t
{
	ClientVoicePacket_t voicePackets[10];
	int voicePacketCount;
	int voicePacketLastTransmit;
	int packetsPerSec;            // messages sent since packetsPerSecStart
	int packetsPerSecStart;
};
static_assert(offsetof(voiceCommunication_t, voicePacketCount) == 0xA28, "voiceCommunication_t");

extern voiceCommunication_t cl_voiceCommunication;
extern float voice_current_voicelevel;  // the last block's average level: the voice meter, and talking without a key
extern float voice_current_scaler;      // winvoice_mic_scaler, 0.5 to 1.5, kept by Voice_GetLocalVoiceData

extern const dvar_t *winvoice_mic_mute;

void CL_WriteVoicePacket(LocalClientNum_t localClientNum);
bool Voice_IsLocalClientTalking(SessionData *session, LocalClientNum_t localClientNum);
bool sub_14031E760();  // cl_voice is on, `rate` is 5000 or more, and the player talks or has packets waiting

namespace {

enum
{
	// What the smallest thing a message passes through holds: the direct connection's 1262 bytes (enhanced/direct/
	// transport.cpp), before it the loopback queue's 0x4F0 and CL_WriteVoicePacket's own 0x800. The header takes 8
	// bytes, the out-of-band mark 4, and each packet a byte more than its size.
	MESSAGE_BYTES = 1200,
	MESSAGE_PACKETS = 10,
};

// The exe's own buffer for this (1469C4C40) has room for 640 samples; a frame is 960.
short s_partial[VOICE_FRAME_SAMPLES];
int s_partialSamples;

void SendQueued()
{
	if (cl_voiceCommunication.voicePacketCount <= 0)
		return;
	CL_WriteVoicePacket(LOCAL_CLIENT_0);
	cl_voiceCommunication.voicePacketCount = 0;
	cl_voiceCommunication.voicePacketLastTransmit = Sys_Milliseconds();
}

}  // namespace

// 140436470: scales the block by the microphone's gain and takes its average level; while the player talks, encodes it
// a frame at a time (what is left over waits in s_partial for the next block) and sends the packets.
// Returns the bytes encoded. B0127: a scaled sample is clipped to the 16-bit range instead of wrapping. What was left
// over when the player stopped talking isn't put before the next words. P0068: winvoice_mic_mute silences the block here,
// not the Windows device.
int Record_QueueAudioDataForEncoding(audioSample_t *sample)
{
	const int length = sample->lengthInSamples;
	short *const samples = reinterpret_cast<short *>(sample->buffer);
	voice_current_voicelevel = 0.0f;
	if (sample->bytesPerSample != 2 || length <= 0)
		return 0;
	if (winvoice_mic_mute->current.enabled)
	{
		memset(samples, 0, length * sizeof(short));
		s_partialSamples = 0;
		return 0;
	}
	float level = 0.0f;
	for (int i = 0; i < length; ++i)
	{
		int scaled = static_cast<int>(static_cast<float>(samples[i]) * voice_current_scaler);
		if (scaled > 32767)
			scaled = 32767;
		else if (scaled < -32768)
			scaled = -32768;
		samples[i] = static_cast<short>(scaled);
		level += static_cast<float>(scaled < 0 ? -scaled : scaled);
	}
	voice_current_voicelevel = level / static_cast<float>(length);

	if (!sub_14031E760() || !Voice_IsLocalClientTalking(nullptr, LOCAL_CLIENT_0))
	{
		s_partialSamples = 0;
		return 0;
	}

	int total = 0;
	int queued = 0;  // bytes of the message so far
	int partial = s_partialSamples;
	for (int offset = 0; offset < length;)
	{
		int copied = VOICE_FRAME_SAMPLES - partial;
		if (copied > length - offset)
			copied = length - offset;
		memcpy(s_partial + partial, samples + offset, copied * sizeof(short));
		offset += copied;
		partial += copied;
		if (partial < VOICE_FRAME_SAMPLES)
			break;
		partial = 0;
		unsigned char packet[VOICE_MAX_PACKET];
		const int encoded = VoiceCodec_Encode(s_partial, packet, sizeof(packet));
		if (encoded <= 0)
			continue;
		if (queued + encoded + 1 > MESSAGE_BYTES || cl_voiceCommunication.voicePacketCount >= MESSAGE_PACKETS)
		{
			SendQueued();
			queued = 0;
		}
		ClientVoicePacket_t &next = cl_voiceCommunication.voicePackets[cl_voiceCommunication.voicePacketCount++];
		memcpy(next.data, packet, encoded);
		next.dataSize = encoded;
		queued += encoded + 1;
		total += encoded;
	}
	s_partialSamples = partial;
	SendQueued();
	return total;
}
