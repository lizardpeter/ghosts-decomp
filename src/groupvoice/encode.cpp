// groupvoice/encode.cpp (Store build): Speex encoding of the microphone's samples. Names from Black Ops 2's server PDB.

#include "groupvoice/groupvoice.h"

#include "iw6_static.h"
#define IW6_SOURCE "groupvoice/encode.cpp"

#define SPEEX_GET_FRAME_SIZE 3
#define SPEEX_SET_QUALITY 4
#define SPEEX_SET_SAMPLING_RATE 24
#define SPEEX_SET_VAD 30
#define SPEEX_SET_DTX 34
#define VOICE_QUALITY 3  // Black Ops 2 reads sv_voiceQuality

IW6_STATIC void *g_encoder IW6_AT("", "g_encoder");
IW6_STATIC SpeexBits encodeBits IW6_AT("", "encodeBits");

IW6_STATIC int s_encodeBitsInitialized IW6_AT("", "s_encodeBitsInitialized");

// Store 140435BF0. bandwidth: 0 narrowband (the only one Voice_Init asks for), 1 wideband, 2 ultra-wideband. The two
// switches are bytes, and Speex reads ints: any of the other three bytes could only make them "on" as well.
bool Encode_Init(int bandwidth)
{
	const SpeexMode *mode;
	int quality, sampleRate;
	bool on;

	switch (bandwidth)
	{
	case 0:
		mode = &speex_nb_mode;
		break;
	case 1:
		mode = &speex_wb_mode;
		break;
	case 2:
		mode = &speex_uwb_mode;
		break;
	default:
		return false;
	}
	g_encoder = speex_encoder_init(mode);
	speex_bits_init(&encodeBits);
	quality = g_encoder_quality;
	sampleRate = g_encoder_samplerate;
	s_encodeBitsInitialized = 1;
	on = true;
	speex_encoder_ctl(g_encoder, SPEEX_SET_SAMPLING_RATE, &sampleRate);
	speex_encoder_ctl(g_encoder, SPEEX_SET_QUALITY, &quality);
	speex_encoder_ctl(g_encoder, SPEEX_GET_FRAME_SIZE, &g_frame_size);
	speex_encoder_ctl(g_encoder, SPEEX_SET_VAD, &on);
	speex_encoder_ctl(g_encoder, SPEEX_SET_DTX, &on);
	g_encoder_quality = quality;
	g_encoder_samplerate = sampleRate;
	speex_encoder_ctl(g_encoder, SPEEX_GET_FRAME_SIZE, &g_frame_size);
	g_current_bandwidth_setting = bandwidth;
	return g_encoder != nullptr;
}

// Store 140435DB0
bool Encode_Shutdown()
{
	if (g_encoder)
		speex_encoder_destroy(g_encoder);
	g_encoder = nullptr;
	if (s_encodeBitsInitialized)
	{
		speex_bits_destroy(&encodeBits);
		s_encodeBitsInitialized = 0;
	}
	return true;
}

// Store 140435BE0
int Encode_GetFrameSize()
{
	return g_frame_size;
}

// Store 140435D20. Encodes one frame; returns its bytes
int Encode_Sample(short *in, char *out, int maxLength)
{
	if (g_encoder_quality != VOICE_QUALITY)
	{
		g_encoder_quality = VOICE_QUALITY;
		speex_encoder_ctl(g_encoder, SPEEX_SET_QUALITY, &g_encoder_quality);
	}
	speex_bits_reset(&encodeBits);
	speex_encode_int(g_encoder, in, &encodeBits);
	return speex_bits_write(&encodeBits, out, maxLength);
}
