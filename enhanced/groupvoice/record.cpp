// enhanced/groupvoice/record.cpp: the microphone's gain, level and mute in the game's own capture (records/patches.tsv
// P0095). src/groupvoice/record.cpp encodes and sends as in the original; here it gets samples already scaled:
// - the gain clips to the 16-bit range, where the original's conversion wrapped a loud sample to the other sign (B0178);
// - winvoice_mic_reclevel is part of the gain (its default, 65535, is 1), and winvoice_mic_mute silences the block. The
//   original set the Windows recording devices instead (B0179; enhanced/win32/win_voice.cpp leaves those alone).
// A muted block isn't encoded: what was queued before the mute is still sent.

#define Record_QueueAudioDataForEncoding Record_QueueAudioDataForEncoding_Original
#include "../../src/groupvoice/record.cpp"
#undef Record_QueueAudioDataForEncoding

#include "qcommon/dvar.h"

extern const dvar_t *winvoice_mic_mute;
extern const dvar_t *winvoice_mic_reclevel;

int Record_QueueAudioDataForEncoding(audioSample_t *sample)
{
	const float gain = voice_current_scaler * winvoice_mic_reclevel->current.value / 65535.0f;
	const bool muted = winvoice_mic_mute->current.enabled;
	if (sample->bytesPerSample == 2)
	{
		short *samples = (short *)sample->buffer;
		for (int i = 0; i < sample->lengthInSamples; ++i)
		{
			const float scaled = muted ? 0.0f : (float)samples[i] * gain;
			samples[i] = scaled >= 32767.0f ? 32767 : scaled > -32768.0f ? (short)(int)scaled : (short)-32768;
		}
	}

	const float scaler = voice_current_scaler;
	const int lengthInBytes = sample->lengthInBytes;
	voice_current_scaler = 1.0f;
	if (muted)
	{
		sample->lengthInBytes = 0;  // nothing to encode
		if (CL_IsUsingVoice(LOCAL_CLIENT_0))
			CL_VoiceTransmit(LOCAL_CLIENT_0);
	}
	const int encoded = Record_QueueAudioDataForEncoding_Original(sample);
	sample->lengthInBytes = lengthInBytes;
	voice_current_scaler = scaler;
	return encoded;
}
