#ifndef _IN_HEADLESS_H
#define _IN_HEADLESS_H

#include <PR/ultratypes.h>

// Wall-clock tick pacer for the blind dedicated server (g_NetDedicatedMode
// == 1). Normally the swap paces the main loop; with no window there is no
// swap, so without a pacer mainTick burns a core. Call once per mainTick.
//
// 60 matches the game's tick rate (g_NetTick advances at 60Hz). Lower makes
// the server lag its clients; higher burns CPU for nothing, since game logic
// is gated by diffframe60.
void headlessPace(s32 target_hz);

#endif
