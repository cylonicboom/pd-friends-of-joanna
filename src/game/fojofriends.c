#include <ultra64.h>
#include <stdio.h>
#include "constants.h"
#include "game/fojofriends.h"
#include "game/tmbuddy.h"
#include "game/bondgun.h"
#include "game/playermgr.h"
#include "game/hudtint.h"
#include "game/mainmenu.h"
#include "game/menugfx.h"
#include "bss.h"
#include "data.h"
#include "types.h"
#include "mod.h"
#include "lib/rng.h"
#include "game/mplayer/mplayer.h"
#include "game/propobj.h"
#include "game/gamefile.h"
#include "net/playlist.h"
#include "system.h"

/**
 * The friends of Jo are the Team Missions roster (modconfig Operative blocks,
 * mod.c): a friend number is a roster index. Her colour, name and wardrobe
 * are her block's. A colour is 0xrrggbbaa, alpha 0xb0 against the crosshair's
 * vanilla 0x28 -- a pastel at 0x28 washes out to nothing; 0x90-0xd0 is where
 * it should land. An operative with no colour (vanilla, as port4p's Joanna and
 * Velvet are) tints nothing and takes no glow.
 */

extern s32 g_TmHeadCount;

/**
 * Which friend a player is, from the operative they picked. The carousel's
 * options are the roster in order, so a slot below g_TmHeadCount is the
 * friend number. The last slot is the player's own combat sim head. That's a
 * guest, not a friend, and gets -1 like anything else unrecognised.
 */
s32 fojoFriendForMpIndex(s32 mpindex)
{
	s32 slot;

	if (mpindex < 0 || mpindex >= MAX_PLAYERS) {
		return -1;
	}

	if (g_TmHeadCount == 0) {
		tmInitHeadOptions();
	}

	slot = g_PlayerConfigsArray[mpindex].teamagentindex;

	if (slot < 0 || slot >= g_TmHeadCount || !modOperativeAt(slot)) {
		return -1;
	}

	return slot;
}

/**
 * Dress a buddy seat's chr as its operative. See fojoFriendIdentity.
 */
bool fojoBuddyIdentity(s32 seat, s32 *bodynum, s32 *headnum)
{
	return fojoFriendIdentity(tmBuddySeatOperative(seat), bodynum, headnum);
}

/**
 * What an operative looks like: the roster head, and her wardrobe's version
 * of the body given. Leaves both alone and answers false when there is no
 * such operative or her head is not loaded, so the caller keeps vanilla's.
 */
bool fojoFriendIdentity(s32 friendnum, s32 *bodynum, s32 *headnum)
{
	const struct modoperative *op = modOperativeAt(friendnum);
	s32 head;

	if (!op) {
		return false;
	}

	head = mpGetHeadId(op->mpheadnum);

	if (head < 0) {
		return false;
	}

	*headnum = head;
	*bodynum = fojoFriendWardrobeBody(friendnum, *bodynum);

	return true;
}

static s32 fojoFriendWeaponByName(const char *name, const char *who)
{
	s32 mpweapon;

	if (!name[0]) {
		return WEAPON_NONE;
	}

	mpweapon = playlistLookupMpWeapon(name);

	if (mpweapon <= MPWEAPON_NONE || mpweapon >= NUM_MPWEAPONS) {
		sysLogPrintf(LOG_WARNING, "operative %s: no weapon called '%s'", who, name);
		return WEAPON_NONE;
	}

	return g_MpWeapons[mpweapon].weaponnum;
}

/**
 * Whether an operative's `flag` is set in this machine's save. The guns are
 * the host's to deal (it spawns the chrs), so it is the host's save that
 * decides what she carries; a dedicated host's save has the flags its record
 * kept (netTeamApplySaveFlags).
 */
static bool fojoFriendFlagged(const struct modoperative *op)
{
	const s32 flag = gamefileFlagByName(op->flag);

	return flag >= 0 && gamefileHasFlag(flag);
}

/**
 * Hand a buddy seat's chr her operative's guns. See fojoFriendArm. AI buddies
 * carry their operative's guns; people take theirs from the setup file.
 */
bool fojoBuddyArm(s32 seat, struct chrdata *chr)
{
	return fojoFriendArm(tmBuddySeatOperative(seat), chr);
}

/**
 * Hand a chr an operative's guns: the Operative block's weapon in the right
 * hand and offhand in the left, or flagweapon / flagoffhand while her `flag`
 * is set. Answers false, and gives nothing, when there is no such operative
 * or she names no weapon, so the caller gives vanilla's.
 */
bool fojoFriendArm(s32 friendnum, struct chrdata *chr)
{
	const struct modoperative *op = modOperativeAt(friendnum);
	s32 right;
	s32 left;

	if (!op) {
		return false;
	}

	if (fojoFriendFlagged(op)) {
		right = fojoFriendWeaponByName(op->flagweapon[0] ? op->flagweapon : op->weapon, op->shortname);
		left = fojoFriendWeaponByName(op->flagoffhand[0] ? op->flagoffhand : op->offhand, op->shortname);
	} else {
		right = fojoFriendWeaponByName(op->weapon, op->shortname);
		left = fojoFriendWeaponByName(op->offhand, op->shortname);
	}

	if (right == WEAPON_NONE) {
		return false;
	}

	chrGiveWeaponWithAutoModel(chr, right, 0);

	if (left != WEAPON_NONE) {
		chrGiveWeaponWithAutoModel(chr, left, OBJFLAG_WEAPON_LEFTHANDED);
	}

	return true;
}

/**
 * A Perfect Buddy brings rounds for the room. For every buddy seat whose
 * operative's block gives an `ammo` count, the current player's reserve of
 * her weapon's ammo is raised to that count: never lowered, and two of the
 * same operative do not stack. Called at the end of both loadouts (the stage
 * start's in playerReset and a new life's in playerStartNewLife), so it is
 * there after a respawn too. The seats are settled at accept, so this is
 * known before the buddies have spawned.
 *
 * Nothing for the anti (the loadout is not theirs either), in the CI (no
 * buddies spawn there), or under a buddy cheat (the cheat's buddy spawns in
 * the operative's place).
 */
void fojoBuddyAmmoToLoadout(void)
{
	if (!g_MissionConfig.isteam
			|| !aiBuddiesActive()
			|| g_Vars.stagenum == STAGE_CITRAINING
			|| g_Vars.antiplayers[g_Vars.currentplayernum]
			|| (g_CheatsActiveBank0 & (
					1 << CHEAT_PUGILIST
					| 1 << CHEAT_HOTSHOT
					| 1 << CHEAT_HITANDRUN
					| 1 << CHEAT_ALIEN))) {
		return;
	}

	for (s32 i = 0; i < g_Vars.numaibuddies && i < ARRAYCOUNT(g_Vars.aibuddies); i++) {
		const struct modoperative *op = modOperativeAt(tmBuddySeatOperative(playermgrBuddySeatAt(i)));
		s32 weaponnum;
		s32 ammotype;

		if (!op || op->ammo <= 0) {
			continue;
		}

		weaponnum = fojoFriendWeaponByName(op->weapon, op->shortname);

		if (weaponnum == WEAPON_NONE) {
			continue;
		}

		ammotype = bgunGetAmmoTypeForWeapon(weaponnum, FUNC_PRIMARY);

		if (ammotype <= 0 || ammotype >= ARRAYCOUNT(g_Vars.currentplayer->ammoheldarr)) {
			continue;
		}

		if (g_Vars.currentplayer->ammoheldarr[ammotype] < op->ammo) {
			bgunSetAmmoQuantity(ammotype, op->ammo);
		}
	}
}

/**
 * A friend's wardrobe: the bodies she wears in place of Joanna's, registered
 * by a mod under "<wardrobe>_<outfit>" - body_mikado_combat, body_mikado_snow.
 * No wardrobe means she wears the vanilla body. The outfit words are the
 * vanilla Joanna rows the stage asks for, so a friend with a wardrobe needs
 * one body per word she covers and the rest fall through to Joanna's.
 */
static const struct {
	u16 bodynum;
	const char *outfit;
} g_FojoOutfitWords[] = {
	{ BODY_DARK_COMBAT,     "combat"     },
	{ BODY_DARK_FROCK,      "frock"      },
	{ BODY_DARK_LEATHER,    "leather"    },
	{ BODY_DARK_NEGOTIATOR, "negotiator" },
	{ BODY_DARK_RIPPED,     "ripped"     },
	{ BODY_DARKSNOW,        "snow"       },
	{ BODY_DARK_AF1,        "af1"        },
};

/**
 * The body a friend spawns in for the outfit the stage chose. Answers the
 * vanilla bodynum unchanged when the friend has no wardrobe, the outfit has no
 * word, or the mod set did not register that body (no jpn rom, say) - so a
 * missing body degrades to Joanna's and never to nothing.
 */
s32 fojoFriendWardrobeBody(s32 friendnum, s32 bodynum)
{
	char name[64];
	s32 i;
	s32 found;

	const struct modoperative *op = modOperativeAt(friendnum);

	if (!op || !op->wardrobe[0]) {
		return bodynum;
	}

	for (i = 0; i < ARRAYCOUNT(g_FojoOutfitWords); i++) {
		if (g_FojoOutfitWords[i].bodynum == bodynum) {
			snprintf(name, sizeof(name), "%s_%s", op->wardrobe, g_FojoOutfitWords[i].outfit);
			found = modLookupBodynumByName(name);
			return found >= 0 ? found : bodynum;
		}
	}

	return bodynum;
}

/**
 * A friend's colour is forced on their player's hud, crosshair included.
 * Guests, and everyone in the combat simulator, keep the crosshair they chose.
 */
static u32 fojoFriendsHudTint(s32 mpindex)
{
	s32 friendnum;

	if (g_Vars.normmplayerisrunning) {
		return 0;
	}

	friendnum = fojoFriendForMpIndex(mpindex);

	const struct modoperative *op = modOperativeAt(friendnum);

	return op ? op->colour : 0;
}

/**
 * The slow stars' glows split between the friends by share of deaths:
 * every loaded profile's lifetime deaths, credited to the friend it plays.
 * A profile playing a guest counts for nobody.
 */
static void fojoFriendsGlowShare(struct menubgglowshare *share)
{
	static u32 colours[MENUBG_MAX_GLOWS];
	s32 glowfor[NUM_TM_HEADS];
	const s32 count = modOperativeCount();
	s32 i;

	share->count = 0;

	// only the coloured get a glow; the cap is the menu's, not the roster's
	for (i = 0; i < count && i < NUM_TM_HEADS; i++) {
		const struct modoperative *op = modOperativeAt(i);

		glowfor[i] = -1;

		if (op->colour == 0 || share->count >= MENUBG_MAX_GLOWS) {
			continue;
		}

		glowfor[i] = share->count;
		colours[share->count] = op->colour;
		share->colour[share->count] = &colours[share->count];
		share->weight[share->count] = 0;
		share->label[share->count] = op->shortname;
		share->count++;
	}

	for (i = 0; i < MAX_PLAYERS; i++) {
		s32 friendnum;

		if (g_PlayerConfigsArray[i].fileguid.fileid == 0) {
			continue;
		}

		friendnum = fojoFriendForMpIndex(i);

		if (friendnum >= 0 && friendnum < count && glowfor[friendnum] >= 0) {
			share->weight[glowfor[friendnum]] += g_PlayerConfigsArray[i].deaths;
		}
	}
}

void fojoFriendsInit(void)
{
	g_HudTintFn = fojoFriendsHudTint;
	g_MenuBgGlowShareFn = fojoFriendsGlowShare;
}

/**
 * Whether an AI chr wearing this head keeps the trigger down on this gun: an
 * operative whose block names it as her rapidfire (or her flagrapidfire, while
 * her flag is set). Vanilla fires the magnum
 * and the shotgun one shot at a time, and lets only Jonathan and Chris T off
 * for the magnum; this is the same exception, by head, from the roster.
 * Asked when an attack starts, not per shot.
 */
bool fojoHeadRapidFires(s32 headnum, s32 weaponnum)
{
	const s32 count = modOperativeCount();

	for (s32 i = 0; i < count; i++) {
		const struct modoperative *op = modOperativeAt(i);
		s32 mpweapon;

		if (!op || mpGetHeadId(op->mpheadnum) != headnum) {
			continue;
		}

		if (op->rapidfire[0]) {
			mpweapon = playlistLookupMpWeapon(op->rapidfire);

			if (mpweapon > MPWEAPON_NONE && mpweapon < NUM_MPWEAPONS
					&& g_MpWeapons[mpweapon].weaponnum == weaponnum) {
				return true;
			}
		}

		// while her flag is set, flagrapidfire is one more
		if (op->flagrapidfire[0] && fojoFriendFlagged(op)) {
			mpweapon = playlistLookupMpWeapon(op->flagrapidfire);

			if (mpweapon > MPWEAPON_NONE && mpweapon < NUM_MPWEAPONS
					&& g_MpWeapons[mpweapon].weaponnum == weaponnum) {
				return true;
			}
		}
	}

	return false;
}
