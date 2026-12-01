//
// setupfojoterrain: fojo-test-area on the mkterrain hill. A spawn,
// something baked into the terrain on every pad the scatter made, and ten
// mother guards who each make a new character every ten seconds.
// tools/mkterrain writes the pads file: pad 0 at the sidecar's spawn
// position, then the scatter's pads from 1 on, however many the sidecar's
// "scatter" block gives.
//

#include "stagesetup.h"

// AI lists
#define AILIST_MOTHER_ALLY  0x0401
#define AILIST_MOTHER_ENEMY 0x0402
#define AILIST_INIT_ALLY    0x0403
#define AILIST_INIT_ENEMY   0x0404

// How long a mother waits between one clone and the next: ten seconds.
#define MOTHER_WAIT 600

// The mothers stand on waypoints' pads, so what they make can walk away
// from them. The pad numbers are tools/mkterrain's for this heightmap and
// sidecar: change either and these want choosing again. The allies' are
// 40 to 65 m from the spawn, the enemies' 200 to 290 m.
#define PAD_MOTHER_ALLY_1  634
#define PAD_MOTHER_ALLY_2  713
#define PAD_MOTHER_ALLY_3  629
#define PAD_MOTHER_ALLY_4  549
#define PAD_MOTHER_ALLY_5  554
#define PAD_MOTHER_ENEMY_1 729
#define PAD_MOTHER_ENEMY_2 1035
#define PAD_MOTHER_ENEMY_3 697
#define PAD_MOTHER_ENEMY_4 301
#define PAD_MOTHER_ENEMY_5 323

// A mother guard: never seen, never hurt, on nobody's side. Her list hides
// her, not SPAWNFLAG_HIDDEN: a chr that starts hidden never runs its list
// at all, so it could never set CHRCFLAG_NEVERSLEEP to keep itself going.
#define mother(chrnum, pad, body, ailist) \
	chr(SPAWNFLAG_INVINCIBLE, chrnum, pad, body, HEAD_RANDOM, ailist, -1, -1, 1000, 100, 0, 0, TEAM_NONCOMBAT, SQUADRON_00, -1, 0, 0, 0, 0, 0)

extern s32 intro[];
extern u32 props[];
extern struct path paths[];
extern struct ailist ailists[];

struct stagesetup setup = {
	NULL,
	NULL,
	NULL,
	intro,
	props,
	paths,
	ailists,
	NULL,
};

s32 intro[] = {
	spawn(0)
	intro_weapon(0x00000002, 0xffffffff)
	ammo(AMMOTYPE_PISTOL, 100)
	outfit(OUTFIT_DEFAULT)
	// Three kinds of thing share the scatter's pads, all baked into the
	// ground: towers as boxes, and a car and a saucer as mounds in their
	// own shape.

	// half the pads: towers, 2 m to 50 m a side and up to 200 m tall
	pad_object_sizes(1, 200, 5000, 200, 5000, 200, 20000)
	pad_objects_baked
	pad_objects_share(50)
	pad_objects(MODEL_BORG_CRATE, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, OBJFLAG3_PUSHABLE | OBJFLAG3_GRABBABLE)

	// three in ten: hovercars, 8 to 25 m wide, 20 to 60 m long, 4 to 15 m tall
	pad_object_sizes(2, 800, 2500, 2000, 6000, 400, 1500)
	pad_objects_baked_shape
	pad_objects_share(30)
	pad_objects(MODEL_DD_HOVCAR, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, 0)

	// the rest: saucers, 30 to 50 m across and 3 to 12 m tall
	pad_object_sizes(3, 3000, 5000, 3000, 5000, 300, 1200)
	pad_objects_baked_shape
	pad_objects(MODEL_ELVIS_SAUCER, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, 0)

	// Once all that is baked, each scatter pad is on top of what it made.
	// A crate on every one, to show where they are.
	pad_objects(MODEL_BORG_CRATE, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, 0)

	// The open pads are the waypoints that can still be walked to. To see
	// some of them, put crates on a few. They will be standing on routes.
	//pad_objects_on(PADSET_OPEN)
	//pad_objects_share(3)
	//pad_objects(MODEL_BORG_CRATE, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, 0)
	endintro
};

u32 props[] = {
	mother(0x10, PAD_MOTHER_ALLY_1, BODY_DARK_COMBAT, AILIST_MOTHER_ALLY)
	mother(0x11, PAD_MOTHER_ALLY_2, BODY_DARK_COMBAT, AILIST_MOTHER_ALLY)
	mother(0x12, PAD_MOTHER_ALLY_3, BODY_DARK_COMBAT, AILIST_MOTHER_ALLY)
	mother(0x13, PAD_MOTHER_ALLY_4, BODY_DARK_COMBAT, AILIST_MOTHER_ALLY)
	mother(0x14, PAD_MOTHER_ALLY_5, BODY_DARK_COMBAT, AILIST_MOTHER_ALLY)
	mother(0x15, PAD_MOTHER_ENEMY_1, BODY_DD_GUARD, AILIST_MOTHER_ENEMY)
	mother(0x16, PAD_MOTHER_ENEMY_2, BODY_DD_GUARD, AILIST_MOTHER_ENEMY)
	mother(0x17, PAD_MOTHER_ENEMY_3, BODY_DD_GUARD, AILIST_MOTHER_ENEMY)
	mother(0x18, PAD_MOTHER_ENEMY_4, BODY_DD_GUARD, AILIST_MOTHER_ENEMY)
	mother(0x19, PAD_MOTHER_ENEMY_5, BODY_DD_GUARD, AILIST_MOTHER_ENEMY)
	endprops
};

// A mother stays hidden and makes a clone where she stands every ten
// seconds for as long as the stage runs. When there is no chr slot free
// the clone is not made, and she tries again ten seconds on.
u8 func0401_mother_ally[] = {
	set_self_chrflag(CHRCFLAG_HIDDEN)
	set_self_chrflag(CHRCFLAG_NEVERSLEEP)
	set_self_chrflag(CHRCFLAG_INVINCIBLE)

	label(0x03)
	restart_timer

	beginloop(0x04)
		if_timer_gt(MOTHER_WAIT, /*goto*/ 0x06)
	endloop(0x04)

	label(0x06)
	try_spawn_chr_at_chr(BODY_DARK_COMBAT, HEAD_RANDOM, CHR_SELF, AILIST_INIT_ALLY, SPAWNFLAG_ALLOWONSCREEN, /*goto*/ 0x08)
	label(0x08)
	goto_first(0x03)

	endlist
};

u8 func0402_mother_enemy[] = {
	set_self_chrflag(CHRCFLAG_HIDDEN)
	set_self_chrflag(CHRCFLAG_NEVERSLEEP)
	set_self_chrflag(CHRCFLAG_INVINCIBLE)

	label(0x03)
	restart_timer

	beginloop(0x04)
		if_timer_gt(MOTHER_WAIT, /*goto*/ 0x06)
	endloop(0x04)

	label(0x06)
	try_spawn_chr_at_chr(BODY_DD_GUARD, HEAD_RANDOM, CHR_SELF, AILIST_INIT_ENEMY, SPAWNFLAG_ALLOWONSCREEN, /*goto*/ 0x08)
	label(0x08)
	goto_first(0x03)

	endlist
};

u8 func0403_init_ally[] = {
	set_chr_team(CHR_SELF, TEAM_ALLY)
	set_squadron(SQUADRON_01)
	set_self_flag_bankx(CHRFLAG0_SKIPSAFETYCHECKS, BANK_0)
	set_self_flag_bankx(CHRFLAG0_AIVSAI, BANK_0)
	try_equip_weapon(MODEL_CHRFALCON2, WEAPON_FALCON2, 0x00000000, /*goto*/ 0x08)
	label(0x08)
	rebuild_teams
	rebuild_squadrons
	set_returnlist(CHR_SELF, GAILIST_CHOOSE_TARGET)
	set_ailist(CHR_SELF, GAILIST_CHOOSE_TARGET)
	endlist
};

u8 func0404_init_enemy[] = {
	set_chr_team(CHR_SELF, TEAM_ENEMY)
	set_squadron(SQUADRON_02)
	set_self_flag_bankx(CHRFLAG0_SKIPSAFETYCHECKS, BANK_0)
	set_self_flag_bankx(CHRFLAG0_AIVSAI, BANK_0)
	try_equip_weapon(MODEL_CHRCMP150, WEAPON_CMP150, 0x00000000, /*goto*/ 0x08)
	label(0x08)
	rebuild_teams
	rebuild_squadrons
	set_returnlist(CHR_SELF, GAILIST_CHOOSE_TARGET)
	set_ailist(CHR_SELF, GAILIST_CHOOSE_TARGET)
	endlist
};

struct path paths[] = {
	{ NULL, 0, 0 },
};

struct ailist ailists[] = {
	{ func0401_mother_ally,  AILIST_MOTHER_ALLY },
	{ func0402_mother_enemy, AILIST_MOTHER_ENEMY },
	{ func0403_init_ally,    AILIST_INIT_ALLY },
	{ func0404_init_enemy,   AILIST_INIT_ENEMY },
	{ NULL, 0 },
};
