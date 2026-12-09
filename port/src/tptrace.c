// TEMPORARY: the teleport trace. See tptrace.h. Every line starts "TP ".
//
// Always: once a second, where every player and buddy is; any of them moving
// more than 100 units in one tick; every forced move of a player.
// While a window is open (a teleport state on any player, a death, a forced
// move; held 10 s past the last of them): every tick during the teleport, six
// times a second after it; every forced move of anyone with every spot the
// spawn check looked at and why it took or refused it.
// --no-tptrace turns it off.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <ultra64.h>
#include "platform.h"
#include "constants.h"
#include "data.h"
#include "bss.h"
#include "types.h"
#include "game/bg.h"
#include "game/chr.h"
#include "game/inv.h"
#include "game/pad.h"
#include "game/playermgr.h"
#include "game/prop.h"
#include "lib/model.h"
#include "system.h"
#include "tptrace.h"

#define TP_HOLD   600  // ticks the window stays open after the last trigger
#define TP_JUMP   100.0f
#define TP_MAXENT (MAX_PLAYERS + MAX_AIBUDDIES)

s32 g_TpTraceDetail = 0;

static s32 s_enabled = -1;
static s32 s_window = 0;
static s32 s_tick = 0;
static u8 s_lasttele[MAX_PLAYERS];
static u8 s_lastdead[MAX_PLAYERS];
static struct coord s_lastpos[TP_MAXENT];
static bool s_haslast[TP_MAXENT];
static s32 s_laststage = -1;

static bool tpEnabled(void)
{
	if (s_enabled < 0) {
		s_enabled = sysArgCheck("--no-tptrace") ? 0 : 1;
		sysLogPrintf(LOG_NOTE, "TP trace %s", s_enabled ? "on (--no-tptrace turns it off)" : "off");
	}
	return s_enabled && g_StageNum != STAGE_CITRAINING && g_StageNum < STAGE_TITLE;
}

bool tpTraceOn(void)
{
	return tpEnabled() && s_window > 0;
}

void tpTraceLog(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	if (!tpEnabled()) return;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	sysLogPrintf(LOG_NOTE, "TP t=%d f=%d %s", s_tick, g_Vars.lvframe60, buf);
}

void tpTraceOpen(const char *why)
{
	if (!tpEnabled()) return;
	if (s_window <= 0) {
		tpTraceLog("WINDOW OPEN: %s", why);
	}
	s_window = TP_HOLD;
}

static s32 tpInRoom(struct coord *pos)
{
	RoomNum inrooms[21];
	RoomNum aboverooms[21];
	RoomNum bestroom;
	bgFindRoomsByPos(pos, inrooms, aboverooms, 20, &bestroom);
	return inrooms[0];
}

static const char *tpRole(s32 i)
{
	if (g_Vars.players[i] == g_Vars.bond) return "operative";
	if (i < MAX_PLAYERS && g_Vars.coopplayers[i] == g_Vars.players[i]) return "coop";
	if (i < MAX_PLAYERS && g_Vars.antiplayers[i] == g_Vars.players[i]) return "anti";
	return "player";
}

void tpTraceDisk(const char *when)
{
	if (!tpEnabled() || g_StageNum != STAGE_DEEPSEA) return;
	for (s32 i = 0; i < PLAYERCOUNT(); i++) {
		struct player *pl = g_Vars.players[i];
		if (!pl || !pl->prop) continue;
		s32 prev = g_Vars.currentplayernum;
		setCurrentPlayerNum(i);
		s32 has = invHasSingleWeaponOrProp(WEAPON_BACKUPDISK);
		setCurrentPlayerNum(prev);
		s32 childdisk = 0, deleting = 0;
		for (struct prop *c = pl->prop->child; c; c = c->next) {
			if (c->obj && c->obj->type == OBJTYPE_WEAPON && c->weapon->weaponnum == WEAPON_BACKUPDISK) {
				childdisk++;
				if (c->obj->hidden & OBJHFLAG_DELETING) deleting++;
			}
		}
		tpTraceLog("DISK %s: P%d inventory=%d child objects=%d marked deleting=%d", when, i, has, childdisk, deleting);
	}
}

static void tpPlayerLine(s32 i, const char *tag)
{
	struct player *pl = g_Vars.players[i];
	struct prop *p;
	struct coord root = {0, 0, 0};
	if (!pl || !pl->prop) return;
	p = pl->prop;
	if (p->chr && p->chr->model) modelGetRootPosition(p->chr->model, &root);
	s32 anim = -1, absol = -1, act = -1;
	f32 cground = 0, cmanground = 0;
	if (p->chr) {
		act = p->chr->actiontype;
		cground = p->chr->ground;
		cmanground = p->chr->manground;
		if (p->chr->model && p->chr->model->anim) {
			anim = p->chr->model->anim->animnum;
			absol = (g_Anims[anim].flags & ANIMFLAG_ABSOLUTETRANSLATION) != 0;
		}
	}
	tpTraceLog("%s P%d body: anim=0x%04x absolute-translation=%d act=%d chr ground=%.1f manground=%.1f", tag, i, anim, absol, act, cground, cmanground);
	tpTraceLog("%s P%d %s pos=(%.1f,%.1f,%.1f) rooms=%d,%d,%d inroom=%d ground=%.1f manground=%.1f floorroom=%d cam=%d tele=%d telepad=0x%x tickmode=%d dead=%d body=%d bodyroot=(%.1f,%.1f,%.1f) hidden=0x%08x",
			tag, i, tpRole(i), p->pos.x, p->pos.y, p->pos.z, p->rooms[0], p->rooms[0] == -1 ? -1 : p->rooms[1],
			(p->rooms[0] == -1 || p->rooms[1] == -1) ? -1 : p->rooms[2], tpInRoom(&p->pos),
			pl->vv_ground, pl->vv_manground, pl->floorroom, pl->cameramode, pl->teleportstate, pl->teleportpad,
			g_Vars.tickmode, pl->isdead, pl->haschrbody, root.x, root.y, root.z, p->chr ? p->chr->hidden : 0);
}

static void tpBuddyLine(s32 i, const char *tag)
{
	struct prop *b = g_Vars.aibuddies[i];
	struct prop *op = (g_Vars.bond && g_Vars.bond->prop) ? g_Vars.bond->prop : NULL;
	f32 dist = -1;
	if (!b || !b->chr) return;
	if (op) {
		f32 dx = b->pos.x - op->pos.x, dy = b->pos.y - op->pos.y, dz = b->pos.z - op->pos.z;
		dist = sqrtf(dx * dx + dy * dy + dz * dz);
	}
	tpTraceLog("%s B%d chr=%d pos=(%.1f,%.1f,%.1f) rooms=%d,%d inroom=%d ground=%.1f act=%d hidden=0x%08x chrflags=0x%08x from-operative=%.0f",
			tag, i, b->chr->chrnum, b->pos.x, b->pos.y, b->pos.z, b->rooms[0], b->rooms[0] == -1 ? -1 : b->rooms[1],
			tpInRoom(&b->pos), b->chr->ground, b->chr->actiontype, b->chr->hidden, b->chr->chrflags, dist);
}

static void tpEveryone(const char *tag)
{
	for (s32 i = 0; i < PLAYERCOUNT(); i++) tpPlayerLine(i, tag);
	for (s32 i = 0; i < MAX_AIBUDDIES; i++) tpBuddyLine(i, tag);
}

void tpTraceSpot(const char *what, s32 ring, s32 i, struct coord *pos, s32 room, bool reachable, f32 ground, bool clear, struct prop *obstacle, bool floorok, bool taken)
{
	char ob[64] = "";
	if (!tpEnabled() || !g_TpTraceDetail) return;
	if (obstacle) {
		if ((obstacle->type == PROPTYPE_CHR || obstacle->type == PROPTYPE_PLAYER) && obstacle->chr) {
			snprintf(ob, sizeof(ob), " blocked-by=%s chr %d", obstacle->type == PROPTYPE_PLAYER ? "player" : "chr", obstacle->chr->chrnum);
		} else {
			snprintf(ob, sizeof(ob), " blocked-by=prop type %d", obstacle->type);
		}
	}
	tpTraceLog("    spot %s ring=%d i=%d (%.1f,%.1f,%.1f) room=%d inroom=%d reachable=%d ground=%.1f clear=%d%s floorok=%d -> %s",
			what, ring, i, pos->x, pos->y, pos->z, room, tpInRoom(pos), reachable, ground, clear, ob, floorok,
			taken ? "TAKEN" : "no");
}

void tpTraceTick(void)
{
	bool teleporting = false;
	bool jumped = false;

	if (!tpEnabled()) return;

	if (s_laststage != g_StageNum) {
		s_laststage = g_StageNum;
		s_tick = 0;
		s_window = 0;
		memset(s_haslast, 0, sizeof(s_haslast));
		memset(s_lasttele, 0, sizeof(s_lasttele));
		memset(s_lastdead, 0, sizeof(s_lastdead));
		tpTraceLog("STAGE 0x%02x players=%d numaibuddies=%d isteam=%d difficulty=%d lives=%d", g_StageNum, PLAYERCOUNT(),
				g_Vars.numaibuddies, g_MissionConfig.isteam, g_MissionConfig.difficulty, g_MissionConfig.lives);
	}

	if (g_Vars.lvupdate240 <= 0) return;
	s_tick++;

	for (s32 i = 0; i < PLAYERCOUNT() && i < MAX_PLAYERS; i++) {
		struct player *pl = g_Vars.players[i];
		if (!pl || !pl->prop) continue;

		if (pl->teleportstate != s_lasttele[i]) {
			struct pad pad;
			tpTraceOpen("a player's teleport state changed");
			if (pl->teleportstate == TELEPORTSTATE_PREENTER && pl->teleportpad > 0) {
				padUnpack(pl->teleportpad, PADFIELD_POS | PADFIELD_ROOM, &pad);
				tpTraceLog("TELEPORT P%d state %d -> %d (1 pre-enter, 2 entering, 3 white, 4 exiting, 0 done) camera pad=0x%x at (%.1f,%.1f,%.1f) room=%d",
						i, s_lasttele[i], pl->teleportstate, pl->teleportpad, pad.pos.x, pad.pos.y, pad.pos.z, pad.room);
			} else {
				tpTraceLog("TELEPORT P%d state %d -> %d", i, s_lasttele[i], pl->teleportstate);
			}
			if (pl->teleportstate == TELEPORTSTATE_INACTIVE) {
				tpPlayerLine(i, "REMATERIALIZED");
				tpTraceDisk("after teleport");
			}
			tpEveryone(pl->teleportstate == TELEPORTSTATE_INACTIVE ? "at-done" : "at-change");
			s_lasttele[i] = pl->teleportstate;
		}

		if (pl->isdead != s_lastdead[i]) {
			tpTraceOpen(pl->isdead ? "a player died" : "a player came back");
			tpTraceLog("%s P%d", pl->isdead ? "DIED" : "ALIVE AGAIN", i);
			tpPlayerLine(i, pl->isdead ? "at-death" : "at-respawn");
			tpTraceDisk(pl->isdead ? "at death" : "at respawn");
			s_lastdead[i] = pl->isdead;
		}

		if (pl->teleportstate != TELEPORTSTATE_INACTIVE || g_Vars.tickmode == TICKMODE_WARP) {
			teleporting = true;
			s_window = TP_HOLD;
		}
	}

	// anyone moving further than a body can in one tick
	for (s32 e = 0; e < TP_MAXENT; e++) {
		struct prop *p = NULL;
		if (e < MAX_PLAYERS) {
			if (e < PLAYERCOUNT() && g_Vars.players[e]) p = g_Vars.players[e]->prop;
		} else {
			p = g_Vars.aibuddies[e - MAX_PLAYERS];
		}
		if (!p) {
			s_haslast[e] = false;
			continue;
		}
		if (s_haslast[e]) {
			f32 dx = p->pos.x - s_lastpos[e].x, dy = p->pos.y - s_lastpos[e].y, dz = p->pos.z - s_lastpos[e].z;
			f32 d = sqrtf(dx * dx + dy * dy + dz * dz);
			if (d > TP_JUMP) {
				if (!jumped) tpTraceOpen("someone moved more than 100 units in a tick");
				jumped = true;
				tpTraceLog("JUMP %s%d moved %.1f in one tick: (%.1f,%.1f,%.1f) -> (%.1f,%.1f,%.1f) rooms=%d inroom=%d",
						e < MAX_PLAYERS ? "P" : "B", e < MAX_PLAYERS ? e : e - MAX_PLAYERS, d,
						s_lastpos[e].x, s_lastpos[e].y, s_lastpos[e].z, p->pos.x, p->pos.y, p->pos.z, p->rooms[0], tpInRoom(&p->pos));
			}
		}
		s_lastpos[e] = p->pos;
		s_haslast[e] = true;
	}

	if (s_window > 0) {
		if (teleporting || jumped || s_tick % 10 == 0) {
			tpEveryone(teleporting ? "tele" : "win");
		}
		if (!teleporting) {
			s_window -= g_Vars.lvupdate60 > 0 ? g_Vars.lvupdate60 : 1;
			if (s_window <= 0) {
				tpTraceLog("WINDOW CLOSED");
			}
		}
	} else if (s_tick % 60 == 0) {
		tpEveryone("1hz");
	}
}
