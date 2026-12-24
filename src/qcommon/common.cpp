// qcommon/common.cpp (Store build): the event loop.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses. The PS4 server's
// Com_EventLoop (PDB, qcommon/common.cpp:4367) keeps only the console half; the client half follows Black Ops'
// Com_EventLoop and Com_ClientPacketEvent (server PDB, common.cpp:3128 and 2937, lineage), which the Store build
// inlines into one function.
//
// Com_EventLoop runs twice per Com_Frame (1404605F5 at the top, 140460948 after SV_Frame) and once after Com_Init
// (140463320). It drains the event queue first, in order: keys and mouse buttons go straight to CL_KeyEvent, characters
// to CL_CharEvent, console lines to the command buffer. Only then does it read packets: loopback, deferred, and from
// the network unless a listen server runs (which reads them itself). docs/input.md, "The key path".

#include "client/client.h"
#include "qcommon/cmd.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"
#include "win32/win_local.h"

#include "iw6_static.h"
#define IW6_SOURCE "qcommon/common.cpp"

extern "C" void free(void *ptr);

extern const dvar_t *com_sv_running;

// client
void CL_KeyEvent(LocalClientNum_t localClientNum, int key, int down, unsigned int time);  // client/cl_keys.cpp
void CL_CharEvent(LocalClientNum_t localClientNum, int key);                              // client/cl_keys.cpp
bool CL_PacketEvent(LocalClientNum_t localClientNum, netadr_s from, msg_t *msg, int time);  // client_mp/cl_main_mp.cpp

// Black Ops' Com_ClientPacketEvent (qcommon/common.cpp:2937), with its Com_PacketEventLoop and
// Com_DispatchClientPacketEvent; all inlined into Com_EventLoop in the Store build
static void Com_ClientPacketEvent()
{
	LargeLocal msgBuf_large_local(0x20000);
	unsigned char *msgBuf = (unsigned char *)msgBuf_large_local.GetBuf();
	msg_t netmsg;
	netadr_s adr;

	MSG_Init(&netmsg, msgBuf, 0x20000);
	while (NET_GetLoopPacket(NS_CLIENT1, &adr, &netmsg))
		CL_PacketEvent(LOCAL_CLIENT_0, adr, &netmsg, Sys_Milliseconds());
	while (NET_GetDeferredClientPacket(&adr, &netmsg))
		CL_PacketEvent(LOCAL_CLIENT_0, adr, &netmsg, Sys_Milliseconds());
	if (!com_sv_running->current.enabled)
	{
		while (NET_GetClientPacket(&adr, &netmsg))
			CL_PacketEvent(LOCAL_CLIENT_0, adr, &netmsg, Sys_Milliseconds());
	}
}

// Store 140460130 (PS4 PDB Com_EventLoop, qcommon/common.cpp:4367; client half from Black Ops)
void Com_EventLoop()
{
	while (true)
	{
		const sysEvent_t ev = Sys_GetEvent();
		switch (ev.evType)
		{
		case SE_NONE:
			Com_ClientPacketEvent();
			return;
		case SE_KEY:
			CL_KeyEvent(LOCAL_CLIENT_0, ev.evValue, ev.evValue2, ev.evTime);
			break;
		case SE_CHAR:
			CL_CharEvent(LOCAL_CLIENT_0, ev.evValue);
			break;
		case SE_CONSOLE:
			Cbuf_AddText(LOCAL_CLIENT_0, (const char *)ev.evPtr);
			free(ev.evPtr);  // Com_FreeEvent, inlined (the PS4 server's is Z_FreeInternal)
			Cbuf_AddText(LOCAL_CLIENT_0, "\n");
			break;
		default:
			Com_Error(ERR_FATAL, "\x1f" "Com_EventLoop: bad event type %i", ev.evType);
			break;
		}
	}
}

// ==== BEGIN serverpackets ====
#include "server_mp/server_mp.h"

int SV_ShouldDoBlockTest();                             // server_mp/sv_client_mp.cpp
void SV_PacketEvent(netadr_s from, msg_t *msg);         // server_mp/sv_main_mp.cpp
void SV_ProcessClientThinks();                          // server_mp/sv_client_mp.cpp

// Store 140462020 (PS4 PDB Com_ServerPacketEvent, qcommon/common.cpp:4189). The server's packets, read by the server
// thread's network loop sv_network_fps times a second; the commands in them move their players at once
// (SV_ProcessClientThinks), between game frames. Under the block test (every client remote) the loopback's packets stop
// once nothing has come from the network for 200 ms of game time.
void Com_ServerPacketEvent()
{
	LargeLocal msgBuf_large_local(0x20000);
	netadr_s adr;
	msg_t netmsg;

	MSG_Init(&netmsg, (unsigned char *)msgBuf_large_local.GetBuf(), 0x20000);
	bool heard = true;
	if (com_sv_running->current.enabled)
	{
		const int blockTest = SV_ShouldDoBlockTest();
		heard = !blockTest;
		while (NET_GetServerPacket(&adr, &netmsg))
		{
			SV_PacketEvent(adr, &netmsg);
			heard = true;
		}
	}
	if (heard && svs_loopbackProcessStopTime < svs_time + 200)
		svs_loopbackProcessStopTime = svs_time + 200;

	if (svs_time <= svs_loopbackProcessStopTime)
	{
		while (NET_GetLoopPacket(NS_SERVER, &adr, &netmsg))
		{
			if (com_sv_running->current.enabled)
				SV_PacketEvent(adr, &netmsg);
		}
	}
	if (com_sv_running->current.enabled)
		SV_ProcessClientThinks();
}
// ==== END serverpackets ====

// ==== BEGIN dvars ====
// Com_InitDvars: the common dvars, com_maxfps among them. The Store build's list is the PS4 server's without the
// dedicated server's (sv_config, consoleGame, ds_logfile) and with com_completionResolveCommand, playlistFilename and
// the dcache upload throttle; two other modules' registrations run from it (sub_1403358C0, sub_140223D30).

unsigned int Sys_GetCpuCount();  // qcommon/threads.cpp
void sub_1403358C0();            // registers the map pack and party dvars (name unknown)
void sub_140223D30();            // registers the lui_* dvars (name unknown)
void sub_140464DE0();            // empty (name unknown)

extern const dvar_t *com_dedicated_dhclient;
extern const dvar_t *com_maxfps;
extern const dvar_t *sys_lockThreads;
extern const dvar_t *sys_smp_allowed;
extern const dvar_t *com_fixedtime;
extern const dvar_t *com_maxFrameTime;
extern const dvar_t *sv_paused;
extern const dvar_t *cl_paused;
extern const dvar_t *com_filter_output;
extern const dvar_t *intro;
extern const dvar_t *com_animCheck;
extern const dvar_t *com_hiDef;
extern const dvar_t *com_wideScreen;
extern const dvar_t *com_cinematicEndInWhite;
extern const dvar_t *com_errorResolveCommand;
extern const dvar_t *com_completionResolveCommand;
extern const dvar_t *playlistFilename;
extern const dvar_t *playlistAggrFilename;
extern const dvar_t *playListUpdateCheckMinutes;
extern const dvar_t *dcacheThrottleEnabled;
extern const dvar_t *dcacheThrottleKBytesPerSec;
extern const dvar_t *band_2players;
extern const dvar_t *band_4players;
extern const dvar_t *band_8players;
extern const dvar_t *band_12players;
extern const dvar_t *band_18players;
extern const dvar_t *cpu_speed_8players;
extern const dvar_t *cpu_speed_12players;
extern const dvar_t *cpu_speed_18players;
extern const dvar_t *stringtable_debug;
extern const dvar_t *accessToSubscriberContent;
extern const dvar_t *cl_modifiedDebugPlacement;
IW6_STATIC const char *s_lockThreadNames[] IW6_AT("", "s_lockThreadNames");  // the sys_lockThreads names

// Store 140460F80 (PS4 PDB Com_InitDvars, qcommon/common.cpp:5328). com_maxfps: default 85, 0..100, so the cap is
// 10 ms a frame at most, or none at all with 0 (Com_Frame then still takes at least 1 ms a frame; docs/fps.md).
void Com_InitDvars()
{
	com_dedicated_dhclient = Dvar_RegisterBool("dedicated_dhclient", false, 0, "True if we're a client playing on a DH server");
	com_maxfps = Dvar_RegisterInt("com_maxfps", 85, 0, 100, 0, "Cap frames per second");
	sys_lockThreads = Dvar_RegisterEnum("sys_lockThreads", s_lockThreadNames, 0, 0,
		"Prevents specified threads from changing CPUs; improves profiling and may fix some bugs, but can hurt performance");
	sys_smp_allowed = Dvar_RegisterBool("sys_smp_allowed", Sys_GetCpuCount() > 1, 0x800, "Allow multi-threading");
	com_fixedtime = Dvar_RegisterInt("fixedtime", 0, 0, 1000, 4, "Use a fixed time rate for each frame");
	com_maxFrameTime = Dvar_RegisterInt("com_maxFrameTime", 100, 50, 5000, 0,
		"Time slows down if a frame takes longer than this many milliseconds");
	sv_paused = Dvar_RegisterInt("sv_paused", 0, 0, 2, 0x2000, "Pause the server");
	cl_paused = Dvar_RegisterInt("cl_paused", 0, 0, 2, 0x2000, "Pause the client");
	com_sv_running = Dvar_RegisterBool("sv_running", false, 0x2000, "Server is running");
	com_filter_output = Dvar_RegisterBool("com_filter_output", false, 0, "Use console filters for filtering output.");
	intro = Dvar_RegisterBool("intro", true, 1, "Intro movie should play");
	com_animCheck = Dvar_RegisterBool("com_animCheck", false, 0, "Check anim tree");
	com_hiDef = Dvar_RegisterBool("hiDef", true, 0x2000, "True if the game video is running in high-def.");
	com_wideScreen = Dvar_RegisterBool("wideScreen", true, 0x2000, "True if the game video is running in 16x9 aspect, false if 4x3.");
	com_cinematicEndInWhite = Dvar_RegisterBool("com_cinematicEndInWhite", false, 0x40,
		"Set by script. True if cinematic ends with a white screen.");
	com_errorResolveCommand = Dvar_RegisterString("com_errorResolveCommand", "", 0x2000,
		"Command to run when they close the error box");
	com_completionResolveCommand = Dvar_RegisterString("com_completionResolveCommand", "", 0x2000,
		"Command to run when the message box successfully closes");
	playlistFilename = Dvar_RegisterString("playlistFilename", "playlists.info", 0, "Playlist filename");
	playlistAggrFilename = Dvar_RegisterString("playlistAggrFilename", "playlists_tu14.aggr", 0, "Aggregated playlist filename");
	playListUpdateCheckMinutes = Dvar_RegisterInt("playListUpdateCheckMinutes", 5, 5, 0x7FFFFFFF, 0,
		"Minutes to wait between checking for updated playlist.");
	dcacheThrottleEnabled = Dvar_RegisterBool("dcacheThrottleEnabled", true, 0, "Enable or disable dcache upload throttling.");
	dcacheThrottleKBytesPerSec = Dvar_RegisterInt("dcacheThrottleKBytesPerSec", 32, 0, 0x7FFFFFFF, 0,
		"Dcache upload throttle limit in K Bytes per second.");
	band_2players = Dvar_RegisterInt("band_2players", 64000, 0, 0x7FFFFFFF, 0, "2 player bandwidth req'd");
	band_4players = Dvar_RegisterInt("band_4players", 128000, 0, 0x7FFFFFFF, 0, "4 player bandwidth req'd");
	band_8players = Dvar_RegisterInt("band_8players", 256000, 0, 0x7FFFFFFF, 0, "8 player bandwidth req'd");
	band_12players = Dvar_RegisterInt("band_12players", 576000, 0, 0x7FFFFFFF, 0, "12 player bandwidth req'd");
	band_18players = Dvar_RegisterInt("band_18players", 725000, 0, 0x7FFFFFFF, 0, "18 player bandwidth req'd");
	cpu_speed_8players = Dvar_RegisterFloat("cpu_speed_8players", 5.7f, 0.0f, 1000.0f, 0, "8 player sys_configureGHz req'd");
	cpu_speed_12players = Dvar_RegisterFloat("cpu_speed_12players", 6.0f, 0.0f, 1000.0f, 0, "12 player sys_configureGHz req'd");
	cpu_speed_18players = Dvar_RegisterFloat("cpu_speed_18players", 9.0f, 0.0f, 1000.0f, 0, "18 player sys_configureGHz req'd");
	stringtable_debug = Dvar_RegisterInt("stringtable_debug", 0, 0, 2, 0, "spam debug info for stringtable lookups");
	sub_1403358C0();
	sub_140223D30();
	sub_140464DE0();
	accessToSubscriberContent = Dvar_RegisterBool("accessToSubscriberContent", true, 0, "Whether to display the subscriber maps.");
	cl_modifiedDebugPlacement = Dvar_RegisterBool("cl_modifiedDebugPlacement", false, 0,
		"Modify the location of debug output (outside of safe area)");
}
// ==== END dvars ====

// ==== The frame ====
// Com_Frame and its body. The Store build inlines Com_AdjustMaxFPS, Com_UpdateSlowMotion, Com_TimeScaleMsec,
// Com_UpdateAllGamePadCheats, Com_UpdateMenu and the configuration's writing into the body; their names and split come
// from the Xbox 360 beta's PDB (x360_mp_0909, qcommon/common.cpp:6929..7394) and the PS4 server's. docs/frame.md
// describes what runs when.

typedef long long fileHandle_t;
struct PartyData_s;

struct SlowMotionCommon  // PS4 PDB
{
	bool enable;
	int type;
	float startTimescale;
	float endTimescale;
	int startMsec;
	int endMsec;
	float viewTimescale;
	bool viewEnable;
	int viewType;
	float viewStartTimescale;
	float viewEndTimescale;
	int viewStartMsec;
	int viewEndMsec;
};
static_assert(sizeof(SlowMotionCommon) == 0x34, "SlowMotionCommon layout");

struct GamePadCheat  // XB360 PDB name; the members' names are ours
{
	int buttons[10];          // pressed in this order, up to a 0
	int heldButtons[2];       // while these are held
	void (*function)();
	const char *command;
	const char *menu;         // only while this menu is open, if any
	const char *soundAlias;
	int time;                 // since the last right press
	int index;                // the next button
};
static_assert(sizeof(GamePadCheat) == 0x58, "GamePadCheat layout");

extern int com_errorEntered;
extern int com_errorEnteringCount;
extern int com_frameNumber;
extern int com_fullyInitialized;
extern float com_timescaleValue;
extern SlowMotionCommon g_slowmoCommon;
extern unsigned int com_frameIndex;
extern int com_lastFrameTime[3];
extern float com_lastFrameTimeFloat[3];
extern int com_frameTime;
extern int g_maxFpsWaitTime;                // gfx_d3d/r_init.cpp: R_SyncGpu sleeps it
extern char com_errorMessage[4096];
extern char unk_1442D03F0[];
extern int unk_1442B53B8;
IW6_STATIC int g_comErrorRemoteScreenUpdateNesting IW6_AT("", "g_comErrorRemoteScreenUpdateNesting");
IW6_STATIC float g_acculMsec IW6_AT("", "g_acculMsec");
IW6_STATIC bool g_configCorrupted IW6_AT("", "g_configCorrupted");
IW6_STATIC float com_codeTimeScale IW6_AT("", "com_codeTimeScale");
IW6_STATIC GamePadCheat s_gamePadCheat IW6_AT("", "s_gamePadCheat");

extern "C" {
__attribute__((returns_twice)) int __intrinsic_setjmp(void *buf, void *frame);
const char *va(const char *format, ...);
}
void *Sys_GetValue(int valueIndex);         // 2: the thread's jmp_buf for Com_Error
bool Sys_IsMainThread();
void Sys_Error(const char *error, ...);
void DB_Update();
void Com_EnterError();
void Com_ErrorCleanup();
void R_ComErrorCleanup(int leaveBlackScreen);
void R_PushRemoteScreenUpdate(int remoteScreenUpdateNesting);
void CL_InitRenderer();
void sub_14045F6C0(int);
void IN_Frame();
int UI_SetActiveMenu(LocalClientNum_t localClientNum, int menu);

int FS_DeleteInDir(const char *filename, const char *dir);
fileHandle_t FS_FOpenFileWriteToDir(const char *filename, const char *dir);
int FS_Printf(fileHandle_t h, const char *fmt, ...);
void FS_FCloseFile(fileHandle_t h);
void Dvar_WriteVariables(fileHandle_t f);
void Key_WriteBindings(LocalClientNum_t localClientNum, fileHandle_t f);

void Sys_UpdateHotkeyBlock();
void SetAnimCheck(int animCheck);
void Win_UpdateThreadLock();
int SV_ClientFrameRateFix(int msec);
void Cbuf_Execute(LocalClientNum_t localClientNum, int controllerIndex);
void Cbuf_InsertText(LocalClientNum_t localClientNum, const char *text);
void GamerProfile_UpdateSystemDvars();
void SV_Frame(int msec);
void sub_140193A70();
void sub_140194450();
void R_SetEndTime(int endTime);
void sub_140316290(int msec, float frametime);  // client_mp/cl_main_mp.cpp (CL_RunOncePerClientFrame)
void DB_StreamTabulationSetMsec(int msec);
unsigned char sub_140222950();                  // LUI_CoD_InFrontend
int LUI_IsMenuOpenAndVisible(LocalClientNum_t localClientNum, const char *menuName);
enum GamePadButton : int;
float GPad_GetButton(int portIndex, GamePadButton button);
bool GPad_IsButtonPressed(int portIndex, GamePadButton button);
void SND_PlayLocalSoundAliasByName(LocalClientNum_t localClientNum, const char *aliasName, int timeshift);
void RMsg_SendMessages();
void CL_Frame(LocalClientNum_t localClientNum);
PartyData_s *Lobby_GetPartyData();
int PartyHost_IsServerRunning(PartyData_s *party);
int PartyAtomic_IsJoiningActive(void *party);
bool Live_AcceptingInvite();
int UI_IsFullscreen(LocalClientNum_t localClientNum);
int LUI_COD_AnyActiveMenus(LocalClientNum_t localClientNum);
int sub_140527D90(LocalClientNum_t localClientNum);  // UI_GetMenuScreen
bool SND_ExistsPendingRestore();
void sub_140316AD0(int unused);
void SCR_UpdateScreen();
void SCR_UpdateRumble();
void Live_ConfirmAcceptInvitation_ReinitNeeded();
void Live_ConfirmAcceptInvitation();

// Writes config_mp.cfg and keys_mp.cfg when an archived dvar or a binding has changed (inlined; Black Ops'
// Com_WriteConfiguration)
static void Com_WriteConfiguration()
{
	if (!com_fullyInitialized)
		return;
	if (g_configCorrupted)
	{
		FS_DeleteInDir("config_mp.cfg", "players2");
		Com_Error(ERR_FATAL,
		          "\x1f" "Problem loading your configuration files; please launch Call of Duty Ghosts again.");
	}
	if (!com_fullyInitialized || g_configCorrupted || !(dvar_modifiedFlags & DVAR_ARCHIVE))
		return;
	dvar_modifiedFlags &= ~DVAR_ARCHIVE;
	fileHandle_t f = FS_FOpenFileWriteToDir("config_mp.cfg", "players2");
	if (f)
	{
		FS_Printf(f, "// generated by Infinity Ward, do not modify\n");
		Dvar_WriteVariables(f);
		FS_FCloseFile(f);
	}
	f = FS_FOpenFileWriteToDir("keys_mp.cfg", "players2");
	if (f)
	{
		FS_Printf(f, "// generated by Infinity Ward, do not modify\n");
		FS_Printf(f, "unbindall\n");
		Key_WriteBindings(LOCAL_CLIENT_0, f);
		FS_FCloseFile(f);
	}
}

// Inlined (XB360 PDB, common.cpp:7296): a time scale below 0.1 lowers the cap, so slow motion doesn't draw many frames
// of the same millisecond
static void Com_AdjustMaxFPS(int *maxFPS)
{
	if (com_timescaleValue < 0.1f)
	{
		int slowMaxFPS = (int)(com_timescaleValue * 320.0f);
		if (slowMaxFPS < 1)
			slowMaxFPS = 1;
		if (*maxFPS == 0 || slowMaxFPS < *maxFPS)
			*maxFPS = slowMaxFPS;
	}
}

// Inlined (name ours): the least time a frame takes, in whole milliseconds: com_maxfps 85 is 11 ms (90.9 fps), 100 is
// 10, 0 is 1
int Com_FrameMinMsec()
{
	int minMsec = 1;
	int maxFPS = com_maxfps->current.integer;

	Com_AdjustMaxFPS(&maxFPS);
	if (maxFPS > 0)
	{
		minMsec = 1000 / maxFPS;
		if (minMsec == 0)
			minMsec = 1;
	}
	return minMsec;
}

// Inlined (name ours): the frame's time since the last one, at least minMsec. What is missing isn't slept here: the
// frame counts as starting when the wait will end (com_frameTime), and R_SyncGpu sleeps g_maxFpsWaitTime.
int Com_FrameLimit(int minMsec)
{
	int now = Sys_Milliseconds();
	int msec = (int)((unsigned int)now - (unsigned int)com_frameTime);
	if (msec < 0)
		msec = 0;
	g_maxFpsWaitTime = minMsec - msec;
	if (g_maxFpsWaitTime > 0)
	{
		now = (int)((unsigned int)now + (unsigned int)g_maxFpsWaitTime);
		msec = minMsec;
	}
	else
	{
		g_maxFpsWaitTime = 0;
	}
	com_frameTime = now;
	return msec;
}

// Inlined (PS4 PDB, common.cpp:7493)
static void Com_UpdateSlowMotion(int msec)
{
	if (!g_slowmoCommon.enable)
		return;
	const float start = g_slowmoCommon.startTimescale;
	const float end = g_slowmoCommon.endTimescale;
	if (g_slowmoCommon.endMsec != g_slowmoCommon.startMsec)
	{
		const int duration = (int)((unsigned int)g_slowmoCommon.endMsec - (unsigned int)g_slowmoCommon.startMsec);
		com_codeTimeScale = (end - start) * (float)msec / (float)duration + com_codeTimeScale;
		if (!(end > start && com_codeTimeScale >= end) && !(start > end && end >= com_codeTimeScale) && start != end)
			return;
	}
	g_slowmoCommon.enable = false;
	com_codeTimeScale = end;
}

// Inlined (XB360 PDB, common.cpp:7006)
static int Com_TimeScaleMsec(int msec)
{
	Com_UpdateSlowMotion(msec);
	com_timescaleValue = com_codeTimeScale;
	if (com_fixedtime->current.integer)
	{
		com_timescaleValue = (float)com_fixedtime->current.integer / (float)msec;
		msec = com_fixedtime->current.integer;
		g_acculMsec = 0.0f;
	}
	else if (com_timescaleValue == 1.0f)
	{
		g_acculMsec = 0.0f;
	}
	else
	{
		const float scaled = (float)msec * com_timescaleValue + g_acculMsec;
		msec = (int)scaled;
		g_acculMsec = scaled - (float)msec;
	}
	if (msec < 1)
		msec = 1;
	return msec;
}

// Inlined (XB360 PDB, common.cpp:3270)
static void Com_UpdateAllGamePadCheats(LocalClientNum_t localClientNum)
{
	GamePadCheat *cheat = &s_gamePadCheat;

	if (cl_multi_gamepads_enabled || !cheat->buttons[0] || (!cheat->function && !cheat->command))
		return;
	if (cheat->menu && cheat->menu[0])
	{
		if (!sub_140222950() || !LUI_IsMenuOpenAndVisible(LOCAL_CLIENT_0, cheat->menu))
		{
			cheat->time = 0;
			cheat->index = 0;
			return;
		}
	}
	const int controllerIndex = CL_ControllerIndexFromClientNum(localClientNum);
	for (int i = 0; i < 2; i++)
	{
		if (cheat->heldButtons[i] && GPad_GetButton(controllerIndex, (GamePadButton)cheat->heldButtons[i]) == 0.0f)
		{
			cheat->time = 0;
			cheat->index = 0;
			return;
		}
	}
	if (GPad_IsButtonPressed(controllerIndex, (GamePadButton)cheat->buttons[cheat->index]))
	{
		cheat->time = 0;
		cheat->index++;
		if (cheat->index >= 10 || !cheat->buttons[cheat->index])
		{
			cheat->index = 0;
			if (cheat->function)
				cheat->function();
			if (cheat->command)
				Cbuf_InsertText(LOCAL_CLIENT_0, cheat->command);
			if (cheat->soundAlias)
				SND_PlayLocalSoundAliasByName(LOCAL_CLIENT_0, cheat->soundAlias, 0);
			return;
		}
	}
	cheat->time = (int)((unsigned int)cheat->time + (unsigned int)cls.frametime);
	if (cheat->time > 400)
	{
		cheat->time = 0;
		cheat->index = 0;
	}
}

// Inlined (XB360 PDB, common.cpp:7315): disconnected with no menu up opens the main menu
static void Com_UpdateMenu()
{
	if (clientUIActives[0].connectionState != CA_DISCONNECTED)
		return;
	if (PartyHost_IsServerRunning(Lobby_GetPartyData()) || PartyAtomic_IsJoiningActive(unk_1442D03F0)
	    || Live_AcceptingInvite() || UI_IsFullscreen(LOCAL_CLIENT_0) || LUI_COD_AnyActiveMenus(LOCAL_CLIENT_0))
		return;
	UI_SetActiveMenu(LOCAL_CLIENT_0, sub_140527D90(LOCAL_CLIENT_0));
}

// Store 140460400 (XB360 PDB, common.cpp:7394)
void Com_Frame_Try_Block_Function()
{
	Com_WriteConfiguration();
	Sys_UpdateHotkeyBlock();
	SetAnimCheck(com_animCheck->current.enabled);

	const int minMsec = Com_FrameMinMsec();
	Win_UpdateThreadLock();
	const int slot = (int)com_frameIndex % 3;
	com_frameIndex++;
	Com_EventLoop();
	int msec = Com_FrameLimit(minMsec);
	const int maxMsec = com_sv_running->current.enabled ? com_maxFrameTime->current.integer : 5000;
	if (msec > maxMsec)
		msec = maxMsec;
	float frametime = (float)msec * 0.001f;

	// smoothing: the frame's time is shared with the two slots of the frames around it
	msec = SV_ClientFrameRateFix(msec);
	if (msec <= 40)
	{
		com_lastFrameTime[0] += msec;
		com_lastFrameTime[1] += msec;
		com_lastFrameTime[2] += msec;
		com_lastFrameTimeFloat[0] += frametime;
		com_lastFrameTimeFloat[1] += frametime;
		com_lastFrameTimeFloat[2] += frametime;
		const int total = com_lastFrameTime[slot] >= minMsec ? com_lastFrameTime[slot] : minMsec;
		com_lastFrameTime[slot] =
		    (com_lastFrameTime[0] + com_lastFrameTime[1] + com_lastFrameTime[2] - 2 * total) * 2 / 6;
		const float minTime = (float)minMsec * 0.001f;
		const float totalTime = com_lastFrameTimeFloat[slot] > minTime ? com_lastFrameTimeFloat[slot] : minTime;
		const float sum =
		    0.0f + com_lastFrameTimeFloat[0] + com_lastFrameTimeFloat[1] + com_lastFrameTimeFloat[2];
		com_lastFrameTimeFloat[slot] = (sum + sum - totalTime * 4.0f) / 6.0f;
		frametime = totalTime / 3.0f;
		msec = (total + slot) / 3;
		if (msec == 0)
			msec = 1;
	}
	else
	{
		com_lastFrameTime[0] += 40;
		com_lastFrameTime[1] += 40;
		com_lastFrameTime[2] += 40;
		com_lastFrameTimeFloat[0] += 40 * 0.001f;
		com_lastFrameTimeFloat[1] += 40 * 0.001f;
		com_lastFrameTimeFloat[2] += 40 * 0.001f;
		com_lastFrameTime[slot] = 0;
		com_lastFrameTimeFloat[slot] = 0.0f;
	}
	msec = Com_TimeScaleMsec(msec);

	Cbuf_Execute(LOCAL_CLIENT_0, CL_ControllerIndexFromClientNum(LOCAL_CLIENT_0));
	GamerProfile_UpdateSystemDvars();
	SV_Frame(msec);
	sub_140193A70();
	sub_140194450();
	R_SetEndTime(com_frameTime);
	sub_140316290(msec, frametime);
	DB_StreamTabulationSetMsec(msec);
	Com_EventLoop();
	Cbuf_Execute(LOCAL_CLIENT_0, CL_ControllerIndexFromClientNum(LOCAL_CLIENT_0));
	Com_UpdateAllGamePadCheats(LOCAL_CLIENT_0);
	RMsg_SendMessages();
	CL_Frame(LOCAL_CLIENT_0);
	dvar_modifiedFlags &= ~0x200;
	Com_UpdateMenu();
	if (SND_ExistsPendingRestore())
		sub_140316AD0(0);
	SCR_UpdateScreen();
	SCR_UpdateRumble();
	if (unk_1442B53B8)
	{
		unk_1442B53B8 = 0;
		Live_ConfirmAcceptInvitation_ReinitNeeded();
		Live_ConfirmAcceptInvitation();
	}
}

// Store 140463320 (XB360 PDB Com_StartHunkUsers, common.cpp:6516): the renderer, the menus' fastfiles and the main menu,
// after Com_Init and after an error
void Com_StartHunkUsers()
{
	if (com_sv_running->current.enabled)
		return;
	if (__intrinsic_setjmp(Sys_GetValue(2), __builtin_frame_address(0)))
		Sys_Error(va("Failed init after: %s", com_errorMessage));
	if (!cls.rendererStarted)
		CL_InitRenderer();
	sub_14045F6C0(0);
	UI_SetActiveMenu(LOCAL_CLIENT_0, 0);
	IN_Frame();
	if (!__intrinsic_setjmp(Sys_GetValue(2), __builtin_frame_address(0)))
		Com_EventLoop();
}

// Store 140460380 (PS4 PDB Com_Frame, common.cpp:8559): one frame. Com_Error jumps back here.
void Com_Frame()
{
	if (!__intrinsic_setjmp(Sys_GetValue(2), __builtin_frame_address(0)))
	{
		DB_Update();
		Com_Frame_Try_Block_Function();
		com_frameNumber++;
	}
	if (com_errorEntered)
	{
		Com_EnterError();
		Sys_LeaveCriticalSection((CriticalSection)2);  // CRITSECT_COM_ERROR
		if (Sys_IsMainThread())
		{
			R_ComErrorCleanup(0);
			R_PushRemoteScreenUpdate(g_comErrorRemoteScreenUpdateNesting);
		}
		com_errorEnteringCount--;
		Com_ErrorCleanup();
		Com_StartHunkUsers();
	}
}
