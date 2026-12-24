// The voice chat's buffers and as much of DirectSound's interfaces as the enhanced voice devices call (P0065).
#pragma once
#include <stddef.h>

struct WaveFormat  // WAVEFORMATEX
{
	unsigned short tag;
	unsigned short channels;
	unsigned int samplesPerSecond;
	unsigned int bytesPerSecond;
	unsigned short blockAlign;
	unsigned short bitsPerSample;
	unsigned short extra;
};

struct SoundBufferDesc  // DSBUFFERDESC
{
	unsigned int size;
	unsigned int flags;
	unsigned int bufferBytes;
	unsigned int reserved;
	WaveFormat *format;
	unsigned char algorithm3D[16];
};
static_assert(sizeof(SoundBufferDesc) == 0x28, "DSBUFFERDESC");

struct CaptureBufferDesc  // DSCBUFFERDESC
{
	unsigned int size;
	unsigned int flags;
	unsigned int bufferBytes;
	unsigned int reserved;
	WaveFormat *format;
	unsigned int effectCount;
	void *effects;
};
static_assert(sizeof(CaptureBufferDesc) == 0x28, "DSCBUFFERDESC");

struct SoundBuffer  // IDirectSoundBuffer
{
	virtual int QueryInterface(const void *, void **) = 0;
	virtual unsigned int AddRef() = 0;
	virtual unsigned int Release() = 0;
	virtual int GetCaps(void *) = 0;
	virtual int GetCurrentPosition(unsigned int *play, unsigned int *write) = 0;
	virtual int GetFormat(void *, unsigned int, unsigned int *) = 0;
	virtual int GetVolume(int *) = 0;
	virtual int GetPan(int *) = 0;
	virtual int GetFrequency(unsigned int *) = 0;
	virtual int GetStatus(unsigned int *) = 0;
	virtual int Initialize(void *, const void *) = 0;
	virtual int Lock(unsigned int offset, unsigned int bytes, void **first, unsigned int *firstBytes, void **second,
	                 unsigned int *secondBytes, unsigned int flags) = 0;
	virtual int Play(unsigned int, unsigned int, unsigned int flags) = 0;
	virtual int SetCurrentPosition(unsigned int) = 0;
	virtual int SetFormat(const void *) = 0;
	virtual int SetVolume(int) = 0;
	virtual int SetPan(int) = 0;
	virtual int SetFrequency(unsigned int) = 0;
	virtual int Stop() = 0;
	virtual int Unlock(void *first, unsigned int firstBytes, void *second, unsigned int secondBytes) = 0;
};

struct CaptureBuffer  // IDirectSoundCaptureBuffer
{
	virtual int QueryInterface(const void *, void **) = 0;
	virtual unsigned int AddRef() = 0;
	virtual unsigned int Release() = 0;
	virtual int GetCaps(void *) = 0;
	virtual int GetCurrentPosition(unsigned int *capture, unsigned int *read) = 0;
	virtual int GetFormat(void *, unsigned int, unsigned int *) = 0;
	virtual int GetStatus(unsigned int *) = 0;
	virtual int Initialize(void *, const void *) = 0;
	virtual int Lock(unsigned int offset, unsigned int bytes, void **first, unsigned int *firstBytes, void **second,
	                 unsigned int *secondBytes, unsigned int flags) = 0;
	virtual int Start(unsigned int flags) = 0;
	virtual int Stop() = 0;
	virtual int Unlock(void *first, unsigned int firstBytes, void *second, unsigned int secondBytes) = 0;
};

struct SoundDevice  // IDirectSound8
{
	virtual int QueryInterface(const void *, void **) = 0;
	virtual unsigned int AddRef() = 0;
	virtual unsigned int Release() = 0;
	virtual int CreateSoundBuffer(const SoundBufferDesc *, SoundBuffer **, void *) = 0;
	virtual int GetCaps(void *) = 0;
	virtual int DuplicateSoundBuffer(SoundBuffer *, SoundBuffer **) = 0;
	virtual int SetCooperativeLevel(void *window, unsigned int level) = 0;
};

struct CaptureDevice  // IDirectSoundCapture
{
	virtual int QueryInterface(const void *, void **) = 0;
	virtual unsigned int AddRef() = 0;
	virtual unsigned int Release() = 0;
	virtual int CreateCaptureBuffer(const CaptureBufferDesc *, CaptureBuffer **, void *) = 0;
};

// dsound_sample_t of the Black Ops II server's PDB, with 64-bit pointers; the exe's code uses the same offsets
struct dsound_sample_t
{
	CaptureBuffer *DSCB;
	SoundBuffer *DSB;
	unsigned int dwBufferSize;
	unsigned int dwCaptureOffset;
	unsigned int currentOffset;
	unsigned int lastOffset;
	unsigned int currentBufferLength;
	int stopPosition;
	unsigned int lastPlayPos;
	int bytesBuffered;
	int mode;
	int frequency;
	int volume;
	int pan;
	int channels;
	bool playing;
	int channel;
	unsigned char playMode;
};
static_assert(offsetof(dsound_sample_t, dwBufferSize) == 0x10 && offsetof(dsound_sample_t, stopPosition) == 0x24 &&
              offsetof(dsound_sample_t, frequency) == 0x34 && offsetof(dsound_sample_t, playing) == 0x44 &&
              offsetof(dsound_sample_t, playMode) == 0x4C && sizeof(dsound_sample_t) == 0x50, "dsound_sample_t");

// The capture callback's block (audioSample_t of the same PDB, with a 64-bit pointer)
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
static_assert(offsetof(audioSample_t, lengthInBytes) == 0x8 && offsetof(audioSample_t, bytesPerSample) == 0x10 &&
              offsetof(audioSample_t, sampleOffset) == 0x20 && sizeof(audioSample_t) == 0x28, "audioSample_t");

// record.cpp
int Record_QueueAudioDataForEncoding(audioSample_t *sample);

// voice_devices.cpp: one player's decoded samples into that player's playback buffer
void VoicePlayback_Write(dsound_sample_t *sample, short *samples, int count);

// play_dsound.cpp, the exe's: copies into the buffer after the newest sound, as much as there is room for
int DSound_UpdateSample(dsound_sample_t *sample, char *data, unsigned int size);
