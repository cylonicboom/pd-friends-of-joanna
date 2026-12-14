#include <ultra64.h>
#include "constants.h"
#include "game/menu.h"
#include "game/lv.h"
#include "game/music.h"
#include "game/mplayer/mplayer.h"
#include "game/options.h"
#include "game/stagemusic.h"
#include "bss.h"
#include "lib/snd.h"
#include "lib/music.h"
#include "data.h"
#include "types.h"
#ifndef PLATFORM_N64
#include "prof.h"
#else
#define PROF_EVENT(e, id, value)
#endif
#ifndef PLATFORM_N64
#include "system.h"
// MUSICDIAG (#396) - temporary probe: who asks the music for what, in order
#define MUSICDIAG(fmt, ...) sysLogPrintf(LOG_NOTE, "MUSICDIAG: f=%d stage=%02x root=%d menutrack=%d " fmt, \
		g_Vars.lvframenum, g_Vars.stagenum, (s32)g_MenuData.root, g_MenuTrack, ##__VA_ARGS__)
#else
#define MUSICDIAG(fmt, ...)
#endif

#define FADETYPE_STOP  0
#define FADETYPE_PAUSE 1

s32 g_MusicStageNum;
struct musicevent g_MusicEventQueue[40];
struct seqchannel g_SeqChannels[3];
u32 g_AudioXReasonsActive[4];
s32 g_MusicXReasonMinDurations[4];
s32 g_MusicXReasonMaxDurations[4];

s32 g_MenuTrack = -1;
s32 g_MusicEventQueueLength = 0;
s32 g_TemporaryPrimaryTrack = -1;
s32 g_TemporaryAmbientTrack = -1;

#if VERSION >= VERSION_NTSC_1_0
s32 g_MusicSavedInterval240 = -1;
#endif

u32 g_MusicNextEventId = 0;
bool g_MusicNrgIsActive = false;
bool g_MusicMpDeathIsPlaying = false;
s32 g_MusicInterval240 = 15;
s32 g_MusicSleepRemaining240 = 0;
bool g_MusicSoloDeathIsPlaying = false;

#if VERSION >= VERSION_NTSC_1_0
u16 g_MusicVolume = 0x5000;
#endif

s32 g_MusicDeathTimer240 = 0;   // Counts down 5 seconds while death music plays
s32 g_MusicAge60 = 0;           // The current age of the MP track being played
s32 g_MusicLife60 = TICKS(120); // The max age of any MP track (this value is changed in MP code)
s32 g_MusicSilenceTimer60 = 0;  // Counts down the 2 second silence between MP track changes

#ifndef PLATFORM_N64
s32 g_MusicDisableMpDeath = false;

// Chaos "Silo Countdown" music suppression (Kai fork): while set, every
// music-restart path (primary / ambient / nrg / menu) early-returns, so the
// sequenced game music stays silent for the whole effect even when closing the
// pause menu would otherwise restart it (musicEndMenu -> musicStartPrimary).
// Deliberately does NOT touch g_MusicVolume / the slider, so a pd.play_file
// track that follows the music volume is unaffected. Set/cleared via
// pd.stage_music (chraiLuaStageMusic); force-cleared on stage load (lv.c) so it
// can never get stuck silent.
s32 g_MusicSuppressed = 0;
#endif

#if VERSION < VERSION_NTSC_1_0
const char var7f1b2030nb[] = "MUSIC : musicPlayLevel\n";
const char var7f1b2048nb[] = "MUSIC : SWITCHING TO CORRECT AMBIENT TUNE\n";
const char var7f1b2074nb[] = "musicStartLevel\n";
const char var7f1b2088nb[] = "musicEndLevel\n";
const char var7f1b2098nb[] = "musicStartNRG\n";
const char var7f1b20a8nb[] = "musicEndNRG\n";
const char var7f1b20b8nb[] = "musicStartWatch start\n";
const char var7f1b20d0nb[] = "musicEndWatch start\n";
const char var7f1b20e8nb[] = "musicEndWatch end\n";
const char var7f1b20fcnb[] = "musicStartDead\n";
const char var7f1b210cnb[] = "musicStartTemporary\n";
const char var7f1b2124nb[] = "musicEndTemporary\n";
const char var7f1b2138nb[] = "musicStartCutscene\n";
const char var7f1b214cnb[] = "musicEndCutscene\n";
const char var7f1b2160nb[] = "musicStartAmbient : Tune=%d\n";
const char var7f1b2180nb[] = "musicEndAmbient\n";
#endif

char *var80084100[] = {
	"null",
	"leveltune",
	"nrgtune,watchtune,mpdeathtune",
	"ambience",
	"NULL",
	"playing",
	"paused",
};

#if VERSION >= VERSION_PAL_FINAL
u32 var8008465cpf = 0;
#endif

const char var7f1b7918[] = "MUSIC : activedeath=%d\n";

u16 musicGetVolume(void)
{
#if VERSION >= VERSION_NTSC_1_0
	u32 volume;

	if (g_Vars.stagenum == STAGE_CREDITS) {
		return 0x5000;
	}

	if (g_MusicVolume < 0x5000) {
		volume = g_MusicVolume;
	} else {
		volume = 0x5000;
	}

	return volume;
#else
	return optionsGetMusicVolume();
#endif
}

/**
 * fojo: the pause menu track plays under the game's music setting rather than
 * at it. runtime so the imgui audio panel can tune it live; registered as
 * Game.MenuMusicDivisor.
 */
s32 g_MusicMenuVolumeDivisor = 5;

u16 musicApplyMenuDivisor(u16 volume)
{
	s32 divisor = g_MusicMenuVolumeDivisor;

	if (divisor < 1) {
		divisor = 1;
	}

	return (u16)(volume / divisor);
}

u16 musicGetMenuVolume(void)
{
	return musicApplyMenuDivisor(musicGetVolume());
}

void musicSetVolume(u16 volume)
{
	s32 i;

#if VERSION >= VERSION_NTSC_1_0
	if (volume > 0x5000) {
		volume = 0x5000;
	}
#endif

	for (i = 0; i < ARRAYCOUNT(g_SeqChannels); i++) {
		if (g_SeqChannels[i].tracktype != TRACKTYPE_NONE && g_SeqChannels[i].tracktype != TRACKTYPE_AMBIENT) {
			// fojo: the menu track keeps its reduced level. the music slider
			// lives inside the pause menu, so this path runs while the menu
			// track is playing and would otherwise snap it to full.
			if (g_SeqChannels[i].tracktype == TRACKTYPE_MENU) {
				// scale the incoming value, not musicGetMenuVolume(): g_MusicVolume
				// is not assigned until after this loop, so the getter would still
				// be reading the previous setting.
				seqSetVolume(&g_SeqInstances[i], musicApplyMenuDivisor(volume));
			} else {
			seqSetVolume(&g_SeqInstances[i], volume);
			}
		}
	}

#if VERSION >= VERSION_NTSC_1_0
	g_MusicVolume = volume;
#endif
}

bool musicIsTrackState(s32 tracktype, s32 state)
{
	s32 i;

	for (i = 0; i < ARRAYCOUNT(g_SeqChannels); i++) {
		if (g_SeqChannels[i].tracktype == tracktype) {
			switch (state) {
			case AL_STOPPED:
				return !g_SeqChannels[i].inuse;
			case AL_PLAYING:
				return g_SeqChannels[i].inuse;
			case AL_STOPPING:
				return g_SeqChannels[i].keepafterfade;
			}
		}
	}

	return false;
}

s32 musicGetTrackState(s32 tracktype)
{
	s32 i;

	for (i = 0; i < ARRAYCOUNT(g_SeqChannels); i++) {
		if (g_SeqChannels[i].tracktype == tracktype) {
			if (g_SeqChannels[i].keepafterfade) {
				return AL_STOPPING;
			}

			if (g_SeqChannels[i].inuse) {
				return AL_PLAYING;
			}
		}
	}

	return AL_STOPPED;
}

s32 musicGetChannelByTrackType(s32 tracktype)
{
	s32 i;

	for (i = 0; i < ARRAYCOUNT(g_SeqChannels); i++) {
		if (g_SeqChannels[i].tracktype == tracktype) {
			return i;
		}
	}

	return -1;
}

void musicQueueStartEvent(u32 tracktype, u32 tracknum, f32 arg2, u16 volume)
{
	MUSICDIAG("  queue PLAY type=%d track=%d fade=%.2f vol=%d", (s32)tracktype, (s32)tracknum, (f64)arg2, (s32)volume);
	if (!g_SndDisabled) {
		g_MusicEventQueue[g_MusicEventQueueLength].tracktype = tracktype;
		g_MusicEventQueue[g_MusicEventQueueLength].tracknum = tracknum;
		g_MusicEventQueue[g_MusicEventQueueLength].unk0c = arg2;
		g_MusicEventQueue[g_MusicEventQueueLength].volume = volume;
		g_MusicEventQueue[g_MusicEventQueueLength].eventtype = MUSICEVENTTYPE_PLAY;
		g_MusicEventQueue[g_MusicEventQueueLength].id = g_MusicNextEventId++;
		PROF_EVENT(PROF_E_MUSIC_QUEUE, g_MusicEventQueue[g_MusicEventQueueLength].id,
				(MUSICEVENTTYPE_PLAY << 24) | ((tracktype & 0xff) << 16) | (tracknum & 0xffff));
		g_MusicEventQueue[g_MusicEventQueueLength].numattempts = 0;
		g_MusicEventQueue[g_MusicEventQueueLength].failcount = 0;
		g_MusicEventQueueLength++;
	}
}

void musicQueueStopEvent(s32 tracktype)
{
	MUSICDIAG("  queue STOP type=%d", tracktype);
	if (!g_SndDisabled) {
		g_MusicEventQueue[g_MusicEventQueueLength].tracktype = tracktype;
		g_MusicEventQueue[g_MusicEventQueueLength].eventtype = MUSICEVENTTYPE_STOP;
		g_MusicEventQueue[g_MusicEventQueueLength].id = g_MusicNextEventId++;
		PROF_EVENT(PROF_E_MUSIC_QUEUE, g_MusicEventQueue[g_MusicEventQueueLength].id,
				(MUSICEVENTTYPE_STOP << 24) | ((tracktype & 0xff) << 16));
		g_MusicEventQueue[g_MusicEventQueueLength].numattempts = 0;
		g_MusicEventQueue[g_MusicEventQueueLength].failcount = 0;
		g_MusicEventQueueLength++;
	}
}

void musicQueueFadeEvent(s32 tracktype, f32 arg1, bool keepafterfade)
{
	MUSICDIAG("  queue FADE type=%d secs=%.2f keep=%d", tracktype, (f64)arg1, (s32)keepafterfade);
	if (!g_SndDisabled) {
		g_MusicEventQueue[g_MusicEventQueueLength].tracktype = tracktype;
		g_MusicEventQueue[g_MusicEventQueueLength].unk0c = arg1;
		g_MusicEventQueue[g_MusicEventQueueLength].keepafterfade = keepafterfade;
		g_MusicEventQueue[g_MusicEventQueueLength].eventtype = MUSICEVENTTYPE_FADE;
		g_MusicEventQueue[g_MusicEventQueueLength].id = g_MusicNextEventId++;
		PROF_EVENT(PROF_E_MUSIC_QUEUE, g_MusicEventQueue[g_MusicEventQueueLength].id,
				(MUSICEVENTTYPE_FADE << 24) | ((tracktype & 0xff) << 16));
		g_MusicEventQueue[g_MusicEventQueueLength].numattempts = 0;
		g_MusicEventQueue[g_MusicEventQueueLength].failcount = 0;
		g_MusicEventQueueLength++;
	}
}

void musicReset(void)
{
	MUSICDIAG("musicReset");
	s32 i;

	if (!g_SndDisabled) {
		for (i = 0; i < ARRAYCOUNT(g_AudioXReasonsActive); i++) {
			g_AudioXReasonsActive[i] = 0;
			g_MusicXReasonMinDurations[i] = 0;
			g_MusicXReasonMaxDurations[i] = 0;
		}

#if VERSION >= VERSION_NTSC_1_0
		musicSaveInterval();
		musicQueueStopAllEvent();
		musicRestoreInterval();
#else
		musicQueueStopAllEvent();
#endif

		g_MusicSoloDeathIsPlaying = false;
		g_MusicDeathTimer240 = 0;
		g_MenuTrack = -1;
		g_TemporaryPrimaryTrack = -1;
		g_TemporaryAmbientTrack = -1;
		g_MusicNrgIsActive = false;
	}
}

void musicQueueStopAllEvent(void)
{
	MUSICDIAG("musicQueueStopAllEvent");
#if VERSION >= VERSION_NTSC_1_0
	g_MusicEventQueue[0].tracktype = TRACKTYPE_6;
#endif

	g_MusicEventQueue[0].eventtype = MUSICEVENTTYPE_STOPALL;
	g_MusicEventQueue[0].id = g_MusicNextEventId++;
	g_MusicEventQueue[0].numattempts = 0;
	g_MusicEventQueue[0].failcount = 0;

	g_MusicEventQueueLength = 1;

	musicTickEvents();
}

#if VERSION >= VERSION_NTSC_1_0
void musicSaveInterval(void)
{
	g_MusicSavedInterval240 = g_MusicInterval240;
	g_MusicInterval240 = 0;
}

void musicRestoreInterval(void)
{
	g_MusicEventQueue[g_MusicEventQueueLength].tracktype = TRACKTYPE_6;
	g_MusicEventQueue[g_MusicEventQueueLength].eventtype = MUSICEVENTTYPE_SETINTERVAL;
	g_MusicEventQueue[g_MusicEventQueueLength].id = g_MusicNextEventId++;
	g_MusicEventQueue[g_MusicEventQueueLength].timer240 = g_MusicSavedInterval240;
	g_MusicEventQueueLength++;

	// @bug: This should be modifying the interval queue item, not the first queue item
	g_MusicEventQueue[0].numattempts = 0;
	g_MusicEventQueue[0].failcount = 0;
}
#endif

#define PRIMARYTRACK() (g_TemporaryPrimaryTrack != -1 ? g_TemporaryPrimaryTrack : stageGetPrimaryTrack(g_MusicStageNum))
#define AMBIENTTRACK() (g_TemporaryAmbientTrack != -1 ? g_TemporaryAmbientTrack : stageGetAmbientTrack(g_MusicStageNum))

/**
 * From the pausing-optional mod (neonnyan-github-public/mod/pausing-optional,
 * aae9e4805), which is where this was already worked out: with pausing off
 * the level's music must not start while a menu is up, because nothing will
 * pause it again.
 *
 * reason 0: stock callers. Not while a menu root is active, and not in the
 * Institute while any stage flag other than CI_IN_TRAINING is set.
 * reason 1: coming back from training, which starts it regardless.
 */
static void musicStartPrimaryNow(f32 arg0);

void musicStartPrimaryWithReason(f32 arg0, s8 reason)
{
	MUSICDIAG("musicStartPrimaryWithReason reason=%d menuroot=%d stageflags=%08x", (s32)reason, (s32)menuGetRoot(), g_StageFlags);
#ifndef PLATFORM_N64
	if (g_MusicSuppressed) {
		return;
	}

	if (reason == 1) {
		musicStartPrimaryNow(arg0);
		return;
	}

	if (g_Vars.stagenum == STAGE_CITRAINING) {
		if (g_StageFlags & ~STAGEFLAG_CI_IN_TRAINING) {
			return;
		}
	}

	if (menuGetRoot()) {
		return;
	}
#endif

	musicStartPrimaryNow(arg0);
}

void musicStartPrimary(f32 arg0)
{
	musicStartPrimaryWithReason(arg0, 0);
}

static void musicStartPrimaryNow(f32 arg0)
{
	MUSICDIAG("musicStartPrimary");
#ifndef PLATFORM_N64
	if (g_MusicSuppressed) {
		return;
	}
	{
		// Beat-game drum sync: re-learn the kick key for the new track (it's the
		// lowest-key percussion note, and only ever decreases within a track).
		extern s32 g_SndBeatKickKey;
		g_SndBeatKickKey = 127;
	}
#endif
	if (PRIMARYTRACK() >= 0) {
		musicQueueStartEvent(TRACKTYPE_PRIMARY, PRIMARYTRACK(), arg0, musicGetVolume());
	}
}

void musicStartAmbient(f32 arg0)
{
	MUSICDIAG("musicStartAmbient");
	s32 pass = false;
#ifndef PLATFORM_N64
	if (g_MusicSuppressed) {
		return;
	}
#endif

	if (AMBIENTTRACK() >= 0) {
		if (g_TemporaryAmbientTrack != -1) {
			pass = true;
		} else if (musicIsAnyPlayerInAmbientRoom()) {
			if (g_Vars.tickmode != TICKMODE_CUTSCENE && AMBIENTTRACK() != stageGetAmbientTrack(g_MusicStageNum)) {
				musicQueueStopEvent(TRACKTYPE_AMBIENT);
				musicStartTemporaryAmbient(stageGetAmbientTrack(g_MusicStageNum));
				return;
			}

			pass = true;
		}
	}

	if (pass) {
		switch (musicGetTrackState(TRACKTYPE_AMBIENT)) {
		case AL_STOPPED:
		case AL_STOPPING:
			musicQueueStartEvent(TRACKTYPE_AMBIENT, AMBIENTTRACK(), arg0, VOLUME(g_SfxVolume));
			break;
		}
	}
}

bool musicIsAnyPlayerInAmbientRoom(void)
{
	s32 i;

	if (g_Vars.tickmode == TICKMODE_CUTSCENE) {
		return false;
	}

	if (lvIsPaused()) {
		return false;
	}

	if (g_MusicSoloDeathIsPlaying) {
		return false;
	}

	if (g_MusicNrgIsActive && g_MusicMpDeathIsPlaying) {
		return false;
	}

	for (i = 0; i < PLAYERCOUNT(); i++) {
		if (g_Vars.players[i]->prop
				&& g_Vars.players[i]->prop->rooms
				&& g_Vars.players[i]->prop->rooms[0] != -1) {
			bool hasflag;

			if (g_Rooms[g_Vars.players[i]->prop->rooms[0]].flags & ROOMFLAG_PLAYAMBIENTTRACK) {
				hasflag = true;
			} else {
				hasflag = false;
			}

			if (hasflag) {
				return true;
			}
		}
	}

	return false;
}

void musicStartNrg(f32 arg0)
{
#ifndef PLATFORM_N64
	if (g_MusicSuppressed) {
		return;
	}
#endif
	musicQueueStartEvent(TRACKTYPE_NRG, stageGetNrgTrack(g_MusicStageNum), arg0, musicGetVolume());
}

/**
 * Not called.
 */
void musicStartWatch(f32 arg0)
{
	musicQueueStartEvent(TRACKTYPE_MENU, menuChooseMusic(), arg0, musicGetVolume());
}

/**
 * Play a specific track as a menu track.
 *
 * Used in credits and the soundtrack dialog in MP setup.
 */
#ifndef PLATFORM_N64
/**
 * What musicEndMenu() last did to the queue, so that a menu which closes and
 * reopens inside one frame can have it undone.
 *
 * One menu root handing over to another - the file select to the Perfect Menu
 * is the one every boot goes through - is an end and a start on the same
 * frame, for the same track. Played out as queued, that fades the menu track
 * out, starts the level's primary track, then stops the menu track, fades the
 * primary to paused and starts the menu track from the top: the menu theme
 * restarts, and the pause is aimed at a primary track that was only asked for
 * a few events earlier.
 *
 * The record is only good while nothing else has touched the queue: the length
 * and the next event id both have to be exactly what the end left them at.
 */
static s32 g_MenuEndedTrack = -1;
static s32 g_MenuEndQueueLenBefore = 0;
static s32 g_MenuEndQueueLenAfter = -1;
static u32 g_MenuEndNextEventId = 0;
#endif

#ifndef PLATFORM_N64
// set when the track was asked for by a menu opening (musicStartMenu), as
// against the credits or a script borrowing the menu slot
static bool g_MenuTrackOwnedByMenu = false;
#endif

void musicStartTrackAsMenu(s32 tracknum)
{
#ifndef PLATFORM_N64
	g_MenuTrackOwnedByMenu = false;
#endif
	MUSICDIAG("musicStartTrackAsMenu track=%d", tracknum);
#ifndef PLATFORM_N64
	if (g_MusicSuppressed) {
		return;
	}

	if (g_MenuTrack == -1
			&& tracknum == g_MenuEndedTrack
			&& g_MusicEventQueueLength == g_MenuEndQueueLenAfter
			&& g_MusicNextEventId == g_MenuEndNextEventId) {
		// The end this undoes is still sitting at the back of the queue.
		MUSICDIAG("  menu track %d carried over, %d events taken back", tracknum,
				g_MenuEndQueueLenAfter - g_MenuEndQueueLenBefore);
		g_MusicEventQueueLength = g_MenuEndQueueLenBefore;
		g_MenuEndQueueLenAfter = -1;
		g_MenuTrack = tracknum;
		return;
	}

	g_MenuEndQueueLenAfter = -1;
#endif
	if (tracknum != g_MenuTrack) {
		musicQueueStopEvent(TRACKTYPE_MENU);
		musicQueueStopEvent(TRACKTYPE_DEATH);
		musicQueueFadeEvent(TRACKTYPE_PRIMARY, 0.5f, FADETYPE_PAUSE);
		musicQueueFadeEvent(TRACKTYPE_NRG, 0.5f, FADETYPE_PAUSE);
		musicQueueFadeEvent(TRACKTYPE_AMBIENT, 0.5f, FADETYPE_PAUSE);
		musicQueueStartEvent(TRACKTYPE_MENU, tracknum, 0, musicGetMenuVolume());
	}

	g_MenuTrack = tracknum;
}

/**
 * Used when starting combat simulator matches.
 */
void musicSetStageAndStartMusic(s32 stagenum)
{
	MUSICDIAG("musicSetStageAndStartMusic newstage=%02x", stagenum);
	g_MusicStageNum = stagenum;

	musicStartPrimary(0);

	if (stageGetAmbientTrack(g_MusicStageNum) >= 0) {
		musicStartAmbient(0);
	}
}

/**
 * Used for solo missions.
 */
void musicSetStage(s32 stagenum)
{
	g_MusicStageNum = stagenum;
}

void musicStop(void)
{
	MUSICDIAG("musicStop");
#if VERSION >= VERSION_NTSC_1_0
	musicSaveInterval();
	musicQueueStopAllEvent();
	musicRestoreInterval();
#else
	musicQueueStopAllEvent();
#endif
}

void musicActivateNrg(void)
{
#if VERSION >= VERSION_NTSC_1_0
	if (!g_MusicNrgIsActive)
#endif
	{
		if (stageGetNrgTrack(g_MusicStageNum) >= 0) {
			musicQueueStopEvent(TRACKTYPE_NRG);
			musicQueueStopEvent(TRACKTYPE_MENU);
			musicQueueStopEvent(TRACKTYPE_DEATH);
			musicQueueFadeEvent(TRACKTYPE_PRIMARY, 0.5, FADETYPE_PAUSE);
			musicStartNrg(0);

			g_MusicNrgIsActive = true;
		}
	}
}

void musicDeactivateNrg(void)
{
#if VERSION >= VERSION_NTSC_1_0
	if (g_MusicNrgIsActive)
#endif
	{
		musicQueueStopEvent(TRACKTYPE_MENU);
		musicQueueStopEvent(TRACKTYPE_DEATH);
		musicQueueFadeEvent(TRACKTYPE_NRG, 1, FADETYPE_STOP);

		if (g_Vars.dontplaynrg == false) {
			musicStartPrimary(0.5);
		}

		g_MusicNrgIsActive = false;
	}
}

/**
 * Called in many places when opening a pause menu.
 */
void musicStartMenu(void)
{
	musicStartTrackAsMenu(menuChooseMusic());
#ifndef PLATFORM_N64
	g_MenuTrackOwnedByMenu = true;
#endif
}

#ifndef PLATFORM_N64
/**
 * fojo: the melody a Reality switch plays, in place of the stock explosion.
 *
 * It rides the menu slot because the file select is what is up, but at the
 * level's music volume (the menu divisor made it a whisper), and it plays to
 * its end: while it runs every menu asks for it (menuChooseMusic), so the
 * file select handing over to the next menu carries it across instead of
 * cutting to the main menu theme. musicReconcileMenu ends it.
 */
static bool g_RealityMelodyActive = false;
static s32 g_RealityMelodyAge60 = 0;

void musicStartRealityMelody(void)
{
	MUSICDIAG("musicStartRealityMelody");

	g_MenuEndQueueLenAfter = -1;

	if (g_MenuTrack != MUSIC_BETA_MELODY) {
		musicQueueStopEvent(TRACKTYPE_MENU);
		musicQueueStopEvent(TRACKTYPE_DEATH);
		musicQueueFadeEvent(TRACKTYPE_PRIMARY, 0.5f, FADETYPE_PAUSE);
		musicQueueFadeEvent(TRACKTYPE_NRG, 0.5f, FADETYPE_PAUSE);
		musicQueueFadeEvent(TRACKTYPE_AMBIENT, 0.5f, FADETYPE_PAUSE);
		musicQueueStartEvent(TRACKTYPE_MENU, MUSIC_BETA_MELODY, 0, musicGetVolume());
	}

	g_MenuTrack = MUSIC_BETA_MELODY;
	g_MenuTrackOwnedByMenu = true;
	g_RealityMelodyActive = true;
	g_RealityMelodyAge60 = 0;
}

bool musicRealityMelodyIsPlaying(void)
{
	return g_RealityMelodyActive;
}

/**
 * Once the melody has run out (or was stopped some other way), hand the slot
 * to whatever the menu that is up wants. With no menu up, the reconcile
 * below ends the owned track and the level's music comes back.
 */
static void musicTickRealityMelody(bool menuup)
{
	bool over;

	if (!g_RealityMelodyActive) {
		return;
	}

	g_RealityMelodyAge60 += g_Vars.diffframe60;

	over = g_MenuTrack != MUSIC_BETA_MELODY
		|| g_RealityMelodyAge60 > 60 * 15
		|| (g_RealityMelodyAge60 > 30
			&& g_MusicEventQueueLength == 0
			&& !musicIsTrackState(TRACKTYPE_MENU, AL_PLAYING));

	if (!over) {
		return;
	}

	MUSICDIAG("reality melody over after %d", g_RealityMelodyAge60);
	g_RealityMelodyActive = false;

	if (menuup && g_MenuTrack == MUSIC_BETA_MELODY) {
		musicStartMenu();
	}
}
#endif

void musicEndMenu(void)
{
#ifndef PLATFORM_N64
	s32 lenbefore = g_MusicEventQueueLength;
	s32 endedtrack = g_MenuTrack;
#endif

	MUSICDIAG("musicEndMenu");
#ifdef PLATFORM_N64
	musicQueueFadeEvent(TRACKTYPE_MENU, 1, FADETYPE_STOP);
#else
	// A cut, where stock fades the menu track out over a second. The fade out
	// is the one thing here that does not reliably end: the channel is handed
	// back as not in use while its track is still playing, and it is only
	// released if the sequence player's fade runs all the way down. When it
	// did not, the menu theme carried on into the level until the next menu
	// stopped it by name. A stop always lands. What was paused underneath is
	// resumed below exactly as before.
	musicQueueStopEvent(TRACKTYPE_MENU);
#endif

	if (musicIsTrackState(TRACKTYPE_NRG, AL_PLAYING)) {
		musicStartNrg(1);
	} else {
		musicStartPrimary(1);
	}

	g_MenuTrack = -1;

#ifndef PLATFORM_N64
	g_MenuEndedTrack = endedtrack;
	g_MenuEndQueueLenBefore = lenbefore;
	g_MenuEndQueueLenAfter = g_MusicEventQueueLength;
	g_MenuEndNextEventId = g_MusicNextEventId;
#endif
}

#ifndef PLATFORM_N64
/**
 * The passive check: every tick, hold the music to what the menus are doing.
 *
 * Starting and ending the menu track are one-shot calls made by whichever
 * path opens or closes a menu. A path that skips its call, or makes it at the
 * wrong moment, leaves the music wrong until the next menu. This looks at the
 * state itself: once no menu has been up for a second, the menu track must
 * not be playing and the level track must not be sitting paused under it.
 *
 * Only a track a menu asked for is ended. The credits and scripts borrow the
 * menu slot with no menu up and are left alone.
 */
void musicReconcileMenu(void)
{
	static s32 quiet60 = 0;
	bool menuup = g_MenuData.count > 0 || g_MainIsEndscreen || lvIsPaused() || mpIsPaused();
	s32 i;

	for (i = 0; i < MAX_PLAYERS && !menuup; i++) {
		if (g_Vars.players[i] && g_Vars.players[i]->pausemode != PAUSEMODE_UNPAUSED) {
			menuup = true;
		}
	}

	musicTickRealityMelody(menuup);

	if (menuup || g_MusicEventQueueLength > 0 || g_Vars.in_cutscene) {
		quiet60 = 0;
		return;
	}

	quiet60 += g_Vars.diffframe60;

	if (quiet60 < 60) {
		return;
	}

	if (g_MenuTrack != -1) {
		if (g_MenuTrackOwnedByMenu) {
			MUSICDIAG("reconcile: no menu up, menu track %d still owned - ending it", g_MenuTrack);
			musicEndMenu();
			g_MenuEndQueueLenAfter = -1;
			quiet60 = 0;
		}
		return;
	}

	if (musicIsTrackState(TRACKTYPE_MENU, AL_PLAYING)) {
		MUSICDIAG("reconcile: no menu up, menu channel still in use - stopping it");
		musicQueueStopEvent(TRACKTYPE_MENU);
		quiet60 = 0;
		return;
	}

	if (!g_MusicNrgIsActive && !g_MusicSoloDeathIsPlaying && !g_Vars.normmplayerisrunning
			&& g_MusicDeathTimer240 <= 0
			&& musicGetTrackState(TRACKTYPE_PRIMARY) == AL_STOPPING) {
		MUSICDIAG("reconcile: no menu up, level track still paused - resuming it");
		musicStartPrimary(1);
		quiet60 = 0;
	}
}
#endif

/**
 * fojo: dying in a team mission plays the beta melody, not the combat sim's
 * death tune
 */
static s32 musicDeathTrack(s32 vanilla)
{
#ifndef PLATFORM_N64
	if (g_MissionConfig.isteam) {
		return MUSIC_BETA_MELODY;
	}
#endif

	return vanilla;
}

void musicStartSoloDeath(void)
{
	g_MusicSoloDeathIsPlaying = true;

#if VERSION >= VERSION_NTSC_1_0
	musicSaveInterval();
#endif

	musicQueueStopEvent(TRACKTYPE_MENU);
	musicQueueStopEvent(TRACKTYPE_DEATH);
	musicUnsetXReason(-1);
	musicQueueStopEvent(TRACKTYPE_NRG);
	musicQueueStopEvent(TRACKTYPE_PRIMARY);
	musicQueueStopEvent(TRACKTYPE_AMBIENT);
	musicQueueStartEvent(TRACKTYPE_PRIMARY, musicDeathTrack(MUSIC_DEATH_SOLO), 0, VOLUME(g_SfxVolume) > musicGetVolume() ? VOLUME(g_SfxVolume) : musicGetVolume());

#if VERSION >= VERSION_NTSC_1_0
	musicRestoreInterval();
#endif
}

void _musicStartMpDeath(f32 arg0)
{
#if VERSION >= VERSION_NTSC_1_0
	musicSaveInterval();
	musicQueueStartEvent(TRACKTYPE_DEATH, musicDeathTrack(MUSIC_DEATH_MP), arg0, VOLUME(g_SfxVolume) > musicGetVolume() ? VOLUME(g_SfxVolume) : musicGetVolume());
	musicRestoreInterval();
#else
	musicQueueStartEvent(TRACKTYPE_DEATH, MUSIC_DEATH_MP, arg0, VOLUME(g_SfxVolume) > musicGetVolume() ? VOLUME(g_SfxVolume) : musicGetVolume());
#endif
}

void musicStartMpDeath(void)
{
#ifndef PLATFORM_N64
	if (g_MusicDisableMpDeath) {
		return;
	}
#endif

#if VERSION >= VERSION_NTSC_1_0
	musicSaveInterval();
#endif

	musicQueueStopEvent(TRACKTYPE_MENU);
	musicQueueStopEvent(TRACKTYPE_DEATH);
	musicQueueStopEvent(TRACKTYPE_AMBIENT);

	if (g_MusicNrgIsActive) {
		musicQueueFadeEvent(TRACKTYPE_NRG, 0.1f, FADETYPE_PAUSE);
	} else {
		musicQueueFadeEvent(TRACKTYPE_PRIMARY, 0.1f, FADETYPE_PAUSE);
	}

	_musicStartMpDeath(0);

	g_MusicDeathTimer240 = TICKS(1200);
	g_MusicMpDeathIsPlaying = true;

#if VERSION >= VERSION_NTSC_1_0
	musicRestoreInterval();
#endif
}

void musicEndDeath(void)
{
	musicQueueFadeEvent(TRACKTYPE_DEATH, 2, FADETYPE_STOP);

	if (g_MusicNrgIsActive) {
		musicStartNrg(2);
	} else {
		musicStartPrimary(2);
	}

	g_MusicMpDeathIsPlaying = false;
}

/**
 * Stop all other music and play the given track.
 *
 * It's used by the AI scripting language, specifically for CI training and
 * the Skedar King battle.
 *
 * The track type used is primary.
 */
void musicPlayTrackIsolated(s32 tracknum)
{
	MUSICDIAG("musicPlayTrackIsolated track=%d", tracknum);
#if VERSION >= VERSION_NTSC_1_0
	musicSaveInterval();
#endif

	musicQueueStopEvent(TRACKTYPE_MENU);
	musicQueueStopEvent(TRACKTYPE_DEATH);
	musicUnsetXReason(-1);
	musicQueueStopEvent(TRACKTYPE_NRG);
	musicQueueStopEvent(TRACKTYPE_PRIMARY);
	musicQueueStopEvent(TRACKTYPE_AMBIENT);
	musicQueueStartEvent(TRACKTYPE_PRIMARY, tracknum, 0, musicGetVolume());

#if VERSION >= VERSION_NTSC_1_0
	musicRestoreInterval();
#endif
}

/**
 * Restart the level's default tracks after using the isolated track above.
 *
 * It's used by the AI scripting language, specifically when ending CI training.
 */
void musicPlayDefaultTracks(void)
{
	MUSICDIAG("musicPlayDefaultTracks");
	musicQueueStopEvent(TRACKTYPE_PRIMARY);
	musicQueueStopEvent(TRACKTYPE_AMBIENT);
	musicStartPrimaryWithReason(0.5f, 1);
}

/**
 * Used by the title screen, as well as AF1's NRG theme which never ends.
 */
void musicStartTemporaryPrimary(s32 tracknum)
{
	MUSICDIAG("musicStartTemporaryPrimary track=%d", tracknum);
	musicQueueStopEvent(TRACKTYPE_PRIMARY);

	g_TemporaryPrimaryTrack = tracknum;

	musicStartPrimary(0.5f);
}

/**
 * Used by AI scripting on each stage.
 *
 * The cutscene track is played with a primary tracktype.
 *
 * The NRG theme will not play while a cutscene theme is active.
 */
void musicStartCutscene(s32 tracknum)
{
	MUSICDIAG("musicStartCutscene track=%d", tracknum);
	u32 volume;

	musicQueueStopEvent(TRACKTYPE_MENU);
	musicQueueStopEvent(TRACKTYPE_DEATH);
	musicUnsetXReason(-1);
	musicQueueStopEvent(TRACKTYPE_NRG);
	musicQueueStopEvent(TRACKTYPE_PRIMARY);

	if (g_SfxVolume < musicGetVolume()) {
		volume = musicGetVolume();
	} else {
		volume = g_SfxVolume;
	}

	musicQueueStartEvent(TRACKTYPE_PRIMARY, tracknum, 0, volume);

	g_Vars.dontplaynrg = true;
}

/**
 * Used by AI scripting on each stage.
 */
void musicEndCutscene(void)
{
	MUSICDIAG("musicEndCutscene");
	g_Vars.dontplaynrg = false;

	if (!g_IsTitleDemo) {
		musicQueueStopEvent(TRACKTYPE_PRIMARY);
		musicQueueStopEvent(TRACKTYPE_AMBIENT);
		musicStartPrimary(0.5f);
	}
}

/**
 * Used by AI scripting, and only to set the ambient track during the Defection
 * intro and Extraction outro to traffic noises.
 */
void musicStartTemporaryAmbient(s32 tracknum)
{
	g_TemporaryAmbientTrack = tracknum;
	musicQueueStopEvent(TRACKTYPE_AMBIENT);

	musicQueueStartEvent(TRACKTYPE_AMBIENT, tracknum, 0, VOLUME(g_SfxVolume));
}

void musicEndTemporaryAmbient(void)
{
	g_TemporaryAmbientTrack = -1;
	musicQueueStopEvent(TRACKTYPE_AMBIENT);
}

void musicSetXReason(s32 reason, u32 minsecs, u32 maxsecs)
{
	if (g_AudioXReasonsActive[reason] == false) {
		g_AudioXReasonsActive[reason] = true;
		g_MusicXReasonMinDurations[reason] = minsecs * TICKS(240);
		g_MusicXReasonMaxDurations[reason] = maxsecs * TICKS(240);
	}
}

void musicUnsetXReason(s32 reason)
{
	s32 i;

	if (reason >= 0) {
		g_AudioXReasonsActive[reason] = false;
	} else {
		for (i = 0; i < ARRAYCOUNT(g_AudioXReasonsActive); i++) {
			g_AudioXReasonsActive[i] = false;
			g_MusicXReasonMinDurations[i] = 0;
			g_MusicXReasonMaxDurations[i] = 0;
		}

#if VERSION >= VERSION_NTSC_1_0
		if (g_MusicNrgIsActive) {
			musicDeactivateNrg();
		}
#endif
	}
}

/**
 * Called by musicTick every 0.25 seconds.
 */
void musicTickAmbient(void)
{
	if (g_TemporaryAmbientTrack == -1) {
		if (musicIsAnyPlayerInAmbientRoom()) {
			musicStartAmbient(1);
		} else if (musicGetTrackState(TRACKTYPE_AMBIENT) == AL_PLAYING) {
			musicQueueFadeEvent(TRACKTYPE_AMBIENT, 1, FADETYPE_PAUSE);
		}
	} else if (stageGetAmbientTrack(g_MusicStageNum) >= 0) {
		musicStartAmbient(1);
	}
}

void func0f16e1cc(void)
{
	// empty
}
