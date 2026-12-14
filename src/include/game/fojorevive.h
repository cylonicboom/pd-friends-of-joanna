#ifndef _IN_GAME_FOJOREVIVE_H
#define _IN_GAME_FOJOREVIVE_H
#include <ultra64.h>
#include "data.h"
#include "types.h"

/**
 * A revive item: held and used on a fallen buddy's body, it brings the buddy
 * back up after a while, the way the autosurgeon works on the hoverbed in
 * the vanilla escape. Set by a mod (modconfig Revive block); weaponnum 0
 * means no mod set one and nothing here runs.
 */
struct fojorevive {
	s32 weaponnum;
	s32 uses;      // per player before the item is used up; 0 = no limit
	s32 healthpct; // of the buddy's full health when she stands
	s32 time60;    // from the use to standing
	char start[96];
	char done[96];
};

extern struct fojorevive g_FojoRevive;

// stages of a revive, as SVC_CHR_REVIVE carries them
#define REVIVESTAGE_START 0
#define REVIVESTAGE_WORK  1
#define REVIVESTAGE_DONE  2
#define REVIVESTAGE_STOP  3 // the body went before it was done

void fojoReviveDefaults(struct fojorevive *revive);
void fojoTeamItemsToLoadout(void);
bool fojoReviveActive(void);
void fojoReviveTick(void);
bool fojoReviveTryUse(void);
void fojoReviveStage(struct chrdata *chr, s32 stage);
void fojoReviveTakeItem(s32 weaponnum);
void fojoReviveResetUses(s32 playernum);

#endif
