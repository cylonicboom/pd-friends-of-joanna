/**
 * The console's world verbs: what fojo-tui's map reads and does.
 *
 *   state [from N]                 who is where, paged
 *   squad                          the issuer's side: health, shield, guns
 *   list rooms|pads|chrs [from N]  catalogs, paged
 *   teleport <anchor>              move the issuer's own player
 *   teleport player <n> <anchor>   move player n (root)
 *   teleport players <anchor>      move every seated player (root)
 *   place <chr> <anchor>           put a chr there now, no walking (root)
 *   order <chr> goto <anchor>      queue a step for a chr (chrorder.c)
 *   order <chr> wait               ... and hold when the queue is done
 *   order <chr> release            drop its orders; its ailist resumes
 *   order <chr>                    what it has queued
 *   order release all
 *
 * An anchor is the bar's spelling: `pad 0x..`, `chr 0x..`, `room 0x..`, or
 * `pos <x> <y> <z>`. Numbers take 0x or decimal.
 *
 * teleport and place never put a body inside another one. Each lands on the
 * anchor when the spot is clear and otherwise on the nearest clear spot in
 * the ring chrAdjustPosForSpawn walks - the test the game spawns players
 * with, which sees chrs, players and objects. `players` moves one seat at a
 * time, so each sees where the last one landed. No clear spot is a refusal:
 * that body stays where it was. A spectating player is a camera and is moved
 * without the test.
 *
 * Replies are lines, not JSON: the intercom wraps the whole reply in one
 * JSON string and the datagram is 4K, so a line format with no quoting
 * fits two or three times the rows. Anything that can outgrow a datagram
 * is paged: when a reply stops short its last line is `more <N>`, and the
 * same verb with `from <N>` carries on.
 *
 *   state:  `stage <num> me <playernum|-1> chrs <count>`, then one line per
 *           chr: `c <chrnum> <x> <y> <z> <room> <action> <side>[<order>]`
 *           side is `p<N>` for player N, else `f` friend / `h` hostile /
 *           `n` non-combatant, judged against the issuer's own player; order
 *           is `o` running orders, `w` holding after a wait.
 *   rooms:  `r <id> <x> <y> <z>` (the room's centre)
 *   pads:   `p <id> <room> <x> <y> <z>`
 *   chrs:   `c <chrnum> <body> <head> <team>`
 *   weapons: `w <num> <short name>` (the rest of the line is the name)
 *   squad:  `squad <frame> me <playernum|-1> side <c|a|->`, then one line per
 *           member: `s <playernum|-> <chrnum> <role> <body> <head> <wR> <wL>
 *           <aR> <aL> <cR> <cL> <health> <shield>`. role is `b` operative,
 *           `c` coop, `a` anti, `u` an ai buddy. w is a weaponnum (-1 for an
 *           empty hand), a the rounds loaded and c the clip, `-` where pd
 *           does not track them (buddies, empty hands). health and shield are
 *           per mille, the way healthbar.c reads them. The side is the
 *           issuer's: an anti sees the antis, anyone else the operative, the
 *           coops and the ai buddies. Never paged: a full squad is one page.
 *
 * Who may run what is netConAllowed's (netconsole.c). Which chrs a client
 * may order is decided here, in netConWorldMayOrder: a chr on the same team
 * as that client's own player, never a player. That is a placeholder for
 * the campaign's control model, which is not this file's to decide; root
 * and the intercom on the host may order any chr that is not a player.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#ifndef _WIN32
#include <strings.h>
#endif
#include <ultra64.h>
#include "types.h"
#include "constants.h"
#include "data.h"
#include "bss.h"
#include "game/atan2f.h"
#include "game/chraction.h"
#include "game/modspectate.h"
#include "game/pad.h"
#include "game/prop.h"
#include "game/player.h"
#include "game/playermgr.h"
#include "lib/collision.h"
#include "system.h"
#include "net/net.h"
#include "chrorder.h"
#include "game/game_0b0fd0.h"
#include "game/lang.h"

// what a reply may hold before it pages: the intercom's datagram is 4096
// and every '\n' doubles when the reply is JSON-escaped
#define NETCONWORLD_BUDGET 3300

static s32 s_worldUsed = 0;

// a refusal: the line is answered but did not run (ok=false on the intercom)
static void netConWorldNo(const char *fmt, ...)
{
	char tmp[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (netConOrigin()) {
		netConOrigin()->ok = 0;
	}
	netConPrintf("%s", tmp);
}

// one reply line, counted against the page budget; 0 when the page is full
static s32 netConWorldLine(const char *fmt, ...)
{
	char tmp[160];
	va_list ap;

	va_start(ap, fmt);
	const s32 n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);

	if (s_worldUsed + n + 2 > NETCONWORLD_BUDGET) {
		return 0;
	}
	s_worldUsed += n + 2;
	netConPrintf("%s", tmp);
	return 1;
}

// skip spaces; then if the next word is `word`, step over it and return 1
static s32 netConWorldEat(const char **p, const char *word)
{
	const char *s = *p;
	const size_t n = strlen(word);
	while (*s == ' ' || *s == '\t') {
		s++;
	}
	if (strncasecmp(s, word, n) == 0 && (s[n] == '\0' || s[n] == ' ' || s[n] == '\t')) {
		*p = s + n;
		return 1;
	}
	return 0;
}

static s32 netConWorldNum(const char **p, s32 *out)
{
	char *end;
	while (**p == ' ' || **p == '\t') {
		(*p)++;
	}
	const long v = strtol(*p, &end, 0);
	if (end == *p) {
		return 0;
	}
	*out = (s32)v;
	*p = end;
	return 1;
}

static s32 netConWorldFloat(const char **p, f32 *out)
{
	char *end;
	while (**p == ' ' || **p == '\t') {
		(*p)++;
	}
	const f32 v = strtof(*p, &end);
	if (end == *p) {
		return 0;
	}
	*out = v;
	*p = end;
	return 1;
}

// `from N` at the end of a paged verb; 0 when absent
static s32 netConWorldFrom(const char *arg)
{
	s32 from = 0;
	const char *p = arg;
	if (netConWorldEat(&p, "from")) {
		netConWorldNum(&p, &from);
	}
	return from < 0 ? 0 : from;
}

static s32 netConWorldInStage(void)
{
	if (chrsGetNumSlots() <= 0 || !g_Vars.players[0]) {
		netConWorldNo("not in a stage");
		return 0;
	}
	return 1;
}

static struct chrdata *netConWorldChr(s32 chrnum)
{
	for (s32 i = 0; i < chrsGetNumSlots(); i++) {
		if (chrslotGet(i)->chrnum == chrnum && chrslotGet(i)->prop) {
			return chrslotGet(i);
		}
	}
	return NULL;
}

/**
 * The player a line speaks for: a client's own player for a client's line,
 * else this machine's own player. -1 for a spectator or a dedicated host
 * with no pawn worth moving.
 */
static s32 netConWorldPlayerNum(void)
{
	const struct netconorigin *from = netConOrigin();

	if (from && from->kind == NETCON_CLIENT) {
		if (!from->cl || from->cl->playernum == NET_PLAYERNUM_SPECTATOR || !from->cl->player) {
			return -1;
		}
		return from->cl->playernum;
	}
	if (g_NetMode && g_NetLocalClient) {
		if (g_NetLocalClient->playernum == NET_PLAYERNUM_SPECTATOR || !g_NetLocalClient->player) {
			return -1;
		}
		return g_NetLocalClient->playernum;
	}
	return g_Vars.players[0] ? 0 : -1;
}

static struct chrdata *netConWorldPlayerChr(s32 pn)
{
	if (pn < 0 || pn >= MAX_PLAYERS || !g_Vars.players[pn] || !g_Vars.players[pn]->prop) {
		return NULL;
	}
	return g_Vars.players[pn]->prop->chr;
}

static char netConWorldSide(struct chrdata *me, struct chrdata *chr, s32 *playernum)
{
	*playernum = -1;
	if (chr->prop->type == PROPTYPE_PLAYER) {
		*playernum = playermgrGetPlayerNumByProp(chr->prop);
		return 'p';
	}
	if (chr->team & TEAM_NONCOMBAT) {
		return 'n';
	}
	if (me && chrCompareTeams(me, chr, COMPARE_FRIENDS)) {
		return 'f';
	}
	return 'h';
}

// the console spelling of an anchor, resolved to where it is
struct netconanchor {
	s32 kind; // CHRORDER_GOTO_* (pad, pos, chr)
	s32 id;
	struct coord pos;
	struct prop *prop; // a chr anchor's prop, for landing beside it
	s32 room;          // a pad's or a room's room; -1 for a chr and a pos
};

static s32 netConWorldAnchor(const char *arg, struct netconanchor *a)
{
	const char *p = arg;

	memset(a, 0, sizeof(*a));
	a->room = -1;

	if (netConWorldEat(&p, "pad")) {
		struct pad pad;
		if (!netConWorldNum(&p, &a->id) || !g_PadsFile || a->id < 0 || a->id >= g_PadsFile->numpads) {
			netConWorldNo("no such pad");
			return 0;
		}
		padUnpack(a->id, PADFIELD_POS | PADFIELD_ROOM, &pad);
		a->kind = CHRORDER_GOTO_PAD;
		a->pos = pad.pos;
		a->room = pad.room;
		return 1;
	}
	if (netConWorldEat(&p, "chr")) {
		struct chrdata *chr;
		if (!netConWorldNum(&p, &a->id) || !(chr = netConWorldChr(a->id))) {
			netConWorldNo("no such chr");
			return 0;
		}
		a->kind = CHRORDER_GOTO_CHR;
		a->pos = chr->prop->pos;
		a->prop = chr->prop;
		return 1;
	}
	if (netConWorldEat(&p, "room")) {
		if (!netConWorldNum(&p, &a->id) || !g_Rooms || a->id <= 0 || a->id >= g_Vars.roomcount) {
			netConWorldNo("no such room");
			return 0;
		}
		a->kind = CHRORDER_GOTO_POS;
		a->pos = g_Rooms[a->id].centre;
		a->room = a->id;
		return 1;
	}
	if (netConWorldEat(&p, "pos")) {
		if (!netConWorldFloat(&p, &a->pos.x) || !netConWorldFloat(&p, &a->pos.y) || !netConWorldFloat(&p, &a->pos.z)) {
			netConWorldNo("pos wants three numbers");
			return 0;
		}
		// strtof reads "nan" and "inf" as numbers; a body cannot stand there
		if (!isfinite(a->pos.x) || !isfinite(a->pos.y) || !isfinite(a->pos.z)) {
			netConWorldNo("pos wants three finite numbers");
			return 0;
		}
		a->kind = CHRORDER_GOTO_POS;
		return 1;
	}
	netConWorldNo("an anchor is pad <n>, chr <n>, room <n> or pos <x> <y> <z>");
	return 0;
}

void netConState(const char *arg)
{
	if (!netConWorldInStage()) {
		return;
	}

	const s32 from = netConWorldFrom(arg);
	const s32 pn = netConWorldPlayerNum();
	struct chrdata *me = netConWorldPlayerChr(pn >= 0 ? pn : 0);
	s32 count = 0;

	for (s32 i = 0; i < chrsGetNumSlots(); i++) {
		if (chrslotGet(i)->chrnum >= 0 && chrslotGet(i)->prop) {
			count++;
		}
	}

	s_worldUsed = 0;
	netConWorldLine("stage %d me %d chrs %d", g_StageNum, pn, count);

	for (s32 i = from; i < chrsGetNumSlots(); i++) {
		struct chrdata *chr = chrslotGet(i);
		if (chr->chrnum < 0 || !chr->prop) {
			continue;
		}
		s32 cpn;
		const char side = netConWorldSide(me, chr, &cpn);
		const char ord = chrOrderState(chr);
		char sidestr[8];
		if (side == 'p') {
			snprintf(sidestr, sizeof(sidestr), "p%d", cpn);
		} else {
			snprintf(sidestr, sizeof(sidestr), "%c%s", side, ord ? (ord == 'o' ? "o" : "w") : "");
		}
		if (!netConWorldLine("c %d %d %d %d %d %d %s", chr->chrnum,
					(s32)chr->prop->pos.x, (s32)chr->prop->pos.y, (s32)chr->prop->pos.z,
					chr->prop->rooms[0], chr->actiontype, sidestr)) {
			netConPrintf("more %d", i);
			return;
		}
	}
}

// per mille, clamped
static s32 netConWorldMille(f32 frac)
{
	if (frac <= 0.0f) {
		return 0;
	}
	if (frac >= 1.0f) {
		return 1000;
	}
	return (s32)(frac * 1000.0f + 0.5f);
}

static s32 netConWorldHealth(const struct chrdata *chr)
{
	if (chr->maxdamage <= 0.0f) {
		return 0;
	}
	return netConWorldMille((chr->maxdamage - chr->damage) / chr->maxdamage);
}

static s32 netConWorldClip(s32 weaponnum)
{
	struct inventory_ammo *ammo = weaponnum > WEAPON_UNARMED ? weaponGetAmmoByFunction(weaponnum, 0) : NULL;
	return ammo ? ammo->clipsize : 0;
}

static s32 netConWorldIsAnti(s32 pn)
{
	struct player *pl = g_Vars.players[pn];
	return pl && (g_Vars.antiplayers[pn] == pl || g_Vars.anti == pl);
}

static void netConWorldSquadPlayer(s32 pn)
{
	struct player *pl = g_Vars.players[pn];
	struct chrdata *chr = pl->prop->chr;
	char role = 'c';
	char ammo[2][8];
	char clip[2][8];
	s32 wep[2];

	if (netConWorldIsAnti(pn)) {
		role = 'a';
	} else if (pn == g_Vars.bondplayernum) {
		role = 'b';
	}

	wep[HAND_RIGHT] = pl->gunctrl.weaponnum;
	wep[HAND_LEFT] = pl->gunctrl.dualwielding ? pl->gunctrl.weaponnum : -1;

	for (s32 h = 0; h < 2; h++) {
		const s32 c = wep[h] >= 0 ? netConWorldClip(wep[h]) : 0;
		if (wep[h] < 0 || !pl->hands[h].inuse || c <= 0) {
			strcpy(ammo[h], "-");
			strcpy(clip[h], "-");
		} else {
			snprintf(ammo[h], sizeof(ammo[h]), "%d", pl->hands[h].loadedammo[0]);
			snprintf(clip[h], sizeof(clip[h]), "%d", c);
		}
	}

	netConWorldLine("s %d %d %c %d %d %d %d %s %s %s %s %d %d", pn, chr->chrnum, role,
		chr->bodynum, chr->headnum, wep[HAND_RIGHT], wep[HAND_LEFT],
		ammo[HAND_RIGHT], ammo[HAND_LEFT], clip[HAND_RIGHT], clip[HAND_LEFT],
		netConWorldHealth(chr), netConWorldMille(chr->cshield * 0.125f));
}

static void netConWorldSquadBuddy(struct chrdata *chr)
{
	s32 wep[2];

	for (s32 h = 0; h < 2; h++) {
		struct prop *held = chr->weapons_held[h];
		wep[h] = (held && held->weapon) ? held->weapon->weaponnum : -1;
	}

	netConWorldLine("s - %d u %d %d %d %d - - - - %d %d", chr->chrnum,
		chr->bodynum, chr->headnum, wep[HAND_RIGHT], wep[HAND_LEFT],
		netConWorldHealth(chr), netConWorldMille(chr->cshield * 0.125f));
}

/**
 * The squad strip's one read: the issuer's side in a single page. A slot
 * whose role is set but whose player is not seated yet (the accept frame,
 * fojo-coop-players) is skipped, not dereferenced.
 */
void netConSquad(const char *arg)
{
	(void)arg;

	if (!netConWorldInStage()) {
		return;
	}

	const s32 pn = netConWorldPlayerNum();
	s_worldUsed = 0;

	if (pn < 0 || !netConWorldPlayerChr(pn)) {
		netConWorldLine("squad %d me -1 side -", g_Vars.lvframenum);
		return;
	}

	const s32 anti = netConWorldIsAnti(pn);
	netConWorldLine("squad %d me %d side %c", g_Vars.lvframenum, pn, anti ? 'a' : 'c');

	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (!netConWorldPlayerChr(i) || netConWorldIsAnti(i) != anti) {
			continue;
		}
		netConWorldSquadPlayer(i);
	}

	if (!anti) {
		for (s32 i = 0; i < g_Vars.numaibuddies && i < ARRAYCOUNT(g_Vars.aibuddies); i++) {
			struct prop *prop = g_Vars.aibuddies[i];
			if (prop && prop->chr) {
				netConWorldSquadBuddy(prop->chr);
			}
		}
	}
}

void netConList(const char *arg)
{
	const char *p = arg;
	s32 i;

	if (!netConWorldInStage()) {
		return;
	}
	s_worldUsed = 0;

	if (netConWorldEat(&p, "rooms")) {
		const s32 from = netConWorldFrom(p);
		for (i = from > 1 ? from : 1; i < g_Vars.roomcount; i++) {
			const struct coord *c = &g_Rooms[i].centre;
			if (!netConWorldLine("r %d %d %d %d", i, (s32)c->x, (s32)c->y, (s32)c->z)) {
				netConPrintf("more %d", i);
				return;
			}
		}
	} else if (netConWorldEat(&p, "pads")) {
		const s32 from = netConWorldFrom(p);
		const s32 numpads = g_PadsFile ? g_PadsFile->numpads : 0;
		for (i = from; i < numpads; i++) {
			struct pad pad;
			padUnpack(i, PADFIELD_POS | PADFIELD_ROOM, &pad);
			if (!netConWorldLine("p %d %d %d %d %d", i, pad.room, (s32)pad.pos.x, (s32)pad.pos.y, (s32)pad.pos.z)) {
				netConPrintf("more %d", i);
				return;
			}
		}
	} else if (netConWorldEat(&p, "chrs")) {
		const s32 from = netConWorldFrom(p);
		for (i = from; i < chrsGetNumSlots(); i++) {
			struct chrdata *chr = chrslotGet(i);
			if (chr->chrnum < 0 || !chr->prop) {
				continue;
			}
			if (!netConWorldLine("c %d %d %d %d", chr->chrnum, chr->bodynum, chr->headnum, chr->team)) {
				netConPrintf("more %d", i);
				return;
			}
		}
	} else if (netConWorldEat(&p, "weapons")) {
		const s32 from = netConWorldFrom(p);
		for (i = from; i <= WEAPON_SUICIDEPILL; i++) {
			struct weapon *weapon = weaponFindById(i);
			char name[48];
			if (!weapon) {
				continue;
			}
			snprintf(name, sizeof(name), "%s", weapon->shortname ? langGet(weapon->shortname) : "");
			for (char *q = name; *q; q++) {
				if (*q == '\n' || *q == '\r') {
					*q = '\0';
					break;
				}
			}
			if (!name[0]) {
				continue; // a slot with no name is not a weapon anyone holds
			}
			if (!netConWorldLine("w %d %s", i, name)) {
				netConPrintf("more %d", i);
				return;
			}
		}
	} else {
		netConWorldNo("list rooms|pads|chrs|weapons [from <n>]");
	}
}

// a line from the terminal or the host's own chat line, not a client's or
// the intercom's
static s32 netConWorldIsRoot(void)
{
	const struct netconorigin *from = netConOrigin();
	return !from || from->kind == NETCON_ROOT;
}

/**
 * Is there room for a body at pos? chrAdjustPosForSpawn keeps the spot or
 * walks its ring of eight for a clear one, then a floor probe turns down a
 * spot over the void. pos and rooms come back as the spot.
 */
static s32 netConWorldFits(f32 radius, struct coord *pos, RoomNum *rooms, f32 angle)
{
	struct coord probe;
	RoomNum proberooms[8];
	f32 floory;
	u16 floorcol;

#if VERSION >= VERSION_NTSC_1_0
	if (!chrAdjustPosForSpawn(radius, pos, rooms, angle, true, false, false)) {
		return 0;
	}
#else
	if (!chrAdjustPosForSpawn(radius, pos, rooms, angle, true, false)) {
		return 0;
	}
#endif
	probe = *pos;
	roomsCopy(rooms, proberooms);
#if VERSION >= VERSION_NTSC_1_0
	return cdFindFloorRoomYColourFlagsAtPos(&probe, proberooms, &floory, &floorcol, NULL) > 0;
#else
	return cdFindFloorRoomYColourFlagsAtPos(&probe, proberooms, &floory, &floorcol) > 0;
#endif
}

/**
 * Where a body may stand at an anchor. A pad, a room centre and a pos are
 * the spot to try. A chr anchor is stood beside, not on: the two radii plus
 * a margin out from it, first on the side the body is coming from and then
 * round the chr an eighth of a turn at a time - a chr with its back to a
 * wall has no room on that side and plenty on the others. The body's own
 * perimeter is off for the test, or a body standing on the anchor would be
 * the thing in its way.
 *
 * pos and rooms come back as the spot. 0 when there is none.
 */
static s32 netConWorldClearSpot(struct prop *self, f32 radius, const struct netconanchor *a,
		struct coord *pos, RoomNum *rooms)
{
	s32 ok = 0;

	propSetPerimEnabled(self, false);

	if (a->prop) {
		const f32 tradius = a->prop->chr ? a->prop->chr->radius : 50.0f;
		const f32 dist = radius + tradius + 30.0f;
		const f32 dx = self->pos.x - a->prop->pos.x;
		const f32 dz = self->pos.z - a->prop->pos.z;
		f32 angle = (dx * dx + dz * dz > 0.000001f) ? atan2f(dx, dz) : 0;

		for (s32 i = 0; i < 8 && !ok; i++) {
			*pos = a->prop->pos;
			pos->x += sinf(angle) * dist;
			pos->z += cosf(angle) * dist;
			roomsCopy(a->prop->rooms, rooms);
			ok = netConWorldFits(radius, pos, rooms, angle);
			angle += 0.7852731347084f;
			if (angle >= M_BADTAU) {
				angle -= M_BADTAU;
			}
		}
	} else {
		*pos = a->pos;
		if (a->room >= 0) {
			rooms[0] = a->room;
			rooms[1] = -1;
		} else {
			// a bare pos: the rooms it is in, by the portal walk from here
			struct coord dst = *pos;
			func0f065e74(&self->pos, self->rooms, &dst, rooms);
		}
		ok = netConWorldFits(radius, pos, rooms, 0);
	}

	propSetPerimEnabled(self, true);
	return ok;
}

// what the anchor was, for a refusal line
static const char *netConWorldAnchorName(const struct netconanchor *a, char *buf, size_t len)
{
	if (a->prop) {
		snprintf(buf, len, "chr %d", a->id);
	} else if (a->kind == CHRORDER_GOTO_PAD) {
		snprintf(buf, len, "pad %d", a->id);
	} else if (a->room >= 0) {
		snprintf(buf, len, "room %d", a->id);
	} else {
		snprintf(buf, len, "(%d, %d, %d)", (s32)a->pos.x, (s32)a->pos.y, (s32)a->pos.z);
	}
	return buf;
}

/**
 * Move one player to an anchor: the primitive the bar's `!` uses
 * (modSpectateTeleport), after netConWorldClearSpot has found somewhere to
 * stand. On a host, a remote player is moved on the host and force-snapped
 * on its client the way a respawn is (UCMD_FL_FORCE*, forcetick), so the
 * client takes the host's position instead of overwriting it with its own.
 *
 * 1 moved (or already there), 0 refused; either way it says so.
 */
static s32 netConWorldTeleportPlayer(s32 pn, const struct netconanchor *a)
{
	struct chrdata *chr = netConWorldPlayerChr(pn);
	struct coord dst;
	RoomNum rooms[8];
	char where[48];
	s32 eye;
	const s32 camera = modSpectateIsOnForPlayer(pn);

	if (!chr) {
		netConWorldNo("teleport: no player %d", pn);
		return 0;
	}

	struct prop *prop = g_Vars.players[pn]->prop;

	if (a->prop == prop) {
		netConPrintf("teleport: player %d is the anchor, stays", pn);
		return 1;
	}

	if (camera) {
		// a camera: nothing to stand, nothing to collide
		dst = a->pos;
		eye = a->prop != NULL;
	} else if (netConWorldClearSpot(prop, chr->radius, a, &dst, rooms)) {
		// a chr's prop pos is an eye; a pad, a room and a pos are floors
		eye = a->prop != NULL;
	} else {
		netConWorldNo("teleport: no clear spot for player %d at %s", pn,
				netConWorldAnchorName(a, where, sizeof(where)));
		return 0;
	}

	const s32 oldpn = g_Vars.currentplayernum;
	setCurrentPlayerNum(pn);

	modSpectateTeleport(&dst, eye);

	// the cylinder other bodies collide with is a copy the player's own tick
	// refreshes. Bring it along now, or the next seat in a `players` line
	// is tested against where this one used to stand and lands inside it.
	if (!camera) {
		playerUpdatePerimInfo();
	}

#ifndef PLATFORM_N64
	if (g_NetMode == NETMODE_SERVER) {
		struct player *pl = g_Vars.currentplayer;
		pl->ucmd |= UCMD_FL_FORCEPOS | UCMD_FL_FORCEGROUND;
		if (pl->isremote && pl->client) {
			// a remote pawn stands where its client's snapshots say
			// (bwalkUpdateRemote), and a jump past its drift limit reads
			// as "snap back to the snapshot": the very next tick put it
			// back where it came from and the force went out carrying the
			// old spot. Until the client has taken the snap and acked it,
			// the snapshots say what the host says.
			for (s32 i = 0; i < NET_SNAPSHOT_COUNT; i++) {
				pl->client->inmove[i].pos = pl->prop->pos;
			}
			pl->client->forcetick = g_NetTick;
		}
	}
#endif

	const struct coord *at = &g_Vars.currentplayer->prop->pos;
	netConPrintf("teleported player %d to (%d, %d, %d) room %d", pn,
			(s32)at->x, (s32)at->y, (s32)at->z, g_Vars.currentplayer->prop->rooms[0]);
	setCurrentPlayerNum(oldpn);
	return 1;
}

/**
 * teleport <anchor>             the issuer's own player
 * teleport player <n> <anchor>  player n; root only
 * teleport players <anchor>     every seated player, seat order; root only
 */
void netConTeleport(const char *arg)
{
	struct netconanchor a;
	const char *p = arg;
	s32 pn = -1;
	s32 all = 0;

	if (!netConWorldInStage()) {
		return;
	}
	if (g_NetMode == NETMODE_CLIENT) {
		netConWorldNo("teleport: the host moves players");
		return;
	}

	if (netConWorldEat(&p, "players")) {
		all = 1;
	} else if (netConWorldEat(&p, "player")) {
		if (!netConWorldNum(&p, &pn) || (*p != '\0' && *p != ' ' && *p != '\t')) {
			netConWorldNo("teleport player <n> <anchor>");
			return;
		}
		if (pn < 0 || pn >= MAX_PLAYERS) {
			netConWorldNo("teleport: no player %d", pn);
			return;
		}
	}

	if ((all || pn >= 0) && !netConWorldIsRoot()) {
		netConWorldNo("teleport: moving someone else is the host's own call");
		return;
	}

	if (!netConWorldAnchor(p, &a)) {
		return;
	}

	if (all) {
		s32 seated = 0;
		s32 moved = 0;
		for (s32 i = 0; i < MAX_PLAYERS; i++) {
			if (netConWorldPlayerChr(i)) {
				seated++;
				moved += netConWorldTeleportPlayer(i, &a);
			}
		}
		if (moved < seated) {
			netConWorldNo("teleport: %d of %d players moved", moved, seated);
		}
		return;
	}

	if (pn < 0) {
		pn = netConWorldPlayerNum();
		if (pn < 0 || !netConWorldPlayerChr(pn)) {
			netConWorldNo("teleport: no player of yours to move");
			return;
		}
	}

	netConWorldTeleportPlayer(pn, &a);
}

/**
 * place <chr> <anchor>: put a chr at an anchor now. order ... goto walks it
 * there; this does not. The move is chrMoveToPos, the one a setup's ailist
 * warps a chr with, at a spot netConWorldClearSpot has already cleared - so
 * the chr's own warp flags (off screen only, surrounding spots only) are
 * lifted for the call and put back. Root only: the verb is a floor verb and
 * this checks again.
 */
void netConPlace(const char *arg)
{
	const char *p = arg;
	struct netconanchor a;
	struct coord dst;
	RoomNum rooms[8];
	char where[48];
	s32 chrnum;

	if (!netConWorldInStage()) {
		return;
	}
	if (g_NetMode == NETMODE_CLIENT) {
		netConWorldNo("place: the host runs the chrs");
		return;
	}
	if (!netConWorldIsRoot()) {
		netConWorldNo("place: the host's own call");
		return;
	}

	netConWorldEat(&p, "chr");
	if (!netConWorldNum(&p, &chrnum) || (*p != '\0' && *p != ' ' && *p != '\t')) {
		netConWorldNo("place <chr> <anchor>");
		return;
	}
	struct chrdata *chr = netConWorldChr(chrnum);
	if (!chr) {
		netConWorldNo("place: no chr %d", chrnum);
		return;
	}
	if (chr->prop->type != PROPTYPE_CHR) {
		netConWorldNo("place: chr %d is a player (teleport player <n> moves one)", chrnum);
		return;
	}
	if (chrIsDead(chr)) {
		netConWorldNo("place: chr %d is dead", chrnum);
		return;
	}
	if (!netConWorldAnchor(p, &a)) {
		return;
	}
	if (a.prop == chr->prop) {
		netConPrintf("place: chr %d is the anchor, stays", chrnum);
		return;
	}
	if (!netConWorldClearSpot(chr->prop, chr->radius, &a, &dst, rooms)) {
		netConWorldNo("place: no clear spot for chr %d at %s", chrnum,
				netConWorldAnchorName(&a, where, sizeof(where)));
		return;
	}

	const u32 warpflags = chr->hidden & (CHRHFLAG_WARPONSCREEN | CHRHFLAG_SPAWNONLYSURROUNDING);
	chr->hidden = (chr->hidden & ~CHRHFLAG_SPAWNONLYSURROUNDING) | CHRHFLAG_WARPONSCREEN;
	const s32 moved = chrMoveToPos(chr, &dst, rooms, chrGetInverseTheta(chr), false);
	chr->hidden = (chr->hidden & ~(CHRHFLAG_WARPONSCREEN | CHRHFLAG_SPAWNONLYSURROUNDING)) | warpflags;

	if (!moved) {
		netConWorldNo("place: no clear spot for chr %d at %s", chrnum,
				netConWorldAnchorName(&a, where, sizeof(where)));
		return;
	}
	netConPrintf("placed chr %d at (%d, %d, %d) room %d", chrnum,
			(s32)chr->prop->pos.x, (s32)chr->prop->pos.y, (s32)chr->prop->pos.z, chr->prop->rooms[0]);
}

static s32 netConWorldMayOrder(struct chrdata *chr)
{
	const struct netconorigin *from = netConOrigin();

	if (chr->prop->type != PROPTYPE_CHR) {
		netConWorldNo("order: chr %d is a player", chr->chrnum);
		return 0;
	}
	if (from && from->kind == NETCON_CLIENT) {
		struct chrdata *me = netConWorldPlayerChr(netConWorldPlayerNum());
		if (!me || !chrCompareTeams(me, chr, COMPARE_FRIENDS)) {
			netConWorldNo("order: chr %d is not on your side", chr->chrnum);
			return 0;
		}
	}
	return 1;
}

void netConOrder(const char *arg)
{
	const char *p = arg;
	char why[80];
	s32 chrnum;

	if (!netConWorldInStage()) {
		return;
	}
	if (g_NetMode == NETMODE_CLIENT) {
		netConWorldNo("order: the host runs the chrs");
		return;
	}

	if (netConWorldEat(&p, "release")) {
		if (netConWorldEat(&p, "all")) {
			chrOrderReleaseAll();
			netConPrintf("order: every chr is back on its ailist");
			return;
		}
	}

	p = arg;
	netConWorldEat(&p, "chr");
	if (!netConWorldNum(&p, &chrnum)) {
		netConWorldNo("order <chr> goto <anchor> | wait | release   (order release all)");
		return;
	}
	struct chrdata *chr = netConWorldChr(chrnum);
	if (!chr) {
		netConWorldNo("order: no chr %d", chrnum);
		return;
	}
	if (!netConWorldMayOrder(chr)) {
		return;
	}

	if (netConWorldEat(&p, "goto")) {
		struct netconanchor a;
		struct chrorderstep step;
		if (!netConWorldAnchor(p, &a)) {
			return;
		}
		memset(&step, 0, sizeof(step));
		step.kind = (u8)a.kind;
		step.pad = a.id;
		step.target = a.id;
		step.pos = a.pos;
		if (chrOrderPush(chr, &step, why, sizeof(why))) {
			netConPrintf("order: chr %d %s", chrnum, why);
		} else {
			netConWorldNo("order: chr %d %s", chrnum, why);
		}
	} else if (netConWorldEat(&p, "wait")) {
		struct chrorderstep step;
		memset(&step, 0, sizeof(step));
		step.kind = CHRORDER_WAIT;
		if (chrOrderPush(chr, &step, why, sizeof(why))) {
			netConPrintf("order: chr %d %s, holds when done", chrnum, why);
		} else {
			netConWorldNo("order: chr %d %s", chrnum, why);
		}
	} else if (netConWorldEat(&p, "release")) {
		netConPrintf(chrOrderRelease(chr) ? "order: chr %d back on its ailist" : "order: chr %d had no orders", chrnum);
	} else {
		const char st = chrOrderState(chr);
		netConPrintf("order: chr %d %s, %d step%s queued", chrnum,
				st == 'o' ? "under orders" : st == 'w' ? "holding" : "on its ailist",
				chrOrderCount(chr), chrOrderCount(chr) == 1 ? "" : "s");
	}
}
