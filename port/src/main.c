#include "nametrace.h" // NAMETRACE: temporary
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <PR/ultratypes.h>
#include <PR/ultrasched.h>
#include <PR/os_message.h>

#include "lib/main.h"
#include "game/modspectate.h"
#include "bss.h"
#include "data.h"

#include "video.h"
#include "audio.h"
#include "input.h"
#include "fs.h"
#include "romdata.h"
#include "config.h"
#include "savequeue.h"
#include "seatprofile.h"
#include "game/music.h"
#include "mod.h"
#include "game/menugfx.h"
#include "lib/snd.h"
#include "system.h"
#include "savedump.h"
#include "utils.h"
#include "game/mplayer/setup.h"
#include "ext_tex.h"
#include "watchdog.h"
#include "skinmatch.h"
#include "mpk.h"
#include "textrace.h"
#include "game/luaai.h"
#include "det.h"
#include "prof.h"
#include "net/net.h"
#include "net/netupnp.h"

u32 g_OsMemSize = 0;
s32 g_OsMemSizeMb = 256;
u8 g_Is4Mb = 0;
s8 g_Resetting = false;
OSSched g_Sched;

OSMesgQueue g_MainMesgQueue;
OSMesg g_MainMesgBuf[32];

u8 *g_MempHeap = NULL;
u32 g_MempHeapSize = 0;

u32 g_VmNumTlbMisses = 0;
u32 g_VmNumPageMisses = 0;
u32 g_VmNumPageReplaces = 0;
u8 g_VmShowStats = 0;

s32 g_TickRateDiv = 1;
s32 g_TickExtraSleep = true;

s32 g_SkipIntro = false;
s32 g_BootPreviewer = false; // --previewer: park the title on the head/body chooser
s32 g_BootPreviewerCycle = 0;   // --previewer-cycle N: step the head every N ticks
char g_BootPreviewerHead[64] = "";
char g_BootPreviewerBody[64] = "";
char g_BootBodyName[64] = "";   // --boot-body <name>: solo boots wear this body
char g_DefaultProfile[64] = "";
char g_DefaultReality[64] = "";

s32 g_FileAutoSelect = -1;

// Game.LuaAiMode: 0 = off, 1 = on, 2 = auto, on exactly when a Lua script
// is detected. Not Game.LuaAi: builds that had that key wrote LuaAi=0 as
// their default, which would now read as forced off. Kept apart from
// g_LuaAiEnabled, which --lua-ai / --no-lua-ai force for one run and which
// must not be written back to pd.ini.
#define LUA_AI_CONFIG_OFF  0
#define LUA_AI_CONFIG_ON   1
#define LUA_AI_CONFIG_AUTO 2
static s32 g_LuaAiConfig = LUA_AI_CONFIG_AUTO;

bool g_DebugEndscreen = false;
bool g_DebugMenu = false;
bool g_DebugModels = false;
bool g_DebugSplit = false;

extern s32 g_StageNum;

s32 bootGetMemSize(void)
{
	return (s32)g_OsMemSize;
}

void *bootAllocateStack(s32 threadid, s32 size)
{
	static u8 bruh[0x1000];
	return bruh;
}

void bootCreateSched(void)
{
	osCreateMesgQueue(&g_MainMesgQueue, g_MainMesgBuf, ARRAYCOUNT(g_MainMesgBuf));
	if (osTvType == OS_TV_MPAL) {
		osCreateScheduler(&g_Sched, NULL, OS_VI_MPAL_LAN1, 1);
	} else {
		osCreateScheduler(&g_Sched, NULL, OS_VI_NTSC_LAN1, 1);
	}
}

static void gameInit(void)
{
	osMemSize = g_OsMemSizeMb * 1024 * 1024;

	for (s32 i = 0; i < MAX_PLAYERS; ++i) {
		struct extplayerconfig *cfg = g_PlayerExtCfg + i;
		cfg->fovzoommult = cfg->fovzoom ? cfg->fovy / 60.0f : 1.0f;
	}

	if (g_HudCenter == HUDCENTER_NORMAL) {
		g_HudAlignModeL = G_ASPECT_CENTER_EXT;
		g_HudAlignModeR = G_ASPECT_CENTER_EXT;
	} else if (g_HudCenter == HUDCENTER_WIDE) {
		g_HudAlignModeL = G_ASPECT_LEFT_EXT | G_ASPECT_WIDE_EXT;
		g_HudAlignModeR = G_ASPECT_RIGHT_EXT | G_ASPECT_WIDE_EXT;
	}
}

static void cleanup(void)
{
	sysLogPrintf(LOG_NOTE, "shutdown");
	if (!g_NameTraceExiting) {
		g_NameTraceExiting = 1 + sysQuitRequested();
	}
	nameTracef("cleanup: atexit shutdown begins (exit=%d: 1 plain exit, 2 window close, 3 signal)", g_NameTraceExiting);
	nameTraceDumpSeats("cleanup before netDisconnect");
	texTraceDump();
	// netplay: leave the session cleanly (flushes the diag log) and finish the
	// async UPnP unmap (bounded, only when a mapping exists).
	netDisconnect();
	netUpnpShutdown();
	nameTraceDumpSeats("cleanup before flush");
	// the blind server never loaded binds (inputInit returned early); saving
	// them would write empty bind strings into a pd.ini a client may share
	if (g_NetDedicatedMode != 1) {
		inputSaveBinds();
	}
	// inputSaveBinds only refreshes the in-memory bind strings the config
	// table points at, so nothing has marked pd.ini dirty. Shutdown has
	// always written it unconditionally; keep that.
	saveQueueMarkConfig();
	// Commits pd.ini and eeprom.bin together. eeprom needed nothing here
	// before, because every block write had already hit the disk.
	saveQueueFlush();
	nameTraceDumpSeats("cleanup after flush");
	videoShutdown();
	crashShutdown();
	// TODO: actually shut down all subsystems
}

/*
 * Only ask (sysRequestQuit): the frame loop quits at the end of the frame.
 * exit() from here ran the atexit flush from wherever the signal landed,
 * pak writes included. A second signal while the first is still pending
 * means the loop is stuck; leave without flushing - the files on disk are
 * the last complete flush, which beats committing a half-written one.
 */
static void handleTermSignal(int sig)
{
	if (sysQuitRequested() != SYS_QUIT_NONE) {
		_Exit(128 + sig);
	}

	sysRequestQuit(SYS_QUIT_SIGNAL);
}

int main(int argc, const char **argv)
{
	sysInitArgs(argc, argv);

	// reads a save file off disk and exits before anything is initialised
	if (sysArgCheck("--save-dump")) {
		saveDumpFromArgs();
	}

	// --captain-key <pak|serial>: the pak's pk: principal from pd.ini, then
	// exit. Needs the save dir resolved and pd.ini parsed, nothing else - no
	// ROM, no window. Log lines go to stderr so stdout is just the answer.
	if (sysArgCheck("--captain-key")) {
		g_SysLogToStderr = 1;
		sysInit();
		fsInit();
		configInit();
		netCaptainKeyCli();
	}

	// the asset command line owns stdout; see assetCliFromArgs in pdmain.c
	if (sysArgCheck("--asset") || sysArgCheck("--asset-probe")) {
		g_SysLogToStderr = 1;
	}

	if (!sysArgCheck("--no-crash-handler")) {
		crashInit();
	}

	sysInit();
	fsInit();
	configInit();
	// before inputInit parses the binds it moves
	seatProfileMigrateLegacy();

	// --dedicated is the blind runtime (kai): no window, no GL, no audio
	// device, no input, and mainTick mirrors lvRender's gameplay instead of
	// calling it. Peeked at here because netInit, which owns the latch, runs
	// after these inits. --dedicated-windowed is the host that still draws.
	if (sysArgCheck("--dedicated")) {
		g_NetDedicatedMode = 1;
	} else if (sysArgCheck("--dedicated-windowed")) {
		g_NetDedicatedMode = 2;
	}
	if (g_NetDedicatedMode) {
		sysLogPrintf(LOG_NOTE, "starting dedicated server (mode %d: %s)",
				g_NetDedicatedMode, g_NetDedicatedMode == 1 ? "blind" : "windowed");
	}

	videoInit();
	inputInit();
	mpkInit();
	audioInit();
	romdataInit();

	g_ValidGbcRomFound = romdataCheckGbcRom();

	gameInit();


	atexit(cleanup);

	signal(SIGINT, handleTermSignal);
	signal(SIGTERM, handleTermSignal);

	bootCreateSched();

	g_OsMemSize = osGetMemSize();

	g_MempHeapSize = g_OsMemSize;
	g_MempHeap = sysMemZeroAlloc(g_MempHeapSize);
	if (!g_MempHeap) {
		sysFatalError("Could not alloc %u bytes for memp heap.", g_MempHeapSize);
	}

	sysLogPrintf(LOG_NOTE, "memp heap at %p - %p", g_MempHeap, g_MempHeap + g_MempHeapSize);
	sysLogPrintf(LOG_NOTE, "rom  file at %p - %p", g_RomFile, g_RomFile + g_RomFileSize);

	// the blind server has no audio device: the mixer stays off
	g_SndDisabled = sysArgCheck("--no-sound") || g_NetDedicatedMode == 1;

	if (getenv("PD_DEBUG_ENDSCREEN")) {
		g_DebugEndscreen = true;
		sysLogPrintf(LOG_NOTE, "Endscreen debugging enabled");
	}

	if (getenv("PD_DEBUG_MENU")) {
		g_DebugMenu = true;
		sysLogPrintf(LOG_NOTE, "Menu debugging enabled");
	}

	if (getenv("PD_DEBUG_MODELS")) {
		g_DebugModels = true;
		sysLogPrintf(LOG_NOTE, "Model/mod scaling debugging enabled");
	}

	if (getenv("PD_DEBUG_SPLIT")) {
		g_DebugSplit = true;
		sysLogPrintf(LOG_NOTE, "Upper body split debugging enabled");
	}

	// Spectator from the first frame. A button press cannot happen before the
	// stage loads, and the headless runs that want this cannot press one at all.
	g_ModSpectateStart = sysArgCheck("--spectate");
	g_BootPreviewer = sysArgCheck("--previewer");
	if (g_BootPreviewer) {
		const char *head = sysArgGetString("--previewer-head");
		const char *body = sysArgGetString("--previewer-body");
		if (head) { strncpy(g_BootPreviewerHead, head, sizeof(g_BootPreviewerHead) - 1); }
		if (body) { strncpy(g_BootPreviewerBody, body, sizeof(g_BootPreviewerBody) - 1); }
		g_BootPreviewerCycle = sysArgGetInt("--previewer-cycle", 0);
		sysLogPrintf(LOG_NOTE, "previewer: title parks on the character chooser");
	}
	{
		// A probe for a mod body's first-person hands. Solo play dresses the
		// player from the outfit table, so a mod body only ever shows up in a
		// combat sim match; this wears it from the first stage boot instead.
		const char *body = sysArgGetString("--boot-body");
		if (body) {
			strncpy(g_BootBodyName, body, sizeof(g_BootBodyName) - 1);
			sysLogPrintf(LOG_NOTE, "boot-body: solo player wears '%s'", g_BootBodyName);
		}
	}

	// The Lua AI path is on when there is a script for it and off otherwise,
	// unless forced. The command line beats pd.ini, and --no-lua-ai beats
	// --lua-ai. Decided once here; plan item 0.3 re-decides when the set of
	// loaded mods changes.
	{
		const char *why;

		if (sysArgCheck("--no-lua-ai")) {
			g_LuaAiEnabled = 0;
			why = "lua ai forced off: --no-lua-ai";
		} else if (sysArgCheck("--lua-ai")) {
			g_LuaAiEnabled = 1;
			why = "lua ai forced on: --lua-ai";
		} else if (g_LuaAiConfig == LUA_AI_CONFIG_OFF) {
			g_LuaAiEnabled = 0;
			why = "lua ai forced off: Game.LuaAiMode=0";
		} else if (g_LuaAiConfig == LUA_AI_CONFIG_ON) {
			g_LuaAiEnabled = 1;
			why = "lua ai forced on: Game.LuaAiMode=1";
		} else if (luaaiScriptDetected()) {
			g_LuaAiEnabled = 1;
			why = "lua ai on: script detected";
		} else {
			g_LuaAiEnabled = 0;
			why = "lua ai off: no script";
		}

		sysLogPrintf(LOG_NOTE, "%s", why);
	}

	g_StageNum = sysArgGetInt("--boot-stage", STAGE_TITLE);

	if (g_StageNum == STAGE_TITLE && (sysArgCheck("--skip-intro") || g_SkipIntro)) {
		// shorthand for --boot-stage 0x26
		g_StageNum = STAGE_CITRAINING;
	} else if (g_StageNum < 0x01 || g_StageNum >= STAGE_TITLE) {
		// stage num out of range. 0x5d was the old STAGE_4MBMENU, back when
		// the menus sat directly above the last level; the levels now run
		// up to STAGE_TITLE - 1, so --boot-stage has to as well.
		g_StageNum = STAGE_TITLE;
	}

	if (g_NetJoinLatch || g_NetHostLatch) {
		// netplay: going straight into a session - default to profile 0 and
		// skip the intro so the latch is consumed at the main menu.
		if (sysArgGetInt("--profile", -1) < 0) {
			g_FileAutoSelect = 0;
		}
		g_StageNum = STAGE_CITRAINING;
	}

	if (g_StageNum != STAGE_TITLE) {
		sysLogPrintf(LOG_NOTE, "boot stage set to 0x%02x", g_StageNum);
	}

	// --detrec <file> / --detplay <file> [--det-exit]: determinism harness
	// (port/src/det.c). Starts at boot so a headless run can record or verify
	// without a console.
	detInitFromArgs();

	if (sysArgGetInt("--profile", -1) >= 0 || !(g_NetJoinLatch || g_NetHostLatch)) {
	g_FileAutoSelect = sysArgGetInt("--profile", -1);
	}
	if (g_FileAutoSelect >= 0) {
		sysLogPrintf(LOG_NOTE, "player profile set to %d", g_FileAutoSelect);
	}

	mainProc();

	// Mod Switch
	g_ModNum = 0;

	return 0;
}

PD_CONSTRUCTOR static void gameConfigInit(void)
{
	configRegisterInt("Game.MemorySize", &g_OsMemSizeMb, 4, 2048);
	configRegisterInt("Game.CenterHUD", &g_HudCenter, 0, 2);
	configRegisterInt("Game.MenuMouseControl", &g_MenuMouseControl, 0, 1);
	configRegisterFloat("Game.ScreenShakeIntensity", &g_ViShakeIntensityMult, 0.f, 10.f);
	configRegisterInt("Game.TickRateDivisor", &g_TickRateDiv, 0, 10);
	configRegisterInt("Game.ExtraSleep", &g_TickExtraSleep, 0, 1);
	configRegisterInt("Game.SkipIntro", &g_SkipIntro, 0, 1);
	configRegisterString("Game.DefaultProfile", g_DefaultProfile, sizeof(g_DefaultProfile));
	configRegisterString("Game.DefaultReality", g_DefaultReality, sizeof(g_DefaultReality));
	configRegisterInt("Game.DisableMpDeathMusic", &g_MusicDisableMpDeath, 0, 1);
	configRegisterInt("Game.GEMuzzleFlashes", &g_BgunGeMuzzleFlashes, 0, 1);
	configRegisterInt("Game.MaxExplosions", &g_MaxExplosions, 6, 96);
	// Game.Player<n>.* are per save file now: seatprofile.c
	}
