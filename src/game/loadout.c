#include <ultra64.h>
#include "constants.h"
#include "game/file.h"
#include "game/loadout.h"
#include "game/setup.h"
#include "game/stagetable.h"
#include "bss.h"
#include "data.h"
#include "types.h"

#ifndef PLATFORM_N64

#include "system.h"

extern s32 g_NetMode;

struct loadout g_Loadout = { -1, 0, 0 };

/**
 * Whether a weapon number is an item or gadget that the loadout deals out.
 * The weapon numbers already fall that way: everything up to the Psychosis
 * Gun is a gun (the laser, grenades, the N-Bomb and the three mines among
 * them, and Combat Boost), and everything from Night Vision on is an item.
 */
bool loadoutIsDealable(s32 weaponnum)
{
	return weaponnum >= WEAPON_NIGHTVISION && weaponnum < WEAPON_MPLOCATION00;
}

static void loadoutAddItem(s32 weaponnum)
{
	s32 i;

	if (!loadoutIsDealable(weaponnum)) {
		return;
	}

	for (i = 0; i < g_Loadout.numitems; i++) {
		if (g_Loadout.weaponnums[i] == weaponnum) {
			return;
		}
	}

	if (g_Loadout.numitems >= LOADOUT_MAX_ITEMS) {
		sysLogPrintf(LOG_WARNING, "loadout: stage 0x%02x has more than %d items; weapon 0x%02x has no row and goes to the operative",
				g_Loadout.stagenum, LOADOUT_MAX_ITEMS, weaponnum);
		return;
	}

	g_Loadout.weaponnums[g_Loadout.numitems] = weaponnum;
	g_Loadout.holders[g_Loadout.numitems] = -1;
	g_Loadout.numitems++;
}

/**
 * Read the items a stage starts its players with, for a difficulty. Does
 * nothing when it already holds that stage and difficulty, so it can be
 * asked often. A new stage starts with the operative holding everything; a
 * new difficulty on the same stage keeps the holder of every item that is
 * still there.
 *
 * The stage is not loaded: its setup file is read into a block of its own,
 * the intro list is walked and the block is freed. This is what
 * setupLoadBriefing does for the briefing, but not into the menu's model
 * memory, because this runs with the hub's menus up.
 */
void loadoutRebuild(s32 stagenum, s32 difficulty)
{
	s32 stageindex;
	s32 filenum;
	u32 size;
	u8 *buffer;
	struct stagesetup *setup;
	s32 *cmd;
	struct loadout old;
	s32 i;
	s32 j;

	if (g_Loadout.stagenum == stagenum && g_Loadout.difficulty == difficulty) {
		return;
	}

	// a net client's list and holders are the host's (loadoutNetSet): its own
	// setup file can differ from the host's, and two lists would deal the
	// players different things on different machines
	if (g_NetMode == NETMODE_CLIENT) {
		return;
	}

	old = g_Loadout;
	g_Loadout.stagenum = stagenum;
	g_Loadout.difficulty = difficulty;
	g_Loadout.numitems = 0;

	if (stagenum <= 0 || stagenum >= STAGE_TITLE) {
		return;
	}

	stageindex = stageGetIndex(stagenum);

	if (stageindex < 0) {
		return;
	}

	filenum = g_Stages[stageindex].setupfileid;
	size = fileGetInflatedSize(filenum, LOADTYPE_SETUP);

	if (size == 0) {
		return;
	}

	// room for the file to grow as it is converted, as fileLoadToNew leaves
	size = ((size + 0x20) & 0xfffffff0) + 0x8000;
	buffer = sysMemAlloc(size);

	if (!buffer) {
		return;
	}

	g_LoadType = LOADTYPE_SETUP;
	fileLoadToAddr(filenum, FILELOADMETHOD_DEFAULT, buffer, size);

	setup = (struct stagesetup *) buffer;

	if (setup->intro) {
		cmd = (s32 *) ((uintptr_t) setup + (uintptr_t) setup->intro);

		while (*cmd != INTROCMD_END) {
			s32 len = setupIntroCmdLength(*cmd);

			if (len == 0) {
				break; // not a command this build knows: stop, do not guess
			}

			if (*cmd == INTROCMD_WEAPON && cmd[3] == 0) {
				loadoutAddItem(cmd[1]);
			} else if (*cmd == INTROCMD_WEAPONFROM && difficulty >= cmd[3]) {
				loadoutAddItem(cmd[1]);
			}

			cmd += len;
		}
	}

	sysMemFree(buffer);

	if (old.stagenum == stagenum) {
		for (i = 0; i < g_Loadout.numitems; i++) {
			for (j = 0; j < old.numitems; j++) {
				if (old.weaponnums[j] == g_Loadout.weaponnums[i]) {
					g_Loadout.holders[i] = old.holders[j];
					break;
				}
			}
		}
	}
}

s32 loadoutNumItems(void)
{
	return g_Loadout.numitems;
}

/**
 * Whether a seat can be picked to hold an item: the operative or a human
 * co-operative. Counter-operatives and Perfect Buddies cannot.
 */
bool loadoutSeatCanHold(s32 seat)
{
	if (seat < 0 || seat >= MAX_LOCAL_PLAYERS) {
		return false;
	}

	return g_Vars.playerroles[seat] == PLAYERROLE_BOND
		|| g_Vars.playerroles[seat] == PLAYERROLE_COOP;
}

static s32 loadoutOperativeSeat(void)
{
	s32 seat;

	for (seat = 0; seat < MAX_LOCAL_PLAYERS; seat++) {
		if (g_Vars.playerroles[seat] == PLAYERROLE_BOND) {
			return seat;
		}
	}

	return 0;
}

/**
 * The seat that holds an item, for the menu. An item nobody was picked for,
 * or whose holder has since left or changed sides, is the operative's.
 */
s32 loadoutGetHolderSeat(s32 index)
{
	if (index < 0 || index >= g_Loadout.numitems) {
		return loadoutOperativeSeat();
	}

	if (!loadoutSeatCanHold(g_Loadout.holders[index])) {
		return loadoutOperativeSeat();
	}

	return g_Loadout.holders[index];
}

void loadoutSetHolderSeat(s32 index, s32 seat)
{
	if (index < 0 || index >= g_Loadout.numitems) {
		return;
	}

	// the operative is stored as "whoever is the operative", so the item
	// follows the role if the roles are dealt again
	if (!loadoutSeatCanHold(seat) || g_Vars.playerroles[seat] == PLAYERROLE_BOND) {
		seat = -1;
	}

	g_Loadout.holders[index] = seat;
}

/**
 * A net client: take the host's items and holders as they came with the
 * stage start. A holder is a seat, which under net is the player number, or
 * -1 for whoever is the operative.
 */
void loadoutNetSet(s32 stagenum, s32 difficulty, s32 numitems, const u8 *weaponnums, const s8 *holders)
{
	s32 i;

	g_Loadout.stagenum = stagenum;
	g_Loadout.difficulty = difficulty;
	g_Loadout.numitems = 0;

	for (i = 0; i < numitems && g_Loadout.numitems < LOADOUT_MAX_ITEMS; i++) {
		if (!loadoutIsDealable(weaponnums[i])) {
			continue;
		}

		g_Loadout.weaponnums[g_Loadout.numitems] = weaponnums[i];
		g_Loadout.holders[g_Loadout.numitems] = (holders[i] >= 0 && holders[i] < MAX_PLAYERS) ? holders[i] : -1;
		g_Loadout.numitems++;
	}
}

/**
 * Whether a player is given an intro weapon as the stage starts or as they
 * start a new life. Guns, and everything outside a Team Mission, are given
 * as they always were. A Team Mission's items go to their holder alone.
 *
 * Asked while the stage is loading, so it goes by the players that exist
 * and not by the menu's roles. A holder who is not there, or is a
 * counter-operative, loses the item to the operative.
 *
 * In a net game the table is the host's on every machine: the host reads
 * the stage and keeps the holders (netTeamLoadoutSync), and they ride the
 * stage start to the clients (loadoutNetSet). A seat is the player number
 * there.
 */
bool loadoutPlayerGets(s32 weaponnum, s32 playernum)
{
	s32 holder = -1;
	s32 i;

	if (!g_MissionConfig.isteam || !loadoutIsDealable(weaponnum)) {
		return true;
	}

	if (g_Loadout.stagenum == g_Vars.stagenum) {
		for (i = 0; i < g_Loadout.numitems; i++) {
			if (g_Loadout.weaponnums[i] == weaponnum) {
				holder = g_Loadout.holders[i];
				break;
			}
		}
	}

	if (holder < 0 || holder >= MAX_PLAYERS
			|| !g_Vars.players[holder]
			|| g_Vars.antiplayers[holder]) {
		holder = g_Vars.bondplayernum;
	}

	if (g_NetMode != NETMODE_NONE && playernum == holder) {
		// one line per item per life, on every machine: the same line on each
		// is the deal having crossed the wire
		sysLogPrintf(LOG_NOTE, "loadout: item 0x%02x goes to player %d", weaponnum, playernum);
	}

	return playernum == holder;
}

static bool loadoutWeaponUsesAmmo(s32 weaponnum, s32 ammotype)
{
	struct weapon *weapon = g_Weapons[weaponnum];
	s32 i;

	if (!weapon) {
		return false;
	}

	for (i = 0; i < ARRAYCOUNT(weapon->ammos); i++) {
		if (weapon->ammos[i] && weapon->ammos[i]->type == ammotype) {
			return true;
		}
	}

	return false;
}

/**
 * Whether a player is given intro ammo. Ammo that only items use goes where
 * the item goes, so the players without the item do not hold its ammo: a
 * stage's scripts can tell who has a thing by its ammo (Chicago's tracer
 * bug). Ammo any gun uses goes to everyone as before.
 */
bool loadoutPlayerGetsAmmo(s32 ammotype, s32 playernum)
{
	s32 weaponnum;

	if (!g_MissionConfig.isteam) {
		return true;
	}

	for (weaponnum = WEAPON_UNARMED; weaponnum < WEAPON_NIGHTVISION; weaponnum++) {
		if (loadoutWeaponUsesAmmo(weaponnum, ammotype)) {
			return true;
		}
	}

	// items can share ammo (the tracer bug and the comms rider do), so the
	// one this stage has decides
	if (g_Loadout.stagenum == g_Vars.stagenum) {
		s32 i;

		for (i = 0; i < g_Loadout.numitems; i++) {
			if (loadoutWeaponUsesAmmo(g_Loadout.weaponnums[i], ammotype)) {
				return loadoutPlayerGets(g_Loadout.weaponnums[i], playernum);
			}
		}
	}

	for (weaponnum = WEAPON_NIGHTVISION; weaponnum <= WEAPON_ROCKET; weaponnum++) {
		if (loadoutWeaponUsesAmmo(weaponnum, ammotype)) {
			return loadoutPlayerGets(weaponnum, playernum);
		}
	}

	return true;
}

#endif
