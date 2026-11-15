#include <ultra64.h>
#include "constants.h"
#include "game/chaosstate.h"
#include "game/cheats.h"
#include "game/bondgun.h"
#include "game/player.h"
#include "game/title.h"
#include "game/playermgr.h"
#include "game/modspectate.h"
#include "game/propobj.h"
#include "bss.h"
#include "lib/memp.h"
#include "lib/rng.h"
#include "data.h"
#include "types.h"
#include "game/playerreset.h"
#include "game/chr.h"
#include "game/prop.h"
#include "game/menu.h"
#include "game/activemenu.h"
#ifndef PLATFORM_N64
#include "net/net.h"
#endif
#include "game/chraction.h"
#include "game/inv.h"
#include "game/bondhead.h"
#include "game/mplayer/mplayer.h"
#include "system.h"

/**
 * fojo hot join: player structs for the slots a team mission is NOT using at
 * load. Allocated from MEMPOOL_STAGE beside the live ones so a mid-stage join
 * never allocates a player, and re-parked on drop so a re-join reuses the
 * struct (and its gunmem - see bgunReset).
 */
static struct player *g_ParkedPlayers[MAX_PLAYERS];

/**
 * How many players the stage budgets for: chr slots, display list memory and
 * the like. A team mission budgets for MAX_PLAYERS so a friend can join a
 * running one; everything else budgets for the players it has.
 */
s32 playermgrBudgetCount(void)
{
	if (g_MissionConfig.isteam) {
		return MAX_PLAYERS;
	}

	return PLAYERCOUNT();
}

void playermgrInit(void)
{
	s32 i;

	for (i = 0; i < MAX_PLAYERS; i++) {
		g_Vars.playerstats[i].damagescale = 1;
	}

	g_Vars.bondplayernum = 0;
	g_Vars.coopplayernum = -1;
	g_Vars.currentcoopplayernum = -1;
	g_Vars.antiplayernum = -1;
}

/**
 *  Resets bond player number to 0
 *  Turns off player numbers
 *
 *  Sets bond player in playerroles array to PLAYERROLE_BOND, and every other
 *  seat to a Perfect Buddy: a team fills up the rest of the squad by default
 */
void playermgrDisableTeamPlayers(bool clearroles)
{
	g_Vars.bondplayernum = 0;
	g_Vars.coopplayernum = -1;
	g_Vars.currentcoopplayernum = -1;
	g_Vars.antiplayernum = -1;
	if (clearroles) {
		g_Vars.playerroles[g_Vars.bondplayernum] = PLAYERROLE_BOND;
		for (s32 i = 0; i < MAX_SEATS; i++) {
			if (i == g_Vars.bondplayernum) continue;
			g_Vars.playerroles[i] = PLAYERROLE_BUDDY;
			g_Vars.buddyoperative[i] = -1;
		}
	}
}
/**
 *  Points the bond player number at the seat holding PLAYERROLE_BOND
 *  Sets up coop / anti player numbers
 *
 *  fojo: the operative is wherever the BOND role sits - a netplay host can
 *  give it to any seat. bondplayernum is an index into g_Vars.players[],
 *  which playermgrAllocatePlayers packs from the seats that have a role, so
 *  it counts the filled seats before the operative's. No BOND role at all
 *  keeps the old rule: seat 0 is the operative.
 *  Assumes that the playerroles array has been set up correctly for coop / anti players
 */
void playermgrResetTeamPlayers(void)
{
	s32 bondseat = -1;
	// a seat past the last player's can only be a buddy's or nobody's.
	// everything below that looks for people stops at MAX_PLAYERS on that
	// promise.
	for (s32 i = MAX_PLAYERS; i < MAX_SEATS; i++) {
		if (g_Vars.playerroles[i] != PLAYERROLE_BUDDY) {
			g_Vars.playerroles[i] = PLAYERROLE_NONE;
		}
	}
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (g_Vars.playerroles[i] == PLAYERROLE_BOND) {
			bondseat = i;
			break;
		}
	}
	if (bondseat < 0) {
		bondseat = 0;
		g_Vars.playerroles[0] = PLAYERROLE_BOND;
	}
	g_Vars.bondplayernum = 0;
	for (s32 i = 0; i < bondseat; i++) {
		if (playerroleIsHuman(g_Vars.playerroles[i])) {
			g_Vars.bondplayernum++;
		}
	}
	// set the coop / anti player numbers
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (g_Vars.coopplayernum < 0 && g_Vars.playerroles[i] == PLAYERROLE_COOP) {
			g_Vars.coopplayernum = i;
			g_Vars.currentcoopplayernum = i;
		}
		if (g_Vars.antiplayernum < 0 && g_Vars.playerroles[i] == PLAYERROLE_ANTI) {
			g_Vars.antiplayernum = i;
			g_Vars.currentantiplayernum = i;
		}
	}
}

/**
 * fojo: true when the Team Missions roles name a coop or anti player in some
 * slot other than the operative's. The roles outlive the mission (Disable
 * keeps them for the menu), so callers pair this with a check that a team
 * start is what is pending.
 */
bool playermgrHasTeamRoles(void)
{
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (i == g_Vars.bondplayernum) continue;
		if (g_Vars.playerroles[i] == PLAYERROLE_COOP || g_Vars.playerroles[i] == PLAYERROLE_ANTI) {
			return true;
		}
	}

	return false;
}

void playermgrReset(void)
{
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		g_ParkedPlayers[i] = NULL;
	}

	g_Vars.players[0] = NULL;
	g_Vars.players[1] = NULL;
	g_Vars.players[2] = NULL;
	g_Vars.players[3] = NULL;

	g_Vars.currentplayer = NULL;
	g_Vars.currentplayerindex = 0;
	g_Vars.currentplayerstats = NULL;
	g_Vars.currentplayernum = 0;

	g_Vars.playerorder[0] = 0;
	g_Vars.playerorder[1] = 1;
	g_Vars.playerorder[2] = 2;
	g_Vars.playerorder[3] = 3;

	g_Vars.bond = NULL;

	clearCoopPlayers();
	clearAntiPlayers();
}
/**
 * Allocates player structures based on the provided player count and roles.
 *
 * If playercount is negative, players are allocated according to the roles
 * defined in g_Vars.playerroles[]. Coop and anti players are assigned to their
 * respective arrays and variables. If playercount is zero, a single player is
 * allocated for game start. Otherwise, the specified number of players are
 * allocated in order.
 *
 * Resets all player references, clears coop/anti players, and sets the current
 * player number and bond player pointer as appropriate.
 *
 * @param playercount The number of players to allocate, or negative to use roles.
 * @return The number of players allocated.
 */
s32 playermgrAllocatePlayers(s32 playercount)
{
	sysLogPrintf(LOG_NOTE, "playermgrAllocatePlayers(%d): isteam=%d roles={%d,%d,%d,%d,%d,%d} bond=%d coop=%d curcoop=%d anti=%d numplayers=%d",
		playercount, g_MissionConfig.isteam,
		g_Vars.playerroles[0], g_Vars.playerroles[1], g_Vars.playerroles[2], g_Vars.playerroles[3],
		g_Vars.playerroles[4], g_Vars.playerroles[5],
		g_Vars.bondplayernum, g_Vars.coopplayernum, g_Vars.currentcoopplayernum, g_Vars.antiplayernum, getNumPlayers());

	g_Vars.players[0] = NULL;
	g_Vars.players[1] = NULL;
	g_Vars.players[2] = NULL;
	g_Vars.players[3] = NULL;

	// these hold references to coop / anti players
	// NULL can mean either that slot is bond or no player is in that slot
	clearCoopPlayers();
	clearAntiPlayers();

	if (playercount < 0) {
		playercount = 0;
		g_MpSetup.chrslots = 0;
		for (s32 i = 0; i < MAX_PLAYERS; i++) {
			if (playerroleIsHuman(g_Vars.playerroles[i])) {
				playermgrAllocatePlayer(playercount);
				g_MpSetup.chrslots |= 1 << i;
				if (g_Vars.playerroles[i] == PLAYERROLE_COOP) {
					g_Vars.coopplayers[playercount] = g_Vars.players[playercount];
					g_Vars.coop = g_Vars.players[playercount];
					g_Vars.currentcoopplayernum = playercount;
					// HACK: So functions that are coop / anti exclusive can still work
					// these will be synced when the playernum changes during the level
					g_Vars.antiplayernum = -1;
				}
				else if (g_Vars.playerroles[i] == PLAYERROLE_ANTI) {
					g_Vars.antiplayers[playercount] = g_Vars.players[playercount];
					g_Vars.anti = g_Vars.players[playercount];
					g_Vars.currentantiplayernum = i;
					// HACK: So functions that are coop / anti exclusive can still work
					// these will be synced when the playernum changes during the level
					g_Vars.coopplayernum = -1;
				}
				playercount++;
			}
		}

		g_Vars.bond = g_Vars.players[g_Vars.bondplayernum];

		// fojo hot join: the unused slots get a struct now, parked, so a join
		// later never touches MEMPOOL_STAGE
		for (s32 i = playercount; i < MAX_PLAYERS; i++) {
			playermgrAllocatePlayer(i);
			g_ParkedPlayers[i] = g_Vars.players[i];
			g_Vars.players[i] = NULL;
		}

		setCurrentPlayerNum(0); // don't think this needed for player loading but probably is there to restart the playerloop
	} else if (playercount == 0) {
		// game is starting?
		playermgrAllocatePlayer(0);
		setCurrentPlayerNum(0);
		g_Vars.bond = g_Vars.players[0];
	} else {
		// we know the playercount so we can just allocate the players
		for (s32 i = 0; i < playercount; i++) {
			playermgrAllocatePlayer(i);
		}

		setCurrentPlayerNum(g_Vars.bondplayernum);
		g_Vars.bond = g_Vars.players[g_Vars.bondplayernum];
		}

#ifndef PLATFORM_N64
	// netplay (Kai be46717): bind each connected client to its seat. Not in
	// the hub / title - those seat one local player regardless of the session.
	if (g_NetMode && g_StageNum != STAGE_TITLE && g_StageNum != STAGE_CITRAINING) {
		netPlayersAllocate();
	}
#endif

	sysLogPrintf(LOG_NOTE, "playermgrAllocatePlayers -> %d: players={%p,%p,%p,%p} coop=%p anti=%p parked={%p,%p,%p,%p} curcoop=%d",
		playercount, g_Vars.players[0], g_Vars.players[1], g_Vars.players[2], g_Vars.players[3],
		g_Vars.coop, g_Vars.anti, g_ParkedPlayers[0], g_ParkedPlayers[1], g_ParkedPlayers[2], g_ParkedPlayers[3],
		g_Vars.currentcoopplayernum);

	return playercount;
}

void playermgrAllocatePlayer(s32 index)
{
	struct hand hand = {
		{0},
		0,
		0,
		1, // gunon
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		1, // unk06ac
		0,
		0,
		0,
		0,
		1, // unk06c0
		0,
		0,
		0,
		0,
		1, // unk06d4
		0,
		0,
		0,
		0,
		1, // unk06e8
		0,
		0,
		0,
		0,
		0,
		0,
		-1, // unk0704
		0,
		1, // unk070c
		0,
		0,
		0,
		0,
		0,
		0,
		PAL ? -16.750415802002f : -19.999996185303f, // unk0728
		0,
		PAL ? 16.750415802002f : 19.999996185303f, // unk0730
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		-1, // unk0770
		0,
		0,
		-1, // unk077c
		0,
		0,
		-1, // unk0788
		0,
		0,
		-1, // unk0794
		0,
		1, // unk079c
		0,
		0,
		1, // unk07a8
		0,
		0,
		1, // unk07b4
		0,
		0,
		1, // unk07c0
		0,
		0,
		0,
		1, // unk07d0
		1, // unk07d4
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		0,
		{0, 0, 1000}, // unk07f8
		NULL, // audiohandle2
		0,
		0,
		0,
		{-1}, // beam.age
	};

	s32 i;

	g_Vars.players[index] = mempAlloc(sizeof(struct player), MEMPOOL_STAGE);

	g_Vars.players[index]->cameramode = CAMERAMODE_DEFAULT;
	g_Vars.players[index]->memcampos.x = 0;
	g_Vars.players[index]->memcampos.y = 0;
	g_Vars.players[index]->memcampos.z = 0;
	g_Vars.players[index]->memcamroom = -1;
	g_Vars.players[index]->cam_pos.x = 0;
	g_Vars.players[index]->cam_pos.y = 0;
	g_Vars.players[index]->cam_pos.z = 0;
	g_Vars.players[index]->cam_room = 1;
	g_Vars.players[index]->globaldrawworldoffset.x = 0;
	g_Vars.players[index]->globaldrawworldoffset.y = 0;
	g_Vars.players[index]->globaldrawworldoffset.z = 0;
	g_Vars.players[index]->globaldrawcameraoffset.x = 0;
	g_Vars.players[index]->globaldrawcameraoffset.y = 0;
	g_Vars.players[index]->globaldrawcameraoffset.z = 0;
	g_Vars.players[index]->globaldrawworldbgoffset.x = 0;
	g_Vars.players[index]->globaldrawworldbgoffset.y = 0;
	g_Vars.players[index]->globaldrawworldbgoffset.z = 0;

	g_Vars.players[index]->vv_manground = 0;
	g_Vars.players[index]->vv_ground = 0;
	g_Vars.players[index]->prop = NULL;

	g_Vars.players[index]->bondperimenabled = true;
	g_Vars.players[index]->periminfo.header.type = GEOTYPE_CYL;
	g_Vars.players[index]->periminfo.header.flags = GEOFLAG_WALL | GEOFLAG_BLOCK_SHOOT;
	g_Vars.players[index]->periminfo.ymax = 0;
	g_Vars.players[index]->periminfo.ymin = 0;
	g_Vars.players[index]->periminfo.x = 0;
	g_Vars.players[index]->periminfo.z = 0;
	g_Vars.players[index]->periminfo.radius = 0;

	g_Vars.players[index]->bondactivateorreload = 0;
	g_Vars.players[index]->model00d4 = 0;
	g_Vars.players[index]->isdead = false;
	g_Vars.players[index]->aborted = false;
	g_Vars.players[index]->bondhealth = 1;
	g_Vars.players[index]->stealhealth = -1;

	// Initialize lives based on mission config
	if (g_MissionConfig.isteam) {
		if (g_MissionConfig.lives == -1 || g_MissionConfig.lives == 0) {
			g_Vars.players[index]->livesremaining = -1; // Unlimited or Standard
		} else {
			// lives value directly represents number of lives
			g_Vars.players[index]->livesremaining = g_MissionConfig.lives;
		}
	} else {
		g_Vars.players[index]->livesremaining = -1; // Not in team mode
	}
	g_Vars.players[index]->respawnpending = false;

	g_Vars.players[index]->oldhealth = 1;
	g_Vars.players[index]->oldarmour = 0;
	g_Vars.players[index]->apparenthealth = 1;
	g_Vars.players[index]->apparentarmour = 0;
	g_Vars.players[index]->damageshowtime = -1;
	g_Vars.players[index]->healthshowtime = -1;
	g_Vars.players[index]->shieldshowtime = -1;
	g_Vars.players[index]->healthshowmode = HEALTHSHOWMODE_HIDDEN;

	g_Vars.players[index]->docentreupdown = false;
	g_Vars.players[index]->lastupdown60 = 0;
	g_Vars.players[index]->prevupdown = 0;
	g_Vars.players[index]->movecentrerelease = 0;
	g_Vars.players[index]->lookaheadcentreenabled = true;
	g_Vars.players[index]->automovecentreenabled = true;
	g_Vars.players[index]->fastmovecentreenabled = false;
	g_Vars.players[index]->automovecentre = true;
	g_Vars.players[index]->insightaimmode = false;
	g_Vars.players[index]->rollspeed.x = 0;
	g_Vars.players[index]->rollspeed.y = 0;
	g_Vars.players[index]->rollspeed.z = 0;
	g_Vars.players[index]->rolltime60 = 0;
	g_Vars.players[index]->camtiltroll = 0;
	g_Vars.players[index]->camtiltpitch = 0;
	g_Vars.players[index]->camstepphase = 0;
	g_Vars.players[index]->camstepamp = 0;
	g_Vars.players[index]->camstrideodd = 0;
	g_Vars.players[index]->camstridespeed = 0;
	g_Vars.players[index]->codleanroll = 0;

	g_Vars.players[index]->autoyaimenabled = true;
	g_Vars.players[index]->autoaimy = 0;
	g_Vars.players[index]->autoyaimprop = NULL;
	g_Vars.players[index]->autoyaimtime60 = -1;

	g_Vars.players[index]->autoxaimenabled = true;
	g_Vars.players[index]->autoaimx = 0;
	g_Vars.players[index]->autoxaimprop = NULL;
	g_Vars.players[index]->autoxaimtime60 = -1;

	g_Vars.players[index]->vv_theta = 0;
	g_Vars.players[index]->speedtheta = 0;
	g_Vars.players[index]->speedthetacontrol = 0;
	g_Vars.players[index]->vv_costheta = 1;
	g_Vars.players[index]->vv_sintheta = 0;

	g_Vars.players[index]->vv_verta = -4;
	g_Vars.players[index]->vv_verta360 = -229.21960449219f;
	g_Vars.players[index]->speedverta = 0;
	g_Vars.players[index]->vv_cosverta = 1;
	g_Vars.players[index]->vv_sinverta = 0;

	g_Vars.players[index]->bondfadetime60 = -1;
	g_Vars.players[index]->bondfadetimemax60 = -1;
	g_Vars.players[index]->bondfadefracold = 0;
	g_Vars.players[index]->bondfadefracnew = 0;
	g_Vars.players[index]->bondbreathing = 0;

	g_Vars.players[index]->playwatchup = true;

	g_Vars.players[index]->colourscreenred = 0xff;
	g_Vars.players[index]->colourscreengreen = 0xff;
	g_Vars.players[index]->colourscreenblue = 0xff;
	g_Vars.players[index]->colourscreenfrac = 0;
	g_Vars.players[index]->colourfadetime60 = -1;
	g_Vars.players[index]->colourfadetimemax60 = -1;
	g_Vars.players[index]->colourfaderedold = 0xff;
	g_Vars.players[index]->colourfaderednew = 0xff;
	g_Vars.players[index]->colourfadegreenold = 0xff;
	g_Vars.players[index]->colourfadegreennew = 0xff;
	g_Vars.players[index]->colourfadeblueold = 0xff;
	g_Vars.players[index]->colourfadebluenew = 0xff;
	g_Vars.players[index]->colourfadefracold = 0;
	g_Vars.players[index]->colourfadefracnew = 0;

	g_Vars.players[index]->bondtype = OUTFIT_DEFAULT;
	g_Vars.players[index]->startnewbonddie = true;
	g_Vars.players[index]->redbloodfinished = false;
	g_Vars.players[index]->deathanimfinished = false;
	g_Vars.players[index]->controldef = 2;
	g_Vars.players[index]->resetheadpos = true;
	g_Vars.players[index]->resetheadrot = true;
	g_Vars.players[index]->resetheadtick = true;

	g_Vars.players[index]->headanim = HEADANIM_RESTING;
	g_Vars.players[index]->headdamp = (PAL ? 0.9166f : 0.93f);
	g_Vars.players[index]->headwalkingtime60 = 0;
	g_Vars.players[index]->headamplitude = 1;
	g_Vars.players[index]->sideamplitude = 1;
	g_Vars.players[index]->headpos.x = 0;
	g_Vars.players[index]->headpos.y = 0;
	g_Vars.players[index]->headpos.z = 0;
	g_Vars.players[index]->headlook.x = 0;
	g_Vars.players[index]->headlook.y = 0;
	g_Vars.players[index]->headlook.z = 1;
	g_Vars.players[index]->headup.x = 0;
	g_Vars.players[index]->headup.y = 1;
	g_Vars.players[index]->headup.z = 0;
	g_Vars.players[index]->headpossum.x = 0;
	g_Vars.players[index]->headpossum.y = 0;
	g_Vars.players[index]->headpossum.z = 0;
	g_Vars.players[index]->headlooksum.x = 0;
	g_Vars.players[index]->headlooksum.y = 0;
	g_Vars.players[index]->headlooksum.z = (PAL ? 11.990406036377f : 14.285716056824f);
	g_Vars.players[index]->headupsum.x = 0;
	g_Vars.players[index]->headupsum.y = (PAL ? 11.990406036377f  : 14.285716056824f);
	g_Vars.players[index]->headupsum.z = 0;
	g_Vars.players[index]->headbodyoffset.x = 0;
	g_Vars.players[index]->headbodyoffset.y = 0;
	g_Vars.players[index]->headbodyoffset.z = 0;

	g_Vars.players[index]->standheight = 0;
	g_Vars.players[index]->standbodyoffset.x = 0;
	g_Vars.players[index]->standbodyoffset.y = 0;
	g_Vars.players[index]->standbodyoffset.z = 0;
	g_Vars.players[index]->standfrac = 0;
	g_Vars.players[index]->standlook[0].x = 0;
	g_Vars.players[index]->standlook[0].y = 0;
	g_Vars.players[index]->standlook[0].z = 1;
	g_Vars.players[index]->standlook[1].x = 0;
	g_Vars.players[index]->standlook[1].y = 0;
	g_Vars.players[index]->standlook[1].z = 1;
	g_Vars.players[index]->standup[0].x = 0;
	g_Vars.players[index]->standup[0].y = 1;
	g_Vars.players[index]->standup[0].z = 0;
	g_Vars.players[index]->standup[1].x = 0;
	g_Vars.players[index]->standup[1].y = 1;
	g_Vars.players[index]->standup[1].z = 0;
	g_Vars.players[index]->standcnt = 0;

	g_Vars.players[index]->devicesactive = 0;
	g_Vars.players[index]->devicesinhibit = 0;

	g_Vars.players[index]->floorflags = 0;

	for (i = 0; i < ARRAYCOUNT(g_Vars.players[index]->viewport); i++) {
		g_Vars.players[index]->viewport[i].vp.vscale[0] = 640;
		g_Vars.players[index]->viewport[i].vp.vscale[1] = (PAL ? 544 : 480);
		g_Vars.players[index]->viewport[i].vp.vscale[2] = 511;
		g_Vars.players[index]->viewport[i].vp.vscale[3] = 0;

		g_Vars.players[index]->viewport[i].vp.vtrans[0] = 640;
		g_Vars.players[index]->viewport[i].vp.vtrans[1] = (PAL ? 544 : 480);
		g_Vars.players[index]->viewport[i].vp.vtrans[2] = 511;
		g_Vars.players[index]->viewport[i].vp.vtrans[3] = 0;
	}

	g_Vars.players[index]->viewwidth = 100;
	g_Vars.players[index]->viewheight = 100;
	g_Vars.players[index]->viewleft = 0;
	g_Vars.players[index]->viewtop = 0;

	g_Vars.players[index]->slayerrocket = NULL;
	g_Vars.players[index]->badrockettime = 0;

#if VERSION >= VERSION_JPN_FINAL
	g_Vars.players[index]->visionmode = VISIONMODE_NORMAL;
#endif

	g_Vars.players[index]->gunctrl.gunmemtype = 0;
	g_Vars.players[index]->gunctrl.gunmem = NULL;
	g_Vars.players[index]->gunctrl.gunmodeldef = NULL;
#ifndef PLATFORM_N64
	g_Vars.players[index]->codaimfrac = 0.0f;
#endif

	g_Vars.players[index]->gunctrl.weaponnum = WEAPON_NONE;
	g_Vars.players[index]->gunctrl.prevweaponnum = -1;
	g_Vars.players[index]->gunctrl.switchtoweaponnum = -1;

	g_Vars.players[index]->gunctrl.gunmemowner = GUNMEMOWNER_CHRBODY;
	g_Vars.players[index]->gunctrl.gunlocktimer = 0;
	g_Vars.players[index]->gunctrl.action = 0;

	g_Vars.players[index]->gunctrl.passivemode = false;

	g_Vars.players[index]->hands[0] = hand;
	g_Vars.players[index]->hands[1] = hand;

	g_Vars.players[index]->gunposamplitude = 1;
	g_Vars.players[index]->gunxamplitude = 1;

	g_Vars.players[index]->doautoselect = false;
	g_Vars.players[index]->playertriggeron = false;
	g_Vars.players[index]->playertriggerprev = 0;
	g_Vars.players[index]->playertrigtime240 = 0;
	g_Vars.players[index]->curguntofire = 0;
	g_Vars.players[index]->gunshadecol[0] = 0xff;
	g_Vars.players[index]->gunshadecol[1] = 0xff;
	g_Vars.players[index]->gunshadecol[2] = 0xff;
	g_Vars.players[index]->gunshadecol[3] = 0;
	g_Vars.players[index]->resetshadecol = true;
	g_Vars.players[index]->aimtype = 0;
	g_Vars.players[index]->lookingatprop.prop = NULL;

	for (i = 0; i < MAX_PLAYERS; i++) {
		g_Vars.players[index]->trackedprops[i].prop = NULL;
	}

	g_Vars.players[index]->crosspos[0] = 0;
	g_Vars.players[index]->crosspos[1] = 0;
	g_Vars.players[index]->crosspossum[0] = 0;
	g_Vars.players[index]->crosspossum[1] = 0;
	g_Vars.players[index]->guncrossdamp = 0.9f;

	g_Vars.players[index]->hands[HAND_LEFT].crosspos[0] = 0;
	g_Vars.players[index]->hands[HAND_LEFT].crosspos[1] = 0;
	g_Vars.players[index]->hands[HAND_LEFT].guncrosspossum[0] = 0;
	g_Vars.players[index]->hands[HAND_LEFT].guncrosspossum[1] = 0;

	g_Vars.players[index]->hands[HAND_RIGHT].crosspos[0] = 0;
	g_Vars.players[index]->hands[HAND_RIGHT].crosspos[1] = 0;
	g_Vars.players[index]->hands[HAND_RIGHT].guncrosspossum[0] = 0;
	g_Vars.players[index]->hands[HAND_RIGHT].guncrosspossum[1] = 0;

	g_Vars.players[index]->crosspos2[0] = 0;
	g_Vars.players[index]->crosspos2[1] = 0;
	g_Vars.players[index]->crosssum2[0] = 0;
	g_Vars.players[index]->crosssum2[1] = 0;
	g_Vars.players[index]->gunaimdamp = 0.9f;
	g_Vars.players[index]->aimangle.x = 0;
	g_Vars.players[index]->aimangle.y = -M_PI;
	g_Vars.players[index]->aimangle.z = 0;

	g_Vars.players[index]->copiedgoldeneye = 0;
	g_Vars.players[index]->gunammooff = 0;
	g_Vars.players[index]->gunsync = 0;
	g_Vars.players[index]->syncchange = 0;
	g_Vars.players[index]->synccount = 0;
	g_Vars.players[index]->syncoffset = 0;
	g_Vars.players[index]->cyclesum = 0;
	g_Vars.players[index]->gunampsum = 0;

	g_Vars.players[index]->gunzoomfovs[0] = 15;
	g_Vars.players[index]->gunzoomfovs[1] = 60;
	g_Vars.players[index]->gunzoomfovs[2] = 30;

	g_Vars.players[index]->lastroomforoffset = -1;

	g_Vars.players[index]->c_screenwidth = SCREEN_320;
	g_Vars.players[index]->c_screenheight = PAL ? 272 : SCREEN_240;
	g_Vars.players[index]->c_screenleft = 0;
	g_Vars.players[index]->c_screentop = 0;
	g_Vars.players[index]->c_perspnear = 10;
	g_Vars.players[index]->c_perspfovy = 46;
	g_Vars.players[index]->c_perspaspect = 1;
	g_Vars.players[index]->c_halfwidth = SCREEN_320 / 2;
	g_Vars.players[index]->c_halfheight = (PAL ? 272 : SCREEN_240) / 2;
	g_Vars.players[index]->c_scalex = 1;
	g_Vars.players[index]->c_scaley = 1;
	g_Vars.players[index]->c_recipscalex = 1;
	g_Vars.players[index]->c_recipscaley = 1;

	g_Vars.players[index]->mtxl1738 = NULL;
	g_Vars.players[index]->mtxl173c = NULL;
	g_Vars.players[index]->worldtoscreenmtx = NULL;
	g_Vars.players[index]->c_viewfmdynticknum = -1;
	g_Vars.players[index]->mtxf1748 = NULL;
	g_Vars.players[index]->projectionmtx = NULL;
	g_Vars.players[index]->perspmtxl = NULL;
	g_Vars.players[index]->mtxf1754 = NULL;
	g_Vars.players[index]->orthomtxl = NULL;
	g_Vars.players[index]->lookat = NULL;
	g_Vars.players[index]->prevworldtoscreenmtx = NULL;
	g_Vars.players[index]->c_prevviewfmdynticknum = -1;
	g_Vars.players[index]->prevprojectionmtx = NULL;

	g_Vars.players[index]->unk0484 = NULL;
	g_Vars.players[index]->unk0488 = NULL;

	g_Vars.players[index]->c_scalelod60 = 1;
	g_Vars.players[index]->c_scalelod = 1;
	g_Vars.players[index]->c_lodscalez = 1;
	g_Vars.players[index]->c_lodscalezu32 = 0x10000;

	g_Vars.players[index]->screenxminf = 0;
	g_Vars.players[index]->screenyminf = 0;
	g_Vars.players[index]->screenxmaxf = SCREEN_320;
	g_Vars.players[index]->screenymaxf = PAL ? 272 : SCREEN_240;

	g_Vars.players[index]->gunsightoff = 0;
	g_Vars.players[index]->unk1834 = 0;
	g_Vars.players[index]->unk1838 = 0;
	g_Vars.players[index]->unk183c = 0;

	g_Vars.players[index]->zoomintime = 0;
	g_Vars.players[index]->zoomintimemax = 0;
	g_Vars.players[index]->zoominfovy = 60;
	g_Vars.players[index]->zoominfovyold = 60;
	g_Vars.players[index]->zoominfovynew = 60;
	g_Vars.players[index]->fovy = 60;
	g_Vars.players[index]->aspect = 640.0f / (PAL ? 544.0f : 480.0f);
	g_Vars.players[index]->hudmessoff = 0;
	g_Vars.players[index]->bondmesscnt = -1;

	g_Vars.players[index]->weapons = NULL;
	g_Vars.players[index]->equipment = NULL;
	g_Vars.players[index]->equipmaxitems = 0;
	g_Vars.players[index]->equipallguns = false;
	g_Vars.players[index]->equipcuritem = 0;

	g_Vars.players[index]->angleoffset = 0;
	g_Vars.players[index]->invincible = cheatIsActive(CHEAT_INVINCIBLE);
	g_Vars.players[index]->healthdamagetype = 7;
	g_Vars.players[index]->vv_height = 1;
	g_Vars.players[index]->vv_eyeheight = 1;
	g_Vars.players[index]->vv_headheight = 1;
	g_Vars.players[index]->bondleandown = 0;

	g_Vars.players[index]->mpmenuon = false;
	g_Vars.players[index]->damagetype = 7;
	g_Vars.players[index]->deathcount = 0;
	g_Vars.players[index]->lastkilltime60 = -1;
	g_Vars.players[index]->lastkilltime60_2 = -1;
	g_Vars.players[index]->lastkilltime60_3 = -1;
	g_Vars.players[index]->lastkilltime60_4 = -1;
	g_Vars.players[index]->healthdisplaytime60 = 0;

	g_Vars.players[index]->chrmuzzlelast[0] = 0;
	g_Vars.players[index]->chrmuzzlelast[1] = 0;
	g_Vars.players[index]->healthscale = 1;
	g_Vars.players[index]->armourscale = 1;

	g_Vars.players[index]->haschrbody = false;
#ifndef PLATFORM_N64
	// netplay (Kai be46717): fresh seat, no client bound yet. A host-side seat
	// starts with the force bits set so the first move to a remote pawn is a
	// hard snap to the host's spawn.
	g_Vars.players[index]->client = NULL;
	g_Vars.players[index]->ucmd = (g_NetMode == NETMODE_SERVER) ? UCMD_FL_FORCEMASK : 0;
	g_Vars.players[index]->isremote = false;
	g_Vars.players[index]->is_spectator = 0;
	g_Vars.players[index]->spectator_panel = 0;
	g_Vars.players[index]->isdormant = 0;
	g_Vars.players[index]->fbw_pitch = 0;
	g_Vars.players[index]->fbw_yaw = 0;
	g_Vars.players[index]->fbw_rsticky = 0;
	g_Vars.players[index]->fbw_pendingframe = 0;
	g_Vars.players[index]->fbw_spawnsyncid = 0;
	g_Vars.players[index]->fbw_spawnframe = 0;
	g_Vars.players[index]->respawnallowtick = 0;
	g_Vars.players[index]->respawnprotect60 = 0;
	g_Vars.players[index]->thirdperson = false;
	g_Vars.players[index]->bodyfadefrac = 0;
	g_Vars.players[index]->flinchtime60 = 0;
	g_Vars.players[index]->flinchbusy60 = 0;
	g_Vars.players[index]->thirdpersondist = 0;
	g_Vars.players[index]->thirdpersoncampos.x = 0;
	g_Vars.players[index]->thirdpersoncampos.y = 0;
	g_Vars.players[index]->thirdpersoncampos.z = 0;
	g_Vars.players[index]->thirdpersontetherpos.x = 0;
	g_Vars.players[index]->thirdpersontetherpos.y = 0;
	g_Vars.players[index]->thirdpersontetherpos.z = 0;
	g_Vars.players[index]->thirdpersontethered = false;
	g_Vars.players[index]->thirdpersonbodytheta = 0;
	g_Vars.players[index]->thirdpersonbodyset = false;
	g_Vars.players[index]->thirdpersonfirehold = 0;
#endif
	g_Vars.players[index]->pausemode = PAUSEMODE_UNPAUSED;
	g_Vars.players[index]->pausetime60 = 0;
	g_Vars.players[index]->activatetimelast = 0;
	g_Vars.players[index]->activatetimethis = 0;
	g_Vars.players[index]->bondmovemode = MOVEMODE_WALK;

	g_Vars.players[index]->bondtankthetaspeedsum = 0;
	g_Vars.players[index]->bondtankverta = 0;
	g_Vars.players[index]->bondtankvertasum = 0;
	g_Vars.players[index]->bondturrettheta = 0;
	g_Vars.players[index]->bondturretthetasum = 0;
	g_Vars.players[index]->bondturretspeedsum = 0;
	g_Vars.players[index]->bondturretside = 0;
	g_Vars.players[index]->bondturretchange = 0;
	g_Vars.players[index]->bondtankslowtime = 0;

	g_Vars.players[index]->hoverbike = NULL;
	g_Vars.players[index]->bondonground = false;
	g_Vars.players[index]->tank = NULL;
	g_Vars.players[index]->unk1af0 = NULL;
	g_Vars.players[index]->bondonturret = 0;
	g_Vars.players[index]->grabbedprop = NULL;
	g_Vars.players[index]->bondtankexplode = false;
	g_Vars.players[index]->tickdiefinished = false;
	g_Vars.players[index]->introanimnum = 0;
	g_Vars.players[index]->lastsighton = 0;

	for (i = 0; i < MAX_PLAYERS; i++) {
		g_Vars.players[index]->targetset[i] = 0;
	}

	g_Vars.players[index]->sighttracktype = SIGHTTRACKTYPE_NONE;
	g_Vars.players[index]->gunextraaimx = 0;
	g_Vars.players[index]->gunextraaimy = 0;

	g_Vars.players[index]->model.anim = &g_Vars.players[index]->unk01c0;

	g_Vars.players[index]->eyespy = NULL;
	g_Vars.players[index]->eyespydarts = MAX_EYESPYDARTS;

	g_Vars.players[index]->autocontrol_aimpad = 0;
	g_Vars.players[index]->autocontrol_lookup = 0;
	g_Vars.players[index]->autocontrol_dist = 0;
	g_Vars.players[index]->autocontrol_walkspeed = 0;
	g_Vars.players[index]->autocontrol_turnspeed = 0;

	g_Vars.players[index]->autoerasertarget = NULL;
	g_Vars.players[index]->autoeraserdist = -1;

	g_Vars.players[index]->sighttimer240 = 0;
	g_Vars.players[index]->aimtaptime = 0;
	g_Vars.players[index]->cachedlookahead = -4;
	g_Vars.players[index]->lookaheadframe = 0;

	g_Vars.players[index]->numaibuddies = 0;

	for (i = 0; i < MAX_BOTS; i++) {
		g_Vars.players[index]->aibuddynums[i] = 0;
	}

	g_Vars.players[index]->teleportstate = TELEPORTSTATE_INACTIVE;
	g_Vars.players[index]->teleporttime = 0;
	g_Vars.players[index]->teleportpad = 0;

	g_Vars.players[index]->commandingaibot = NULL;
	g_Vars.players[index]->training = 0;
	g_Vars.players[index]->deadtimer = -1;
	g_Vars.players[index]->coopcanrestart = false;
	g_Vars.players[index]->foot = 0;
	g_Vars.players[index]->footstepdist = 0;

	g_Vars.players[index]->unk1c64 = 0;
	g_Vars.players[index]->bondextrapos.x = 0;
	g_Vars.players[index]->bondextrapos.y = 0;
	g_Vars.players[index]->bondextrapos.z = 0;

	g_Vars.players[index]->disguised = false;
	g_Vars.players[index]->dostartnewlife = false;

	g_Vars.bondvisible = true;
	g_Vars.bondcollisions = true;

	// The two lines above are half of what leaving spectator mode puts back, so
	// the mode cannot be allowed to survive them: it would be on, with the
	// world visible and colliding, holding a saved bondvisible from a stage
	// that is gone and a perimeter it disabled on a prop that no longer exists.
	modSpectateReset();
}

/**
 * Whether vanilla's AI buddies (g_Vars.aibuddies, the "Perfect Buddies" of
 * the co-op buddy menu) are in play this mission. Every buddy site asks this
 * instead of spelling the expression out. Co-op with buddies, or a team
 * mission whose empty seats hold them.
 */
bool aiBuddiesActive(void)
{
	return !g_Vars.normmplayerisrunning
		&& (g_MissionConfig.iscoop || g_MissionConfig.isteam)
		&& g_Vars.numaibuddies > 0;
}

/**
 * How many seats a Perfect Buddy holds. A team mission's numaibuddies is this,
 * worked out at accept and never trusted from a previous mission.
 */
s32 playermgrCountBuddySeats(void)
{
	s32 count = 0;

	for (s32 i = 0; i < MAX_SEATS; i++) {
		if (g_Vars.playerroles[i] == PLAYERROLE_BUDDY) {
			count++;
		}
	}

	return count > MAX_AIBUDDIES ? MAX_AIBUDDIES : count;
}

/**
 * The seat the index'th buddy came from, in seat order: g_Vars.aibuddies[i]
 * in a team mission is the buddy for playermgrBuddySeatAt(i). -1 past the end.
 */
s32 playermgrBuddySeatAt(s32 index)
{
	for (s32 i = 0; i < MAX_SEATS; i++) {
		if (g_Vars.playerroles[i] == PLAYERROLE_BUDDY && index-- == 0) {
			return i;
		}
	}

	return -1;
}

void playermgrCalculateAiBuddyNums(void)
{
	s32 i;
	s32 playernum = g_Vars.currentplayernum;
	s32 playercount = PLAYERCOUNT();

	for (i = playercount; i < g_MpNumChrs; i++) {
		if (g_MpAllChrConfigPtrs[i]->team == g_MpAllChrConfigPtrs[playernum]->team) {
			g_Vars.players[playernum]->aibuddynums[g_Vars.players[playernum]->numaibuddies] = i;
			g_Vars.players[playernum]->numaibuddies++;
		}
	}
}

void setCurrentAntiNum(s32 playernum)
{
	if (g_Vars.antiplayers[playernum]) {
		g_Vars.currentantiplayernum = playernum;
		g_Vars.anti = g_Vars.antiplayers[playernum];
		g_Vars.coopplayernum = -1;
		g_Vars.antiplayernum = playernum;
		return;
	}
}

void setCurrentCoopNum(s32 playernum)
{
	if (g_Vars.coopplayers[playernum]) {
		g_Vars.currentcoopplayernum = playernum;
		g_Vars.currentallyplayernum = playernum % (getNumAllyPlayers() - 1);
		g_Vars.coopplayernum = playernum;
		g_Vars.coop = g_Vars.coopplayers[playernum];
		g_Vars.antiplayernum = -1;
		return;
	}
}

void setCurrentPlayerNum(s32 playernum)
{
	g_Vars.currentplayernum = playernum;
	g_Vars.currentplayer = g_Vars.players[playernum];
	g_Vars.currentplayerstats = &g_Vars.playerstats[playernum];
	if (g_Vars.currentplayernum == g_Vars.bondplayernum) {
		g_Vars.currentallyplayernum = g_Vars.bondplayernum;
	}
	else if (g_Vars.antiplayers[playernum]) {
		setCurrentAntiNum(playernum);
	}
	else if (g_Vars.coopplayers[playernum]) {
		setCurrentCoopNum(playernum);
	}
	g_Vars.currentplayerindex = playermgrGetOrderOfPlayer(playernum);
}

s32 playermgrGetPlayerNumByProp(struct prop *prop)
{
	s32 i;

	for (i = 0; i < PLAYERCOUNT(); i++) {
		if (prop == g_Vars.players[i]->prop) {
			return i;
		}
	}

	return -1;
}

void playermgrSetViewSize(s32 width, s32 height)
{
	g_Vars.currentplayer->viewwidth = width;
	g_Vars.currentplayer->viewheight = height;
}

void playermgrSetViewPosition(s32 viewleft, s32 viewtop)
{
	g_Vars.currentplayer->viewleft = viewleft;
	g_Vars.currentplayer->viewtop = viewtop;
}

void playermgrSetFovY(f32 fovy)
{
#ifndef PLATFORM_N64
	// pd.fov_scale: playerTick re-sets the FOV every tick, so this setter is
	// the only stable interception point (and clearing self-restores).
	if (g_ChaosFovMult > 0.0f && g_ChaosFovMult != 1.0f) {
		fovy *= g_ChaosFovMult;
	}
#endif
	g_Vars.currentplayer->fovy = fovy;
}

void playermgrSetAspectRatio(f32 aspect)
{
#ifndef PLATFORM_N64
	// pd.aspect_scale: same self-restoring setter hook. >1 stretches the
	// world wide, <1 tall.
	if (g_ChaosAspectMult > 0.0f && g_ChaosAspectMult != 1.0f) {
		aspect *= g_ChaosAspectMult;
	}
#endif
	g_Vars.currentplayer->aspect = aspect;
}

s32 playermgrGetModelOfWeapon(s32 weapon)
{
	s32 model;

	switch (weapon) {
	case WEAPON_NONE:
	case WEAPON_UNARMED:          model = -1; break;
	case WEAPON_FALCON2:          model = MODEL_CHRFALCON2; break;
	case WEAPON_MAGSEC4:          model = MODEL_CHRLEEGUN1; break;
	case WEAPON_MAULER:           model = MODEL_CHRMAULER; break;
	case WEAPON_DY357MAGNUM:      model = MODEL_CHRDY357; break;
	case WEAPON_DY357LX:          model = MODEL_CHRDY357TRENT; break;
	case WEAPON_PHOENIX:          model = MODEL_CHRMAIANPISTOL; break;
	case WEAPON_FALCON2_SILENCER: model = MODEL_CHRFALCON2SIL; break;
	case WEAPON_FALCON2_SCOPE:    model = MODEL_CHRFALCON2SCOPE; break;
	case WEAPON_CMP150:           model = MODEL_CHRCMP150; break;
	case WEAPON_AR34:             model = MODEL_CHRAR34; break;
	case WEAPON_DRAGON:           model = MODEL_CHRDRAGON; break;
	case WEAPON_SUPERDRAGON:      model = MODEL_CHRSUPERDRAGON; break;
	case WEAPON_K7AVENGER:        model = MODEL_CHRAVENGER; break;
	case WEAPON_CYCLONE:          model = MODEL_CHRCYCLONE; break;
	case WEAPON_CALLISTO:         model = MODEL_CHRMAIANSMG; break;
	case WEAPON_RCP120:           model = MODEL_CHRRCP120; break;
	case WEAPON_LAPTOPGUN:        model = MODEL_CHRPCGUN; break;
	case WEAPON_SHOTGUN:          model = MODEL_CHRSHOTGUN; break;
	case WEAPON_REAPER:           model = MODEL_CHRSKMINIGUN; break;
	case WEAPON_ROCKETLAUNCHER:   model = MODEL_CHRDYROCKET; break;
	case WEAPON_DEVASTATOR:       model = MODEL_CHRDEVASTATOR; break;
	case WEAPON_SLAYER:           model = MODEL_CHRSKROCKET; break;
	case WEAPON_FARSIGHT:         model = MODEL_CHRZ2020; break;
	case WEAPON_SNIPERRIFLE:      model = MODEL_CHRSNIPERRIFLE; break;
	case WEAPON_CROSSBOW:         model = MODEL_CHRCROSSBOW; break;
	case WEAPON_LASER:            model = MODEL_CHRLASER; break;
	case WEAPON_COMBATKNIFE:      model = MODEL_CHRKNIFE; break;
	case WEAPON_TRANQUILIZER:     model = MODEL_CHRDRUGGUN; break;
	case WEAPON_PSYCHOSISGUN:     model = MODEL_CHRDRUGGUN; break;
	case WEAPON_NBOMB:            model = MODEL_CHRNBOMB; break;
	case WEAPON_GRENADE:          model = MODEL_CHRGRENADE; break;
	case WEAPON_REMOTEMINE:       model = MODEL_CHRREMOTEMINE; break;
	case WEAPON_PROXIMITYMINE:    model = MODEL_CHRPROXIMITYMINE; break;
	case WEAPON_TIMEDMINE:        model = MODEL_CHRTIMEDMINE; break;
	case WEAPON_BRIEFCASE2:       model = MODEL_CHRBRIEFCASE; break;
	case WEAPON_CLOAKINGDEVICE:   model = MODEL_CHRCLOAKER; break;
	case WEAPON_PP9I:             model = MODEL_CHRWPPK; break;
	case WEAPON_CC13:             model = MODEL_CHRTT33; break;
	case WEAPON_KL01313:          model = MODEL_CHRSKORPION; break;
	case WEAPON_KF7SPECIAL:       model = MODEL_CHRKALASH; break;
	case WEAPON_ZZT:              model = MODEL_CHRUZI; break;
	case WEAPON_DMC:              model = MODEL_CHRMP5K; break;
	case WEAPON_AR53:             model = MODEL_CHRM16; break;
	case WEAPON_RCP45:            model = MODEL_CHRFNP90; break;
	case WEAPON_COMBATBOOST:      model = -1; break;
	case WEAPON_HAMMER:           model = MODEL_CHRLUMPHAMMER; break;
	case WEAPON_SCREWDRIVER:      model = MODEL_CHRSONICSCREWER; break;
	default:
		model = weapon <= WEAPON_PSYCHOSISGUN ? MODEL_CHRSNIPERRIFLE : -1;
		break;
	}

	return model;
}

void playermgrDeleteWeapon(s32 hand)
{
	weaponDeleteFromChr(g_Vars.currentplayer->prop->chr, hand);
}

void playermgrCreateWeapon(s32 hand)
{
	struct chrdata *chr = g_Vars.currentplayer->prop->chr;

	if (chr->weapons_held[hand] == NULL) {
		s32 weaponnum = bgunGetWeaponNum(hand);
		s32 modelnum = playermgrGetModelOfWeapon(weaponnum);

		if (hand == HAND_LEFT && weaponnum == WEAPON_REMOTEMINE) {
			modelnum = -1;
		}

		if (modelnum >= 0) {
			u32 flags;

			if (hand == HAND_RIGHT) {
				flags = 0;
			} else {
				flags = OBJFLAG_WEAPON_LEFTHANDED;
			}

			weaponCreateForChr(chr, modelnum, weaponnum, flags, NULL, NULL);
		}
	}
}

void playermgrShuffle(void)
{
	s32 i;

	// Order them ascending
	for (i = 0; i < MAX_PLAYERS; i++) {
		g_Vars.playerorder[i] = i;
	}

#ifndef PLATFORM_N64
	// netplay: the render order is part of how the local viewport is found
	// (lvRender's viewdiscarded); keep it fixed in a session.
	if (g_NetMode) {
		return;
	}
#endif

	// Randomly swap numbers with later elements
	for (i = 0; i < MAX_PLAYERS - 1; i++) {
		s32 otherindex = rngRandom() % (MAX_PLAYERS - i);
		s32 tmp = g_Vars.playerorder[i];

		g_Vars.playerorder[i] = g_Vars.playerorder[i + otherindex];
		g_Vars.playerorder[i + otherindex] = tmp;
	}
}

s32 playermgrGetOrderOfPlayer(s32 playernum)
{
	s32 index = 0;
	s32 i;

	for (i = 0; i < MAX_PLAYERS; i++) {
		s32 thisnum = g_Vars.playerorder[i];

		if (playernum == thisnum) {
			break;
		}

		if (g_Vars.players[thisnum]) {
			index++;
		}
	}

	return index;
}

s32 playermgrGetPlayerAtOrder(s32 ordernum)
{
	s32 i;

	for (i = 0; i < MAX_PLAYERS; i++) {
		if (g_Vars.players[g_Vars.playerorder[i]]) {
			if (ordernum == 0) {
				return g_Vars.playerorder[i];
			}

			ordernum--;
		}
	}

	return 0;
}

/**
 * fojo: take the highest live player slot out of a running stage.
 *
 * Spike for bar mode ("the spike where the last player leaves the level").
 * Only the highest slot can go, because PLAYERCOUNT() counts non-NULL slots
 * and 72 loops in the tree index g_Vars.players[0..PLAYERCOUNT()-1] directly:
 * a hole would be walked into. Relocating a player into the hole is the
 * follow-up, not this.
 *
 * The prop is PARKED, not freed. g_MpAllChrPtrs[] indexes the chr for the
 * whole match (mpstats killcounts, aibot attackingplayernum/followingplayernum
 * are indexes into it), so the chr slot has to keep its chrnum and its prop
 * pointer has to stay valid. What goes is everything that lets the engine
 * reach the prop by iteration: the model and fireslots (chrRemove without
 * free, the same call playerTickChrBody makes when a player takes over a host
 * body), the room registration, the active list, the onscreen list. Other
 * chrs' target references are cleared explicitly, since chrRemove only does
 * that when freeing. The chr is left dead-and-hidden, which is the state a
 * dead coop partner sits in indefinitely.
 *
 * Nothing here saves the profile or rolls up stats; the caller does that
 * first (teamCalculateAwards under this slot, then mpplayerfileSave).
 *
 * @return the slot removed, or -1 if there was nothing removable.
 */
s32 playermgrRemoveLastPlayer(void)
{
	s32 n = PLAYERCOUNT() - 1;
	s32 prev = g_Vars.currentplayernum;
	struct player *player;
	struct prop *prop;
	s32 i;

	if (n < 1 || n == g_Vars.bondplayernum) {
		return -1;
	}

	player = g_Vars.players[n];
	prop = player->prop;

	setCurrentPlayerNum(n);

	if (prop) {
		if (prop->chr) {
			struct chrdata *chr = prop->chr;

			// the body model only exists when one was built (third person,
			// or another player's view of us); playerRemoveChrBody guards the
			// same way. chrRemove without free keeps the chr slot and chrnum.
			if (chr->model) {
				chrRemove(prop, false);
				player->haschrbody = false;
				player->model00d4 = NULL;
			}

			chrClearReferences(prop - g_Vars.props);
			chr->chrflags |= CHRCFLAG_HIDDEN;
		}

		propDeregisterRooms(prop);
		propDelist(prop);
		propDisable(prop);
	}

	player->isdead = true;

	// every chr watching this slot (p1p2) looks at the operative now. The
	// engine only does this on a coop DEATH (chrsClearRefsToPlayer); a slot
	// that leaves without dying kept its watchers, and chrGetTargetProp
	// dereferenced g_Vars.players[p1p2] on the next tick.
	chrsRetargetPlayer(n, g_Vars.bondplayernum, prop ? (s32)(prop - g_Vars.props) : -1);

	g_Vars.coopplayers[n] = NULL;
	g_Vars.antiplayers[n] = NULL;

	if (g_Vars.coop == player) {
		g_Vars.coop = NULL;
	}

	if (g_Vars.anti == player) {
		g_Vars.anti = NULL;
	}

	g_Vars.playerroles[n] = PLAYERROLE_NONE;
	g_MpSetup.chrslots &= ~(1 << n);
	g_Vars.players[n] = NULL;
	g_ParkedPlayers[n] = player;

	// re-point the coop/anti "current" bookkeeping at a player that exists
	g_Vars.coopplayernum = -1;
	g_Vars.antiplayernum = -1;
	g_Vars.currentcoopplayernum = -1;
	g_Vars.currentantiplayernum = -1;

	for (i = 0; i < MAX_PLAYERS; i++) {
		if (g_Vars.coopplayers[i]) {
			g_Vars.coop = g_Vars.coopplayers[i];
			g_Vars.currentcoopplayernum = i;
			break;
		}
	}

	for (i = 0; i < MAX_PLAYERS; i++) {
		if (g_Vars.antiplayers[i]) {
			g_Vars.anti = g_Vars.antiplayers[i];
			g_Vars.currentantiplayernum = i;
			break;
		}
	}

	setNumPlayers(PLAYERCOUNT());
	amUpdateFontForPlayerCount();
	setCurrentPlayerNum(prev < n ? prev : 0);

	sysLogPrintf(LOG_NOTE, "playermgrRemoveLastPlayer: slot %d parked, %d players remain", n, PLAYERCOUNT());

	return n;
}

/**
 * fojo hot join: seat a player in the lowest free slot of a running team
 * mission. The profile for that slot (g_PlayerConfigsArray[n]) must already be
 * loaded - hotjoinAddPlayer does that first.
 *
 * Runs the same per-player init lvReset runs at stage start (lv.c), under
 * setCurrentPlayerNum(n), then puts the current player back. The joiner is a
 * coop player: the same role the Team Missions menu hands out.
 *
 * @return the slot seated, or -1.
 */
s32 playermgrAddPlayer(void)
{
	s32 n = PLAYERCOUNT();
	s32 prev = g_Vars.currentplayernum;

	if (!g_MissionConfig.isteam || n >= MAX_PLAYERS || n < 1) {
		return -1;
	}

	if (g_ParkedPlayers[n] == NULL) {
		sysLogPrintf(LOG_NOTE, "playermgrAddPlayer: no parked struct for slot %d", n);
		return -1;
	}

	g_Vars.players[n] = g_ParkedPlayers[n];
	g_ParkedPlayers[n] = NULL;

	g_Vars.playerroles[n] = PLAYERROLE_COOP;
	g_Vars.coopplayers[n] = g_Vars.players[n];

	if (g_Vars.coop == NULL) {
		g_Vars.coop = g_Vars.players[n];
	}

	// what mpReset does per chrslots bit at stage start (mplayer.c)
	g_MpSetup.chrslots |= 1 << n;
	g_Vars.playerstats[n].mpindex = n;
	g_PlayerConfigsArray[n].contpad1 = n;
	g_PlayerConfigsArray[n].contpad2 = 0;
#ifndef PLATFORM_N64
	netMpConfigFixLocalPads(n);
#endif
	mpCalculatePlayerTitle(&g_PlayerConfigsArray[n]);
	g_PlayerConfigsArray[n].newtitle = g_PlayerConfigsArray[n].title;

	// player entries in g_MpAllChrPtrs are indexed by playernum (player.c,
	// playerTickChrBody). No simulants exist in a team mission today, so the
	// entry after the last player is free; the day Friend-slot simulants land
	// this needs MAX_PLAYERS reserved at mpReset instead.
	if (g_MpNumChrs < n + 1) {
		g_MpNumChrs = n + 1;
	}

	setNumPlayers(n + 1);
	setCurrentPlayerNum(n);

	g_Vars.currentplayer->usedowntime = 0;
	g_Vars.currentplayer->invdowntime = 0;

	// lvReset's per-player sequence, with the two GLOBAL resets swapped for
	// their per-slot halves: menuReset() would close every player's pause
	// menu and amReset() every player's favourites.
	menuResetSlot(n);
	g_Vars.currentplayer->activemenumode = AMMODE_CLOSED;
	amResetSlot(n);
	invReset();
	bgunReset();
	playerLoadDefaults();
	playerReset();
	playerSpawn();
	bheadReset();

	// the team lists chrs consult were built without this chr
	rebuildTeams();
	rebuildSquadrons();

	setCurrentPlayerNum(prev);

	sysLogPrintf(LOG_NOTE, "playermgrAddPlayer: slot %d seated, %d players", n, PLAYERCOUNT());

	return n;
}
