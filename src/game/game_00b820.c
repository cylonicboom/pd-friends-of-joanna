#include <ultra64.h>
#include "constants.h"
#include "game/cheats.h"
#include "game/chrai.h"
#include "game/game_00b820.h"
#include "game/playerreset.h"
#include "game/body.h"
#include "game/setuputils.h"
#include "bss.h"
#include "lib/memp.h"
#include "lib/rng.h"
#include "data.h"
#include "types.h"
#include "game/chrslots.h"

extern s32 g_TeamListSize;
extern s32 g_SquadronListSize;
#ifndef PLATFORM_N64
#include "net/net.h"
#endif

struct prop *g_DangerousProps[12];

void resetSomeStageThings(void)
{
	s32 i;

	for (i = 0; i < ARRAYCOUNT(g_DangerousProps); i++) {
		g_DangerousProps[i] = NULL;
	}

	g_StageFlags = 0;
#ifndef PLATFORM_N64
	g_NetCoopLocalStageFlags = 0; // netplay: a client's locally-set stage flags reset with the stage
#endif

	g_EnemyAccuracyScale = 1;
	g_PlayerDamageRxScale = 1;
	g_PlayerDamageTxScale = 1;
	g_AttackWalkDurationScale = 1;

	g_NumChrsSeenPlayerRecently2 = 0;
}

void stageAllocateBgChrs(void)
{
	bool modified;
	struct chrdata tmp;
	s32 i;

	g_BgChrs = NULL;
	g_BgChrnums = 0;
	g_NumBgChrs = 0;

	if (!g_StageSetup.ailists) {
		return;
	}

	// Count the number of background AI lists
	i = 0;

	while (g_StageSetup.ailists[i].list) {
		if (g_StageSetup.ailists[i].id >= 0x1000) {
			g_NumBgChrs++;
		}

		i++;
	}

	// Add one for cutscene
	g_NumBgChrs++;

	if (g_NumBgChrs > 0) {
		s32 count = 0;
		struct chrdata blankchr = {0};

		// Allocate BG chrs
		g_BgChrs = mempAlloc(ALIGN16(g_NumBgChrs * sizeof(struct chrdata)), MEMPOOL_STAGE);
		g_BgChrnums = mempAlloc(ALIGN16(g_NumBgChrs * sizeof(s16)), MEMPOOL_STAGE);

		// Initialise BG chrs
		i = 0;

		while (g_StageSetup.ailists[i].list) {
			if (g_StageSetup.ailists[i].id >= 0x1000) {
				g_BgChrs[count] = blankchr;

				if (g_StageSetup.ailists[i].id >= 0x1400) {
					g_BgChrs[count].chrnum = g_StageSetup.ailists[i].id - 0x460; // 4000+
					g_BgChrs[count].hidden2 |= CHRH2FLAG_TICKDURINGAUTOCUT;
				} else {
					g_BgChrs[count].chrnum = g_StageSetup.ailists[i].id - 0x60; // 4000+
				}

				g_BgChrs[count].ailist = g_StageSetup.ailists[i].list;
				g_BgChrs[count].aioffset = 0;
				g_BgChrs[count].aireturnlist = -1;
				g_BgChrs[count].actiontype = ACT_NULL;
				count++;
			}

			i++;
		}

		// The final BG chr is for cutscene use
		g_BgChrs[count] = blankchr;
		g_BgChrs[count].chrnum = 4900;
		g_BgChrs[count].ailist = NULL;
		g_BgChrs[count].aioffset = 0;
		g_BgChrs[count].aireturnlist = -1;
		g_BgChrs[count].actiontype = ACT_NULL;
		g_BgChrs[count].hidden2 |= CHRH2FLAG_TICKDURINGAUTOCUT;
		count++;

		// Sort them
		do {
			modified = false;

			for (i = 0; i < count - 1; i++) {
				if (g_BgChrs[i + 1].chrnum < g_BgChrs[i].chrnum) {
					tmp = g_BgChrs[i];
					g_BgChrs[i] = g_BgChrs[i + 1];
					g_BgChrs[i + 1] = tmp;

					modified = true;
				}
			}
		} while (modified);

		// Populate chr numbers
		for (i = 0; i < count; i++) {
			g_BgChrnums[i] = g_BgChrs[i].chrnum;
		}
	}

	g_TeamListSize = (MAX_CHRSPERTEAM + 1) * MAX_TEAMS;
	g_SquadronListSize = (MAX_CHRSPERSQUADRON + 1) * MAX_SQUADRONS;

#ifndef PLATFORM_N64
	// Vanilla's sizes are 264 and 272 entries, for every team and squadron
	// together, and the lists are filled with no check on the way. A stage
	// that makes chrs as it runs goes past that, so there is room here for
	// every chr slot: in each team's list, a chr can be in several, and once
	// in the squadrons'. Plus the index at the front and each list's end mark.
	{
		const s32 numslots = chrsGetNumSlots();
		const s32 teams = MAX_TEAMS * (numslots + 2);
		const s32 squadrons = numslots + 2 * MAX_SQUADRONS;

		if (teams > g_TeamListSize) {
			g_TeamListSize = teams;
		}

		if (squadrons > g_SquadronListSize) {
			g_SquadronListSize = squadrons;
		}
	}
#endif

	g_TeamList = mempAlloc(ALIGN16(g_TeamListSize * sizeof(s16)), MEMPOOL_STAGE);
	g_SquadronList = mempAlloc(ALIGN16(g_SquadronListSize * sizeof(s16)), MEMPOOL_STAGE);
}

/**
 * Preload the models an ailist will ask for.
 *
 * Has no callers anywhere in the tree and never has had. Kept, corrected,
 * because the aicmd work wants this shape back as a mod-aware preloader - at
 * which point it also has to consult the mod tier for opcodes at or above the
 * mod-local window, not just the vanilla AICMD_* constants below.
 *
 * It read cmd[0] as the opcode. Opcodes are 16-bit big-endian, so for every
 * opcode below 0x100 the high byte is zero: the AICMD_END test never matched
 * and no case ever fired. Harmless only because nothing calls it.
 */
void stageLoadAllAilistModels(void)
{
	u8 *cmd = g_StageSetup.ailists[0].list;
	s32 i = 0;
	u16 id;

	if (!cmd) {
		return;
	}

	do {
		while (true) {
			const s32 type = (cmd[0] << 8) + cmd[1];

			if (type == AICMD_END) {
				break;
			}

			switch (type) {
			case AICMD_DROPITEM:
				id = cmd[3] | (cmd[2] << 8);
				if (setupLoadModeldef(id));
				break;
			case AICMD_SPAWNCHRATPAD:
				bodyLoad(cmd[2]);
				if ((s8)cmd[3] >= 0 && bodyLoad((s8)cmd[3]));
				break;
			case AICMD_SPAWNCHRATCHR:
				bodyLoad(cmd[2]);
				if ((s8)cmd[3] >= 0 && bodyLoad((s8)cmd[3]));
				break;
			case AICMD_EQUIPWEAPON:
				setupLoadModeldef(cmd[3] | (cmd[2] << 8));
				if (modelmgrLoadProjectileModeldefs(cmd[4]));
				break;
			case AICMD_EQUIPHAT:
				setupLoadModeldef(cmd[3] | (cmd[2] << 8));
				break;
			}

			cmd += chraiGetCommandLength(cmd, 0);
		}

		i++;
		cmd = g_StageSetup.ailists[i].list;
	} while (cmd);
}

void func0f00c230(void)
{
	// empty
}
