// groupvoice/encode.cpp and decode.cpp, enhanced (P0065, B0123): voice chat is Opus 1.6.1 instead of Speex 1.1.9.
//
// The original records at 8192 Hz, feeds it to Speex's 8 kHz mode, and decodes all 18 players with one decoder: a
// decoder carries on from the last frame it saw, so two players talking at once spoiled each other's sound (B0123).
// Here every player has a decoder, and the sound is 48 kHz from the microphone to the speakers (voice_devices.cpp).
//
// A packet is a sequence number (one byte, counting this player's frames) and one 20 ms Opus frame. The number shows
// the listener which frames were lost: the last one is rebuilt from the rough copy of it that Opus puts in the next
// packet, any before that are concealed. Everyone plays the same build, so nothing here reads Speex.
//
// Encode_Init and Decode_Init leave the exe's Speex pointers null: Encode_Shutdown and Decode_Shutdown, which stay the
// exe's, then have nothing of Speex's to destroy. The codec's own memory is allocated once and set up again by each
// Voice_Init. From black-ops-2-decomp's P0102.
#include "groupvoice/voice_codec.h"

#include <stdlib.h>

#include "../../external/opus-1.6.1/include/opus.h"

extern int g_frame_size;  // encode.cpp: the samples of a frame, which Encode_GetFrameSize returns

namespace {

enum
{
	QUIET_MS = 300,  // after this long a player may have been replaced or restarted: the sequence starts anew
};

struct Talker
{
	OpusDecoder *decoder;
	int heardAt;         // when the last packet that was used came
	unsigned char next;  // the sequence number expected
	bool heard;
};

OpusEncoder *s_encoder;
unsigned char s_sequence;
Talker s_talkers[VOICE_MAX_CLIENTS];

}  // namespace

bool Encode_Init(int)
{
	g_frame_size = VOICE_FRAME_SAMPLES;
	if (!s_encoder)
		s_encoder = static_cast<OpusEncoder *>(malloc(opus_encoder_get_size(1)));
	if (!s_encoder || opus_encoder_init(s_encoder, VOICE_SAMPLE_RATE, 1, OPUS_APPLICATION_VOIP) != OPUS_OK)
	{
		free(s_encoder);
		s_encoder = nullptr;
		return false;
	}
	opus_encoder_ctl(s_encoder, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
	opus_encoder_ctl(s_encoder, OPUS_SET_BITRATE(VOICE_BITRATE));
	opus_encoder_ctl(s_encoder, OPUS_SET_INBAND_FEC(1));
	opus_encoder_ctl(s_encoder, OPUS_SET_PACKET_LOSS_PERC(5));
	return true;
}

bool Decode_Init(int)
{
	bool ready = true;
	for (Talker &talker : s_talkers)
	{
		if (!talker.decoder)
			talker.decoder = static_cast<OpusDecoder *>(malloc(opus_decoder_get_size(1)));
		if (!talker.decoder || opus_decoder_init(talker.decoder, VOICE_SAMPLE_RATE, 1) != OPUS_OK)
		{
			free(talker.decoder);
			talker.decoder = nullptr;
			ready = false;
		}
		talker.heard = false;
	}
	return ready;
}

int VoiceCodec_Encode(const short *samples, unsigned char *packet, int size)
{
	if (!s_encoder || size < 2)
		return 0;
	if (size > VOICE_MAX_PACKET)
		size = VOICE_MAX_PACKET;
	const int bytes = opus_encode(s_encoder, samples, VOICE_FRAME_SAMPLES, packet + 1, size - 1);
	if (bytes <= 0)
		return 0;
	packet[0] = s_sequence++;
	return bytes + 1;
}

int VoiceCodec_Decode(int index, const unsigned char *packet, int size, int now, short *out)
{
	if (index < 0 || index >= VOICE_MAX_CLIENTS || size < 2 || size > VOICE_MAX_PACKET)
		return 0;
	Talker &talker = s_talkers[index];
	if (!talker.decoder)
		return 0;
	const unsigned char *const data = packet + 1;
	const int bytes = size - 1;
	// exactly one frame of the length everyone sends: anything else is not from this build
	if (opus_packet_get_nb_samples(data, bytes, VOICE_SAMPLE_RATE) != VOICE_FRAME_SAMPLES)
		return 0;

	int lost = static_cast<unsigned char>(packet[0] - talker.next);
	const bool quiet = static_cast<int>(static_cast<unsigned int>(now) - static_cast<unsigned int>(talker.heardAt)) > QUIET_MS;
	if (!talker.heard || (lost != 0 && quiet))
	{
		opus_decoder_ctl(talker.decoder, OPUS_RESET_STATE);
		lost = 0;
	}
	else if (lost >= 128)
		return 0;  // late or repeated: its place has been played
	if (lost > VOICE_MAX_CONCEALED)
		lost = VOICE_MAX_CONCEALED;
	talker.heard = true;
	talker.heardAt = now;
	talker.next = static_cast<unsigned char>(packet[0] + 1);

	int samples = 0;
	for (; lost > 0; --lost)
	{
		// the frame just before this one is in this packet (or concealed, if the sender left it out)
		const int made = lost == 1 ? opus_decode(talker.decoder, data, bytes, out + samples, VOICE_FRAME_SAMPLES, 1)
		                           : opus_decode(talker.decoder, nullptr, 0, out + samples, VOICE_FRAME_SAMPLES, 0);
		if (made > 0)
			samples += made;
	}
	const int made = opus_decode(talker.decoder, data, bytes, out + samples, VOICE_FRAME_SAMPLES, 0);
	return made > 0 ? samples + made : samples;
}
