#ifndef _IN_GAME_FOJOFRIENDS_H
#define _IN_GAME_FOJOFRIENDS_H
#include <ultra64.h>
#include "data.h"
#include "types.h"

// A friend number is a Team Missions roster index (mod.h modOperativeAt).
s32 fojoFriendForMpIndex(s32 mpindex);
s32 fojoFriendWardrobeBody(s32 friendnum, s32 bodynum);
void fojoFriendsInit(void);
bool fojoFriendIdentity(s32 friendnum, s32 *bodynum, s32 *headnum);
bool fojoFriendArm(s32 friendnum, struct chrdata *chr);
bool fojoBuddyIdentity(s32 seat, s32 *bodynum, s32 *headnum);
bool fojoBuddyArm(s32 seat, struct chrdata *chr);
void fojoBuddyAmmoToLoadout(void);
bool fojoHeadRapidFires(s32 headnum, s32 weaponnum);

#endif
