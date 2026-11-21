// The console's teleport and place verbs (port/src/net/netconworld.c), the
// real file against a toy world: flat rooms that are boxes, bodies that are
// circles, and the engine's placement test (chrAdjustPosForSpawn) stood in
// for by one that keeps its contract - the spot if it is clear, else a ring
// of eight. The plan this implements is conworld-test-plan.md, case for
// case; an id here is an id there.
//
// What it proves: the grammar, who may run what, who gets moved, that no
// body is ever left inside another, and that a refusal leaves everything as
// it was. What it cannot: that the engine's own collision test agrees with
// the toy one. That half is the plan's in-game section.
//
// Run it with tools/nettest/conworld-test <build dir>, which borrows the
// engine's defines and include set from a configured build the way
// slotwire_test.c does. No ROM, no window, no network.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ultra64.h>
#include "types.h"
#include "constants.h"
#include "data.h"
#include "bss.h"
#include "game/chraction.h"
#include "game/modspectate.h"
#include "game/pad.h"
#include "game/player.h"
#include "game/playermgr.h"
#include "game/prop.h"
#include "lib/collision.h"
#include "net/net.h"
#include "chrorder.h"

// ---------------------------------------------------------------- the world

#define NBODY   16
#define NCHRS   16
#define NPADS   8
#define RING    80.0f
#define EYE     159.0f

struct box { s32 id; f32 x0, z0, x1, z1; s32 nofloor; };
static const struct box s_boxes[] = {
	{ 1, -1000, -1000, 1000, 1000 }, // the hall
	{ 2,  2000,   -40, 2400,   40 }, // a corridor one body wide
	{ 3,  3000,   -25, 3050,   25 }, // a closet one body fits in
	{ 4,  4000,  -200, 4400,  200, 1 }, // air over a drop: room to stand, nothing to stand on
};
#define NBOX ((s32)(sizeof(s_boxes) / sizeof(s_boxes[0])))

static const struct { struct coord pos; s32 room; } s_pads[NPADS] = {
	{ {    0, 0,    0 }, 1 }, // 0: unused, so a pad number is never 0 by accident
	{ {    0, 0,    0 }, 1 }, // 1: the middle of the hall
	{ {  500, 0,    0 }, 1 }, // 2
	{ { 2200, 0,    0 }, 2 }, // 3: in the corridor
	{ { 3025, 0,    0 }, 3 }, // 4: in the closet
	{ {  990, 0,    0 }, 1 }, // 5: against the hall's wall
	{ { 4200, 0,    0 }, 4 }, // 6: over the drop
	{ { -500, 0, -500 }, 1 }, // 7
};

struct g_vars g_Vars;
struct chrdata *g_ChrSlotStore;
s32 g_ChrSlotCount;
struct netclient *g_NetLocalClient;
s32 g_NetMode;
u32 g_NetTick = 4242;
struct padsfileheader *g_PadsFile;
struct room *g_Rooms;
s32 g_StageNum;

static struct prop s_props[NBODY];
static struct player s_players[MAX_PLAYERS];
static struct netclient s_clients[MAX_PLAYERS + 1];
static struct padsfileheader s_padsfile;
static struct room s_rooms[8];

static s32 s_perim[NBODY];     // 1 while a prop's perimeter is on
static s32 s_dead[NCHRS];
static s32 s_spectating[MAX_PLAYERS];
static s32 s_nprops;

// what the stubs saw
static s32 s_teleports;        // modSpectateTeleport calls
static s32 s_chrmoves;         // chrMoveToPos calls
static u32 s_chrmovehidden;    // chr->hidden as chrMoveToPos saw it

static const struct box *boxAt(f32 x, f32 z, f32 margin)
{
	for (s32 i = 0; i < NBOX; i++) {
		const struct box *b = &s_boxes[i];
		if (x >= b->x0 + margin && x <= b->x1 - margin && z >= b->z0 + margin && z <= b->z1 - margin) {
			return b;
		}
	}
	return NULL;
}

static f32 propRadius(const struct prop *p) { return p->chr ? p->chr->radius : 50.0f; }
static s32 propIndex(const struct prop *p) { return (s32)(p - s_props); }

static const struct geocyl *playerCyl(const struct prop *p)
{
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (g_Vars.players[i] && g_Vars.players[i]->prop == p) {
			return &g_Vars.players[i]->periminfo;
		}
	}
	return NULL;
}

static s32 spotClear(f32 radius, const struct coord *pos)
{
	if (!isfinite(pos->x) || !isfinite(pos->z) || !boxAt(pos->x, pos->z, radius)) {
		return 0;
	}
	for (s32 i = 0; i < s_nprops; i++) {
		if (!s_perim[i]) {
			continue;
		}
		// a player is hit where its cached cylinder is (periminfo), which is
		// where it stood at its last tick - not where its prop was just put
		const struct geocyl *cyl = playerCyl(&s_props[i]);
		const f32 dx = (cyl ? cyl->x : s_props[i].pos.x) - pos->x;
		const f32 dz = (cyl ? cyl->z : s_props[i].pos.z) - pos->z;
		const f32 need = radius + propRadius(&s_props[i]);
		if (dx * dx + dz * dz < need * need - 0.01f) {
			return 0;
		}
	}
	return 1;
}

// ------------------------------------------------- the engine, stood in for

void roomsCopy(RoomNum *src, RoomNum *dst)
{
	s32 i = 0;
	for (; i < 7 && src[i] != -1; i++) {
		dst[i] = src[i];
	}
	dst[i] = -1;
}

void propSetPerimEnabled(struct prop *prop, bool enable) { s_perim[propIndex(prop)] = enable ? 1 : 0; }

// the contract of chraction.c's: keep pos if a body fits there, else the
// first of eight spots RING out that it can reach and fits in. This toy has
// no camera: every spot is on screen, so a caller that forgets
// allowonscreen is refused, as an on-screen warp is in the game.
#if VERSION >= VERSION_NTSC_1_0
bool chrAdjustPosForSpawn(f32 radius, struct coord *pos, RoomNum *rooms, f32 angle, bool allowonscreen, bool force, bool onlysurrounding)
#else
bool chrAdjustPosForSpawn(f32 radius, struct coord *pos, RoomNum *rooms, f32 angle, bool allowonscreen, bool force)
#endif
{
#if VERSION < VERSION_NTSC_1_0
	const bool onlysurrounding = false;
#endif
	(void)force;
	if (!allowonscreen) {
		return false;
	}
	if (!onlysurrounding && spotClear(radius, pos)) {
		const struct box *b = boxAt(pos->x, pos->z, radius);
		rooms[0] = b->id;
		rooms[1] = -1;
		return true;
	}
	for (s32 i = 0; i < 8; i++) {
		struct coord t = *pos;
		t.x += sinf(angle) * RING;
		t.z += cosf(angle) * RING;
		if (spotClear(radius, &t)) {
			const struct box *b = boxAt(t.x, t.z, radius);
			*pos = t;
			rooms[0] = b->id;
			rooms[1] = -1;
			return true;
		}
		angle += 0.7852731347084f;
	}
	return false;
}

#if VERSION >= VERSION_NTSC_1_0
RoomNum cdFindFloorRoomYColourFlagsAtPos(struct coord *pos, RoomNum *rooms, f32 *y, u16 *col, u16 *flags)
#else
RoomNum cdFindFloorRoomYColourFlagsAtPos(struct coord *pos, RoomNum *rooms, f32 *y, u16 *col)
#endif
{
	const struct box *b = boxAt(pos->x, pos->z, 0);
	(void)rooms;
	if (!b || b->nofloor) {
		return -1;
	}
	*y = 0;
	*col = 0;
	return b->id;
}

void func0f065e74(struct coord *pos, RoomNum *rooms, struct coord *newpos, RoomNum *newrooms)
{
	const struct box *b = boxAt(newpos->x, newpos->z, 0);
	(void)pos;
	if (b) {
		newrooms[0] = b->id;
		newrooms[1] = -1;
	} else {
		roomsCopy(rooms, newrooms); // never empty: the rooms it had
	}
}

void playerUpdatePerimInfo(void)
{
	g_Vars.currentplayer->periminfo.x = g_Vars.currentplayer->prop->pos.x;
	g_Vars.currentplayer->periminfo.z = g_Vars.currentplayer->prop->pos.z;
}

void setCurrentPlayerNum(s32 n)
{
	g_Vars.currentplayernum = n;
	g_Vars.currentplayer = g_Vars.players[n];
}

s32 playermgrGetPlayerNumByProp(struct prop *prop)
{
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (g_Vars.players[i] && g_Vars.players[i]->prop == prop) {
			return i;
		}
	}
	return -1;
}

void modSpectateTeleport(const struct coord *pos, bool eye)
{
	struct prop *prop = g_Vars.currentplayer->prop;
	const struct box *b = boxAt(pos->x, pos->z, 0);
	prop->pos = *pos;
	if (!eye) {
		prop->pos.y += g_Vars.currentplayer->vv_eyeheight;
	}
	if (b) {
		prop->rooms[0] = b->id;
		prop->rooms[1] = -1;
	}
	s_teleports++;
}

// the old verb's landing, kept so this file also links against the tree
// from before the change (that run is the plan's "red" column)
bool modSpectateTeleportNear(struct prop *target)
{
	struct prop *pl = g_Vars.currentplayer->prop;
	struct coord dst = target->pos;
	RoomNum rooms[8];
	const f32 dx = pl->pos.x - target->pos.x;
	const f32 dz = pl->pos.z - target->pos.z;
	const f32 len = sqrtf(dx * dx + dz * dz);
	const f32 dist = propRadius(pl) + propRadius(target) + 30.0f;
	if (target == pl) {
		return false;
	}
	if (len > 0.001f) {
		dst.x += dx / len * dist;
		dst.z += dz / len * dist;
	} else {
		dst.x += dist;
	}
	roomsCopy(target->rooms, rooms);
#if VERSION >= VERSION_NTSC_1_0
	if (!chrAdjustPosForSpawn(propRadius(pl), &dst, rooms, 0, true, false, false)) {
#else
	if (!chrAdjustPosForSpawn(propRadius(pl), &dst, rooms, 0, true, false)) {
#endif
		return false;
	}
	modSpectateTeleport(&dst, true);
	return true;
}

bool modSpectateIsOnForPlayer(s32 pn) { return pn >= 0 && pn < MAX_PLAYERS && s_spectating[pn]; }

bool chrMoveToPos(struct chrdata *chr, struct coord *pos, RoomNum *rooms, f32 angle, bool force)
{
	struct coord pos2 = *pos;
	RoomNum rooms2[8];
	bool ok;
	s_chrmoves++;
	s_chrmovehidden = chr->hidden;
	roomsCopy(rooms, rooms2);
	propSetPerimEnabled(chr->prop, false);
#if VERSION >= VERSION_NTSC_1_0
	ok = chrAdjustPosForSpawn(chr->radius, &pos2, rooms2, angle, (chr->hidden & CHRHFLAG_WARPONSCREEN) != 0, force, (chr->hidden & CHRHFLAG_SPAWNONLYSURROUNDING) != 0);
#else
	ok = chrAdjustPosForSpawn(chr->radius, &pos2, rooms2, angle, (chr->hidden & CHRHFLAG_WARPONSCREEN) != 0, force);
#endif
	if (ok) {
		chr->prop->pos = pos2;
		roomsCopy(rooms2, chr->prop->rooms);
	}
	propSetPerimEnabled(chr->prop, true);
	return ok;
}

bool chrIsDead(struct chrdata *chr) { return s_dead[chr - g_ChrSlotStore] != 0; }
f32 chrGetInverseTheta(struct chrdata *chr) { (void)chr; return 0; }
bool chrCompareTeams(struct chrdata *a, struct chrdata *b, u8 how) { (void)how; return a->team == b->team; }

void padUnpack(s32 padnum, u32 fields, struct pad *pad)
{
	(void)fields;
	memset(pad, 0, sizeof(*pad));
	pad->pos = s_pads[padnum].pos;
	pad->room = s_pads[padnum].room;
}

// not this test's business
s32 chrOrderPush(struct chrdata *chr, const struct chrorderstep *step, char *why, s32 whylen) { (void)chr; (void)step; snprintf(why, whylen, "queued"); return 1; }
s32 chrOrderRelease(struct chrdata *chr) { (void)chr; return 0; }
void chrOrderReleaseAll(void) {}
char chrOrderState(struct chrdata *chr) { (void)chr; return '-'; }
s32 chrOrderCount(struct chrdata *chr) { (void)chr; return 0; }
char *langGet(s32 textid) { (void)textid; return ""; }
struct weapon *weaponFindById(s32 itemid) { (void)itemid; return NULL; }
struct inventory_ammo *weaponGetAmmoByFunction(struct weapon *weapon, u32 funcnum) { (void)weapon; (void)funcnum; return NULL; }

// ------------------------------------------------------------- the console

static char s_log[8192];
static struct netconorigin *s_from;

void netConPrintf(const char *fmt, ...)
{
	char tmp[400];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	strncat(s_log, tmp, sizeof(s_log) - strlen(s_log) - 2);
	strcat(s_log, "\n");
}

struct netconorigin *netConOrigin(void) { return s_from; }

void netConTeleport(const char *arg);
void netConOrder(const char *arg);
// the tree from before the change has no place: this answers for it
__attribute__((weak)) void netConPlace(const char *arg)
{
	(void)arg;
	if (s_from) {
		s_from->ok = 0;
	}
	netConPrintf("unknown command place (help lists them)");
}

// ------------------------------------------------------------------ set-up

#define P0 0
#define CHR_PLAYER(n) (100 + (n)) // a player's chrnum in this world
#define CHR_A 10
#define CHR_B 11
#define CHR_DEAD 12
#define CHR_BIG 13

static struct chrdata *chrBy(s32 chrnum)
{
	for (s32 i = 0; i < g_ChrSlotCount; i++) {
		if (g_ChrSlotStore[i].chrnum == chrnum && g_ChrSlotStore[i].prop) {
			return &g_ChrSlotStore[i];
		}
	}
	return NULL;
}

static struct prop *addBody(s32 type, s32 chrnum, f32 radius, f32 x, f32 y, f32 z)
{
	struct prop *prop = &s_props[s_nprops];
	struct chrdata *chr = &g_ChrSlotStore[g_ChrSlotCount++];
	const struct box *b = boxAt(x, z, 0);
	memset(prop, 0, sizeof(*prop));
	memset(chr, 0, sizeof(*chr));
	prop->type = type;
	prop->chr = chr;
	prop->pos.x = x; prop->pos.y = y; prop->pos.z = z;
	prop->rooms[0] = b ? b->id : -1;
	prop->rooms[1] = -1;
	chr->chrnum = chrnum;
	chr->prop = prop;
	chr->radius = radius;
	s_perim[s_nprops] = 1;
	s_nprops++;
	return prop;
}

// a hall with `seats` players in a row along its west wall and four chrs
static void world(u32 seatmask)
{
	static struct chrdata store[NCHRS];
	memset(&g_Vars, 0, sizeof(g_Vars));
	memset(s_players, 0, sizeof(s_players));
	memset(s_clients, 0, sizeof(s_clients));
	memset(s_dead, 0, sizeof(s_dead));
	memset(s_spectating, 0, sizeof(s_spectating));
	memset(s_perim, 0, sizeof(s_perim));
	g_ChrSlotStore = store;
	g_ChrSlotCount = 0;
	s_nprops = 0;
	g_NetMode = 0;
	g_NetLocalClient = NULL;
	s_padsfile.numpads = NPADS;
	g_PadsFile = &s_padsfile;
	g_Rooms = s_rooms;
	g_Vars.roomcount = 5;
	for (s32 i = 0; i < NBOX; i++) {
		s_rooms[s_boxes[i].id].centre.x = (s_boxes[i].x0 + s_boxes[i].x1) / 2;
		s_rooms[s_boxes[i].id].centre.z = (s_boxes[i].z0 + s_boxes[i].z1) / 2;
	}
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (seatmask & (1u << i)) {
			s_players[i].prop = addBody(PROPTYPE_PLAYER, CHR_PLAYER(i), 20, -800, EYE, -300 + 200.0f * i);
			s_players[i].vv_eyeheight = EYE;
			s_players[i].periminfo.x = s_players[i].prop->pos.x;
			s_players[i].periminfo.z = s_players[i].prop->pos.z;
			g_Vars.players[i] = &s_players[i];
		}
	}
	addBody(PROPTYPE_CHR, CHR_A, 20, 300, 0, 600);
	addBody(PROPTYPE_CHR, CHR_B, 20, -300, 0, 600);
	s_dead[addBody(PROPTYPE_CHR, CHR_DEAD, 20, 0, 0, -700)->chr - g_ChrSlotStore] = 1;
	addBody(PROPTYPE_CHR, CHR_BIG, 50, 600, 0, -600);
	setCurrentPlayerNum(0);
}

// a host with remote players in every seat but its own
static void hosting(s32 localseat)
{
	g_NetMode = NETMODE_SERVER;
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (g_Vars.players[i]) {
			s_clients[i].playernum = i;
			s_clients[i].player = g_Vars.players[i];
			g_Vars.players[i]->client = &s_clients[i];
			g_Vars.players[i]->isremote = i != localseat;
		}
	}
	if (localseat >= 0) {
		g_NetLocalClient = &s_clients[localseat];
	} else {
		s_clients[MAX_PLAYERS].playernum = NET_PLAYERNUM_SPECTATOR;
		g_NetLocalClient = &s_clients[MAX_PLAYERS];
	}
}

static void setPos(struct prop *p, f32 x, f32 z)
{
	const struct box *b = boxAt(x, z, 0);
	p->pos.x = x;
	p->pos.z = z;
	p->rooms[0] = b ? b->id : -1;
	p->rooms[1] = -1;
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (g_Vars.players[i] && g_Vars.players[i]->prop == p) {
			s_players[i].periminfo.x = x; // it has stood there a tick
			s_players[i].periminfo.z = z;
		}
	}
}

// ------------------------------------------------------------------ judging

static s32 s_fails, s_checks, s_casefails;
static const char *s_case = "";
static struct coord s_before[NBODY];
static struct netconorigin s_origin;

static void fail(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	printf("    FAIL %s: ", s_case);
	vprintf(fmt, ap);
	printf("\n");
	va_end(ap);
	s_fails++;
	s_casefails++;
}

#define CHECK(cond, ...) do { s_checks++; if (!(cond)) fail(__VA_ARGS__); } while (0)

static void begin(const char *id, const char *what)
{
	s_case = id;
	s_casefails = 0;
	printf("%-5s %s\n", id, what);
}

static f32 dist(const struct prop *a, const struct prop *b)
{
	const f32 dx = a->pos.x - b->pos.x;
	const f32 dz = a->pos.z - b->pos.z;
	return sqrtf(dx * dx + dz * dz);
}

static f32 distPad(const struct prop *a, s32 pad)
{
	const f32 dx = a->pos.x - s_pads[pad].pos.x;
	const f32 dz = a->pos.z - s_pads[pad].pos.z;
	return sqrtf(dx * dx + dz * dz);
}

static s32 moved(const struct prop *p)
{
	const struct coord *b = &s_before[propIndex(p)];
	return b->x != p->pos.x || b->y != p->pos.y || b->z != p->pos.z;
}

static s32 isSpectator(const struct prop *p)
{
	const s32 pn = p->type == PROPTYPE_PLAYER ? playermgrGetPlayerNumByProp((struct prop *)p) : -1;
	return pn >= 0 && s_spectating[pn];
}

// what must hold after every line, whatever it was and however it ended
static void audit(void)
{
	for (s32 i = 0; i < s_nprops; i++) {
		const struct prop *a = &s_props[i];
		CHECK(isfinite(a->pos.x) && isfinite(a->pos.y) && isfinite(a->pos.z), "body %d is at a non-number", a->chr->chrnum);
		CHECK(s_perim[i] == 1, "body %d was left with its perimeter off", a->chr->chrnum);
		if (moved(a) && !isSpectator(a)) {
			CHECK(boxAt(a->pos.x, a->pos.z, propRadius(a)) != NULL && !boxAt(a->pos.x, a->pos.z, propRadius(a))->nofloor, "body %d was moved out of the level, to (%d, %d)", a->chr->chrnum, (s32)a->pos.x, (s32)a->pos.z);
		}
		for (s32 j = i + 1; j < s_nprops; j++) {
			const struct prop *b = &s_props[j];
			if ((!moved(a) && !moved(b)) || isSpectator(a) || isSpectator(b)) {
				continue; // as the line found them, or a camera
			}
			CHECK(dist(a, b) >= propRadius(a) + propRadius(b) - 0.1f, "body %d is inside body %d (%.1f apart, need %.1f)",
					a->chr->chrnum, b->chr->chrnum, dist(a, b), propRadius(a) + propRadius(b));
		}
	}
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (g_Vars.players[i] && !s_spectating[i]) {
			CHECK(s_players[i].periminfo.x == s_players[i].prop->pos.x && s_players[i].periminfo.z == s_players[i].prop->pos.z,
					"player %d's collision cylinder was left behind at (%d, %d)", i, (s32)s_players[i].periminfo.x, (s32)s_players[i].periminfo.z);
		}
	}
	CHECK(g_Vars.currentplayernum == 0 && g_Vars.currentplayer == g_Vars.players[0], "the current player was left at %d", g_Vars.currentplayernum);
}

static void run(s32 kind, struct netclient *cl, const char *line)
{
	s_log[0] = '\0';
	for (s32 i = 0; i < s_nprops; i++) {
		s_before[i] = s_props[i].pos;
	}
	s_teleports = s_chrmoves = 0;
	memset(&s_origin, 0, sizeof(s_origin));
	s_origin.kind = kind;
	s_origin.cl = cl;
	s_origin.ok = 1;
	s_from = &s_origin;
	if (strncmp(line, "place", 5) == 0 && (line[5] == ' ' || line[5] == '\0')) {
		netConPlace(line + 5);
	} else if (strncasecmp(line, "teleport", 8) == 0) {
		netConTeleport(line + 8);
	} else {
		abort();
	}
	s_from = NULL;
	audit();
}

#define ROOT(line) run(NETCON_ROOT, NULL, line)
#define SAID(s) (strstr(s_log, s) != NULL)
#define OK (s_origin.ok == 1)
#define PL(n) (g_Vars.players[n]->prop)

static s32 nmoved(void)
{
	s32 n = 0;
	for (s32 i = 0; i < s_nprops; i++) {
		n += moved(&s_props[i]);
	}
	return n;
}

// a refusal: said so, flagged, and nothing moved
static void refused(const char *line, const char *why)
{
	CHECK(!OK, "`%s` was not flagged as refused", line);
	CHECK(nmoved() == 0, "`%s` moved %d bodies", line, nmoved());
	CHECK(s_teleports == 0 && s_chrmoves == 0, "`%s` reached the move primitive", line);
	if (why) {
		CHECK(SAID(why), "`%s` said \"%.120s\", wanted \"%s\"", line, s_log, why);
	}
}

// ------------------------------------------------------------------- cases

static void grammar(void)
{
	static const char *const usage[] = { "teleport player", "teleport player pad 1", "teleport player 1x pad 1", "teleport player 1pad 1", "teleport player + pad 1", NULL };
	static const char *const noseat[] = { "teleport player -1 pad 1", "teleport player 4 pad 1", "teleport player 99999999999 pad 1", "teleport player 0x7fffffff pad 1", "teleport player -99999999999 pad 1", NULL };
	static const char *const noanchor[] = { "teleport", "teleport ", "teleport player 1", "teleport players", "teleport playerz pad 1", "teleport playerspad 1", "teleport player1 pad 1", "teleport everyone pad 1", NULL };
	static const char *const nopad[] = { "teleport pad", "teleport pad 999", "teleport pad -1", "teleport players pad 8", "teleport player 1 pad 0x7fffffff", NULL };
	static const char *const notfinite[] = { "teleport pos nan 0 0", "teleport pos 0 nan 0", "teleport pos 0 0 nan", "teleport pos inf 0 0", "teleport pos 0 -inf 0", "teleport players pos 1e39 0 0", "teleport player 1 pos -1e39 0 0", "teleport pos NAN(0x1234) 0 0", "teleport pos infinity 0 0", NULL };

	begin("T01", "teleport player with no seat number, or a broken one, is a usage refusal");
	for (s32 i = 0; usage[i]; i++) { world(0xf); ROOT(usage[i]); refused(usage[i], "teleport player <n> <anchor>"); }

	begin("T02", "a seat number outside 0..MAX_PLAYERS-1 is refused, overflow included");
	for (s32 i = 0; noseat[i]; i++) { world(0xf); ROOT(noseat[i]); refused(noseat[i], "no player"); }

	begin("T03", "a missing or misspelt anchor moves nobody");
	for (s32 i = 0; noanchor[i]; i++) { world(0xf); ROOT(noanchor[i]); refused(noanchor[i], "an anchor is"); }

	begin("T04", "a pad that is not in the pads file moves nobody");
	for (s32 i = 0; nopad[i]; i++) { world(0xf); ROOT(nopad[i]); refused(nopad[i], "no such pad"); }

	begin("T05", "pos refuses nan, inf and a number too big for a float");
	for (s32 i = 0; notfinite[i]; i++) { world(0xf); ROOT(notfinite[i]); refused(notfinite[i], "finite"); }

	begin("T06", "pos with fewer than three numbers moves nobody");
	world(0xf); ROOT("teleport pos 1 2"); refused("teleport pos 1 2", "three");
	world(0xf); ROOT("teleport players pos"); refused("teleport players pos", "three");

	begin("T07", "the words are case-blind and take any run of spaces or tabs");
	world(0xf); ROOT("teleport   PLAYER \t 2  \t PAD   1");
	CHECK(OK && moved(PL(2)) && nmoved() == 1, "player 2 alone should have moved (%d moved, said %.80s)", nmoved(), s_log);
	world(0xf); ROOT("teleport PLAYERS pad 1");
	CHECK(OK && nmoved() == 4, "all four should have moved (%d did)", nmoved());

	begin("T08", "numbers take hex");
	world(0xf); ROOT("teleport player 0x1 pad 0x2");
	CHECK(OK && moved(PL(1)) && nmoved() == 1 && distPad(PL(1), 2) < 0.1f, "player 1 should be on pad 2");

	begin("T09", "a line as long as the console takes, of junk, is a refusal and not a crash");
	{
		char line[256];
		world(0xf);
		memset(line, 'A', sizeof(line));
		memcpy(line, "teleport players ", 17);
		line[255] = '\0';
		ROOT(line); refused("teleport players AAAA...", "an anchor is");
		memcpy(line, "teleport player 1 pad ", 22);
		ROOT(line); refused("teleport player 1 pad AAAA...", "no such pad");
	}

	begin("T10", "a plain teleport still answers in the line fojo-tui reads");
	world(0xf); ROOT("teleport pad 2");
	CHECK(SAID("teleported player 0 to (500, 159, 0) room 1"), "said \"%.120s\"", s_log);
}

static void rights(void)
{
	begin("R01", "a client's plain teleport moves that client's own player");
	world(0xf); hosting(0);
	run(NETCON_CLIENT, &s_clients[2], "teleport pad 1");
	CHECK(OK && moved(PL(2)) && nmoved() == 1, "player 2 alone should have moved (%d moved; %.80s)", nmoved(), s_log);

	begin("R02", "a client may not name a player, not even itself");
	world(0xf); hosting(0);
	run(NETCON_CLIENT, &s_clients[2], "teleport player 0 pad 1"); refused("client: teleport player 0", "host's own call");
	run(NETCON_CLIENT, &s_clients[2], "teleport player 2 pad 1"); refused("client: teleport player 2", "host's own call");

	begin("R03", "a client may not move everyone");
	world(0xf); hosting(0);
	run(NETCON_CLIENT, &s_clients[2], "teleport players pad 1"); refused("client: teleport players", "host's own call");

	begin("R04", "the intercom may move this machine's player and nobody else");
	world(0xf); hosting(0);
	run(NETCON_API, NULL, "teleport player 1 pad 1"); refused("api: teleport player 1", "host's own call");
	run(NETCON_API, NULL, "teleport players pad 1"); refused("api: teleport players", "host's own call");
	run(NETCON_API, NULL, "teleport pad 1");
	CHECK(OK && moved(PL(0)) && nmoved() == 1, "the host's own player should have moved");

	begin("R05", "on a client machine every form is the host's");
	world(0xf); g_NetMode = NETMODE_CLIENT;
	ROOT("teleport pad 1"); refused("teleport pad 1", "the host moves players");
	ROOT("teleport player 1 pad 1"); refused("teleport player 1 pad 1", "the host moves players");
	ROOT("teleport players pad 1"); refused("teleport players pad 1", "the host moves players");
	ROOT("place 10 pad 1"); refused("place 10 pad 1", "the host");

	begin("R06", "a spectating client has no player to move");
	world(0xf); hosting(0);
	s_clients[MAX_PLAYERS].playernum = NET_PLAYERNUM_SPECTATOR;
	run(NETCON_CLIENT, &s_clients[MAX_PLAYERS], "teleport pad 1"); refused("spectator: teleport pad 1", "no player of yours");

	begin("R07", "place is the host's own: not a client's, not the intercom's");
	world(0xf); hosting(0);
	run(NETCON_CLIENT, &s_clients[2], "place 10 pad 1"); refused("client: place", "host's own call");
	run(NETCON_API, NULL, "place 10 pad 1"); refused("api: place", "host's own call");

	begin("R08", "a refusal is checked before the anchor is read");
	world(0xf); hosting(0);
	run(NETCON_CLIENT, &s_clients[2], "teleport players nonsense");
	CHECK(SAID("host's own call") && !SAID("an anchor is"), "a client learned the grammar past the gate: %.120s", s_log);
}

static void targets(void)
{
	begin("G01", "an empty seat is named and nobody else moves");
	world(0x7); ROOT("teleport player 3 pad 1"); refused("teleport player 3 pad 1", "no player 3");

	begin("G02", "players skips empty seats without a word");
	world(0x5); ROOT("teleport players pad 1");
	CHECK(OK && moved(PL(0)) && moved(PL(2)) && nmoved() == 2, "seats 0 and 2 should have moved (%d moved)", nmoved());
	CHECK(!SAID("no player") && !SAID("of 2"), "an empty seat was complained about: %.120s", s_log);

	begin("G03", "a dedicated host has no player of its own but can move the seats");
	world(0xf); hosting(-1);
	ROOT("teleport pad 1"); refused("dedicated: teleport pad 1", "no player of yours");
	ROOT("teleport players pad 1");
	CHECK(OK && nmoved() == 4, "all four seats should have moved (%d did)", nmoved());

	begin("G04", "on a host every moved player is force-snapped, remote ones on their client too");
	world(0xf); hosting(0);
	ROOT("teleport players pad 1");
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		CHECK((s_players[i].ucmd & (UCMD_FL_FORCEPOS | UCMD_FL_FORCEGROUND)) == (UCMD_FL_FORCEPOS | UCMD_FL_FORCEGROUND), "player %d has no force flags", i);
		CHECK(s_clients[i].forcetick == (i == 0 ? 0 : g_NetTick), "player %d forcetick is %u", i, s_clients[i].forcetick);
	}

	begin("G08", "a moved remote player's snapshots say where the host put it, so its own tick does not put it back");
	world(0xf); hosting(0);
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		for (s32 k = 0; k < NET_SNAPSHOT_COUNT; k++) {
			s_clients[i].inmove[k].pos = PL(i)->pos; // what each client last said
		}
	}
	ROOT("teleport players pad 3");
	for (s32 i = 1; i < MAX_PLAYERS; i++) {
		for (s32 k = 0; k < NET_SNAPSHOT_COUNT; k++) {
			const struct coord *sp = &s_clients[i].inmove[k].pos;
			CHECK(sp->x == PL(i)->pos.x && sp->y == PL(i)->pos.y && sp->z == PL(i)->pos.z,
					"player %d snapshot %d says (%d, %d), the pawn is at (%d, %d)%s", i, k, (s32)sp->x, (s32)sp->z, (s32)PL(i)->pos.x, (s32)PL(i)->pos.z, moved(PL(i)) ? "" : " (refused)");
		}
	}

	begin("G05", "a refused player is not force-snapped");
	world(0xf); hosting(0);
	ROOT("teleport players pad 4");
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (!moved(PL(i))) {
			CHECK(s_players[i].ucmd == 0 && s_clients[i].forcetick == 0, "player %d stayed but was snapped", i);
		}
	}

	begin("G06", "offline nothing is force-snapped");
	world(0xf); ROOT("teleport players pad 1");
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		CHECK(s_players[i].ucmd == 0, "player %d has force flags offline", i);
	}

	begin("G07", "player <n> moves that seat and no other");
	for (s32 n = 0; n < MAX_PLAYERS; n++) {
		char line[64];
		world(0xf);
		snprintf(line, sizeof(line), "teleport player %d pad 2", n);
		ROOT(line);
		CHECK(OK && moved(PL(n)) && nmoved() == 1 && distPad(PL(n), 2) < 0.1f, "`%s`: %d moved", line, nmoved());
	}
}

static void stacking(void)
{
	begin("S01", "four players to one pad land on four spots");
	world(0xf); ROOT("teleport players pad 1");
	CHECK(OK && nmoved() == 4, "all four should have moved (%d did; %.160s)", nmoved(), s_log);
	CHECK(distPad(PL(0), 1) < 0.1f, "the first seat should be on the pad itself");
	for (s32 i = 1; i < MAX_PLAYERS; i++) {
		CHECK(distPad(PL(i), 1) > 39.9f && distPad(PL(i), 1) < RING + 0.1f, "player %d is %.1f from the pad", i, distPad(PL(i), 1));
	}

	begin("S02", "a pad a chr is standing on: the player lands beside it");
	world(0xf); setPos(chrBy(CHR_A)->prop, 500, 0);
	ROOT("teleport player 0 pad 2");
	CHECK(OK && moved(PL(0)) && distPad(PL(0), 2) > 39.9f, "player 0 is %.1f from the occupied pad", distPad(PL(0), 2));
	CHECK(!moved(chrBy(CHR_A)->prop), "the chr on the pad was moved");

	begin("S03", "a player already on the pad is not in its own way");
	world(0xf); setPos(PL(0), 0, 0);
	ROOT("teleport pad 1");
	CHECK(OK && distPad(PL(0), 1) < 0.1f, "player 0 was pushed %.1f off the pad it stood on", distPad(PL(0), 1));

	begin("S04", "the same line five times over never stacks and never loses a player");
	world(0xf);
	for (s32 k = 0; k < 5; k++) {
		ROOT("teleport players pad 1");
		CHECK(OK, "round %d refused someone: %.160s", k, s_log);
		for (s32 i = 0; i < MAX_PLAYERS; i++) {
			CHECK(distPad(PL(i), 1) < RING + 0.1f, "round %d: player %d drifted to %.1f from the pad", k, i, distPad(PL(i), 1));
			for (s32 j = i + 1; j < MAX_PLAYERS; j++) {
				CHECK(dist(PL(i), PL(j)) >= 39.9f, "round %d: players %d and %d are %.1f apart", k, i, j, dist(PL(i), PL(j)));
			}
		}
	}

	begin("S05", "a corridor that fits three: three move, the fourth is refused and stays");
	world(0xf); ROOT("teleport players pad 3");
	CHECK(nmoved() == 3, "%d moved, wanted 3 (%.200s)", nmoved(), s_log);
	CHECK(!OK && SAID("no clear spot for player 3 at pad 3") && SAID("3 of 4 players moved"), "said %.200s", s_log);
	CHECK(!moved(PL(3)), "the refused player was moved");

	begin("S06", "a closet that fits one: one moves, three stay");
	world(0xf); ROOT("teleport players pad 4");
	CHECK(nmoved() == 1 && moved(PL(0)) && !OK && SAID("1 of 4 players moved"), "%d moved; %.200s", nmoved(), s_log);

	begin("S07", "a closet with a chr in it: nobody moves");
	world(0xf); setPos(chrBy(CHR_A)->prop, 3025, 0);
	ROOT("teleport players pad 4");
	CHECK(nmoved() == 0 && !OK && SAID("0 of 4 players moved") && s_teleports == 0, "%d moved; %.200s", nmoved(), s_log);
	ROOT("teleport pad 4"); refused("teleport pad 4", "no clear spot for player 0 at pad 4");

	begin("S08", "a spot outside the level, or with air and no floor under it, is refused");
	world(0xf);
	ROOT("teleport pos 9000 0 9000"); refused("teleport pos 9000 0 9000", "no clear spot");
	ROOT("teleport players pad 6"); refused("teleport players pad 6", "0 of 4 players moved");
	ROOT("teleport pos 4100 0 50"); refused("teleport pos 4100 0 50", "no clear spot");
	ROOT("teleport players room 4"); refused("teleport players room 4", "0 of 4 players moved");
	ROOT("teleport player 2 pos -5000 0 0"); refused("teleport player 2 pos -5000 0 0", "no clear spot for player 2 at (-5000, 0, 0)");

	begin("S09", "gathering on a player: that one stays, the rest land beside");
	world(0xf);
	{
		char line[64];
		snprintf(line, sizeof(line), "teleport players chr %d", CHR_PLAYER(1));
		ROOT(line);
		CHECK(OK && !moved(PL(1)) && nmoved() == 3 && SAID("player 1 is the anchor, stays"), "%d moved; %.200s", nmoved(), s_log);
		for (s32 i = 0; i < MAX_PLAYERS; i++) {
			CHECK(i == 1 || dist(PL(i), PL(1)) < 70 + RING + 0.1f, "player %d is %.1f from player 1", i, dist(PL(i), PL(1)));
		}
	}

	begin("S10", "gathering on a chr: nobody in it, nobody in each other");
	world(0xf); ROOT("teleport players chr 10");
	CHECK(OK && nmoved() == 4 && !moved(chrBy(CHR_A)->prop), "%d moved; %.200s", nmoved(), s_log);

	begin("S11", "teleporting to yourself is a no-op that says so, not a refusal");
	world(0xf);
	{
		char line[64];
		snprintf(line, sizeof(line), "teleport chr %d", CHR_PLAYER(0));
		ROOT(line);
		CHECK(OK && nmoved() == 0 && s_teleports == 0 && SAID("is the anchor, stays"), "%.120s", s_log);
	}

	begin("S12", "a spectating player is a camera: it goes to the point untested, the bodies still spread");
	world(0xf); s_spectating[1] = 1; setPos(chrBy(CHR_A)->prop, 500, 0);
	ROOT("teleport players pad 2");
	CHECK(OK && nmoved() == 4 && distPad(PL(1), 2) < 0.1f, "the camera is %.1f from the pad; %.160s", distPad(PL(1), 2), s_log);

	begin("S13", "a room anchor is a point like any other");
	world(0xf); ROOT("teleport players room 1");
	CHECK(OK && nmoved() == 4, "%d moved; %.160s", nmoved(), s_log);
	world(0xf); ROOT("teleport players room 3");
	CHECK(nmoved() == 1 && !OK, "%d moved into the closet; %.160s", nmoved(), s_log);

	begin("S14", "a wide chr keeps players out of its whole radius");
	world(0xf); ROOT("teleport players chr 13");
	CHECK(OK && nmoved() == 4, "%d moved; %.160s", nmoved(), s_log);
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		CHECK(dist(PL(i), chrBy(CHR_BIG)->prop) >= 69.9f, "player %d is %.1f from a chr of radius 50", i, dist(PL(i), chrBy(CHR_BIG)->prop));
	}

	begin("S15", "chrs standing on the ring take those spots; players use the rest");
	world(0xf);
	setPos(chrBy(CHR_A)->prop, 0, 80);
	setPos(chrBy(CHR_B)->prop, 80, 0);
	ROOT("teleport players pad 1");
	CHECK(OK && nmoved() == 4, "%d moved; %.160s", nmoved(), s_log);

	begin("S16", "against a wall the ring's far half is gone; the near half still seats everyone");
	world(0xf); ROOT("teleport players pad 5");
	CHECK(nmoved() >= 3, "%d moved at the wall; %.200s", nmoved(), s_log);
	CHECK((nmoved() == 4) == OK, "ok flag %d with %d moved", s_origin.ok, nmoved());

	begin("S17", "a refusal in the middle does not end the list");
	world(0xf); s_spectating[3] = 1;
	setPos(PL(0), 3025, 0); // seat 0 holds the closet's one spot
	ROOT("teleport players pad 4");
	CHECK(distPad(PL(0), 4) < 0.1f, "seat 0 lost its spot");
	CHECK(!moved(PL(1)) && !moved(PL(2)) && SAID("no clear spot for player 1") && SAID("no clear spot for player 2"), "%.200s", s_log);
	CHECK(moved(PL(3)), "the camera in seat 3 never got its turn");
	CHECK(!OK, "two refusals were not flagged");

	begin("S19", "a chr with its back to a wall, approached from beyond the wall: there is room on its other sides");
	world(0xf); setPos(chrBy(CHR_A)->prop, 975, 0); setPos(PL(0), 2200, 0);
	ROOT("teleport chr 10");
	CHECK(OK && moved(PL(0)) && dist(PL(0), chrBy(CHR_A)->prop) < 70 + RING + 0.1f, "player 0: %.160s", s_log);
	world(0xf); setPos(chrBy(CHR_A)->prop, 975, 0); setPos(chrBy(CHR_B)->prop, 2200, 0);
	ROOT("place 11 chr 10");
	CHECK(OK && moved(chrBy(CHR_B)->prop), "chr 11: %.160s", s_log);

	begin("S18", "every seat in every order of arrival: four spots, no overlap");
	for (s32 mask = 1; mask < 16; mask++) {
		world(0xf);
		// start some of them already on and around the pad
		if (mask & 1) setPos(PL(0), 0, 0);
		if (mask & 2) setPos(PL(1), 0, 80);
		if (mask & 4) setPos(PL(2), 80, 0);
		if (mask & 8) setPos(PL(3), 0, -80);
		ROOT("teleport players pad 1");
		CHECK(OK, "start %x: someone refused: %.160s", mask, s_log);
		for (s32 i = 0; i < MAX_PLAYERS; i++) {
			CHECK(distPad(PL(i), 1) < RING + 0.1f, "start %x: player %d ended %.1f from the pad", mask, i, distPad(PL(i), 1));
		}
	}
}

static void place(void)
{
	static const char *const usage[] = { "place", "place ", "place pad 1", "place chr", "place chr pad 1", "place 10x pad 1", "place x10 pad 1", NULL };
	static const u32 flags[] = { 0, CHRHFLAG_WARPONSCREEN, CHRHFLAG_SPAWNONLYSURROUNDING, CHRHFLAG_WARPONSCREEN | CHRHFLAG_SPAWNONLYSURROUNDING };

	begin("P01", "place puts a chr on the anchor");
	world(0xf); ROOT("place 10 pad 1");
	CHECK(OK && nmoved() == 1 && distPad(chrBy(CHR_A)->prop, 1) < 0.1f && SAID("placed chr 10 at (0, 0, 0) room 1"), "%.120s", s_log);
	world(0xf); ROOT("place chr 10 pad 1");
	CHECK(OK && distPad(chrBy(CHR_A)->prop, 1) < 0.1f, "`place chr 10` is the same line: %.120s", s_log);

	begin("P02", "an occupied anchor: the chr lands beside whoever is there");
	world(0xf); setPos(PL(0), 0, 0);
	ROOT("place 10 pad 1");
	CHECK(OK && moved(chrBy(CHR_A)->prop) && !moved(PL(0)) && distPad(chrBy(CHR_A)->prop, 1) > 39.9f, "%.120s", s_log);

	begin("P03", "usage");
	for (s32 i = 0; usage[i]; i++) { world(0xf); ROOT(usage[i]); refused(usage[i], "place <chr> <anchor>"); }
	world(0xf); ROOT("place 10"); refused("place 10", "an anchor is");
	world(0xf); ROOT("place 10 pad 99"); refused("place 10 pad 99", "no such pad");

	begin("P04", "a player is not placed");
	world(0xf);
	{
		char line[64];
		snprintf(line, sizeof(line), "place %d pad 1", CHR_PLAYER(2));
		ROOT(line); refused(line, "is a player");
	}

	begin("P05", "a chr that is not there, and a dead one");
	world(0xf);
	ROOT("place 77 pad 1"); refused("place 77 pad 1", "no chr 77");
	ROOT("place -1 pad 1"); refused("place -1 pad 1", "no chr -1");
	ROOT("place 99999999999 pad 1"); refused("place 99999999999 pad 1", "no chr");
	ROOT("place 12 pad 1"); refused("place 12 pad 1", "chr 12 is dead");

	begin("P06", "the chr's own warp flags are lifted for the move and put back, moved or not");
	for (s32 i = 0; i < 4; i++) {
		const u32 other = 0x80000001u; // bits that are none of place's business
		world(0xf);
		chrBy(CHR_A)->hidden = flags[i] | other;
		ROOT("place 10 pad 1");
		CHECK(OK && distPad(chrBy(CHR_A)->prop, 1) < 0.1f, "flags %x: not placed: %.120s", flags[i], s_log);
		CHECK((s_chrmovehidden & (CHRHFLAG_WARPONSCREEN | CHRHFLAG_SPAWNONLYSURROUNDING)) == CHRHFLAG_WARPONSCREEN, "flags %x: the move saw %x", flags[i], s_chrmovehidden);
		CHECK(chrBy(CHR_A)->hidden == (flags[i] | other), "flags %x: left as %x", flags[i], chrBy(CHR_A)->hidden);
		setPos(chrBy(CHR_B)->prop, 3025, 0);
		ROOT("place 10 pad 4");
		CHECK(!OK && chrBy(CHR_A)->hidden == (flags[i] | other), "flags %x: a refusal left %x", flags[i], chrBy(CHR_A)->hidden);
	}

	begin("P07", "placing a chr on itself is a no-op that says so");
	world(0xf); ROOT("place 10 chr 10");
	CHECK(OK && nmoved() == 0 && s_chrmoves == 0 && SAID("is the anchor, stays"), "%.120s", s_log);

	begin("P08", "placing a chr on another lands beside it");
	world(0xf); ROOT("place 10 chr 11");
	CHECK(OK && moved(chrBy(CHR_A)->prop) && !moved(chrBy(CHR_B)->prop) && dist(chrBy(CHR_A)->prop, chrBy(CHR_B)->prop) < 70 + RING + 0.1f, "%.120s", s_log);

	begin("P09", "no clear spot: refused, and the chr is where it was");
	world(0xf); setPos(chrBy(CHR_B)->prop, 3025, 0);
	ROOT("place 10 pad 4"); refused("place 10 pad 4", "no clear spot for chr 10 at pad 4");
	ROOT("place 10 pos 9000 0 9000"); refused("place 10 pos 9000 0 9000", "no clear spot");
	ROOT("place 10 pad 6"); refused("place 10 pad 6", "no clear spot");

	begin("P10", "pos must be finite for place too");
	world(0xf);
	ROOT("place 10 pos nan 0 0"); refused("place 10 pos nan 0 0", "finite");
	ROOT("place 10 pos 0 0 inf"); refused("place 10 pos 0 0 inf", "finite");

	begin("P11", "a chr already on the anchor is not in its own way");
	world(0xf); setPos(chrBy(CHR_A)->prop, 0, 0);
	ROOT("place 10 pad 1");
	CHECK(OK && distPad(chrBy(CHR_A)->prop, 1) < 0.1f, "chr 10 was pushed %.1f off its own pad", distPad(chrBy(CHR_A)->prop, 1));

	begin("P12", "a squad of chrs placed on one pad spreads like players do");
	world(0xf);
	ROOT("place 10 pad 7"); CHECK(OK, "%.120s", s_log);
	ROOT("place 11 pad 7"); CHECK(OK, "%.120s", s_log);
	ROOT("place 13 pad 7"); CHECK(OK, "%.120s", s_log);
	ROOT("teleport players pad 7");
	CHECK(nmoved() >= 1, "nobody found room beside three chrs: %.200s", s_log);
}

int main(void)
{
	grammar();
	rights();
	targets();
	stacking();
	place();
	printf("\n%d checks, %d failed\n", s_checks, s_fails);
	return s_fails ? 1 : 0;
}
