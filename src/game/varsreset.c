#include <string.h>
#include <ultra64.h>
#include "constants.h"
#include "game/prop.h"
#include "bss.h"
#include "lib/memp.h"
#include "lib/vars.h"
#include "data.h"
#include "types.h"

void varsResetRoomProps(void);

void varsReset(void)
{
	s32 i;

	g_Vars.props = mempAlloc(ALIGN64(g_Vars.maxprops * sizeof(struct prop)), MEMPOOL_STAGE);
	g_Vars.onscreenprops = mempAlloc(ALIGN64(MAX_ONSCREENPROPS * sizeof(void *)), MEMPOOL_STAGE);

#ifndef PLATFORM_N64
	// The stage pool reuses the same arena every load, so virgin (never
	// propAllocate'd) slots hold the PREVIOUS stage's prop bytes - stale
	// syncid + type + obj pointers. The netplay walkers that scan the pool by
	// index (netEndFrame's co-op NPC/obj round-robins, prop-reconcile, the
	// JIP snapshot) trust `syncid != 0` as "live prop", so zero the pool.
	// Also closes the vanilla uninitialised freelist-tail @bug below.
	memset(g_Vars.props, 0, g_Vars.maxprops * sizeof(struct prop));
#endif

	g_AutoAimScale = 1;

	g_Vars.activeprops = g_Vars.activepropstail = NULL;
	g_Vars.pausedprops = NULL;

	g_Vars.numonscreenprops = 0;
	g_Vars.onscreenprops[0] = NULL;
	g_Vars.endonscreenprops = g_Vars.onscreenprops;

	g_Vars.freeprops = g_Vars.props;

	// @bug: The tail of the freeprops list will have an uninitialised next pointer.
	// This will likely crash the game if too many props get allocated,
	// but there is no known way to exhaust the free props list.
	for (i = 0; i < g_Vars.maxprops - 1; i++) {
		g_Vars.props[i].next = &g_Vars.props[i + 1];
	}

	varsResetRoomProps();

	if (g_Vars.normmplayerisrunning) {
		g_Vars.numpropstates = 4;
	} else {
		g_Vars.numpropstates = 7;
	}

	g_Vars.allocstateindex = 0;
	g_Vars.runstateindex = 0;
	g_Vars.alwaystick = 0;
	g_Vars.updateframe = 0xfffe;
	g_Vars.prevupdateframe = 0xffff;

	for (i = 0; i < ARRAYCOUNT(g_Vars.propstates); i++) {
		g_Vars.propstates[i].propcount = 0;
		g_Vars.propstates[i].chrpropcount = 0;
		g_Vars.propstates[i].updatetime = 0;
		g_Vars.propstates[i].chrupdatetime = 0;
		g_Vars.propstates[i].slotupdate240 = 0;
		g_Vars.propstates[i].slotupdate60error = 2;
	}
}

#ifndef PLATFORM_N64
s32 g_NumRoomPropListChunks = MAX_ROOMPROPLISTCHUNKS;
#endif

void varsResetRoomProps(void)
{
	s32 i;
	s32 j;
	s32 numchunks = MAX_ROOMPROPLISTCHUNKS;

#ifndef PLATFORM_N64
	// A room with any prop in it holds at least one chunk, and vanilla has
	// 256 of them for the whole stage. A stage with more props than that
	// spread one to a room (pad_objects on a terrain stage) runs out, and a
	// prop that cannot be listed in its room is never drawn or collided with.
	// Two per prop covers every prop alone in its room and straddling a
	// second. setupLoadFiles has set maxprops by now.
	if (g_Vars.maxprops * 2 > numchunks) {
		numchunks = g_Vars.maxprops * 2;
	}

	// a chunk's index is kept in an s16
	if (numchunks > 32767) {
		numchunks = 32767;
	}

	g_NumRoomPropListChunks = numchunks;
#endif

	g_RoomPropListChunkIndexes = mempAlloc(ALIGN16(g_Vars.roomcount * sizeof(s16)), MEMPOOL_STAGE);
	g_RoomPropListChunks = mempAlloc(ALIGN16(numchunks * sizeof(struct roomproplistchunk)), MEMPOOL_STAGE);

	for (i = 0; i < g_Vars.roomcount; i++) {
		g_RoomPropListChunkIndexes[i] = -1;
	}

	for (i = 0; i < numchunks; i++) {
		g_RoomPropListChunks[i].propnums[0] = -2;

		for (j = 1; j < ARRAYCOUNT(g_RoomPropListChunks[i].propnums); j++) {
			g_RoomPropListChunks[i].propnums[j] = -1;
		}
	}
}
