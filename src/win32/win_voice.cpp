// win32/win_voice.cpp (Store build): the Windows recording devices' level and mute, which voice chat takes over, and
// whether the local player is talking. Names from Black Ops 2's server PDB, whose code this is but for the talk test.

#include <string.h>

#include "groupvoice/groupvoice.h"
#include "qcommon/dvar.h"

#include "iw6_static.h"
#define IW6_SOURCE "win32/win_voice.cpp"

// mmsystem.h's mixer structures (packed to 1 byte there)
#pragma pack(push, 1)
struct MixerLine  // MIXERLINEA
{
	unsigned int cbStruct;
	unsigned int dwDestination;
	unsigned int dwSource;
	unsigned int dwLineID;
	unsigned int fdwLine;
	unsigned long long dwUser;
	unsigned int dwComponentType;
	unsigned char unknown20[0xAC - 0x20];
};
struct MixerControl  // MIXERCONTROLA
{
	unsigned int cbStruct;
	unsigned int dwControlID;
	unsigned char unknown8[0x94 - 0x8];
};
struct MixerLineControls  // MIXERLINECONTROLSA
{
	unsigned int cbStruct;
	unsigned int dwLineID;
	unsigned int dwControlType;
	unsigned int cControls;
	unsigned int cbmxctrl;
	MixerControl *pamxctrl;
};
struct MixerControlDetails  // MIXERCONTROLDETAILS
{
	unsigned int cbStruct;
	unsigned int dwControlID;
	unsigned int cChannels;
	void *hwndOwner;
	unsigned int cbDetails;
	void *paDetails;
};
#pragma pack(pop)
static_assert(sizeof(MixerLine) == 0xAC && sizeof(MixerControl) == 0x94 && sizeof(MixerLineControls) == 0x1C &&
              sizeof(MixerControlDetails) == 0x20, "the mixer API's structures");

extern "C" unsigned int mixerGetNumDevs();
extern "C" unsigned int waveInGetNumDevs();
extern "C" unsigned int mixerGetDevCapsA(unsigned long long mixerID, void *caps, unsigned int size);
extern "C" unsigned int mixerOpen(void **mixer, unsigned int mixerID, unsigned long long callback, unsigned long long instance, unsigned int flags);
extern "C" unsigned int mixerClose(void *mixer);
extern "C" unsigned int mixerGetLineInfoA(void *mixer, MixerLine *line, unsigned int flags);
extern "C" unsigned int mixerGetLineControlsA(void *mixer, MixerLineControls *controls, unsigned int flags);
extern "C" unsigned int mixerGetControlDetailsA(void *mixer, MixerControlDetails *details, unsigned int flags);
extern "C" unsigned int mixerSetControlDetails(void *mixer, MixerControlDetails *details, unsigned int flags);

#define MIXERLINE_COMPONENTTYPE_DST_WAVEIN 7
#define MIXER_GETLINEINFOF_LINEID 2
#define MIXER_GETLINEINFOF_COMPONENTTYPE 3
#define MIXER_GETLINECONTROLSF_ONEBYTYPE 2
#define MIXERCONTROL_CONTROLTYPE_VOLUME 0x50030001
#define MIXERCONTROL_CONTROLTYPE_MUTE 0x20010002

struct WaveInLineInfo
{
	int isValid;
	unsigned int mixerID;
	unsigned int dstWaveInLineID;
	int oldRecLevel;
	int oldMuteState;
};

#define MAX_WAVEIN_LINES 8

IW6_STATIC WaveInLineInfo s_waveInLineInfo[MAX_WAVEIN_LINES] IW6_AT("", "s_waveInLineInfo");
extern const dvar_t *cl_pushToTalk;           // client_mp/cl_main_mp.cpp
extern const dvar_t *winvoice_mic_threshold;
extern float s_voiceLevel;                    // Voice_GetVoiceLevel's average over the last blocks, 0 to 1 (name made up)
extern bool cl_talkKeyHeld;                   // the talk key's state (name made up)

// Finds the one control of this type on an open mixer's line, for its details; inlined everywhere (name made up)
static inline bool Mixer_FindControl(void *mixer, unsigned int lineID, unsigned int controlType, MixerControlDetails *details, int *setting)
{
	MixerLine line;
	line.cbStruct = sizeof(line);
	line.dwLineID = lineID;
	if (mixerGetLineInfoA(mixer, &line, MIXER_GETLINEINFOF_LINEID))
		return false;
	MixerControl control;
	MixerLineControls controls;
	controls.cbStruct = sizeof(controls);
	controls.dwLineID = line.dwLineID;
	controls.dwControlType = controlType;
	controls.cControls = 1;
	controls.cbmxctrl = sizeof(control);
	controls.pamxctrl = &control;
	if (mixerGetLineControlsA(mixer, &controls, MIXER_GETLINECONTROLSF_ONEBYTYPE))
		return false;
	details->cbStruct = sizeof(*details);
	details->dwControlID = control.dwControlID;
	details->cChannels = 1;
	details->hwndOwner = nullptr;
	details->cbDetails = 4;
	details->paDetails = setting;
	return !mixerGetControlDetailsA(mixer, details, 0);
}

static inline int Mixer_GetLineControl(unsigned int mixerID, unsigned int lineID, unsigned int controlType, int failed)
{
	void *mixer;
	if (mixerOpen(&mixer, mixerID, 0, 0, 0))
		return failed;
	MixerControlDetails details;
	int setting;
	const bool found = Mixer_FindControl(mixer, lineID, controlType, &details, &setting);
	mixerClose(mixer);
	return found ? setting : failed;
}

static inline void Mixer_SetLineControl(unsigned int mixerID, unsigned int lineID, unsigned int controlType, int value)
{
	void *mixer;
	if (mixerOpen(&mixer, mixerID, 0, 0, 0))
		return;
	MixerControlDetails details;
	int setting;
	if (Mixer_FindControl(mixer, lineID, controlType, &details, &setting))
	{
		setting = value;
		mixerSetControlDetails(mixer, &details, 0);
	}
	mixerClose(mixer);
}

// Store 140551DE0. With cl_pushToTalk, whether the talk key is held, else whether the microphone's level is over
// winvoice_mic_threshold
bool Voice_IsLocalClientTalking(SessionData *, LocalClientNum_t)
{
	if (cl_pushToTalk->current.enabled)
		return cl_talkKeyHeld;
	return s_voiceLevel * 65536.0f > winvoice_mic_threshold->current.value;
}

// Store 140550C40. Finds each mixer's wave-in line and saves its level and mute state. Nothing bounds the table: a ninth
// such mixer writes past it.
void Mixer_InitWaveInLineInfo()
{
	memset(s_waveInLineInfo, 0, sizeof(s_waveInLineInfo));
	const unsigned int mixerCount = mixerGetNumDevs();
	if (!mixerCount || !waveInGetNumDevs())
		return;
	WaveInLineInfo *info = s_waveInLineInfo;
	for (unsigned int mixerID = 0; mixerID < mixerCount; ++mixerID)
	{
		unsigned char caps[0x30];
		if (mixerGetDevCapsA(mixerID, caps, sizeof(caps)))
			continue;
		void *mixer;
		if (mixerOpen(&mixer, mixerID, 0, 0, 0))
			continue;
		MixerLine line;
		memset(&line, 0, sizeof(line));
		line.cbStruct = sizeof(line);
		line.dwComponentType = MIXERLINE_COMPONENTTYPE_DST_WAVEIN;
		if (!mixerGetLineInfoA(mixer, &line, MIXER_GETLINEINFOF_COMPONENTTYPE))
		{
			info->mixerID = mixerID;
			info->dstWaveInLineID = line.dwLineID;
			info->oldRecLevel = Mixer_GetLineControl(mixerID, line.dwLineID, MIXERCONTROL_CONTROLTYPE_VOLUME, -1);
			info->oldMuteState = Mixer_GetLineControl(mixerID, line.dwLineID, MIXERCONTROL_CONTROLTYPE_MUTE, 0);
			info->isValid = 1;
			++info;
		}
		mixerClose(mixer);
	}
}

// Store 140550FC0 (name made up: Black Ops 2 has it inlined)
void Mixer_SetMuteState(unsigned int mixerID, unsigned int lineID, int mute)
{
	Mixer_SetLineControl(mixerID, lineID, MIXERCONTROL_CONTROLTYPE_MUTE, mute);
}

// Store 140551100 (name made up)
void Mixer_SetRecordLevel(unsigned int mixerID, unsigned int lineID, int level)
{
	Mixer_SetLineControl(mixerID, lineID, MIXERCONTROL_CONTROLTYPE_VOLUME, level);
}

// Store 140551240. Sets every saved line's recording level: Voice_Init does with winvoice_mic_reclevel, full by default
void Mixer_SetWaveInRecordLevels(int level)
{
	for (int i = 0; i < MAX_WAVEIN_LINES; ++i)
	{
		if (s_waveInLineInfo[i].isValid)
			Mixer_SetLineControl(s_waveInLineInfo[i].mixerID, s_waveInLineInfo[i].dstWaveInLineID, MIXERCONTROL_CONTROLTYPE_VOLUME, level);
	}
}
