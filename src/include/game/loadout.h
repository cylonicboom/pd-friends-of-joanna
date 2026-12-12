#ifndef IN_GAME_LOADOUT_H
#define IN_GAME_LOADOUT_H
#include <ultra64.h>
#include "data.h"
#include "types.h"

/**
 * Mission Loadout: in a Team Mission, each of the stage's items and gadgets
 * is held by one player on the operative's side, chosen before the mission.
 * Guns are not part of it and go to everyone as before.
 *
 * Port only.
 */

#define LOADOUT_MAX_ITEMS 8

struct loadout {
	s32 stagenum;   // the stage the items were read from, or -1
	s32 difficulty; // and the difficulty they were read for
	s32 numitems;
	s32 weaponnums[LOADOUT_MAX_ITEMS];
	s8 holders[LOADOUT_MAX_ITEMS]; // a seat, or -1 for whoever is the operative
};

extern struct loadout g_Loadout;

bool loadoutIsDealable(s32 weaponnum);
void loadoutRebuild(s32 stagenum, s32 difficulty);
s32 loadoutNumItems(void);
bool loadoutSeatCanHold(s32 seat);
s32 loadoutGetHolderSeat(s32 index);
void loadoutSetHolderSeat(s32 index, s32 seat);
bool loadoutPlayerGets(s32 weaponnum, s32 playernum);
bool loadoutPlayerGetsAmmo(s32 ammotype, s32 playernum);
void loadoutNetSet(s32 stagenum, s32 difficulty, s32 numitems, const u8 *weaponnums, const s8 *holders);

#endif
