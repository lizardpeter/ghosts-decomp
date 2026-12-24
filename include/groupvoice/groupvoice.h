// groupvoice/groupvoice.h: voice chat's capture and encoding (Store build). Names and types from Black Ops' and Black
// Ops 2's server PDBs, which kept them; the PS4 server of Ghosts has no voice of its own.
#pragma once

#include "client/client.h"

// A block of the microphone's samples, as the capture callback gets it
struct audioSample_t
{
	unsigned char *buffer;
	int lengthInBytes;
	int lengthInSamples;
	int bytesPerSample;
	int frequency;
	bool stereo;
	int channels;
	int sampleOffset;
};
static_assert(__builtin_offsetof(audioSample_t, bytesPerSample) == 0x10, "audioSample_t (Store build)");
static_assert(__builtin_offsetof(audioSample_t, sampleOffset) == 0x20, "audioSample_t (Store build)");

struct ClientVoicePacket_s
{
	unsigned char data[256];
	int dataSize;
};

struct voiceCommunication_t
{
	ClientVoicePacket_s voicePackets[10];
	int voicePacketCount;
	int voicePacketLastTransmit;
};
static_assert(__builtin_offsetof(voiceCommunication_t, voicePacketCount) == 0xA28, "voiceCommunication_t (Store build)");

struct SpeexBits
{
	unsigned char opaque[0x28];
};

struct SpeexMode;
extern "C" const SpeexMode speex_nb_mode;
extern "C" const SpeexMode speex_wb_mode;
extern "C" const SpeexMode speex_uwb_mode;
extern "C" void *speex_encoder_init(const SpeexMode *mode);
extern "C" void speex_encoder_destroy(void *state);
extern "C" void speex_bits_init(SpeexBits *bits);
extern "C" void speex_bits_destroy(SpeexBits *bits);
extern "C" int speex_encoder_ctl(void *state, int request, void *ptr);
extern "C" void speex_bits_reset(SpeexBits *bits);
extern "C" int speex_encode_int(void *state, short *in, SpeexBits *bits);
extern "C" int speex_bits_write(SpeexBits *bits, char *bytes, int maxLength);

extern voiceCommunication_t cl_voiceCommunication[1];  // client_mp/cl_main_mp.cpp
extern float voice_current_voicelevel;                 // the last block's average level
extern float voice_current_scaler;                     // winvoice_mic_scaler, 0.5 to 1.5
extern int g_encoder_quality;                          // groupvoice/encode.cpp
extern int g_encoder_samplerate;
extern int g_current_bandwidth_setting;
extern int g_frame_size;

bool Encode_Init(int bandwidth);
bool Encode_Shutdown();
int Encode_GetFrameSize();
int Encode_Sample(short *in, char *out, int maxLength);
int Record_QueueAudioDataForEncoding(audioSample_t *sample);
bool Voice_IsLocalClientTalking(struct SessionData *session, LocalClientNum_t localClientNum);  // win32/win_voice.cpp
bool CL_IsUsingVoice(LocalClientNum_t localClientNum);                                          // client_mp/cl_voice.cpp
int CL_VoiceTransmit(LocalClientNum_t localClientNum);
void CL_WriteVoicePacket(LocalClientNum_t localClientNum);
int Client_SendVoiceData(int length, const void *data);
