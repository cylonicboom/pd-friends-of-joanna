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
	s32 charges;      // each player's at the stage start; 0 = no charges, no limit
	s32 maxcharges;   // a player holds no more than this (0: charges)
	s32 costko;       // charges a knocked out body takes
	s32 costdead;     // charges a dead body takes
	s32 killspercharge; // enemy deaths, the team's, that give everyone a charge (0: none)
	s32 objcharges;   // charges everyone gets for each objective done
	s32 deathcharges; // charges everyone gets when a buddy or a team player dies
	s32 healthpct;    // of the buddy's full health on standing
	s32 time60;       // from the use to standing
	char start[96];
	char done[96];
	char empty[96];   // to the player alone, when they have too few charges
};

extern struct fojorevive g_FojoRevive;

// stages of a revive, as SVC_CHR_REVIVE carries them
#define REVIVESTAGE_START 0
#define REVIVESTAGE_WORK  1
#define REVIVESTAGE_DONE  2
#define REVIVESTAGE_STOP  3 // the body went before it was done
#define REVIVESTAGE_EMPTY 4 // too few charges: the empty line, to that player alone
#define REVIVESTAGE_CHARGES 5 // no stage: only a player's charges changed

void fojoReviveDefaults(struct fojorevive *revive);
void fojoTeamItemsToLoadout(void);
bool fojoReviveActive(void);
void fojoReviveTick(void);
bool fojoReviveTryUse(void);
void fojoReviveStage(struct chrdata *chr, s32 stage, s32 playernum);
void fojoReviveSetCharges(s32 playernum, s32 charges);
s32 fojoReviveHudCharges(s32 weaponnum, s32 *max);

#endif
