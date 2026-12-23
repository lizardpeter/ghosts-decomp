// groupvoice/encode.cpp (Store build): Speex encoding of the microphone's samples. Names from Black Ops 2's server PDB.

#include "groupvoice/groupvoice.h"

#include "iw6_static.h"
#define IW6_SOURCE "groupvoice/encode.cpp"

#define SPEEX_SET_QUALITY 4
#define VOICE_QUALITY 3  // Black Ops 2 reads sv_voiceQuality

IW6_STATIC void *g_encoder IW6_AT("", "g_encoder");
IW6_STATIC SpeexBits encodeBits IW6_AT("", "encodeBits");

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
