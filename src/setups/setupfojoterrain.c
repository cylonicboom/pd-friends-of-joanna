//
// setupfojoterrain: fojo-test-area on the mkterrain hill. A spawn,
// something baked into the terrain on every pad the scatter made, and nine
// mother guards who make new characters every ten seconds. Four are hidden
// and make allies. Five are dataDyne guards who make enemies for as long as
// they live. Everyone plays it as Jonathan.
// tools/mkterrain writes the pads file: pad 0 at the sidecar's spawn
// position, then the scatter's pads from 1 on, however many the sidecar's
// "scatter" block gives.
//

#include "stagesetup.h"

// AI lists
#define AILIST_MOTHER_VELVET 0x0401
#define AILIST_MOTHER_POPLIN 0x0402
#define AILIST_MOTHER_CALICO 0x0403
#define AILIST_MOTHER_WILLOW 0x0404
#define AILIST_INIT_ALLY     0x0406
#define AILIST_INIT_ALLY_PLAIN 0x0407
#define AILIST_INIT_ENEMY    0x0408
#define AILIST_HEAL_PLAYERS  0x1000
#define AILIST_ENEMY_CLONES_1 0x1001
#define AILIST_ENEMY_CLONES_2 0x1002
#define AILIST_ENEMY_CLONES_3 0x1003
#define AILIST_ENEMY_CLONES_4 0x1004
#define AILIST_ENEMY_CLONES_5 0x1005

// the enemies' mothers' chr numbers: their cloning lists watch them by these
#define CHR_ENEMY_MOTHER_1 0x15
#define CHR_ENEMY_MOTHER_2 0x16
#define CHR_ENEMY_MOTHER_3 0x17
#define CHR_ENEMY_MOTHER_4 0x18
#define CHR_ENEMY_MOTHER_5 0x19

// How often the players are given health, and how much: a quarter (of 256,
// a player's full health in damage_chr_by_amount's units) every minute.
#define HEAL_WAIT   3600
#define HEAL_AMOUNT 64

// How long a mother waits between one clone and the next: ten seconds.
#define MOTHER_WAIT 600

// The allies' mothers each make one Team Missions operative. These are the
// operatives' places in the roster, which is the order of the Operative
// blocks in mod_fojo-characters-fojo's modconfig.
#define OPERATIVE_VELVET 1
#define OPERATIVE_POPLIN 3
#define OPERATIVE_CALICO 4
#define OPERATIVE_WILLOW 5

// The mothers stand on waypoints' pads, so what they make can walk away
// from them. The pad numbers are tools/mkterrain's for this heightmap and
// sidecar: change either and these want choosing again. The allies' are
// 40 to 65 m from the spawn, the enemies' 200 to 290 m.
#define PAD_MOTHER_VELVET  634
#define PAD_MOTHER_POPLIN  713
#define PAD_MOTHER_CALICO  629
#define PAD_MOTHER_WILLOW  549
#define PAD_MOTHER_ENEMY_1 729
#define PAD_MOTHER_ENEMY_2 1035
#define PAD_MOTHER_ENEMY_3 697
#define PAD_MOTHER_ENEMY_4 301
#define PAD_MOTHER_ENEMY_5 323

// An ally's mother guard: never seen, never hurt, on nobody's side. Her list hides
// her, not SPAWNFLAG_HIDDEN: a chr that starts hidden never runs its list
// at all, so it could never set CHRCFLAG_NEVERSLEEP to keep itself going.
#define mother(chrnum, pad, body, ailist) \
	chr(SPAWNFLAG_INVINCIBLE, chrnum, pad, body, HEAD_RANDOM, ailist, -1, -1, 1000, 100, 0, 0, TEAM_NONCOMBAT, SQUADRON_00, -1, 0, 0, 0, 0, 0)

// An enemy's mother guard is a dataDyne guard like any other, a woman, who
// can be seen and killed and comes after the player: she starts on the list
// the enemies she makes start on. What makes her a mother is a list of her
// own that runs behind the stage (enemy_mother_clones), not anything she does.
#define enemy_mother(chrnum, pad) \
	chr(0, chrnum, pad, BODY_FEM_GUARD, HEAD_RANDOM, AILIST_INIT_ENEMY, -1, -1, 1000, 100, 0, 0, TEAM_ENEMY, SQUADRON_02, -1, 0, 0, 0, 0, 0)

// An enemy mother's cloning. A chr runs one list, and hers is the fighting,
// so this runs by itself (a list numbered 0x1000 or over does) and watches
// her: every ten seconds a guard is made where she is standing then, and
// once she is dead, or knocked out, it stops for good. The guard made is
// not her double: the spawn names its own body, head and list.
#define enemy_mother_clones(chrnum) \
	label(0x03) \
	restart_timer \
	beginloop(0x04) \
		if_chr_dead(chrnum, /*goto*/ 0x0a) \
		if_chr_knockedout(chrnum, /*goto*/ 0x0a) \
		if_timer_gt(MOTHER_WAIT, /*goto*/ 0x06) \
	endloop(0x04) \
	label(0x06) \
	try_spawn_chr_at_chr(BODY_DD_GUARD, HEAD_RANDOM, chrnum, AILIST_INIT_ENEMY, SPAWNFLAG_ALLOWONSCREEN, /*goto*/ 0x08) \
	label(0x08) \
	goto_first(0x03) \
	label(0x0a) \
	set_ailist(CHR_SELF, GAILIST_IDLE) \
	endlist

// An ally's mother stays hidden and makes a clone where she stands every ten
// seconds for as long as the stage runs. When the stage's maxlivechrs
// (modconfig) is reached, or there is no chr slot free, the clone is not
// made, and she tries again ten seconds on.
#define mother_begin \
	set_self_chrflag(CHRCFLAG_HIDDEN) \
	set_self_chrflag(CHRCFLAG_NEVERSLEEP) \
	set_self_chrflag(CHRCFLAG_INVINCIBLE) \
	label(0x03) \
	restart_timer \
	beginloop(0x04) \
		if_timer_gt(MOTHER_WAIT, /*goto*/ 0x06) \
	endloop(0x04) \
	label(0x06)

#define mother_end \
	label(0x08) \
	goto_first(0x03) \
	endlist

// An ally's mother makes her operative, with the operative's own guns, two
// at a time: one, and the next a tick later so she has stepped clear. With a
// roster that has no such operative (port4p's has only Joanna and Velvet)
// she makes Joannas with a Falcon 2 in their place.
#define mother_of(operative) \
	mother_begin \
	try_spawn_operative_at_chr(operative, CHR_SELF, AILIST_INIT_ALLY, SPAWNFLAG_ALLOWONSCREEN, /*goto*/ 0x09) \
	try_spawn_chr_at_chr(BODY_DARK_COMBAT, HEAD_RANDOM, CHR_SELF, AILIST_INIT_ALLY_PLAIN, SPAWNFLAG_ALLOWONSCREEN, /*goto*/ 0x09) \
	label(0x09) \
	yield \
	try_spawn_operative_at_chr(operative, CHR_SELF, AILIST_INIT_ALLY, SPAWNFLAG_ALLOWONSCREEN, /*goto*/ 0x08) \
	try_spawn_chr_at_chr(BODY_DARK_COMBAT, HEAD_RANDOM, CHR_SELF, AILIST_INIT_ALLY_PLAIN, SPAWNFLAG_ALLOWONSCREEN, /*goto*/ 0x08) \
	mother_end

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
	// everyone plays this map as Jonathan, in Team Missions too
	outfit(OUTFIT_JONATHAN)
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
	mother(0x10, PAD_MOTHER_VELVET, BODY_DARK_COMBAT, AILIST_MOTHER_VELVET)
	mother(0x11, PAD_MOTHER_POPLIN, BODY_DARK_COMBAT, AILIST_MOTHER_POPLIN)
	mother(0x12, PAD_MOTHER_CALICO, BODY_DARK_COMBAT, AILIST_MOTHER_CALICO)
	mother(0x13, PAD_MOTHER_WILLOW, BODY_DARK_COMBAT, AILIST_MOTHER_WILLOW)
	enemy_mother(CHR_ENEMY_MOTHER_1, PAD_MOTHER_ENEMY_1)
	enemy_mother(CHR_ENEMY_MOTHER_2, PAD_MOTHER_ENEMY_2)
	enemy_mother(CHR_ENEMY_MOTHER_3, PAD_MOTHER_ENEMY_3)
	enemy_mother(CHR_ENEMY_MOTHER_4, PAD_MOTHER_ENEMY_4)
	enemy_mother(CHR_ENEMY_MOTHER_5, PAD_MOTHER_ENEMY_5)
	endprops
};

u8 func0401_mother_velvet[] = { mother_of(OPERATIVE_VELVET) };
u8 func0402_mother_poplin[] = { mother_of(OPERATIVE_POPLIN) };
u8 func0403_mother_calico[] = { mother_of(OPERATIVE_CALICO) };
u8 func0404_mother_willow[] = { mother_of(OPERATIVE_WILLOW) };

u8 func1001_enemy_clones[] = { enemy_mother_clones(CHR_ENEMY_MOTHER_1) };
u8 func1002_enemy_clones[] = { enemy_mother_clones(CHR_ENEMY_MOTHER_2) };
u8 func1003_enemy_clones[] = { enemy_mother_clones(CHR_ENEMY_MOTHER_3) };
u8 func1004_enemy_clones[] = { enemy_mother_clones(CHR_ENEMY_MOTHER_4) };
u8 func1005_enemy_clones[] = { enemy_mother_clones(CHR_ENEMY_MOTHER_5) };

// An ally is made alert and follows the player about, fighting what she
// meets: she is a buddy, on the game's own buddy lists.
u8 func0406_init_ally[] = {
	set_chr_team(CHR_SELF, TEAM_ALLY)
	set_squadron(SQUADRON_01)
	set_self_flag_bankx(CHRFLAG0_SKIPSAFETYCHECKS, BANK_0)
	set_self_flag_bankx(CHRFLAG0_AIVSAI, BANK_0)
	set_ailist(CHR_SELF, GAILIST_INIT_DEFAULT_BUDDY)
	endlist
};

u8 func0407_init_ally_plain[] = {
	try_equip_weapon(MODEL_CHRFALCON2, WEAPON_FALCON2, 0x00000000, /*goto*/ 0x08)
	label(0x08)
	set_ailist(CHR_SELF, AILIST_INIT_ALLY)
	endlist
};

// An enemy is made alert, with a player for his target, and goes after them.
//
// The more allies there are alive, the harder the enemies made from then on:
//   more than 4 allies:  one in four carries a K7 Avenger
//   more than 8:         and one in four has a shield; all of them shoot
//                        straighter, react faster and take more to put down
//   more than 12:        and one in eight carries a DY357-LX
//   more than 16:        and one in eight carries a rocket launcher
// The rest carry a CMP150. One roll decides which he is.
u8 func0408_init_enemy[] = {
	set_chr_team(CHR_SELF, TEAM_ENEMY)
	set_squadron(SQUADRON_02)
	set_self_flag_bankx(CHRFLAG0_SKIPSAFETYCHECKS, BANK_0)
	set_self_flag_bankx(CHRFLAG0_AIVSAI, BANK_0)
	call_rng

	if_num_chrs_in_squadron_gt(16, SQUADRON_01, /*goto*/ 0x20)
	goto_next(0x21)
	label(0x20)
	if_rand_lt(32, /*goto*/ 0x30)

	label(0x21)
	if_num_chrs_in_squadron_gt(12, SQUADRON_01, /*goto*/ 0x22)
	goto_next(0x23)
	label(0x22)
	if_rand_lt(32, /*goto*/ 0x23)
	if_rand_lt(64, /*goto*/ 0x31)

	label(0x23)
	if_num_chrs_in_squadron_gt(8, SQUADRON_01, /*goto*/ 0x24)
	goto_next(0x25)
	label(0x24)
	set_accuracy(40)
	set_reaction_speed(100)
	set_chr_maxdamage(CHR_SELF, 80)
	if_rand_lt(64, /*goto*/ 0x25)
	if_rand_lt(128, /*goto*/ 0x32)

	label(0x25)
	if_num_chrs_in_squadron_gt(4, SQUADRON_01, /*goto*/ 0x26)
	goto_next(0x34)
	label(0x26)
	if_rand_lt(128, /*goto*/ 0x34)
	if_rand_lt(192, /*goto*/ 0x33)
	goto_next(0x34)

	label(0x30)
	try_equip_weapon(MODEL_CHRDYROCKET, WEAPON_ROCKETLAUNCHER, 0x00000000, /*goto*/ 0x08)
	goto_next(0x08)

	label(0x31)
	try_equip_weapon(MODEL_CHRDY357TRENT, WEAPON_DY357LX, 0x00000000, /*goto*/ 0x08)
	goto_next(0x08)

	label(0x32)
	set_shield(100)
	goto_next(0x34)

	label(0x33)
	try_equip_weapon(MODEL_CHRAVENGER, WEAPON_K7AVENGER, 0x00000000, /*goto*/ 0x08)
	goto_next(0x08)

	label(0x34)
	try_equip_weapon(MODEL_CHRCMP150, WEAPON_CMP150, 0x00000000, /*goto*/ 0x08)

	label(0x08)
	rebuild_teams
	rebuild_squadrons
	set_alertness(100)
	chr_toggle_p1p2(CHR_SELF)
	set_target_chr(CHR_P1P2)
	set_chr_hiddenflag(CHR_TARGET, CHRHFLAG_DETECTED)
	set_returnlist(CHR_SELF, GAILIST_ALERTED)
	set_ailist(CHR_SELF, GAILIST_ALERTED)
	endlist
};

// A list numbered 0x1000 or over runs by itself from the start of the
// stage. This one gives every player a quarter of their health each minute.
u8 func1000_heal_players[] = {
	label(0x03)
	restart_timer

	beginloop(0x04)
		if_timer_gt(HEAL_WAIT, /*goto*/ 0x06)
	endloop(0x04)

	label(0x06)
	damage_chr_by_amount(CHR_P1P2, HEAL_AMOUNT, 1)
	goto_first(0x03)

	endlist
};

struct path paths[] = {
	{ NULL, 0, 0 },
};

struct ailist ailists[] = {
	{ func0401_mother_velvet,   AILIST_MOTHER_VELVET },
	{ func0402_mother_poplin,   AILIST_MOTHER_POPLIN },
	{ func0403_mother_calico,   AILIST_MOTHER_CALICO },
	{ func0404_mother_willow,   AILIST_MOTHER_WILLOW },
	{ func0406_init_ally,       AILIST_INIT_ALLY },
	{ func0407_init_ally_plain, AILIST_INIT_ALLY_PLAIN },
	{ func0408_init_enemy,      AILIST_INIT_ENEMY },
	{ func1000_heal_players,    AILIST_HEAL_PLAYERS },
	{ func1001_enemy_clones,    AILIST_ENEMY_CLONES_1 },
	{ func1002_enemy_clones,    AILIST_ENEMY_CLONES_2 },
	{ func1003_enemy_clones,    AILIST_ENEMY_CLONES_3 },
	{ func1004_enemy_clones,    AILIST_ENEMY_CLONES_4 },
	{ func1005_enemy_clones,    AILIST_ENEMY_CLONES_5 },
	{ NULL, 0 },
};
