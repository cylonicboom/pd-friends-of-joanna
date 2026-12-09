#ifndef _IN_TPTRACE_H
#define _IN_TPTRACE_H
// TEMPORARY: the teleport trace. Logs where every player and buddy is while a
// teleport, a forced move or a respawn is going on. Not meant to stay.
#include <ultra64.h>
#include "types.h"

void tpTraceTick(void);
bool tpTraceOn(void);
void tpTraceOpen(const char *why);
void tpTraceLog(const char *fmt, ...);
void tpTraceSpot(const char *what, s32 ring, s32 i, struct coord *pos, s32 room, bool reachable, f32 ground, bool clear, struct prop *obstacle, bool floorok, bool taken);
void tpTraceDisk(const char *when);
extern s32 g_TpTraceDetail;

#endif
