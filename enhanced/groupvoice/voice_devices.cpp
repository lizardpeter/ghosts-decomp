// groupvoice/record_dsound.cpp and play_dsound.cpp, enhanced (P0065, B0124): voice chat records and plays at 48 kHz, and
// starts playing sooner.
//
// The original opens the microphone and every player's playback buffer at 8192 Hz, and lets a player's sound build up to
// 366 ms before it starts. These are the functions that name the format or those amounts. The rest of the back end
// (DSound_UpdateSample, DSound_StopSample, Voice_Init, Voice_GetLocalVoiceData, Voice_Shutdown) works in bytes or not
// with the sound at all, and stays the exe's. From black-ops-2-decomp's P0102 and P0103.
#include <string.h>

#include "groupvoice/dsound_voice.h"
#include "groupvoice/voice_codec.h"

#define VOICE_STATIC(file, name) __asm__("iw6s@groupvoice/" file "@@" #name)

extern bool g_recording_initialized VOICE_STATIC("record_dsound.cpp", g_recording_initialized);
extern bool g_currently_recording VOICE_STATIC("record_dsound.cpp", g_currently_recording);
extern dsound_sample_t *g_current_sample VOICE_STATIC("record_dsound.cpp", g_current_sample);
extern CaptureDevice *g_pDSCaptureInstance VOICE_STATIC("record_dsound.cpp", g_pDSCaptureInstance);
// one for each player's playback and one for the microphone; Voice_Init starts them over
extern dsound_sample_t s_recordingSamples[VOICE_MAX_CLIENTS + 1] VOICE_STATIC("record_dsound.cpp", s_recordingSamples);
extern dsound_sample_t *s_recordingSamplePtr VOICE_STATIC("record_dsound.cpp", s_recordingSamplePtr);
extern SoundDevice *lpds VOICE_STATIC("play_dsound.cpp", lpds);
extern bool dsoundplay_initialized VOICE_STATIC("play_dsound.cpp", dsoundplay_initialized);

namespace {

enum
{
	NO_DRIVER = static_cast<int>(0x88780078),  // DSERR_NODRIVER

	SAMPLE_BYTES = 2,
	BYTES_PER_MS = VOICE_SAMPLE_RATE / 1000 * SAMPLE_BYTES,
	BUFFER_BYTES = 1000 * BYTES_PER_MS,

	// How much of a player's sound waits to be played. The original's, in its own 8192 Hz: 366, 20 and 610 ms.
	START_BYTES = 80 * BYTES_PER_MS,     // playing starts, and what is aimed for
	LOW_BYTES = 40 * BYTES_PER_MS,       // play slower below this
	HIGH_BYTES = 160 * BYTES_PER_MS,     // and faster above this
	MOST_BYTES = 400 * BYTES_PER_MS,     // sound that would wait longer is dropped (after a hitch, say)
	SILENCE_BYTES = 500 * BYTES_PER_MS,  // kept after the newest sound: more than a slow frame
};

enum PlayMode : unsigned char
{
	PLAY_FASTER,
	PLAY_SLOWER,
	PLAY_NORMAL,
};

WaveFormat VoiceFormat()
{
	WaveFormat format = {};
	format.tag = 1;  // PCM
	format.channels = 1;
	format.samplesPerSecond = VOICE_SAMPLE_RATE;
	format.bytesPerSecond = VOICE_SAMPLE_RATE * SAMPLE_BYTES;
	format.blockAlign = SAMPLE_BYTES;
	format.bitsPerSample = 16;
	return format;
}

void QueueCaptured(void *buffer, unsigned int bytes)
{
	if (!buffer || bytes == 0)
		return;
	audioSample_t block = {};
	block.buffer = static_cast<unsigned char *>(buffer);
	block.lengthInBytes = static_cast<int>(bytes);
	block.lengthInSamples = static_cast<int>(bytes / SAMPLE_BYTES);
	block.bytesPerSample = SAMPLE_BYTES;
	block.frequency = VOICE_SAMPLE_RATE;
	block.channels = 1;
	Record_QueueAudioDataForEncoding(&block);
}

}  // namespace

// 140436970: the next of the 19, for a player's playback or the microphone. The original doesn't check that there is one.
dsound_sample_t *DSOUNDRecord_NewSample()
{
	if (!s_recordingSamplePtr || s_recordingSamplePtr >= s_recordingSamples + VOICE_MAX_CLIENTS + 1)
		return nullptr;
	dsound_sample_t *const sample = s_recordingSamplePtr++;
	memset(sample, 0, sizeof(*sample));
	sample->frequency = VOICE_SAMPLE_RATE;
	sample->volume = 255;
	sample->pan = 128;
	sample->channels = 1;
	sample->stopPosition = -1;
	sample->playMode = PLAY_NORMAL;
	return sample;
}

// 140435EF0: a player's playback buffer. B0126: a buffer that couldn't be made leaves the player silent; the original
// calls Release on the null pointer it was left with.
dsound_sample_t *DSound_NewSample()
{
	if (!dsoundplay_initialized)
		return nullptr;
	dsound_sample_t *const sample = DSOUNDRecord_NewSample();
	if (!sample)
		return nullptr;
	WaveFormat format = VoiceFormat();
	SoundBufferDesc desc = {};
	desc.size = sizeof(desc);
	desc.flags = 0x80E8;  // global focus; volume, pan and frequency control; software
	desc.bufferBytes = BUFFER_BYTES;
	desc.format = &format;
	sample->dwBufferSize = BUFFER_BYTES;
	if (lpds->CreateSoundBuffer(&desc, &sample->DSB, nullptr) < 0)
	{
		sample->DSB = nullptr;
		--s_recordingSamplePtr;
		return nullptr;
	}
	return sample;
}

// 140436A30: starts the microphone. Returns -1 on failure; Voice_GetLocalVoiceData gives the sample back then, and tries
// again on the next frame.
int sub_140436A30(dsound_sample_t *sample)
{
	if (!g_recording_initialized || !sample)
		return -1;
	WaveFormat format = VoiceFormat();
	CaptureBufferDesc desc = {};
	desc.size = sizeof(desc);
	desc.bufferBytes = BUFFER_BYTES;
	desc.format = &format;
	if (!sample->DSCB && g_pDSCaptureInstance->CreateCaptureBuffer(&desc, &sample->DSCB, nullptr) < 0)
	{
		sample->DSCB = nullptr;
		return -1;
	}
	sample->dwBufferSize = BUFFER_BYTES;
	sample->dwCaptureOffset = 0;
	if (sample->DSCB->Start(1) < 0)  // looping
	{
		sample->DSCB->Release();  // the original keeps it, a new one each frame
		sample->DSCB = nullptr;
		return -1;
	}
	g_current_sample = sample;
	g_currently_recording = true;
	return 0;
}

// 140436740: hands what was recorded since the last call, once a frame, to Record_QueueAudioDataForEncoding
void sub_140436740()
{
	dsound_sample_t *const sample = g_current_sample;
	if (!g_recording_initialized || !g_currently_recording || !sample)
		return;
	unsigned int capture = 0, read = 0;
	const int result = sample->DSCB->GetCurrentPosition(&capture, &read);
	if (result == NO_DRIVER)
	{
		if (g_pDSCaptureInstance)
			g_pDSCaptureInstance->Release();
		g_pDSCaptureInstance = nullptr;
		g_recording_initialized = false;
		return;
	}
	if (result < 0)  // the original goes on with a position it wasn't given
		return;
	unsigned int bytes = read - sample->dwCaptureOffset;
	if (read < sample->dwCaptureOffset)
		bytes += sample->dwBufferSize;
	bytes &= ~3u;
	if (bytes == 0)
		return;
	void *first = nullptr, *second = nullptr;
	unsigned int firstBytes = 0, secondBytes = 0;
	if (sample->DSCB->Lock(sample->dwCaptureOffset, bytes, &first, &firstBytes, &second, &secondBytes, 0) < 0)
		return;
	QueueCaptured(first, firstBytes);
	QueueCaptured(second, secondBytes);
	sample->dwCaptureOffset = (sample->dwCaptureOffset + firstBytes + secondBytes) % sample->dwBufferSize;
	sample->DSCB->Unlock(first, firstBytes, second, secondBytes);
}

// The buffer loops, and the game looks at it once a frame: a player whose sound runs out was heard repeating what the
// buffer held before, until that look (B0125). So silence always follows the newest sound.
void VoicePlayback_Write(dsound_sample_t *sample, short *samples, int count)
{
	const int bytes = count * SAMPLE_BYTES;
	if (!sample->DSB || bytes <= 0 || sample->bytesBuffered + bytes > MOST_BYTES)
		return;
	if (DSound_UpdateSample(sample, reinterpret_cast<char *>(samples), bytes) <= 0)
		return;
	void *first = nullptr, *second = nullptr;
	unsigned int firstBytes = 0, secondBytes = 0;
	if (sample->DSB->Lock(sample->currentOffset, SILENCE_BYTES, &first, &firstBytes, &second, &secondBytes, 0) < 0)
		return;
	if (first)
		memset(first, 0, firstBytes);
	if (second)
		memset(second, 0, secondBytes);
	sample->DSB->Unlock(first, firstBytes, second, secondBytes);
}

// 140435FF0: one player's playback, every client frame
void DSound_SampleFrame(dsound_sample_t *sample)
{
	if (!sample || !sample->DSB)
		return;
	SoundBuffer *const buffer = sample->DSB;
	const int waiting = sample->bytesBuffered;
	if (!sample->playing)
	{
		if (waiting < START_BYTES)
			return;
		if (buffer->Play(0, 0, 1) < 0)  // looping
			return;
		buffer->SetCurrentPosition(sample->lastPlayPos);
		sample->playing = true;
		sample->playMode = PLAY_NORMAL;
	}
	unsigned int play = 0, write = 0;
	if (buffer->GetCurrentPosition(&play, &write) < 0)
		return;
	const int stop = sample->stopPosition;
	if (stop >= 0)
	{
		const int last = static_cast<int>(sample->lastPlayPos), now = static_cast<int>(play);
		if (now < last ? (last <= stop || stop <= now) : (last < stop && stop <= now))
		{
			// DSound_StopSample
			buffer->Stop();
			sample->stopPosition = -1;
			sample->channel = -1;
			sample->playing = false;
			buffer->SetCurrentPosition(0);
			return;
		}
	}

	// DSound_AdjustSamplePlayback: a little faster or slower until what waits is back at what is aimed for
	if (waiting < LOW_BYTES)
		sample->playMode = PLAY_SLOWER;
	else if (waiting > HIGH_BYTES)
		sample->playMode = PLAY_FASTER;
	else if ((sample->playMode == PLAY_FASTER && waiting <= START_BYTES) ||
	         (sample->playMode == PLAY_SLOWER && waiting >= START_BYTES))
		sample->playMode = PLAY_NORMAL;
	const int percent = sample->playMode == PLAY_FASTER ? 102 : sample->playMode == PLAY_SLOWER ? 99 : 100;
	buffer->SetFrequency(sample->frequency / 100 * percent);

	int played = static_cast<int>(play - sample->lastPlayPos);
	if (played < 0)
		played += sample->dwBufferSize;
	sample->bytesBuffered -= played;
	if (sample->bytesBuffered > 0)
	{
		sample->lastPlayPos = play;
		return;
	}
	// DSound_HandleBufferUnderrun: everything has been played; the next sound starts over
	buffer->Stop();
	buffer->SetCurrentPosition(0);
	sample->currentBufferLength = 0;
	sample->currentOffset = 0;
	sample->lastOffset = 0;
	sample->lastPlayPos = 0;
	sample->playing = false;
	sample->bytesBuffered = 0;
}
