// enhanced/win32/win_voice.cpp: voice chat leaves the Windows recording devices alone (records/patches.tsv P0095,
// B0179). The original finds every mixer's wave-in line and saves its level and mute, so that Voice_Init can set them
// (the level to winvoice_mic_reclevel, full by default) and Voice_Frame restore them when voice restarts; a crash left
// the microphone at full level. Here no line is found, so those loops have nothing to set or restore. The level and the
// mute are the game's own (enhanced/groupvoice/record.cpp).

#include <string.h>

#include "iw6_static.h"
#define IW6_SOURCE "win32/win_voice.cpp"

IW6_STATIC unsigned char s_waveInLineInfo[0xA0] IW6_AT("", "s_waveInLineInfo");

void Mixer_InitWaveInLineInfo()
{
	memset(s_waveInLineInfo, 0, sizeof(s_waveInLineInfo));
}
