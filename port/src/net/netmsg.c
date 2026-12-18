#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <math.h>
#include "net/netenet.h"
#include "types.h"
#include "data.h"
#include "bss.h"
#include "lib/main.h"
#include "lib/mtx.h"
#include "lib/model.h"
#include "lib/anim.h"
#include "game/mplayer/mplayer.h"
#include "game/challenge.h"
#include "game/chr.h"
#include "game/lv.h"
#include "game/chraction.h"
#include "game/prop.h"
#include "game/propobj.h"
#include "game/explosions.h"
#include "game/dlights.h"
#include "game/lang.h"
#include "game/objectives.h"
#include "game/player.h"
#include "game/playermgr.h"
#include "mod.h"
#include "game/fojofriends.h"
#include "game/tmbuddy.h"
#include "game/bondgun.h"
#include "game/loadout.h"
#include "game/game_0b0fd0.h"
#include "game/inv.h"
#include "game/menu.h"
#include "game/setup.h"
#include "game/setuputils.h"
#include "game/bot.h"
#include "game/botcmd.h"
#include "game/modelmgr.h"
#include "game/propsnd.h"
#include "game/hudmsg.h"
#include "lib/snd.h"
#include "system.h"
#include "romdata.h"
#include "fs.h"
#include "console.h"
#include "mpsetups.h" // g_MpSlotFnFlags — synced in SVC_STAGE_START
#include "net/net.h"
#include "net/netbuf.h"
#include "net/netmsg.h"
#include "net/netbuild.h"
#include "net/netmods.h"
extern u64 g_RngSeed;  // src/lib/rng_c.c
extern u64 g_Rng2Seed; // src/game/rng2_c.c
extern u32 g_NetCoopLocalStageFlags; // net.c
extern const char *g_RomName; // romdata.c
#include "net/netprop.h"
#include "game/fojorevive.h"

/* utils */

// Resolve a wire-supplied client id to a netclient*, or NULL if out of range.
// g_NetClients[] has NET_MAX_CLIENTS combatant slots plus one trailing
// temporary slot (g_NetClients[NET_MAX_CLIENTS]); wire ids must never address
// the temporary slot, so the valid range is [0, NET_MAX_CLIENTS). Every SVC_*
// handler that indexes g_NetClients[] with a byte read off the wire MUST route
// it through this — otherwise a malicious server can index far out of bounds
// (read or, worse, write a whole netclient struct) on the client.
static inline struct netclient *netResolveWireClient(u8 id)
{
	if (id >= (u32)NET_MAX_CLIENTS) {
		return NULL;
	}
	return &g_NetClients[id];
}

static inline u32 netbufReadHidden(struct netbuf *buf)
{
	u32 hidden = netbufReadU32(buf);

	// swap owner player numbers to match server. 0xf is the "no owner"
	// sentinel (see objGetOwnerPlayerNum) — pass it through untouched instead
	// of remapping it via g_NetClients[15].playernum (an empty slot's playernum
	// would alias the ownerless prop onto a real combatant).
	const u8 ownerclid = (hidden & 0xf0000000) >> 28;
	if (ownerclid != 0xf && ownerclid < NET_MAX_CLIENTS) {
		const u8 ownerplayernum = g_NetClients[ownerclid].playernum;
		hidden = (hidden & 0x0fffffff) | (ownerplayernum << 28);
	}

	// Strip OBJHFLAG_EMBEDDED: an embedment (knife/mine stuck in a chr/surface)
	// is host-side heap state (struct embedment, aliased with obj->projectile in
	// the 0x48 union) that is NEVER serialized. If the client kept the flag, the
	// union pointer would be stale/garbage and objFreeEmbedmentOrProjectile would
	// dereference it when a weapon slot is recycled (read-at-~0xff crash:
	// weaponCreate -> objFreePermanently -> objFree, via SVC_PROP_SPAWN). The
	// client can't reconstruct the embedment anyway, so drop the flag — the weapon
	// just renders as a normal prop. Genuinely-embedded LOCAL projectiles (client
	// physics) allocate their own valid embedment and never pass through here.
	hidden &= ~OBJHFLAG_EMBEDDED;

	return hidden;
}

static inline u32 netbufWriteRooms(struct netbuf *buf, const s16 *rooms, const s32 num)
{
	for (s32 i = 0; i < num; ++i) {
		netbufWriteS16(buf, rooms[i]);
		if (rooms[i] < 0) {
			break;
		}
	}
	return buf->error;
}

static inline u32 netbufReadRooms(struct netbuf *buf, s16 *rooms, const s32 num)
{
	for (s32 i = 0; i < num; ++i) {
		rooms[i] = netbufReadS16(buf);
		if (rooms[i] < 0) {
			break;
		}
	}
	// SANITIZE before these can reach prop->rooms: room numbers index g_Rooms[],
	// the per-room prop lists (propRegisterRooms) and the portal tables
	// (portal00018148) directly — on WRITES as well as reads — so a stale or
	// desynced packet carrying garbage here is memory corruption, not just a
	// visual glitch (seen in the wild as a portal00018148 wild write:
	// g_Rooms[garbage].roomportallistoffset -> wild portalnum -> wild s1[0]
	// store, lib_17ce0.c:214). Valid rooms are 1..roomcount-1 (room 0 is the
	// outside placeholder — same bounds test as bg.c's bgRoomGetProps).
	// Truncate at the first invalid entry and force -1 termination so
	// roomsCopy / propRoomsEqual can never walk past an unterminated array.
	{
		s32 n = 0;
		while (n < num - 1 && rooms[n] >= 1 && rooms[n] < g_Vars.roomcount) {
			++n;
		}
		rooms[n] = -1;
	}
	return buf->error;
}

// SANITIZE a bot difficulty arriving from the wire. g_BotConfigsArray[].difficulty
// is used to INDEX g_BotDifficulties[] (bot.c) on every aim/reaction/dizzy read,
// so an out-of-range byte here is an out-of-bounds read, not a cosmetic glitch.
// Valid values are BOTDIFF_MEAT..BOTDIFF_DEMON (0..7) — _DISABLED (6) is included
// deliberately, it means "no bot in this slot" and has its own (zeroed) row.
// Anything else is a version mismatch or a hostile packet; fall back to NORMAL.
static inline u8 netmsgSanitizeBotDifficulty(u8 difficulty)
{
	if (difficulty > BOTDIFF_DISABLED) { // fojo: no DemonSim (Kai's BOTDIFF_DEMON 7); _DISABLED is the last row
		return BOTDIFF_NORMAL;
	}

	return difficulty;
}

static inline u32 netbufWriteGset(struct netbuf *buf, const struct gset *gset)
{
	netbufWriteData(buf, gset, sizeof(*gset));
	return buf->error;
}

static inline u32 netbufReadGset(struct netbuf *buf, struct gset *gset)
{
	netbufReadData(buf, gset, sizeof(*gset));
	return buf->error;
}

// Move-payload quantization (Fix #6, NET_PROTOCOL_VER 31). The full f32 payload was
// ~57B per player per tick; encoding the bounded fields as fixed-point ints drops it
// to ~37B (~35%) before any rate change. Scales are shared by write+read so they can
// never drift. The struct stays full f32 in memory — only the WIRE is quantized — so
// netClientNeedMove's memcmp and the trust-client CSP (pos is NOT quantized, round-
// trips exactly) are unaffected. Field RANGES (verified): leanofs/movespeed -1..1
// (player.speedforwards is clamped to [-1,1]); crouchofs -90..0 (1-unit steps, smooth
// enough); angles[0] yaw 0..360; angles[1] pitch within +-180; crosspos screen px.
// pos stays f32: its level-coordinate range can't be covered by an s16 at useful
// precision, so quantizing it cleanly would need bit-packing (a separate follow-up).
#define NET_MV_UNIT_SCALE  127.0f                // -1..1 -> s8 (leanofs, movespeed)
#define NET_MV_THETA_SCALE (65536.0f / 360.0f)   // yaw 0..360 -> u16
#define NET_MV_VERTA_SCALE (32767.0f / 180.0f)   // pitch -180..180 -> s16
#define NET_MV_CROSS_SCALE 8.0f                  // crosshair px -> s16 (1/8 px)

// Round to nearest and clamp into [lo, hi] so an out-of-range value saturates
// instead of wrapping to a wildly wrong int.
static inline s32 netQuantRound(f32 v, s32 lo, s32 hi)
{
	s32 i = (s32)(v >= 0.0f ? v + 0.5f : v - 0.5f);
	return i < lo ? lo : (i > hi ? hi : i);
}

static inline u32 netbufWritePlayerMove(struct netbuf *buf, const struct netplayermove *in)
{
	netbufWriteU32(buf, in->tick);
	netbufWriteU32(buf, in->ucmd);
	netbufWriteS8(buf, (s8)netQuantRound(in->leanofs * NET_MV_UNIT_SCALE, -127, 127));
	netbufWriteS8(buf, (s8)netQuantRound(in->crouchofs, -128, 127));
	netbufWriteS8(buf, (s8)netQuantRound(in->movespeed[0] * NET_MV_UNIT_SCALE, -127, 127));
	netbufWriteS8(buf, (s8)netQuantRound(in->movespeed[1] * NET_MV_UNIT_SCALE, -127, 127));
	netbufWriteU16(buf, (u16)netQuantRound(in->angles[0] * NET_MV_THETA_SCALE, 0, 65535));
	netbufWriteS16(buf, (s16)netQuantRound(in->angles[1] * NET_MV_VERTA_SCALE, -32767, 32767));
	netbufWriteS16(buf, (s16)netQuantRound(in->crosspos[0] * NET_MV_CROSS_SCALE, -32767, 32767));
	netbufWriteS16(buf, (s16)netQuantRound(in->crosspos[1] * NET_MV_CROSS_SCALE, -32767, 32767));
	netbufWriteS8(buf, in->weaponnum);
	netbufWriteS8(buf, in->curweaponnum); // proto 87: currently-held weapon heartbeat (unconditional, after weaponnum)
	netbufWriteCoord(buf, &in->pos);
	netbufWriteS16(buf, in->animnum);
	netbufWriteS16(buf, in->animframe);
	netbufWriteU8(buf, in->renderbehind);
	if (in->ucmd & UCMD_AIMMODE) {
		netbufWriteF32(buf, in->zoomfov);
	}
	// Fly-by-wire steering tail (proto 76): only while the owner is flying its
	// slayer rocket. Same conditional pattern as the zoomfov tail above.
	if (in->ucmd & UCMD_FLYBYWIRE) {
		netbufWriteS16(buf, in->fbw_pitch);
		netbufWriteS16(buf, in->fbw_yaw);
		netbufWriteS8(buf, in->fbw_rsticky);
	}
	return buf->error;
}

static inline u32 netbufReadPlayerMove(struct netbuf *buf, struct netplayermove *in)
{
	in->tick = netbufReadU32(buf);
	in->ucmd = netbufReadU32(buf);
	in->leanofs = (f32)netbufReadS8(buf) / NET_MV_UNIT_SCALE;
	in->crouchofs = (f32)netbufReadS8(buf);
	in->movespeed[0] = (f32)netbufReadS8(buf) / NET_MV_UNIT_SCALE;
	in->movespeed[1] = (f32)netbufReadS8(buf) / NET_MV_UNIT_SCALE;
	in->angles[0] = (f32)netbufReadU16(buf) / NET_MV_THETA_SCALE;
	in->angles[1] = (f32)netbufReadS16(buf) / NET_MV_VERTA_SCALE;
	in->crosspos[0] = (f32)netbufReadS16(buf) / NET_MV_CROSS_SCALE;
	in->crosspos[1] = (f32)netbufReadS16(buf) / NET_MV_CROSS_SCALE;
	in->weaponnum = netbufReadS8(buf);
	in->curweaponnum = netbufReadS8(buf); // proto 87: currently-held weapon heartbeat
	// past the weapon table is nothing anyone holds; -1 is "no weapon given",
	// which bmoveProcessRemoteInput already skips
	if (in->weaponnum > WEAPON_SUICIDEPILL) {
		in->weaponnum = -1;
	}
	if (in->curweaponnum > WEAPON_SUICIDEPILL) {
		in->curweaponnum = -1;
	}
	netbufReadCoord(buf, &in->pos);
	in->animnum = netbufReadS16(buf);
	in->animframe = netbufReadS16(buf);
	in->renderbehind = netbufReadU8(buf);
	if (in->ucmd & UCMD_AIMMODE) {
		in->zoomfov = netbufReadF32(buf);
	} else {
		in->zoomfov = 0.f;
	}
	if (in->ucmd & UCMD_FLYBYWIRE) {
		in->fbw_pitch = netbufReadS16(buf);
		in->fbw_yaw = netbufReadS16(buf);
		in->fbw_rsticky = netbufReadS8(buf);
	} else {
		in->fbw_pitch = 0;
		in->fbw_yaw = 0;
		in->fbw_rsticky = 0;
	}
	return buf->error;
}

// Resolve a syncid to its prop. O(1) for the common case: netSyncIdsAllocate
// assigns syncid = (pool index + 1) at stage start, so a direct index hits for
// players, sims and level objects — verify the slot's syncid matches before
// trusting it. Falls back to a linear scan for the two props whose syncids are
// swapped (host/local player) and for props spawned after stage start
// (projectiles, dropped weapons) which get counter-based syncids > maxprops.
static inline struct prop *netSyncIdToProp(u32 syncid)
{
	if (syncid == 0) {
		return NULL;
	}
	const u32 idx = syncid - 1;
	if (idx < (u32)g_Vars.maxprops && g_Vars.props[idx].syncid == syncid) {
		return &g_Vars.props[idx];
	}
	for (s32 i = 0; i < g_Vars.maxprops; ++i) {
		if (g_Vars.props[i].syncid == syncid) {
			return &g_Vars.props[i];
		}
	}
	return NULL;
}

// ---------------------------------------------------------------------------
// Client fly-by-wire engagement (proto 76, docs: the whimsical-booping-raccoon
// plan). The client cannot create its own slayer rocket (bgunCreateFired-
// Projectile is client-gated), so the rocket-cam engages on the WIRE copy: the
// local fire of a FUNCFLAG_FLYBYWIRE weapon sets a short latch
// (netFbwLatchFired, called from the bondgun client gate), and the first owned
// powered-projectile SVC_PROP_SPAWN while the latch is live binds it
// (playerLaunchSlayerRocket on the local pawn). Both orders are covered — the
// server's fire mirror runs off the UCMD_FIRE move while the client's hand
// state machine paces locally, so the spawn can arrive before or after the
// local gate fires; the spawn side records, the latch side checks the record.
// ---------------------------------------------------------------------------

#define NET_FBW_LATCH_TICKS 120 // 2s: latch + spawn-record lifetime

// Rebuild the local pawn's fly-by-wire rocket camera basis (obj->realrot) from
// the rocket's authoritative VELOCITY each move. Why velocity and not the wire
// rotation: the server's copy of this rocket has ownerprop == NULL (the slayer
// steering nulls it), so projectileTick never fullticks it server-side and its
// projectile->mtx is frozen at the headless launch pose — feeding the camera
// from it locks the view at a wrong angle that never rotates. The velocity is
// synced every tick and is correct (the rocket flies where it's steered), so the
// chase-cam looks along the travel direction and tracks steering, starting at the
// firing direction (no headless-muzzle skew). Built with the engine's own
// orientation builder so the handedness/convention matches the vanilla rocket
// realrot exactly: mtx00016b58 stores row0=right, row1=up, row2=-normalize(look),
// and the camera (mtx000161b0 row-extract, player.c slayer branch) reads row 2 as
// forward + row 1 as up — so passing look = -velocity makes the camera look along
// the velocity. Scale-preserved (the model render also reads realrot).
static void netFbwCameraFromVelocity(struct defaultobj *obj, const struct coord *vel)
{
	const f32 len = sqrtf(vel->x * vel->x + vel->y * vel->y + vel->z * vel->z);
	if (len < 0.0001f) {
		return; // no direction this tick — keep the last basis
	}

	// World up reference, swapped to a side axis when the rocket flies near-
	// vertical (velocity parallel to up makes mtx00016b58's up x look degenerate).
	const f32 ndy = vel->y / len;
	f32 upx = 0.f, upy = 1.f, upz = 0.f;
	if (ndy > 0.99f || ndy < -0.99f) {
		upx = 0.f; upy = 0.f; upz = 1.f;
	}

	Mtxf m;
	mtx00016b58(&m, 0.f, 0.f, 0.f, -vel->x, -vel->y, -vel->z, upx, upy, upz);

	// Preserve the existing realrot scale (column-0 magnitude, the player.c idiom).
	f32 s = sqrtf(
			obj->realrot[0][0] * obj->realrot[0][0] +
			obj->realrot[1][0] * obj->realrot[1][0] +
			obj->realrot[2][0] * obj->realrot[2][0]);
	if (s <= 0.0001f) {
		s = 1.f;
	}

	for (s32 i = 0; i < 3; i++) {
		obj->realrot[i][0] = m.m[i][0] * s;
		obj->realrot[i][1] = m.m[i][1] * s;
		obj->realrot[i][2] = m.m[i][2] * s;
	}
}

static void netFbwEngage(struct player *pl, struct prop *rocketprop)
{
	const s32 playernum = playermgrGetPlayerNumByProp(pl->prop);
	if (playernum < 0) {
		return;
	}
	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(playernum);
	playerLaunchSlayerRocket((struct weaponobj *)rocketprop->obj);
	setCurrentPlayerNum(prevplayernum);
	// Seed the rocket-cam orientation (realrot) from the launch direction so the
	// client-local steering (player.c slayer branch) starts pointing forward,
	// overriding the headless server's wrong spawn realrot. From here the client
	// steers realrot itself each tick (rolls through loops).
	if (rocketprop->obj && (rocketprop->obj->hidden & OBJHFLAG_PROJECTILE)
			&& rocketprop->obj->projectile) {
		netFbwCameraFromVelocity(rocketprop->obj, &rocketprop->obj->projectile->speed);
	}
	pl->fbw_pendingframe = 0;
	pl->fbw_spawnsyncid = 0;
}

void netFbwLatchFired(void)
{
	if (g_NetMode != NETMODE_CLIENT || !g_NetLocalClient
			|| !g_NetLocalClient->player || !g_NetLocalClient->player->prop) {
		return;
	}
	struct player *pl = g_NetLocalClient->player;
	pl->fbw_pendingframe = g_Vars.lvframe60 ? (u32)g_Vars.lvframe60 : 1u;

	// Spawn-before-latch: an owned powered-projectile spawn already arrived.
	if (pl->fbw_spawnsyncid
			&& (u32)g_Vars.lvframe60 - pl->fbw_spawnframe < NET_FBW_LATCH_TICKS) {
		struct prop *prop = netSyncIdToProp(pl->fbw_spawnsyncid);
		if (prop && prop->type == PROPTYPE_WEAPON && prop->obj
				&& (prop->obj->hidden & OBJHFLAG_PROJECTILE)) {
			netFbwEngage(pl, prop);
		}
	}
}

// Called from the spawn read for every applied spawn; records owned powered
// projectiles and engages if the fire latch is live.
static void netFbwOnSpawn(struct prop *prop)
{
	if (g_NetMode != NETMODE_CLIENT || !g_NetLocalClient
			|| !g_NetLocalClient->player || !g_NetLocalClient->player->prop) {
		return;
	}
	if (!prop || prop->type != PROPTYPE_WEAPON || !prop->obj
			|| (prop->obj->hidden & OBJHFLAG_PROJECTILE) == 0
			|| !prop->obj->projectile
			|| prop->obj->projectile->ownerprop != g_NetLocalClient->player->prop) {
		return;
	}
	struct player *pl = g_NetLocalClient->player;
	pl->fbw_spawnsyncid = (u16)prop->syncid;
	pl->fbw_spawnframe = (u32)g_Vars.lvframe60;

	if (pl->fbw_pendingframe
			&& (u32)g_Vars.lvframe60 - pl->fbw_pendingframe < NET_FBW_LATCH_TICKS) {
		netFbwEngage(pl, prop);
	}
}

static inline u32 netbufWritePropPtr(struct netbuf *buf, const struct prop *prop)
{
	// Diet tripwire: the server wire-referencing a prop that never got a
	// syncid means a prop entered the world without passing propActivate/
	// propActivateThisFrame/propPause (where netPropAssignSyncId runs) — a
	// gap in the syncid-diet coverage. The reference still goes out as 0
	// (resolves NULL on the peer, same as before the diet); this just names
	// the gap. Throttled to one line per tick.
	if (prop && prop->syncid == 0 && g_NetMode == NETMODE_SERVER) {
		static u32 s_sidwarntick = 0xffffffffu;
		if (s_sidwarntick != g_NetTick) {
			s_sidwarntick = g_NetTick;
			// Identify the culprit: prop index + active/parent state, and for
			// weapon/obj props the objtype + weaponnum (the 2026-06-10 soak hit
			// ONE "type 4" in 2 min — not enough to find the spawn path without
			// this detail; see /proplog <idx> for its lifecycle history).
			s32 objtype = -1;
			s32 weaponnum = -1;
			if (prop->obj && (prop->type == PROPTYPE_WEAPON || prop->type == PROPTYPE_OBJ)) {
				objtype = prop->obj->type;
				if (prop->type == PROPTYPE_WEAPON) {
					weaponnum = ((struct weaponobj *)prop->obj)->weaponnum;
				}
			}
			sysLogPrintf(LOG_WARNING,
					"NET: wire ref to syncid-0 prop %d (type %d objtype %d wpn %d active %d parent %d) — diet gap?",
					(g_Vars.props && prop >= g_Vars.props) ? (s32)(prop - g_Vars.props) : -1,
					prop->type, objtype, weaponnum, prop->active, prop->parent != NULL);
		}
	}

	netbufWriteU32(buf, prop ? prop->syncid : 0);
	return buf->error;
}

static inline struct prop *netbufReadPropPtr(struct netbuf *buf)
{
	const u32 syncid = netbufReadU32(buf);
	struct prop *prop = netSyncIdToProp(syncid);
	if (!prop && syncid != 0) {
		// Throttled: the per-tick dynamic-prop move broadcast repeats a ghost
		// syncid (a prop the server has but this client never spawned) every
		// tick — unthrottled this line hit 1000+ per match (2026-06-11 log).
		static u32 s_ghostwarntick = 0xffffffffu;
		if (s_ghostwarntick == g_NetTick) {
			return prop;
		}
		s_ghostwarntick = g_NetTick;
		sysLogPrintf(LOG_WARNING, "NET: prop with syncid %u does not exist", syncid);
	}
	return prop;
}

static inline s32 propRoomsEqual(const RoomNum *ra, const RoomNum *rb)
{
	for (s32 i = 0; i < 8; ++i) {
		if (ra[i] != rb[i]) {
			return 0;
		}
		if (ra[i] == -1) {
			break;
		}
	}
	return 1;
}

/* client -> server */

// Mod-dir identity for the wire: the directory NAME only ("mod_allinone").
// fsGetModDir() returns the resolved ABSOLUTE path, which (a) differs between
// machines (install location) and even between two processes on one machine
// (cwd-relative vs $E resolution, slash form), so comparing it raw rejected
// matching mods with "files differ"; and (b) leaks the local filesystem path
// (often a username) to the server, the master and the browser. Compare and
// advertise the basename instead.
const char *netModDirName(void)
{
	const char *dir = fsGetModDir();
	if (!dir || !dir[0]) {
		return NULL;
	}
	const char *base = dir;
	for (const char *p = dir; *p; ++p) {
		if ((*p == '/' || *p == '\\') && p[1] != '\0') {
			base = p + 1;
		}
	}
	return base;
}

static void netmsgModsLogLine(const char *line, void *ctx)
{
	sysLogPrintf(LOG_WARNING, "NET: %s", line);
}

static void netmsgModsChatLine(const char *line, void *ctx)
{
	sysLogPrintf(LOG_WARNING, "NET: %s", line);
	netChatLogPush(line);
}

u32 netmsgSvcModListWrite(struct netbuf *dst, u8 verdict)
{
	netbufWriteU8(dst, SVC_MODLIST);
	netbufWriteU8(dst, verdict);
	netModsWrite(dst, netModsLocal());
	return dst->error;
}

u32 netmsgSvcModListRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 verdict = netbufReadU8(src);
	static struct netmodlist list;
	netModsRead(src, &list);
	if (src->error) {
		sysLogPrintf(LOG_WARNING, "NET: malformed SVC_MODLIST");
		return src->error;
	}

	g_NetServerMods.valid = 1;
	g_NetServerMods.verdict = verdict;
	g_NetServerMods.list = list;

	sysLogPrintf(LOG_NOTE, "NET: server has %u mod%s:", list.count, list.count == 1 ? "" : "s");
	for (u8 i = 0; i < list.count; ++i) {
		sysLogPrintf(LOG_NOTE, "NET:   %s %s (%08x)", list.mods[i].name,
				list.mods[i].version[0] ? list.mods[i].version : "(no version)", list.mods[i].hash);
	}

	// Our own view of the difference, so the lines read "you have / the server has".
	// A rejection always goes to the chat log; content warnings on an accepted
	// join do too, since a desync later is what they predict.
	s32 hashWarns = 0;
	const s32 diffs = netModsDiff(netModsLocal(), &list, "you", "the server", &hashWarns, netmsgModsChatLine, NULL);
	if (verdict == NETMODS_REJECTED && diffs == 0) {
		// Same set, so it was the active mod (--moddir order / boot mod).
		const char *mine = netModDirName();
		char line[NET_CHATLOG_LEN];
		snprintf(line, sizeof(line), "mods: same mods, but the server runs a different active mod than your %s", mine ? mine : "(none)");
		netmsgModsChatLine(line, NULL);
	}

	return src->error;
}

u32 netmsgClcAuthWrite(struct netbuf *dst)
{
	const char *modDir = netModDirName();
	if (!modDir) {
		modDir = "";
	}

	netbufWriteU8(dst, CLC_AUTH);
	netbufWriteStr(dst, g_NetLocalClient->settings.name);
	netbufWriteStr(dst, g_RomName); // TODO: use a CRC or something
	netbufWriteStr(dst, modDir);
	netbufWriteU8(dst, 1); // TODO: number of local players
	netbufWriteStr(dst, g_NetJoinPassword); // join password ("" if the server is open)
	netModsWrite(dst, netModsLocal()); // every mounted mod (proto 93)
	{
		// the sign-in: a pass with a proof for this server's challenge, or
		// the ticket (proto 94's field; a pass is just other bytes in it)
		static char token[NET_TICKET_LEN];
		netVerifyJoinToken(token, sizeof(token));
		netbufWriteStr(dst, token);
	}
	netbufWriteStr(dst, ""); // the pak uuid, empty until c-pak-uuid (proto 94)

	// the captain key (proto 95): prove possession of the pak's key against
	// the server's challenge, or say we have none
	{
		u8 pk[32], sig[64];
		const s32 haskey = g_NetHaveChallenge && netCaptainKeySign(g_NetChallengeNonce, g_NetChallengeServerId, pk, sig);
		netbufWriteU8(dst, haskey ? 1 : 0);
		if (haskey) {
			netbufWriteData(dst, pk, sizeof(pk));
			netbufWriteData(dst, sig, sizeof(sig));
		}
	}

	return dst->error;
}

u32 netmsgClcAuthRead(struct netbuf *src, struct netclient *srccl)
{
	if (srccl->state != CLSTATE_AUTH) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_AUTH from client %u, who is not in CLSTATE_AUTH", srccl->id);
		return 1;
	}

	char *name = netbufReadStr(src);
	const char *romName = netbufReadStr(src);
	const char *modDir = netbufReadStr(src);
	const u8 players = netbufReadU8(src);
	const char *password = netbufReadStr(src);
	static struct netmodlist theirMods;
	netModsRead(src, &theirMods);
	const char *ticket = netbufReadStr(src); // proto 94
	const char *uuid = netbufReadStr(src);
	const u8 haskey = netbufReadU8(src); // proto 95: the captain key tail
	u8 pk[32], sig[64];
	if (haskey) {
		netbufReadData(src, pk, sizeof(pk));
		netbufReadData(src, sig, sizeof(sig));
	}

	if (src->error) {
		sysLogPrintf(LOG_WARNING, "NET: malformed CLC_AUTH from client %u", srccl->id);
		netServerKick(srccl, DISCONNECT_KICKED);
		return 1;
	}

	// The captain key: pk is kept only when the signature over our challenge
	// verifies, so a set haspk is proof of possession. A bad signature is not
	// a kick - the client is crew, as if it had brought no key.
	srccl->haspk = 0;
	memset(srccl->pk, 0, sizeof(srccl->pk));
	if (haskey) {
		if (netCaptainKeyVerify(srccl->nonce, pk, sig)) {
			memcpy(srccl->pk, pk, sizeof(pk));
			srccl->haspk = 1;
		} else {
			sysLogPrintf(LOG_WARNING, "NET: CLC_AUTH: client %u presented a captain key whose signature does not verify; treating as none", srccl->id);
		}
	}

	if (strcasecmp(romName, g_RomName) != 0) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_AUTH: client %u has the wrong ROM (theirs '%s' vs ours '%s'), disconnecting",
				srccl->id, romName, g_RomName);
		netServerKick(srccl, DISCONNECT_FILES);
		return src->error;
	}

	// Password gate: an open server (empty password) accepts anyone; otherwise
	// the client's CLC_AUTH password must match exactly. The password itself is
	// never broadcast — only a "passworded" flag rides in the server query /
	// master heartbeat.
	if (g_NetServerPassword[0] && !netSecureStrEqual(g_NetServerPassword, password)) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_AUTH: client %u supplied an incorrect password, disconnecting", srccl->id);
		netServerKick(srccl, DISCONNECT_PASSWORD);
		return src->error;
	}

	if (modDir[0] == '\0') {
		modDir = NULL;
	}

	// The mod handshake (proto 93). Checked after the password so the server's
	// list only goes to someone allowed in. Both sides exchange folder names -
	// never the resolved absolute path, which differs across installs/cwd forms.
	// The active mod (netModDirName) must match as before; on top of that the
	// whole mounted set must match by {name, version}. A content hash difference
	// is logged but lets them in. Either way the client gets SVC_MODLIST first.
	const char *myModDir = netModDirName();
	const s32 activeDiffers = (!myModDir != !modDir) || (myModDir && modDir && strcasecmp(modDir, myModDir) != 0);
	if (activeDiffers) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_AUTH: client %u has a different active mod (theirs '%s' vs ours '%s')",
				srccl->id, modDir ? modDir : "(none)", myModDir ? myModDir : "(none)");
	}

	char theirLabel[32];
	snprintf(theirLabel, sizeof(theirLabel), "client %u", srccl->id);
	s32 hashWarns = 0;
	const s32 modDiffs = netModsDiff(netModsLocal(), &theirMods, "server", theirLabel, &hashWarns, netmsgModsLogLine, NULL);

	if (activeDiffers || modDiffs) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_AUTH: client %u has different mods (%d difference%s), sending our list and disconnecting",
				srccl->id, modDiffs, modDiffs == 1 ? "" : "s");
		netbufStartWrite(&srccl->out);
		netmsgSvcModListWrite(&srccl->out, NETMODS_REJECTED);
		netSend(srccl, NULL, true, NETCHAN_CONTROL);
		netServerKickAfterSend(srccl, DISCONNECT_FILES);
		return src->error;
	}

	if (hashWarns) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_AUTH: client %u matches our mods by version, but %d differ%s in content; letting them in",
				srccl->id, hashWarns, hashWarns == 1 ? "s" : "");
	}

	netModsSetClient(srccl->id, &theirMods); // the host's window shows it

	netbufStartWrite(&srccl->out);
	netmsgSvcModListWrite(&srccl->out, NETMODS_ACCEPTED);
	netSend(srccl, NULL, true, NETCHAN_CONTROL);

	// for now use settings from our own client, remote is supposed to send CLC_SETTINGS after CLC_AUTH
	srccl->settings = g_NetLocalClient->settings;
	strncpy(srccl->settings.name, name, sizeof(srccl->settings.name) - 1);
	// Audit M2: strncpy appends no NUL when src fills the buffer — terminate
	// explicitly (the bot-config copies already do).
	srccl->settings.name[sizeof(srccl->settings.name) - 1] = '\0';

	// the two names (proto 94): the uuid as claimed, account only ever from a verdict
	strncpy(srccl->uuid, uuid, sizeof(srccl->uuid) - 1);
	srccl->uuid[sizeof(srccl->uuid) - 1] = '\0';
	srccl->account[0] = '\0';
	srccl->uuidowned = 0;

	// Net.Verify=required: park here until the sidecar's verdict (netverify.c)
	if (netVerifyHold(srccl, ticket)) {
		return 0;
	}

	netServerAdmit(srccl);
	return 0;
}

/**
 * The tail of CLC_AUTH, once the client may come in: seat it in the lobby,
 * answer SVC_AUTH, tell the room. Called straight from netmsgClcAuthRead
 * under Net.Verify=off and from an accepting verdict otherwise.
 */
void netServerAdmit(struct netclient *srccl)
{
	srccl->state = CLSTATE_LOBBY;

	sysLogPrintf(LOG_NOTE, "NET: CLC_AUTH from client %u (%s), responding", srccl->id, srccl->settings.name);

	netbufStartWrite(&srccl->out);
	netmsgSvcAuthWrite(&srccl->out, srccl);
	netSend(srccl, NULL, true, NETCHAN_CONTROL);

	// proto 104: what this server can play, so a captain's list offers no
	// arena the server would refuse
	netbufStartWrite(&srccl->out);
	netmsgSvcArenasWrite(&srccl->out);
	netSend(srccl, NULL, true, NETCHAN_CONTROL);

	{
		char shortpk[12];
		netPkShort(srccl->haspk ? srccl->pk : NULL, shortpk);
		sysLogPrintf(LOG_NOTE, "NET: %s (%u) joined pk=%s", srccl->settings.name, srccl->id, shortpk);
	}

	// the diary line the sidecar reads: a standing captain walked in. Their
	// rights are netConAllowed's (Captain.Allow), held from here on.
	if (netCaptainIsStanding(srccl)) {
		char principal[NET_ACCOUNT_LEN + 16];
		netCaptainPrincipalFor(srccl, principal, sizeof(principal));
		sysLogPrintf(LOG_NOTE, "CAPTAIN standing %s id=%u %s", srccl->settings.name, srccl->id, principal);
	}

	netChatPrintf(NULL, "%s joined", srccl->settings.name);

	// Join-in-progress: if this client connected while the host was already
	// in CLSTATE_GAME, netServerEvConnect tagged them with
	// jip_pending_unspectate. Ship the current SVC_STAGE_START to them now
	// so they enter the running match as a spectator (is_spectator = 1).
	// mpStartMatch at the next round boundary clears their JIP flags so they
	// spawn cleanly. The catch-up snapshot (runtime-spawned props, door/lift
	// state) is NOT sent here — the client's stage load is deferred to its
	// main loop, so prop messages sent now would be read against the
	// un-loaded world and dropped. The client reports CLC_STAGE_READY from
	// netSyncIdsAllocate once its world exists; netmsgClcStageReadyRead then
	// ships netServerSendJipSnapshot. Per-second heartbeats heal the rest.
	if (srccl->jip_pending_unspectate) {
		netbufStartWrite(&srccl->out);
		netmsgSvcStageStartWrite(&srccl->out);
		netSend(srccl, NULL, true, NETCHAN_DEFAULT);
		sysLogPrintf(LOG_NOTE, "NET: shipped JIP SVC_STAGE_START to client %u", srccl->id);
	}

}

u32 netmsgSvcDeniedWrite(struct netbuf *dst, const char *reason)
{
	netbufWriteU8(dst, SVC_DENIED);
	netbufWriteStr(dst, reason ? reason : "");
	return dst->error;
}

char g_NetDenyReason[NET_CHATLOG_LEN];

u32 netmsgSvcDeniedRead(struct netbuf *src, struct netclient *srccl)
{
	(void)srccl;
	const char *reason = netbufReadStr(src);
	if (src->error) {
		return src->error;
	}
	snprintf(g_NetDenyReason, sizeof(g_NetDenyReason), "%s", reason);
	sysLogPrintf(LOG_CHAT, "NET: the server declined the join: %s", reason);
	return 0;
}

// proto 95: the server's challenge, sent to a fresh peer at connect. The
// client answers it with CLC_AUTH (+ CLC_SETTINGS), which used to go out on
// the connect event; now it waits for this so the captain key has something
// to sign.
u32 netmsgSvcChallengeWrite(struct netbuf *dst, const struct netclient *cl)
{
	netbufWriteU8(dst, SVC_CHALLENGE);
	netbufWriteData(dst, cl->nonce, sizeof(cl->nonce));
	netbufWriteData(dst, g_NetServerId, sizeof(g_NetServerId));
	return dst->error;
}

u32 netmsgSvcChallengeRead(struct netbuf *src, struct netclient *srccl)
{
	(void)srccl;
	netbufReadData(src, g_NetChallengeNonce, sizeof(g_NetChallengeNonce));
	netbufReadData(src, g_NetChallengeServerId, sizeof(g_NetChallengeServerId));
	if (src->error) {
		return src->error;
	}
	g_NetHaveChallenge = 1;

	if (g_NetLocalClient->state != CLSTATE_AUTH) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_CHALLENGE while not in CLSTATE_AUTH, ignoring");
		return 0;
	}

	sysLogPrintf(LOG_NOTE, "NET: challenged by the server, sending CLC_AUTH");
	netbufStartWrite(&g_NetMsgRel);
	netmsgClcAuthWrite(&g_NetMsgRel);
	netmsgClcSettingsWrite(&g_NetMsgRel);
	netSend(g_NetLocalClient, &g_NetMsgRel, true, NETCHAN_CONTROL);
	return 0;
}

u32 netmsgClcChatWrite(struct netbuf *dst, const char *str)
{
	netbufWriteU8(dst, CLC_CHAT);
	netbufWriteStr(dst, str);
	return dst->error;
}

u32 netmsgClcChatRead(struct netbuf *src, struct netclient *srccl)
{
	const char *msg = netbufReadStr(src);
	// Only relay chat from a client that has actually joined the lobby/game; a
	// CONNECTING/AUTH client (or a failed read) shouldn't be able to broadcast.
	if (src->error || srccl->state < CLSTATE_LOBBY || !msg) {
		return src->error;
	}
	// Cap the relayed length so a client can't flood a huge string to every peer.
	char chat[160];
	strncpy(chat, msg, sizeof(chat) - 1);
	chat[sizeof(chat) - 1] = '\0';
	sysLogPrintf(LOG_CHAT, "%s", chat);
	netChatLogPush(chat);
	netbufStartWrite(&g_NetMsgRel);
	netmsgSvcChatWrite(&g_NetMsgRel, chat);
	netSend(NULL, &g_NetMsgRel, true, NETCHAN_DEFAULT);
	return src->error;
}

u32 netmsgClcAdminWrite(struct netbuf *dst, const char *line)
{
	netbufWriteU8(dst, CLC_ADMIN);
	netbufWriteStr(dst, line);
	return dst->error;
}

u32 netmsgClcAdminRead(struct netbuf *src, struct netclient *srccl)
{
	const char *line = netbufReadStr(src);
	if (line && !src->error) {
		netServerAdminCommand(srccl, line);
	}
	return src->error;
}

u32 netmsgClcAdminSetupWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, CLC_ADMIN_SETUP);
	netbufWriteStageSlot(dst, g_MpSetup.stagenum); // proto 103: by name for a mod row
	netbufWriteU8(dst, g_MpSetup.scenario);
	netbufWriteU8(dst, g_MpSetup.scorelimit);
	netbufWriteU8(dst, g_MpSetup.timelimit);
	netbufWriteU16(dst, g_MpSetup.teamscorelimit);
	netbufWriteU32(dst, (u32)(g_MpSetup.chrslots & (MPCHRSLOTS_PLAYERS_MASK | NET_MPCHRSLOTS_BOTS_MASK))); // u32 since proto 75; bots clamped to NET_MAX_BOTS (offline-32-sims)
	netbufWriteU64(dst, g_MpSetup.options);
	netbufWriteData(dst, g_MpSetup.weapons, sizeof(g_MpSetup.weapons));
	netbufWriteU8(dst, g_MpSetup.kohstatichill);
	for (s32 i = 0; i < 4; ++i) {
		netbufWriteU8(dst, g_MpSetup.ctcteambase[i]);
	}
	netbufWriteU8(dst, g_MpSetup.htbstaticpad);
	netbufWriteU8(dst, g_MpSetup.htmstaticpad);
	netbufWriteU8(dst, g_MpSetup.paintclaimtime);
	netbufWriteU8(dst, g_MpSetup.zonescoretime);
	netbufWriteU8(dst, g_MpSetup.zonecapturetime);
	netbufWriteU8(dst, g_MpSetup.elimlivesmode);
	netbufWriteU8(dst, g_MpSetup.elimlives);
	netbufWriteU8(dst, g_MpSetup.racelaps);
	netbufWriteU8(dst, g_MpSetup.racepitytime);
	netbufWriteU8(dst, g_MpSetup.respawndelay);
	netbufWriteU8(dst, (u8)g_MpChallengeNumPlayers); // proto 87: challenge difficulty override
	netbufWriteU8(dst, (u8)g_BotCount);
	netbufWriteU8(dst, NET_MAX_BOTS);
	for (s32 i = 0; i < NET_MAX_BOTS; ++i) {
		const struct mpbotconfig *bot = &g_BotConfigsArray[i];
		netbufWriteHeadSlot(dst, bot->base.mpheadnum); // proto 95: by name for mod rows
		netbufWriteBodySlot(dst, bot->base.mpbodynum);
		netbufWriteU8(dst, bot->base.team);
		netbufWriteU8(dst, bot->type);
		netbufWriteU8(dst, bot->difficulty);
		netbufWriteStr(dst, bot->base.name);
	}
	return dst->error;
}

/**
 * Host: a pushed setup into g_MpSetup and the sim configs, as kai's admin
 * path always committed it. Starts nothing; the caller decides that.
 */
void netMatchSetupCommit(const struct netmatchsetup *in)
{
	g_MpSetup.stagenum = in->stagenum;
	g_MpSetup.scenario = in->scenario;
	g_MpSetup.scorelimit = in->scorelimit;
	g_MpSetup.timelimit = in->timelimit;
	g_MpSetup.teamscorelimit = in->teamscorelimit;
	g_MpSetup.chrslots = in->chrslots & (MPCHRSLOTS_PLAYERS_MASK | NET_MPCHRSLOTS_BOTS_MASK); // net cap: extras are offline-only
	// Preserve the sticky host-spectator flag (the dedicated host is a spectator).
	g_MpSetup.options = (g_MpSetup.options & MPOPTION_HOSTSPECTATOR)
			| (in->options & ~(u64)MPOPTION_HOSTSPECTATOR);
	memcpy(g_MpSetup.weapons, in->weapons, sizeof(g_MpSetup.weapons));
	g_MpSetup.kohstatichill = in->kohstatichill;
	for (s32 i = 0; i < 4; ++i) {
		g_MpSetup.ctcteambase[i] = in->ctcteambase[i];
	}
	g_MpSetup.htbstaticpad = in->htbstaticpad;
	g_MpSetup.htmstaticpad = in->htmstaticpad;
	g_MpSetup.paintclaimtime = in->paintclaimtime;
	g_MpSetup.zonescoretime = in->zonescoretime;
	g_MpSetup.zonecapturetime = in->zonecapturetime;
	g_MpSetup.elimlivesmode = in->elimlivesmode;
	g_MpSetup.elimlives = in->elimlives;
	g_MpSetup.racelaps = in->racelaps;
	g_MpSetup.racepitytime = in->racepitytime;
	g_MpSetup.respawndelay = in->respawndelay;
	g_MpChallengeNumPlayers = in->challengenumplayers; // proto 87: challenge difficulty override
	strcpy(g_MpSetup.name, "server");

	for (u8 i = 0; i < in->numbots && i < NET_MAX_BOTS; ++i) {
		struct mpbotconfig *bot = &g_BotConfigsArray[i];
		bot->base.mpheadnum = in->bots[i].head;
		bot->base.mpbodynum = in->bots[i].body;
		bot->base.team = in->bots[i].team;
		bot->type = in->bots[i].type;
		bot->difficulty = netmsgSanitizeBotDifficulty(in->bots[i].diff);
		strncpy(bot->base.name, in->bots[i].name, sizeof(bot->base.name) - 1);
		bot->base.name[sizeof(bot->base.name) - 1] = '\0';
	}
	g_BotCount = in->botcount;
}

u32 netmsgClcAdminSetupRead(struct netbuf *src, struct netclient *srccl)
{
	// Read everything into a temporary first, so an unauthorized or malformed
	// push never corrupts the server's pending g_MpSetup / bot configs.
	struct netmatchsetup in;
	memset(&in, 0, sizeof(in));
	in.stagenum = netbufReadStageSlot(src); // proto 103
	in.scenario = netbufReadU8(src);
	in.scorelimit = netbufReadU8(src);
	in.timelimit = netbufReadU8(src);
	in.teamscorelimit = netbufReadU16(src);
	in.chrslots = netbufReadU32(src); // u32 since proto 75
	in.options = netbufReadU64(src);
	netbufReadData(src, in.weapons, sizeof(in.weapons));
	in.kohstatichill = netbufReadU8(src);
	for (s32 i = 0; i < 4; ++i) {
		in.ctcteambase[i] = netbufReadU8(src);
	}
	in.htbstaticpad = netbufReadU8(src);
	in.htmstaticpad = netbufReadU8(src);
	in.paintclaimtime = netbufReadU8(src);
	in.zonescoretime = netbufReadU8(src);
	in.zonecapturetime = netbufReadU8(src);
	in.elimlivesmode = netbufReadU8(src);
	in.elimlives = netbufReadU8(src);
	in.racelaps = netbufReadU8(src);
	in.racepitytime = netbufReadU8(src);
	in.respawndelay = netbufReadU8(src);
	in.challengenumplayers = netbufReadU8(src); // proto 87
	in.botcount = netbufReadU8(src);
	in.numbots = netbufReadU8(src);

	if (in.numbots > NET_MAX_BOTS) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_ADMIN_SETUP bad bot count %u", in.numbots);
		return 1;
	}
	for (u8 i = 0; i < in.numbots; ++i) {
		in.bots[i].head = netbufReadHeadSlot(src); // proto 95
		in.bots[i].body = netbufReadBodySlot(src);
		in.bots[i].team = netbufReadU8(src);
		in.bots[i].type = netbufReadU8(src);
		in.bots[i].diff = netbufReadU8(src);
		const char *nm = netbufReadStr(src);
		strncpy(in.bots[i].name, nm ? nm : "", sizeof(in.bots[i].name) - 1);
		in.bots[i].name[sizeof(in.bots[i].name) - 1] = '\0';
	}

	if (src->error) {
		sysLogPrintf(LOG_WARNING, "NET: malformed CLC_ADMIN_SETUP from client %u", srccl->id);
		return 1;
	}

	// Same bound as the SVC_STAGE_START reader: scenario indexes the
	// g_MpScenarios[] function-pointer table. Whoever sent it is still
	// remote, and chrslots is masked on commit for exactly this reason.
	if (g_NetMode == NETMODE_SERVER && (u32)in.scenario >= MPSCENARIO_COUNT) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_ADMIN_SETUP from client %u rejected: bad scenario %d", srccl->id, (s32)in.scenario);
		if (srccl->is_admin) {
			netAdminReply(srccl, "setup: invalid scenario");
		}
		return 0;
	}

	// fojo: not the admin in control, on a Combat Simulator lobby server - a
	// captain's Match Setup (netmenu.c). It sets up the next match, and the
	// lobby's ready-up starts it; netArenaTakeSetup judges the rights.
	if (g_NetMode == NETMODE_SERVER && netArenaIsServer()
			&& !(srccl->is_admin && g_NetAdminController == srccl->id)) {
		char why[96];
		if (!netArenaTakeSetup(srccl, &in, why, sizeof(why))) {
			netChatPrintf(srccl, "[server] match setup: %s", why);
		}
		return 0;
	}

	// Authorization: must be the in-control admin, server-side, in the lobby.
	// Both rejects also log locally — netAdminReply only SENDS to a remote
	// admin, which made these failures invisible in the server log.
	if (g_NetMode != NETMODE_SERVER || !srccl->is_admin || g_NetAdminController != srccl->id) {
		sysLogPrintf(LOG_WARNING, "NET: CLC_ADMIN_SETUP from client %u rejected: not admin / not in control", srccl->id);
		netAdminReply(srccl, "setup: not authorized (login + take control first)");
		return 0;
	}
	if (g_StageNum != STAGE_CITRAINING) {
		// A match is still in progress (or we're mid-reload back to the lobby).
		// AUTO-END it so the admin's "Begin Match" is a one-click restart instead of
		// requiring a manual `endmatch`: the dedicated server's vote/advance return to
		// the CITRAINING lobby is suppressed while an admin holds control, so nothing
		// else brings g_StageNum back. netAdminAutoEndForRestart is throttled, so the
		// Host-Online push watchdog's ~3s re-pushes during the reload don't restart it;
		// the re-push that lands once we reach CITRAINING falls through to commit+start.
		if (netAdminAutoEndForRestart()) {
			sysLogPrintf(LOG_NOTE, "NET: CLC_ADMIN_SETUP from client %u while stage 0x%02x != lobby - auto-ending match to restart", srccl->id, (u32)g_StageNum);
			netAdminReply(srccl, "setup: ending current match, restarting...");
		} else {
			netAdminReply(srccl, "setup: still ending match, will start shortly...");
		}
		return 0;
	}

	// Commit.
	netMatchSetupCommit(&in);

	// Mirror the local apply paths (mpApplyConfig / the wad-load tail at
	// mplayer.c) which all end with this. It force-unlocks the features implied
	// by the committed setup (one-hit kills, slow motion, 8 bots, sim/body/head
	// requirements...) into g_MpFeaturesForceUnlocked + reruns
	// challengeDetermineUnlockedFeatures. Without it mpStartMatch's unlock-gate
	// strips those options on a headless/dedicated server, which has no
	// save-based unlocks of its own (e.g. a one-hit-kills challenge pushed by an
	// admin would silently lose the option).
	challengeForceUnlockBotFeatures();

	netAdminReply(srccl, "setup: starting match (stage=0x%02x scenario=%d bots=%d)",
			(u32)in.stagenum, (s32)in.scenario, (s32)in.botcount);
	sysLogPrintf(LOG_NOTE, "NET: admin client %u pushed setup, starting match", srccl->id);
	mpStartMatch();
	g_NetVote.state = NETVOTE_IDLE;
	return 0;
}

u32 netmsgClcMoveWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, CLC_MOVE);
	netbufWriteU32(dst, g_NetLocalClient->inmove[g_NetLocalClient->inmove_head].tick);
	netbufWritePlayerMove(dst, &g_NetLocalClient->outmove[0]);
	return dst->error;
}

u32 netmsgClcMoveRead(struct netbuf *src, struct netclient *srccl)
{
	struct netplayermove newmove;
	const u32 outmoveack = netbufReadU32(src);
	netbufReadPlayerMove(src, &newmove);

	// UCMD_FL_FORCE* are SERVER-authored bits (every setter is
	// NETMODE_SERVER-gated: player.c, lv.c, chraction.c, playermgr.c). They must
	// never arrive from a client: the server echoes a remote pawn's inmove
	// verbatim in netmsgSvcPlayerMoveWrite, but decides whether to append the
	// rooms block from its OWN outmove ucmd — so a client that sets a force bit
	// makes every OTHER client's reader expect a rooms block that was never
	// written, misaligning the rest of the packet (and the reliable buffer it
	// shares with prop spawns/frees). One modified client could corrupt the
	// stream for all peers.
	newmove.ucmd &= ~UCMD_FL_FORCEMASK;

	if (srccl->state != CLSTATE_GAME) {
		// silently ignore
		return src->error;
	}

	srccl->outmoveack = outmoveack;

	if (!src->error) {
		// enforce teleports and such
		if (srccl->forcetick && srccl->player) {
			if (srccl->outmoveack >= srccl->forcetick) {
				// client has acknowledged our last sent move, clear the force flags
				srccl->forcetick = 0;
				srccl->player->ucmd &= ~UCMD_FL_FORCEMASK;
				sysLogPrintf(LOG_NOTE, "NET: client %u successfully forcemoved", srccl->id);
			} else {
				// client hasn't teleported yet, discard the new position from the input command
				if (srccl->player->ucmd & UCMD_FL_FORCEPOS) {
					newmove.pos = srccl->player->prop->pos;
				}
				if (srccl->player->ucmd & UCMD_FL_FORCEANGLE) {
					newmove.angles[0] = srccl->player->vv_theta;
					newmove.angles[1] = srccl->player->vv_verta;
				}
			}
		}
		// RING BUFFER PUSH: advance head to the next slot and store the newest
		// move there; head wraps modulo NET_SNAPSHOT_COUNT (8). The buffer
		// powers entity interpolation: bwalkUpdateRemote and bmoveProcessRemoteInput
		// find two snapshots bracketing (g_NetTick - g_NetInterpTicks) and lerp
		// position / speeds between them, smoothing out the discrete arrival
		// cadence of SVC_PLAYER_MOVE packets. When the buffer is full the oldest
		// snapshot is overwritten — depth limits how far back we can lerp, which
		// also caps the maximum useful g_NetInterpTicks.
		srccl->inmove_head = (srccl->inmove_head + 1) % NET_SNAPSHOT_COUNT;
		srccl->inmove[srccl->inmove_head] = newmove;
		srccl->lerpticks = 0;
		netUpdateInterpLag(srccl, newmove.tick);
	}

	return src->error;
}

u32 netmsgClcSettingsWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, CLC_SETTINGS);
	netbufWriteU16(dst, g_NetLocalClient->settings.options);
	netbufWriteBodySlot(dst, g_NetLocalClient->settings.bodynum); // proto 95: by name for mod rows
	netbufWriteHeadSlot(dst, g_NetLocalClient->settings.headnum);
	netbufWriteF32(dst, g_NetLocalClient->settings.fovy);
	netbufWriteF32(dst, g_NetLocalClient->settings.fovzoommult);
	netbufWriteStr(dst, g_NetLocalClient->settings.name);
	netbufWriteU8(dst, (u8)g_NetCoopBodyMode); // F2: this player's co-op body-type choice (proto 49)
	netbufWriteS16(dst, g_NetLocalClient->settings.teamagentindex); // fojo: carousel pick (proto 90)
	return dst->error;
}

u32 netmsgClcSettingsRead(struct netbuf *src, struct netclient *srccl)
{
	const u16 options = netbufReadU16(src);
	const u8 bodynum = netbufReadBodySlot(src); // proto 95
	const u8 headnum = netbufReadHeadSlot(src);
	const f32 fovy = netbufReadF32(src);
	const f32 fovzoommult = netbufReadF32(src);
	char *name = netbufReadStr(src);
	const u8 coopbodytype = netbufReadU8(src); // F2 (proto 49)
	const s16 teamagentindex = netbufReadS16(src); // fojo (proto 90)

	if (src->error) {
		sysLogPrintf(LOG_WARNING, "NET: malformed CLC_SETTINGS from client %u", srccl->id);
		netServerKick(srccl, DISCONNECT_KICKED);
		return 1;
	}

	if (srccl->settings.name[0] && strncmp(srccl->settings.name, name, MAX_PLAYERNAME) != 0) {
		netChatPrintf(NULL, "%s is now known as %s", srccl->settings.name, name);
	}

	strncpy(srccl->settings.name, name, sizeof(srccl->settings.name) - 1);
	srccl->settings.name[sizeof(srccl->settings.name) - 1] = '\0'; // audit M2
	srccl->settings.options = options;
	srccl->settings.bodynum = bodynum;
	srccl->settings.headnum = headnum;
	srccl->settings.fovy = fovy;
	srccl->settings.fovzoommult = fovzoommult;
	srccl->settings.coopbodytype = (coopbodytype <= COOPBODY_RANDOM) ? coopbodytype : COOPBODY_FEMININE;
	// out of range is harmless: playerChooseBodyAndHead bounds-checks it and
	// falls back to the default head
	srccl->settings.teamagentindex = teamagentindex;

	return src->error;
}

u32 netmsgClcHitWrite(struct netbuf *dst, struct chrdata *chr, f32 damage, struct coord *vector, struct gset *gset, s16 hitpart, s16 side, s16 *arg10)
{
	netbufWriteU8(dst, CLC_HIT);
	netbufWriteU32(dst, g_NetTick);
	netbufWriteU32(dst, chr->prop->syncid);
	netbufWriteF32(dst, damage);
	netbufWriteCoord(dst, vector);
	netbufWriteGset(dst, gset);
	netbufWriteS16(dst, hitpart);
	netbufWriteS16(dst, side);
	netbufWriteS16(dst, arg10 ? arg10[0] : 0);
	netbufWriteS16(dst, arg10 ? arg10[1] : 0);
	netbufWriteS16(dst, arg10 ? arg10[2] : 0);
	return dst->error;
}

u32 netmsgClcHitRead(struct netbuf *src, struct netclient *srccl)
{
	const u32 tick          = netbufReadU32(src);
	const u32 target_syncid = netbufReadU32(src);
	const f32 damage        = netbufReadF32(src);
	struct coord vector; netbufReadCoord(src, &vector);
	struct gset gset; netbufReadGset(src, &gset);
	const s16 hitpart = netbufReadS16(src);
	const s16 side    = netbufReadS16(src);
	s16 arg10[3];
	arg10[0] = netbufReadS16(src);
	arg10[1] = netbufReadS16(src);
	arg10[2] = netbufReadS16(src);

	if (src->error || srccl->state < CLSTATE_GAME || g_NetMode != NETMODE_SERVER) {
		return src->error;
	}

	// the gset is the client's bytes: a weaponnum past the table indexed
	// g_Weapons out of bounds in every gset helper below
	if (gset.weaponnum > WEAPON_SUICIDEPILL) {
		static s32 badweaponlogged = 0;
		if (badweaponlogged < 5) {
			badweaponlogged++;
			sysLogPrintf(LOG_WARNING, "NET: CLC_HIT from client %u names weapon %u, dropped",
					srccl->id, (u32)gset.weaponnum);
		}
		return 0;
	}

	// diag: the disarm-in-netplay hunt. Did the client's disarm punch arrive,
	// and is it let through? (a "queued" line follows when it is)
	const bool isdisarm = gsetHasFunctionFlags(&gset, FUNCFLAG_DISARM);
	static s32 disarmlogged = 0;

	if (isdisarm && disarmlogged < 20) {
		struct prop *t = netSyncIdToProp(target_syncid);
		disarmlogged++;
		sysLogPrintf(LOG_NOTE, "NET: disarm hit from seat %d on syncid %u (%s) dmg %.2f dead %d",
				(s32)srccl->playernum, (u32)target_syncid,
				!t ? "no such prop" : (t->type == PROPTYPE_CHR ? "chr" : "not a chr"),
				damage, (srccl->player && srccl->player->isdead) ? 1 : 0);
	}

	// Authorization: only an alive combatant may report a hit. A spectator (or a
	// client with no allocated player) reporting a hit is the spectator-instakill
	// cheat — reject it outright. (netbufReadF32 already rejected non-finite
	// damage by flagging src->error above.)
	if (srccl->is_spectator || !srccl->player || !srccl->player->prop) {
		return src->error;
	}

	// A dead pawn cannot fire hitscan. Pre-fix clients echo OTHER players'
	// locally-simulated gunfire as their own CLC_HITs (see func0f0341dc's
	// isremote gate) — this server-side backstop stops a stale client from
	// double-applying damage and stealing kill credit at least while its pawn
	// is dead (the reported "AFK player with dozens of eliminations" state).
	// Cost: a legitimate hit claim arriving within ~RTT after the shooter's
	// death is dropped — rare, and many games void post-death hitscan anyway.
	if (srccl->player->isdead) {
		netDiagLogf("clchit_dead", "cl=%u pnum=%d tgtsid=%u dmg=%.1f",
				srccl->id, srccl->playernum, (u32)target_syncid, damage);
		return src->error;
	}

	// Reject non-positive damage (mirrors netmsgClcPropHitRead) and clamp the
	// magnitude to a sane backstop so a single packet can't push an absurd
	// finite value into the chr damage / health math. NOTE: hit detection is
	// still client-authoritative here — the proper fix is to recompute damage
	// server-side from the resolved weapon rather than trusting the wire value;
	// this guard only bounds the blast radius of a hostile client.
	if (damage <= 0.f) {
		return src->error;
	}
	const f32 clampeddamage = (damage > NET_MAX_HIT_DAMAGE) ? NET_MAX_HIT_DAMAGE : damage;

	// Reject hits whose tick falls outside the lag-compensation buffer.
	if (g_NetTick > tick && g_NetTick - tick > NET_LAGCOMP_SIZE) {
		return src->error;
	}

	// Find the target chr prop by syncid (O(1) lookup; only a chr/player target
	// is a valid hit).
	struct prop *target = netSyncIdToProp(target_syncid);
	if (target && target->type != PROPTYPE_CHR && target->type != PROPTYPE_PLAYER) {
		target = NULL;
	}

	if (!target || !target->chr) {
		return src->error;
	}

	// A client must never report shooting its OWN pawn — hitscan excludes self.
	// A self-targeted CLC_HIT means either the client's shotCalculateHits self-
	// intersected, or the target syncid mis-resolved to the shooter on the server.
	// Either way, applying it suicide-kills the victim and steals the real killer's
	// credit (observed: "master shot slave, registered as a suicide"; the killing
	// damage arrived with aprop == the victim). Reject it — the genuine killer's hit
	// is a separate report. The diag distinguishes the two roots: tgtsid == shootersid
	// means the client self-targeted; tgtsid != shootersid means a server-side syncid
	// resolution mismatch (a real hit on someone else landing on the shooter).
	if (srccl->player && srccl->player->prop && target == srccl->player->prop) {
		netDiagLogf("clchit_self", "cl=%u pnum=%d shootersid=%u tgtsid=%u",
				srccl->id, srccl->playernum,
				(u32)srccl->player->prop->syncid, (u32)target_syncid);
		return src->error;
	}

	// Enqueue for chrDamage in netEndFrame (after buffer reset, before flush)
	// so SVC_CHR_DAMAGE is actually broadcast to clients. Calling chrDamage
	// here during event processing would have it write to g_NetMsgRel just
	// before netStartFrame resets the buffer, discarding the broadcast.
	if (isdisarm && disarmlogged <= 20) {
		sysLogPrintf(LOG_NOTE, "NET: disarm hit queued on chr %d", (s32)target->chr->chrnum);
	}

	netServerEnqueueHit(target, clampeddamage, &vector, &gset, hitpart, side, arg10,
			(srccl->playernum < MAX_PLAYERS) ? (s32)srccl->playernum : -1,
			srccl->player ? srccl->player->prop : NULL);

	return src->error;
}

u32 netmsgClcPropHitWrite(struct netbuf *dst, struct prop *prop, f32 damage, struct coord *pos, s32 weaponnum)
{
	netbufWriteU8(dst, CLC_PROP_HIT);
	netbufWritePropPtr(dst, prop);
	netbufWriteF32(dst, damage);
	netbufWriteCoord(dst, pos);
	netbufWriteS8(dst, (s8)weaponnum);
	return dst->error;
}

u32 netmsgClcPropHitRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *prop = netbufReadPropPtr(src);
	const f32 damage = netbufReadF32(src);
	struct coord pos; netbufReadCoord(src, &pos);
	const s8 weaponnum = netbufReadS8(src);

	if (src->error || srccl->state < CLSTATE_GAME || g_NetMode != NETMODE_SERVER) {
		return src->error;
	}
	// Destructible non-chr props only (chr hits use CLC_HIT). Reject zero/negative
	// damage and anything that didn't resolve to a live obj prop.
	if (damage <= 0.f || !prop || !prop->obj
			|| prop->type == PROPTYPE_CHR || prop->type == PROPTYPE_PLAYER) {
		return src->error;
	}

	// Defer the objDamage (which broadcasts SVC_PROP_DAMAGE) to netEndFrame --
	// same reason as CLC_HIT: running it here writes to g_NetMsgRel just before
	// netStartFrame resets the buffer, discarding the broadcast.
	netServerEnqueuePropHit(prop, damage, &pos, (s32)weaponnum,
			(srccl->playernum < MAX_PLAYERS) ? (s32)srccl->playernum : -1);

	return src->error;
}

/* server -> client */

u32 netmsgSvcAuthWrite(struct netbuf *dst, struct netclient *authcl)
{
	netbufWriteU8(dst, SVC_AUTH);
	netbufWriteU8(dst, authcl - g_NetClients);
	netbufWriteU8(dst, g_NetMaxClients);
	netbufWriteU32(dst, g_NetTick);
	// proto 106: which build this server is, so a client can turn away an
	// unpublished one (c-updater-refuse-unsigned). Self-reported: it catches
	// a dev server left reachable, not a server that lies.
	const struct netbuild *b = netBuildLocal();
	netbufWriteU8(dst, b->channel);
	netbufWriteU8(dst, b->hasbundle);
	netbufWriteData(dst, b->bundle, NETBUILD_HASH_LEN);
	return dst->error;
}

u32 netmsgSvcAuthRead(struct netbuf *src, struct netclient *srccl)
{
	if (g_NetLocalClient->state != CLSTATE_AUTH) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_AUTH from server but we're not in AUTH state");
		return 1;
	}

	const u8 id = netbufReadU8(src);
	const u8 maxclients = netbufReadU8(src);
	g_NetTick = netbufReadU32(src);
	u8 channel = netbufReadU8(src);
	const u8 hasbundle = netbufReadU8(src);
	u8 bundle[NETBUILD_HASH_LEN];
	netbufReadData(src, bundle, sizeof(bundle));
	// id and maxclients are attacker-controlled. id is used immediately to index
	// g_NetClients[] and copy a whole netclient into that slot, so it must be a
	// real combatant slot in [1, NET_MAX_CLIENTS) (0 is the server, NET_MAX_CLIENTS
	// is the temp slot). maxclients must also be clamped to the array size.
	if (g_NetLocalClient->in.error || id == 0 || id >= (u32)NET_MAX_CLIENTS ||
			maxclients == 0 || maxclients > NET_MAX_CLIENTS) {
		sysLogPrintf(LOG_WARNING, "NET: malformed SVC_AUTH from server");
		return 1;
	}

	// a client refuses an unpublished server unless told otherwise
	// (Net.AllowUnpublished / --allow-unpublished; d-updater-unsigned-optin).
	// A channel this build doesn't know vouches for nothing. Refused here,
	// before the slot is taken; netStartFrame leaves once the read is done.
	if (channel > NETBUILD_CHANNEL_TEST) {
		channel = NETBUILD_CHANNEL_UNPUBLISHED;
	}
	{
		char hex[NETBUILD_HEX_LEN + 1] = "none";
		if (hasbundle) {
			netBuildHex(bundle, hex);
		}
		sysLogPrintf(LOG_NOTE, "NET: the server's build: %s, bundle %.12s", netBuildChannelName(channel), hex);
	}
	if (channel == NETBUILD_CHANNEL_UNPUBLISHED && !netAllowUnpublished()) {
		netRefuseServerBuild("the server runs an unpublished (unsigned) build; Net.AllowUnpublished or --allow-unpublished lets it in");
		return 0;
	}

	sysLogPrintf(LOG_NOTE, "NET: SVC_AUTH from server, our ID is %u", id);

	// there's at least one client, which is us, and we know maxclients as well
	g_NetMaxClients = maxclients;
	g_NetNumClients = 1;

	// we now know our proper ID, so move to the appropriate client slot and reset the old one
	g_NetLocalClient = &g_NetClients[id];
	g_NetClients[id] = g_NetClients[NET_MAX_CLIENTS];
	g_NetLocalClient->out.data = g_NetLocalClient->out_data;
	g_NetLocalClient->id = id;

	// clear out the old slot
	g_NetClients[NET_MAX_CLIENTS].id = NET_MAX_CLIENTS;
	g_NetClients[NET_MAX_CLIENTS].state = 0;
	g_NetClients[NET_MAX_CLIENTS].peer = NULL;

	// the server's client probably is in the lobby state by now
	g_NetClients[0].state = CLSTATE_LOBBY;

	g_NetLocalClient->state = CLSTATE_LOBBY;

	return src->error;
}

u32 netmsgSvcChatWrite(struct netbuf *dst, const char *str)
{
	netbufWriteU8(dst, SVC_CHAT);
	netbufWriteStr(dst, str);
	return dst->error;
}

u32 netmsgSvcChatRead(struct netbuf *src, struct netclient *srccl)
{
	const char *msg = netbufReadStr(src);
	if (msg && !src->error) {
		sysLogPrintf(LOG_CHAT, "%s", msg);
		netChatLogPush(msg);
		// the intercom's subscriber hears chat too: it is where the host's
		// answer to a forwarded `order` / `teleport` arrives
		if (netApiIsOn()) {
			char fields[600];
			s32 n = snprintf(fields, sizeof(fields), "\"text\":\"");
			n = netApiJsonEscape(fields, sizeof(fields) - 2, n, msg);
			snprintf(fields + n, sizeof(fields) - n, "\"");
			netApiEvent("chat", fields);
		}
	}
	return src->error;
}

u32 netmsgSvcAdminWrite(struct netbuf *dst, const char *line)
{
	netbufWriteU8(dst, SVC_ADMIN);
	netbufWriteStr(dst, line);
	return dst->error;
}

u32 netmsgSvcAdminRead(struct netbuf *src, struct netclient *srccl)
{
	const char *line = netbufReadStr(src);
	if (line && !src->error) {
		// Admin command output from the server — surface it in the console,
		// and in the lobby's chat lines: a refused setup (a server without
		// captain setups takes a captain's Match Setup for an admin push) was
		// otherwise only in pd.log, and the lobby looked as if it took.
		sysLogPrintf(LOG_CHAT, "%s", line);
		netChatLogPush(line);
	}
	return src->error;
}

u32 netmsgSvcStageStartWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, SVC_STAGE_START);

	netbufWriteU32(dst, g_NetTick);

	netbufWriteU64(dst, g_RngSeed);
	netbufWriteU64(dst, g_Rng2Seed);

	// Snapshot the music RNG seed so both sides can advance it independently
	// from now on without drifting. mpChooseTrack consumes from this seed
	// instead of g_RngSeed so non-music RNG consumers don't desync the music.
	g_NetMusicRngSeed = g_RngSeed;

	netbufWriteStageSlot(dst, g_StageNum); // proto 103

	if (g_StageNum == STAGE_TITLE || g_StageNum == STAGE_CITRAINING) {
		// going back to lobby, don't need anything else
		return dst->error;
	}

#ifndef PLATFORM_N64
	// fojo Team Missions: stage index + difficulty + the roles manifest. The
	// client runs netTeamEnterStage with the same roles, so both ends seat the
	// same operative/coop/anti layout. Wire playernum = dense players[] index.
	if (g_MissionConfig.isteam) {
		netbufWriteU8(dst, NETSTAGEMODE_TEAM);
		netbufWriteU8(dst, (u8)g_MissionConfig.stageindex);
		netbufWriteU8(dst, (u8)g_MissionConfig.difficulty);
		// the pd mode knobs (enemy health / damage / accuracy, 0..255): the
		// host's, so every machine divides damage by the same number
		netbufWriteU8(dst, g_MissionConfig.pdmodehealth);
		netbufWriteU8(dst, g_MissionConfig.pdmodedamage);
		netbufWriteU8(dst, g_MissionConfig.pdmodeaccuracy);
		// a role for every seat (proto 102): the Perfect Buddies sit in the
		// seats after the people
		for (s32 i = 0; i < MAX_SEATS; ++i) {
			netbufWriteU8(dst, g_Vars.playerroles[i]);
		}
		// and who each buddy is: the host's pick or roll, by name hash
		for (s32 i = 0; i < MAX_SEATS; ++i) {
			netbufWriteU32(dst, g_Vars.playerroles[i] == PLAYERROLE_BUDDY
					? modOperativeHash(g_Vars.buddyoperative[i]) : 0);
		}
		netbufWriteU8(dst, g_NetHostGhost); // fojo (proto 90): the host's pawn is a ghost (--dedicated)
		netbufWriteU8(dst, g_NetNumClients);
		for (s32 i = 0; i < g_NetMaxClients; ++i) {
			struct netclient *ncl = &g_NetClients[i];
			if (ncl->state) {
				netbufWriteU8(dst, ncl->id);
				netbufWriteU8(dst, ncl->playernum);
				netbufWriteU8(dst, (ncl->is_spectator || ncl->jip_pending_unspectate) ? 1 : 0);
				netbufWriteS16(dst, ncl->settings.teamagentindex); // fojo (proto 90): carousel pick
				ncl->state = CLSTATE_GAME;
			}
		}
		// fojo (proto 100): the mission loadout, the host's table as the lobby
		// left it. Nothing when it is not this stage's (a --team boot that
		// never built a lobby): everything is then the operative's everywhere.
		{
			const s32 n = (g_Loadout.stagenum == g_MissionConfig.stagenum) ? g_Loadout.numitems : 0;
			netbufWriteU8(dst, (u8)n);
			for (s32 i = 0; i < n; i++) {
				netbufWriteU8(dst, (u8)g_Loadout.weaponnums[i]);
				netbufWriteS8(dst, g_Loadout.holders[i]);
			}
		}
		return dst->error;
	}

	// Campaign co-op: a solo stage loaded with coopplayernum set. Send the co-op
	// mode byte + difficulty and skip the Combat Sim setup entirely; the client
	// loads the solo stage via the co-op branch in the read.
	if (g_Vars.coopplayernum >= 0) {
		netbufWriteU8(dst, NETSTAGEMODE_COOP);
		netbufWriteU8(dst, (u8)g_MissionConfig.difficulty);
		// Compact player manifest: {id, playernum} per connected client, promoting
		// each to CLSTATE_GAME (same effect as the combat manifest below). Without
		// this remote clients stay in LOBBY on the host, so the per-tick player-move
		// broadcast (gated state >= CLSTATE_GAME) skips them and players can't see
		// each other move.
		netbufWriteU8(dst, g_NetNumClients);
		for (s32 i = 0; i < g_NetMaxClients; ++i) {
			struct netclient *ncl = &g_NetClients[i];
			if (ncl->state) {
				netbufWriteU8(dst, ncl->id);
				netbufWriteU8(dst, ncl->playernum);
				// Spectator byte (proto 60): a mid-mission joiner rides the
				// manifest flagged spectator (sentinel playernum, set at
				// connect) so clients don't seat it as a combatant — co-op
				// has no round boundary, so unlike Combat Sim it stays a
				// spectator for the rest of the mission (until the drop-in
				// claim work lands). Still promoted to CLSTATE_GAME so the
				// per-tick broadcasts include it.
				netbufWriteU8(dst, (ncl->is_spectator || ncl->jip_pending_unspectate) ? 1 : 0);
				ncl->state = CLSTATE_GAME;
			}
		}
		// F2: per-player body-type bitmask. Already resolved in netPlayersAllocate
		// (runs before this, after playernums are assigned and before the chrbody is
		// built), so here we just ship it. proto 49
		netbufWriteU8(dst, g_NetCoopBodyBits);
		// F3: lives mutator — mode + count (host setting). proto 50
		netbufWriteU8(dst, (u8)g_NetCoopLivesMode);
		netbufWriteU8(dst, (u8)g_NetCoopLivesCount);
		return dst->error;
	}
#endif

	// game settings
	netbufWriteU8(dst, NETSTAGEMODE_COMBAT); // Combat Sim; co-op handled above
	netbufWriteU8(dst, g_MpSetup.scenario);
	netbufWriteU8(dst, g_MpSetup.scorelimit);
	netbufWriteU8(dst, g_MpSetup.timelimit);
	netbufWriteU16(dst, g_MpSetup.teamscorelimit);
	netbufWriteU32(dst, (u32)(g_MpSetup.chrslots & (MPCHRSLOTS_PLAYERS_MASK | NET_MPCHRSLOTS_BOTS_MASK))); // u32 since proto 75; bots clamped to NET_MAX_BOTS (offline-32-sims)
	netbufWriteU64(dst, g_MpSetup.options);
	netbufWriteData(dst, g_MpSetup.weapons, sizeof(g_MpSetup.weapons));
	// Per-slot weapon function flags (FNFLAG_*) — preset fn restrictions and
	// playlist weapon-function bans (NET_PROTOCOL_VER >= 58). Clients apply
	// these to their local g_MpSlotFnFlags so the bgun*FunctionDisabled gates
	// fire identically on both ends; previously clients evaluated all-zero
	// flags (the documented PORT_WEAPON_PRESETS.md wire gap).
	netbufWriteData(dst, g_MpSlotFnFlags, sizeof(g_MpSlotFnFlags));
	// KotH static-hill index (NET_PROTOCOL_VER >= 28). 0 = Random; 1..N = hillpads[index-1].
	// Both sides need the same value before kohInitProps runs to keep g_RngSeed in sync
	// (the static-pick path skips rngRandom).
	netbufWriteU8(dst, g_MpSetup.kohstatichill);
	// CTC per-team base pins (NET_PROTOCOL_VER >= 29). 0 = Random; 1..4 = spawnpadsperteam[N-1].
	// Server + client must agree before ctcInitProps team-assignment loop runs.
	for (s32 i = 0; i < 4; ++i) {
		netbufWriteU8(dst, g_MpSetup.ctcteambase[i]);
	}
	// HTB / HTM static spawn pins (NET_PROTOCOL_VER >= 29). 0 = Random; 1..N = padnums[N-1].
	// Server + client must agree before htbCreateToken / htbCreateUplink runs.
	netbufWriteU8(dst, g_MpSetup.htbstaticpad);
	netbufWriteU8(dst, g_MpSetup.htmstaticpad);
	// Graffiti timed-claim seconds (NET_PROTOCOL_VER >= 68). Claiming is
	// host-authoritative (only the server's paintTick claims rooms), so this
	// is mirrored for consistency / menu display, not determinism.
	netbufWriteU8(dst, g_MpSetup.paintclaimtime);
	// Zones score-cycle / capture-hold seconds (NET_PROTOCOL_VER >= 69).
	// Same host-authoritative arrangement as paintclaimtime above.
	netbufWriteU8(dst, g_MpSetup.zonescoretime);
	netbufWriteU8(dst, g_MpSetup.zonecapturetime);
	// Elimination lives mode / count (NET_PROTOCOL_VER >= 70). Same
	// host-authoritative arrangement.
	netbufWriteU8(dst, g_MpSetup.elimlivesmode);
	netbufWriteU8(dst, g_MpSetup.elimlives);
	// Race laps / finish timer (NET_PROTOCOL_VER >= 72). Same arrangement.
	netbufWriteU8(dst, g_MpSetup.racelaps);
	netbufWriteU8(dst, g_MpSetup.racepitytime);
	// Respawn delay lockout (NET_PROTOCOL_VER >= 77).
	netbufWriteU8(dst, g_MpSetup.respawndelay);
	// Challenge difficulty override (NET_PROTOCOL_VER >= 87): forced player
	// count for challenge scaling, 0 = auto. Combat-Sim block only.
	netbufWriteU8(dst, (u8)g_MpChallengeNumPlayers);

	// who the fuck is in the game
	netbufWriteU8(dst, g_NetNumClients);
	for (s32 i = 0; i < g_NetMaxClients; ++i) {
		struct netclient *ncl = &g_NetClients[i];
		if (ncl->state) {
			// Spectator clients have no config (skipped by netPlayersAllocate),
			// so don't dereference cfg->base.team here. The settings.team value
			// the spectator brought into the lobby stays as-is.
			if (ncl->config) {
#ifndef PLATFORM_N64
				// Hosted-game team fix: a combatant whose server-side config team was
				// never assigned carries the 0xff "no team" sentinel — the dedicated /
				// Host-Online host never runs the challenge/lobby menu that would force
				// it (CLC_SETTINGS doesn't carry team; team is server-authoritative).
				// That syncs back as "no team": in challenges there's no Team Red so the
				// human side can't win (match fails), and it also trips
				// menuGetTeamTitlebarColours. Normalize an unset combatant to Team 0
				// (Red) — challenges put ALL humans on Red anyway, and 0xff is never a
				// valid team. Persisted to the config so the server's own team scoring /
				// win-condition agrees with what the client renders. (Listen hosts set
				// team via the local menu, so config is already valid — this is a no-op
				// there. Proper per-player team assignment for non-challenge hosted team
				// games is a separate gap; everyone-Red is at least a valid state.)
				if (ncl->config->base.team == 0xff) {
					ncl->config->base.team = 0;
				}
#endif
				ncl->settings.team = ncl->config->base.team;
			}
			netbufWriteU8(dst, ncl->id);
			netbufWriteU8(dst, ncl->playernum);
			netbufWriteU8(dst, ncl->settings.team);
			netbufWriteU16(dst, ncl->settings.options);
			netbufWriteBodySlot(dst, ncl->settings.bodynum); // proto 95: by name for mod rows
			netbufWriteHeadSlot(dst, ncl->settings.headnum);
			netbufWriteF32(dst, ncl->settings.fovy);
			netbufWriteF32(dst, ncl->settings.fovzoommult);
			netbufWriteStr(dst, ncl->settings.name);
			// Spectator flag (NET_PROTOCOL_VER >= 27). Bumped at the tail of
			// the per-client block so older fields stay byte-compatible if we
			// ever need a downgrade path.
			netbufWriteU8(dst, ncl->is_spectator);
			netbufWriteS16(dst, ncl->settings.teamagentindex); // fojo: carousel pick (proto 90)
			memset(ncl->inmove, 0, sizeof(ncl->inmove));
			memset(ncl->outmove, 0, sizeof(ncl->outmove));
			ncl->inmove_head = 0;
			ncl->lerpticks = 0;
			ncl->outmoveack = 0;
			ncl->state = CLSTATE_GAME;
		}
	}

	// Sim bot configs — without these the client's g_BotConfigsArray stays
	// default and botmgrAllocateBot picks default heads/bodies on the
	// client side, so sims show up wearing the wrong models/colors. Send
	// all NET_MAX_BOTS slots so the array is fully reconstructable; difficulty
	// is what gates which slots actually spawn so it has to come along too.
	netbufWriteU8(dst, NET_MAX_BOTS);
	for (s32 i = 0; i < NET_MAX_BOTS; ++i) {
		const struct mpbotconfig *bot = &g_BotConfigsArray[i];
		netbufWriteHeadSlot(dst, bot->base.mpheadnum); // proto 95: by name for mod rows
		netbufWriteBodySlot(dst, bot->base.mpbodynum);
		netbufWriteU8(dst, bot->base.team);
		netbufWriteU8(dst, bot->type);
		netbufWriteU8(dst, bot->difficulty);
		netbufWriteStr(dst, bot->base.name);
	}

	return dst->error;
}

u32 netmsgSvcStageStartRead(struct netbuf *src, struct netclient *srccl)
{
	if (srccl->state != CLSTATE_LOBBY) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_STAGE from server but we're not in LOBBY state");
		return 1;
	}

	g_NetTick = netbufReadU32(src);

	g_NetRngSeeds[0] = netbufReadU64(src);
	g_NetRngSeeds[1] = netbufReadU64(src);
	g_NetRngLatch = true;

	// Mirror the server's snapshot for music selection so mpChooseTrack stays
	// in sync; this seed is advanced only by track picks, not by other RNG.
	g_NetMusicRngSeed = g_NetRngSeeds[0];

	const u8 stagenum = netbufReadStageSlot(src); // proto 103

	if (stagenum == NETSTAGE_UNKNOWN && !src->error) {
		// a level the mod handshake let through but this machine placed no
		// row for: loading anything else would be a different level
		sysLogPrintf(LOG_WARNING, "NET: the server started a level this machine does not have");
		netChatLogPush("the server started a level you don't have loaded");
		src->error = 1;
		return src->error;
	}

	if (stagenum == STAGE_TITLE || stagenum == STAGE_CITRAINING) {
		// server went back to lobby, we don't really care
		return src->error;
	}

	const u8 mode = netbufReadU8(src);

#ifndef PLATFORM_N64
	// fojo Team Missions: roles manifest + player manifest, then the same
	// accept path the host ran (netTeamEnterStage).
	if (mode == NETSTAGEMODE_TEAM) {
		const u8 stageindex = netbufReadU8(src);
		const u8 difficulty = netbufReadU8(src);
		const u8 pdhealth = netbufReadU8(src);
		const u8 pddamage = netbufReadU8(src);
		const u8 pdaccuracy = netbufReadU8(src);
		u8 roles[MAX_SEATS];
		for (s32 i = 0; i < MAX_SEATS; ++i) {
			roles[i] = netbufReadU8(src);
			// a person's role only where a person can sit (proto 102)
			if (roles[i] > PLAYERROLE_BUDDY
					|| (i >= MAX_PLAYERS && roles[i] != PLAYERROLE_BUDDY)) {
				roles[i] = PLAYERROLE_NONE;
			}
		}
		u32 buddyops[MAX_SEATS];
		for (s32 i = 0; i < MAX_SEATS; ++i) {
			buddyops[i] = netbufReadU32(src);
		}
		const u8 hostghost = netbufReadU8(src); // fojo (proto 90)
		const u8 numplayers = netbufReadU8(src);
		for (u8 p = 0; p < numplayers; ++p) {
			const u8 id = netbufReadU8(src);
			const u8 pn = netbufReadU8(src);
			const u8 spec = netbufReadU8(src);
			const s16 teamagentindex = netbufReadS16(src); // fojo (proto 90)
			struct netclient *ncl = netResolveWireClient(id);
			if (ncl && ncl != g_NetLocalClient) {
				ncl->settings.teamagentindex = teamagentindex;
			}
			if (!spec && pn >= MAX_PLAYERS) {
				sysLogPrintf(LOG_WARNING, "NET: SVC_STAGE bad team playernum %u for client %u", pn, id);
				return 2;
			}
			if (ncl) {
				ncl->id = id;
				ncl->is_spectator = spec;
				ncl->playernum = spec ? NET_PLAYERNUM_SPECTATOR : pn;
				ncl->state = CLSTATE_GAME;
				ncl->player = NULL;
			}
		}
		// fojo (proto 100): the mission loadout
		u8 loitems[LOADOUT_MAX_ITEMS];
		s8 loholders[LOADOUT_MAX_ITEMS];
		s32 lonum = 0;
		const u8 lowire = netbufReadU8(src);
		for (s32 i = 0; i < lowire; i++) {
			const u8 weaponnum = netbufReadU8(src);
			const s8 holder = netbufReadS8(src);
			if (lonum < LOADOUT_MAX_ITEMS) {
				loitems[lonum] = weaponnum;
				loholders[lonum] = holder;
				lonum++;
			}
		}
		if (src->error) {
			return src->error;
		}
		if (stageindex >= NUM_SOLOSTAGES) {
			sysLogPrintf(LOG_WARNING, "NET: SVC_STAGE bad team stage index %u", stageindex);
			return 2;
		}
		g_NetLocalClient->state = CLSTATE_GAME;
		g_NetHostGhost = hostghost ? 1 : 0;
		g_MissionConfig.pdmodehealth = pdhealth;
		g_MissionConfig.pdmodedamage = pddamage;
		g_MissionConfig.pdmodeaccuracy = pdaccuracy;
		loadoutNetSet(g_SoloStages[stageindex].stagenum, (s32)difficulty, lonum, loitems, loholders);
		netTeamEnterStage((s32)stageindex, (s32)difficulty, roles, buddyops);
		return src->error;
	}

	// Campaign co-op: load the solo stage via the co-op path (mainmenu-style),
	// NOT mpStartMatch. Combat Sim setup is not on the wire in this mode.
	if (mode == NETSTAGEMODE_COOP) {
		const u8 difficulty = netbufReadU8(src);
		// Compact player manifest (mirror of the write): set every client's
		// playernum and promote to CLSTATE_GAME so the per-tick player-move sync
		// includes them. netPlayersAllocate (playermgr.c) then binds cl->player by
		// playernum during the stage load below.
		// Spectator entries (proto 60) are mid-mission JIP joiners: they get
		// the sentinel playernum (never a combatant slot — the old forced
		// is_spectator=0 plus the joiner's memset playernum 0 made the joiner
		// seat itself on a local copy of the HOST's pawn that nothing drove)
		// and don't count toward the co-op player allocation below.
		const u8 numplayers = netbufReadU8(src);
		u8 numcombatants = 0;
		for (u8 p = 0; p < numplayers; ++p) {
			const u8 id = netbufReadU8(src);
			const u8 pn = netbufReadU8(src);
			const u8 spec = netbufReadU8(src);
			struct netclient *ncl = netResolveWireClient(id);
			// playernum indexes g_PlayerConfigsArray[] and g_Vars.players[] in
			// netPlayersAllocate, whose overflow guard only runs on the server —
			// so on a client the wire value must be validated here or it lands
			// unchecked in both. Park an out-of-range entry as a spectator.
			if (!spec && pn >= MAX_PLAYERS) {
				sysLogPrintf(LOG_WARNING, "NET: SVC_STAGE bad co-op playernum %u for client %u", pn, id);
				return 2;
			}
			if (ncl) {
				ncl->id = id;
				ncl->is_spectator = spec;
				ncl->playernum = spec ? NET_PLAYERNUM_SPECTATOR : pn;
				ncl->state = CLSTATE_GAME;
				ncl->player = NULL;
			}
			if (!spec) {
				++numcombatants;
			}
		}
		// F2: per-player body-type bitmask (proto 49). Applied before
		// netCoopEnterStage so it is set when the stage loads / chooses bodies;
		// the client's netCoopEnterStage is gated not to re-resolve it.
		g_NetCoopBodyBits = netbufReadU8(src);
		// F3: lives mutator mode + count (proto 50). The client uses the mode to
		// gate its revive path; the host drives the authoritative counters.
		g_NetCoopLivesMode = netbufReadU8(src);
		g_NetCoopLivesCount = netbufReadU8(src);
		if (src->error) {
			return src->error;
		}
		g_NetLocalClient->state = CLSTATE_GAME;
		g_MissionConfig.stageindex = 0; // TODO: sync index for briefing/HUD
		// numcombatants (manifest count MINUS spectators) sizes the shared
		// F3 lives pool. The SLOT allocation is the fixed NET_COOP_MAX_SLOTS
		// inside netCoopEnterStage on every machine — slots beyond the
		// seated players park dormant for drop-in claims.
		netCoopEnterStage((s32)stagenum, (s32)difficulty, (s32)numcombatants);
		return src->error;
	}
#endif

	g_MpSetup.stagenum = stagenum;

	// g_MpSetup.scenario indexes g_MpScenarios[] (a table of function pointers)
	// at ~36 unguarded sites, starting with scenarioInit() inside mpStartMatch
	// below. A wire byte of 0-255 straight into it reads a struct of function
	// pointers past the end of a MPSCENARIO_COUNT-row table and CALLS through
	// it, every frame. Reject the message instead.
	{
		const u8 wirescenario = netbufReadU8(src);

		if (wirescenario >= MPSCENARIO_COUNT) {
			sysLogPrintf(LOG_WARNING, "NET: SVC_STAGE bad scenario %u from server", wirescenario);
			return 2;
		}

		g_MpSetup.scenario = wirescenario;
	}

	g_MpSetup.scorelimit = netbufReadU8(src);
	g_MpSetup.timelimit = netbufReadU8(src);
	g_MpSetup.teamscorelimit = netbufReadU16(src);
	g_MpSetup.chrslots = netbufReadU32(src); // u32 since proto 75
	g_MpSetup.options = netbufReadU64(src);
	netbufReadData(src, g_MpSetup.weapons, sizeof(g_MpSetup.weapons));
	// Per-slot fn-flags (proto 58): wire-authoritative, same lifecycle as the
	// weapons block above. mpStartMatch on the client doesn't call
	// mpApplyWeaponSet (the reset path), so these survive until match start.
	netbufReadData(src, g_MpSlotFnFlags, sizeof(g_MpSlotFnFlags));
	g_MpSetup.kohstatichill = netbufReadU8(src);
	for (s32 i = 0; i < 4; ++i) {
		g_MpSetup.ctcteambase[i] = netbufReadU8(src);
	}
	g_MpSetup.htbstaticpad = netbufReadU8(src);
	g_MpSetup.htmstaticpad = netbufReadU8(src);
	g_MpSetup.paintclaimtime = netbufReadU8(src);
	g_MpSetup.zonescoretime = netbufReadU8(src);
	g_MpSetup.zonecapturetime = netbufReadU8(src);
	g_MpSetup.elimlivesmode = netbufReadU8(src);
	g_MpSetup.elimlives = netbufReadU8(src);
	g_MpSetup.racelaps = netbufReadU8(src);
	g_MpSetup.racepitytime = netbufReadU8(src);
	g_MpSetup.respawndelay = netbufReadU8(src);
	g_MpChallengeNumPlayers = netbufReadU8(src); // proto 87: challenge difficulty override
	strcpy(g_MpSetup.name, "server");

	if (src->error) {
		sysLogPrintf(LOG_WARNING, "NET: malformed SVC_STAGE from server");
		return 1;
	}

	// read players
	const u8 numplayers = netbufReadU8(src);
	if (src->error || !numplayers || numplayers > g_NetMaxClients + 1) {
		sysLogPrintf(LOG_WARNING, "NET: malformed SVC_STAGE from server");
		return 2;
	}

	for (u8 i = 0; i < numplayers; ++i) {
		const u8 id = netbufReadU8(src);
		struct netclient *ncl = netResolveWireClient(id);
		if (!ncl) {
			sysLogPrintf(LOG_WARNING, "NET: SVC_STAGE bad client id %u from server", id);
			return 2;
		}
		ncl->playernum = netbufReadU8(src);
		// netPlayersAllocate indexes g_PlayerConfigsArray[MAX_MPPLAYERCONFIGS]
		// and g_Vars.players[MAX_PLAYERS] with this, and its overflow guard is
		// inside an `if (g_NetMode == NETMODE_SERVER)` block — so on a client
		// nothing else bounds it. NET_PLAYERNUM_SPECTATOR is the one legal
		// out-of-range value.
		if (ncl->playernum >= MAX_PLAYERS && ncl->playernum != NET_PLAYERNUM_SPECTATOR) {
			sysLogPrintf(LOG_WARNING, "NET: SVC_STAGE bad playernum %u for client %u from server",
					ncl->playernum, id);
			return 2;
		}
		ncl->settings.team = netbufReadU8(src);
		if (ncl != g_NetLocalClient) {
			ncl->id = id;
			ncl->settings.options = netbufReadU16(src);
			ncl->settings.bodynum = netbufReadBodySlot(src); // proto 95
			ncl->settings.headnum = netbufReadHeadSlot(src);
			ncl->settings.fovy = netbufReadF32(src);
			ncl->settings.fovzoommult = netbufReadF32(src);
			char *name = netbufReadStr(src);
			if (name) {
				strncpy(ncl->settings.name, name, sizeof(ncl->settings.name) - 1);
				ncl->settings.name[sizeof(ncl->settings.name) - 1] = '\0'; // audit M2
			} else {
				sysLogPrintf(LOG_WARNING, "NET: malformed SVC_STAGE from server");
				return 3;
			}
		} else {
			// skip our own settings except for the team and player number.
			// fojo: body and head are slots since proto 95 (a byte and a
			// name each); this skip still stepped over two bytes, so every
			// Combat Simulator start was misread from here on and dropped
			// as malformed - a joiner sat in the hub while the match ran.
			netbufReadU16(src);
			(void)netbufReadBodySlot(src);
			(void)netbufReadHeadSlot(src);
			netbufReadF32(src);
			netbufReadF32(src);
			netbufReadStr(src);
		}
		// Spectator flag (NET_PROTOCOL_VER >= 27). Read for every client
		// including the local one so the client knows whether the host is
		// observing. Force playernum to the sentinel for spectators — the
		// wire value may be a stale combatant slot from before the toggle.
		ncl->is_spectator = netbufReadU8(src);
		if (ncl->is_spectator) {
			ncl->playernum = NET_PLAYERNUM_SPECTATOR;
		}
		// fojo (proto 90): every player's carousel pick; our own stays ours
		{
			const s16 teamagentindex = netbufReadS16(src);
			if (ncl != g_NetLocalClient) {
				ncl->settings.teamagentindex = teamagentindex;
			}
		}
		ncl->state = CLSTATE_GAME;
		ncl->player = NULL;
	}

	if (src->error) {
		return src->error;
	}

	// set teams on the player configs, but swap teams with the server player
	// because we haven't swapped player numbers yet (see netPlayersAlloc)
	for (u32 i = 0; i < NET_MAX_CLIENTS; ++i) {
		struct netclient *ncl = &g_NetClients[i];
		if (ncl->state) {
			u32 playernum = 0;
#ifndef PLATFORM_N64
			// Dedicated / spectator-host servers: g_NetClients[0] is the SPECTATOR
			// HOST (playernum 0xFE), NOT a combatant, and netPlayersAllocate does NO
			// slot-0 swap (the local client keeps its server playernum — see
			// s_netSlot0SwapOccupant, NULL for the first joiner). The P2P swap below
			// would then hand the LOCAL client playernum 0xFE — rejected by the
			// < MAX_PLAYERS guard, so the master ends up with NO TEAM (the "challenge
			// has no Team Red, match auto-fails" bug) — and would smear the spectator
			// host's team over a real slot. When slot 0 isn't a combatant, skip the
			// swap entirely: each client's team goes straight to its own playernum,
			// and spectators (>= MAX_PLAYERS) fall out via the guard.
			if (g_NetClients[0].playernum >= MAX_PLAYERS) {
				if (ncl->playernum < MAX_PLAYERS) {
					g_PlayerConfigsArray[ncl->playernum].base.team = ncl->settings.team;
				}
				continue;
			}
#endif
			if (ncl->id == 0) {
				playernum = g_NetLocalClient->playernum;
			} else if (ncl == g_NetLocalClient) {
				playernum = g_NetClients[0].playernum;
			} else {
				playernum = ncl->playernum;
			}
			// playernum may be the spectator sentinel (0xFE) or, if a prior
			// field was corrupt, any byte value — never index the config array
			// with it unguarded.
			if (playernum < MAX_PLAYERS) {
				g_PlayerConfigsArray[playernum].base.team = ncl->settings.team;
			}
		}
	}

	// Sim bot configs. Must be read here, before mpStartMatch, because that's
	// what spawns the bots — and botmgrAllocateBot copies from
	// g_BotConfigsArray to pick each bot's head, body, team, type, difficulty,
	// and name. Without this read the client uses its default array (whatever
	// the local "Combat Sim" menu was last set to) so sims show up with the
	// wrong models and names. Must match the write in netmsgSvcStageStartWrite.
	const u8 numbots = netbufReadU8(src);
	if (src->error || numbots != NET_MAX_BOTS) {
		sysLogPrintf(LOG_WARNING, "NET: malformed SVC_STAGE bot config block from server (got %u, want %d)", numbots, NET_MAX_BOTS);
		return 4;
	}
	for (s32 i = 0; i < numbots; ++i) {
		struct mpbotconfig *bot = &g_BotConfigsArray[i];
		bot->base.mpheadnum = netbufReadHeadSlot(src); // proto 95
		bot->base.mpbodynum = netbufReadBodySlot(src);
		bot->base.team = netbufReadU8(src);
		bot->type = netbufReadU8(src);
		bot->difficulty = netmsgSanitizeBotDifficulty(netbufReadU8(src));
		char *name = netbufReadStr(src);
		if (name) {
			strncpy(bot->base.name, name, sizeof(bot->base.name) - 1);
			bot->base.name[sizeof(bot->base.name) - 1] = '\0';
		}
	}

	if (src->error) {
		sysLogPrintf(LOG_WARNING, "NET: malformed SVC_STAGE bot configs from server");
		return 5;
	}

	g_NetNumClients = numplayers;

	sysLogPrintf(LOG_NOTE, "NET: SVC_STAGE from server: going to stage 0x%02x with %u players", g_MpSetup.stagenum, numplayers);

	// Diagnostic: log right before AND after mpStartMatch so a crash inside
	// stage init shows up as the "_pre" line being the last entry in the
	// diag log. Originally only the server logged stage_start, which made
	// "client crashes on Skedar" invisible — nothing between client_start
	// and the actual segfault.
	netDiagLogf("stage_start_pre", "stage=%u numplayers=%u numbots=%u",
		(u32)g_MpSetup.stagenum, (u32)numplayers, (u32)numbots);

	mpStartMatch();
	menuStop();

	netDiagLogf("stage_start_post", "stage=%u", (u32)g_MpSetup.stagenum);

	return 0;
}

u32 netmsgSvcStageEndWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, SVC_STAGE_END);

	for (s32 i = 0; i < g_NetMaxClients; ++i) {
		struct netclient *ncl = &g_NetClients[i];
		if (ncl->state) {
			ncl->state = CLSTATE_LOBBY;
			ncl->playernum = 0;
			if (ncl->player) {
				ncl->player->client = NULL;
				ncl->player->isremote = false;
				ncl->player = NULL;
			}
			if (ncl->config) {
				ncl->config->client = NULL;
				ncl->config = NULL;
			}
		}
	}

	return dst->error;
}

u32 netmsgSvcStageEndRead(struct netbuf *src, struct netclient *srccl)
{
	for (s32 i = 0; i < g_NetMaxClients; ++i) {
		struct netclient *ncl = &g_NetClients[i];
		if (ncl->state) {
			ncl->state = CLSTATE_DISCONNECTED;
			ncl->player = NULL;
			ncl->config = NULL;
		}
	}

	g_NetLocalClient->state = CLSTATE_LOBBY;

	g_NumReasonsToEndMpMatch = 1;
	mainEndStage();

	return src->error;
}

u32 netmsgSvcObjectiveWrite(struct netbuf *dst)
{
	// Host-authoritative objective status mirror. count = g_ObjectiveLastIndex+1
	// (number of objectives loaded for this stage; identical on the client, which
	// loaded the same setup), then one status byte each.
	s32 count = g_ObjectiveLastIndex + 1;
	if (count < 0) { count = 0; }
	if (count > MAX_OBJECTIVES) { count = MAX_OBJECTIVES; }

	netbufWriteU8(dst, SVC_OBJECTIVE);
	netbufWriteU8(dst, (u8)count);
	for (s32 i = 0; i < count; ++i) {
		netbufWriteU8(dst, (u8)g_ObjectiveStatuses[i]);
	}

	return dst->error;
}

u32 netmsgSvcObjectiveRead(struct netbuf *src, struct netclient *srccl)
{
	s32 count = netbufReadU8(src);
	if (count > MAX_OBJECTIVES) { count = MAX_OBJECTIVES; }

	for (s32 i = 0; i < count; ++i) {
		u8 status = netbufReadU8(src);
		if (!src->error) {
			// Mirror the host's authoritative status. The "Objective N Completed" toast
			// is driven solely by objectivesCheckAll on the client (its co-op fallback
			// shows it once the objective reads COMPLETE via this latch) — showing it
			// here too just created a duplicate that competed for the same screen slot.
			g_NetCoopObjStatuses[i] = status;
		}
	}

	return src->error;
}

u32 netmsgSvcChrSpawnWrite(struct netbuf *dst, struct prop *prop, f32 angle, u32 spawnflags, s8 buddy)
{
	struct chrdata *chr = prop->chr;

	netbufWriteU8(dst, SVC_CHR_SPAWN);
	netbufWriteU32(dst, prop->syncid);
	netbufWriteS16(dst, (s16)chr->bodynum);
	netbufWriteS16(dst, (s16)chr->headnum);
	netbufWriteU32(dst, spawnflags);
	netbufWriteF32(dst, angle);
	netbufWriteCoord(dst, &prop->pos);
	netbufWriteRooms(dst, prop->rooms, ARRAYCOUNT(prop->rooms));
	netbufWriteS8(dst, buddy); // proto 102: the aibuddies[] slot, -1 for none

	return dst->error;
}

u32 netmsgSvcStageFlagsWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, SVC_STAGE_FLAGS);
	netbufWriteU32(dst, g_StageFlags);
	return dst->error;
}

u32 netmsgSvcStageFlagsRead(struct netbuf *src, struct netclient *srccl)
{
	const u32 flags = netbufReadU32(src);
	if (!src->error) {
		// Host-authoritative mirror, but OR-merge the flags this client's OWN scripts
		// set locally (g_NetCoopLocalStageFlags). Combat NPC AI is gated off on the
		// client, but the setup's objective-monitor scripts still run here (they also
		// hand out mission-start equipment, so they can't be gated off). A monitor's
		// loop guard is often a stage flag — if the host hasn't set it yet (e.g. it
		// can't see a client-thrown ECM mine), a plain overwrite would clear the
		// client's local set every mirror tick and the monitor would re-enter its
		// "complete" branch forever, re-firing show_hudmsg + the looping ECM sound.
		// OR-merging the local set lets the guard latch. Host-cleared bits the client
		// never set locally are still mirrored exactly.
		g_StageFlags = flags | g_NetCoopLocalStageFlags;
	}
	return src->error;
}

u32 netmsgSvcAlarmWrite(struct netbuf *dst, u8 active)
{
	netbufWriteU8(dst, SVC_ALARM);
	netbufWriteU8(dst, active);
	return dst->error;
}

u32 netmsgSvcAlarmRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 active = netbufReadU8(src);

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	// Host-authoritative alarm mirror (proto 85). The alarm was fully
	// unsynced: it's raised by host-side NPC AI (gated off on clients) or
	// scripts, so a client never heard the klaxon and every alarmIsActive()
	// conditional in its locally-running monitor scripts read false (silent
	// script divergence). Plain overwrite — a client's own monitor script may
	// flip it a beat early, but the host runs the same script and the states
	// converge within one mirror tick. alarmDeactivate also stops the local
	// klaxon audio loop.
	if (active) {
		if (!alarmIsActive()) {
			alarmActivate();
		}
	} else {
		if (alarmIsActive()) {
			alarmDeactivate();
		}
	}

	return src->error;
}

u32 netmsgSvcCutsceneWrite(struct netbuf *dst, s32 active, s16 animnum)
{
	netbufWriteU8(dst, SVC_CUTSCENE);
	netbufWriteU8(dst, (u8)(active != 0));
	netbufWriteS16(dst, animnum);
	return dst->error;
}

u32 netmsgSvcCutsceneRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 active = netbufReadU8(src);
	const s16 animnum = netbufReadS16(src);

	if (src->error) {
		return src->error;
	}

	netCutsceneHistoryNote(active, animnum);

	if (active) {
		// Start (or re-point to) the host's cutscene if we're not already playing it.
		// The client may have started its own copy via the cutscene trigger chr's AI,
		// so this is idempotent — only (re)start on a different anim or if not in one.
		if (g_Vars.tickmode != TICKMODE_CUTSCENE || g_CutsceneAnimNum != animnum) {
			playerStartCutscene(animnum);
		}
	} else {
		// Host ended the scene — end ours too. The script-driven end (ai00dd ->
		// playerEndCutscene) never runs on the client, so without this the client is
		// stranded mid-cutscene until poked. This is the core fix.
		if (g_Vars.tickmode == TICKMODE_CUTSCENE) {
			// ended with frames left is the host's skip: the client's list
			// for this scene has to take its skip branch as well
			netCutsceneEndedEarly(g_CutsceneAnimNum, animGetNumFrames(g_CutsceneAnimNum) - 1 - g_CutsceneCurAnimFrame60);
			playerEndCutscene();
		}
	}

	return src->error;
}

// F3 lives: a respawn-notification carrying the recipient's remaining lives. The
// host targets it (broadcast for a shared pool, unicast to the victim for
// per-player); the recipient shows "N lives remaining" to its local player.
u32 netmsgSvcCoopLivesWrite(struct netbuf *dst, s32 count)
{
	if (count < 0) { count = 0; }
	if (count > 255) { count = 255; }
	netbufWriteU8(dst, SVC_COOP_LIVES);
	netbufWriteU8(dst, (u8)count);
	return dst->error;
}

u32 netmsgSvcCoopLivesRead(struct netbuf *src, struct netclient *srccl)
{
	const s32 count = netbufReadU8(src);
	if (!src->error) {
		netCoopShowLivesMsg(count);
	}
	return src->error;
}

u32 netmsgSvcChrTalkWrite(struct netbuf *dst, struct prop *prop, s32 audioid)
{
	netbufWriteU8(dst, SVC_CHR_TALK);
	netbufWritePropPtr(dst, prop);
	netbufWriteU16(dst, (u16)audioid);
	return dst->error;
}

u32 netmsgSvcChrTalkRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *chrprop = netbufReadPropPtr(src);
	const u16 audioid = netbufReadU16(src);

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!chrprop || !chrprop->chr) {
		return src->error;
	}

	// Play the NPC's voice line positionally on the chr, matching the server's
	// quip/conversation psCreate (PSTYPE_CHRTALK so the chr's prior talk channel
	// is evicted when it speaks again).
	psStopSound(chrprop, PSTYPE_CHRTALK, 0xffff);
	psCreate(0, chrprop, audioid, -1, -1, PSFLAG_FORPROP, 0, PSTYPE_CHRTALK,
			0, -1, 0, -1, -1, -1, -1);

	return src->error;
}

u32 netmsgSvcChrLineWrite(struct netbuf *dst, struct prop *prop, s32 audioid, s32 textid, u8 colour, u8 flags)
{
	netbufWriteU8(dst, SVC_CHR_LINE);
	netbufWritePropPtr(dst, prop);
	netbufWriteU16(dst, (u16)audioid);
	netbufWriteS16(dst, (s16)textid);
	netbufWriteU8(dst, colour);
	netbufWriteU8(dst, flags);
	return dst->error;
}

/**
 * A guard's line as the host's script spoke it (proto 101). The voice plays
 * on the chr as SVC_CHR_TALK does; the text goes to this machine's own seat
 * through the same calls the host made, so the player's subtitle options and
 * the sound filter decide here, as they do for the host's own player.
 */
u32 netmsgSvcChrLineRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *chrprop = netbufReadPropPtr(src);
	const u16 audioid = netbufReadU16(src);
	const s16 textid = netbufReadS16(src);
	const u8 colour = netbufReadU8(src);
	const u8 flags = netbufReadU8(src);
	s32 channelnum = -1;

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if ((flags & NETLINE_VOICE) && chrprop && chrprop->chr) {
		psStopSound(chrprop, PSTYPE_CHRTALK, 0xffff);
		channelnum = psCreate(0, chrprop, audioid, -1, -1, PSFLAG_FORPROP | PSFLAG_FORHUDMSG, 0,
				PSTYPE_CHRTALK, 0, -1, 0, -1, -1, -1, -1);
	}

	if (textid < 0 || colour >= g_NumHudmsgColours || sndIsFiltered(audioid)
			|| !g_NetLocalClient || !g_Vars.players[g_NetLocalClient->playernum]) {
		return src->error;
	}

	char *text = langGet(textid);

	if (text) {
		const s32 prevplayernum = g_Vars.currentplayernum;
		setCurrentPlayerNum(g_NetLocalClient->playernum);

		if (flags & NETLINE_SPEECH) {
			hudmsgCreateAsSubtitle(text, HUDMSGTYPE_INGAMESUBTITLE, colour, channelnum);
		} else {
			hudmsgCreateWithColour(text, HUDMSGTYPE_INGAMESUBTITLE, colour);
		}

		setCurrentPlayerNum(prevplayernum);
	}

	return src->error;
}

u32 netmsgSvcChrReviveWrite(struct netbuf *dst, struct prop *prop, u8 stage, u8 playernum, u8 charges)
{
	netbufWriteU8(dst, SVC_CHR_REVIVE);
	netbufWritePropPtr(dst, prop);
	netbufWriteU8(dst, stage);
	netbufWriteU8(dst, playernum);
	netbufWriteU8(dst, charges);
	return dst->error;
}

/**
 * A revive item at work on a buddy's body (proto 105). The host runs the
 * revive and keeps the charges; this plays the stage's sound on the body and
 * shows its line here. playernum is who used the item (0xff: nobody); the
 * line for too few charges is shown only on that player's machine. charges
 * is that player's count (0xff: none), kept here for the HUD's ammo count;
 * a regain comes as a charges stage with no body. The buddy getting up comes
 * through the chr state like any other move.
 */
u32 netmsgSvcChrReviveRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *chrprop = netbufReadPropPtr(src);
	const u8 stage = netbufReadU8(src);
	const u8 playernum = netbufReadU8(src);
	const u8 charges = netbufReadU8(src);

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (playernum != 0xff && charges != 0xff) {
		fojoReviveSetCharges(playernum, charges);
	}

	if (chrprop && chrprop->chr) {
		fojoReviveStage(chrprop->chr, stage, playernum == 0xff ? -1 : playernum);
	}

	return src->error;
}

u32 netmsgSvcChrSpawnRead(struct netbuf *src, struct netclient *srccl)
{
	const u32 syncid = netbufReadU32(src);
	const s16 bodynum = netbufReadS16(src);
	const s16 headnum = netbufReadS16(src);
	const u32 spawnflags = netbufReadU32(src);
	const f32 angle = netbufReadF32(src);
	struct coord pos;
	RoomNum rooms[8];
	netbufReadCoord(src, &pos);
	netbufReadRooms(src, rooms, ARRAYCOUNT(rooms));
	const s8 buddy = netbufReadS8(src); // proto 102

	if (src->error || syncid == 0) {
		return src->error;
	}

	// Idempotent: ignore a chr we already hold (reliable channel makes a resend
	// unlikely, but a duplicate would create a second ghost).
	{
		struct prop *held = netSyncIdToProp(syncid);
		if (held) {
			// a buddy whose syncid names something already here is one this
			// machine never shows: the two ends' syncid counters have parted
			if (buddy >= 0) {
				sysLogPrintf(LOG_WARNING, "NET: buddy %d not spawned here: syncid %u is already a prop of type %d (chr %d)",
						buddy & NETBUDDY_SLOT, syncid, held->type, held->chr ? held->chr->chrnum : -1);
			}
			return src->error;
		}
	}

	// a Perfect Buddy who is an operative (proto 102) is dressed from this
	// machine's roster: the host's body and head numbers for a mod row are
	// its own allocation, not this machine's. The seat's operative came with
	// the stage start, so both ends pick the same one.
	const s32 slot = buddy >= 0 ? (buddy & NETBUDDY_SLOT) : -1;
	s32 buddybody = bodynum;
	s32 buddyhead = headnum;
	if (slot >= 0 && slot < MAX_AIBUDDIES && (buddy & NETBUDDY_DRESSED) && g_MissionConfig.isteam) {
		fojoBuddyIdentity(playermgrBuddySeatAt(slot), &buddybody, &buddyhead);
	}

	// Audit M1: bodynum/headnum come off the wire and index g_HeadsAndBodies[]
	// unchecked all the way down — chrSpawnAtCoord reads the body entry
	// immediately and bodyAllocateModel indexes both — so a malicious or
	// corrupt index was an OOB read/crash. headnum < 0 stays legal (auto-pick
	// / built-in-head bodies take the no-head path).
	{
		extern s32 bodyGetHeadsAndBodiesCount(void);
		const s32 nbodies = bodyGetHeadsAndBodiesCount();
		if (buddybody < 0 || buddybody >= nbodies || buddyhead >= nbodies) {
			sysLogPrintf(LOG_WARNING, "NET: SVC_CHR_SPAWN with bad body %d / head %d (max %d), dropping",
					buddybody, buddyhead, nbodies - 1);
			return src->error;
		}
	}

	// Create the runtime chr locally with the host's counter-based syncid so the
	// chr-state broadcast (looked up by syncid via the linear-scan fallback in
	// netSyncIdToProp) drives it. AI is gated off for co-op synced NPCs, so a NULL
	// ailist is fine (a legal chr state); the host owns position/anim/weapons/HP.
	// Force ALLOWONSCREEN so the spawn can't be rejected for being in view — the
	// chr-state immediately corrects the exact position anyway.
	struct prop *prop = chrSpawnAtCoord(buddybody, buddyhead, &pos, rooms, angle, NULL,
			spawnflags | SPAWNFLAG_ALLOWONSCREEN);
	if (prop) {
		prop->syncid = syncid;

		// a Perfect Buddy (proto 102): the host spawned it, this machine
		// spawns none of its own (player.c), so the slot is filled from here.
		// Everything that asks after a buddy (the radar, the buddy commands,
		// the console's `who`) reads g_Vars.aibuddies. Its side is set now so
		// nothing local treats it as an enemy before the first chr state.
		if (slot >= 0 && slot < MAX_AIBUDDIES && g_MissionConfig.isteam && prop->chr) {
			g_Vars.aibuddies[slot] = prop;
			g_Vars.aibuddyoperative[slot] = tmBuddySeatOperative(playermgrBuddySeatAt(slot));
			prop->chr->team = TEAM_ALLY;
			prop->chr->squadron = SQUADRON_01;
			sysLogPrintf(LOG_NOTE, "NET: buddy %d arrived: syncid %u chr %d op %d body %d head %d at (%.0f,%.0f,%.0f) room %d, %d buddies",
					slot, syncid, prop->chr->chrnum, g_Vars.aibuddyoperative[slot], buddybody, buddyhead,
					pos.x, pos.y, pos.z, rooms[0], g_Vars.numaibuddies);
		}
	} else if (slot >= 0) {
		// nothing else says so: the host's buddy is then a ghost here,
		// fighting off radar and out of the buddy menu
		sysLogPrintf(LOG_WARNING, "NET: buddy %d did not spawn here: syncid %u body %d head %d at (%.0f,%.0f,%.0f) room %d",
				slot, syncid, buddybody, buddyhead, pos.x, pos.y, pos.z, rooms[0]);
	}

	return src->error;
}

u32 netmsgClcStageCompleteRead(struct netbuf *src, struct netclient *srccl)
{
	// A co-op client's local simulation reached the exit (or hit a scripted
	// mission-complete). The host is authoritative for stage flow: end the stage
	// for everyone. mainEndStage() plays the host's own debrief AND calls
	// netServerStageEnd(), which broadcasts SVC_STAGE_END to all clients (the one
	// that sent this included — its own mainEndStage is already guarded by
	// g_MainIsEndscreen, so the echo is a no-op). Gated to an in-progress co-op
	// game so a stray/late packet can't end a lobby or a Combat Sim match.
	// Re-validated against the HOST's own objective state (which includes the
	// client-witnessed latches from CLC_OBJECTIVE_DONE): a client whose local
	// abort/death-fade slipped a completion notify through must not end the
	// mission for everyone.
	if (g_NetMode == NETMODE_SERVER && NET_COOP_GAME() && !g_MainIsEndscreen
			&& srccl->state == CLSTATE_GAME && !srccl->is_spectator && srccl->player) {
		if (!objectiveIsAllComplete()) {
			sysLogPrintf(LOG_WARNING, "NET: client %u reported mission complete but objectives aren't - ignored", srccl->id);
			return src->error;
		}
		mainEndStage();
	}

	return src->error;
}

u32 netmsgClcObjectiveDoneRead(struct netbuf *src, struct netclient *srccl)
{
	// A co-op client completed an objective whose triggering action the host can't
	// witness (the client entering a scripted trigger room, throwing a mine onto an
	// object, a holograph keyed on the client's own camera). Latch it so the host's
	// objectiveCheck includes it; the host's objectivesCheckAll then sees COMPLETE
	// and rebroadcasts the authoritative status to everyone via SVC_OBJECTIVE.
	const u8 objindex = netbufReadU8(src);
	// only a seated player in the mission witnesses one: a spectator or a
	// client still in the lobby latching every index finished the mission
	if (!src->error && g_NetMode == NETMODE_SERVER && NET_COOP_GAME()
			&& srccl->state == CLSTATE_GAME && !srccl->is_spectator && srccl->player
			&& objindex < MAX_OBJECTIVES) {
		g_NetCoopClientObjDone[objindex] = 1;
	}

	return src->error;
}

u32 netmsgClcPickupRequestRead(struct netbuf *src, struct netclient *srccl)
{
	// A client walked up to an OBJ / weapon / key it wants (its own
	// objTestForPickup passed) but can't take itself — pickups are host-authoritative.
	// Re-validate and grant as the requesting client's player: with that player's slot
	// current, objTestForPickup re-checks proximity (the client's synced position) /
	// LOS / inventory exactly as the host does for its own players, and on success
	// propPickupByPlayer (inside) gives the item, runs the host's toast gate, and
	// broadcasts SVC_PROP_PICKUP — which the requesting client applies (item + toast).
	// propExecuteTickOperation mirrors the normal propsTestForPickup flow.
	// Serves CO-OP and COMBAT SIM alike now (the old coopplayernum gate made
	// Combat Sim floor weapons client-uninitiable — catalog §5.1); Combat Sim
	// clients defer entirely to the SVC_PROP_PICKUP echo, so a request that
	// races the host's own proximity scan is harmless (first grant frees the
	// prop, the loser resolves a dead syncid below).
	const u32 syncid = netbufReadU32(src);
	if (src->error || g_NetMode != NETMODE_SERVER
			|| srccl->state < CLSTATE_GAME || srccl->is_spectator
			|| !srccl->player || !srccl->player->prop
			|| srccl->playernum >= MAX_PLAYERS) {
		return src->error;
	}

	struct prop *prop = netSyncIdToProp(syncid);
	if (!prop || !prop->obj
			|| (prop->type != PROPTYPE_OBJ && prop->type != PROPTYPE_WEAPON)) {
		return src->error;
	}

	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(srccl->playernum);

	// Validate against the client's LATEST reported position, not its interpolated
	// (lagged ~tens of units) pawn position on the host — otherwise objTestForPickup
	// tests where the client WAS and denies a pickup the client already grabbed
	// (the same interp-lag fix as propsTestForPickup for Combat Sim). Swap, test,
	// restore. The freeing tickop below doesn't read the position.
	struct coord savedpos;
	bool swapped = false;
	if (srccl->player && srccl->player->prop) {
		const struct netplayermove *m = &srccl->inmove[srccl->inmove_head];
		if (m->tick) {
			savedpos = srccl->player->prop->pos;
			srccl->player->prop->pos = m->pos;
			swapped = true;
		}
	}

	const s32 op = objTestForPickup(prop);

	if (swapped) {
		srccl->player->prop->pos = savedpos;
	}

	if (op != TICKOP_NONE) {
		propExecuteTickOperation(prop, op);
	}
	setCurrentPlayerNum(prevplayernum);

	return src->error;
}

u32 netmsgClcDoorActivateWrite(struct netbuf *dst, struct prop *prop)
{
	netbufWriteU8(dst, CLC_DOOR_ACTIVATE);
// prop->syncid is u32 and g_NetNextSyncId free-runs for the whole stage, so a
// long high-churn round passes 65535. Truncating to u16 made the server
// resolve a DIFFERENT prop (id 70000 -> 4464) and act on it as that client.
	netbufWriteU32(dst, prop->syncid);
	return dst->error;
}

u32 netmsgClcDoorActivateRead(struct netbuf *src, struct netclient *srccl)
{
	// Client door prediction (high-ping doors): the client opened a door locally and
	// tells the host the EXACT door it used (by syncid), so the host doesn't have to
	// re-derive which door from a lagged/ambiguous position plus a momentary
	// UCMD_ACTIVATE flag — the reason the position-swap and activate-scan fixes were
	// only "sometimes" reliable. Run propdoorInteract as the requesting client: it
	// checks doorIsUnlocked (a client still can't open a locked door without the key),
	// picks the swing direction, toggles the door, and broadcasts SVC_PROP_DOOR to all
	// (doorSetMode on the server). The requesting client already predicted it; its
	// reconcile skips the echoed keyframe.
	const u32 syncid = netbufReadU32(src);
	if (src->error || g_NetMode != NETMODE_SERVER || srccl->state < CLSTATE_GAME
			|| srccl->is_spectator || !srccl->player || !srccl->player->prop
			|| srccl->playernum >= MAX_PLAYERS) {
		return src->error;
	}

	struct prop *prop = netSyncIdToProp(syncid);
	if (!prop || !prop->door || prop->type != PROPTYPE_DOOR) {
		return src->error;
	}

	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(srccl->playernum);
	propdoorInteract(prop);
	setCurrentPlayerNum(prevplayernum);

	return src->error;
}

u32 netmsgClcBotCmdRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 botindex = netbufReadU8(src);
	const u8 command = netbufReadU8(src);
	const u8 targetindex = netbufReadU8(src);

	if (src->error) {
		return src->error;
	}

	// The fixed-size body is fully consumed above, so validation failures just
	// ignore the order (return 0) and the rest of the packet stays parseable.
	if (srccl->state != CLSTATE_GAME || !srccl->player || !srccl->player->prop) {
		return 0;
	}
	if (!g_Vars.normmplayerisrunning || !(g_MpSetup.options & MPOPTION_TEAMSENABLED)) {
		return 0; // sims are only orderable in team games (the buddy-list gate)
	}
	// botindex must be a SIMULANT slot — players occupy 0..PLAYERCOUNT()-1 in
	// g_MpAllChrPtrs, bots follow (see playermgrCalculateAiBuddyNums).
	if (botindex < PLAYERCOUNT() || botindex >= g_MpNumChrs) {
		return 0;
	}
	struct chrdata *botchr = g_MpAllChrPtrs[botindex];
	if (!botchr || !botchr->aibot || !botchr->prop) {
		return 0;
	}
	// Team ownership: the bot must be on the sender's team — the same test
	// playermgrCalculateAiBuddyNums uses to build the client's order menu.
	if (srccl->playernum >= PLAYERCOUNT()
			|| g_MpAllChrConfigPtrs[botindex]->team != g_MpAllChrConfigPtrs[srccl->playernum]->team) {
		sysLogPrintf(LOG_WARNING, "NET: client %u ordered bot %u not on their team", srccl->id, botindex);
		return 0;
	}
	if (command > AIBOTCMD_PROTECT) {
		return 0;
	}

	if (command == AIBOTCMD_ATTACK) {
		// ATTACK arrives with the explicit target the client picked from its
		// pick-target dialog (any player or bot except the bot itself).
		if (targetindex >= g_MpNumChrs || targetindex == botindex) {
			return 0;
		}
		struct chrdata *targetchr = g_MpAllChrPtrs[targetindex];
		if (!targetchr || !targetchr->prop) {
			return 0;
		}
		botApplyAttack(botchr, targetchr->prop);
	} else {
		// FOLLOW/PROTECT/DEFEND/HOLD anchor to the ORDERING player's prop —
		// botcmdApply reads g_Vars.currentplayer — so run it as the sender
		// (the netmsgClcPickupRequestRead pattern). ATTACK can't reach here,
		// so botcmdApply's amOpenPickTarget UI branch is unreachable.
		const s32 prevplayernum = g_Vars.currentplayernum;
		setCurrentPlayerNum(srccl->playernum);
		botcmdApply(botchr, command);
		setCurrentPlayerNum(prevplayernum);
	}

	netDiagLogf("botcmd", "cl=%u bot=%u cmd=%u target=%u",
			srccl->id, botindex, command, targetindex);

	return 0;
}

// CLC_STAGE_READY: the client's stage world is built (sent from its
// netSyncIdsAllocate), so targeted state can now be applied on its end. For a
// mid-match joiner this is the trigger for the JIP catch-up snapshot — sending
// it back-to-back with the JIP SVC_STAGE_START wouldn't work, because the
// client's stage load is deferred to the main loop and any prop messages read
// before the world exists resolve to NULL and are dropped.
u32 netmsgClcStageReadyRead(struct netbuf *src, struct netclient *srccl)
{
	// Empty body. Ignore anything from a client that isn't at least in the
	// lobby; one-shot per join so a misbehaving client can't request repeats.
	if (srccl->state < CLSTATE_LOBBY) {
		return 0;
	}

	if (srccl->jip_pending_unspectate && !srccl->jip_snapshot_sent) {
		srccl->jip_snapshot_sent = 1;
		netServerSendJipSnapshot(srccl);

		// Co-op drop-in: the joiner's world is loaded (same 4-slot layout as
		// ours), so seat it on a dormant/reserved slot now — after the
		// snapshot, so the claim + respawn force-snap land on a caught-up
		// world. Combat Sim keeps the round-boundary seating instead.
		if (g_Vars.coopplayernum >= 0 && !g_MissionConfig.isteam) {
			netServerCoopClaim(srccl);
		}
	}

	return 0;
}

u32 netmsgSvcPlayerMoveWrite(struct netbuf *dst, struct netclient *movecl)
{
	if (movecl->state < CLSTATE_GAME || !movecl->player || !movecl->player->prop) {
		return dst->error;
	}

	const struct netplayermove *inmove = &movecl->inmove[movecl->inmove_head];
	const bool server_force = (movecl->outmove[0].ucmd & UCMD_FL_FORCEMASK) != 0;
	// Which move goes on the wire...
	const struct netplayermove *sent =
			(!server_force && inmove->tick) ? inmove : &movecl->outmove[0];
	// ...and the rooms block is appended iff the SENT move carries force bits.
	// netmsgSvcPlayerMoveRead keys the trailing rooms read off the ucmd it just
	// parsed out of the payload, so deriving this from anything other than the
	// move we actually write lets the two disagree and misaligns the stream.
	const bool has_force = (sent->ucmd & UCMD_FL_FORCEMASK) != 0;

	netbufWriteU8(dst, SVC_PLAYER_MOVE);
	netbufWriteU8(dst, movecl->id);
	netbufWriteU32(dst, inmove->tick);

	if (!server_force && inmove->tick) {
		// Echo the client's own last CLC_MOVE back. The client's netCspReconcile
		// compares this against its self-recorded CSP history at inmove->tick —
		// the values are identical so error = 0 and no correction fires.
		// Sending outmove[0] (server extrapolation) instead causes CSP to see
		// large positional drift at high latency (21 ticks at 350ms), firing a
		// hard snap every frame and producing the slide/snap-back behaviour.
		netbufWritePlayerMove(dst, sent);
	} else {
		// Force correction (respawn, kill plane, initial state) or no CLC_MOVE
		// received yet (server's own player). Send the authoritative server state.
		netbufWritePlayerMove(dst, sent);
		if (has_force) {
			netDiagLogf("force_move_write",
					"cl=%u ucmd=0x%08x pos=(%.1f,%.1f,%.1f)",
					(unsigned)movecl->id, (unsigned)movecl->outmove[0].ucmd,
					movecl->outmove[0].pos.x,
					movecl->outmove[0].pos.y,
					movecl->outmove[0].pos.z);
			netbufWriteRooms(dst, movecl->player->prop->rooms, ARRAYCOUNT(movecl->player->prop->rooms));
		}
	}

	return dst->error;
}

u32 netmsgSvcPlayerMoveRead(struct netbuf *src, struct netclient *srccl)
{
	u8 id = 0;
	u32 outmoveack = 0;
	struct netplayermove newmove;
	RoomNum newrooms[8] = { -1 };

	id = netbufReadU8(src);
	outmoveack = netbufReadU32(src);
	netbufReadPlayerMove(src, &newmove);
	if (newmove.ucmd & UCMD_FL_FORCEMASK) {
		netbufReadRooms(src, newrooms, ARRAYCOUNT(newrooms));
	}

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	struct netclient *movecl = netResolveWireClient(id);
	if (!movecl) {
		return 1;
	}

	// Push into the snapshot ring buffer
	movecl->inmove_head = (movecl->inmove_head + 1) % NET_SNAPSHOT_COUNT;
	movecl->inmove[movecl->inmove_head] = newmove;
	movecl->outmoveack = outmoveack;
	movecl->lerpticks = 0;
	netUpdateInterpLag(movecl, newmove.tick);

	// Teleport/respawn: flood all ring buffer slots with the new position so
	// entity interpolation can't reach any pre-teleport entry during the interp
	// window. Without this, desired_tick still points into the death-position era
	// for g_NetInterpTicks frames and the player appears to warp back to the void.
	//
	// Two triggers:
	//   Force flags   — set for remote-client respawns via chraction.c; also
	//                   clears lag comp so shots can't rewind to death position.
	//   Big position jump (>512 units in any axis) — catches the host player's
	//                   own respawn, which never gets force flags because
	//                   player->isremote is false on the server.
	{
		const struct netplayermove *prev =
			&movecl->inmove[(movecl->inmove_head + NET_SNAPSHOT_COUNT - 1) % NET_SNAPSHOT_COUNT];
		const bool big_jump = prev->tick && (
			fabsf(newmove.pos.x - prev->pos.x) > 512.f ||
			fabsf(newmove.pos.y - prev->pos.y) > 512.f ||
			fabsf(newmove.pos.z - prev->pos.z) > 512.f
		);
		if ((newmove.ucmd & UCMD_FL_FORCEMASK) || big_jump) {
			for (s32 i = 0; i < NET_SNAPSHOT_COUNT; ++i) {
				movecl->inmove[i] = newmove;
			}
		}
		if (newmove.ucmd & UCMD_FL_FORCEMASK) {
			memset(movecl->lagcomp, 0, sizeof(movecl->lagcomp));
			movecl->lagcomp_head = 0;
		}
	}

	if (movecl == g_NetLocalClient) {
		if (newmove.ucmd & UCMD_FL_FORCEMASK) {
			// Server wants to teleport us; cancel any pending CSP correction
			g_NetCspCorrFrames = 0;
			if (movecl->player && movecl->player->prop) {
				netDiagLogf("force_move_apply",
						"cl=%u ucmd=0x%08x pos=(%.1f,%.1f,%.1f) before=(%.1f,%.1f,%.1f)",
						(unsigned)movecl->id, (unsigned)newmove.ucmd,
						newmove.pos.x, newmove.pos.y, newmove.pos.z,
						movecl->player->prop->pos.x,
						movecl->player->prop->pos.y,
						movecl->player->prop->pos.z);
				chrSetPos(movecl->player->prop->chr, &newmove.pos, newrooms, newmove.angles[0], (newmove.ucmd & UCMD_FL_FORCEGROUND) != 0);
			}
		} else {
			// Normal authoritative position: check CSP prediction error and
			// schedule a smooth correction if needed. Theta is passed so the
			// snap branch can call chrSetPos and re-derive ground/rooms (a bare
			// prop->pos write gets clamped back by the next local physics tick).
			netCspReconcile(outmoveack, &newmove.pos, newmove.angles[0]);
		}
	}

	return src->error;
}

u32 netmsgSvcPlayerStatsWrite(struct netbuf *dst, struct netclient *actcl)
{
	if (actcl->state < CLSTATE_GAME || !actcl->player || !actcl->player->prop) {
		return dst->error;
	}
	const struct player *pl = actcl->player;
	const u8 flags = (pl->isdead != 0) | (pl->gunctrl.dualwielding << 1) |
		(pl->hands[0].inuse << 2) | (pl->hands[1].inuse << 3);
	netbufWriteU8(dst, SVC_PLAYER_STATS);
	netbufWriteU8(dst, actcl->id);
	netbufWriteU8(dst, flags);
	netbufWriteS8(dst, pl->gunctrl.weaponnum);
	netbufWriteF32(dst, pl->prop->chr->damage);
	netbufWriteF32(dst, pl->bondhealth);
	netbufWriteF32(dst, pl->prop->chr->cshield);
	netbufWriteCoord(dst, &pl->bondshotspeed);

	for (s32 i = 0; i < 2; ++i) {
		if (pl->hands[i].inuse) {
			netbufWriteS16(dst, pl->hands[i].loadedammo[0]);
			netbufWriteS16(dst, pl->hands[i].loadedammo[1]);
		}
	}

	// assemble a bitmask of all non-zero ammo entries below 32
	u32 mask = 0;
	for (u32 i = 0; i < 32; ++i) {
		if (pl->ammoheldarr[i]) {
			mask |= (1 << i);
		}
	}

	netbufWriteU32(dst, mask);

	// write all entries that are non-zero or have index above 32
	for (s32 i = 0; i < ARRAYCOUNT(pl->ammoheldarr); ++i) {
		if (pl->ammoheldarr[i] || i >= 32) {
			netbufWriteS16(dst, pl->ammoheldarr[i]);
		}
	}

	return dst->error;
}

u32 netmsgSvcPlayerStatsRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 clid = netbufReadU8(src);
	const u8 flags = netbufReadU8(src);
	const s8 newweaponnum = netbufReadS8(src);
	const f32 newdamage = netbufReadF32(src);
	const f32 newhealth = netbufReadF32(src);
	const f32 newshield = netbufReadF32(src);
	struct coord newshotspeed; netbufReadCoord(src, &newshotspeed);
	const bool handused[2] = { (flags & (1 << 2)) != 0, (flags & (1 << 3)) != 0 };

	if (src->error) {
		return src->error;
	}

	struct netclient *actcl = netResolveWireClient(clid);
	struct player *pl = actcl ? actcl->player : NULL;
	// fojo: a client this machine cannot apply the stats to (not in the game
	// here yet, or a seat with no pawn - the dedicated host's in a Combat
	// Simulator match) still has the rest of its message read. Returning
	// before the ammo block left those bytes to be taken for the next
	// message's id: "malformed or unknown message 0x00", once a second, and
	// everything queued behind it in the packet - kills, pickups - was lost.
	const bool apply = actcl && actcl->state >= CLSTATE_GAME && pl && pl->prop && pl->prop->chr;

	if (apply) {
		pl->prop->chr->damage = newdamage;
		pl->prop->chr->cshield = newshield;
		pl->bondhealth = newhealth;
		pl->bondshotspeed = newshotspeed;
	}

	// Skip applying ammo to the local player. The client already decrements
	// ammo when it fires locally, so the server's reply — delayed by RTT —
	// arrives carrying the pre-shot value and bounces the counter back up.
	// Health/damage/shield above are still applied because those are fully
	// server-authoritative (the client doesn't predict them). Ammo from
	// pickups and reloads stays correct because the local game code runs
	// those same paths on the client.
	const bool islocal = (actcl == g_NetLocalClient) || !apply; // !apply: read, keep nothing

	for (s32 i = 0; i < 2; ++i) {
		if (handused[i]) {
			const s16 ammo0 = netbufReadS16(src);
			const s16 ammo1 = netbufReadS16(src);
			if (!islocal) {
				pl->hands[i].loadedammo[0] = ammo0;
				pl->hands[i].loadedammo[1] = ammo1;
			}
		}
	}

	const u32 ammomask = netbufReadU32(src);
	for (s32 i = 0; i < ARRAYCOUNT(pl->ammoheldarr); ++i) {
		if (i >= 32 || (ammomask & (1 << i))) {
			const s16 ammo = netbufReadS16(src);
			if (!islocal) {
				pl->ammoheldarr[i] = ammo;
			}
		} else if (!islocal) {
			pl->ammoheldarr[i] = 0;
		}
	}

	if (!apply) {
		return src->error;
	}

	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(actcl->playernum);

	const bool newisdead = (flags & (1 << 0)) != 0;
	if (!pl->isdead && newisdead) {
		// SVC_PLAYER_STATS marks the player dead but no prior SVC_CHR_DAMAGE
		// killed them locally — fall damage / drown / off-map, or chrDamage
		// applied but didn't drop bondhealth to zero on the client (lag /
		// state desync). Look at chr->lastattacker (set inside chrDamage on
		// both sides) to find the killer. If there's no attacker, this is
		// genuinely a self/env death so suicide attribution is correct.
		// lastshooter is dead code — never written anywhere — so it was
		// always falling through to currentplayernum and the victim was
		// being credited as their own killer (kill went to wrong player,
		// "Suicide count: N" hudmsg on respawn).
		s32 shooter = -1;
		struct chrdata *attacker = pl->prop->chr->lastattacker;
		if (attacker && attacker->prop) {
			if (attacker->prop->type == PROPTYPE_PLAYER) {
				shooter = playermgrGetPlayerNumByProp(attacker->prop);
			} else if (attacker->prop->type == PROPTYPE_CHR && attacker->aibot) {
				// Bot killer — mpPlayerGetIndex returns the mpchr index;
				// playerDieByShooter forwards it as the "shooter" playernum
				// and mpstatsRecordDeath uses func0f18d074 to bring it back
				// to the same mpchr index for ampchr lookup.
				shooter = mpPlayerGetIndex(attacker);
			}
		}
		if (shooter < 0) {
			// Genuine env/self death — fall back to victim → suicide branch.
			shooter = g_Vars.currentplayernum;
		}
		playerDieByShooter((u32)shooter, true);
	} else if (pl->isdead && !newisdead) {
		playerStartNewLife();
	}

	// Skip the weapon/dual-wield apply for the local player, same reasoning as
	// the ammo skip above: the local client switches weapons from its own input,
	// so its gunctrl is ahead of the server by ~RTT. A stale SVC_PLAYER_STATS
	// (now broadcast every second as a heartbeat, and on every shot) carries the
	// server's pre-switch weapon and would bgunEquipWeapon() the player straight
	// back to it — e.g. unarmed -> gun snaps back to unarmed mid-switch. Remote
	// players stay server-authoritative (their gunctrl IS driven from the wire).
	const bool dualwielding = (flags & (1 << 1)) != 0;
	// newweaponnum is a raw s8 from the wire fed into bgunEquipWeapon, which
	// indexes weapon tables; clamp to the engine's own VALIDWEAPON() range so a
	// hostile server can't drive an out-of-range weapon index.
	if (!islocal && !pl->isdead && newweaponnum >= WEAPON_UNARMED && newweaponnum <= WEAPON_COMBATBOOST
			&& (newweaponnum != pl->gunctrl.weaponnum || dualwielding != pl->gunctrl.dualwielding)) {
		pl->gunctrl.dualwielding = dualwielding;
		bgunEquipWeapon(newweaponnum);
	}

	setCurrentPlayerNum(prevplayernum);

	return src->error;
}

// --- Pose-field quantization (proto 62, docs/netplay-perf-review-2026.md P1) ---
// The chr-state block in SVC_PROP_MOVE is broadcast for EVERY networked chr EVERY
// server tick, so its size dominates netplay bandwidth. The pose ANGLE fields
// (body yaw, the four aim joints, the aibot angle offset) and the anim playback
// speed don't need 32-bit precision — an s16 fixed-point step is far finer than
// anything rendering or interpolation resolves. Sending these seven fields as s16
// instead of f32 trims 14 bytes per chr per tick. Position stays a full coord
// (precision feeds hit/visual) and chr->damage stays f32 (wide, sometimes-negative
// range). Lossy but the step is ~1e-4 rad / ~5e-4 speed-units.
#define NET_AIMQ_RANGE   3.14159265358979f // aim-joint clamp (radians); a half-turn
#define NET_SPEEDQ_RANGE 16.0f             // anim-speed clamp; locomotion sits 0..~4

// Periodic facing angle (radians) -> s16 over [-pi, pi). Wrap, not clamp: a yaw is
// modular so reducing it is lossless. Non-finite -> 0. Reuses the file's existing
// round+clamp helper netQuantRound(v, lo, hi).
static void netbufWriteAngleQ(struct netbuf *dst, f32 rad)
{
	const f32 PI = NET_AIMQ_RANGE, TWO_PI = 6.28318530717959f;
	f32 a = isfinite(rad) ? fmodf(rad, TWO_PI) : 0.f;
	if (a >= PI) a -= TWO_PI; else if (a < -PI) a += TWO_PI;
	netbufWriteS16(dst, (s16)netQuantRound(a * (32768.0f / PI), -32768, 32767));
}

static f32 netbufReadAngleQ(struct netbuf *src)
{
	return (f32)netbufReadS16(src) * (NET_AIMQ_RANGE / 32768.0f);
}

// Bounded, NON-periodic value (aim joint, anim speed) -> s16 over [-range, range].
// Clamp (these are not modular). Non-finite -> 0.
static void netbufWriteBoundedQ(struct netbuf *dst, f32 v, f32 range)
{
	if (!isfinite(v)) v = 0.f;
	netbufWriteS16(dst, (s16)netQuantRound(v * (32767.0f / range), -32767, 32767));
}

static f32 netbufReadBoundedQ(struct netbuf *src, f32 range)
{
	return (f32)netbufReadS16(src) * (range / 32767.0f);
}

// --- Position quantization (proto 65, docs/netplay-perf-review-2026.md P2) ---
// The per-chr-per-tick coord (12 bytes) is the single biggest SVC_PROP_MOVE field.
// When g_NetPosQuant is on and the position fits the s16 range at the current
// scale, ship it as 3x s16 (6 bytes) instead of 3x f32. Lossy to ~g_NetPosQuantScale
// world units (default 1.0 -> ~1 unit, sub-visual). Positions outside the s16 range
// fall back to a full coord (flag bit clear), so a large map can never clamp/teleport
// a chr — worst case it just doesn't save bytes for that one prop.
static bool netPosFitsQuant(const struct coord *p)
{
	const f32 lim = 32767.0f * g_NetPosQuantScale;
	return p->x > -lim && p->x < lim
		&& p->y > -lim && p->y < lim
		&& p->z > -lim && p->z < lim;
}

static void netbufWritePosQ(struct netbuf *dst, const struct coord *p)
{
	const f32 inv = 1.0f / g_NetPosQuantScale;
	netbufWriteS16(dst, (s16)netQuantRound(p->x * inv, -32767, 32767));
	netbufWriteS16(dst, (s16)netQuantRound(p->y * inv, -32767, 32767));
	netbufWriteS16(dst, (s16)netQuantRound(p->z * inv, -32767, 32767));
}

static void netbufReadPosQ(struct netbuf *src, struct coord *p)
{
	p->x = (f32)netbufReadS16(src) * g_NetPosQuantScale;
	p->y = (f32)netbufReadS16(src) * g_NetPosQuantScale;
	p->z = (f32)netbufReadS16(src) * g_NetPosQuantScale;
}

u32 netmsgSvcPropMoveWrite(struct netbuf *dst, struct prop *prop, struct coord *initrot)
{
	// prop->obj, prop->chr, prop->door etc. all alias the same union slot, so
	// `prop->obj != NULL` is meaninglessly true for any prop that has chr/door
	// data instead of an obj. This caused a past crash: netEndFrame broadcasts
	// SVC_PROP_MOVE for sim props (PROPTYPE_CHR), and the old code didn't check
	// prop->type, so it read random chr-struct bytes as OBJHFLAG_PROJECTILE and
	// dereferenced a junk pointer inside mtx4GetRotation. Now we gate the
	// obj/projectile path strictly on prop->type, avoiding the misread.
	const bool has_obj = (prop->type == PROPTYPE_OBJ
			|| prop->type == PROPTYPE_WEAPON
			|| prop->type == PROPTYPE_DOOR)
		&& prop->obj != NULL;
	u8 flags = has_obj ? 1 : 0;
	const bool probe = g_NetProbe && has_obj && prop->type != PROPTYPE_DOOR && !prop->parent
			&& (prop->type == PROPTYPE_WEAPON || (prop->obj->hidden & OBJHFLAG_PROJECTILE))
			&& netProbeFirstN(prop->syncid, 0, 8);

	struct projectile *projectile = NULL;
	if (has_obj) {
		if (prop->obj->hidden & OBJHFLAG_EMBEDDED) {
			projectile = prop->obj->embedment->projectile;
		} else if (prop->obj->hidden & OBJHFLAG_PROJECTILE) {
			projectile = prop->obj->projectile;
		}
		if (projectile) {
			flags |= (1 << 1);
			// AUTO-DERIVE PROJECTILE ROTATION when the caller didn't supply one.
			// Most callers pass initrot=NULL because they don't track rotation
			// directly. Without bit 2 set, the read side leaves projectile->mtx
			// at whatever it was after allocation, so rockets that should be
			// pointing along their flight path render as if they'd been spawned
			// at their default pose. Extract the rotation from the projectile's
			// current matrix and ship it on every move so visual orientation
			// matches what the server is rendering.
			struct coord derived_rot = {0, 0, 0};
			if (!initrot) {
				mtx4GetRotation(projectile->mtx.m, &derived_rot);
				initrot = &derived_rot;
			}
			if (initrot) {
				flags |= (1 << 2);
			}
			if (prop->obj->type == OBJTYPE_HOVERPROP || prop->obj->type == OBJTYPE_HOVERBIKE) {
				flags |= (1 << 3);
			}
		}
	}

	// BIT 4: CHR-STATE EXTENSION. For PROPTYPE_CHR we append yrot, animation
	// state, anim speed, held weapons, and aim properties. Clients don't run
	// botTick (sim AI is server-only), so none of these update on their own:
	// without the block, sims end up stuck in their spawn anim (often a T-pose
	// because the bot AI normally drives the first modelSetAnimation), facing
	// their spawn direction, with empty hands and rigid posture. actiontype is
	// included in the wire format but is NOT applied to chr->actiontype on read
	// (see read side for the union-data crash rationale); the read side only uses
	// it to replicate the host's dead-body collision state for co-op NPCs.
	const bool wantChrState = (prop->type == PROPTYPE_CHR) && prop->chr;
	if (wantChrState) {
		flags |= (1 << 4);
	}

	// BIT 5: position is s16-quantized (proto 65, P2 bandwidth). Set only when
	// enabled AND in range; out-of-range positions stay a full coord so a big map
	// can't clamp a chr.
	const bool posq = g_NetPosQuant && netPosFitsQuant(&prop->pos);
	if (posq) {
		flags |= (1 << 5);
	}

	if (probe) {
		char pb[240];
		netProbef("move_tx", "flags=0x%02x %s", flags, netProbeProp(prop, pb, sizeof(pb)));
	}

	netbufWriteU8(dst, SVC_PROP_MOVE);
	netbufWriteU8(dst, flags);
	netbufWritePropPtr(dst, prop);
	if (posq) {
		netbufWritePosQ(dst, &prop->pos);
	} else {
		netbufWriteCoord(dst, &prop->pos);
	}
	netbufWriteRooms(dst, prop->rooms, ARRAYCOUNT(prop->rooms));
	if (projectile) {
		netbufWriteCoord(dst, &projectile->speed);
		netbufWriteF32(dst, projectile->unk0dc);
		netbufWriteU32(dst, projectile->flags);
		netbufWriteS8(dst, projectile->bouncecount);
		netbufWritePropPtr(dst, projectile->ownerprop);
		netbufWritePropPtr(dst, projectile->targetprop);
		if (initrot) {
			netbufWriteCoord(dst, initrot);
		}
		if (prop->obj->type == OBJTYPE_HOVERPROP || prop->obj->type == OBJTYPE_HOVERBIKE) {
			netbufWriteF32(dst, projectile->unk08c);
			netbufWriteF32(dst, projectile->unk098);
			netbufWriteF32(dst, projectile->unk0e0);
			netbufWriteF32(dst, projectile->unk0e4);
			netbufWriteF32(dst, projectile->unk0ec);
			netbufWriteF32(dst, projectile->unk0f0);
		}
	}

	if (wantChrState) {
		struct chrdata *chr = prop->chr;
		// ACTIONTYPE: intentionally NOT USED on the client. See netmsgSvcPropMoveRead
		// for rationale (it would crash due to uninitialized action-state union data).
		netbufWriteS8(dst, chr->actiontype);
		// BODY ROTATION: send the model's RENDERED body yaw, NOT chrGetRotY
		// (aibot->roty). botApplyMovement renders the body at
		// angle2 = lookangle - angleoffset via modelSetChrRotY(chr->model, angle2)
		// and then chrHandleJointPositioned twists the waist by angleoffset
		// (+aimsideback) ON TOP, so the upper body ends up pointing at the target.
		// chrGetRotY returns aibot->roty — the separate MOVEMENT facing — which
		// differs from the rendered yaw by up to ~angleoffset whenever the body is
		// turned away from the aim (a stationary bot twisting to track you, or a
		// strafing bot). Sending roty made the client base its whole body on the
		// wrong yaw, then add angleoffset on top, rotating the entire sim away from
		// the target — the "stationary sim faces ~90 deg off while firing" bug. The
		// client applies this rendered yaw via modelSetChrRotY and adds the synced
		// angleoffset at the waist, reproducing the server's exact pose. Fall back to
		// chrGetRotY only if the chr somehow has no model. Quantized (periodic
		// facing angle) — proto 62.
		netbufWriteAngleQ(dst, chr->model ? modelGetChrRotY(chr->model) : chrGetRotY(chr));
		// ANIMATION: animnum, current frame index, and playback speed. anim->speed
		// is set on the server by playerChooseThirdPersonAnimation (called via
		// botApplyMovement) and scales the cycle to match the chr's actual
		// movement rate — fast strafe-run, slow walk, etc. Without syncing it
		// the client's sim would keep whatever speed was last assigned (typically
		// the value from the last modelSetAnimation call) and the running cycle
		// would no longer line up with how fast the body is actually traversing
		// world units. animnum=0 is the sentinel for "anim not yet allocated";
		// the read side leaves the chr's current anim untouched in that case.
		if (chr->model && chr->model->anim) {
			netbufWriteS16(dst, chr->model->anim->animnum);
			netbufWriteS16(dst, chr->model->anim->framea);
			netbufWriteBoundedQ(dst, chr->model->anim->speed, NET_SPEEDQ_RANGE); // quantized — proto 62
			// ANIM TAIL (proto 92): looping + loop-back frame, and the end
			// frame. The host's chrTick* / playerChooseThirdPersonAnimation set
			// these right after modelSetAnimation (which clears them); the
			// client never runs those for a replicated chr, so without the tail
			// every walk cycle played once and froze on its last frame.
			{
				const struct anim *wa = chr->model->anim;
				u8 af = 0;
				if (wa->looping) {
					af |= NETANIM_LOOPING;
				}
				if (wa->endframe >= 0) {
					af |= NETANIM_ENDFRAME;
				}
				// Off the host's own screen the host either ticks the chr a
				// batch at a time (backgrounded) or, standing, doesn't advance
				// its anim at all - neither is a frame worth chasing.
				if (chr->prop && (chr->prop->backgrounded
						|| !(chr->prop->flags & PROPFLAG_ONANYSCREENPREVTICK))) {
					af |= NETANIM_COARSE;
				}
				netbufWriteU8(dst, af);
				if (af & NETANIM_LOOPING) {
					const f32 lf = wa->loopframe;
					netbufWriteS16(dst, (s16)(lf > 32000.f ? 32000 : (lf < 0.f ? 0 : (s32)(lf + 0.5f))));
					const f32 lm = wa->loopmerge;
					netbufWriteU8(dst, (u8)(lm > 255.f ? 255 : (lm < 0.f ? 0 : (s32)(lm + 0.5f))));
				}
				if (af & NETANIM_ENDFRAME) {
					const f32 ef = wa->endframe;
					netbufWriteS16(dst, (s16)(ef > 32000.f ? 32000 : (s32)(ef + 0.5f)));
				}
			}
			// FLIP was tried here and reverted: the goal was to fix sims
			// appearing left-handed when the server played a flipped variant
			// (e.g. left-strafe), but syncing the bit broke Skedar and other
			// maps. Two failure modes were hit when the client called
			// modelSetAnimation with the wire flip:
			//   1. Skedar bot models don't have the same flipped-bone remap
			//      that humans do, so the skeleton ended up referencing parts
			//      that don't exist for that race.
			//   2. anim->flip toggles frequently for strafing bots; every flip
			//      transition tripped the "anim differs → modelSetAnimation"
			//      path on the read side, which resets frame counters, so the
			//      anim cycle constantly restarted and locked / jittered.
			// Better to ship without flip sync (sim's left/right hand may be
			// cosmetically wrong during strafes) than break entire stages.
			// If revisited, gate by chr race / model skel and don't trigger
			// modelSetAnimation purely on a flip change.
		} else {
			netbufWriteS16(dst, 0);
			netbufWriteS16(dst, 0);
			netbufWriteBoundedQ(dst, 1.0f, NET_SPEEDQ_RANGE); // quantized — proto 62
			netbufWriteU8(dst, 0); // anim tail: no flags, nothing follows (proto 92)
		}
		// HELD WEAPONS: per-hand weaponnum (or -1 if unarmed). The client doesn't
		// run bot AI (which controls weapon swaps via chrGiveWeapon when
		// changeguntimer60 elapses), so sims have no weapon props on the client
		// side. Send the server's current choices so the client can spawn/sync
		// matching weapon props to render in the chr's hands. These are local
		// client-side props (syncid=0, no network references) that attach to hand
		// bones and get cleaned up when the sync message changes the weaponnum.
		for (s32 h = 0; h < 2; ++h) {
			s8 wn = -1;
			if (chr->weapons_held[h] && chr->weapons_held[h]->obj
					&& chr->weapons_held[h]->obj->type == OBJTYPE_WEAPON
					&& chr->weapons_held[h]->weapon) {
				wn = (s8)chr->weapons_held[h]->weapon->weaponnum;
			}
			netbufWriteS8(dst, wn);
		}
		// AIM PROPERTIES: drive the chr's upper-body pose (shoulders, waist rotation).
		// chrHandleJointPositioned uses these in rendering: shoulders pivot on
		// aimuplshoulder/aimuprshoulder, waist xrot on aimupback, waist yrot on
		// aimsideback+angleoffset. Without these, sims on the client keep their
		// arms pointed straight forward regardless of target/aim direction, making
		// the held weapon not align with the chr's actual aim. angleoffset is
		// aibot-specific (AI angle offset from target); non-aibots send 0.
		// Aim joints: bounded-clamped s16 (proto 62). angleoffset: periodic angle s16.
		netbufWriteBoundedQ(dst, chr->aimupback, NET_AIMQ_RANGE);
		netbufWriteBoundedQ(dst, chr->aimsideback, NET_AIMQ_RANGE);
		netbufWriteBoundedQ(dst, chr->aimuplshoulder, NET_AIMQ_RANGE);
		netbufWriteBoundedQ(dst, chr->aimuprshoulder, NET_AIMQ_RANGE);
		netbufWriteAngleQ(dst, chr->aibot ? chr->aibot->angleoffset : 0.f);
		// GUNFIRE VISIBILITY (continuous, robust). The muzzle flash was otherwise
		// driven ONLY by edge-triggered SVC_CHR_FIRE on/off events. A missed
		// off-edge leaves the flash stuck on — exactly the reported "sim muzzle
		// flash gets stuck" bug. The off-edge can be missed because chrTickShoot's
		// transition test (was && !will) only fires on the exact frame firing
		// stops AND requires the server's own gunfire flag to still be visible at
		// that instant; a single-frame trigger release, an ammo-out stop, a death,
		// or a weapon swap between the on and off all slip past it. Send the
		// authoritative per-hand visible state every snapshot so the read side can
		// reconcile it and any stuck flash self-clears within one snapshot interval.
		// SVC_CHR_FIRE still drives the crisp single-frame onset + positional sound;
		// this byte only guarantees the OFF can never be missed. bit0 = right hand,
		// bit1 = left hand (HAND_RIGHT=0, HAND_LEFT=1).
		u8 gunfire = 0;
		for (s32 h = 0; h < 2; ++h) {
			struct prop *hp = chrGetHeldProp(chr, h);
			// Guard hp->obj: weaponIsGunfireVisible (via chrIsGunfireVisible)
			// dereferences it without its own null check.
			if (hp && hp->obj && chrIsGunfireVisible(chr, h)) {
				gunfire |= (1 << h);
			}
		}
		// CLOAK (bit 2 — spare bit of the gunfire byte, so no wire-size change
		// and no protocol bump; old peers ignore it). The cloak decision for a
		// sim lives in server-only bot AI state (aibot->cloakdeviceenabled /
		// rcp120cloakenabled) and for campaign NPCs in server-only AI scripts,
		// so without this bit clients never see a sim/NPC cloak. Continuous
		// state like the muzzle-flash bits: reconciled every snapshot, drops
		// self-heal.
		if (chr->hidden & CHRHFLAG_CLOAKED) {
			gunfire |= (1 << 2);
		}
		// CURRENT BOT COMMAND (bits 3-6, biased +1 so 0 = "absent": old
		// builds and non-aibot chrs leave the field zero and the client keeps
		// its local default instead of decoding garbage as FOLLOW=0). The
		// client's active menu reads aibot->command to highlight the sim's
		// current order, but that field never updates client-side (botTick is
		// server-only) — without this the menu always showed "Normal" even
		// after a CLC_BOT_CMD applied. Also tracks scenario auto-switches
		// (bot.c retasking) and doubles as order-applied confirmation.
		if (chr->aibot) {
			gunfire |= (u8)(((chr->aibot->command + 1) & 0xf) << 3);
		}
		netbufWriteU8(dst, gunfire);
		// HEALTH + SHIELD (proto 39). The client reconstructs a sim's HP/shield
		// purely by replaying SVC_CHR_DAMAGE through chrDamage, which desyncs the
		// moment a shield/health change doesn't flow through a replayed damage
		// event — shield PICKUPS and spawn/Dark/option shield are set in the
		// server-only botReset/bot pickup path (bot.c), health pickups likewise,
		// and respawn resets chr->damage to 0 — or when a replayed chrDamage
		// branches on the client's DIVERGED RNG (the headshot x1..6 multiplier,
		// chraction.c). A sim whose shield the client doesn't know about shows no
		// shield-hit effect and its replayed damage spills into health early, so it
		// reads as "won't die" to a client shooter. Send the authoritative values
		// so the client OVERWRITES cshield/damage every snapshot; the SVC_CHR_DAMAGE
		// replay then only drives effects (blood, shield flash, knockback, sound),
		// not the HP bookkeeping. Death VISUALS stay animnum-driven (the client
		// force-sets ACT_STAND, so chrIsDead never trips there anyway). Shield is
		// 0..8 -> u8 (1/32-unit precision); damage is raw f32 because an armoured
		// chr carries a negative chr->damage.
		f32 cshield = chr->cshield;
		if (cshield < 0.f) cshield = 0.f;
		if (cshield > 8.f) cshield = 8.f;
		netbufWriteU8(dst, (u8)(cshield * (255.0f / 8.0f) + 0.5f));
		// a non-finite damage poisons the whole packet on the client
		// (netbufReadF32 refuses it -> "malformed 0x30", every message
		// behind it in the packet dropped). seen on defection, one chr,
		// intermittently. name it here and send a sane value.
		if (!isfinite(chr->damage)) {
			static u32 s_nanwarntick = 0xffffffffu;
			if (s_nanwarntick != g_NetTick) {
				s_nanwarntick = g_NetTick;
				sysLogPrintf(LOG_WARNING, "NET: chr syncid %u (chrnum %d head %d body %d act %d) has damage %f - sent as 0",
						prop->syncid, chr->chrnum, chr->headnum, chr->bodynum, chr->actiontype, chr->damage);
			}
			chr->damage = 0.0f;
		}
		netbufWriteF32(dst, chr->damage);
	}

	return dst->error;
}

// Sim pose smoothing helpers (client-side, SVC_PROP_MOVE). Both EXPONENTIAL-blend
// the current value toward the wire value by `alpha` each receive so sims glide
// instead of snapping. Critically they are SELF-HEALING: if the current value is
// not a sane finite number they snap to the wire value instead of blending. The
// pre-blend code hard-assigned every field, which self-cleared any stray NaN/inf
// next packet; a naive blend would instead perpetuate it forever (NaN*0.5 == NaN),
// and a NaN in an aim joint yields degenerate geometry that doesn't render — an
// invisible sim. The sane-range test also bounds the angle wrap so it can never
// spin on a garbage value.
static f32 netSimBlendLinear(f32 cur, f32 target, f32 alpha)
{
	// Limited-range fields (aim shoulders/waist). |value| stays well under 1e4.
	if (cur > -1.0e4f && cur < 1.0e4f) {
		return cur + (target - cur) * alpha;
	}
	return target;
}

static f32 netSimBlendAngle(f32 cur, f32 target, f32 alpha)
{
	// Radian angles (body yaw, angleoffset): blend along the shortest arc. The
	// sane-range guard keeps both inputs within a few turns, so |d| < 200 and the
	// wrap loops run a bounded number of times (never a hang on a huge/NaN value).
	if (cur > -100.f && cur < 100.f && target > -100.f && target < 100.f) {
		const f32 TWO_PI = 6.2831853071795865f;
		f32 d = target - cur;
		while (d >  TWO_PI * 0.5f) d -= TWO_PI;
		while (d < -TWO_PI * 0.5f) d += TWO_PI;
		return cur + d * alpha;
	}
	return target;
}

u32 netmsgSvcPropMoveRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 flags = netbufReadU8(src);
	// Resolve by hand (not netbufReadPropPtr) so the ghost diagnostics below can
	// name the wire syncid even when it resolves to nothing.
	const u32 wiresid = netbufReadU32(src);
	struct prop *prop = netSyncIdToProp(wiresid);
	struct coord pos;
	if (flags & (1 << 5)) {
		netbufReadPosQ(src, &pos); // proto 65: s16-quantized position
	} else {
		netbufReadCoord(src, &pos);
	}
	RoomNum rooms[8] = { -1 }; netbufReadRooms(src, rooms, ARRAYCOUNT(rooms));

	if (src->error) {
		return src->error;
	}

	// Do NOT bail when prop is NULL (an unresolved or stale syncid). The body
	// below is still on the wire and MUST be consumed, or the rest of the ENet
	// packet desyncs: the dispatcher reads a leftover body byte as the next
	// message id, logs "malformed 0xNN", and drops every later message in the
	// packet. The chr-state block reads its fields into locals before applying,
	// so it consumes correctly even with prop == NULL; every prop deref below is
	// guarded. (A projectile move for an unresolved prop still stops the packet —
	// rare, and at least logged as SVC_PROP_MOVE rather than a garbage id.)
	if (srccl->state < CLSTATE_GAME) {
		return 1;
	}

	// Save the pre-update position so the chr-state block can blend toward the
	// wire pos instead of snapping. Projectiles still hard-snap below. Default to
	// the wire pos so the (prop-guarded) blend is a harmless no-op when prop is
	// NULL — we still fall through to consume the body bytes.
	struct coord oldpos = pos;

	if (prop) {
		oldpos = prop->pos;
		prop->pos = pos;

		// Room registration. For interpolated chrs (sims) the rooms are applied
		// TIME-ALIGNED with the interpolated (past) position inside netChrInterpolate
		// (from the snapshot ring), NOT here: applying the CURRENT wire rooms to a
		// prop->pos that netChrInterpolate renders ~interp-delay ticks in the past
		// puts rooms and pos in different time domains. At a room boundary (ledge,
		// doorway) the two disagree, and func0f08e8ac's visibility gate + room culling
		// (both read prop->rooms with prop->pos) misfire — the sim freezes or vanishes,
		// worst when it darts off a ledge and quickly back. Everything else
		// (projectiles, objects, and chrs when /chrinterp is off) registers
		// immediately here; netChrInterpolate early-returns in those cases.
		const bool interp_owns_rooms = g_NetChrInterp && g_NetMode == NETMODE_CLIENT
				&& prop->chr && prop->type == PROPTYPE_CHR;
		if (!interp_owns_rooms && !propRoomsEqual(rooms, prop->rooms)) {
			if (prop->active) {
				propDeregisterRooms(prop);
			}
			roomsCopy(rooms, prop->rooms);
			if (prop->active) {
				propRegisterRooms(prop);
			}
		}
	}

	// obj / projectile section — present only when bit 0 is set
	if (flags & (1 << 0)) {
		// Type-gate mirrors the write side's union-aliasing guard (see
		// netmsgSvcPropMoveWrite): prop->obj aliases prop->chr/door, so for a
		// stale/recycled syncid that now resolves to a CHR prop, `prop->obj`
		// would be non-NULL but point at chr data — the OBJHFLAG reads below
		// would chase junk pointers.
		//
		// An unresolved/mismatched prop must NOT stop the packet: the section's
		// byte layout is fully flag-determined (independent of the prop), so it
		// is consumed into a throwaway and parsing continues. The old `return 1`
		// here dropped the REST of the packet for every move referencing a prop
		// this client doesn't have; with the per-tick dynamic-prop move
		// broadcast (netEndFrame §5.2 passes) ONE standing ghost prop murdered
		// hundreds of packet tails per match — losing the reliable spawns/frees
		// riding behind them, which created MORE ghosts (the self-feeding loss
		// spiral behind "player rockets never appear" / missing frees,
		// 2026-06-11: 619 dropped tails, 9 of ~60+ frees received).
		const bool objok = prop && prop->obj && (prop->type == PROPTYPE_OBJ
				|| prop->type == PROPTYPE_WEAPON || prop->type == PROPTYPE_DOOR);

		struct projectile *projectile = NULL;

		if (objok && (flags & (1 << 1))) {
			// create a projectile for this prop if it isn't already there
			func0f0685e4(prop);

			if (prop->obj->hidden & OBJHFLAG_EMBEDDED) {
				projectile = prop->obj->embedment->projectile;
			} else if (prop->obj->hidden & OBJHFLAG_PROJECTILE) {
				projectile = prop->obj->projectile;
			}
		}

		if (!objok || ((flags & (1 << 1)) && !projectile)) {
			// Throttled (continuous moves re-fire this every tick for a
			// standing ghost). Names the wire syncid — the ghost id is the
			// lead for hunting the missing spawn-broadcast path.
			static u32 s_objwarntick = 0xffffffffu;
			if (s_objwarntick != g_NetTick) {
				s_objwarntick = g_NetTick;
				sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_MOVE: obj body for syncid %u unapplied (resolved %d type %d proj %d) — consumed",
						wiresid, prop != NULL, prop ? prop->type : -1, projectile != NULL);
			}
		}

		if (g_NetProbe && (!prop || (prop->type != PROPTYPE_DOOR && !prop->parent
				&& (prop->type == PROPTYPE_WEAPON || (flags & (1 << 1)))))
				&& netProbeFirstN(wiresid, 1, 8)) {
			char pb[240];
			netProbef("move_rx", "wire=%u flags=0x%02x applied=%d wirepos=(%.0f,%.0f,%.0f) %s", wiresid, flags,
					(objok && (!(flags & (1 << 1)) || projectile)) ? 1 : 0, pos.x, pos.y, pos.z,
					netProbeProp(prop, pb, sizeof(pb)));
		}

		if (flags & (1 << 1)) {
			// Read into the real projectile or a throwaway — identical byte
			// layout either way, keeping the packet stream aligned.
			struct projectile dummy;
			struct projectile *pj = projectile ? projectile : &dummy;

			netbufReadCoord(src, &pj->speed);
			pj->unk0dc = netbufReadF32(src);
			pj->flags = netbufReadU32(src);
			pj->bouncecount = netbufReadS8(src);
			pj->ownerprop = netbufReadPropPtr(src);
			pj->targetprop = netbufReadPropPtr(src);

			if (flags & (1 << 2)) {
				struct coord initrot; netbufReadCoord(src, &initrot);
				if (projectile) {
#ifndef PLATFORM_N64
					// The local flyer's OWN slayer rocket is fully client-local: its
					// realrot is steered for the rocket-cam, and its projectile->mtx
					// must stay velocity-aligned (set by the local projectileTick) for
					// correct flight prediction. The server now sends realrot (with
					// roll) in this rotation field for OBSERVERS — loading that rolled
					// matrix into the flyer's own physics projectile->mtx made the
					// local prediction fly off at an angle and fight the server snap
					// (camera spin). So skip BOTH the mtx load and the realrot mirror
					// for the flyer's own rocket; leave the wire rotation to observers.
					const bool ownfbwrocket = (g_NetMode == NETMODE_CLIENT && prop->obj
							&& g_NetLocalClient && g_NetLocalClient->player
							&& prop->obj == (struct defaultobj *)g_NetLocalClient->player->slayerrocket);
					if (!ownfbwrocket)
#endif
					{
						mtx4LoadRotation(&initrot, &projectile->mtx);
					}
#ifndef PLATFORM_N64
					// OBSERVERS: orient the rocket model along its synced VELOCITY.
					// The slayer fly-by-wire rocket isn't flight-oriented by
					// projectileTick, so realrot would stay frozen (static rocket).
					// Velocity is authoritative and synced every tick, so it changes
					// at exactly the right rate as the flyer steers — no euler
					// round-trip, no rate math, so it can't over-/under-rotate. No roll
					// for observers (the flyer's own cam keeps roll locally). EXCLUDE
					// the flyer's own rocket (its realrot is steered locally for the
					// cam). For a regular rocket projectileTick re-orients realrot
					// anyway, so re-pointing it along velocity here is harmless.
					if (!ownfbwrocket && prop->obj && (prop->obj->hidden & OBJHFLAG_PROJECTILE)
							&& (projectile->flags & PROJECTILEFLAG_POWERED)) {
						netFbwCameraFromVelocity(prop->obj, &projectile->speed);
					}
#endif
				}
			}

			if (flags & (1 << 3)) {
				pj->unk08c = netbufReadF32(src);
				pj->unk098 = netbufReadF32(src);
				pj->unk0e0 = netbufReadF32(src);
				pj->unk0e4 = netbufReadF32(src);
				pj->unk0ec = netbufReadF32(src);
				pj->unk0f0 = netbufReadF32(src);
			}

			if (projectile) {
				prop->pos = pos;
				// NOTE: the fly-by-wire rocket-cam orientation (realrot) is now
				// steered LOCALLY on the client each tick (player.c slayer branch,
				// fbw_client) so it rolls through loops responsively. realrot is
				// seeded once from the launch velocity at engage (netFbwEngage); the
				// per-move velocity-derived camera was removed because it kept world
				// up and so couldn't roll/loop.
			}
		}
	}

	// CHR-STATE BLOCK: present when bit 4 is set, used for PROPTYPE_CHR props
	// (sims/NPCs). Contains orientation, animation, aim, and weapons. We READ
	// actiontype from the wire but do NOT apply it to chr->actiontype — see the
	// comment below on why that can't be done safely on the client. It is used
	// only to drive the co-op dead-body collision parity (ACT_DEAD -> perim off).
	if (flags & (1 << 4)) {
		// ACTIONTYPE: not applied to chr->actiontype. Reason: most action states
		// (ACT_GOPOS, ACT_ATTACK, ACT_PATROL, ACT_THROWGRENADE, etc.) store
		// per-state data in the chr->act_* union. The matching chrTick* functions
		// blindly dereference this union without null-checking, assuming the AI
		// properly initialized it. The server populates the union as the AI
		// transitions states. The client doesn't receive union data, so applying
		// the server's actiontype would leave the union zero-init'd: calling
		// chrTickGoPos with uninitialized waypoint data, or chrTickAttack with
		// uninitialized target data, crashes inside e.g. chrGoPosGetCurWaypointInfoWithFlags
		// (chraction.c:5448, seen in the wild). Safer to force ACT_STAND, which
		// only calls chrTickStand — a no-op with zero-init data. The visible
		// animation is still correct because animnum below drives the skeletal
		// anim, so attack/run anims play correctly, just without the matching
		// ai-tick logic. Better than T-pose and safe from crashes.
		// actiontype is NOT applied to chr->actiontype (that crashes — see above),
		// but we DO use it to replicate the host's dead-body collision state: a
		// corpse on the host has its movement cylinder disabled purely because
		// actiontype == ACT_DEAD (prop.c collision gate). The client forces
		// ACT_STAND, so without this a co-op NPC corpse keeps blocking the player.
		const s8 wireactiontype = netbufReadS8(src);
		const f32 yrot = netbufReadAngleQ(src); // quantized — proto 62
		const s16 animnum = netbufReadS16(src);
		const s16 animframe = netbufReadS16(src);
		const f32 animspeed = netbufReadBoundedQ(src, NET_SPEEDQ_RANGE); // quantized — proto 62
		// Anim tail (proto 92) - see the write side. Read unconditionally so the
		// stream stays aligned whether or not the apply below runs.
		const u8 animflags = netbufReadU8(src);
		s16 animloopframe = 0;
		u8 animloopmerge = 0;
		s16 animendframe = -1;
		if (animflags & NETANIM_LOOPING) {
			animloopframe = netbufReadS16(src);
			animloopmerge = netbufReadU8(src);
		}
		if (animflags & NETANIM_ENDFRAME) {
			animendframe = netbufReadS16(src);
		}
		// flip byte was removed — see Write side. The client keeps whatever
		// flip the local chrTick happened to set; better than the maps
		// breaking when we tried to sync it.
		const s8 weapon_r = netbufReadS8(src);
		const s8 weapon_l = netbufReadS8(src);
		const f32 aimupback = netbufReadBoundedQ(src, NET_AIMQ_RANGE); // quantized — proto 62
		const f32 aimsideback = netbufReadBoundedQ(src, NET_AIMQ_RANGE);
		const f32 aimuplshoulder = netbufReadBoundedQ(src, NET_AIMQ_RANGE);
		const f32 aimuprshoulder = netbufReadBoundedQ(src, NET_AIMQ_RANGE);
		const f32 angleoffset = netbufReadAngleQ(src); // quantized — proto 62
		// Per-hand gunfire-visible state (bit0 = right, bit1 = left). Read in wire
		// order here with the other fields; applied after the weapons-held sync
		// below (the weapon props must exist before we can toggle their flash).
		const u8 gunfire = netbufReadU8(src);
		// Authoritative sim shield + health (proto 39). Read unconditionally to keep
		// the buffer aligned even when prop/chr didn't resolve; applied below.
		const u8 wireshield8 = netbufReadU8(src);
		const f32 wirehealth = netbufReadF32(src);
		// TYPE-CONFUSION GUARD, mirroring the write side's union-aliasing fix
		// (netmsgSvcPropMoveWrite's has_obj comment): prop->chr aliases
		// prop->obj/door in the same union slot, so `prop->chr != NULL` is
		// meaninglessly true for ANY resolved prop. With runtime chr lifecycle
		// (co-op SPAWN/FREE replication) a freed chr's syncid can be recycled by
		// a weapon/obj prop while a stale unreliable chr-state move for the old
		// chr is still in flight; applying the block below then writes a full
		// chrdata's worth of state far past the end of the much smaller
		// objdata, trashing neighbouring stage-pool allocations. (The write
		// surface used to include the 516-byte inline netsnap ring at the
		// chrdata tail; since 2026-07-31 that ring is out-of-line — chrdata
		// holds only a chrnetsnap pointer + head, so a mis-applied move writes
		// less, and netChrRecordSnapshot on a garbage "chr" would follow /
		// lazily set that pointer field rather than scribble 500+ inline bytes.
		// Strictly smaller blast radius, but the union hazard itself stands —
		// keep this gate.) (The observed post-match crash family turned out to
		// be the uninitialised netsnap ring, fixed in chrInit — but this union
		// hazard is real and closed here.) All wire bytes were already consumed
		// into locals above, so skipping the apply keeps the stream aligned.
		if (prop && prop->chr && prop->type != PROPTYPE_CHR) {
			static u32 s_typewarn_tick = 0xffffffffu;
			if (g_NetTick != s_typewarn_tick) {
				s_typewarn_tick = g_NetTick;
				sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_MOVE: chr-state for syncid %u skipped, prop type is %d (recycled syncid?)",
						prop->syncid, prop->type);
			}
		}
		if (prop && prop->type == PROPTYPE_CHR && prop->chr) {
			struct chrdata *chr = prop->chr;
			chr->actiontype = ACT_STAND;

			// DEAD-BODY INTANGIBILITY (Combat Sim aibots + co-op NPCs) — mirror the
			// host's actiontype through the whole death so the body goes walk-through
			// the instant it starts dying (as it does on the host) AND the death
			// animation plays:
			//   * Host DYING (ACT_DIE): set ACT_DIE here too. chrUpdateGeometry
			//     (chr.c:5136, run every frame by the collision system regardless of
			//     AI) emits a BLOCK_SHOOT-only cylinder with NO GEOFLAG_WALL for an
			//     ACT_DIE chr, so the player can walk through it immediately — exactly
			//     the host behaviour. The chr.c tick/render path falls to its generic
			//     branch (not the static-corpse one), which still advances the synced
			//     death anim, so the body falls and lays down. We zero act_die.timeextra
			//     first because chr0f01f378 (the model-pos callback, chr.c:659) is the
			//     one passive reader of the act_die union on the client; the per-action
			//     tick (chrTickDie) that would normally populate it is gated off
			//     (chraction.c), so without this it would read stale union bytes.
			//   * Host AT REST (ACT_DEAD): set ACT_DEAD — chrUpdateGeometry emits no
			//     cylinder at all and chr.c:2685 renders it as a static corpse, with
			//     the anim already on its final laid-flat frame.
			// Setting ACT_DEAD early froze the death anim on a vertical frame (the
			// static-corpse branch doesn't advance it) and the model sank — ACT_DIE
			// during the fall is what avoids that. KO'd bodies (ACT_DRUGGEDKO) stay
			// solid, matching SP. Applies to Combat Sim aibots too (same fix for the
			// long-standing "dead sims keep their hitbox" bug); sims respawn cleanly
			// because the top-of-block ACT_STAND reset takes over once the wire
			// actiontype is alive again. Gate matches the gravity clamp / tick-skip.
			if ((chr->aibot || NET_COOP_GAME()) && chr->prop && chr->prop->syncid) {
				if (wireactiontype == ACT_DEAD) {
					chr->actiontype = ACT_DEAD;
				} else if (wireactiontype == ACT_DIE) {
					chr->act_die.timeextra = 0.0f;
					chr->actiontype = ACT_DIE;
				}
			}

			// Buffer the whole wire pose (position + body yaw + waist twist + aim),
			// stamped with the local receive tick, for per-frame pose
			// reconstruction by netChrInterpolate — so body, facing and gun all
			// reconstruct for one consistent past instant instead of the four
			// different time domains the receive-time per-packet blends produced
			// (the "back turned while firing" bug). The receive-time apply below
			// still runs as the first-packet fallback and when /chrinterp is off;
			// netChrInterpolate overrides it each tick on the client otherwise.
			{
				struct netchrpose pose;
				pose.pos = pos;
				pose.yrot = yrot;
				pose.angleoffset = angleoffset;
				pose.aimupback = aimupback;
				pose.aimsideback = aimsideback;
				pose.aimuplshoulder = aimuplshoulder;
				pose.aimuprshoulder = aimuprshoulder;
				// Buffer the anim too, so netChrInterpolate can reconstruct the
				// leg/body animation for the SAME past instant as the body position
				// (fixes the frozen-legs-under-a-gliding-body look when a bot
				// decelerates to fire — the speed and the motion now share a time
				// domain). Applied time-aligned in netChrInterpolate; the block
				// below is the receive-time fallback for /chrinterp off.
				pose.animnum = animnum;
				pose.framea = animframe;
				pose.speed = animspeed;
				pose.loopframe = (f32)animloopframe;
				pose.endframe = animendframe;
				pose.animflags = animflags;
				pose.loopmerge = animloopmerge;
				// Record the wire rooms verbatim so netChrInterpolate can re-register
				// prop->rooms time-aligned with the interpolated pos (see the
				// room-registration note above).
				for (s32 ri = 0; ri < 8; ++ri) {
					pose.rooms[ri] = rooms[ri];
				}
				netChrRecordSnapshot(chr, &pose);
			}

			// POSITION SMOOTHING: under packet loss or low update rate, the chr
			// would snap between server positions on each catch-up packet (visible
			// jitter / teleport). Blend by moving 50% of the way from the last
			// received pos toward the new one, so the chr glides over a couple of
			// receives instead of stepping.
			// UNCONDITIONAL 50% blend toward the wire pos. The old "snap if the
			// per-receive delta exceeds 80 units (sqrt(6400))" speed cap was REMOVED:
			// it assumed AI can't move >80 units per server update, which is false for
			// high-speed (Dark) sims, so it mis-fired on legitimate fast movement and
			// hard-snapped them every update. The blend converges (each packet halves
			// the remaining error), so a respawn/teleport slides over a few packets
			// instead of getting stuck. With interp on (default) netChrInterpolate
			// overrides this from the raw, un-capped snapshot ring anyway.
			struct coord smoothpos;
			const f32 alpha = 0.5f;
			smoothpos.x = oldpos.x + (pos.x - oldpos.x) * alpha;
			smoothpos.y = oldpos.y + (pos.y - oldpos.y) * alpha;
			smoothpos.z = oldpos.z + (pos.z - oldpos.z) * alpha;
			// Commit the position so prop->pos (which room culling, collision and
			// targeting all read) tracks the wire; it can't get stuck because the
			// blend always moves toward the wire pos.
			prop->pos = smoothpos;

			// POSITION TO MODEL: setting prop->pos alone isn't enough. Rendering
			// reads rwdata->chrinfo.pos (the model's internal root), not prop->pos.
			// modelSetRootPosition writes it. Without this call, the sim's running
			// animation plays in place — the model root never moves to the new
			// world position. This mirrors what botApplyMovement does server-side.
			if (chr->model) {
				modelSetRootPosition(chr->model, &smoothpos);
			}

			// ROTATION: apply yrot to BOTH chr->aibot->roty (via chrSetRotY) AND
			// the model's chrinfo yrot (via modelSetChrRotY). These must stay
			// synced: rendering uses chrinfo.yrot, and AI-facing accessors like
			// chrGetRotY return aibot->roty. chrSetRotY alone doesn't propagate
			// to chrinfo for aibots, so without the explicit modelSetChrRotY call,
			// sims stay facing their spawn direction. The server keeps them in
			// sync because botApplyMovement calls modelSetChrRotY directly after
			// moving them — we replicate that here on the client.
			// Smooth the BODY FACING like the position above: blend 50% toward
			// the wire yrot instead of snapping, so the sim turns gradually
			// rather than jerking between server updates (the "stuck facing one
			// direction" look while a bot tracks/shoots you). yrot is RADIANS
			// (chrGetRotY / atan2f), so wrap the delta to (-PI, PI] for the
			// shortest rotation. Unconditional, matching the position blend (the
			// 80-unit speed cap was removed).
			const f32 applyyrot = netSimBlendAngle(chrGetRotY(chr), yrot, 0.5f);
			chrSetRotY(chr, applyyrot);
			if (chr->model) {
				modelSetChrRotY(chr->model, applyyrot);
			}

			// ANIMATION (receive-time FALLBACK). When /chrinterp is on (default),
			// netChrInterpolate drives the anim time-aligned with the interpolated
			// body each tick (it buffered animnum/framea/speed above), so this
			// receive-time apply is skipped to avoid fighting it — applying the
			// CURRENT anim speed here while the body renders a DELAYED position is
			// exactly the time-domain mismatch that froze the legs. This block still
			// runs when /chrinterp is off (the legacy receive-time path).
			//
			// Snap when animnum diverges from current. Guard against invalid ids
			// first: out-of-range animnums index past g_Anims and crash inside
			// animLoadHeader. animHasFrames filters sentinel 0, negatives, and
			// anything beyond g_NumAnims.
			//
			// Two paths once validated:
			//   - Different anim: full modelSetAnimation, which resets frame
			//     counters to animframe and applies the server's speed. Pass a
			//     merge time 16 — matching the host's chr transitions
			//     (player.c:6186) — so the changeover cross-fades like the base
			//     game instead of popping.
			//   - Same anim: just poke anim->speed so modelTickAnim picks up
			//     the new playback rate. Re-calling modelSetAnimation here would
			//     reset framea/frameb to animframe and visibly snap the cycle
			//     backward whenever the server's frame index trailed ours.
			if (!g_NetChrInterp
					&& animnum > 0 && animHasFrames(animnum) && chr->model && chr->model->anim) {
				// Force flip=0 on the client (right-handed). The server
				// may pick flip=1 for some animations (left-strafe etc.),
				// but we deliberately don't sync that bit (it broke Skedar
				// maps when we tried — see netmsgSvcPropMoveWrite's FLIP
				// comment). Instead we lock the client to right-handed
				// always, matching the user-visible expectation that every
				// chr is right-handed. Without this, anim slots recycled
				// from a previously left-handed chr leak flip=1 and the
				// sim's weapon appears in the wrong hand.
				chr->model->anim->flip = 0;
				if (chr->model->anim->animnum != animnum) {
					modelSetAnimation(chr->model, animnum, 0, (f32)animframe, animspeed, 16.0f);
				} else {
					chr->model->anim->speed = animspeed;
				}
				netChrApplyAnimTail(chr->model, animflags, (f32)animloopframe, animloopmerge, animendframe);
			}

			// AIM PROPERTIES: drive upper-body joint rotations in chrHandleJointPositioned:
			// shoulders (aimuplshoulder/aimuprshoulder), waist rotation (aimupback +
			// aimsideback + angleoffset). Without these, the chr's arms point
			// straight forward regardless of aim direction, so the held weapon
			// doesn't align with actual firing direction.
			//
			// Smooth the upper-body aim like the position/yrot blends above:
			// glide the joint rotations 50% toward the wire values each receive
			// instead of snapping, so the arms/weapon — and the head, which rides
			// the aimed spine — track gradually rather than jerking. That jerk is
			// the visible half of "a bot damages you without looking at you": the
			// aim is synced but was applied as a hard snap. aim* joints are
			// limited-range (waist twist / shoulder pitch), so a plain lerp is
			// safe (no angle wrap). Unconditional now (the 80-unit speed cap was
			// removed), matching the position blend. Damage is server-side hitscan, so
			// this visual-only lag never affects hit registration.
			chr->aimupback      = netSimBlendLinear(chr->aimupback,      aimupback,      0.5f);
			chr->aimsideback    = netSimBlendLinear(chr->aimsideback,    aimsideback,    0.5f);
			chr->aimuplshoulder = netSimBlendLinear(chr->aimuplshoulder, aimuplshoulder, 0.5f);
			chr->aimuprshoulder = netSimBlendLinear(chr->aimuprshoulder, aimuprshoulder, 0.5f);
			// Hold the blended/snapped pose: aimend* = aim*, count = 0 so the
			// per-fulltick chrUpdateAimProperties keeps our value instead of
			// easing back toward a stale AI target we never receive on the client.
			chr->aimendback = chr->aimupback;
			chr->aimendsideback = chr->aimsideback;
			chr->aimendlshoulder = chr->aimuplshoulder;
			chr->aimendrshoulder = chr->aimuprshoulder;
			chr->aimendcount = 0;
			if (chr->aibot) {
				// angleoffset: added to waist yrot in chrHandleJointPositioned,
				// used by botApplyMovement to decouple body-facing from animation
				// direction during strafe runs (so the chr can fire left while
				// running forward). Syncing it is essential for the weapon to
				// align with the server's upper-body orientation. Blend it with
				// the same shortest-path wrap as yrot — angleoffset can span up to
				// +-PI when the aim is opposite the run direction, so a plain lerp
				// could spin the weapon the long way round for a frame.
				chr->aibot->angleoffset = netSimBlendAngle(chr->aibot->angleoffset, angleoffset, 0.5f);
			}

			// HELD WEAPONS: sync per-hand weapon choices. The server's bot AI
			// spawns weapon props via chrGiveWeapon when changeguntimer60 elapses
			// (bot.c). That loop is gated to server-only on the client, so sims
			// have no weapon props locally — the chr animation plays the armed
			// pose, but with nothing in hand. This sync fixes that: for each hand,
			// compare the wire weaponnum (-1 if empty) to the current held weapon.
			// If different, delete the old one and spawn a new one via
			// chrGiveWeapon. New weapon props get syncid=0 (client-allocated,
			// propAllocate) so they're not referenced by any network messages —
			// the chr->weapons_held[] link is enough to keep them positioned and
			// rendered attached to hand bones. This gives the sim visible guns
			// matching the server without needing per-weapon network sync.
			static const u32 hand_flags[2] = { 0, OBJFLAG_WEAPON_LEFTHANDED };
			const s8 want_weapon[2] = { weapon_r, weapon_l };
			for (s32 h = 0; h < 2; ++h) {
				const s32 want = want_weapon[h];
				const s32 cur = (chr->weapons_held[h] && chr->weapons_held[h]->obj
						&& chr->weapons_held[h]->obj->type == OBJTYPE_WEAPON
						&& chr->weapons_held[h]->weapon)
					? (s32)chr->weapons_held[h]->weapon->weaponnum : -1;
				if (want == cur) {
					continue;
				}
				// Mismatch: free the old held weapon CLEANLY, then spawn the new.
				// Previously this only marked the old prop OBJHFLAG_DELETING and
				// nulled weapons_held[h], leaving it ATTACHED to the chr's child
				// chain as a "dead" child until func0f0706f8 reaped it on a later
				// tick. That lingering orphan window was the root of the client
				// prop-list corruption family: a prop's ->next is dual-use (active
				// list vs. child sibling chain), so a re-link / re-activate of the
				// orphan bridged the two chains into a cycle (the propsheal /
				// chrheal hangs). Freeing it here — during message processing, not
				// inside a prop/child walk — is safe and removes the window:
				// objFreePermanently -> objFree -> objDetach (parent is still the
				// chr) unlinks it from the child chain, then propDelist/propFree.
				// It also frees the weapon slot so chrGiveWeapon below doesn't have
				// to force-recycle one (the earlier embedded-flag crash path).
				if (chr->weapons_held[h]) {
					struct prop *oldwp = chr->weapons_held[h];
					chr->weapons_held[h] = NULL;
					if (oldwp->obj) {
						// Clear any active muzzle flash first so its gunfire-visible
						// flag can't survive on a recycled slot.
						weaponSetGunfireVisible(oldwp, false,
								chr->prop ? chr->prop->rooms[0] : 0);
						netPropFreeSynced(oldwp, NETPROP_FREE_WEAPONSWAP);
					}
				}
				if (want >= 0) {
					const s32 modelnum = playermgrGetModelOfWeapon(want);
					if (modelnum >= 0) {
						// Crash-hunt diagnostic: log first N weapon-give
						// attempts so we can tell if the chrGiveWeapon
						// path is the one that crashes. _pre fires
						// before the call; _post fires after. If we see
						// _pre with no matching _post, the crash is
						// inside chrGiveWeapon (Skedar models on
						// human-weapon bones are a known suspect).
						static u32 giveweap_logged = 0;
						const bool log_this = (giveweap_logged < 30u);
						if (log_this) {
							netDiagLogf("giveweap_pre", "sid=%u h=%d wpn=%d model=%d body=%d",
								(u32)prop->syncid, h, want, modelnum,
								(s32)(chr ? chr->bodynum : -1));
						}
						chrGiveWeapon(chr, modelnum, want, hand_flags[h]);
						if (log_this) {
							netDiagLogf("giveweap_post", "sid=%u h=%d", (u32)prop->syncid, h);
							giveweap_logged++;
						}
					}
				}
			}

			// AIBOT WEAPONNUM MIRROR: the active menu's bot screen shows the
			// sim's equipped weapon by reading aibot->weaponnum (activemenu.c),
			// which only server-side bot AI updates (botact weapon switching) —
			// so on clients every sim read as unarmed ("No Weapon") even while
			// visibly holding the synced weapon props from the loop above.
			// Mirror the synced held-weapon state into it: right hand is the
			// primary (single weapons ride HAND_RIGHT), fall back to the left
			// for the left-only case. Display-only on clients — botTick, the
			// other reader, never runs here.
			if (chr->aibot) {
				if (weapon_r >= 0) {
					chr->aibot->weaponnum = weapon_r;
				} else if (weapon_l >= 0) {
					chr->aibot->weaponnum = weapon_l;
				} else {
					chr->aibot->weaponnum = WEAPON_UNARMED;
				}
			}

			// MUZZLE FLASH RECONCILE (continuous). Force each hand's gunfire-visible
			// flag to exactly match the server's authoritative state from this
			// snapshot. This is what makes a stuck flash impossible: even if the
			// edge-triggered SVC_CHR_FIRE 'off' was missed (death, ammo-out,
			// single-frame trigger release, weapon swap), the next chr-state
			// snapshot clears it. Runs AFTER the weapons-held loop so chrGetHeldProp
			// resolves the current (possibly just-spawned) weapon prop. Guard
			// weaponprop->obj because weaponSetGunfireVisible derefs it without its
			// own null check.
			for (s32 h = 0; h < 2; ++h) {
				struct prop *weaponprop = chrGetHeldProp(chr, h);
				if (weaponprop && weaponprop->obj) {
					const bool visible = (gunfire & (1 << h)) != 0;
					weaponSetGunfireVisible(weaponprop, visible,
							chr->prop ? chr->prop->rooms[0] : -1);
				}
			}

			// CLOAK RECONCILE (continuous, bit 2 of the gunfire byte). The cloak
			// decision runs only on the owner (bot AI / AI scripts, both
			// server-only) and chrUpdateCloak's decision region is skipped for
			// wire-driven chrs, so this synced flag is authoritative here.
			// Edge-detected so the cloak on/off sound plays once per transition,
			// positionally at the chr. The fade (cloakfadefrac) still animates
			// locally in chrUpdateCloak's flag-driven tail.
			{
				const bool wantcloak = (gunfire & (1 << 2)) != 0;
				const bool iscloaked = (chr->hidden & CHRHFLAG_CLOAKED) != 0;
				if (wantcloak != iscloaked) {
					if (wantcloak) {
						chrCloak(chr, true);
					} else {
						chrUncloak(chr, true);
					}
				}
			}

			// CURRENT BOT COMMAND (bits 3-6 of the gunfire byte, +1 biased;
			// 0 = absent). Mirror the server's authoritative aibot->command
			// into the local aibot so the active menu highlights the sim's
			// REAL current order (it reads aibot->command, which is otherwise
			// inert client-side — botTick doesn't run here, so this is
			// display-state only).
			if (chr->aibot) {
				const u8 wirecmd = (gunfire >> 3) & 0xf;
				if (wirecmd) {
					chr->aibot->command = wirecmd - 1;
				}
			}

			// AUTHORITATIVE HP/SHIELD (proto 39). Overwrite the client's locally
			// replayed values with the server's so the sim's effective health (the
			// shield-then-health pool) matches the host exactly — independent of
			// missed shield/health pickups, the diverged-RNG headshot multiplier, or
			// respawn resets. The SVC_CHR_DAMAGE replay still runs for its effects;
			// this just keeps the bookkeeping authoritative. Clients only (the host
			// never receives its own sims' SVC_PROP_MOVE, but guard for clarity).
			if (g_NetMode == NETMODE_CLIENT) {
				chr->cshield = (f32)wireshield8 * (8.0f / 255.0f);
				chr->damage = wirehealth;
			}
		}
	}

	if (src->error) {
		// name the message that underflowed - the dispatcher only knows 0x30
		static u32 s_errtick = 0xffffffffu;
		if (s_errtick != g_NetTick) {
			s_errtick = g_NetTick;
			sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_MOVE: short read syncid %u flags 0x%02x (resolved %d type %d) left %d",
					wiresid, flags, prop != NULL, prop ? prop->type : -1, (s32)(src->size - src->rp));
		}
	}

	return src->error;
}

u32 netmsgSvcPropSpawnWrite(struct netbuf *dst, struct prop *prop)
{
	const u8 msgflags = (prop->active != 0) | ((prop->obj != NULL) << 1) | ((prop->forcetick != 0) << 2);
	const u8 objtype = prop->obj ? prop->obj->type : 0;

	netbufWriteU8(dst, SVC_PROP_SPAWN);
	netbufWriteU8(dst, msgflags);
	netbufWriteU32(dst, prop->syncid);
	netbufWriteCoord(dst, &prop->pos);
	netbufWriteRooms(dst, prop->rooms, ARRAYCOUNT(prop->rooms));
	netbufWritePropPtr(dst, prop->parent);
	netbufWriteU8(dst, prop->type);
	netbufWriteU8(dst, objtype);
	netbufWriteU8(dst, prop->flags);

	switch (prop->type) {
		case PROPTYPE_WEAPON:
			// dropped gun or projectile
			netbufWriteS16(dst, prop->weapon->base.modelnum);
			netbufWriteU8(dst, prop->weapon->weaponnum);
			netbufWriteS8(dst, prop->weapon->dualweaponnum);
			netbufWriteS8(dst, prop->weapon->unk5d);
			netbufWriteS8(dst, prop->weapon->unk5e);
			netbufWriteU8(dst, prop->weapon->gunfunc);
			netbufWriteS16(dst, prop->weapon->timer240);
			break;
		case PROPTYPE_OBJ:
			// we already send most of the important obj stuff below, so
			netbufWriteS16(dst, prop->obj->modelnum);
			if (objtype == OBJTYPE_AUTOGUN) {
				// thrown laptop probably
				struct autogunobj *autogun = (struct autogunobj *)prop->obj;
				const u8 ownerplayernum = (prop->obj->hidden & 0xf0000000) >> 28;
				netbufWriteU8(dst, autogun->ammoquantity);
				netbufWriteU8(dst, autogun->firecount);
				netbufWriteU8(dst, autogun->targetteam);
				netbufWriteU8(dst, g_Vars.players[ownerplayernum]->client->id);
			}
			break;
		default:
			break;
	}

	if (prop->obj) {
		netbufWriteU32(dst, prop->obj->flags);
		netbufWriteU32(dst, prop->obj->flags2);
		netbufWriteU32(dst, prop->obj->flags3);
		netbufWriteU32(dst, prop->obj->hidden);
		netbufWriteU8(dst, prop->obj->hidden2);
		netbufWriteU16(dst, prop->obj->extrascale);
		netbufWriteS16(dst, prop->obj->pad);
		for (s32 i = 0; i < 3; ++i) {
			for (s32 j = 0; j < 3; ++j) {
				netbufWriteF32(dst, prop->obj->realrot[i][j]);
			}
		}
		if ((prop->obj->hidden & OBJHFLAG_PROJECTILE) && prop->obj->projectile) {
			netbufWriteCoord(dst, &prop->obj->projectile->nextsteppos);
			netbufWritePropPtr(dst, prop->obj->projectile->ownerprop);
			netbufWritePropPtr(dst, prop->obj->projectile->targetprop);
			netbufWriteU32(dst, prop->obj->projectile->flags);
			netbufWriteF32(dst, prop->obj->projectile->unk08c);
			netbufWriteS16(dst, prop->obj->projectile->pickuptimer240);
			netbufWriteS16(dst, prop->obj->projectile->droptype);
			netbufWriteMtxf(dst, &prop->obj->projectile->mtx);
			if (prop->obj->projectile->flags & PROJECTILEFLAG_POWERED) {
				netbufWriteF32(dst, prop->obj->projectile->unk010);
				netbufWriteF32(dst, prop->obj->projectile->unk014);
				netbufWriteF32(dst, prop->obj->projectile->unk018);
			}
		}
	}

	return dst->error;
}

// (netSyncSpawnProjectile moved to netprop.c as netSyncPropSpawn — the single
// spawn-broadcast helper every server-side spawn site now calls. It kept this
// function's full gate and gained the autogun owner-validity guard plus a
// same-syncid dedupe window; see port/include/net/netprop.h.)

u32 netmsgSvcPropSpawnRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 msgflags = netbufReadU8(src);
	const u32 syncid = netbufReadU32(src);
	struct coord pos; netbufReadCoord(src, &pos);
	RoomNum rooms[8] = { -1 }; netbufReadRooms(src, rooms, ARRAYCOUNT(rooms));
	struct prop *parent = netbufReadPropPtr(src);
	const u8 type = netbufReadU8(src);
	const u8 objtype = netbufReadU8(src);
	const u8 propflags = netbufReadU8(src);

	if (src->error) {
		return src->error;
	}

	if (srccl->state < CLSTATE_GAME) {
		return 1;
	}

	// ONE PROP PER SYNCID ("latest spawn wins"). A re-received spawn for a
	// syncid we already hold — the historical objDrop+caller double-broadcast,
	// or a future server re-send — used to allocate a SECOND prop with the
	// same syncid: unreferenced by any move/free (netSyncIdToProp resolves the
	// first match) and immune to the reconcile (its syncid IS in the host's
	// set) — a permanent ghost copy. Replace instead: free our existing
	// weapon/obj copy through the teardown choke point and rebuild it from
	// this (newer) spawn. Non-weapon/obj collisions (shouldn't happen) DROP
	// the incoming spawn instead of building a second prop on the same
	// syncid: we can't free the holder (a chr's syncid is its identity for
	// chr-state sync, and netPropFreeSynced refuses non-weapon/obj anyway),
	// and a duplicate would be unreachable by any later free (the type-gated
	// read paths resolve the syncid to the chr) — a permanent ghost. The
	// partial-read return-1 bail is the same idiom as the bad-modelnum /
	// slots-full drops below; the reconcile heartbeat re-sends a real spawn.
	{
		struct prop *existing = netSyncIdToProp(syncid);
		if (existing && existing->obj
				&& (existing->type == PROPTYPE_WEAPON || existing->type == PROPTYPE_OBJ)) {
			if (g_NetProbe) {
				char pb[240];
				netProbef("spawn_rx", "replace %s", netProbeProp(existing, pb, sizeof(pb)));
			}
			netPropFreeSynced(existing, NETPROP_FREE_RESPAWN);
		} else if (existing) {
			sysLogPrintf(LOG_WARNING, "NET: spawn %u collides with existing prop type %d — dropping spawn",
					syncid, existing->type);
			return 1;
		}
	}

	struct prop *prop = (type == PROPTYPE_OBJ && objtype == OBJTYPE_AUTOGUN) ? NULL : propAllocate();

	if (type == PROPTYPE_WEAPON) {
		const s16 modelnum = netbufReadS16(src);
		const u8 weaponnum = netbufReadU8(src);
		const s8 dualweaponnum = netbufReadS8(src);
		const s8 unk5d = netbufReadS8(src);
		const s8 unk5e = netbufReadS8(src);
		const u8 gunfunc = netbufReadU8(src);
		const s16 timer240 = netbufReadS16(src);
		// modelnum is a signed wire value used to index g_ModelStates[] and to
		// drive a ROM model load; reject out-of-range before either.
		if (modelnum < 0 || modelnum >= NUM_MODELS) {
			if (prop) {
				netPropLogEvent(prop, NETPROP_EV_WIRE_SPAWN_DROP, NETPROP_DROP_BADMODEL);
				propFree(prop); // don't leak the bare allocation
			}
			netProbef("spawn_rx", "dropped badmodel sid=%u model=0x%x wpn=%d", syncid, (s32)modelnum, (s32)weaponnum);
			sysLogPrintf(LOG_WARNING, "NET: disarm spawn_rx weapon dropped badmodel sid=%u model=0x%x wpn=%d", syncid, (s32)modelnum, (s32)weaponnum);
			return 1;
		}
		setupLoadModeldef(modelnum);
		struct modeldef *modeldef = g_ModelStates[modelnum].modeldef;
		struct model *model = modelmgrInstantiateModelWithoutAnim(modeldef);
		struct weaponobj *weapon = weaponCreate(prop == NULL, model == NULL, modeldef);
		if (weapon == NULL) {
			// weaponCreate exhausted all 50 slots with NON-recyclable entries
			// (in-flight projectiles + held weapons are excluded from the recycle
			// scan), so it returned NULL — the `*weapon = tmp` below would write
			// through NULL (observed write-at-0x0 crash). This happens when the
			// client's syncid-0 projectile pool floods (see the weaponslots census:
			// synced=0 local=48 proj=41). Drop this spawn gracefully; the prop-
			// reconcile heartbeat re-sends it once the pool drains. Free the bare
			// prop + model so neither leaks (mirrors the modelnum bail above).
			if (model) {
				modelmgrFreeModel(model);
			}
			if (prop) {
				netPropLogEvent(prop, NETPROP_EV_WIRE_SPAWN_DROP, NETPROP_DROP_SLOTSFULL);
				propFree(prop);
			}
			netProbef("spawn_rx", "dropped slotsfull sid=%u model=0x%x wpn=%d", syncid, (s32)modelnum, (s32)weaponnum);
			sysLogPrintf(LOG_WARNING, "NET: disarm spawn_rx weapon dropped slotsfull sid=%u model=0x%x wpn=%d", syncid, (s32)modelnum, (s32)weaponnum);
			return 1;
		}
		struct weaponobj tmp = {
			256,                    // extrascale
			0,                      // hidden2
			OBJTYPE_WEAPON,         // type
			0,                      // modelnum
			-1,                     // pad
			OBJFLAG_FALL,           // flags
			0,                      // flags2
			0,                      // flags3
			NULL,                   // prop
			NULL,                   // model
			1, 0, 0,                // realrot
			0, 1, 0,
			0, 0, 1,
			0,                      // hidden
			NULL,                   // geo
			NULL,                   // projectile
			0,                      // damage
			1000,                   // maxdamage
			0xff, 0xff, 0xff, 0x00, // shadecol
			0xff, 0xff, 0xff, 0x00, // nextcol
			0x0fff,                 // floorcol
			0,                      // tiles
			0,                      // weaponnum
			0,                      // unk5d
			0,                      // unk5e
			0,                      // gunfunc
			0,                      // fadeouttimer60
			-1,                     // dualweaponnum
			-1,                     // timer240
			NULL,                   // dualweapon
		};
		*weapon = tmp;
		weapon->base.modelnum = modelnum;
		weapon->weaponnum = weaponnum;
		weapon->unk5d = unk5d;
		weapon->unk5e = unk5e;
		weapon->gunfunc = gunfunc;
		weapon->timer240 = timer240;
		// half of a dropped dual pair: picking it up gives the pair, as vanilla
		// does for a gun whose twin was already taken
		weapon->dualweaponnum = dualweaponnum;
		prop = func0f08adc8(weapon, modeldef, prop, model);

		{
			// diag: the disarm-in-netplay hunt
			static s32 spawnlogged = 0;

			if (spawnlogged < 30) {
				spawnlogged++;
				sysLogPrintf(LOG_NOTE, "NET: disarm spawn_rx weapon %d syncid %u made: %s",
						(s32)weaponnum, syncid, prop ? "ok" : "no prop");
			}
		}
	} else if (type == PROPTYPE_OBJ) {
		const s16 modelnum = netbufReadS16(src);
		if (modelnum < 0 || modelnum >= NUM_MODELS) {
			if (prop) {
				propFree(prop); // don't leak the bare allocation
			}
			return 1;
		}
		if (objtype == OBJTYPE_AUTOGUN) {
			// thrown laptop?
			const u8 ammocount = netbufReadU8(src);
			const u8 firecount = netbufReadU8(src);
			const u8 targetteam = netbufReadU8(src);
			const u8 clid = netbufReadU8(src);
			struct netclient *ownercl = netResolveWireClient(clid);
			if (!ownercl || !ownercl->player || !ownercl->player->prop || !ownercl->player->prop->chr) {
				// All four owner bytes were read, so the stream stays aligned —
				// drop just this spawn, not the rest of the packet.
				return src->error;
			}
			struct chrdata *ownerchr = ownercl->player->prop->chr;
			struct autogunobj *obj = laptopDeploy(modelnum, NULL, ownerchr);
			obj->ammoquantity = ammocount;
			obj->firecount = firecount;
			obj->targetteam = targetteam;
			prop = obj->base.prop;
		}
	}

	// A prop with no obj bound (an OBJ objtype this reader has no constructor
	// for, or a failed weapon/model alloc) must never reach the active lists:
	// propsTickPlayer dereferences prop->obj for OBJ/WEAPON types (client
	// crash: read at obj+0x4c). Free the bare allocation and drop the message.
	if (prop && !prop->obj && (type == PROPTYPE_WEAPON || type == PROPTYPE_OBJ)) {
		sysLogPrintf(LOG_WARNING, "NET: spawn %u type %u objtype %u bound no obj; dropping", syncid, type, objtype);
		netPropLogEvent(prop, NETPROP_EV_WIRE_SPAWN_DROP, NETPROP_DROP_NOOBJ);
		propFree(prop);
		// return src->error, NOT 1: the message has been fully consumed by this
		// point, so the stream is still aligned. Returning 1 made the dispatch
		// loop log "malformed" and discard every REMAINING message in the same
		// ENet packet — on the reliable buffer that meant losing unrelated prop
		// spawns and frees.
		return src->error;
	}

	if (prop) {
		prop->type = type;
		prop->syncid = syncid;
		prop->pos = pos;
		prop->forcetick = (msgflags & (1 << 2)) != 0;
		// prop->flags = propflags;
		roomsCopy(rooms, prop->rooms);
		if (msgflags & (1 << 0)) {
			propActivate(prop);
			propRegisterRooms(prop);
		} else {
			propPause(prop);
		}
		if (propflags & PROPFLAG_ENABLED) {
			propEnable(prop);
		} else {
			propDisable(prop);
		}
		if (parent) {
			propReparent(prop, parent);
		}
	} else {
		sysLogPrintf(LOG_WARNING, "NET: no prop allocated when spawning prop %u (%u)", syncid, type);
		return src->error;
	}

	if (msgflags & (1 << 1)) {
		const u32 flags = netbufReadU32(src);
		const u32 flags2 = netbufReadU32(src);
		const u32 flags3 = netbufReadU32(src);
		const u32 hidden = netbufReadHidden(src);
		const u8 hidden2 = netbufReadU8(src);
		const u16 extrascale = netbufReadU16(src);
		const s16 pad = netbufReadS16(src);
		for (s32 i = 0; i < 3; ++i) {
			for (s32 j = 0; j < 3; ++j) {
				// consume the wire bytes regardless; only apply with an obj
				// (this used to deref prop->obj before the check below)
				const f32 rr = netbufReadF32(src);
				if (prop->obj) {
					prop->obj->realrot[i][j] = rr;
				}
			}
		}
		if (prop->obj) {
			if (hidden & OBJHFLAG_PROJECTILE) {
				func0f0685e4(prop);
				netbufReadCoord(src, &prop->obj->projectile->nextsteppos);
				prop->obj->projectile->ownerprop = netbufReadPropPtr(src);
				prop->obj->projectile->targetprop = netbufReadPropPtr(src);
				prop->obj->projectile->flags = netbufReadU32(src);
				prop->obj->projectile->unk08c = netbufReadF32(src);
				prop->obj->projectile->pickuptimer240 = netbufReadS16(src);
				prop->obj->projectile->droptype = netbufReadS16(src);
				prop->obj->projectile->flighttime240 = 0;
				netbufReadMtxf(src, &prop->obj->projectile->mtx);
				if (prop->obj->projectile->flags & PROJECTILEFLAG_POWERED) {
					// rocket; get acceleration and realrot
					prop->obj->projectile->unk010 = netbufReadF32(src);
					prop->obj->projectile->unk014 = netbufReadF32(src);
					prop->obj->projectile->unk018 = netbufReadF32(src);
					prop->obj->projectile->powerlimit240 = TICKS(1200);
					prop->obj->projectile->smoketimer240 = TICKS(24);
				}
				if ((type == PROPTYPE_WEAPON && (prop->obj->projectile->flags & PROJECTILEFLAG_00000002)) || objtype == OBJTYPE_AUTOGUN) {
					// this is a thrown projectile, play throw sound
					psCreate(NULL, prop, SFX_THROW, -1, -1, 0, 0, PSTYPE_NONE, NULL, -1, NULL, -1, -1, -1, -1);
				}
			}
			prop->obj->flags = flags;
			prop->obj->flags2 = flags2;
			prop->obj->flags3 = flags3;
			prop->obj->hidden = hidden;
			prop->obj->hidden2 = hidden2;
			prop->obj->extrascale = extrascale;
			prop->obj->pad = pad;
			if (prop->obj->model) {
				modelSetScale(prop->obj->model, prop->obj->model->scale * ((f32)extrascale / 256.f));
			}
		}
	}

	// just in case
	prop->pos = pos;

	netPropLogEvent(prop, NETPROP_EV_WIRE_SPAWN_RX, 0);
	if (g_NetProbe) {
		char pb[240];
		netProbef("spawn_rx", "made %s", netProbeProp(prop, pb, sizeof(pb)));
	}

	// Fly-by-wire: record/engage if this is the local pawn's own powered
	// projectile (see netFbwOnSpawn above).
	netFbwOnSpawn(prop);

	return src->error;
}

u32 netmsgSvcPropDamageWrite(struct netbuf *dst, struct prop *prop, f32 damage, struct coord *pos, s32 weaponnum, s32 playernum)
{
	if (!prop || !prop->syncid || !prop->obj) {
		return dst->error;
	}
	netbufWriteU8(dst, SVC_PROP_DAMAGE);
	netbufWritePropPtr(dst, prop);
	netbufWriteCoord(dst, pos);
	netbufWriteF32(dst, prop->obj->damage);
	netbufWriteF32(dst, damage);
	netbufWriteS8(dst, weaponnum);
	netbufWriteS8(dst, playernum);
	netbufWriteU32(dst, prop->obj->hidden & ~(OBJHFLAG_PROJECTILE | OBJHFLAG_EMBEDDED));
	return dst->error;
}

u32 netmsgSvcPropDamageRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *prop = netbufReadPropPtr(src);
	struct coord pos; netbufReadCoord(src, &pos);
	const f32 damagepre = netbufReadF32(src);
	const f32 damage = netbufReadF32(src);
	const s8 weaponnum = netbufReadS8(src);
	const s8 playernum = netbufReadS8(src);
	const u32 hidden = netbufReadHidden(src);
	if (srccl->state < CLSTATE_GAME) {
		return src->error;
	}
	if (prop && prop->obj && prop->type != PROPTYPE_PLAYER && prop->type != PROPTYPE_CHR && !src->error) {
		prop->obj->damage = damagepre;
		prop->obj->hidden = hidden | (prop->obj->hidden & (OBJHFLAG_PROJECTILE | OBJHFLAG_EMBEDDED));
		objDamage(prop->obj, -damage, &pos, weaponnum, playernum);
	}
	return src->error;
}

u32 netmsgSvcPropPickupWrite(struct netbuf *dst, struct netclient *actcl, struct prop *prop, const s32 tickop, bool showmsg)
{
	netbufWriteU8(dst, SVC_PROP_PICKUP);
	// 0xff = sim/AI pickup with no human attribution. The reader skips the
	// player-side bookkeeping (propPickupByPlayer / setCurrentPlayerNum) and
	// just runs the tickop so the prop disappears locally — matches the
	// server, which freed it via botPickupProp's objFree call.
	netbufWriteU8(dst, actcl ? actcl->id : 0xff);
	netbufWriteS8(dst, tickop);
	// The host's effective show-toast decision (its in_cutscene / g_CoopGameplayStarted
	// at the pickup moment). The client mirrors it instead of re-evaluating against its
	// own cutscene state, so co-op pickup toasts (e.g. Cassandra's necklace) match the
	// host exactly. (proto 54)
	netbufWriteU8(dst, showmsg ? 1 : 0);
	netbufWritePropPtr(dst, prop);
	// --netdiag: who the host gave what (tools/nettest reads it)
	netDiagLogf("pickup", "client=%d seat=%d syncid=%u type=%d",
			actcl ? (s32)actcl->id : -1, actcl ? (s32)actcl->playernum : -1,
			prop ? (u32)prop->syncid : 0u, prop ? (s32)prop->type : -1);
	return dst->error;
}

u32 netmsgSvcPropPickupRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 clid = netbufReadU8(src);
	const s8 tickop = netbufReadS8(src);
	const u8 showmsg = netbufReadU8(src); // host's show-toast decision (proto 54)
	struct prop *prop = netbufReadPropPtr(src);
	if (src->error || !prop || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	// A pickup legitimately targets only WEAPON/OBJ props; every branch below
	// ends in propExecuteTickOperation(prop, tickop). If a syncid aliases a
	// PLAYER/CHR/DOOR prop (cross-build sim-count divergence, a recycled syncid,
	// or a forged packet) a TICKOP_FREE would tear down the local pawn -> NULL-chr
	// crash in lvRender/bmoveTick (crash ledger #24). Drop it; all bytes are
	// already consumed so the packet stream stays aligned.
	if (prop->type != PROPTYPE_WEAPON && prop->type != PROPTYPE_OBJ) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_PICKUP for non-weapon/obj prop syncid %u type %d - dropped",
				prop->syncid, prop->type);
		return src->error;
	}

	if (clid == 0xff) {
		// Sim pickup: no human player to attribute. Just execute the tickop
		// (typically TICKOP_FREE) so the weapon / ammo crate disappears from
		// the client's world to mirror the server. Skipping propPickupByPlayer
		// avoids dereferencing a NULL currentplayer for inventory updates the
		// client doesn't care about anyway — sims are server-authoritative.
		if (tickop != TICKOP_NONE) {
			propExecuteTickOperation(prop, tickop);
		}
		return src->error;
	}

	if (clid >= NET_MAX_CLIENTS) {
		return src->error;
	}
	struct netclient *actcl = g_NetClients + clid;

	// We already picked up our OWN items locally ONLY in co-op (the client-local
	// pickup in objTestForPickup runs for coopplayernum >= 0); the host echoes the
	// grant to everyone, so applying it again would double-give / double-toast — skip
	// our own there. In COMBAT SIM (coopplayernum < 0) the client does NOT pick up
	// locally (objTestForPickup bails for non-co-op clients), so the host's echo is the
	// ONLY source of our own pickup — apply it, or weapons/ammo vanish on the host but
	// stay on the client and never enter our inventory. Other clients always apply it
	// so the prop disappears from their world.
	if (actcl == g_NetLocalClient && NET_COOP_GAME()) {
		return src->error;
	}

	if (actcl->is_spectator) {
		// Spectator clients have no mpchr and no playernum — a SVC_PROP_PICKUP
		// referencing one is either a stale message or a peer bug. Run the
		// tickop so the prop still vanishes locally but skip the per-player
		// inventory bookkeeping that would deref a NULL currentplayer.
		if (tickop != TICKOP_NONE) {
			propExecuteTickOperation(prop, tickop);
		}
		return src->error;
	}

	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(actcl->playernum);

	// Mirror the host's toast decision (it ran the gate against its own cutscene
	// state at the pickup moment) rather than re-evaluating locally.
	g_NetPickupWireShowMsg = (s8)(showmsg ? 1 : 0);
	propPickupByPlayer(prop, true);
	g_NetPickupWireShowMsg = -1;
	if (tickop != TICKOP_NONE) {
		propExecuteTickOperation(prop, tickop);
	}

	setCurrentPlayerNum(prevplayernum);

	return src->error;
}

u32 netmsgSvcPropUseWrite(struct netbuf *dst, struct prop *prop, struct netclient *usercl, const s32 tickop)
{
	if (!prop || !prop->syncid) {
		return dst->error;
	}
	netbufWriteU8(dst, SVC_PROP_USE);
	netbufWritePropPtr(dst, prop);
	netbufWriteU8(dst, usercl->id);
	netbufWriteS8(dst, tickop);
	return dst->error;
}

u32 netmsgSvcPropUseRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *prop = netbufReadPropPtr(src);
	const u8 clid = netbufReadU8(src);
	const s8 tickop = netbufReadS8(src);

	if (!prop || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	struct netclient *actcl = netResolveWireClient(clid);
	if (!actcl || actcl->is_spectator) {
		// Same rationale as in netmsgSvcPropPickupRead — don't index player
		// arrays by an out-of-range id or the spectator sentinel.
		return src->error;
	}

	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(actcl->playernum);

	s32 ownop;
	switch (prop->type) {
		case PROPTYPE_OBJ:
		case PROPTYPE_WEAPON:
			if (!prop->obj || prop->obj->type != OBJTYPE_LIFT) {
				ownop = propobjInteract(prop);
			} else {
				ownop = TICKOP_NONE;
			}
			break;
		default:
			// NOTE: doors and lifts are handled with SVC_PROP_DOOR/_LIFT
			// TODO: eventually remove this message completely
			ownop = TICKOP_NONE;
			break;
	}

	propExecuteTickOperation(prop, tickop);

	setCurrentPlayerNum(prevplayernum);

	return src->error;
}

u32 netmsgSvcPropDoorWrite(struct netbuf *dst, struct prop *prop, struct netclient *usercl)
{
	// fojo: a prop without a syncid (the hub's doors - no ids are handed out
	// there) has nothing a peer could resolve; don't put it on the wire.
	if (!prop || !prop->syncid || prop->type != PROPTYPE_DOOR || !prop->door) {
		return dst->error;
	}

	struct doorobj *door = prop->door;

	netbufWriteU8(dst, SVC_PROP_DOOR);
	netbufWritePropPtr(dst, prop);
	netbufWriteU8(dst, usercl ? usercl->id : NET_NULL_CLIENT);
	netbufWriteS8(dst, door->mode);
	netbufWriteU32(dst, door->base.flags);
	netbufWriteU32(dst, door->base.hidden);
	// Door position (0 = closed .. maxfrac = open), proto 59. Live events
	// carry it as a drift correction; the JIP catch-up snapshot NEEDS it — a
	// door that finished opening is mode IDLE + frac=maxfrac, and without
	// frac the replay would leave the joiner's door closed.
	netbufWriteF32(dst, door->frac);

	return dst->error;
}

u32 netmsgSvcPropDoorRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *prop = netbufReadPropPtr(src);
	const u8 clid = netbufReadU8(src);
	const s8 doormode = netbufReadS8(src);
	const u32 flags = netbufReadU32(src);
	const u32 hidden = netbufReadHidden(src);
	const f32 frac = netbufReadF32(src);

	struct netclient *actcl = (clid == NET_NULL_CLIENT) ? NULL : netResolveWireClient(clid);
	if (actcl && actcl->is_spectator) {
		// A spectator can't have triggered a door. Treat it like an attribution-
		// less event (NET_NULL_CLIENT) so we still process the door state but
		// skip the playernum swap.
		actcl = NULL;
	}

	if (actcl && (actcl->playernum >= MAX_PLAYERS || !g_Vars.players[actcl->playernum])) {
		// fojo: whoever opened it has no pawn on this machine (yet): the door
		// still moves, but nobody becomes the current player for it. Making
		// an empty seat current left g_Vars.currentplayer NULL under the
		// door's sound (psCalculatePan2) - a client crash a few seconds into
		// a Combat Simulator match with two people in it.
		actcl = NULL;
	}

	if (!prop || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!prop->door || prop->type != PROPTYPE_DOOR) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_DOOR: prop %u should be a door, but isn't", prop->syncid);
		return src->error;
	}

	const s32 prevplayernum = g_Vars.currentplayernum;
	if (actcl) {
		setCurrentPlayerNum(actcl->playernum);
	}

	// Client door-prediction reconcile: the local player may have already predicted
	// this door open (doorsCheckAutomatic runs locally now), so the host's keyframe
	// is ~RTT stale. Skip a confirming OPEN keyframe that would only rewind frac and
	// replay doorStartOpen's sound on a door we've already driven at least this far
	// open. Genuine changes (closing, or we're actually behind the host) still apply
	// because then frac < the wire value or the modes differ. Keep flags/hidden synced.
	if (g_NetMode == NETMODE_CLIENT
			&& (doormode == DOORMODE_OPENING || doormode == DOORMODE_WAITING)
			&& (prop->door->mode == DOORMODE_OPENING
				|| (prop->door->mode == DOORMODE_IDLE && prop->door->frac > 0.f))
			&& prop->door->frac >= frac) {
		prop->door->base.hidden = hidden;
		prop->door->base.flags = flags;
		// The door is locally open(ing) — its portal must be open. Re-assert it
		// (idempotent): an auto door cycling on the locally-ticked close timer
		// can have deactivated the portal out of step with the host, leaving an
		// open door rendering into a closed portal (room behind not drawn).
		doorActivatePortal(prop->door);
		if (actcl) {
			setCurrentPlayerNum(prevplayernum);
		}
		return src->error;
	}

	doorSetMode(prop->door, doormode);
	prop->door->base.hidden = hidden;
	prop->door->base.flags = flags;
	// Snap to the server's door position (doorTick integrates from frac, so
	// this is the single source of truth for where the door sits). Applied
	// after doorSetMode — doorStartOpen/Close inside it may touch frac.
	prop->door->frac = frac;

	// Portal reconcile: doorSetMode(OPENING) only runs doorStartOpen (the sole
	// portal-activation site) when the LOCAL mode was IDLE/WAITING. Auto doors
	// tick their open/close cycle on local timers that skew from the host's, so
	// an OPENING keyframe routinely lands while the local door is CLOSING (or
	// mid-transition) and the portal never re-activates — the door animates
	// open but the room behind it doesn't render. Assert the invariant
	// directly: a door that is moving or off its closed rest position has an
	// open portal. Deactivation stays with doorFinishClose (it owns the
	// shared-portal sibling check).
	if (g_NetMode == NETMODE_CLIENT
			&& (prop->door->frac > 0.f
				|| doormode == DOORMODE_OPENING || doormode == DOORMODE_WAITING)) {
		doorActivatePortal(prop->door);
	}

	if (actcl) {
		setCurrentPlayerNum(prevplayernum);
	}

	return src->error;
}

u32 netmsgSvcPropLiftWrite(struct netbuf *dst, struct prop *prop)
{
	if (!prop || !prop->syncid || prop->type != PROPTYPE_OBJ || !prop->obj || prop->obj->type != OBJTYPE_LIFT) {
		return dst->error;
	}

	struct liftobj *lift = (struct liftobj *)prop->obj;

	netbufWriteU8(dst, SVC_PROP_LIFT);
	netbufWritePropPtr(dst, prop);
	netbufWriteS8(dst, lift->levelcur);
	netbufWriteS8(dst, lift->levelaim);
	netbufWriteF32(dst, lift->accel);
	netbufWriteF32(dst, lift->speed);
	netbufWriteF32(dst, lift->dist);
	netbufWriteU32(dst, lift->base.flags);
	netbufWriteCoord(dst, &prop->pos);
	netbufWriteRooms(dst, prop->rooms, ARRAYCOUNT(prop->rooms));

	return dst->error;
}

u32 netmsgSvcPropLiftRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *prop = netbufReadPropPtr(src);
	const s8 levelcur = netbufReadS8(src);
	const s8 levelaim = netbufReadS8(src);
	const f32 accel = netbufReadF32(src);
	const f32 speed = netbufReadF32(src);
	const f32 dist = netbufReadF32(src);
	const u32 flags = netbufReadU32(src);
	struct coord pos; netbufReadCoord(src, &pos);
	RoomNum rooms[8]; netbufReadRooms(src, rooms, ARRAYCOUNT(rooms));

	if (!prop || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!prop->obj || prop->type != PROPTYPE_OBJ || prop->obj->type != OBJTYPE_LIFT) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_LIFT: prop %u should be a lift, but isn't", prop->syncid);
		return src->error;
	}

	struct liftobj *lift = (struct liftobj *)prop->obj;

	// levelcur/levelaim index lift->pads[4] and lift->doors[4] in liftTick
	// (propobj.c padUnpack(lift->pads[lift->levelcur]) and
	// doorIsClosed(lift->doors[lift->levelcur])), neither of which bounds-checks.
	// The prop TYPE was validated above but these indices never were.
	if (levelcur < 0 || levelcur >= (s32)ARRAYCOUNT(lift->pads)
			|| levelaim < 0 || levelaim >= (s32)ARRAYCOUNT(lift->pads)) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_PROP_LIFT: prop %u bad level cur=%d aim=%d",
				prop->syncid, (s32)levelcur, (s32)levelaim);
		return src->error;
	}

	lift->levelcur = levelcur;
	lift->levelaim = levelaim;
	lift->speed = speed;
	lift->dist = dist;
	lift->accel = accel;
	lift->base.flags = flags;

	prop->pos = pos;

	if (!propRoomsEqual(rooms, prop->rooms)) {
		if (prop->active) {
			propDeregisterRooms(prop);
		}
		roomsCopy(rooms, prop->rooms);
		if (prop->active) {
			propRegisterRooms(prop);
		}
	}

	return src->error;
}

u32 netmsgSvcPropFreeWrite(struct netbuf *dst, struct prop *prop)
{
	netbufWriteU8(dst, SVC_PROP_FREE);
	netbufWritePropPtr(dst, prop);
	return dst->error;
}

u32 netmsgSvcPropFreeRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *prop = netbufReadPropPtr(src);

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	// Remove the client's copy of a prop the host destroyed (detonated mine /
	// projectile, shot-out object). Use the engine's FULL teardown
	// (objFreePermanently == objFree with canregen=false) — the same path the host
	// runs — rather than a bare propFree. A partial free would leak/corrupt:
	// objFree also objDetach()es the prop from its parent chr (a stuck mine is the
	// chr's child — a bare free leaves a dangling child link), frees the
	// embedment/projectile, unregisters the proximity-mine proxy, frees the model,
	// deregisters rooms, delists and disables. Symmetric removal also keeps the
	// positional syncid pool consistent. Guard prop->active against a double-free.
	// DISPATCH BY prop->type, NOT by which union pointer is set: prop->chr and
	// prop->obj are the SAME storage (the union at prop+0x00), so "prop->obj"
	// is also non-NULL for a chr prop — feeding a chrdata into objFree reads
	// obj->prop at the wrong offset and tears down through a garbage pointer
	// (crashed every client in wallhitsFreeByProp on the first reaped co-op
	// corpse). Scope the obj branch to the types the write side actually sends
	// (prop.c propFree: WEAPON/OBJ, plus CHR for co-op corpses).
	if (prop && prop->type == PROPTYPE_CHR) {
		// Co-op NPC corpse the host reaped. Don't tear it down by hand — set the
		// engine's own delete flag and let the client's chrTick reap it through the
		// normal path (chr.c: CHRHFLAG_DELETING -> chrRemove + TICKOP_FREE ->
		// propFree), so the teardown (model, child weapons, room dereg, prop free,
		// reference clearing) matches the host exactly. The client's NPC AI is gated
		// off, so it would otherwise never set this flag and the corpse would linger.
		// Require a loaded model: chrRemove dereferences chr->model (modelFreeVertices),
		// so skip a not-yet-loaded shell rather than risk a NULL deref (it'll be
		// caught by the next reconcile pass if it really is a ghost).
		if (prop->chr && prop->active && prop->chr->model) {
			prop->chr->hidden |= CHRHFLAG_DELETING;
		}
	} else if (prop && prop->obj && prop->active
			&& (prop->type == PROPTYPE_WEAPON || prop->type == PROPTYPE_OBJ)) {
		netPropFreeSynced(prop, NETPROP_FREE_WIRE);
	}

	return src->error;
}

// Periodic reconciliation backstop. The host broadcasts the syncids of all the
// networked weapon/obj props it currently has; the client removes any weapon/obj
// synced prop NOT in that set — i.e. a ghost the host already freed but whose
// SVC_PROP_FREE the client missed (the screen-gated embedded-mine free path is
// the known offender). The reliable, ordered channel means that when the client
// processes this message it has already applied every spawn/free sent before it,
// so a client prop absent from the set is genuinely a ghost (no in-flight skew).
// Existence-only: it heals ghosts, not identity-mismap (that relies on the
// deterministic positional syncid pool, kept consistent by symmetric spawn/free).
//
// Coverage cap: props with syncid >= NET_RECONCILE_MAXSYNCID are neither listed
// nor reaped (consistent both ways, just uncovered). Was 4096, which a busy
// server's id counter blew past within minutes when every explosion/smoke
// allocation consumed an id — silently ending backstop coverage mid-session.
// The syncid diet (netPropAssignSyncId) fixed the burn rate; raising the cap to
// the full u16 range (8KB bitmap) makes the cliff unreachable in practice.
#define NET_RECONCILE_MAXSYNCID 65536

u32 netmsgSvcPropReconcileWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, SVC_PROP_RECONCILE);
	for (s32 i = 0; i < g_Vars.maxprops; i++) {
		struct prop *prop = &g_Vars.props[i];
		// The < MAXSYNCID guard keeps an over-cap id from truncating into the
		// u16 and aliasing some other prop's entry (over-cap props are simply
		// uncovered, both ways — unreachable post-diet anyway).
		if (prop->syncid && prop->syncid < NET_RECONCILE_MAXSYNCID && prop->obj
				&& (prop->type == PROPTYPE_WEAPON || prop->type == PROPTYPE_OBJ)) {
			netbufWriteU16(dst, (u16)prop->syncid);
		}
		// Co-op (proto 61): also list chr syncids, so a drop-in joiner's
		// fresh-loaded NPCs that the host killed AND freed before the join
		// (their SVC_PROP_FREE predates the connection) get reaped instead
		// of standing at their spawn points forever. Combat Sim is excluded
		// — sims/players are never freed mid-match, so the list would only
		// grow for nothing.
		else if (NET_COOP_GAME() && prop->syncid
				&& prop->syncid < NET_RECONCILE_MAXSYNCID
				&& prop->type == PROPTYPE_CHR && prop->chr) {
			netbufWriteU16(dst, (u16)prop->syncid);
		}
	}
	netbufWriteU16(dst, 0); // terminator (syncid 0 is never valid)
	return dst->error;
}

u32 netmsgSvcPropReconcileRead(struct netbuf *src, struct netclient *srccl)
{
	static u8 hostset[NET_RECONCILE_MAXSYNCID / 8];
	memset(hostset, 0, sizeof(hostset));

	// Drain the host's set into a bitmap (always consume the whole message).
	u16 sid;
	while ((sid = netbufReadU16(src)) != 0) {
		if (sid < NET_RECONCILE_MAXSYNCID) {
			hostset[sid >> 3] |= (u8)(1 << (sid & 7));
		}
	}

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	// Remove ghosts: weapon/obj synced props we hold that the host doesn't.
	for (s32 i = 0; i < g_Vars.maxprops; i++) {
		struct prop *prop = &g_Vars.props[i];
		if (!prop->syncid || prop->syncid >= NET_RECONCILE_MAXSYNCID
				|| (hostset[prop->syncid >> 3] & (1 << (prop->syncid & 7))) != 0) {
			continue;
		}
		if (prop->obj
				&& (prop->type == PROPTYPE_WEAPON || prop->type == PROPTYPE_OBJ)) {
			// Use the engine's full teardown (objDetach/embedment/model/rooms/free),
			// same as SVC_PROP_FREE — a ghost may be a child of a chr (stuck mine).
			netPropFreeSynced(prop, NETPROP_FREE_RECONCILE);
		} else if (NET_COOP_GAME() && prop->type == PROPTYPE_CHR) {
			// Co-op chr ghost (proto 61): an NPC the host freed before we
			// joined. Reap through the engine's own delete flag, exactly like
			// the SVC_PROP_FREE chr path — chrRemove dereferences chr->model,
			// so a not-yet-loaded shell is left for the next pass.
			if (prop->chr && prop->active && prop->chr->model) {
				prop->chr->hidden |= CHRHFLAG_DELETING;
			}
		}
	}

	return src->error;
}

// Global sim timescale: slow motion / combat boost halve the per-tick sim step
// (decided in lvTick on the server, applied in detPinTimestep on both ends).
// The engaged flag must be mirrored so server and client advance the same sim
// time per 60Hz tick; the boost-timer fields keep the client's boost HUD meter
// and activation transition visuals in sync (cosmetic — the client's local
// speedpill state doesn't drive its tick rate, the wire flag does).
u32 netmsgSvcTimescaleWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, SVC_TIMESCALE);
	netbufWriteU8(dst, g_LvSlomoEngaged ? 1 : 0);
	netbufWriteU8(dst, g_Vars.speedpillwant ? 1 : 0);
	netbufWriteU32(dst, (u32)g_Vars.speedpilltime);
	return dst->error;
}

u32 netmsgSvcTimescaleRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 engaged = netbufReadU8(src);
	const u8 want = netbufReadU8(src);
	const s32 time = (s32)netbufReadU32(src);

	if (src->error) {
		return src->error;
	}

	if (g_NetMode == NETMODE_CLIENT) {
		g_LvSlomoEngaged = engaged ? true : false;
		g_Vars.speedpillwant = want ? true : false;
		g_Vars.speedpilltime = time;
	}

	return src->error;
}

// Co-op drop-in seat/release broadcast (proto 61). Seat: clientid claims
// player slot `playernum` — every machine binds the netclient to the
// pre-allocated pawn and wakes it (netCoopSeatClient); the host's
// playerStartNewLife + force-snap deliver the spawn. Release (clientid ==
// NET_NULL_CLIENT): the slot parks dormant again, reserved server-side under
// the leaver's name for reclaim. This message is also how OTHER clients learn
// a mid-mission joiner exists at all (no lobby-state broadcasts in-game).
u32 netmsgSvcCoopClaimWrite(struct netbuf *dst, u8 clientid, u8 playernum, const char *name, u8 bodybit)
{
	netbufWriteU8(dst, SVC_COOP_CLAIM);
	netbufWriteU8(dst, clientid);
	netbufWriteU8(dst, playernum);
	netbufWriteStr(dst, name ? name : "");
	netbufWriteU8(dst, bodybit);
	return dst->error;
}

u32 netmsgSvcCoopClaimRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 clientid = netbufReadU8(src);
	const u8 playernum = netbufReadU8(src);
	char *name = netbufReadStr(src);
	const u8 bodybit = netbufReadU8(src);

	if (src->error || !name) {
		return 1;
	}

	if (g_NetMode != NETMODE_CLIENT || g_Vars.coopplayernum < 0 || g_MissionConfig.isteam) {
		return 0; // server is authoritative; ignore in the wrong mode
	}

	if (playernum >= PLAYERCOUNT()) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_COOP_CLAIM for bad slot %u", playernum);
		return 0;
	}

	if (clientid == NET_NULL_CLIENT) {
		// Release: the leaver's pawn parks dormant (held for reclaim).
		netCoopDormantSlot(playernum);
		sysLogPrintf(LOG_CHAT, "%s left the mission (slot %u held for rejoin)", name, playernum);
		return 0;
	}

	struct netclient *ncl = netResolveWireClient(clientid);
	if (!ncl) {
		return 0;
	}

	// A claim can introduce a client this machine has never seen (it joined
	// mid-mission); the id assignment + GAME promotion happen here.
	ncl->id = clientid;
	netCoopSeatClient(ncl, playernum, name, bodybit);

	if (ncl == g_NetLocalClient) {
		sysLogPrintf(LOG_CHAT, "Seated in the mission - good luck");
	}

	return 0;
}

u32 netmsgSvcChrDamageWrite(struct netbuf *dst, struct chrdata *chr, f32 damage, struct coord *vector, struct gset *gset,
		struct prop *aprop, s32 hitpart, bool damageshield, struct prop *prop2, s32 side, s16 *arg11, bool explosion, struct coord *explosionpos)
{
	const u8 flags = damageshield | (explosion << 1) | ((gset != NULL) << 2) |
		((aprop != NULL) << 3) | ((prop2 != NULL) << 4) | ((arg11 != NULL) << 5) | ((explosionpos != NULL) << 6);

	netbufWriteU8(dst, SVC_CHR_DAMAGE);
	netbufWriteU8(dst, flags);
	netbufWritePropPtr(dst, chr->prop);
	netbufWriteF32(dst, damage);
	netbufWriteCoord(dst, vector);
	netbufWriteS16(dst, hitpart);
	netbufWriteS16(dst, side);
	if (gset) {
		netbufWriteGset(dst, gset);
	}
	if (aprop) {
		netbufWritePropPtr(dst, aprop);
	}
	if (prop2) {
		netbufWritePropPtr(dst, prop2);
	}
	if (arg11) {
		netbufWriteS16(dst, arg11[0]);
		netbufWriteS16(dst, arg11[1]);
		netbufWriteS16(dst, arg11[2]);
	}
	if (explosionpos) {
		netbufWriteCoord(dst, explosionpos);
	}

	return dst->error;
}

u32 netmsgSvcChrDamageRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 flags = netbufReadU8(src);
	struct prop *chrprop = netbufReadPropPtr(src);
	const f32 damage = netbufReadF32(src);
	struct coord vector; netbufReadCoord(src, &vector);
	const s16 hitpart = netbufReadS16(src);
	const s16 side = netbufReadS16(src);

	struct gset gsetvalue;
	struct gset *gset = NULL;
	if (flags & (1 << 2)) {
		netbufReadGset(src, &gsetvalue);
		gset = &gsetvalue;
	}

	struct prop *aprop = (flags & (1 << 3)) ? netbufReadPropPtr(src) : NULL;
	struct prop *prop2 = (flags & (1 << 4)) ? netbufReadPropPtr(src) : NULL;

	s16 arg11[3], *arg11ptr = NULL;
	if (flags & (1 << 5)) {
		arg11[0] = netbufReadS16(src);
		arg11[1] = netbufReadS16(src);
		arg11[2] = netbufReadS16(src);
		arg11ptr = arg11;
	}

	struct coord explosionpos, *explosionposptr = NULL;
	if (flags & (1 << 6)) {
		netbufReadCoord(src, &explosionpos);
		explosionposptr = &explosionpos;
	}

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!chrprop || !chrprop->chr) {
		return src->error;
	}

	const bool damageshield = (flags & (1 << 0)) != 0;
	const bool explosion = (flags & (1 << 1)) != 0;

	const s32 prevplayernum = g_Vars.currentplayernum;
	if (chrprop->type == PROPTYPE_PLAYER) {
		setCurrentPlayerNum(playermgrGetPlayerNumByProp(chrprop));
	}

	chrDamage(chrprop->chr, damage, &vector, gset, aprop, hitpart, damageshield, prop2, NULL, NULL, side, arg11ptr, explosion, explosionposptr);

	// If this hit killed a firing sim, clear any active muzzle flash on its held
	// weapons: the server's SVC_CHR_FIRE 'off' (sent from chrTickShoot) may never
	// arrive because a dead chr stops ticking its shoot logic, leaving the flash
	// stuck on the corpse. Clear both hands on the client to be safe.
	if (chrIsDead(chrprop->chr)) {
		for (s32 h = 0; h < 2; ++h) {
			struct prop *wp = chrGetHeldProp(chrprop->chr, h);
			if (wp && wp->obj) {
				weaponSetGunfireVisible(wp, false, chrprop->rooms[0]);
			}
		}
	}

	if (chrprop->type == PROPTYPE_PLAYER) {
		setCurrentPlayerNum(prevplayernum);
	}

	return src->error;
}

u32 netmsgSvcChrDisarmWrite(struct netbuf *dst, struct chrdata *chr, struct prop *aprop, u8 weaponnum, f32 wpndamage, struct coord *wpnpos)
{
	netbufWriteU8(dst, SVC_CHR_DISARM);
	netbufWritePropPtr(dst, chr->prop);
	netbufWritePropPtr(dst, aprop);
	netbufWriteU8(dst, weaponnum);
	netbufWriteF32(dst, wpndamage);
	if (wpndamage > 0.f && wpnpos) {
		netbufWriteCoord(dst, wpnpos);
	}
	return dst->error;
}

u32 netmsgSvcChrDisarmRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *chrprop = netbufReadPropPtr(src);
	struct prop *aprop = netbufReadPropPtr(src);
	const u8 weaponnum = netbufReadU8(src);
	const f32 weapondmg = netbufReadF32(src);
	struct coord pos = { 0.f, 0.f, 0.f };

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!chrprop || !chrprop->chr) {
		return 1;
	}

	// prop->chr / ->obj / ->door alias one union slot, so `chrprop->chr != NULL`
	// is true for ANY prop — a recycled or forged syncid can resolve to a weapon
	// or obj here. Excluding PROPTYPE_CHR alone let those through into the
	// player-disarm path below, which then runs playermgrGetPlayerNumByProp on a
	// non-player and gets -1. Require the type this path actually handles.
	// (This mirrors the type-gate netmsgSvcPropPickupRead already carries.)
	if (chrprop->type != PROPTYPE_PLAYER) {
		return src->error;
	}

	struct chrdata *chr = chrprop->chr;

	if (weapondmg > 0.f) {
		// someone shot a grenade the chr is holding, explode that shit
		netbufReadCoord(src, &pos);
		struct weaponobj *weapon = NULL;
		if (chr->weapons_held[0] && chr->weapons_held[0]->weapon) {
			weapon = chr->weapons_held[0]->weapon;
		} else if (chr->weapons_held[1] && chr->weapons_held[1]->weapon) {
			weapon = chr->weapons_held[1]->weapon;
		} else {
			sysLogPrintf(LOG_WARNING, "NET: trying to explode chr %u's gun, but there's no gun", chrprop->syncid);
			return src->error;
		}
		objSetDropped(chrprop, DROPTYPE_DEFAULT);
		chr->hidden |= CHRHFLAG_DROPPINGITEM;
		objDamage(&weapon->base, -weapondmg, &pos, weaponnum, g_Vars.currentplayernum);
		return src->error;
	}

	// playermgrGetPlayerNumByProp returns -1 when the prop isn't a seated local
	// player; setCurrentPlayerNum(-1) would set g_Vars.currentplayer from
	// g_Vars.players[-1] and every write through `player` below would go through
	// that garbage pointer. netFbwEngage guards the same call the same way.
	const s32 disarmplayernum = playermgrGetPlayerNumByProp(chrprop);

	if (disarmplayernum < 0) {
		return src->error;
	}

	const s32 prevplayernum = g_Vars.currentplayernum;
	setCurrentPlayerNum(disarmplayernum);

	struct player *player = g_Vars.currentplayer;

	if (!player) {
		setCurrentPlayerNum(prevplayernum);
		return src->error;
	}

	if (weaponHasFlag(weaponnum, WEAPONFLAG_UNDROPPABLE) || weaponnum > WEAPON_RCP45 || weaponnum <= WEAPON_UNARMED) {
		setCurrentPlayerNum(prevplayernum);
		return src->error;
	}

	if (weaponnum == WEAPON_RCP120) {
		player->devicesactive &= ~DEVICE_CLOAKRCP120;
	}

	if (weaponnum == WEAPON_CLOAKINGDEVICE) {
		player->devicesactive &= ~DEVICE_CLOAKDEVICE;
	}

	weaponDeleteFromChr(chr, HAND_RIGHT);
	weaponDeleteFromChr(chr, HAND_LEFT);

	invRemoveItemByNum(weaponnum);

	player->hands[1].state = HANDSTATE_IDLE;
	player->hands[1].ejectstate = EJECTSTATE_INIT;
	player->hands[1].ejecttype = EJECTTYPE_GUN;
	player->hands[0].ejectstate = EJECTSTATE_INIT;
	player->hands[0].ejecttype = EJECTTYPE_GUN;
	player->hands[0].state = HANDSTATE_IDLE;

	if (player->visionmode == VISIONMODE_SLAYERROCKET) {
		struct weaponobj *rocket = g_Vars.currentplayer->slayerrocket;
		if (rocket && rocket->base.prop) {
			rocket->timer240 = 0;
		}
		player->visionmode = VISIONMODE_NORMAL;
	}

	bgunEquipWeapon2(HAND_RIGHT, WEAPON_UNARMED);
	bgunEquipWeapon2(HAND_LEFT, WEAPON_NONE);

	setCurrentPlayerNum(prevplayernum);

	return src->error;
}

// Sim chr fired its weapon. The client doesn't run sim AI (chrTick is gated in
// prop.c) so it never plays the local shoot sound or muzzle-flash. The server
// emits one of these on every sim shot so clients can play a positional sound
// and flag the chr as gunfire-visible for the matching held weapon prop.
u32 netmsgSvcChrFireWrite(struct netbuf *dst, struct chrdata *chr, u8 handnum, u16 soundnum)
{
	if (!chr || !chr->prop || !chr->prop->syncid) {
		return dst->error;
	}
	netbufWriteU8(dst, SVC_CHR_FIRE);
	netbufWritePropPtr(dst, chr->prop);
	netbufWriteU8(dst, handnum);
	netbufWriteU16(dst, soundnum);
	return dst->error;
}

u32 netmsgSvcChrFireRead(struct netbuf *src, struct netclient *srccl)
{
	struct prop *chrprop = netbufReadPropPtr(src);
	const u8 handnum = netbufReadU8(src);
	const u16 soundnum = netbufReadU16(src);

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	if (!chrprop || !chrprop->chr) {
		return src->error;
	}

	// Positional shoot sound at the chr's current world position. Using
	// PSTYPE_CHRSHOOT so the channel manager evicts the chr's prior shoot
	// channel when they fire again, matching server-side behavior.
	if (soundnum) {
		psCreate(NULL, chrprop, soundnum, -1, -1, PSFLAG_0400, PSFLAG2_PRINTABLE, PSTYPE_CHRSHOOT,
			NULL, -1.f, NULL, -1, -1.f, -1.f, -1.f);
	}

	// Brief muzzle-flash hint: enable gunfire-visible on the chr's currently
	// held weapon for this hand. The state will be reset on the next fire
	// event or when the chr stops firing on the server (sent as soundnum=0).
	// Guard handnum (untrusted u8 from wire) against the chr->weapons_held[3]
	// bound before calling chrGetHeldProp, and check weaponprop->obj since
	// weaponSetGunfireVisible derefs it without its own null guard.
	if (handnum < 2) {
		struct prop *weaponprop = chrGetHeldProp(chrprop->chr, handnum);
		if (weaponprop && weaponprop->obj) {
			weaponSetGunfireVisible(weaponprop, soundnum != 0, chrprop->rooms[0]);
		}
	}

	return src->error;
}

// Kill feed entry. The server ships shooter + victim names from its
// g_MpAllChrConfigPtrs lookups directly, avoiding any client-vs-server
// mp-chr index mapping drift (netPlayersAllocate swaps the local client to
// slot 0 on the client, while the server keeps the original slot numbering).
// Two strings on the wire so the client renderer can colour each side
// independently (shooter green, victim red). An empty shooter string means
// the victim died alone (suicide / environment). Reliable channel so kills
// can't get dropped under packet loss.
u32 netmsgSvcKillWrite(struct netbuf *dst, const char *shooter, const char *victim, u8 shooter_team, u8 victim_team)
{
	netbufWriteU8(dst, SVC_KILL);
	netbufWriteStr(dst, shooter ? shooter : "");
	netbufWriteStr(dst, victim ? victim : "");
	// Team bytes let the receiver render names in team colours via
	// g_TeamColours. 0xff = "unknown team" (env death, no shooter, etc.) —
	// receiver falls back to the generic green/red palette in that case.
	netbufWriteU8(dst, shooter_team);
	netbufWriteU8(dst, victim_team);
	return dst->error;
}

u32 netmsgSvcKillRead(struct netbuf *src, struct netclient *srccl)
{
	const char *shooter = netbufReadStr(src);
	const char *victim = netbufReadStr(src);
	const u8 shooter_team = netbufReadU8(src);
	const u8 victim_team = netbufReadU8(src);
	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}
	if (victim && victim[0]) {
		netKillFeedAdd(shooter, victim, shooter_team, victim_team);
		// Killcam: latch the killer if the local pawn was the victim. The names
		// resolve to chrs via g_MpAllChrConfigPtrs (cross-machine stable), the
		// reliable trigger (chr->lastattacker isn't set on the victim's client).
		netKillcamNoteKill(netKillcamFindChrByName(shooter), netKillcamFindChrByName(victim));
	}
	return src->error;
}

// Server-authoritative scoreboard update. The host owns the kill/death
// counters in g_MpAllChrConfigPtrs (g_PlayerConfigsArray for human slots,
// g_BotConfigsArray for sims). Clients used to compute their own from the
// chrDamage relay, which drifted under packet loss / timing skew because
// each mpstats increment ran independently on each side. Now the server
// gates the writes (see mpstatsRecordDeath ifdef) and ships authoritative
// deltas via this message — typically just the attacker and victim entries
// per kill, but the writer accepts a list so we can do bulk syncs on
// stage start / late-join in the future.
// Helper: find the netclient ID whose server-side playernum equals `slot`.
// Returns -1 if no netclient claims that slot. On the server side cl->playernum
// is sequentially assigned == cl->id, but we look it up properly so this works
// even if the assignment changes in the future.
static s32 netScoreNetIdForSlot(s32 slot)
{
	for (s32 i = 0; i < g_NetMaxClients; ++i) {
		const struct netclient *cl = &g_NetClients[i];
		if (cl->state >= CLSTATE_GAME && cl->playernum == slot) {
			return (s32)cl->id;
		}
	}
	return -1;
}

// Canonical wire key for a LOCAL packed mpchr index (g_MpAllChrPtrs position):
//   human -> netclient id            (0 .. MAX_PLAYERS-1)
//   bot   -> MAX_PLAYERS + ordinal   (MAX_PLAYERS .. MAX_MPCHRS-1)
//   none  -> 0xff
//
// IMPORTANT: bots are PACKED right after the human players in g_MpAllChrPtrs
// (g_MpNumChrs counts up through players THEN bots), so a bot's packed index is
// typically < MAX_PLAYERS and collides with the human netid range. The old
// "idx < MAX_PLAYERS ? netid : raw-idx" scheme therefore mis-keyed every bot to
// 0xff (the human lookup found no client), and the reader dropped it — sim scores
// / lives / progress never synced. Keying a bot by MAX_PLAYERS + its ordinal
// (position after the human players) is collision-free AND wire-stable: bots are
// allocated deterministically and are never slot-swapped, and g_MpNumChrs/g_BotCount
// match on every machine, so the same logical bot maps to the same key everywhere.
// The HUMAN path is unchanged (still the netclient id), so player scoring is
// byte-identical to before — only bots are newly correct.
static u8 netMpchrToWireKey(s32 idx)
{
	if (idx < 0 || idx >= MAX_MPCHRS || !g_MpAllChrConfigPtrs[idx]) {
		return 0xff;
	}
	const s32 cl_id = netScoreNetIdForSlot(idx);
	if (cl_id >= 0 && cl_id < MAX_PLAYERS) {
		return (u8)cl_id; // human
	}
	// Bot: ordinal after the human players.
	const s32 numplayers = g_MpNumChrs - g_BotCount;
	const s32 ordinal = idx - numplayers;
	if (ordinal >= 0 && (MAX_PLAYERS + ordinal) < MAX_MPCHRS) {
		return (u8)(MAX_PLAYERS + ordinal);
	}
	return 0xff;
}

static s32 netMpchrFromWireKey(u8 key)
{
	if (key == 0xff) {
		return -1;
	}
	if (key < MAX_PLAYERS) {
		const struct netclient *cl = &g_NetClients[key];
		if (cl->state >= CLSTATE_GAME && cl->playernum >= 0 && cl->playernum < MAX_MPCHRS) {
			return cl->playernum; // human -> local slot
		}
		return -1;
	}
	// Bot ordinal -> local packed index.
	const s32 numplayers = g_MpNumChrs - g_BotCount;
	const s32 idx = numplayers + (key - MAX_PLAYERS);
	return (idx >= 0 && idx < g_MpNumChrs) ? idx : -1;
}

u32 netmsgSvcScoreWrite(struct netbuf *dst, const s32 *mpchrindexes, s32 count)
{
	// Wire schema: each entry's idx and the per-entry killcounts[0..MAX_PLAYERS-1]
	// are addressed by NETCLIENT ID for human slots, not by server-side mpchr
	// index. That decouples the wire format from netPlayersAllocate's local-only
	// slot swap (see comment near the swap in net.c): on a client the same
	// netclient may live at a different g_Vars.players[] slot than on the
	// server, so a raw mpchr index would land on the wrong row of the local
	// scoreboard. Bot slots (mpchr index >= MAX_PLAYERS) are deterministic on
	// both sides via shared RNG + setup, so those keep their direct mpchr index.
	if (count <= 0 || !mpchrindexes) {
		return dst->error;
	}
	if (count > MAX_MPCHRS) {
		count = MAX_MPCHRS;
	}
	netbufWriteU8(dst, SVC_SCORE);
	netbufWriteU8(dst, (u8)count);
	for (s32 i = 0; i < count; ++i) {
		const s32 idx = mpchrindexes[i];
		if (idx < 0 || idx >= MAX_MPCHRS || !g_MpAllChrConfigPtrs[idx]) {
			// write a sentinel so the reader can skip — keep the message
			// alignment regardless of which slots are populated.
			netbufWriteU8(dst, 0xff);
			netbufWriteS16(dst, 0);
			netbufWriteS16(dst, 0);
			netbufWriteS8(dst, 0);
			netbufWriteS32(dst, 0);
			for (s32 k = 0; k < MAX_MPCHRS; ++k) {
				netbufWriteS16(dst, 0);
			}
			continue;
		}
		const struct mpchrconfig *mpchr = g_MpAllChrConfigPtrs[idx];
		// Entry key: human -> netclient id, bot -> MAX_PLAYERS + ordinal (see
		// netMpchrToWireKey — bots are packed below MAX_PLAYERS so the old
		// idx<MAX_PLAYERS test dropped them).
		netbufWriteU8(dst, netMpchrToWireKey(idx));
		netbufWriteS16(dst, mpchr->numdeaths);
		netbufWriteS16(dst, mpchr->numpoints);
		netbufWriteS8(dst, mpchr->placement);
		netbufWriteS32(dst, mpchr->rankablescore);
		// Killcounts, one slot per combatant keyed the same wire-stable way:
		// wire_kc[netMpchrToWireKey(victim)] = kills against that victim. Both
		// sides recompute the key from their own local index, so it round-trips.
		// NOTE: netMpchrToWireKey takes a PACKED g_MpAllChrConfigPtrs index, but
		// mpchr->killcounts[] is indexed by SLOT (players 0..MAX_PLAYERS-1, bots
		// MAX_PLAYERS+; the index func0f18d074 returns and MPCHR/
		// scenarioCalculatePlayerScore consume). For humans packed==slot, but a
		// bot's packed index != its slot, so the killcounts column must be read
		// via func0f18d074(v), not killcounts[v] (the latter dropped every
		// human-vs-bot kill from the wire — team scores then read 0).
		s16 wire_kc[MAX_MPCHRS];
		for (s32 k = 0; k < MAX_MPCHRS; ++k) {
			wire_kc[k] = 0;
		}
		for (s32 v = 0; v < MAX_MPCHRS; ++v) {
			const u8 key = netMpchrToWireKey(v);
			const s32 slot = func0f18d074(v);
			if (key != 0xff && slot >= 0 && slot < MAX_MPCHRS) {
				wire_kc[key] = mpchr->killcounts[slot];
			}
		}
		for (s32 k = 0; k < MAX_MPCHRS; ++k) {
			netbufWriteS16(dst, wire_kc[k]);
		}
	}
	return dst->error;
}

u32 netmsgSvcScoreRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 count = netbufReadU8(src);
	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}
	if (count > MAX_MPCHRS) {
		// Malformed — bail rather than overrun the wire.
		return 1;
	}
	for (s32 i = 0; i < count; ++i) {
		const u8 wireidx = netbufReadU8(src);
		const s16 numdeaths = netbufReadS16(src);
		const s16 numpoints = netbufReadS16(src);
		const s8 placement = netbufReadS8(src);
		const s32 rankablescore = netbufReadS32(src);
		// Killcounts arrive with positions 0..MAX_PLAYERS-1 indexed by
		// netclient ID, MAX_PLAYERS..MAX_MPCHRS-1 indexed by mpchr index
		// (bots). Translate the human slice to LOCAL mpchr slots before
		// applying — see SvcScoreWrite for the rationale.
		s16 wire_killcounts[MAX_MPCHRS];
		for (s32 k = 0; k < MAX_MPCHRS; ++k) {
			wire_killcounts[k] = netbufReadS16(src);
		}
		if (src->error) {
			return src->error;
		}
		// 0xff sentinel = server skipped this entry.
		if (wireidx == 0xff) {
			continue;
		}
		// Resolve the entry key back to a LOCAL packed mpchr index (human ->
		// netclient's local slot; bot -> ordinal after the players).
		const s32 local_idx = netMpchrFromWireKey(wireidx);
		if (local_idx < 0 || local_idx >= MAX_MPCHRS || !g_MpAllChrConfigPtrs[local_idx]) {
			continue;
		}
		struct mpchrconfig *mpchr = g_MpAllChrConfigPtrs[local_idx];
		mpchr->numdeaths = numdeaths;
		mpchr->numpoints = numpoints;
		mpchr->placement = placement;
		mpchr->rankablescore = rankablescore;
		// Map wire killcounts back to local mpchr index: for each local victim v
		// (PACKED), its value lives at wire position netMpchrToWireKey(v) and must
		// be stored at the SLOT column func0f18d074(v) — killcounts[] is
		// slot-indexed, not packed (see SvcScoreWrite). Using killcounts[v]
		// scattered every bot's column to the wrong slot, so team scores summed
		// to 0 even though the entries themselves arrived.
		for (s32 v = 0; v < MAX_MPCHRS; ++v) {
			const u8 key = netMpchrToWireKey(v);
			const s32 slot = func0f18d074(v);
			if (key != 0xff && slot >= 0 && slot < MAX_MPCHRS) {
				mpchr->killcounts[slot] = wire_killcounts[key];
			}
		}
	}
	return src->error;
}

// SVC_KOH_STATE: server broadcasts the authoritative King of the Hill state so
// clients track the same hill position, occupying team, and timer. Sent on
// every hill change and periodically as a keep-alive. The color-tween fracs
// are NOT sent — clients derive them locally from occupiedteam, which is
// enough for them to converge on the right room tint.
u32 netmsgSvcKohStateWrite(struct netbuf *dst)
{
	const struct scenariodata_koh *koh = &g_ScenarioData.koh;
	netbufWriteU8(dst, SVC_KOH_STATE);
	netbufWriteS16(dst, koh->hillindex);
	netbufWriteS16(dst, koh->hillrooms[0]);
	netbufWriteS16(dst, koh->hillrooms[1]);
	netbufWriteCoord(dst, &koh->hillpos);
	netbufWriteU8(dst, koh->movehill ? 1 : 0);
	netbufWriteS16(dst, koh->occupiedteam);
	netbufWriteS16(dst, koh->elapsed240);
	return dst->error;
}

u32 netmsgSvcKohStateRead(struct netbuf *src, struct netclient *srccl)
{
	const s16 hillindex  = netbufReadS16(src);
	const s16 hillroom0  = netbufReadS16(src);
	const s16 hillroom1  = netbufReadS16(src);
	struct coord hillpos;
	netbufReadCoord(src, &hillpos);
	const u8 movehill      = netbufReadU8(src);
	const s16 occupiedteam = netbufReadS16(src);
	const s16 elapsed240   = netbufReadS16(src);

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}
	if (g_MpSetup.scenario != MPSCENARIO_KINGOFTHEHILL) {
		return 0;
	}

	struct scenariodata_koh *koh = &g_ScenarioData.koh;

	// Only touch room lighting when the hill position actually changes.
	// During a movehill transition the light ops are handled by kohTick's
	// color-fade path; we only apply HIGHLIGHT when the new hill lands.
	const s16 old_room = koh->hillrooms[0];
	const bool room_changed = (hillroom0 != old_room);

	koh->hillindex    = hillindex;
	koh->hillrooms[0] = hillroom0;
	koh->hillrooms[1] = hillroom1;
	koh->hillpos      = hillpos;
	koh->movehill     = movehill;
	koh->occupiedteam = occupiedteam;
	koh->elapsed240   = elapsed240;

	if (!movehill && room_changed) {
		// Old room reverts to natural; new room highlighted.
		if (old_room >= 0) {
			roomSetLightOp(old_room, LIGHTOP_NONE, 0, 0, 0);
		}
		if (hillroom0 >= 0) {
			roomSetLightOp(hillroom0, LIGHTOP_HIGHLIGHT, 0, 0, 0);
		}
	}

	return src->error;
}

// SVC_PAINT_STATE: "Graffiti" — the server broadcasts the full set of rooms
// it currently owns and which team owns each. Rooms are only ever (re)painted, so
// a room absent from the list is simply unpainted; applying the present entries
// idempotently is enough (no removals to replay). Sent on change and as a 1s
// keep-alive, so a dropped packet or a mid-match joiner heals within a second.
u32 netmsgSvcPaintStateWrite(struct netbuf *dst)
{
#if 0 // fojo: Kai scenario (Paint) not ported - stubbed, see d-net-cut-list
	s32 roomcount = 0;
	const u8 *owner = paintGetRoomOwner(&roomcount);
	u16 count = 0;
	s32 i;

	netbufWriteU8(dst, SVC_PAINT_STATE);

	if (owner) {
		for (i = 1; i < roomcount; i++) {
			if (owner[i] != 0) {
				count++;
			}
		}
	}

	netbufWriteU16(dst, count);

	if (owner) {
		for (i = 1; i < roomcount; i++) {
			if (owner[i] != 0) {
				netbufWriteU16(dst, (u16)i);
				netbufWriteU8(dst, owner[i]);
			}
		}
	}

	return dst->error;
#else
	(void)dst;
	return 0;
#endif
}

u32 netmsgSvcPaintStateRead(struct netbuf *src, struct netclient *srccl)
{
#if 0 // fojo: Kai scenario (Paint) not ported - stubbed, see d-net-cut-list
	const u16 count = netbufReadU16(src);
	u16 i;

	for (i = 0; i < count; i++) {
		const u16 roomnum = netbufReadU16(src);
		const u8 owner = netbufReadU8(src);

		if (src->error) {
			break;
		}

		if (srccl->state >= CLSTATE_GAME && g_MpSetup.scenario == MPSCENARIO_PAINTROOM
				&& owner <= MAX_TEAMS) {
			// paintSetRoomOwner sanitizes the room number and applies the
			// highlight; on a client it never raises the broadcast flag.
			paintSetRoomOwner(roomnum, owner);
		}
	}

	return src->error;
#else
	(void)src;
	return 0;
#endif
}

// SVC_ZONES_STATE: "Zones" — the full zone-owner list (indices are stable on
// both sides: the zones derive deterministically from the stage's hillpads),
// the accumulated team scores, and the score-cycle countdown. Sent on change
// (zone flip / cycle award) and as a 1s keep-alive, so dropped packets and
// mid-match joiners heal within a second.
#define NET_ZONES_MAXZONES 9 // ARRAYCOUNT(scenariodata_zones.hillpads)

u32 netmsgSvcZonesStateWrite(struct netbuf *dst)
{
#if 0 // fojo: Kai scenario (Zones) not ported - stubbed, see d-net-cut-list
	struct scenariodata_zones *zones = zonesGetData();
	u8 count = (u8)zones->hillcount;
	s32 i;

	if (count > NET_ZONES_MAXZONES) {
		count = NET_ZONES_MAXZONES;
	}

	netbufWriteU8(dst, SVC_ZONES_STATE);
	netbufWriteU8(dst, count);

	for (i = 0; i < count; i++) {
		netbufWriteU8(dst, zones->owners[i]);
	}

	for (i = 0; i < MAX_TEAMS; i++) {
		s32 score = zones->teamscores[i];
		netbufWriteU16(dst, (u16)(score < 0 ? 0 : (score > 0xffff ? 0xffff : score)));
	}

	// cycle remaining in lvupdate240 units; max 60s * 240 = 14400, fits u16
	netbufWriteU16(dst, (u16)(zones->cycle240 < 0 ? 0 : zones->cycle240));

	return dst->error;
#else
	(void)dst;
	return 0;
#endif
}

u32 netmsgSvcZonesStateRead(struct netbuf *src, struct netclient *srccl)
{
#if 0 // fojo: Kai scenario (Zones) not ported - stubbed, see d-net-cut-list
	u8 owners[NET_ZONES_MAXZONES];
	s32 teamscores[MAX_TEAMS];
	const u8 count = netbufReadU8(src);
	s32 i;

	if (count > NET_ZONES_MAXZONES) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_ZONES_STATE bad zone count %u", count);
		return 1;
	}

	for (i = 0; i < count; i++) {
		owners[i] = netbufReadU8(src);
	}

	for (i = 0; i < MAX_TEAMS; i++) {
		teamscores[i] = netbufReadU16(src);
	}

	const u16 cycle240 = netbufReadU16(src);

	if (src->error) {
		return src->error;
	}

	if (srccl->state >= CLSTATE_GAME && g_MpSetup.scenario == MPSCENARIO_ZONES) {
		// zonesApplyWireState applies owners via the shared setter (re-tints
		// rooms, never raises the broadcast flag on a client), overwrites the
		// team scores and resyncs the countdown.
		zonesApplyWireState(owners, count, teamscores, cycle240);
	}

	return src->error;
#else
	(void)src;
	return 0;
#endif
}

// SVC_ELIM_STATE: "Elimination" — authoritative per-combatant lives, per-team
// shared pools and the eliminated set. Fixed-size payload (MAX_MPCHRS +
// MAX_TEAMS are wire constants). Sent on change (a spent life / an
// elimination) and as a 1s keep-alive.
// Per-combatant wire array translation, shared by SVC_ELIM_STATE and
// SVC_RACE_STATE. Raw g_MpAllChrPtrs/g_Vars.players slots are LOCAL-only:
// netPlayersAllocate swaps the local player into slot 0 on every machine
// (see the swap comment in net.c), so a per-index array written in server
// order lands on the wrong players client-side — the classic symptom is
// every client seeing the HOST's state as its own. The SVC_SCORE convention
// fixes it: human slots (< MAX_PLAYERS) ride the wire keyed by NETCLIENT ID
// (wire-stable), bot slots (>= MAX_PLAYERS) by mpchr index (deterministic on
// both sides). Unmapped positions carry 0.
static void netChrArrayToWire(u8 *wire, const u8 *local)
{
	s32 i;

	for (i = 0; i < MAX_MPCHRS; i++) {
		wire[i] = 0;
	}

	// Place each LOCAL combatant's value at its wire-stable key slot (human ->
	// netid, bot -> MAX_PLAYERS + ordinal). See netMpchrToWireKey: this fixes the
	// old test that dropped packed-below-MAX_PLAYERS bots.
	for (i = 0; i < MAX_MPCHRS; i++) {
		const u8 key = netMpchrToWireKey(i);
		if (key != 0xff) {
			wire[key] = local[i];
		}
	}
}

static void netChrArrayFromWire(u8 *local, const u8 *wire)
{
	s32 i;

	for (i = 0; i < MAX_MPCHRS; i++) {
		local[i] = 0;
	}

	// Symmetric inverse: each local combatant reads back from its own wire key.
	for (i = 0; i < MAX_MPCHRS; i++) {
		const u8 key = netMpchrToWireKey(i);
		if (key != 0xff) {
			local[i] = wire[key];
		}
	}
}

u32 netmsgSvcElimStateWrite(struct netbuf *dst)
{
#if 0 // fojo: Kai scenario (Elim) not ported - stubbed, see d-net-cut-list
	struct elimdata *elim = elimGetData();
	u8 locallives[MAX_MPCHRS];
	u8 localelim[MAX_MPCHRS];
	u8 wirelives[MAX_MPCHRS];
	u8 wireelim[MAX_MPCHRS];
	s32 i;

	// translate the per-combatant slices to wire keying (see netChrArrayToWire)
	for (i = 0; i < MAX_MPCHRS; i++) {
		s32 lives = elim->lives[i];
		locallives[i] = (u8)(lives < 0 ? 0 : (lives > 0xff ? 0xff : lives));
		localelim[i] = elim->eliminated[i] ? 1 : 0;
	}

	netChrArrayToWire(wirelives, locallives);
	netChrArrayToWire(wireelim, localelim);

	netbufWriteU8(dst, SVC_ELIM_STATE);

	for (i = 0; i < MAX_MPCHRS; i++) {
		netbufWriteU8(dst, wirelives[i]);
	}

	for (i = 0; i < MAX_TEAMS; i++) {
		// team pools are team-indexed — wire-stable as-is
		s32 pool = elim->teamlives[i];
		netbufWriteU8(dst, (u8)(pool < 0 ? 0 : (pool > 0xff ? 0xff : pool)));
	}

	// One byte per combatant, not a bitmask. MAX_MPCHRS is 48 and bots
	// wire-key at MAX_PLAYERS+ordinal (16..47), so the old u16 truncated away
	// every simulant's eliminated flag (host said out, clients never did) and
	// `1u << i` for i >= 32 was undefined behaviour on both sides.
	for (i = 0; i < MAX_MPCHRS; i++) {
		netbufWriteU8(dst, wireelim[i] ? 1 : 0);
	}

	return dst->error;
#else
	(void)dst;
	return 0;
#endif
}

u32 netmsgSvcElimStateRead(struct netbuf *src, struct netclient *srccl)
{
#if 0 // fojo: Kai scenario (Elim) not ported - stubbed, see d-net-cut-list
	u8 wirelives[MAX_MPCHRS];
	u8 wireelim[MAX_MPCHRS];
	u8 lives[MAX_MPCHRS];
	u8 localelim[MAX_MPCHRS];
	u8 teamlives[MAX_TEAMS];
	s32 i;

	for (i = 0; i < MAX_MPCHRS; i++) {
		wirelives[i] = netbufReadU8(src);
	}

	for (i = 0; i < MAX_TEAMS; i++) {
		teamlives[i] = netbufReadU8(src);
	}

	for (i = 0; i < MAX_MPCHRS; i++) {
		wireelim[i] = netbufReadU8(src) ? 1 : 0;
	}

	if (src->error) {
		return src->error;
	}

	if (srccl->state >= CLSTATE_GAME && g_MpSetup.elimlives > 0) {
		// translate wire keying back to LOCAL slots before applying
		netChrArrayFromWire(lives, wirelives);
		netChrArrayFromWire(localelim, wireelim);

		elimApplyWireState(lives, teamlives, localelim);
	}

	return src->error;
#else
	(void)src;
	return 0;
#endif
}

// SVC_RACE_STATE: "Race" — authoritative per-racer checkpoint/lap progress,
// finishing order and the post-winner finish timer. Fixed-size payload
// (MAX_MPCHRS is a wire constant); the per-racer slices are wire-keyed via
// netChrArrayToWire (raw local slots differ across machines — without the
// translation every client read the HOST's progress as its own). Sent on
// change (a checkpoint pass / a finish) and as a 1s keep-alive.
u32 netmsgSvcRaceStateWrite(struct netbuf *dst)
{
#if 0 // fojo: Kai scenario (Race) not ported - stubbed, see d-net-cut-list
	struct scenariodata_race *race = raceGetData();
	u8 wirenextcp[MAX_MPCHRS];
	u8 wirelaps[MAX_MPCHRS];
	u8 wirefinish[MAX_MPCHRS];
	s32 i;

	netChrArrayToWire(wirenextcp, race->nextcp);
	netChrArrayToWire(wirelaps, race->lapsdone);
	netChrArrayToWire(wirefinish, race->finishpos);

	netbufWriteU8(dst, SVC_RACE_STATE);

	for (i = 0; i < MAX_MPCHRS; i++) {
		netbufWriteU8(dst, wirenextcp[i]);
		netbufWriteU8(dst, wirelaps[i]);
		netbufWriteU8(dst, wirefinish[i]);
	}

	netbufWriteU8(dst, race->finishcount);
	netbufWriteU8(dst, race->humancount);
	netbufWriteU8(dst, race->pitystarted);
	// finish-timer remaining in lvupdate240 units; max 120s * 240 = 28800,
	// fits u16
	netbufWriteU16(dst, (u16)(race->pity240 < 0 ? 0 : race->pity240));

	return dst->error;
#else
	(void)dst;
	return 0;
#endif
}

u32 netmsgSvcRaceStateRead(struct netbuf *src, struct netclient *srccl)
{
#if 0 // fojo: Kai scenario (Race) not ported - stubbed, see d-net-cut-list
	u8 wirenextcp[MAX_MPCHRS];
	u8 wirelaps[MAX_MPCHRS];
	u8 wirefinish[MAX_MPCHRS];
	u8 nextcp[MAX_MPCHRS];
	u8 lapsdone[MAX_MPCHRS];
	u8 finishpos[MAX_MPCHRS];
	s32 i;

	for (i = 0; i < MAX_MPCHRS; i++) {
		wirenextcp[i] = netbufReadU8(src);
		wirelaps[i] = netbufReadU8(src);
		wirefinish[i] = netbufReadU8(src);
	}

	const u8 finishcount = netbufReadU8(src);
	const u8 humancount = netbufReadU8(src);
	const u8 pitystarted = netbufReadU8(src);
	const u16 pity240 = netbufReadU16(src);

	if (src->error) {
		return src->error;
	}

	if (srccl->state >= CLSTATE_GAME && g_MpSetup.scenario == MPSCENARIO_RACE) {
		// translate wire keying back to LOCAL slots before applying
		netChrArrayFromWire(nextcp, wirenextcp);
		netChrArrayFromWire(lapsdone, wirelaps);
		netChrArrayFromWire(finishpos, wirefinish);

		raceApplyWireState(nextcp, lapsdone, finishpos, finishcount, humancount,
				pitystarted, pity240);
	}

	return src->error;
#else
	(void)src;
	return 0;
#endif
}

// --- Carry-object scenario state (Hold-the-Briefcase, Capture-the-Case, Hack-that-
// Mac, Pop-a-Cap) ------------------------------------------------------------------
// These scenarios' carried object + holder/victim are server-authoritative; clients
// receive who-holds-what here and never create local ghosts. A single-combatant
// holder/victim is wire-keyed like SVC_SCORE (humans -> netclient id, bots -> mpchr
// index; 0xff = none/unresolved) so it survives netPlayersAllocate's local slot-0
// swap. The scenario-side getters/apply deal in LOCAL mpchr indices.

// Thin aliases over the canonical key helpers (kept for call-site readability in
// the carry/htm/pac writers). Bots are packed below MAX_PLAYERS, so these MUST go
// through netMpchrToWireKey (MAX_PLAYERS + ordinal) — not the raw index.
static u8 netCarryHolderToWire(s32 mpchrindex)
{
	return netMpchrToWireKey(mpchrindex);
}

static s32 netCarryHolderFromWire(u8 key)
{
	return netMpchrFromWireKey(key);
}

// SVC_CARRY_STATE: per-token holder for Hold-the-Briefcase (1 token) and Capture-the-
// Case (4 team cases). Each entry: holderkind (0 ground / 1 held), wire-keyed holder,
// home team. Clients resolve token pointers + bot holder flags via carryApplyWireState.
u32 netmsgSvcCarryStateWrite(struct netbuf *dst)
{
#if 0 // fojo: Combat Sim scenario state sync (Carry) not ported yet - stubbed, see d-net-cut-list
	s32 holdermpchr[4];
	u8 caseteams[4];
	u32 groundsyncids[4];
	const s32 count = carryGetHolders(holdermpchr, caseteams, groundsyncids);

	netbufWriteU8(dst, SVC_CARRY_STATE);
	netbufWriteU8(dst, (u8)count);
	for (s32 i = 0; i < count; i++) {
		const u8 kind = (holdermpchr[i] >= 0) ? 1 : 0;
		netbufWriteU8(dst, kind);
		netbufWriteU8(dst, kind ? netCarryHolderToWire(holdermpchr[i]) : 0xff);
		netbufWriteU8(dst, caseteams[i]);
		// On-ground case syncid (0 when held) — the client resolves it directly so a
		// dropped/returned CTC case (whose weapon->team isn't on the wire) is found.
		netbufWriteU32(dst, kind ? 0u : groundsyncids[i]);
	}
	return dst->error;
#else
	(void)dst;
	return 0;
#endif
}

u32 netmsgSvcCarryStateRead(struct netbuf *src, struct netclient *srccl)
{
#if 0 // fojo: Combat Sim scenario state sync (Carry) not ported yet - stubbed, see d-net-cut-list
	u8 holderkinds[4];
	s32 holdermpchr[4];
	u8 caseteams[4];
	struct prop *groundprops[4];
	const u8 count = netbufReadU8(src);

	if (count > 4) {
		sysLogPrintf(LOG_WARNING, "NET: SVC_CARRY_STATE bad token count %u", count);
		return 1;
	}
	for (u8 i = 0; i < count; i++) {
		holderkinds[i] = netbufReadU8(src);
		const u8 key = netbufReadU8(src);
		holdermpchr[i] = (holderkinds[i] != 0) ? netCarryHolderFromWire(key) : -1;
		caseteams[i] = netbufReadU8(src);
		const u32 syncid = netbufReadU32(src);
		groundprops[i] = syncid ? netSyncIdToProp(syncid) : NULL;
	}
	if (src->error) {
		return src->error;
	}
	if (srccl->state >= CLSTATE_GAME
			&& (g_MpSetup.scenario == MPSCENARIO_HOLDTHEBRIEFCASE
				|| g_MpSetup.scenario == MPSCENARIO_CAPTURETHECASE)) {
		carryApplyWireState(holderkinds, holdermpchr, caseteams, groundprops, (s32)count);
	}
	return src->error;
#else
	(void)src;
	return 0;
#endif
}

// SVC_HTM_STATE: Hack-that-Mac uplink holder + the active downloader's terminal +
// progress (only the active downloader's HUD bar ever renders).
u32 netmsgSvcHtmStateWrite(struct netbuf *dst)
{
#if 0 // fojo: Combat Sim scenario state sync (Htm) not ported yet - stubbed, see d-net-cut-list
	s32 holdermpchr, dldownloadermpchr, dlterminalnum;
	u8 dlactive, terminalteam;
	u16 dltime240;
	u8 localpts[MAX_MPCHRS];
	u8 wirepts[MAX_MPCHRS];
	s32 i;
	htmGetState(&holdermpchr, &dlactive, &dldownloadermpchr, &dlterminalnum, &dltime240, &terminalteam, localpts);

	netChrArrayToWire(wirepts, localpts);

	netbufWriteU8(dst, SVC_HTM_STATE);
	netbufWriteU8(dst, (holdermpchr >= 0) ? 1 : 0);
	netbufWriteU8(dst, (holdermpchr >= 0) ? netCarryHolderToWire(holdermpchr) : 0xff);
	netbufWriteU8(dst, dlactive);
	netbufWriteU8(dst, dlactive ? netCarryHolderToWire(dldownloadermpchr) : 0xff);
	netbufWriteU8(dst, (u8)(dlterminalnum < 0 ? 0xff : dlterminalnum));
	netbufWriteU16(dst, dltime240);
	netbufWriteU8(dst, terminalteam);
	for (i = 0; i < MAX_MPCHRS; i++) {
		netbufWriteU8(dst, wirepts[i]);
	}
	return dst->error;
#else
	(void)dst;
	return 0;
#endif
}

u32 netmsgSvcHtmStateRead(struct netbuf *src, struct netclient *srccl)
{
#if 0 // fojo: Combat Sim scenario state sync (Htm) not ported yet - stubbed, see d-net-cut-list
	const u8 holderkind = netbufReadU8(src);
	const u8 holderkey = netbufReadU8(src);
	const u8 dlactive = netbufReadU8(src);
	const u8 dlkey = netbufReadU8(src);
	const u8 dlterm = netbufReadU8(src);
	const u16 dltime240 = netbufReadU16(src);
	const u8 terminalteam = netbufReadU8(src);
	u8 wirepts[MAX_MPCHRS];
	u8 localpts[MAX_MPCHRS];
	s32 i;

	for (i = 0; i < MAX_MPCHRS; i++) {
		wirepts[i] = netbufReadU8(src);
	}

	if (src->error) {
		return src->error;
	}
	if (srccl->state >= CLSTATE_GAME && g_MpSetup.scenario == MPSCENARIO_HACKERCENTRAL) {
		const s32 holdermpchr = (holderkind != 0) ? netCarryHolderFromWire(holderkey) : -1;
		const s32 dldownloadermpchr = (dlactive != 0) ? netCarryHolderFromWire(dlkey) : -1;
		const s32 dlterminalnum = (dlterm == 0xff) ? -1 : (s32)dlterm;
		netChrArrayFromWire(localpts, wirepts);
		htmApplyWireState(holdermpchr, dlactive, dldownloadermpchr, dlterminalnum, dltime240, terminalteam, localpts);
	}
	return src->error;
#else
	(void)src;
	return 0;
#endif
}

// SVC_PAC_STATE: Pop-a-Cap current hunted victim + rotation age + the per-combatant
// kill/survival counts (the scoreboard reads them directly, and they only update
// server-side now that death handling is server-gated). The count arrays are wire-keyed
// via netChrArrayToWire (humans by netclient id, bots by mpchr index).
u32 netmsgSvcPacStateWrite(struct netbuf *dst)
{
#if 0 // fojo: Combat Sim scenario state sync (Pac) not ported yet - stubbed, see d-net-cut-list
	s32 victimmpchr;
	u16 age240;
	u8 localkills[MAX_MPCHRS];
	u8 localsurv[MAX_MPCHRS];
	u8 wirekills[MAX_MPCHRS];
	u8 wiresurv[MAX_MPCHRS];
	s32 i;
	pacGetState(&victimmpchr, &age240, localkills, localsurv);

	netChrArrayToWire(wirekills, localkills);
	netChrArrayToWire(wiresurv, localsurv);

	netbufWriteU8(dst, SVC_PAC_STATE);
	netbufWriteU8(dst, (victimmpchr >= 0) ? 1 : 0);
	netbufWriteU8(dst, (victimmpchr >= 0) ? netCarryHolderToWire(victimmpchr) : 0xff);
	netbufWriteU16(dst, age240);
	for (i = 0; i < MAX_MPCHRS; i++) {
		netbufWriteU8(dst, wirekills[i]);
	}
	for (i = 0; i < MAX_MPCHRS; i++) {
		netbufWriteU8(dst, wiresurv[i]);
	}
	return dst->error;
#else
	(void)dst;
	return 0;
#endif
}

u32 netmsgSvcPacStateRead(struct netbuf *src, struct netclient *srccl)
{
#if 0 // fojo: Combat Sim scenario state sync (Pac) not ported yet - stubbed, see d-net-cut-list
	const u8 victimkind = netbufReadU8(src);
	const u8 victimkey = netbufReadU8(src);
	const u16 age240 = netbufReadU16(src);
	u8 wirekills[MAX_MPCHRS];
	u8 wiresurv[MAX_MPCHRS];
	u8 localkills[MAX_MPCHRS];
	u8 localsurv[MAX_MPCHRS];
	s32 i;

	for (i = 0; i < MAX_MPCHRS; i++) {
		wirekills[i] = netbufReadU8(src);
	}
	for (i = 0; i < MAX_MPCHRS; i++) {
		wiresurv[i] = netbufReadU8(src);
	}

	if (src->error) {
		return src->error;
	}
	if (srccl->state >= CLSTATE_GAME && g_MpSetup.scenario == MPSCENARIO_POPACAP) {
		const s32 victimmpchr = (victimkind != 0) ? netCarryHolderFromWire(victimkey) : -1;
		netChrArrayFromWire(localkills, wirekills);
		netChrArrayFromWire(localsurv, wiresurv);
		pacApplyWireState(victimmpchr, age240, localkills, localsurv);
	}
	return src->error;
#else
	(void)src;
	return 0;
#endif
}

// SVC_CTC_CAPTURE: one-shot "case captured/scored" event. The CTC scoring branch
// in scenarioPickUpBriefcase returns TICKOP_NONE, so propPickupByPlayer's
// SVC_PROP_PICKUP broadcast (gated on a non-zero result) never fires — the score
// itself rides SVC_SCORE, but the SFX_MP_SCOREPOINT + the 3-way "captured" HUD
// would never reach clients. This carries the capturer (wire-keyed, so it survives
// the local slot-0 swap and packs bots) + the captured team so each client can
// replay the sound + HUD locally (ctcApplyCaptureEvent).
u32 netmsgSvcCtcCaptureWrite(struct netbuf *dst, s32 capturermpchr, s32 capturedteam)
{
#if 0 // fojo: Combat Sim scenario state sync (CtcCapture) not ported yet - stubbed, see d-net-cut-list
	netbufWriteU8(dst, SVC_CTC_CAPTURE);
	netbufWriteU8(dst, netMpchrToWireKey(capturermpchr));
	netbufWriteU8(dst, (u8)capturedteam);
	return dst->error;
#else
	(void)dst;
	return 0;
#endif
}

u32 netmsgSvcCtcCaptureRead(struct netbuf *src, struct netclient *srccl)
{
#if 0 // fojo: Combat Sim scenario state sync (CtcCapture) not ported yet - stubbed, see d-net-cut-list
	const u8 wirekey = netbufReadU8(src);
	const u8 team = netbufReadU8(src);
	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}
	if (g_MpSetup.scenario == MPSCENARIO_CAPTURETHECASE) {
		const s32 capturermpchr = netMpchrFromWireKey(wirekey);
		if (capturermpchr >= 0) {
			ctcApplyCaptureEvent(capturermpchr, (s32)team);
		}
	}
	return src->error;
#else
	(void)src;
	return 0;
#endif
}

// SVC_EXPLOSION: server notifies clients of an explosion visual at a world
// position. Used when a timer-detonated networked prop (phoenix secondary,
// grenade, etc.) explodes — the weapon's propExplode runs server-side only,
// so clients need an explicit event to spawn the local particle effect.
u32 netmsgSvcExplosionWrite(struct netbuf *dst, s32 exptype, const struct coord *pos, const RoomNum *rooms)
{
	netbufWriteU8(dst, SVC_EXPLOSION);
	netbufWriteS16(dst, (s16)exptype);
	netbufWriteCoord(dst, pos);
	netbufWriteS16(dst, rooms[0]);
	return dst->error;
}

u32 netmsgSvcExplosionRead(struct netbuf *src, struct netclient *srccl)
{
	const s16 exptype = netbufReadS16(src);
	struct coord pos;
	netbufReadCoord(src, &pos);
	const s16 room = netbufReadS16(src);

	if (src->error || srccl->state < CLSTATE_GAME) {
		return src->error;
	}

	// Validate the wire room against the client's current stage before it
	// reaches explosionCreate, which indexes g_Rooms[room] unchecked (and walks
	// portals / calls roomFlashLighting from it). A room number that is in range
	// on the server but out of range here — brief stage-transition skew, or a
	// corrupt/forged packet — would otherwise be an out-of-bounds read and crash
	// the client. The explosion is a cosmetic effect, so dropping one we can't
	// resolve locally is harmless.
	if (room < 0 || room >= g_Vars.roomcount) {
		return src->error;
	}

	RoomNum rooms[2] = { room, -1 };
	explosionCreateComplex(NULL, &pos, rooms, exptype, 0);
	return src->error;
}

// SVC_LOBBY_STATE: server periodically broadcasts current game setup to
// clients in CLSTATE_LOBBY so they can display live info while waiting.
// All display strings are pre-resolved here so the client render path is
// simple. Sent every ~60 ticks and when a new client enters the lobby.
/* server status query payloads (port-only server browser / master server) */

// Summary block — the browser-list row: counts, game type, map, server name and
// the shared flags byte. Written verbatim by both the direct PDQM query response
// (net.c netServerQueryResponse) and the master-server HEARTBEAT (netmaster.c),
// so the in-game browser and the VPS tracker decode identical bytes. stagenum /
// scenario are g_MpSetup's (the selected arena / game type), which the receiver
// resolves to display names locally via g_MpArenas / the scenario table.
u32 netmsgQuerySummaryWrite(struct netbuf *dst)
{
	// Basename only — never the absolute path (see netModDirName: identity +
	// privacy; this string reaches the master and every browsing client).
	const char *modDir = netModDirName();
	if (!modDir) {
		modDir = "";
	}

	u8 flags = 0;
	if (g_NetLocalClient && g_NetLocalClient->state > CLSTATE_LOBBY) { flags |= NET_QF_INPROGRESS; }
	if (g_NetServerPassword[0])                                      { flags |= NET_QF_PASSWORD;   }
	if (g_NetDedicatedMode)                                          { flags |= NET_QF_DEDICATED;  }
	// NET_QF_CHALLENGE: netplay hosts run the custom Combat Simulator flow, not
	// the solo/co-op challenge flow, so this stays 0 in practice. If challenge
	// hosting is ever wired into netplay, set the bit here (single choke point).

	netbufWriteU32(dst, NET_PROTOCOL_VER);
	netbufWriteU8(dst, flags);
	// Report COMBATANTS in game, NOT raw g_NetNumClients. g_NetNumClients counts the
	// dedicated / Host-Online spectator host too (it sits on its own client slot),
	// so an empty dedicated server advertised "1/N" forever — a browser "zombie"
	// (always 1 player) AND, worse, the master's empty-instance reaper never saw 0
	// clients so idle instances were never reaped. Count only connected combatants
	// (spectators carry playernum == NET_PLAYERNUM_SPECTATOR; the host also sits
	// outside the 0..g_NetMaxClients slot range). This block is shared with the
	// master heartbeat (netMasterTick), so it fixes the browser AND the reaper.
	{
		s32 ncombatants = 0;
		for (s32 i = 0; i < g_NetMaxClients; i++) {
			// fojo: a --dedicated host sits in a ghost seat of its own
			// (g_NetHostGhost), not kai's spectator slot. It is not a player.
			if (g_NetDedicatedLatch && &g_NetClients[i] == g_NetLocalClient) {
				continue;
			}
			if (g_NetClients[i].state >= CLSTATE_LOBBY
					&& g_NetClients[i].playernum != NET_PLAYERNUM_SPECTATOR) {
				ncombatants++;
			}
		}
		netbufWriteU8(dst, (u8)ncombatants);
	}
	// Report the COMBATANT cap, not the raw client cap. On a dedicated / Host-Online
	// (or listen host-spectator) server g_NetMaxClients = NET_MAX_CLIENTS (9) includes
	// the host's own HIDDEN client slot, so the browser showed "X/9" and the host
	// could appear to host 9 players — subtract the spectator host so it reads the
	// true 8 player slots. Combatant (listen) hosts are unaffected (host is a player).
	{
		s32 maxcombatants = g_NetMaxClients;
		if (g_NetLocalClient && (g_NetLocalClient->is_spectator || g_NetDedicatedLatch) && maxcombatants > 0) {
			maxcombatants -= 1;
		}
		netbufWriteU8(dst, (u8)maxcombatants);
	}
	netbufWriteU8(dst, (u8)g_BotCount);
	netbufWriteU8(dst, g_MpSetup.stagenum);
	netbufWriteU8(dst, g_MpSetup.scenario);
	netbufWriteStr(dst, g_NetServerName);
	netbufWriteStr(dst, g_RomName);
	netbufWriteStr(dst, modDir);
	return dst->error;
}

// Details block — appended after the summary for NET_QUERYTYPE_DETAILS (the
// browser "Details" view). Live scoreboard: per-player name/ping/team/score/
// deaths and per-sim name/team/difficulty/score. Mirrors the lobby-state
// enumeration; score/deaths come from the live mpchrconfig (0 while in lobby).
u32 netmsgQueryDetailsWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, g_MpSetup.scorelimit);
	netbufWriteU8(dst, g_MpSetup.timelimit);
	netbufWriteU16(dst, g_MpSetup.teamscorelimit);

	s32 numclients = 0;
	for (s32 i = 0; i < g_NetMaxClients; i++) {
		if (g_NetClients[i].state >= CLSTATE_LOBBY
				&& g_NetClients[i].playernum != NET_PLAYERNUM_SPECTATOR) { numclients++; }
	}
	netbufWriteU8(dst, (u8)numclients);
	for (s32 i = 0; i < g_NetMaxClients; i++) {
		const struct netclient *cl = &g_NetClients[i];
		// Skip spectators (incl. the dedicated/Host-Online host) so the scoreboard
		// matches the combatant count above — no phantom 0-score player row.
		if (cl->state < CLSTATE_LOBBY || cl->playernum == NET_PLAYERNUM_SPECTATOR) { continue; }
		s16 score = 0, deaths = 0;
		u8 team = cl->settings.team;
		if (cl->playernum < MAX_MPCHRS && g_MpAllChrConfigPtrs[cl->playernum]) {
			const struct mpchrconfig *mpchr = g_MpAllChrConfigPtrs[cl->playernum];
			score  = mpchr->numpoints;
			deaths = mpchr->numdeaths;
			team   = mpchr->team;
		}
		netbufWriteStr(dst, cl->settings.name);
		netbufWriteU16(dst, (u16)(cl->peer ? enet_peer_get_rtt(cl->peer) : 0u));
		netbufWriteU8(dst, team);
		netbufWriteS16(dst, score);
		netbufWriteS16(dst, deaths);
	}

	s32 numbots = 0;
	for (s32 i = 0; i < NET_MAX_BOTS; i++) {
		if (g_BotConfigsArray[i].difficulty != BOTDIFF_DISABLED) { numbots++; }
	}
	netbufWriteU8(dst, (u8)numbots);
	for (s32 i = 0; i < NET_MAX_BOTS; i++) {
		const struct mpbotconfig *bot = &g_BotConfigsArray[i];
		if (bot->difficulty == BOTDIFF_DISABLED) { continue; }
		netbufWriteStr(dst, bot->base.name);
		netbufWriteU8(dst, bot->base.team);
		netbufWriteU8(dst, bot->difficulty);
		netbufWriteS16(dst, bot->base.numpoints);
	}
	return dst->error;
}

u32 netmsgSvcLobbyStateWrite(struct netbuf *dst)
{
	static const char *const scenarioNames[] = {
		"Combat", "Hold the Briefcase", "Hacker Central",
		"Pop-A-Cap", "King of the Hill", "Capture the Case",
		"Graffiti", "Zones", "Race",
	};

	// Helper: copy src into buf (max len), strip embedded '\n' width markers.
	#define LOBBY_COPY(buf, src, len) \
		do { \
			strncpy((buf), (src) ? (src) : "", (len) - 1); \
			(buf)[(len) - 1] = '\0'; \
			for (s32 _i = 0; (buf)[_i]; _i++) { \
				if ((buf)[_i] == '\n') { (buf)[_i] = '\0'; break; } \
			} \
		} while (0)

	char sbuf[NET_LOBBY_ARENANAME_LEN];

	netbufWriteU8(dst, SVC_LOBBY_STATE);

	// Co-op lobby flag (proto 52): the client shows the co-op window instead of the
	// Combat Sim lobby. Set by the co-op menu's Start Hosting.
	netbufWriteU8(dst, (u8)(g_NetCoopHosting ? 1 : 0));

	netbufWriteU8(dst, g_MpSetup.scenario);
	netbufWriteStageSlot(dst, g_MpSetup.stagenum); // proto 103
	netbufWriteU64(dst, g_MpSetup.options);
	netbufWriteU8(dst, g_MpSetup.scorelimit);
	netbufWriteU8(dst, g_MpSetup.timelimit);
	netbufWriteU16(dst, g_MpSetup.teamscorelimit);

	// Arena name: every row of the arena table this build has, mod arenas
	// included (the first 17 are only the vanilla ones)
	LOBBY_COPY(sbuf, netArenaStageName(g_MpSetup.stagenum), sizeof(sbuf));
	netbufWriteStr(dst, sbuf);

	// Scenario name
	const char *scen_raw = (g_MpSetup.scenario < (u8)ARRAYCOUNT(scenarioNames))
		? scenarioNames[g_MpSetup.scenario] : "?";
	netbufWriteStr(dst, scen_raw);

	// Weapon set name
	LOBBY_COPY(sbuf, mpGetWeaponSetName(mpGetWeaponSet()), sizeof(sbuf));
	netbufWriteStr(dst, sbuf);

	// Per-slot weapon names (6 slots)
	for (s32 i = 0; i < NUM_MPWEAPONSLOTS; i++) {
		char wbuf[NET_LOBBY_WPNNAME_LEN];
		LOBBY_COPY(wbuf, mpGetWeaponLabel(g_MpSetup.weapons[i]), sizeof(wbuf));
		netbufWriteStr(dst, wbuf);
	}

	// Connected clients: name, ping, team
	s32 numclients = 0;
	for (s32 i = 0; i < g_NetMaxClients; i++) {
		if (g_NetClients[i].state >= CLSTATE_LOBBY) { numclients++; }
	}
	netbufWriteU8(dst, (u8)numclients);
	for (s32 i = 0; i < g_NetMaxClients; i++) {
		const struct netclient *cl = &g_NetClients[i];
		if (cl->state < CLSTATE_LOBBY) { continue; }
		char nbuf[NET_MAX_NAME];
		LOBBY_COPY(nbuf, cl->settings.name, sizeof(nbuf));
		netbufWriteStr(dst, nbuf);
		netbufWriteU16(dst, (u16)(cl->peer ? enet_peer_get_rtt(cl->peer) : 0u));
		netbufWriteU8(dst, cl->settings.team);
		// Spectator flag (NET_PROTOCOL_VER >= 27). Lets the lobby UI on
		// remote clients tag the host as "(spectator)" before stage start.
		netbufWriteU8(dst, cl->is_spectator);
	}

	// Active bots: name, team, difficulty
	s32 numbots = 0;
	for (s32 i = 0; i < NET_MAX_BOTS; i++) {
		if (g_BotConfigsArray[i].difficulty != BOTDIFF_DISABLED) { numbots++; }
	}
	netbufWriteU8(dst, (u8)numbots);
	for (s32 i = 0; i < NET_MAX_BOTS; i++) {
		const struct mpbotconfig *bot = &g_BotConfigsArray[i];
		if (bot->difficulty == BOTDIFF_DISABLED) { continue; }
		char nbuf[NET_MAX_NAME];
		LOBBY_COPY(nbuf, bot->base.name, sizeof(nbuf));
		netbufWriteStr(dst, nbuf);
		netbufWriteU8(dst, bot->base.team);
		netbufWriteU8(dst, bot->difficulty);
	}

	// Team names (always sent; client renders them if MPOPTION_TEAMSENABLED)
	for (s32 i = 0; i < MAX_TEAMS; i++) {
		char tbuf[NET_LOBBY_TEAMNAME_LEN];
		LOBBY_COPY(tbuf, g_BossFile.teamnames[i], sizeof(tbuf));
		netbufWriteStr(dst, tbuf);
	}

	#undef LOBBY_COPY
	return dst->error;
}

u32 netmsgSvcLobbyStateRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 iscoop          = netbufReadU8(src); // proto 52
	const u8 scenario        = netbufReadU8(src);
	const u8 stagenum        = netbufReadStageSlot(src); // proto 103
	const u64 options        = netbufReadU64(src);
	const u8 scorelimit      = netbufReadU8(src);
	const u8 timelimit       = netbufReadU8(src);
	const u16 teamscorelimit = netbufReadU16(src);

	// Pre-resolved display strings
	const char *arena_name   = netbufReadStr(src);
	const char *scen_name    = netbufReadStr(src);
	const char *wpnset_name  = netbufReadStr(src);
	const char *wpn_names[NUM_MPWEAPONSLOTS];
	for (s32 i = 0; i < NUM_MPWEAPONSLOTS; i++) {
		wpn_names[i] = netbufReadStr(src);
	}

	// Clients
	const u8 num_clients = netbufReadU8(src);
	struct netlobbyclient clients[NET_MAX_CLIENTS];
	const u8 ncl = (num_clients < NET_MAX_CLIENTS) ? num_clients : NET_MAX_CLIENTS;
	for (s32 i = 0; i < ncl; i++) {
		const char *name = netbufReadStr(src);
		const u16 ping   = netbufReadU16(src);
		const u8 team    = netbufReadU8(src);
		const u8 spec    = netbufReadU8(src);
		strncpy(clients[i].name, name ? name : "", NET_MAX_NAME - 1);
		clients[i].name[NET_MAX_NAME - 1] = '\0';
		clients[i].ping = ping;
		clients[i].team = team;
		clients[i].is_spectator = spec;
	}

	// Bots
	const u8 num_bots = netbufReadU8(src);
	struct netlobbybot bots[NET_MAX_BOTS];
	const u8 nbt = (num_bots < NET_MAX_BOTS) ? num_bots : NET_MAX_BOTS;
	for (s32 i = 0; i < nbt; i++) {
		const char *name = netbufReadStr(src);
		const u8 team    = netbufReadU8(src);
		const u8 diff    = netbufReadU8(src);
		strncpy(bots[i].name, name ? name : "", NET_MAX_NAME - 1);
		bots[i].name[NET_MAX_NAME - 1] = '\0';
		bots[i].team       = team;
		bots[i].difficulty = diff;
	}

	// Team names
	char teamnames[MAX_TEAMS][NET_LOBBY_TEAMNAME_LEN];
	for (s32 i = 0; i < MAX_TEAMS; i++) {
		const char *name = netbufReadStr(src);
		strncpy(teamnames[i], name ? name : "", NET_LOBBY_TEAMNAME_LEN - 1);
		teamnames[i][NET_LOBBY_TEAMNAME_LEN - 1] = '\0';
	}

	if (src->error) {
		return src->error;
	}
	// Discard stale packets that arrive after the game has already started.
	if (srccl->state != CLSTATE_LOBBY) {
		return 0;
	}

	g_NetLobbyState.valid          = 1;
	g_NetLobbyState.iscoop         = iscoop;
	g_NetLobbyState.scenario       = scenario;
	g_NetLobbyState.stagenum       = stagenum;
	g_NetLobbyState.options        = options;
	g_NetLobbyState.scorelimit     = scorelimit;
	g_NetLobbyState.timelimit      = timelimit;
	g_NetLobbyState.teamscorelimit = teamscorelimit;

	strncpy(g_NetLobbyState.arena_name, arena_name ? arena_name : "?",
		NET_LOBBY_ARENANAME_LEN - 1);
	g_NetLobbyState.arena_name[NET_LOBBY_ARENANAME_LEN - 1] = '\0';

	strncpy(g_NetLobbyState.scenario_name, scen_name ? scen_name : "?",
		NET_LOBBY_SCENNAME_LEN - 1);
	g_NetLobbyState.scenario_name[NET_LOBBY_SCENNAME_LEN - 1] = '\0';

	strncpy(g_NetLobbyState.weaponset_name, wpnset_name ? wpnset_name : "?",
		NET_LOBBY_WPNSETNAME_LEN - 1);
	g_NetLobbyState.weaponset_name[NET_LOBBY_WPNSETNAME_LEN - 1] = '\0';

	for (s32 i = 0; i < NUM_MPWEAPONSLOTS; i++) {
		strncpy(g_NetLobbyState.weapon_names[i], wpn_names[i] ? wpn_names[i] : "?",
			NET_LOBBY_WPNNAME_LEN - 1);
		g_NetLobbyState.weapon_names[i][NET_LOBBY_WPNNAME_LEN - 1] = '\0';
	}

	g_NetLobbyState.num_clients = ncl;
	for (s32 i = 0; i < ncl; i++) {
		g_NetLobbyState.clients[i] = clients[i];
	}

	g_NetLobbyState.num_bots = nbt;
	for (s32 i = 0; i < nbt; i++) {
		g_NetLobbyState.bots[i] = bots[i];
	}

	for (s32 i = 0; i < MAX_TEAMS; i++) {
		memcpy(g_NetLobbyState.teamnames[i], teamnames[i], NET_LOBBY_TEAMNAME_LEN);
	}

	return 0;
}

// ---------- Vote messages (port-only) ----------

u32 netmsgSvcVoteOpenWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, SVC_VOTE_OPEN);
	netbufWriteU8(dst, g_NetVote.num_candidates);
	netbufWriteU8(dst, g_NetVote.vote_seconds);
	for (s32 i = 0; i < g_NetVote.num_candidates; ++i) {
		const struct netvotecandidate *c = &g_NetVote.candidates[i];
		// playlist_index: -1 sentinel marshals to 0xFFFF on the wire
		netbufWriteU16(dst, (u16)(c->playlist_index < 0 ? 0xFFFFu : (u16)c->playlist_index));
		netbufWriteStageSlot(dst, c->stagenum); // proto 103
		netbufWriteU8(dst, c->scenario);
		netbufWriteU8(dst, c->preset_index);
		netbufWriteU8(dst, c->bot_count);
		netbufWriteU8(dst, c->timelimit);
		netbufWriteU8(dst, c->scorelimit);
		netbufWriteStr(dst, c->name);
	}
	return dst->error;
}

u32 netmsgSvcVoteOpenRead(struct netbuf *src, struct netclient *srccl)
{
	(void)srccl;
	const u8 num = netbufReadU8(src);
	const u8 secs = netbufReadU8(src);
	if (src->error || num > NET_VOTE_MAX_CANDIDATES) {
		return src->error;
	}
	g_NetVote.state = NETVOTE_OPEN;
	g_NetVote.num_candidates = num;
	g_NetVote.vote_seconds = secs;
	g_NetVote.winning_index = 0;
	g_NetVote.winner_was_random = 0;
	for (s32 i = 0; i < num; ++i) {
		struct netvotecandidate *c = &g_NetVote.candidates[i];
		// fojo: the writer has sent this as a u16 since proto 88 (0xFFFF =
		// the RANDOM row); reading one byte left every ballot a byte out of
		// step - "malformed or unknown message 0x4a" on every client at the
		// end of every match, and no client ever saw a vote open
		const u16 pl_idx = netbufReadU16(src);
		c->playlist_index = (pl_idx == 0xFFFF) ? -1 : (s16)pl_idx;
		c->stagenum = netbufReadStageSlot(src); // proto 103
		c->scenario = netbufReadU8(src);
		c->preset_index = netbufReadU8(src);
		c->bot_count = netbufReadU8(src);
		c->timelimit = netbufReadU8(src);
		c->scorelimit = netbufReadU8(src);
		const char *nm = netbufReadStr(src);
		strncpy(c->name, nm ? nm : "?", sizeof(c->name) - 1);
		c->name[sizeof(c->name) - 1] = '\0';
		g_NetVote.tally[i] = 0;
	}

	sysLogPrintf(LOG_CHAT, "VOTE: %d candidates, %d seconds. Vote with /vote N:", (s32)num, (s32)secs);
	for (s32 i = 0; i < num; ++i) {
		sysLogPrintf(LOG_CHAT, "  [%d] %s", i, g_NetVote.candidates[i].name);
	}

	return src->error;
}

u32 netmsgSvcVoteResultsWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, SVC_VOTE_RESULTS);
	netbufWriteU8(dst, g_NetVote.winning_index);
	netbufWriteU8(dst, g_NetVote.winner_was_random);
	netbufWriteU8(dst, g_NetVote.num_candidates);
	for (s32 i = 0; i < g_NetVote.num_candidates; ++i) {
		netbufWriteU8(dst, g_NetVote.tally[i]);
	}
	return dst->error;
}

u32 netmsgSvcVoteResultsRead(struct netbuf *src, struct netclient *srccl)
{
	(void)srccl;
	const u8 winning = netbufReadU8(src);
	const u8 was_random = netbufReadU8(src);
	const u8 count = netbufReadU8(src);
	if (src->error || count > NET_VOTE_MAX_CANDIDATES) {
		return src->error;
	}
	g_NetVote.state = NETVOTE_RESULTS;
	g_NetVote.winning_index = winning;
	g_NetVote.winner_was_random = was_random;
	for (s32 i = 0; i < count; ++i) {
		g_NetVote.tally[i] = netbufReadU8(src);
	}

	if (winning < count) {
		const char *wname = g_NetVote.candidates[winning].name;
		sysLogPrintf(LOG_CHAT, "VOTE: winner = [%d] %s%s (%d votes)",
				(s32)winning, wname,
				was_random ? " (RANDOM)" : "",
				(s32)g_NetVote.tally[winning]);
	}

	return src->error;
}

u32 netmsgClcVoteWrite(struct netbuf *dst, u8 candidate_index)
{
	netbufWriteU8(dst, CLC_VOTE);
	netbufWriteU8(dst, candidate_index);
	return dst->error;
}

u32 netmsgClcVoteRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 idx = netbufReadU8(src);
	if (src->error) return src->error;
	netServerVoteRecord(srccl, idx);
	return 0;
}

/* fojo: the Team Missions lobby (netteam.c). host -> clients in the hub. */
u32 netmsgSvcTeamHubWrite(struct netbuf *dst)
{
	netbufWriteU8(dst, SVC_TEAM_HUB);
	return dst->error;
}

u32 netmsgSvcTeamHubRead(struct netbuf *src, struct netclient *srccl)
{
	if (g_NetMode == NETMODE_CLIENT) {
		netTeamReturnToHub();
	}
	return src->error;
}

u32 netmsgClcTeamNextWrite(struct netbuf *dst, s8 stageindex)
{
	netbufWriteU8(dst, CLC_TEAM_NEXT);
	netbufWriteS8(dst, stageindex);
	return dst->error;
}

u32 netmsgClcTeamNextRead(struct netbuf *src, struct netclient *srccl)
{
	const s8 stageindex = netbufReadS8(src);
	if (src->error) {
		return src->error;
	}
	if (g_NetMode == NETMODE_SERVER) {
		netTeamEndscreenAsk(srccl, stageindex);
	}
	return 0;
}

u32 netmsgClcCutsceneSkipWrite(struct netbuf *dst, s16 animnum)
{
	netbufWriteU8(dst, CLC_CUTSCENE_SKIP);
	netbufWriteS16(dst, animnum);
	return dst->error;
}

u32 netmsgClcCutsceneSkipRead(struct netbuf *src, struct netclient *srccl)
{
	const s16 animnum = netbufReadS16(src);
	if (src->error) {
		return src->error;
	}
	if (g_NetMode == NETMODE_SERVER) {
		netTeamCutsceneVote(srccl, animnum);
	}
	return 0;
}

u32 netmsgClcTeamReadyWrite(struct netbuf *dst, u8 ready)
{
	netbufWriteU8(dst, CLC_TEAM_READY);
	netbufWriteU8(dst, ready ? 1 : 0);
	return dst->error;
}

u32 netmsgClcTeamReadyRead(struct netbuf *src, struct netclient *srccl)
{
	const u8 ready = netbufReadU8(src);
	if (src->error) {
		return src->error;
	}
	if (g_NetMode == NETMODE_SERVER) {
		netTeamClientReady(srccl, ready ? 1 : 0);
	}
	return 0;
}

/**
 * A client's console line, run on the host as that client (netconsole.c,
 * NETCON_CLIENT): what it may run is Net.ClientAllow plus the player verbs,
 * plus Captain.Allow for a standing captain, and the replies go back to that
 * client alone as chat.
 */
u32 netmsgClcConsoleWrite(struct netbuf *dst, const char *line)
{
	netbufWriteU8(dst, CLC_CONSOLE);
	netbufWriteStr(dst, line);
	return dst->error;
}

u32 netmsgClcConsoleRead(struct netbuf *src, struct netclient *srccl)
{
	const char *line = netbufReadStr(src);
	if (src->error || !line) {
		return src->error;
	}
	if (g_NetMode == NETMODE_SERVER && srccl && srccl != g_NetLocalClient) {
		struct netconorigin from = { NETCON_CLIENT, 0, srccl, NULL, NULL, 1 };
		sysLogPrintf(LOG_NOTE, "NET: console from client %u (%s): %s", srccl->id, srccl->settings.name, line);
		netConsoleExecFrom(line, &from);
	}
	return 0;
}

u32 netmsgSvcTeamLobbyWrite(struct netbuf *dst)
{
	const struct netteamlobby *lb = &g_NetTeamLobby;

	netbufWriteU8(dst, SVC_TEAM_LOBBY);
	netbufWriteS8(dst, lb->stageindex);
	netbufWriteU8(dst, lb->difficulty);
	netbufWriteU8(dst, g_NetHostGhost); // fojo (proto 91): the host is not a player (--dedicated)
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		netbufWriteU8(dst, lb->roles[i]);
	}
	netbufWriteU8(dst, lb->numbuddies); // fojo (proto 102)
	for (s32 i = 0; i < lb->numbuddies && i < (s32)ARRAYCOUNT(lb->buddyops); i++) {
		netbufWriteU32(dst, lb->buddyops[i]);
	}
	netbufWriteU8(dst, lb->numclients);
	for (s32 i = 0; i < lb->numclients; i++) {
		netbufWriteU8(dst, lb->clients[i].id);
		netbufWriteS8(dst, lb->clients[i].seat);
		netbufWriteU16(dst, lb->clients[i].ping);
		netbufWriteStr(dst, lb->clients[i].name);
		netbufWriteU8(dst, lb->clients[i].ready); // fojo (proto 91)
		netbufWriteU8(dst, lb->clients[i].captain); // fojo (proto 97)
	}
	// fojo (proto 97): the mode, what a captain may change, and the arena's half
	netbufWriteU8(dst, lb->mode);
	netbufWriteU8(dst, lb->rights);
	netbufWriteU32(dst, lb->unlocked);
	for (s32 i = 0; i < 3; i++) {
		netbufWriteU8(dst, lb->options[i]);
	}
	if (lb->mode == NETLOBBY_ARENA) {
		netbufWriteS16(dst, lb->next);
		netbufWriteU8(dst, lb->numsims);
		netbufWriteU8(dst, lb->simdiff);
		netbufWriteU8(dst, lb->nummatches);
		for (s32 i = 0; i < lb->nummatches; i++) {
			netbufWriteStr(dst, lb->matches[i]);
		}
	} else {
		// fojo (proto 100): the mission's items and who holds each
		netbufWriteU8(dst, lb->numitems);
		for (s32 i = 0; i < lb->numitems; i++) {
			netbufWriteU8(dst, lb->items[i]);
			netbufWriteS8(dst, lb->holders[i]);
		}
	}
	return dst->error;
}

u32 netmsgSvcTeamLobbyRead(struct netbuf *src, struct netclient *srccl)
{
	struct netteamlobby lb;
	memset(&lb, 0, sizeof(lb));

	lb.stageindex = netbufReadS8(src);
	lb.difficulty = netbufReadU8(src);
	const u8 hostghost = netbufReadU8(src); // fojo (proto 91)
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		lb.roles[i] = netbufReadU8(src);
	}
	lb.numbuddies = netbufReadU8(src); // fojo (proto 102)
	if (lb.numbuddies > MAX_SEATS - 1) {
		lb.numbuddies = MAX_SEATS - 1;
	}
	for (s32 i = 0; i < lb.numbuddies; i++) {
		lb.buddyops[i] = netbufReadU32(src);
	}
	const u8 n = netbufReadU8(src);
	for (s32 i = 0; i < n; i++) {
		const u8 id = netbufReadU8(src);
		const s8 seat = netbufReadS8(src);
		const u16 ping = netbufReadU16(src);
		const char *name = netbufReadStr(src);
		const u8 ready = netbufReadU8(src); // fojo (proto 91)
		const u8 captain = netbufReadU8(src); // fojo (proto 97)
		if (i < NET_MAX_CLIENTS) {
			lb.clients[i].captain = captain <= NETCAPTAIN_STANDING ? captain : NETCAPTAIN_NONE;
			lb.clients[i].id = id;
			lb.clients[i].seat = seat;
			lb.clients[i].ping = ping;
			lb.clients[i].ready = ready ? 1 : 0;
			strncpy(lb.clients[i].name, name ? name : "", NET_MAX_NAME - 1);
			lb.clients[i].name[NET_MAX_NAME - 1] = '\0';
			lb.numclients++;
		}
	}

	// fojo (proto 97)
	lb.mode = netbufReadU8(src);
	lb.rights = netbufReadU8(src);
	lb.unlocked = netbufReadU32(src);
	for (s32 i = 0; i < 3; i++) {
		lb.options[i] = netbufReadU8(src);
	}
	lb.next = -1;
	if (lb.mode == NETLOBBY_ARENA) {
		lb.next = netbufReadS16(src);
		lb.numsims = netbufReadU8(src);
		lb.simdiff = netbufReadU8(src);
		const u8 nm = netbufReadU8(src);
		for (s32 i = 0; i < nm; i++) {
			const char *name = netbufReadStr(src);
			if (i < NETLOBBY_MATCHES) {
				snprintf(lb.matches[i], sizeof(lb.matches[i]), "%s", name ? name : "");
				lb.nummatches++;
			}
		}
		if (lb.next >= lb.nummatches) {
			lb.next = -1;
		}
	} else {
		lb.mode = NETLOBBY_TEAM;
		// fojo (proto 100)
		const u8 ni = netbufReadU8(src);
		for (s32 i = 0; i < ni; i++) {
			const u8 weaponnum = netbufReadU8(src);
			const s8 holder = netbufReadS8(src);
			if (lb.numitems < NETLOBBY_ITEMS) {
				lb.items[lb.numitems] = weaponnum;
				lb.holders[lb.numitems] = (holder >= 0 && holder < MAX_PLAYERS) ? holder : -1;
				lb.numitems++;
			}
		}
	}

	if (src->error) {
		return src->error;
	}
	if (g_NetMode != NETMODE_CLIENT) {
		return 0; // the host builds its own
	}
	lb.valid = 1;
	g_NetTeamLobby = lb;
	g_NetHostGhost = hostghost ? 1 : 0;
	return 0;
}
