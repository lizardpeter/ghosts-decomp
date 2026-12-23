// groupvoice/record.cpp (Store build): the microphone's samples, from the DirectSound capture callback to the encoder.
// Names from Black Ops 2's server PDB, whose Record_QueueAudioDataForEncoding (record.cpp:52) this is, with the talk
// test of the voice threshold (cl_pushToTalk off) in place of the talk key alone.

#include <string.h>

#include "groupvoice/groupvoice.h"

#include "iw6_static.h"
#define IW6_SOURCE "groupvoice/record.cpp"

IW6_STATIC char enc_buffer[0x1000] IW6_AT("", "enc_buffer");
IW6_STATIC int enc_buffer_pos IW6_AT("", "enc_buffer_pos");
IW6_STATIC int samples_in_partial_audio_buffer IW6_AT("", "samples_in_partial_audio_buffer");
IW6_STATIC short partial_audio_buffer[] IW6_AT("", "partial_audio_buffer");

// Store 140436470, the capture callback (through 140436410). Scales the block by voice_current_scaler, which wraps a
// sample that leaves the 16-bit range, and takes its average level. Then, while the player uses voice and is talking,
// encodes it a frame at a time and queues the packets; a frame's worth of samples left over waits for the next block.
// Returns the bytes encoded.
int Record_QueueAudioDataForEncoding(audioSample_t *sample)
{
	short audio_buffer[4096];

	voice_current_voicelevel = 0.0f;
	if (sample->bytesPerSample == 2 && sample->lengthInSamples > 0)
	{
		for (int i = 0; i < sample->lengthInSamples; ++i)
		{
			short *samples = (short *)sample->buffer;
			samples[i] = (short)(int)((float)samples[i] * voice_current_scaler);
			const int value = samples[i];
			voice_current_voicelevel = (float)(value < 0 ? -value : value) + voice_current_voicelevel;
		}
		voice_current_voicelevel = voice_current_voicelevel / (float)sample->lengthInSamples;
	}

	if (!CL_IsUsingVoice(LOCAL_CLIENT_0))
		return 0;
	if (!Voice_IsLocalClientTalking(nullptr, LOCAL_CLIENT_0))
	{
		CL_VoiceTransmit(LOCAL_CLIENT_0);
		return 0;
	}

	const int frameSize = Encode_GetFrameSize();
	int total = 0;
	sample->sampleOffset = 0;
	if (frameSize <= 0 || sample->lengthInBytes <= 0)
		return 0;
	while (sample->lengthInSamples - sample->sampleOffset + samples_in_partial_audio_buffer >= frameSize)
	{
		int copied = 0;
		if (samples_in_partial_audio_buffer)
		{
			if (samples_in_partial_audio_buffer > frameSize - 4)
				samples_in_partial_audio_buffer = frameSize - 4;
			copied = samples_in_partial_audio_buffer;
			memcpy(audio_buffer, partial_audio_buffer, copied * sample->bytesPerSample);
			samples_in_partial_audio_buffer = 0;
		}
		memcpy(audio_buffer + copied, sample->buffer + sample->sampleOffset * sample->bytesPerSample,
		       (frameSize - copied) * sample->bytesPerSample);
		sample->sampleOffset += frameSize - copied;
		const int encoded = Encode_Sample(audio_buffer, enc_buffer + enc_buffer_pos, (int)sizeof(enc_buffer) - enc_buffer_pos);
		total += encoded;
		Client_SendVoiceData(encoded, enc_buffer + enc_buffer_pos);
	}
	if (sample->sampleOffset < sample->lengthInSamples)
	{
		const int left = sample->lengthInSamples - sample->sampleOffset;
		memcpy(partial_audio_buffer + samples_in_partial_audio_buffer,
		       sample->buffer + sample->bytesPerSample * sample->sampleOffset, left * sample->bytesPerSample);
		samples_in_partial_audio_buffer += left;
	}
	return total;
}
