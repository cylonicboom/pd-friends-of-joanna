#ifndef _IN_GAME_TMBUDDY_H
#define _IN_GAME_TMBUDDY_H
#include <ultra64.h>
#include "types.h"

// Perfect Buddy seats: which Team Missions roster operative (mod.h
// modOperativeAt) a PLAYERROLE_BUDDY seat plays.
s32 tmBuddyRollOperative(void);
s32 tmBuddySeatOperative(s32 seat);
void tmBuddySettleSeats(void);

#endif
