/**
 * --netprobe / Net.Probe: lines that say what happened to a loose weapon or a
 * thrown thing, on the host and on every client, so the two logs can be laid
 * side by side by syncid. Off by default; nothing is read back from it.
 *
 * Written for two Team Missions reports (2026-12-11): guards dropping a gun
 * twice, and throwables that appear in mid-air and never move.
 *
 * Every line is `NETPROBE <event> tick=<net tick> f=<lvframe60> side=<h|c> ...`
 * in pd.log, and a `probe` line in --netdiag when that is open. A prop is
 * always described the same way (netProbeProp):
 *
 *   sid=<syncid, 0 = local only> idx=<slot in g_Vars.props> type=<proptype>
 *   wpn=<weaponnum|-1> model=<hex> par=<parent proptype|-1> proj=<0|1>
 *   emb=<0|1> pos=(x,y,z) spd=(x,y,z)
 *
 * Events:
 *   death     chrBeginDeath reached its drop block: the chr and what it holds
 *   drop      objSetDropped: who let go of what, and why (droptype)
 *   throw     a player's thrown projectile was built here (never on a client)
 *   throw2    bgunCreateThrownProjectile2 built one (players, sims, pd.grenade)
 *   throw_cl  a client asked to build one and left it to the host
 *   spawn_tx  host, netSyncPropSpawn: sent | dedup | keptlocal
 *   spawn_rx  client, SVC_PROP_SPAWN: replace (we held that syncid) | made |
 *             dropped badmodel | dropped slotsfull
 *   move_tx   host, SVC_PROP_MOVE for a weapon/obj: the first few per syncid
 *   move_rx   client, the same: the first few per syncid, and whether the
 *             obj/projectile body was applied
 *   loose     once a second: every weapon prop lying in the world and every
 *             obj in projectile motion. `still=<ticks>` is how long since
 *             projectileTick last ran for it here: a thing that hangs in the
 *             air has proj=1 and a `still` that keeps growing.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "types.h"
#include "constants.h"
#include "data.h"
#include "bss.h"
#include "game/chr.h"
#include "game/chraction.h"
#include "system.h"
#include "config.h"
#include "net/net.h"
#include "net/netprop.h"

s32 g_NetProbe = 0;

#define PROBE_FIRSTN_SLOTS 4096
#define PROBE_MAXPROPS 4096
#define PROBE_LOOSE_MAX 48

static u8 s_probeTx[PROBE_FIRSTN_SLOTS];
static u8 s_probeRx[PROBE_FIRSTN_SLOTS];
static u32 s_probeProjTick[PROBE_MAXPROPS]; // net tick projectileTick last ran, by prop slot
static u32 s_probeNextLoose = 0;

void netProbeInit(void)
{
	configRegisterInt("Net.Probe", &g_NetProbe, 0, 1);
	if (sysArgCheck("--netprobe")) {
		g_NetProbe = 1;
	}
}

void netProbeStageReset(void)
{
	memset(s_probeTx, 0, sizeof(s_probeTx));
	memset(s_probeRx, 0, sizeof(s_probeRx));
	memset(s_probeProjTick, 0, sizeof(s_probeProjTick));
	s_probeNextLoose = 0;
}

void netProbef(const char *ev, const char *fmt, ...)
{
	char body[400];
	va_list ap;

	if (!g_NetProbe || g_NetMode == NETMODE_NONE) {
		return;
	}
	va_start(ap, fmt);
	vsnprintf(body, sizeof(body), fmt, ap);
	va_end(ap);
	sysLogPrintf(LOG_NOTE, "NETPROBE %s tick=%u f=%d side=%c %s", ev, g_NetTick, (s32)g_Vars.lvframe60,
			g_NetMode == NETMODE_SERVER ? 'h' : 'c', body);
	netDiagLogf("probe", "%s f=%d side=%c %s", ev, (s32)g_Vars.lvframe60,
			g_NetMode == NETMODE_SERVER ? 'h' : 'c', body);
}

static struct projectile *netProbeProjectile(const struct prop *prop)
{
	if (!prop || !prop->obj || (prop->type != PROPTYPE_OBJ && prop->type != PROPTYPE_WEAPON)) {
		return NULL;
	}
	if ((prop->obj->hidden & OBJHFLAG_EMBEDDED) && prop->obj->embedment) {
		return prop->obj->embedment->projectile;
	}
	if (prop->obj->hidden & OBJHFLAG_PROJECTILE) {
		return prop->obj->projectile;
	}
	return NULL;
}

const char *netProbeProp(const struct prop *prop, char *buf, u32 len)
{
	const struct projectile *pj;
	s32 idx = -1;
	s32 wpn = -1;
	s32 model = -1;
	s32 emb = 0;

	if (!prop) {
		snprintf(buf, len, "sid=0 idx=-1 (no prop)");
		return buf;
	}
	if (g_Vars.props && prop >= g_Vars.props && prop < g_Vars.props + g_Vars.maxprops) {
		idx = (s32)(prop - g_Vars.props);
	}
	if (prop->obj && (prop->type == PROPTYPE_OBJ || prop->type == PROPTYPE_WEAPON)) {
		model = prop->obj->modelnum;
		emb = (prop->obj->hidden & OBJHFLAG_EMBEDDED) ? 1 : 0;
		if (prop->obj->type == OBJTYPE_WEAPON) {
			wpn = prop->weapon->weaponnum;
		}
	}
	pj = netProbeProjectile(prop);
	snprintf(buf, len, "sid=%u idx=%d type=%d wpn=%d model=0x%x par=%d proj=%d emb=%d pos=(%.0f,%.0f,%.0f) spd=(%.2f,%.2f,%.2f)",
			(u32)prop->syncid, idx, (s32)prop->type, wpn, model,
			prop->parent ? (s32)prop->parent->type : -1, pj ? 1 : 0, emb,
			prop->pos.x, prop->pos.y, prop->pos.z,
			pj ? pj->speed.x : 0.0f, pj ? pj->speed.y : 0.0f, pj ? pj->speed.z : 0.0f);
	return buf;
}

/** 1 for the first `n` calls with this syncid on this side of the wire. */
s32 netProbeFirstN(u32 syncid, s32 rx, s32 n)
{
	u8 *slot = rx ? &s_probeRx[syncid % PROBE_FIRSTN_SLOTS] : &s_probeTx[syncid % PROBE_FIRSTN_SLOTS];

	if (!g_NetProbe || *slot >= n) {
		return 0;
	}
	(*slot)++;
	return 1;
}

void netProbeDrop(struct prop *prop, u32 droptype)
{
	char pb[240];
	const struct prop *parent;
	s32 chrnum = -1, hand = -1, dead = -1;
	u32 chrsid = 0;

	if (!g_NetProbe || g_NetMode == NETMODE_NONE || !prop) {
		return;
	}
	parent = prop->parent;
	if (parent && parent->type == PROPTYPE_CHR && parent->chr) {
		const struct chrdata *chr = parent->chr;
		chrnum = chr->chrnum;
		chrsid = parent->syncid;
		dead = chrIsDead((struct chrdata *)chr) ? 1 : 0;
		for (s32 h = 0; h < 3; h++) {
			if (chr->weapons_held[h] == prop) {
				hand = h;
			}
		}
	} else if (parent && parent->type == PROPTYPE_PLAYER) {
		chrsid = parent->syncid;
	}
	netProbef("drop", "droptype=%u chr=%d chrsid=%u hand=%d dead=%d %s%s", droptype, chrnum, chrsid, hand, dead,
			netProbeProp(prop, pb, sizeof(pb)), netDropIsTwin(prop, parent) ? " twin=reaped" : "");
}

void netProbeDeath(struct chrdata *chr)
{
	if (!g_NetProbe || g_NetMode == NETMODE_NONE || !chr) {
		return;
	}
	netProbef("death", "chr=%d chrsid=%u held0=%d held1=%d aibot=%d",
			(s32)chr->chrnum, chr->prop ? (u32)chr->prop->syncid : 0u,
			chr->weapons_held[0] ? (s32)chr->weapons_held[0]->syncid : -1,
			chr->weapons_held[1] ? (s32)chr->weapons_held[1]->syncid : -1,
			chr->aibot ? 1 : 0);
}

void netProbeProjTicked(struct prop *prop)
{
	if (g_NetProbe && prop && g_Vars.props && prop >= g_Vars.props && prop < g_Vars.props + g_Vars.maxprops) {
		const s32 idx = (s32)(prop - g_Vars.props);
		if (idx < PROBE_MAXPROPS) {
			s_probeProjTick[idx] = g_NetTick ? g_NetTick : 1;
		}
	}
}

/** Every frame (netEndFrame). Once a second, in a stage: what lies loose. */
void netProbeTick(void)
{
	char pb[240];
	s32 lines = 0;

	if (!g_NetProbe || g_NetMode == NETMODE_NONE || !g_Vars.props
			|| g_StageNum == STAGE_TITLE || g_StageNum == STAGE_CITRAINING
			|| g_NetTick < s_probeNextLoose) {
		return;
	}
	s_probeNextLoose = g_NetTick + 60u;

	for (s32 i = 0; i < g_Vars.maxprops && lines < PROBE_LOOSE_MAX; i++) {
		struct prop *prop = &g_Vars.props[i];
		const struct projectile *pj;
		s32 still = -1;

		if (!prop->obj || prop->parent || (prop->type != PROPTYPE_WEAPON && prop->type != PROPTYPE_OBJ)) {
			continue;
		}
		pj = netProbeProjectile(prop);
		if (prop->type == PROPTYPE_OBJ && !pj) {
			continue; // furniture at rest
		}
		if (prop->obj->hidden & OBJHFLAG_DELETING) {
			continue;
		}
		if (i < PROBE_MAXPROPS && s_probeProjTick[i]) {
			still = (s32)(g_NetTick - s_probeProjTick[i]);
		}
		netProbef("loose", "still=%d active=%d %s", still, prop->active ? 1 : 0, netProbeProp(prop, pb, sizeof(pb)));
		lines++;
	}
}
