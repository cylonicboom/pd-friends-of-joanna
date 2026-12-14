#include <ultra64.h>
#include <stdio.h>
#include <string.h>
#include "constants.h"
#include "game/fojorevive.h"
#include "game/chraction.h"
#include "game/chrslots.h"
#include "game/bondgun.h"
#include "game/hudmsg.h"
#include "game/inv.h"
#include "game/playermgr.h"
#include "game/propsnd.h"
#include "bss.h"
#include "data.h"
#include "types.h"
#include "net/net.h"
#include "net/netmsg.h"
#include "system.h"
#include "mod.h"

/**
 * Bringing a fallen buddy back up with a held item.
 *
 * The flow is the vanilla escape's autosurgeon on the hoverbed: hold the
 * item and press activate at the body, the item starts with its sound and a
 * line, after two seconds a second sound runs while it works, and when it
 * is done a third sound and a second line play and the buddy stands. The
 * player can walk away while it works.
 *
 * The host (or a game with no network) runs every revive; a client hears
 * and sees each stage through SVC_CHR_REVIVE, and gets the buddy back up
 * through the chr state like any other move. The bodies the item can reach
 * are held in the level (chrdata.keepbody) whenever a mod sets an item, so
 * the corpse caps never take one first.
 */

#define REVIVE_MAX_JOBS   8
#define REVIVE_WORK_TICKS 120 // the vanilla gap from the first sound to the second
#define REVIVE_REACH      200 // from the player to the body, across the floor
#define REVIVE_REACH_Y    300

struct fojorevive g_FojoRevive;

struct revivejob {
	struct chrdata *chr;
	s32 timer60;
	s32 stage;
};

static struct revivejob s_ReviveJobs[REVIVE_MAX_JOBS];
static s32 s_ReviveUsed[MAX_PLAYERS];
static s32 s_ReviveFrame = -1;

void fojoReviveDefaults(struct fojorevive *revive)
{
	memset(revive, 0, sizeof(*revive));
	revive->healthpct = 100;
	revive->time60 = 30 * 60;
}

/**
 * Whether revives run in this game: a mod set an item, and this is a team
 * mission, where the buddies are.
 */
bool fojoReviveActive(void)
{
	return g_FojoRevive.weaponnum > 0
		&& g_MissionConfig.isteam
		&& g_Vars.stagenum != STAGE_CITRAINING;
}

static bool fojoReviveIsBuddy(struct chrdata *chr)
{
	if (chr->buddyoperative) {
		return true;
	}

	for (s32 i = 0; i < g_Vars.numaibuddies && i < ARRAYCOUNT(g_Vars.aibuddies); i++) {
		if (g_Vars.aibuddies[i] && g_Vars.aibuddies[i]->chr == chr) {
			return true;
		}
	}

	return false;
}

static bool fojoReviveBodyReady(struct chrdata *chr)
{
	return chr->prop
		&& chr->model
		&& chr->keepbody
		&& chr->actiontype == ACT_DEAD
		&& chr->act_dead.fadetimer60 < 0
		&& (chr->hidden & CHRHFLAG_DELETING) == 0;
}

static struct revivejob *fojoReviveJobFor(struct chrdata *chr)
{
	for (s32 i = 0; i < REVIVE_MAX_JOBS; i++) {
		if (s_ReviveJobs[i].chr == chr) {
			return &s_ReviveJobs[i];
		}
	}

	return NULL;
}

static void fojoReviveSay(const char *line)
{
	char text[100];
	s32 len;

	if (line[0] == '\0') {
		return;
	}

	// The box height comes from textMeasure, which needs the newline.
	len = snprintf(text, sizeof(text) - 1, "%s", line);

	if (len < 0) {
		return;
	}

	if (len > (s32)sizeof(text) - 2) {
		len = sizeof(text) - 2;
	}

	text[len] = '\n';
	text[len + 1] = '\0';

	const s32 prevplayernum = g_Vars.currentplayernum;
	s32 first = 0;
	s32 last = PLAYERCOUNT();

	if (g_NetMode != NETMODE_NONE) {
		if (!g_NetLocalClient || !g_Vars.players[g_NetLocalClient->playernum]) {
			return;
		}

		first = g_NetLocalClient->playernum;
		last = first + 1;
	}

	// Everyone on the team hears it, as show_hudmsg's own line does
	for (s32 i = first; i < last; i++) {
		if (!g_Vars.players[i] || g_Vars.antiplayers[i]) {
			continue;
		}

		setCurrentPlayerNum(i);
		hudmsgCreate(text, HUDMSGTYPE_DEFAULT);
	}

	setCurrentPlayerNum(prevplayernum);
}

/**
 * What a stage sounds and looks like, on this machine: the host calls it as
 * the stage begins, a client on SVC_CHR_REVIVE. The three sounds are the
 * hoverbed's, played on the body.
 */
void fojoReviveStage(struct chrdata *chr, s32 stage)
{
	struct prop *prop = chr ? chr->prop : NULL;

	if (!prop) {
		return;
	}

	switch (stage) {
	case REVIVESTAGE_START:
		psCreate(NULL, prop, SFX_814C, -1, -1, 0, 0, PSTYPE_NONE, NULL, -1, NULL, -1, -1, -1, -1);
		fojoReviveSay(g_FojoRevive.start);
		break;
	case REVIVESTAGE_WORK:
		psCreate(NULL, prop, SFX_814D, -1, -1, 0, 0, PSTYPE_NONE, NULL, -1, NULL, -1, -1, -1, -1);
		break;
	case REVIVESTAGE_DONE:
		psStopSound(prop, PSTYPE_NONE, 0);
		psCreate(NULL, prop, SFX_814E, -1, -1, 0, 0, PSTYPE_NONE, NULL, -1, NULL, -1, -1, -1, -1);
		fojoReviveSay(g_FojoRevive.done);
		break;
	case REVIVESTAGE_STOP:
		psStopSound(prop, PSTYPE_NONE, 0);
		break;
	}
}

static void fojoReviveSendStage(struct chrdata *chr, s32 stage, s32 playernum, s32 takeweaponnum)
{
	fojoReviveStage(chr, stage);

	if (g_NetMode == NETMODE_SERVER && chr->prop && chr->prop->syncid) {
		netServerBroadcastChrRevive(chr->prop, stage, playernum, takeweaponnum);
	}
}

/**
 * The item is used up: out of the current player's inventory. Like
 * remove_weapon_from_inventory, a held item goes out of the hand with it.
 */
void fojoReviveTakeItem(s32 weaponnum)
{
	if (weaponnum > 0) {
		invRemoveItemByNum(weaponnum);
	}
}

void fojoReviveResetUses(s32 playernum)
{
	if (playernum >= 0 && playernum < MAX_PLAYERS) {
		s_ReviveUsed[playernum] = 0;
	}
}

/**
 * A mod's TeamItem blocks: every player in a team mission is handed each
 * item with the loadout, at the stage start and with each new life, unless
 * they still hold one. A revive item handed out again counts its uses from
 * zero. Nothing for the anti, whose loadout is not the team's, or in the
 * Carrington Institute.
 */
void fojoTeamItemsToLoadout(void)
{
	if (!g_MissionConfig.isteam
			|| g_Vars.stagenum == STAGE_CITRAINING
			|| g_Vars.antiplayers[g_Vars.currentplayernum]) {
		return;
	}

	for (s32 i = 0; i < modTeamItemCount(); i++) {
		s32 weaponnum = modTeamItemAt(i);

		if (weaponnum != WEAPON_NONE && invGiveSingleWeapon(weaponnum)
				&& weaponnum == g_FojoRevive.weaponnum) {
			fojoReviveResetUses(g_Vars.currentplayernum);
		}
	}
}

/**
 * The current player pressed activate: if they hold the revive item and a
 * fallen buddy's body is in reach, start bringing it back and say so.
 * Runs where the press is decided (no network, or the host for every seat);
 * true when it used the press.
 */
bool fojoReviveTryUse(void)
{
	struct chrdata *best = NULL;
	f32 bestdist = REVIVE_REACH * REVIVE_REACH;
	struct prop *playerprop = g_Vars.currentplayer->prop;
	const s32 playernum = g_Vars.currentplayernum;
	struct revivejob *job = NULL;
	s32 takeweaponnum = -1;

	if (!fojoReviveActive() || !playerprop
			|| g_Vars.antiplayers[playernum]
			|| bgunGetWeaponNum(HAND_RIGHT) != g_FojoRevive.weaponnum) {
		return false;
	}

	for (s32 i = 0; i < chrsGetNumSlots(); i++) {
		struct chrdata *chr = chrslotGet(i);
		f32 dx;
		f32 dy;
		f32 dz;
		f32 dist;

		if (!fojoReviveBodyReady(chr) || fojoReviveJobFor(chr)) {
			continue;
		}

		dx = chr->prop->pos.x - playerprop->pos.x;
		dy = chr->prop->pos.y - playerprop->pos.y;
		dz = chr->prop->pos.z - playerprop->pos.z;
		dist = dx * dx + dz * dz;

		if (dy > REVIVE_REACH_Y || dy < -REVIVE_REACH_Y || dist >= bestdist) {
			continue;
		}

		best = chr;
		bestdist = dist;
	}

	if (!best) {
		return false;
	}

	for (s32 i = 0; i < REVIVE_MAX_JOBS; i++) {
		if (s_ReviveJobs[i].chr == NULL) {
			job = &s_ReviveJobs[i];
			break;
		}
	}

	if (!job) {
		return false;
	}

	job->chr = best;
	job->timer60 = 0;
	job->stage = REVIVESTAGE_START;

	if (g_FojoRevive.uses > 0 && playernum < MAX_PLAYERS
			&& ++s_ReviveUsed[playernum] >= g_FojoRevive.uses) {
		s_ReviveUsed[playernum] = 0;
		takeweaponnum = g_FojoRevive.weaponnum;
		fojoReviveTakeItem(takeweaponnum);
	}

	sysLogPrintf(LOG_NOTE, "REVIVE: player %d started on chr %d%s",
			playernum, best->chrnum, takeweaponnum > 0 ? ", item used up" : "");

	fojoReviveSendStage(best, REVIVESTAGE_START, playernum, takeweaponnum);

	return true;
}

/**
 * Every frame, on every machine: hold the buddies' bodies while revives can
 * run, and on the host move each revive through its stages.
 */
void fojoReviveTick(void)
{
	// A new stage restarts lvframe60; the chr pointers from before mean nothing.
	if (g_Vars.lvframe60 < s_ReviveFrame) {
		memset(s_ReviveJobs, 0, sizeof(s_ReviveJobs));
		memset(s_ReviveUsed, 0, sizeof(s_ReviveUsed));
	}

	s_ReviveFrame = g_Vars.lvframe60;

	if (!fojoReviveActive()) {
		return;
	}

	for (s32 i = 0; i < chrsGetNumSlots(); i++) {
		struct chrdata *chr = chrslotGet(i);

		if (chr->prop && chr->model && !chr->keepbody && fojoReviveIsBuddy(chr)) {
			chr->keepbody = 1;
		}
	}

	if (g_NetMode == NETMODE_CLIENT) {
		return;
	}

	for (s32 i = 0; i < REVIVE_MAX_JOBS; i++) {
		struct revivejob *job = &s_ReviveJobs[i];
		struct chrdata *chr = job->chr;

		if (!chr) {
			continue;
		}

		if (!fojoReviveBodyReady(chr)) {
			// Gone, or up already by some other means
			fojoReviveSendStage(chr, REVIVESTAGE_STOP, -1, -1);
			job->chr = NULL;
			continue;
		}

		job->timer60 += g_Vars.lvupdate60;

		if (job->timer60 >= TICKS(g_FojoRevive.time60)) {
			fojoReviveSendStage(chr, REVIVESTAGE_DONE, -1, -1);
			chrRevive(chr, g_FojoRevive.healthpct);
			sysLogPrintf(LOG_NOTE, "REVIVE: chr %d is up", chr->chrnum);
			job->chr = NULL;
		} else if (job->stage == REVIVESTAGE_START && job->timer60 >= TICKS(REVIVE_WORK_TICKS)) {
			job->stage = REVIVESTAGE_WORK;
			fojoReviveSendStage(chr, REVIVESTAGE_WORK, -1, -1);
		}
	}
}
