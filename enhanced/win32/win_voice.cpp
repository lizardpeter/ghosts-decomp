// win32/win_voice.cpp, enhanced (P0065): a player's voice packets decoded by that player's own decoder, and the limits
// on voice messages. Voice_Init, Voice_GetLocalVoiceData, Voice_Playback and Voice_Shutdown stay the exe's.
#include <stdio.h>

#include "groupvoice/dsound_voice.h"
#include "groupvoice/voice_codec.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

struct SessionData;

#define VOICE_STATIC(name) __asm__("iw6s@win32/win_voice.cpp@@" #name)

extern dsound_sample_t *s_clientSamples[VOICE_MAX_CLIENTS] VOICE_STATIC(s_clientSamples);
extern int s_clientTalkTime[VOICE_MAX_CLIENTS] VOICE_STATIC(s_clientTalkTime);  // the HUD's "is talking" for 300 ms
extern bool playing VOICE_STATIC(playing);
extern const dvar_t *winvoice_save_voice;

// 140551A10: CL_VoicePacket (14031DC80) calls it for each packet of a message, CL_WriteVoicePacket (14031E380) with
// winvoice_loopback. A packet is one Opus frame here, any frame lost before it made up for.
int Voice_IncomingVoiceData(const SessionData *, int talker, unsigned char *data, int packetDataSize)
{
	short decodedData[VOICE_FRAME_SAMPLES * (VOICE_MAX_CONCEALED + 1)];
	if (talker < 0 || talker >= VOICE_MAX_CLIENTS || !s_clientSamples[talker])
		return 0;
	playing = true;
	const int now = Sys_Milliseconds();
	s_clientTalkTime[talker] = now;
	const int samples = VoiceCodec_Decode(talker, data, packetDataSize, now, decodedData);
	if (samples > 0)
		VoicePlayback_Write(s_clientSamples[talker], decodedData, samples);
	if (samples > 0 && winvoice_save_voice->current.enabled)
	{
		FILE *const file = fopen("voice.wav", "ab");
		if (file)
		{
			fwrite(decodedData, samples * sizeof(short), 1, file);
			fclose(file);
		}
	}
	return packetDataSize;
}

// B0128: how many voice messages a second may be sent, to all listeners together; CL_SendPeerVoiceData_Real (14031CDD0)
// drops what is over. A player's voice is up to 50 messages a second for each listener now, 5 before. The original's
// numbers, 100 and 20, let a player who talks reach everybody, but a host pass on one voice to only 4 players. Both
// dvars keep their names and can still be lowered.
enum
{
	MESSAGES_PER_VOICE = 1000 / (1000 * VOICE_FRAME_SAMPLES / VOICE_SAMPLE_RATE),
	LISTENERS = VOICE_MAX_CLIENTS - 1,
	HOST_VOICES = 4,  // at once, passed on to everyone
};

// Live_Init's registration of maxVoicePacketsPerSec (the call at 14054C49F)
extern "C" const dvar_t *Iw6VoiceRegisterMessageLimit(const char *name, int, int min, int max, unsigned int flags,
                                                     const char *description)
{
	return Dvar_RegisterInt(name, MESSAGES_PER_VOICE * LISTENERS, min, max, flags, description);
}

// and of maxVoicePacketsPerSecForServer (14054C4CE), used while this game hosts
extern "C" const dvar_t *Iw6VoiceRegisterHostMessageLimit(const char *name, int, int min, int max, unsigned int flags,
                                                         const char *description)
{
	return Dvar_RegisterInt(name, MESSAGES_PER_VOICE * LISTENERS * HOST_VOICES, min, max, flags, description);
}
