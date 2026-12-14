#include <ultra64.h>
#include "constants.h"
#include "constants.h"
#include "game/camdraw.h"
#include "game/cheats.h"
#include "game/player.h"
#include "game/savebuffer.h"
#include "game/bg.h"
#include "game/challenge.h"
#include "game/lang.h"
#include "game/training.h"
#include "game/gamefile.h"
#include "game/mplayer/mplayer.h"
#include "game/pak.h"
#include "game/options.h"
#include "game/utils.h"
#include "bss.h"
#include "lib/fault.h"
#include "lib/snd.h"
#include "lib/str.h"
#include "data.h"
#include "types.h"
#ifndef PLATFORM_N64
#include "system.h"
#include "net/net.h"
#endif

u8 *gamefileGetFlags(void)
{
	return g_GameFile.flags;
}

void gamefileSetFlag(u32 value)
{
	pakSetBitflag(value, g_GameFile.flags, true);
}

void gamefileUnsetFlag(u32 value)
{
	pakSetBitflag(value, g_GameFile.flags, false);
}

bool gamefileSoloIndexOk(s32 stageindex)
{
	if (stageindex >= 0 && stageindex < NUM_SOLOSTAGES) {
		return true;
	}

#ifndef PLATFORM_N64
	sysLogPrintf(LOG_ERROR, "gamefile: stage index %d is outside the %d rows the save holds; refusing the write",
			stageindex, NUM_SOLOSTAGES);
#endif
	return false;
}

u32 gamefileHasFlag(u32 value)
{
	return pakHasBitflag(value, g_GameFile.flags);
}

#ifndef PLATFORM_N64
/**
 * Whether this player has the weapon in her inventory, on its own or as
 * either half of a pair. The all-guns cheat does not count: it is not
 * carrying anything.
 */
static bool gamefilePlayerCarries(struct player *player, s32 weaponnum)
{
	struct invitem *first = player->weapons;
	struct invitem *item = first;

	while (item) {
		if (item->type == INVITEMTYPE_WEAP && item->type_weap.weapon1 == weaponnum) {
			return true;
		}

		if (item->type == INVITEMTYPE_DUAL
				&& (item->type_dual.weapon1 == weaponnum || item->type_dual.weapon2 == weaponnum)) {
			return true;
		}

		item = item->next;

		if (item == first) {
			break;
		}
	}

	return false;
}

/**
 * Save flags a completed mission sets, for a later stage or a mod to read
 * (an Operative block's `flag`, fojofriends.c). A row with a weapon sets its
 * flag only when someone on Jo's side leaves with it; WEAPON_NONE sets it on
 * the completion alone.
 *
 * XBLA's Crash Site flag is the first row: Trent's DY357-LX taken out of Crash
 * Site (GAMEFILEFLAG_CRASHSITE_LX), which XBLA reads for Jonathan in Defense.
 * Attack Ship's is a spare bit: the save's own best times can't say it was
 * beaten, since Unlock Everything (a dedicated server's default) fills them.
 */
static const struct {
	s32 stagenum;
	s32 weaponnum;
	s32 flag;
	const char *what;
} g_GamefileMissionFlags[] = {
	{ STAGE_CRASHSITE,  WEAPON_DY357LX, GAMEFILEFLAG_CRASHSITE_LX,    "left Crash Site with the DY357-LX" },
	{ STAGE_ATTACKSHIP, WEAPON_NONE,    GAMEFILEFLAG_ATTACKSHIP_DONE, "completed Attack Ship" },
};

static void gamefileSetMissionFlag(s32 flag, s32 playernum, const char *what, const char *flagname)
{
	if (!gamefileHasFlag(flag)) {
		if (playernum >= 0) {
			sysLogPrintf(LOG_NOTE, "GAMEFILE: player %d %s: save flag 0x%02x (%s) set", playernum, what, flag, flagname);
		} else {
			sysLogPrintf(LOG_NOTE, "GAMEFILE: %s: save flag 0x%02x (%s) set", what, flag, flagname);
		}

		gamefileSetFlag(flag);
	}

	netTeamKeepSaveFlag(flag);
}

/**
 * Called by both end screens where they decide the mission was completed, so
 * an abort or a failure sets nothing. For a weapon row anyone on Jo's side
 * carrying it counts, not only the player whose end screen this is: in a team
 * mission each player gets her own, and the host's copy of a remote player's
 * inventory is the one its pickups gave. Never unset.
 *
 * A dedicated server's save is defaults every boot and never written, so a
 * flag also goes into the server's record (netTeamKeepSaveFlag,
 * Net.Team.SaveFlags); a listen host's own save is what its end screen writes.
 */
void gamefileNoteCompleted(void)
{
	for (s32 r = 0; r < ARRAYCOUNT(g_GamefileMissionFlags); r++) {
		const s32 weaponnum = g_GamefileMissionFlags[r].weaponnum;
		const s32 flag = g_GamefileMissionFlags[r].flag;
		const char *what = g_GamefileMissionFlags[r].what;

		if (g_StageNum != g_GamefileMissionFlags[r].stagenum) {
			continue;
		}

		if (weaponnum == WEAPON_NONE) {
			gamefileSetMissionFlag(flag, -1, what, gamefileFlagName(flag));
			continue;
		}

		for (s32 i = 0; i < MAX_PLAYERS; i++) {
			struct player *player = g_Vars.players[i];

			if (!player || g_Vars.antiplayers[i]) {
				continue;
			}

			if (gamefilePlayerCarries(player, weaponnum)) {
				gamefileSetMissionFlag(flag, i, what, gamefileFlagName(flag));
				break;
			}
		}
	}
}

/**
 * The names a modconfig uses for save flags. Only the flags a mod has a use
 * for are named here.
 */
static const struct {
	const char *name;
	s32 flag;
} g_GamefileFlagNames[] = {
	{ "crashsite_lx",    GAMEFILEFLAG_CRASHSITE_LX },
	{ "attackship_done", GAMEFILEFLAG_ATTACKSHIP_DONE },
};

/**
 * A save flag by the name a modconfig uses for it, or -1.
 */
s32 gamefileFlagByName(const char *name)
{
	if (!name || !name[0]) {
		return -1;
	}

	for (s32 i = 0; i < ARRAYCOUNT(g_GamefileFlagNames); i++) {
		if (!strcmp(g_GamefileFlagNames[i].name, name)) {
			return g_GamefileFlagNames[i].flag;
		}
	}

	return -1;
}

/**
 * The modconfig name of a save flag, or "?" for one with none.
 */
const char *gamefileFlagName(s32 flag)
{
	for (s32 i = 0; i < ARRAYCOUNT(g_GamefileFlagNames); i++) {
		if (g_GamefileFlagNames[i].flag == flag) {
			return g_GamefileFlagNames[i].name;
		}
	}

	return "?";
}
#endif

void gamefilePrintFlags(void)
{
	s32 i;

	for (i = 0x23; i != 0x4f; i++) {
		osSyncPrintf("Flag %d = %s", i,
				pakHasBitflag(i, g_GameFile.flags) ? "TRUE" : "FALSE");
	}
}

void gamefileApplyOptions(struct gamefile *file)
{
	s32 player1 = (g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0) ? 0 : 4;
	s32 player2 = (g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0) ? 1 : 5;

	optionsSetForwardPitch(player1, pakHasBitflag(GAMEFILEFLAG_P1_FORWARDPITCH, file->flags));
	optionsSetAutoAim(player1, pakHasBitflag(GAMEFILEFLAG_P1_AUTOAIM, file->flags));
	optionsSetAimControl(player1, pakHasBitflag(GAMEFILEFLAG_P1_AIMCONTROL, file->flags));
	optionsSetSightOnScreen(player1, pakHasBitflag(GAMEFILEFLAG_P1_SIGHTONSCREEN, file->flags));
	optionsSetLookAhead(player1, pakHasBitflag(GAMEFILEFLAG_P1_LOOKAHEAD, file->flags));
	optionsSetAmmoOnScreen(player1, pakHasBitflag(GAMEFILEFLAG_P1_AMMOONSCREEN, file->flags));
	optionsSetHeadRoll(player1, pakHasBitflag(GAMEFILEFLAG_P1_HEADROLL, file->flags));
	optionsSetShowGunFunction(player1, pakHasBitflag(GAMEFILEFLAG_P1_SHOWGUNFUNCTION, file->flags));
	optionsSetAlwaysShowTarget(player1, pakHasBitflag(GAMEFILEFLAG_P1_ALWAYSSHOWTARGET, file->flags));
	optionsSetShowZoomRange(player1, pakHasBitflag(GAMEFILEFLAG_P1_SHOWZOOMRANGE, file->flags));
	optionsSetPaintball(player1, pakHasBitflag(GAMEFILEFLAG_P1_PAINTBALL, file->flags));

	optionsSetForwardPitch(player2, pakHasBitflag(GAMEFILEFLAG_P2_FORWARDPITCH, file->flags));
	optionsSetAutoAim(player2, pakHasBitflag(GAMEFILEFLAG_P2_AUTOAIM, file->flags));
	optionsSetAimControl(player2, pakHasBitflag(GAMEFILEFLAG_P2_AIMCONTROL, file->flags));
	optionsSetSightOnScreen(player2, pakHasBitflag(GAMEFILEFLAG_P2_SIGHTONSCREEN, file->flags));
	optionsSetLookAhead(player2, pakHasBitflag(GAMEFILEFLAG_P2_LOOKAHEAD, file->flags));
	optionsSetAmmoOnScreen(player2, pakHasBitflag(GAMEFILEFLAG_P2_AMMOONSCREEN, file->flags));
	optionsSetHeadRoll(player2, pakHasBitflag(GAMEFILEFLAG_P2_HEADROLL, file->flags));
	optionsSetShowGunFunction(player2, pakHasBitflag(GAMEFILEFLAG_P2_SHOWGUNFUNCTION, file->flags));
	optionsSetAlwaysShowTarget(player2, pakHasBitflag(GAMEFILEFLAG_P2_ALWAYSSHOWTARGET, file->flags));
	optionsSetShowZoomRange(player2, pakHasBitflag(GAMEFILEFLAG_P2_SHOWZOOMRANGE, file->flags));
	optionsSetPaintball(player2, pakHasBitflag(GAMEFILEFLAG_P2_PAINTBALL, file->flags));

	optionsSetInGameSubtitles(pakHasBitflag(GAMEFILEFLAG_INGAMESUBTITLES, file->flags));
	optionsSetCutsceneSubtitles(pakHasBitflag(GAMEFILEFLAG_CUTSCENESUBTITLES, file->flags));

	// Duplicate
	optionsSetPaintball(player2, pakHasBitflag(GAMEFILEFLAG_P2_PAINTBALL, file->flags));

	g_Vars.langfilteron = pakHasBitflag(GAMEFILEFLAG_LANGFILTERON, file->flags);

	if (pakHasBitflag(GAMEFILEFLAG_HIRES, file->flags)) {
		if (IS4MB()) {
			playerSetHiResEnabled(false);
		} else {
			playerSetHiResEnabled(true);
		}
	} else {
		playerSetHiResEnabled(false);
	}

	if (IS4MB()) {
		optionsSetScreenSplit(SCREENSPLIT_HORIZONTAL);
		optionsSetScreenRatio(SCREENRATIO_NORMAL);
	} else {
		optionsSetScreenSplit(pakHasBitflag(GAMEFILEFLAG_SCREENSPLIT, file->flags));
		optionsSetScreenRatio(pakHasBitflag(GAMEFILEFLAG_SCREENRATIO, file->flags));
	}

	if (pakHasBitflag(GAMEFILEFLAG_SCREENSIZE_CINEMA, file->flags)) {
		optionsSetScreenSize(SCREENSIZE_CINEMA);
	} else if (pakHasBitflag(GAMEFILEFLAG_SCREENSIZE_WIDE, file->flags)) {
		optionsSetScreenSize(SCREENSIZE_WIDE);
	} else {
		optionsSetScreenSize(SCREENSIZE_FULL);
	}

	g_Vars.pendingantiplayernum = pakHasBitflag(GAMEFILEFLAG_ANTIPLAYERNUM, file->flags) ? 1 : 0;
	g_Vars.coopradaron = pakHasBitflag(GAMEFILEFLAG_COOPRADARON, file->flags) ? true : false;
	g_Vars.coopfriendlyfire = pakHasBitflag(GAMEFILEFLAG_COOPFRIENDLYFIRE, file->flags) ? true : false;
	g_Vars.antiradaron = pakHasBitflag(GAMEFILEFLAG_ANTIRADARON, file->flags) ? true : false;

#if VERSION >= VERSION_PAL_BETA
	g_Vars.language = 0;

	if (pakHasBitflag(GAMEFILEFLAG_LANGBIT1, file->flags)) {
		g_Vars.language |= 0x01;
	}

	if (pakHasBitflag(GAMEFILEFLAG_LANGBIT2, file->flags)) {
		g_Vars.language |= 0x02;
	}

	if (pakHasBitflag(GAMEFILEFLAG_LANGBIT3, file->flags)) {
		g_Vars.language |= 0x04;
	}

	langSetEuropean(g_Vars.language);
#endif
}

void gamefileLoadDefaults(struct gamefile *file)
{
	s32 player1 = (g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0) ? 0 : 4;
	s32 player2 = (g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0) ? 1 : 5;
	s32 i;
	s32 j;

	strcpy(file->name, "Dark");
	file->thumbnail = 0;
	file->autodifficulty = 0;
	file->autostageindex = 0;
	file->totaltime = 0;
#if VERSION >= VERSION_NTSC_1_0
	sndSetSfxVolume(0x5000);
	optionsSetMusicVolume(0x5000);
#else
	sndSetSfxVolume(0x7f80);
	optionsSetMusicVolume(0x7f80);
#endif
	sndSetSoundMode(SOUNDMODE_STEREO);
	optionsSetControlMode(player1, CONTROLMODE_11);
	optionsSetControlMode(player2, CONTROLMODE_11);
	pakClearAllBitflags(file->flags);

#ifndef PLATFORM_N64
	// override with PC controls if enabled in the config
	if (g_PlayerExtCfg[0].extcontrols) {
		optionsSetControlMode(player1, CONTROLMODE_PC);
	}
	if (g_PlayerExtCfg[1].extcontrols) {
		optionsSetControlMode(player2, CONTROLMODE_PC);
	}
#endif

#ifdef PLATFORM_N64
	pakSetBitflag(GAMEFILEFLAG_P1_FORWARDPITCH, file->flags, false);
#else
	pakSetBitflag(GAMEFILEFLAG_P1_FORWARDPITCH, file->flags, true);
#endif
	pakSetBitflag(GAMEFILEFLAG_P1_AUTOAIM, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P1_AIMCONTROL, file->flags, false);
	pakSetBitflag(GAMEFILEFLAG_P1_SIGHTONSCREEN, file->flags, true);
#ifdef PLATFORM_N64
	pakSetBitflag(GAMEFILEFLAG_P1_LOOKAHEAD, file->flags, true);
#else
	pakSetBitflag(GAMEFILEFLAG_P1_LOOKAHEAD, file->flags, false);
#endif
	pakSetBitflag(GAMEFILEFLAG_P1_AMMOONSCREEN, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P1_HEADROLL, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P1_SHOWGUNFUNCTION, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_INGAMESUBTITLES, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P1_ALWAYSSHOWTARGET, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P1_SHOWZOOMRANGE, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P1_PAINTBALL, file->flags, false);

#ifdef PLATFORM_N64
	pakSetBitflag(GAMEFILEFLAG_P2_FORWARDPITCH, file->flags, false);
#else
	pakSetBitflag(GAMEFILEFLAG_P2_FORWARDPITCH, file->flags, true);
#endif
	pakSetBitflag(GAMEFILEFLAG_P2_AUTOAIM, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P2_AIMCONTROL, file->flags, false);
	pakSetBitflag(GAMEFILEFLAG_P2_SIGHTONSCREEN, file->flags, true);
#ifdef PLATFORM_N64
	pakSetBitflag(GAMEFILEFLAG_P2_LOOKAHEAD, file->flags, true);
#else
	pakSetBitflag(GAMEFILEFLAG_P2_LOOKAHEAD, file->flags, false);
#endif
	pakSetBitflag(GAMEFILEFLAG_P2_AMMOONSCREEN, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P2_HEADROLL, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P2_SHOWGUNFUNCTION, file->flags, true);

#if VERSION >= VERSION_JPN_FINAL
	pakSetBitflag(GAMEFILEFLAG_CUTSCENESUBTITLES, file->flags, true);
#else
	pakSetBitflag(GAMEFILEFLAG_CUTSCENESUBTITLES, file->flags, false);
#endif

	pakSetBitflag(GAMEFILEFLAG_P2_ALWAYSSHOWTARGET, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P2_SHOWZOOMRANGE, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_P2_PAINTBALL, file->flags, false);

	pakSetBitflag(GAMEFILEFLAG_SCREENSPLIT, file->flags, false);
	pakSetBitflag(GAMEFILEFLAG_SCREENRATIO, file->flags, false);
	pakSetBitflag(GAMEFILEFLAG_SCREENSIZE_CINEMA, file->flags, false);
	pakSetBitflag(GAMEFILEFLAG_SCREENSIZE_WIDE, file->flags, false);

	pakSetBitflag(GAMEFILEFLAG_HIRES, file->flags, false);
	pakSetBitflag(GAMEFILEFLAG_LANGFILTERON, file->flags, false);

#if VERSION >= VERSION_NTSC_1_0
	pakSetBitflag(GAMEFILEFLAG_FOUNDTIMEDMINE, file->flags, false);
	pakSetBitflag(GAMEFILEFLAG_FOUNDPROXYMINE, file->flags, false);
	pakSetBitflag(GAMEFILEFLAG_FOUNDREMOTEMINE, file->flags, false);
#endif

	pakSetBitflag(GAMEFILEFLAG_COOPRADARON, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_COOPFRIENDLYFIRE, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_ANTIRADARON, file->flags, true);
	pakSetBitflag(GAMEFILEFLAG_ANTIPLAYERNUM, file->flags, true);

#if VERSION >= VERSION_PAL_BETA
	pakSetBitflag(GAMEFILEFLAG_LANGBIT1, g_GameFile.flags, ((g_Vars.language & 0x01) == 0x01));
	pakSetBitflag(GAMEFILEFLAG_LANGBIT2, g_GameFile.flags, ((g_Vars.language & 0x02) == 0x02));
	pakSetBitflag(GAMEFILEFLAG_LANGBIT3, g_GameFile.flags, ((g_Vars.language & 0x04) == 0x04));
#endif

	file->unk1e = 0;

	for (i = 0; i < ARRAYCOUNT(file->besttimes); i++) {
		for (j = 0; j < ARRAYCOUNT(file->besttimes[0]); j++) {
			file->besttimes[i][j] = 0;
		}
	}

	for (i = 0; i < ARRAYCOUNT(g_MpChallenges); i++) {
		for (j = 1; j < MAX_PLAYERS + 1; j++) {
			challengeSetCompletedByAnyPlayerWithNumPlayers(i, j, false);
		}
	}

	challengeDetermineUnlockedFeatures();

	for (i = 0; i < ARRAYCOUNT(g_GameFile.coopcompletions); i++) {
		g_GameFile.coopcompletions[i] = 0;
	}

	for (i = 0; i < ARRAYCOUNT(g_GameFile.firingrangescores); i++) {
		g_GameFile.firingrangescores[i] = 0;
	}

#if VERSION >= VERSION_NTSC_1_0
	for (i = 0; i < ARRAYCOUNT(g_GameFile.weaponsfound); i++)
#else
	for (i = 0; i < ARRAYCOUNT(g_GameFile.weaponsfound) - 2; i++)
#endif
	{
		g_GameFile.weaponsfound[i] = 0;
	}

	gamefileApplyOptions(file);
}

const char var7f1b38e8[] = "MAX_FUDGE_DATA_SIZE>=sizeof(PakFileTypeGameSetup_s)";
const char var7f1b391c[] = "pdoptions.c";
const char var7f1b3928[] = "MAX_FUDGE_DATA_SIZE>=sizeof(PakFileTypeGameSetup_s)";
const char var7f1b395c[] = "pdoptions.c";
const char var7f1b3968[] = "MAX_FUDGE_DATA_SIZE>=sizeof(PakFileTypeGameSetup_s)";
const char var7f1b399c[] = "pdoptions.c";

s32 gamefileLoad(s32 device)
{
	// s32 p1index;
	// s32 p2index;
	u32 volume;
	s32 i;
	s32 j;
	struct savebuffer buffer;
	s32 ret;
	u32 stack;

	// p1index = g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0 ? 0 : 4;
	// p2index = g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0 ? 1 : 5;

	if (device >= 0) {
		savebufferClear(&buffer);
		ret = pakReadBodyAtGuid(device, g_GameFileGuid.fileid, buffer.bytes, 0);
		g_FilemgrLastPakError = ret;

		if (ret == 0) {
			cheatsInit();
			savebufferReadString(&buffer, g_GameFile.name, 0);
			g_GameFile.thumbnail = savebufferReadBits(&buffer, 5);
			g_GameFile.totaltime = savebufferReadBits(&buffer, 32);
			g_GameFile.autodifficulty = savebufferReadBits(&buffer, 2);
			g_GameFile.autostageindex = savebufferReadBits(&buffer, 5);

			volume = savebufferReadBits(&buffer, 6) * 4;

			if (volume >= 252) {
				volume = 255;
			}

			sndSetSfxVolume((volume & 0x1ff) * 128);

			volume = savebufferReadBits(&buffer, 6) * 4;

			if (volume >= 252) {
				volume = 255;
			}

			optionsSetMusicVolume((volume & 0x1ff) * 128);

			sndSetSoundMode(savebufferReadBits(&buffer, 2));
			// preserve alignment of save file
			// previously used for p1 and p2 data
			savebufferReadBits(&buffer, 3);
			savebufferReadBits(&buffer, 3);

#ifndef PLATFORM_N64
			// override with PC controls if enabled in the config
			// for (int i = 0; i < MAX_PLAYERS; i++) {
			// 	if (g_PlayerExtCfg[i].extcontrols) {
			// 		optionsSetControlMode(g_Vars.playerstats[i].mpindex, CONTROLMODE_PC);
			// 	}
			// }
#endif

			for (i = 0; i < ARRAYCOUNT(g_GameFile.flags); i++) {
				g_GameFile.flags[i] = savebufferReadBits(&buffer, 8);
			}

			g_GameFile.unk1e = savebufferReadBits(&buffer, 16);

			for (i = 0; i < ARRAYCOUNT(g_GameFile.besttimes); i++) {
				for (j = 0; j < ARRAYCOUNT(g_GameFile.besttimes[i]); j++) {
					g_GameFile.besttimes[i][j] = savebufferReadBits(&buffer, 12);
				}
			}

			for (i = 0; i < ARRAYCOUNT(g_MpChallenges); i++) {
				for (j = 1; j < MAX_PLAYERS + 1; j++) {
					challengeSetCompletedByAnyPlayerWithNumPlayers(i, j, savebufferReadBits(&buffer, 1));
				}
			}

			challengeDetermineUnlockedFeatures();

			for (i = 0; i < ARRAYCOUNT(g_GameFile.coopcompletions); i++) {
				g_GameFile.coopcompletions[i] = savebufferReadBits(&buffer, NUM_SOLOSTAGES);
			}

			for (i = 0; i < ARRAYCOUNT(g_GameFile.firingrangescores); i++) {
				s32 numbits = i == ARRAYCOUNT(g_GameFile.firingrangescores) - 1 ? 2 : 8;
				g_GameFile.firingrangescores[i] = savebufferReadBits(&buffer, numbits);
			}

			for (i = 0; i < 4; i++) {
				g_GameFile.weaponsfound[i] = savebufferReadBits(&buffer, 8);
			}

#if VERSION >= VERSION_NTSC_1_0
			if (pakHasBitflag(GAMEFILEFLAG_FOUNDTIMEDMINE, g_GameFile.flags)) {
				frSetWeaponFound(WEAPON_TIMEDMINE);
			}

			if (pakHasBitflag(GAMEFILEFLAG_FOUNDPROXYMINE, g_GameFile.flags)) {
				frSetWeaponFound(WEAPON_PROXIMITYMINE);
			}

			if (pakHasBitflag(GAMEFILEFLAG_FOUNDREMOTEMINE, g_GameFile.flags)) {
				frSetWeaponFound(WEAPON_REMOTEMINE);
			}
#endif
			gamefileApplyOptions(&g_GameFile);

			return 0;
		}

		return -1;
	}

	return -1;
}

s32 gamefileSave(s32 device, s32 fileid, u16 deviceserial)
{
	u32 value;
	s32 newfileid;
	s32 ret;
	s32 i;
	s32 j;
	s32 p1index;
	s32 p2index;
	struct savebuffer buffer;

	p1index = g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0 ? 0 : 4;
	p2index = g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0 ? 1 : 5;

	var80075bd0[0] = 1;

	pakSetBitflag(GAMEFILEFLAG_P1_FORWARDPITCH, g_GameFile.flags, optionsGetForwardPitch(p1index));
	pakSetBitflag(GAMEFILEFLAG_P1_AUTOAIM, g_GameFile.flags, optionsGetAutoAim(p1index));
	pakSetBitflag(GAMEFILEFLAG_P1_AIMCONTROL, g_GameFile.flags, optionsGetAimControl(p1index));
	pakSetBitflag(GAMEFILEFLAG_P1_SIGHTONSCREEN, g_GameFile.flags, optionsGetSightOnScreen(p1index));
	pakSetBitflag(GAMEFILEFLAG_P1_LOOKAHEAD, g_GameFile.flags, optionsGetLookAhead(p1index));
	pakSetBitflag(GAMEFILEFLAG_P1_AMMOONSCREEN, g_GameFile.flags, optionsGetAmmoOnScreen(p1index));
	pakSetBitflag(GAMEFILEFLAG_P1_HEADROLL, g_GameFile.flags, optionsGetHeadRoll(p1index));
	pakSetBitflag(GAMEFILEFLAG_P1_SHOWGUNFUNCTION, g_GameFile.flags, optionsGetShowGunFunction(p1index));
	pakSetBitflag(GAMEFILEFLAG_P1_ALWAYSSHOWTARGET, g_GameFile.flags, optionsGetAlwaysShowTarget(p1index));
	pakSetBitflag(GAMEFILEFLAG_P1_SHOWZOOMRANGE, g_GameFile.flags, optionsGetShowZoomRange(p1index));
	pakSetBitflag(GAMEFILEFLAG_P1_PAINTBALL, g_GameFile.flags, optionsGetPaintball(p1index));

	pakSetBitflag(GAMEFILEFLAG_P2_FORWARDPITCH, g_GameFile.flags, optionsGetForwardPitch(p2index));
	pakSetBitflag(GAMEFILEFLAG_P2_AUTOAIM, g_GameFile.flags, optionsGetAutoAim(p2index));
	pakSetBitflag(GAMEFILEFLAG_P2_AIMCONTROL, g_GameFile.flags, optionsGetAimControl(p2index));
	pakSetBitflag(GAMEFILEFLAG_P2_SIGHTONSCREEN, g_GameFile.flags, optionsGetSightOnScreen(p2index));
	pakSetBitflag(GAMEFILEFLAG_P2_LOOKAHEAD, g_GameFile.flags, optionsGetLookAhead(p2index));
	pakSetBitflag(GAMEFILEFLAG_P2_AMMOONSCREEN, g_GameFile.flags, optionsGetAmmoOnScreen(p2index));
	pakSetBitflag(GAMEFILEFLAG_P2_HEADROLL, g_GameFile.flags, optionsGetHeadRoll(p2index));
	pakSetBitflag(GAMEFILEFLAG_P2_SHOWGUNFUNCTION, g_GameFile.flags, optionsGetShowGunFunction(p2index));
	pakSetBitflag(GAMEFILEFLAG_P2_ALWAYSSHOWTARGET, g_GameFile.flags, optionsGetAlwaysShowTarget(p2index));
	pakSetBitflag(GAMEFILEFLAG_P2_SHOWZOOMRANGE, g_GameFile.flags, optionsGetShowZoomRange(p2index));
	pakSetBitflag(GAMEFILEFLAG_P2_PAINTBALL, g_GameFile.flags, optionsGetPaintball(p2index));

	pakSetBitflag(GAMEFILEFLAG_SCREENSPLIT, g_GameFile.flags, optionsGetScreenSplit());
	pakSetBitflag(GAMEFILEFLAG_SCREENRATIO, g_GameFile.flags, optionsGetScreenRatio());

#if VERSION >= VERSION_NTSC_1_0
	pakSetBitflag(GAMEFILEFLAG_SCREENSIZE_WIDE, g_GameFile.flags, optionsGetScreenSize() == SCREENSIZE_WIDE);
	pakSetBitflag(GAMEFILEFLAG_SCREENSIZE_CINEMA, g_GameFile.flags, optionsGetScreenSize() == SCREENSIZE_CINEMA);
#else
	pakSetBitflag(GAMEFILEFLAG_SCREENSIZE_WIDE, g_GameFile.flags, optionsGetEffectiveScreenSize() == SCREENSIZE_WIDE);
	pakSetBitflag(GAMEFILEFLAG_SCREENSIZE_CINEMA, g_GameFile.flags, optionsGetEffectiveScreenSize() == SCREENSIZE_CINEMA);
#endif

	pakSetBitflag(GAMEFILEFLAG_HIRES, g_GameFile.flags, g_ViRes == VIRES_HI);
	pakSetBitflag(GAMEFILEFLAG_INGAMESUBTITLES, g_GameFile.flags, optionsGetInGameSubtitles());
	pakSetBitflag(GAMEFILEFLAG_CUTSCENESUBTITLES, g_GameFile.flags, optionsGetCutsceneSubtitles());
	pakSetBitflag(GAMEFILEFLAG_LANGFILTERON, g_GameFile.flags, g_Vars.langfilteron);

#if VERSION >= VERSION_NTSC_1_0
	pakSetBitflag(GAMEFILEFLAG_FOUNDTIMEDMINE, g_GameFile.flags, frIsWeaponFound(WEAPON_TIMEDMINE));
	pakSetBitflag(GAMEFILEFLAG_FOUNDPROXYMINE, g_GameFile.flags, frIsWeaponFound(WEAPON_PROXIMITYMINE));
	pakSetBitflag(GAMEFILEFLAG_FOUNDREMOTEMINE, g_GameFile.flags, frIsWeaponFound(WEAPON_REMOTEMINE));
#endif

#if VERSION >= VERSION_NTSC_1_0
	switch (optionsGetScreenSize())
#else
	switch (optionsGetEffectiveScreenSize())
#endif
	{
	case SCREENSIZE_FULL:
		break;
	case SCREENSIZE_WIDE:
		break;
	case SCREENSIZE_CINEMA:
		break;
	}

	pakSetBitflag(GAMEFILEFLAG_ANTIPLAYERNUM, g_GameFile.flags, g_Vars.pendingantiplayernum == 1);
	pakSetBitflag(GAMEFILEFLAG_COOPRADARON, g_GameFile.flags, g_Vars.coopradaron == true);
	pakSetBitflag(GAMEFILEFLAG_COOPFRIENDLYFIRE, g_GameFile.flags, g_Vars.coopfriendlyfire == true);
	pakSetBitflag(GAMEFILEFLAG_ANTIRADARON, g_GameFile.flags, g_Vars.antiradaron == true);

#if VERSION >= VERSION_PAL_BETA
	pakSetBitflag(GAMEFILEFLAG_LANGBIT1, g_GameFile.flags, (g_Vars.language & 0x01) == 0x01);
	pakSetBitflag(GAMEFILEFLAG_LANGBIT2, g_GameFile.flags, (g_Vars.language & 0x02) == 0x02);
	pakSetBitflag(GAMEFILEFLAG_LANGBIT3, g_GameFile.flags, (g_Vars.language & 0x04) == 0x04);
#endif

	if (device >= 0) {
		savebufferClear(&buffer);
		savebufferWriteString(&buffer, g_GameFile.name);

		savebufferOr(&buffer, g_GameFile.thumbnail, 5);
		savebufferOr(&buffer, g_GameFile.totaltime, 32);
		savebufferOr(&buffer, g_GameFile.autodifficulty, 2);
		savebufferOr(&buffer, g_GameFile.autostageindex, 5);

		value = VOLUME(g_SfxVolume) >> 7;
		savebufferOr(&buffer, value >> 2, 6);

		value = optionsGetMusicVolume() >> 7;
		savebufferOr(&buffer, value >> 2, 6);

		value = g_SoundMode;
		savebufferOr(&buffer, value, 2);

		// PC control mode is enabled in the .ini to avoid changing the save structure
		// s32 controlmode = optionsGetControlMode(p1index);
		// savebufferOr(&buffer, ((controlmode == CONTROLMODE_PC) ? CONTROLMODE_11 : controlmode), 3);
		// controlmode = optionsGetControlMode(p2index);
		// savebufferOr(&buffer, ((controlmode == CONTROLMODE_PC) ? CONTROLMODE_11 : controlmode), 3);
		s32 controlmode = optionsGetControlMode(g_Vars.playerstats[0].mpindex);
		savebufferOr(&buffer, ((controlmode == CONTROLMODE_PC) ? CONTROLMODE_11 : controlmode), 3);
		controlmode = optionsGetControlMode(g_Vars.playerstats[1].mpindex);
		savebufferOr(&buffer, ((controlmode == CONTROLMODE_PC) ? CONTROLMODE_11 : controlmode), 3);


		for (i = 0; i < ARRAYCOUNT(g_GameFile.flags); i++) {
			savebufferOr(&buffer, g_GameFile.flags[i], 8);
		}

		savebufferOr(&buffer, g_GameFile.unk1e, 16);

		for (i = 0; i < ARRAYCOUNT(g_GameFile.besttimes); i++) {
			for (j = 0; j < ARRAYCOUNT(g_GameFile.besttimes[i]); j++) {
				savebufferOr(&buffer, g_GameFile.besttimes[i][j], 12);
			}
		}

		for (i = 0; i < ARRAYCOUNT(g_MpChallenges); i++) {
			for (j = 1; j < MAX_PLAYERS + 1; j++) {
				savebufferOr(&buffer, challengeIsCompletedByAnyPlayerWithNumPlayers(i, j), 1);
			}
		}

		for (i = 0; i < ARRAYCOUNT(g_GameFile.coopcompletions); i++) {
			savebufferOr(&buffer, g_GameFile.coopcompletions[i], NUM_SOLOSTAGES);
		}

		for (i = 0; i < ARRAYCOUNT(g_GameFile.firingrangescores); i++) {
			savebufferOr(&buffer, g_GameFile.firingrangescores[i], i == 8 ? 2 : 8);
		}

		for (i = 0; i < 4; i++) {
			savebufferOr(&buffer, g_GameFile.weaponsfound[i], 8);
		}

		ret = pakSaveAtGuid(device, fileid, PAKFILETYPE_GAME, buffer.bytes, &newfileid, 0);
		g_FilemgrLastPakError = ret;

		if (ret == 0) {
			g_GameFileGuid.fileid = newfileid;
			g_GameFileGuid.deviceserial = deviceserial;

			return 0;
		}

		return -1;
	}

	return -1;
}

void gamefileGetOverview(char *arg0, char *name, u8 *stage, u8 *difficulty, u32 *time)
{
	struct savebuffer buffer;

	savebufferWriteData(&buffer, arg0, 15);
	savebufferReadString(&buffer, name, false);

	*stage = savebufferReadBits(&buffer, 5);

#if VERSION >= VERSION_NTSC_1_0
	*time = savebufferReadBits(&buffer, 32);
#else
	*time = (u16) savebufferReadBits(&buffer, 32);
#endif

	*difficulty = savebufferReadBits(&buffer, 2);
}

#ifndef PLATFORM_N64

// Unlock all of the unlockables.
// These hacks are taken from the original debug mode.
void gamefileUnlockEverything(void)
{
	s32 i, j;

	// unlock all challenges
	for (i = 0; i < ARRAYCOUNT(g_MpChallenges); ++i) {
		for (j = 0; j < MAX_PLAYERS; ++j) {
			g_MpChallenges[i].completions[j] = 0xff;
		}
	}
	challengeDetermineUnlockedFeatures();

	// complete all missions in coop
	for (i = 0; i < ARRAYCOUNT(g_GameFile.coopcompletions); ++i) {
		g_GameFile.coopcompletions[i] = 0x1fffff;
	}

	// unlock all guns
	for (i = 0; i < ARRAYCOUNT(g_GameFile.weaponsfound); ++i) {
		g_GameFile.weaponsfound[i] = 0xff;
	}

	// unlock all campaign levels
	for (i = 0; i < NUM_SOLOSTAGES; i++) {
		for (j = 0; j < 3; j++) {
			g_GameFile.besttimes[i][j] = 7;
		}
	}

	// unlock alternate intro sequence
	g_AltTitleUnlocked = true;

	// unlock all firing range challenges
	for (i = 0; i < ARRAYCOUNT(g_GameFile.firingrangescores); ++i) {
		g_GameFile.firingrangescores[i] = 0xff;
	}

	// unlock all device training
	gamefileSetFlag(GAMEFILEFLAG_CI_CLOAK_DONE);
	gamefileSetFlag(GAMEFILEFLAG_CI_DISGUISE_DONE);
	gamefileSetFlag(GAMEFILEFLAG_CI_XRAY_DONE);
	gamefileSetFlag(GAMEFILEFLAG_CI_IR_DONE);
	gamefileSetFlag(GAMEFILEFLAG_CI_RTRACKER_DONE);
	gamefileSetFlag(GAMEFILEFLAG_CI_DOORDECODER_DONE);
	gamefileSetFlag(GAMEFILEFLAG_CI_NIGHTVISION_DONE);
	gamefileSetFlag(GAMEFILEFLAG_CI_CAMSPY_DONE);
	gamefileSetFlag(GAMEFILEFLAG_CI_ECMMINE_DONE);
	gamefileSetFlag(GAMEFILEFLAG_CI_UPLINK_DONE);

	// mark the profile as changed so it is actually saved
	// when leaving the options menu (otherwise the unlocks are lost on quit)
	g_Vars.modifiedfiles |= MODFILE_GAME;
}

#endif
