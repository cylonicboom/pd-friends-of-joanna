/**
 * fojo: Team Missions over the wire.
 *
 * Kai's campaign co-op (netCoopEnterStage) seats N players as a single coop
 * buddy slot. fojo's Team Missions have roles per slot (g_Vars.playerroles[]:
 * operative, coop, anti) and their own player model (fojo-coop-players), so
 * a team stage start ships the roles manifest and every machine runs the same
 * accept path the Team Missions menu runs (menuhandlerAcceptMission's isteam
 * branch).
 *
 * Wire playernum is the dense g_Vars.players[] index; roles[playernum] is the
 * seat's role. The host is playernum 0. Exactly one seat is the operative and
 * it can be any seat (netTeamNormaliseRoles); playermgrResetTeamPlayers points
 * bondplayernum at it. The host's seat always has a role - it is a player
 * until the server seat (PLAYERROLE_SERVER) lands.
 *
 * CLI (host):
 *   --team <solostageindex>     arm a team mission start (0 = Defection)
 *   --team-roles b,c,a,n        role per wire slot: b=operative c=coop a=anti n=none
 *   --team-diff <0..3>          difficulty (DIFF_A..DIFF_PD)
 *   --no-unlock-all             a dedicated server: go by this server's save
 *                               instead of unlocking everything (the default,
 *                               ini Net.Server.UnlockAll=1)
 *   --team-wait <n>             start once n remote clients sit in the lobby
 *                               (default: number of non-none roles minus the host)
 *
 * Also the direct boot for a CLI-latched session (netDedicatedBootTick): no
 * agent file, no menus — gamefile defaults, mpInit, then host or join.
 */
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "types.h"
#include "seatprofile.h"
#include "constants.h"
#include "data.h"
#include "bss.h"
#include "game/gamefile.h"
#include "game/pak.h"
#include "game/pdmode.h"
#include "game/title.h"
#include "game/lv.h"
#include "game/objectives.h"
#include "game/options.h"
#include "lib/joy.h"
#include "input.h"
#include "lib/anim.h"
#include "game/playermgr.h"
#include "game/tmbuddy.h"
#include "mod.h"
#include "game/mplayer/mplayer.h"
#include "lib/main.h"
#include "system.h"
#include "game/mainmenu.h"
#include "game/menu.h"
#include "game/filemgr.h"
#include "game/loadout.h"
#include "game/bondgun.h"
#include "mpk.h"
#include "net/net.h"
#include "net/netmsg.h"
#include "net/netenet.h"
#include "prof.h"

s32 g_NetTeamStageIndex = -1;
s32 g_NetTeamDifficulty = DIFF_A;
s32 g_NetTeamWait = -1;
static void netTeamSeatedRoles(u8 *roles); // the seats a start fills, both ways in
s32 g_NetTeamArmed = 0; // --team given: netTeamServerTick auto-starts at --team-wait. the window never sets it.
u8 g_NetTeamRoles[MAX_PLAYERS] = { PLAYERROLE_BOND, PLAYERROLE_COOP, PLAYERROLE_NONE, PLAYERROLE_NONE };
char g_NetTeamRolesCfg[16] = "b,c,n,n";
s32 g_NetTeamBuddies = 0; // Perfect Buddies a start seats after the people (Net.Team.Buddies)
u32 g_NetTeamBuddyOps[MAX_SEATS - 1]; // who each buddy is, by modOperativeHash; 0 = rolled at start
static void netTeamSeatedBuddyOps(const u8 *roles, u32 *ops); // the lobby's picks on the seats a start fills

extern s32 g_MainChangeToStageNum; // pdmain.c

static u32 s_teamArmedTick = 0;

static s32 netTeamRoleCount(const u8 *roles)
{
	s32 n = 0;
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (roles[i] != PLAYERROLE_NONE) {
			n++;
		}
	}
	return n;
}

static u8 netTeamParseRole(char c)
{
	switch (c) {
	case 'b': case 'B': case 'o': case 'O': return PLAYERROLE_BOND;
	case 'c': case 'C': return PLAYERROLE_COOP;
	case 'a': case 'A': return PLAYERROLE_ANTI;
	default: return PLAYERROLE_NONE;
	}
}

static void netTeamParseRoles(const char *roles)
{
	s32 slot = 0;
	for (const char *p = roles; *p && slot < MAX_PLAYERS; p++) {
		if (*p == ',' || *p == ' ') {
			continue;
		}
		g_NetTeamRoles[slot++] = netTeamParseRole(*p);
	}
	while (slot < MAX_PLAYERS) {
		g_NetTeamRoles[slot++] = PLAYERROLE_NONE;
	}
	netTeamNormaliseRoles(g_NetTeamRoles);
}

/**
 * Exactly one operative, anywhere: the first 'b' wins and any later one
 * becomes co-op; with none, seat 0 is the operative. The host's seat (0)
 * never goes empty - it is a player - so a 'n' there becomes co-op.
 */
void netTeamNormaliseRoles(u8 *roles)
{
	s32 bond = -1;
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (roles[i] != PLAYERROLE_BOND) {
			continue;
		}
		if (bond < 0) {
			bond = i;
		} else {
			roles[i] = PLAYERROLE_COOP;
		}
	}
	if (bond < 0) {
		roles[0] = PLAYERROLE_BOND;
	} else if (roles[0] == PLAYERROLE_NONE) {
		roles[0] = PLAYERROLE_COOP;
	}
}


void netTeamRolesFromCfg(void)
{
	if (g_NetTeamRolesCfg[0]) {
		netTeamParseRoles(g_NetTeamRolesCfg);
	}
}

void netTeamRolesToCfg(void)
{
	static const char letters[] = { 'n', 'c', 'a', 'b' }; // PLAYERROLE_NONE..BOND
	char *p = g_NetTeamRolesCfg;
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (i) {
			*p++ = ',';
		}
		*p++ = letters[g_NetTeamRoles[i] & 3];
	}
	*p = '\0';
}

void netTeamInitFromArgs(void)
{
	// pd.ini first, so the window opens on what the host last used; the
	// flags below override it for a CLI run
	netTeamRolesFromCfg();

	const s32 idx = sysArgGetInt("--team", -1);
	if (idx < 0) {
		return;
	}
	if (idx >= NUM_SOLOSTAGES) {
		sysLogPrintf(LOG_ERROR, "NET: --team %d out of range (0..%d)", idx, NUM_SOLOSTAGES - 1);
		return;
	}
	g_NetTeamStageIndex = idx;
	g_NetTeamArmed = 1;

	const s32 diff = sysArgGetInt("--team-diff", DIFF_A);
	g_NetTeamDifficulty = (diff < DIFF_A) ? DIFF_A : (diff > DIFF_PD) ? DIFF_PD : diff;

	const char *roles = sysArgGetString("--team-roles");
	if (roles && roles[0]) {
		netTeamParseRoles(roles); // one operative, any seat (netTeamNormaliseRoles)
	}

	g_NetTeamWait = sysArgGetInt("--team-wait", netTeamRoleCount(g_NetTeamRoles) - 1);
	if (g_NetTeamWait < 0) {
		g_NetTeamWait = 0;
	}

	// fojo: only an explicit --team-wait arms the one-shot count start (the
	// harness); otherwise --team just picks the stage and the hub ready-up
	// starts it (netTeamReadyTick)
	if (!sysArgCheck("--team-wait")) {
		g_NetTeamArmed = 0;
	}

	sysLogPrintf(LOG_NOTE, "NET: team mission %s: stage index %d diff %d roles {%d,%d,%d,%d} wait %d",
			g_NetTeamArmed ? "armed" : "picked, starts when everyone is ready",
			g_NetTeamStageIndex, g_NetTeamDifficulty,
			g_NetTeamRoles[0], g_NetTeamRoles[1], g_NetTeamRoles[2], g_NetTeamRoles[3], g_NetTeamWait);
}

/**
 * Both ends. The Team Missions accept, minus the menu: roles in, numbers reset
 * and re-derived from the roles, player count from the roles, stage change.
 * stageindex is the solo stage index (g_SoloStages).
 */
void netTeamEnterStage(s32 stageindex, s32 difficulty, const u8 *roles, const u32 *buddyops)
{
	if (stageindex < 0 || stageindex >= NUM_SOLOSTAGES) {
		sysLogPrintf(LOG_ERROR, "NET: netTeamEnterStage bad stage index %d", stageindex);
		return;
	}

	netCoopResetStageState();

	// still in the hub, slot 0 still ours: the profile restored after the
	// mission (and saved) is the one in it now, not the one we joined with
	netSnapshotLocalProfile();

	// fojo: the ready-up is per lobby visit
	for (s32 i = 0; i < NET_MAX_CLIENTS + 1; i++) {
		g_NetClients[i].ready = 0;
	}

	g_MissionConfig.isteam = true;
	g_MissionConfig.iscoop = false;
	g_MissionConfig.isanti = false;
	g_MissionConfig.pdmode = true; // players must explicitly join (the hub sets this too)
	// the knobs the Team Missions menu resolves on accept
	// (menuhandlerTeamStartMission). without this the f32s were whatever
	// was there - 0 on a CLI boot - and chrDamage divided by it: inf damage,
	// a dead chr the moment anything hit it, and a NaN that poisoned every
	// SVC_PROP_MOVE packet it rode in.
	g_MissionConfig.pdmodehealthf = func0f1036ac(g_MissionConfig.pdmodehealth, PDMODEPROP_HEALTH);
	g_MissionConfig.pdmodedamagef = func0f1036ac(g_MissionConfig.pdmodedamage, PDMODEPROP_DAMAGE);
	g_MissionConfig.pdmodeaccuracyf = func0f1036ac(g_MissionConfig.pdmodeaccuracy, PDMODEPROP_ACCURACY);
	g_MissionConfig.difficulty = difficulty;
	g_MissionConfig.stageindex = stageindex;
	g_MissionConfig.stagenum = g_SoloStages[stageindex].stagenum;

	// coop/anti numbers back to -1 so playermgrResetTeamPlayers derives them
	// from the roles (it only assigns a number that is still < 0)
	playermgrDisableTeamPlayers(false);
	// every seat comes off the wire (proto 102): the people's, then the
	// Perfect Buddies' after them. this machine's own Team Missions menu
	// (its buddy seats, who they were) must not leak into the room.
	for (s32 i = 0; i < MAX_SEATS; i++) {
		u8 role = roles[i];
		if (role > PLAYERROLE_BUDDY || (i >= MAX_PLAYERS && role != PLAYERROLE_BUDDY)) {
			role = PLAYERROLE_NONE;
		}
		g_Vars.playerroles[i] = role;
		// who the buddy is: the lobby's pick on the host, the host's roll on a
		// client. A hash this roster lacks (or 0) rolls one here, which only
		// the host ever does - it sends what it rolled.
		g_Vars.buddyoperative[i] = (role == PLAYERROLE_BUDDY && buddyops && buddyops[i])
			? modOperativeIndexForHash(buddyops[i]) : -1;
	}
	// no operative in what arrived: playermgrResetTeamPlayers falls back to seat 0

	titleSetNextStage(g_MissionConfig.stagenum);
	playermgrResetTeamPlayers();
	// as the Team Missions accept does it (mainmenu.c): the buddies are the
	// buddy seats. Both ends count them; only the host spawns them (player.c)
	g_Vars.numaibuddies = playermgrCountBuddySeats();
	tmBuddySettleSeats();
	setNumPlayers(getNumTeamPlayerRoleAssignments());
	lvSetDifficulty(difficulty);
	titleSetNextMode(TITLEMODE_SKIP);

	sysLogPrintf(LOG_NOTE, "NET: team mission enter: stage 0x%02x (index %d) diff %d roles {%d,%d,%d,%d,%d,%d} players %d buddies %d bond=%d coop=%d anti=%d",
			g_MissionConfig.stagenum, stageindex, difficulty,
			g_Vars.playerroles[0], g_Vars.playerroles[1], g_Vars.playerroles[2], g_Vars.playerroles[3],
			g_Vars.playerroles[4], g_Vars.playerroles[5],
			getNumTeamPlayerRoleAssignments(), g_Vars.numaibuddies,
			g_Vars.bondplayernum, g_Vars.coopplayernum, g_Vars.antiplayernum);

	mainChangeToStage(g_MissionConfig.stagenum);
}

/**
 * Both ends, once a second from netEndFrame: the state a test plan reads.
 * One `team` line per seat: role, pos, dead, lives, and the stage/tickmode
 * header so a reader can tell cutscene from gameplay.
 */
void netTeamDiagTick(void)
{
	// once a second. the net tick can step by more than one per frame (a
	// slow host under xvfb), so key on the second boundary being crossed
	// rather than on an exact remainder, or the host logs only some seconds.
	static u32 lastsec = 0xffffffffu;
	u32 sec = g_NetTick / 60u;
	if (!g_NetMode) {
		lastsec = 0xffffffffu;
		return;
	}
	if (sec == lastsec) {
		return;
	}
	lastsec = sec;
	// zone profiler, when on: the last complete frame's table as one line per
	// seat column that carries anything - zone=self_us/incl_us/calls/count
	if (g_ProfOn) {
		const struct profcell *cells = profLastFrame();
		const double tous = 1000000.0 / (double)profTicksPerSecond();
		for (s32 st = 0; st < PROF_SEATS; st++) {
			char line[2048];
			s32 n = 0;
			s32 used = 0;
			for (s32 z = 0; z < PROF_ZONE_COUNT && n < (s32)sizeof(line) - 64; z++) {
				const struct profcell *c = &cells[z * PROF_SEATS + st];
				if (!c->calls && !c->count) {
					continue;
				}
				used = 1;
				n += snprintf(line + n, sizeof(line) - n, " %s=%.0f/%.0f/%u/%u", profZoneName(z),
						(double)c->self * tous, (double)c->incl * tous, c->calls, c->count);
			}
			if (used) {
				netDiagLogf("prof", "seat=%d%s", st == PROF_SEAT_NONE ? -1 : st, line);
			}
		}
	}
	// objs: one character per objective as this machine has it - 0 incomplete,
	// 1 complete, 2 failed, - not asked at this difficulty. the harness
	// compares the string across machines (tools/nettest, "objectives agree")
	char objs[12];
	s32 nobj = 0;
	if (g_MissionConfig.isteam && g_StageNum != STAGE_CITRAINING && g_StageNum != STAGE_TITLE) {
		const s32 count = objectiveGetCount();
		for (; nobj < count && nobj < (s32)sizeof(objs) - 1; nobj++) {
			if (!((1 << lvGetDifficulty()) & objectiveGetDifficultyBits(nobj))) {
				objs[nobj] = '-';
			} else {
				const s32 st = objectiveCheck(nobj);
				objs[nobj] = st == OBJECTIVE_COMPLETE ? '1' : st == OBJECTIVE_FAILED ? '2' : '0';
			}
		}
	}
	objs[nobj] = '\0';
	netDiagLogf("team", "stage=0x%02x tickmode=%d cutscene=%d lvframe60=%d players=%d bond=%d coop=%d anti=%d isteam=%d endscreen=%d csanim=%d csframe=%d ghost=%d objs=%s flags=0x%08x",
			g_StageNum, g_Vars.tickmode, g_Vars.in_cutscene, g_Vars.lvframe60, PLAYERCOUNT(),
			g_Vars.bondplayernum, g_Vars.coopplayernum, g_Vars.antiplayernum, g_MissionConfig.isteam, g_MainIsEndscreen,
			g_CutsceneAnimNum, g_CutsceneCurAnimFrame60, g_NetHostGhost, nobj ? objs : "none", g_StageFlags);
	// the lobby as this machine has it (proto 97): the harness checks that a
	// captain is marked, that the rights arrive, and what the arena will run
	if (g_NetTeamLobby.valid) {
		const struct netteamlobby *lb = &g_NetTeamLobby;
		s32 readies = 0;
		for (s32 i = 0; i < lb->numclients; i++) {
			readies += lb->clients[i].ready ? 1 : 0;
		}
		netDiagLogf("lobby", "mode=%d rights=0x%02x captain=%d local=0x%02x clients=%d ready=%d next=%d sims=%d simdiff=%d matches=%d unlocked=0x%08x",
				lb->mode, lb->rights, netLobbyLocalCaptain(), netLobbyLocalRights(), lb->numclients, readies,
				(s32)lb->next, lb->numsims, lb->simdiff, lb->nummatches, lb->unlocked);
	}
	// slot 0, where the local player's file lives: its name, its file (no
	// fileid or serial 0xffff = nothing to save into), its operative pick (the
	// hub's typing scene wears it) and its totals. The harness checks a net
	// boot came up as its own profile and that a match's stats reached it.
	{
		const struct mpplayerconfig *p0 = &g_PlayerConfigsArray[0];
		char name[sizeof(p0->base.name) + 1];
		u32 n = 0;
		for (; n < sizeof(p0->base.name) && p0->base.name[n] && p0->base.name[n] != '\n'; n++) {
			name[n] = (p0->base.name[n] == ' ' || p0->base.name[n] == ',') ? '_' : p0->base.name[n];
		}
		name[n] = '\0';
		netDiagLogf("profile", "name=%s fileid=0x%x serial=0x%x agent=%d played=%u kills=%u deaths=%u",
				n ? name : "-", p0->fileguid.fileid, p0->fileguid.deviceserial, p0->teamagentindex,
				p0->gamesplayed, p0->kills, p0->deaths);
	}
	for (s32 i = 0; i < g_NetMaxClients; i++) {
		struct netclient *cl = &g_NetClients[i];
		if (cl->state) {
			s32 slot = -1;
			for (s32 p = 0; p < MAX_PLAYERS; p++) {
				if (cl->player && g_Vars.players[p] == cl->player) {
					slot = p;
				}
			}
			char shortpk[12];
			netPkShort(cl->haspk ? cl->pk : NULL, shortpk);
			netDiagLogf("netcl", "id=%d state=%d playernum=%d boundslot=%d local=%d agent=%d held=%d joinid=%u account=%s uuid=%s owned=%d pk=%s standing=%d head=%d body=%d captain=%d", cl->id, cl->state, cl->playernum, slot, cl == g_NetLocalClient, cl->settings.teamagentindex, cl->verifyheld, cl->joinid, cl->account[0] ? cl->account : "-", cl->uuid[0] ? cl->uuid : "-", cl->uuidowned, shortpk, g_NetMode == NETMODE_SERVER ? netCaptainIsStanding(cl) : 0, cl->settings.headnum, cl->settings.bodynum, netCaptainRights(cl));
		}
	}
	for (s32 i = 0; i < PLAYERCOUNT(); i++) {
		struct player *pl = g_Vars.players[i];
		if (!pl) {
			continue;
		}
		s32 pad = optionsGetContpadNum1(g_Vars.playerstats[i].mpindex);
		netDiagLogf("seat", "i=%d role=%d remote=%d client=%d pos=(%.1f,%.1f,%.1f) dead=%d lives=%d health=%.2f hidden=%d ucmd=0x%08x go=%.2f/%.2f pad=%d stick=%d/%d mode=%d agent=%d",
				i, g_Vars.playerroles[i], (s32)pl->isremote, pl->client ? (s32)pl->client->id : -1,
				pl->prop ? pl->prop->pos.x : 0.0f, pl->prop ? pl->prop->pos.y : 0.0f, pl->prop ? pl->prop->pos.z : 0.0f,
				(s32)pl->isdead, pl->livesremaining, pl->bondhealth,
				(pl->prop && pl->prop->chr && (pl->prop->chr->chrflags & CHRCFLAG_HIDDEN)) ? 1 : 0, pl->ucmd,
				pl->speedforwards, pl->speedsideways, pad,
				pl->isremote ? 0 : joyGetStickX(pad), pl->isremote ? 0 : joyGetStickY(pad),
				optionsGetControlMode(g_Vars.playerstats[i].mpindex),
				g_PlayerConfigsArray[g_Vars.playerstats[i].mpindex].teamagentindex);
	}
	// the chr roster once per stage, the second gameplay starts: chrnum,
	// syncid, hidden, pos - so a chr one end never spawned is a diff away
	{
		static s32 rosterstage = -1;
		if (g_Vars.tickmode == TICKMODE_NORMAL && rosterstage != g_StageNum && chrsGetNumSlots() > 0) {
			rosterstage = g_StageNum;
			for (s32 i = 0; i < chrsGetNumSlots(); i++) {
				struct chrdata *chr = chrslotGet(i);
				if (chr->chrnum < 0) {
					continue;
				}
				netDiagLogf("chr", "chrnum=0x%x sid=%u prop=%d hidden=%d pos=(%.0f,%.0f,%.0f)",
						chr->chrnum, chr->prop ? chr->prop->syncid : 0, chr->prop != NULL,
						(chr->chrflags & CHRCFLAG_HIDDEN) ? 1 : 0,
						chr->prop ? chr->prop->pos.x : 0.0f, chr->prop ? chr->prop->pos.y : 0.0f,
						chr->prop ? chr->prop->pos.z : 0.0f);
			}
		}
	}
	// replicated chr anims (the bug where the guards forget how to walk):
	// what each synced NPC is playing, so the verdict can pair host and
	// client by syncid - looping agreement, and a client cycle parked on
	// its last frame while the host's still loops. Capped per second.
	if (g_Vars.tickmode == TICKMODE_NORMAL && chrsGetNumSlots() > 0) {
		s32 logged = 0;
		for (s32 i = 0; i < chrsGetNumSlots() && logged < 32; i++) {
			struct chrdata *chr = chrslotGet(i);
			if (chr->chrnum < 0 || !chr->prop || chr->prop->type != PROPTYPE_CHR || !chr->prop->syncid
					|| !chr->model || !chr->model->anim || chr->model->anim->animnum <= 0) {
				continue;
			}
			const struct anim *anim = chr->model->anim;
			netDiagLogf("canim", "sid=%u anim=%d frame=%.1f speed=%.2f loop=%d lf=%.0f end=%.0f n=%d act=%d err=%.1f",
					chr->prop->syncid, anim->animnum, anim->frame, anim->speed, anim->looping ? 1 : 0,
					anim->loopframe, anim->endframe, animGetNumFrames(anim->animnum), chr->actiontype,
					g_NetMode == NETMODE_CLIENT ? netChrAnimLastErr(chr) : 0.0f);
			logged++;
		}
	}
	// the client's soft frame correction over the last second: how many
	// same-anim frames it judged, nudged, re-seeded, and the mean error
	if (g_NetMode == NETMODE_CLIENT) {
		netDiagLogf("canimfix", "on=%d samples=%u nudges=%u snaps=%u restarts=%u meanerr=%.2f",
				g_NetAnimCorrect, g_NetAnimStatSamples, g_NetAnimStatNudges, g_NetAnimStatSnaps, g_NetAnimStatRestarts,
				g_NetAnimStatSamples ? g_NetAnimStatErrSum / (f32)g_NetAnimStatSamples : 0.0f);
		g_NetAnimStatSamples = g_NetAnimStatNudges = g_NetAnimStatSnaps = g_NetAnimStatRestarts = 0;
		g_NetAnimStatErrSum = 0;
	}
	// objs a script is animating (the cutscene choreography: the jumpship,
	// the sky traffic) - whether each end has them, where, and enabled
	for (s32 i = 0; g_Vars.props && i < g_Vars.maxprops; i++) {
		struct prop *prop = &g_Vars.props[i];
		struct defaultobj *obj = prop->obj;
		if (prop->type != PROPTYPE_OBJ || !obj || !obj->model || !obj->model->anim) {
			continue;
		}
		netDiagLogf("aobj", "idx=%d sid=%u model=%d pos=(%.0f,%.0f,%.0f) room=%d pflags=0x%02x active=%d hidden=0x%08x f3=0x%08x anim=%d frame=%.1f",
				i, prop->syncid, obj->modelnum, prop->pos.x, prop->pos.y, prop->pos.z, prop->rooms[0],
				prop->flags, prop->active, obj->hidden, obj->flags3,
				obj->model->anim->animnum, obj->model->anim->frame);
	}
	// whose file each config slot carries, and which ini section its Game
	// options and binds go through - what the Fojo Options window shows
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		const struct mpplayerconfig *cfg = &g_PlayerConfigsArray[i];
		// prof0: this slot reads the extended profile slot 0's file has
		// (the local player's, under net); away: the local pawn sits here
		netDiagLogf("file", "i=%d guid=%x-%x cfgidx=%d slug=%s showname=%d prof0=%d away=%d fovy=%.1f",
				i, cfg->fileguid.deviceserial, cfg->fileguid.fileid, cfg->configindex, seatProfileSlug(i),
				cfg->showplayername ? (s32)*cfg->showplayername : -1,
				cfg->showplayername && cfg->showplayername == g_PlayerConfigsArray[0].showplayername,
				netLocalSeatAway() == i, g_PlayerExtCfg[i].fovy);
	}
}

/**
 * Host, once per frame from netEndFrame. Waits in the hub for --team-wait
 * remote clients to reach the lobby, then starts the armed team mission.
 */
static void netTeamPostMissionTick(void);
static void netTeamReadyTick(void);

void netTeamServerTick(void)
{
	if (g_NetMode != NETMODE_SERVER) {
		return;
	}
	netTeamPostMissionTick();
	if (!g_NetTeamArmed) {
		netTeamReadyTick();
		return;
	}
	if (g_NetTeamStageIndex < 0) {
		return;
	}
	if (g_StageNum != STAGE_CITRAINING || g_MainChangeToStageNum >= 0) {
		return;
	}

	s32 remotes = 0;
	for (s32 i = 0; i < g_NetMaxClients; i++) {
		struct netclient *cl = &g_NetClients[i];
		if (cl != g_NetLocalClient && cl->state >= CLSTATE_LOBBY) {
			remotes++;
		}
	}

	if (remotes < g_NetTeamWait) {
		if (s_teamArmedTick) {
			sysLogPrintf(LOG_NOTE, "NET: team start cancelled (%d/%d clients)", remotes, g_NetTeamWait);
			s_teamArmedTick = 0;
		}
		return;
	}

	if (s_teamArmedTick == 0) {
		s_teamArmedTick = g_NetTick + 60u;
		sysLogPrintf(LOG_NOTE, "NET: %d/%d clients in lobby, team start in 1s", remotes, g_NetTeamWait);
		return;
	}

	if (g_NetTick < s_teamArmedTick) {
		return;
	}

	// the same seating as the window's start: only the clients in the lobby
	// get their seat's role, the rest are PLAYERROLE_NONE. One start per arm.
	u8 roles[MAX_SEATS];
	u32 ops[MAX_SEATS];
	netTeamSeatedRoles(roles);
	netTeamSeatedBuddyOps(roles, ops);
	const s32 idx = g_NetTeamStageIndex;
	g_NetTeamArmed = 0; // one start per arm; the stage stays selected for the lobby window
	s_teamArmedTick = 0;
	netTeamEnterStage(idx, g_NetTeamDifficulty, roles, ops);
}

/**
 * Direct boot for a CLI-latched session (--host / --connect). Kai's
 * netDedicatedBootTick, minus the Combat Sim lobby entry: fojo hosts straight
 * into the hub and waits there (netTeamServerTick). Called from
 * playerTickPauseMenu's MENUROOT_FILEMGR case in place of the agent file
 * select. False = pak still preparing, retry next frame.
 */
s32 netDedicatedBootTick(void)
{
	static s32 initdone = 0;

	if (!pakIsGamepakReady()) {
		return false;
	}

	if (!initdone) {
		const char *query;
		s8 device;

		gamefileLoadDefaults(&g_GameFile);
		strcpy(g_GameFile.name, "PD");
		netTeamApplySaveFlags();

		mpInit(true);
		initdone = 1;

		// mpInit just put every seat back to its defaults - including a
		// --player the hub's own default-profile try (menutick) may already
		// have loaded into slot 0 a frame earlier. Load it again below.
		filemgrForgetDefaultProfile(0);

		for (s32 i = 1; i < MAX_PLAYERS; i++) {
			if (mpkPlayerArg(i, &device, &query)) {
				sysLogPrintf(LOG_WARNING, "NET: --player for seat %d ignored: under netplay only the local player (the first --player) is seated", i + 1);
			}
		}
	}

	// the local player's own profile (--player, else Game.DefaultProfile), in
	// config slot 0 on host and client alike - netClientReadConfig(
	// g_NetLocalClient, 0) is what goes on the wire. Never the other slots: on
	// the host they hold the remotes' names (netPlayersAllocate,
	// netCoopSeatClient), and a profile there would be saved under them.
	// A dedicated server is nobody's own machine: only an explicit --player
	// seats it (a Combat Simulator one gives slot 0 to the first client).
	if ((g_NetDedicatedMode ? filemgrTryLoadPlayerArg(0) : filemgrTryLoadOwnProfile(0)) == 2) {
		return false; // its pak is still coming up
	}

	// the Reality this machine saves into: Game.DefaultReality, when the game
	// pak has one by that name. Without it the session runs on the unsaved
	// defaults above, and the endscreen's save has no file to go to.
	if (filemgrTryLoadDefaultReality() == 2) {
		return false;
	}


	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (g_PlayerConfigsArray[i].base.name[0] == '\0') {
			sprintf(g_PlayerConfigsArray[i].base.name, "Player %d\n", i + 1);
		}
		// fojo: the extended profile pointers (handicap, classic sight, ...)
		// are bound when a seat picks a file in the menus. No menus here, so
		// bind every seat to its stand-in now - chrDamage derefs handicap.
		iniRegisterPlayerSave(&g_PlayerConfigsArray[i].fileguid, 1, i);
	}

	// --team-agent N: the local player's Team Operative carousel pick, for a
	// headless run with no menus (and the harness, which needs picks that
	// differ per machine to prove they cross the wire). After the binding
	// above, which sets an unsaved profile's pick to its slot number.
	{
		const s32 agent = sysArgGetInt("--team-agent", -1);
		if (agent >= 0) {
			g_PlayerConfigsArray[0].teamagentindex = agent;
		}
	}

	if (g_NetJoinLatch) {
		g_NetJoinLatch = false;
		g_NetHostLatch = false;
		if (netStartClient(g_NetLastJoinAddr) != 0) {
			sysLogPrintf(LOG_ERROR, "NET: join to %s failed at boot", g_NetLastJoinAddr);
		}
	} else if (g_NetHostLatch) {
		g_NetHostLatch = false;
		if (netStartServer(g_NetServerPort, g_NetMaxClients) != 0) {
			sysLogPrintf(LOG_ERROR, "NET: host on port %d failed at boot", g_NetServerPort);
		}
	}

	return true;
}

/* ------------------------------------------------------------------------
 * The lobby, for the window (imgui_netplay.cpp). Host builds, broadcasts;
 * client reads. Seats follow netPlayersAllocate's order exactly: host 0,
 * then every non-spectator client in table order, so what the lobby shows
 * is what SVC_STAGE_START will seat.
 * ---------------------------------------------------------------------- */

struct netteamlobby g_NetTeamLobby;

static u32 s_lobbyLastSentTick = 0;
static u8 s_lobbyDirty = 1;

static s32 netTeamInHub(void)
{
	return g_StageNum == STAGE_CITRAINING && g_MainChangeToStageNum < 0;
}

void netTeamLobbyBuild(void)
{
	struct netteamlobby *lb = &g_NetTeamLobby;
	s32 seat = 0;

	if (g_NetMode != NETMODE_SERVER) {
		return;
	}

	memset(lb, 0, sizeof(*lb));
	lb->valid = 1;
	lb->stageindex = (s8)g_NetTeamStageIndex;
	lb->difficulty = (u8)g_NetTeamDifficulty;
	memcpy(lb->roles, g_NetTeamRoles, sizeof(lb->roles));
	lb->numbuddies = (u8)g_NetTeamBuddies;
	memcpy(lb->buddyops, g_NetTeamBuddyOps, sizeof(lb->buddyops));

	for (s32 i = 0; i < g_NetMaxClients && lb->numclients < NET_MAX_CLIENTS; i++) {
		struct netclient *cl = &g_NetClients[i];
		if (cl->state < CLSTATE_LOBBY) {
			continue;
		}
		struct netteamlobbyclient *out = &lb->clients[lb->numclients++];
		out->id = (u8)cl->id;
		out->ping = (u16)(cl->peer ? cl->peer->roundTripTime : 0u);
		out->ready = cl->ready;
		out->captain = (u8)netCaptainRights(cl);
		strncpy(out->name, cl->settings.name, NET_MAX_NAME - 1);
		out->name[NET_MAX_NAME - 1] = '\0';
		if (cl->is_spectator || seat >= MAX_PLAYERS) {
			out->seat = -1;
		} else {
			out->seat = (s8)seat++;
		}
	}

	// proto 97: what a captain's controls need, and the arena's half
	lb->rights = netLobbyRightsMask();
	for (s32 i = 0; i < NUM_SOLOSTAGES && i < 32; i++) {
		if (netTeamStageUnlocked(i)) {
			lb->unlocked |= 1u << i;
		}
	}
	lb->options[0] = g_MissionConfig.pdmodehealth;
	lb->options[1] = g_MissionConfig.pdmodedamage;
	lb->options[2] = g_MissionConfig.pdmodeaccuracy;
	lb->next = -1;
	if (netArenaIsServer()) {
		netArenaLobbyFill(lb);
	} else {
		// proto 100: the mission's items and their holders
		netTeamLoadoutSync();
		if (g_NetTeamStageIndex >= 0 && g_NetTeamStageIndex < NUM_SOLOSTAGES
				&& g_Loadout.stagenum == g_SoloStages[g_NetTeamStageIndex].stagenum) {
			for (s32 i = 0; i < g_Loadout.numitems && i < NETLOBBY_ITEMS; i++) {
				lb->items[i] = (u8)g_Loadout.weaponnums[i];
				lb->holders[i] = g_Loadout.holders[i];
				lb->numitems++;
			}
		}
	}
}

static s32 netTeamLobbyChanged(const struct netteamlobby *a, const struct netteamlobby *b)
{
	if (a->stageindex != b->stageindex || a->difficulty != b->difficulty
			|| a->numclients != b->numclients
			|| memcmp(a->roles, b->roles, sizeof(a->roles)) != 0
			|| a->mode != b->mode || a->rights != b->rights || a->unlocked != b->unlocked
			|| memcmp(a->options, b->options, sizeof(a->options)) != 0
			|| a->next != b->next || a->numsims != b->numsims || a->simdiff != b->simdiff
			|| a->nummatches != b->nummatches
			|| memcmp(a->matches, b->matches, sizeof(a->matches)) != 0
			|| a->numitems != b->numitems
			|| memcmp(a->items, b->items, sizeof(a->items)) != 0
			|| memcmp(a->holders, b->holders, sizeof(a->holders)) != 0) {
		return 1;
	}
	for (s32 i = 0; i < a->numclients; i++) {
		if (a->clients[i].id != b->clients[i].id || a->clients[i].seat != b->clients[i].seat
				|| a->clients[i].captain != b->clients[i].captain
				|| strcmp(a->clients[i].name, b->clients[i].name) != 0) {
			return 1;
		}
	}
	return 0;
}

static void netServerUnlockTick(void); // below, with netTeamStageUnlocked

void netTeamLobbyTick(void)
{
	netCaptainVoteTick();

	if (g_NetMode != NETMODE_SERVER) {
		return;
	}

	netServerUnlockTick();

	struct netteamlobby prev = g_NetTeamLobby;
	netTeamLobbyBuild();
	if (netTeamLobbyChanged(&prev, &g_NetTeamLobby)) {
		s_lobbyDirty = 1;
	}

	if (!s_lobbyDirty && g_NetTick - s_lobbyLastSentTick < 60u) {
		return;
	}

	s32 anyone = 0;
	for (s32 i = 0; i < g_NetMaxClients; i++) {
		struct netclient *cl = &g_NetClients[i];
		if (cl != g_NetLocalClient && cl->state >= CLSTATE_LOBBY && cl->peer) {
			anyone = 1;
			break;
		}
	}
	s_lobbyDirty = 0;
	s_lobbyLastSentTick = g_NetTick;
	if (!anyone) {
		return;
	}

	netbufStartWrite(&g_NetMsgRel);
	netmsgSvcTeamLobbyWrite(&g_NetMsgRel);
	netSend(NULL, &g_NetMsgRel, true, NETCHAN_CONTROL);
}

/**
 * The Team Missions menu's rule (menuhandlerMissionList): a campaign row is
 * reachable while every row before it is complete on some difficulty (solo
 * best time or a team completion); the special assignments after Skedar
 * Ruins open as getNumUnlockedSpecialStages says, in func0f104720's order.
 */
// missions a crew earned on this server by beating the one before
// (netTeamEndscreenAsk): a bit per g_SoloStages row. A dedicated host's game
// file never learns of it - nobody plays there, and its endscreen saves
// nothing - so on a dedicated server the bits are kept in its pd.ini
// (Net.Team.Earned, in the save dir) and written the moment one is earned: a
// lobby that goes by its own progress (--no-unlock-all) still has it after a
// restart. A listen host keeps them for the session only; its own save is
// what its endscreen writes.
u32 g_NetTeamEarned = 0;
#define s_teamEarned g_NetTeamEarned

static void netTeamEarn(s32 stageindex)
{
	if (stageindex < 0 || stageindex >= NUM_SOLOSTAGES || (s_teamEarned & (1u << stageindex))) {
		return;
	}
	s_teamEarned |= 1u << stageindex;
	if (g_NetDedicatedMode) {
		const s32 ok = configSave(CONFIG_PATH);
		sysLogPrintf(ok ? LOG_NOTE : LOG_WARNING, "TEAM: mission %d earned on this server, Net.Team.Earned=0x%x %s",
				stageindex, s_teamEarned, ok ? "written to " CONFIG_FNAME : "- " CONFIG_FNAME " could NOT be written");
	}
}

// Save flags a crew set on this server, for the same reason as the missions
// earned above: a dedicated host's game file is defaults every boot and its
// end screen saves nothing, so a flag a stage sets for a later one (XBLA's
// Crash Site LX) would be gone at the next restart. Bit n is gamefile flag
// NET_TEAM_SAVEFLAG_BASE + n. Kept in pd.ini as Net.Team.SaveFlags, written
// the moment one is set, and put back into the save whenever the server
// loads its defaults (netTeamApplySaveFlags). A listen host's own save is what
// its end screen writes, so it keeps nothing here.
u32 g_NetTeamSaveFlags = 0;

void netTeamKeepSaveFlag(s32 flag)
{
	const s32 bit = flag - NET_TEAM_SAVEFLAG_BASE;

	if (g_NetMode != NETMODE_SERVER || !g_NetDedicatedMode || bit < 0 || bit >= 32
			|| (g_NetTeamSaveFlags & (1u << bit))) {
		return;
	}

	g_NetTeamSaveFlags |= 1u << bit;
	const s32 ok = configSave(CONFIG_PATH);
	sysLogPrintf(ok ? LOG_NOTE : LOG_WARNING, "TEAM: save flag 0x%02x kept on this server, Net.Team.SaveFlags=0x%x %s",
			flag, g_NetTeamSaveFlags, ok ? "written to " CONFIG_FNAME : "- " CONFIG_FNAME " could NOT be written");
}

void netTeamApplySaveFlags(void)
{
	for (s32 bit = 0; bit < 32; bit++) {
		if (g_NetTeamSaveFlags & (1u << bit)) {
			gamefileSetFlag(NET_TEAM_SAVEFLAG_BASE + bit);
		}
	}

	if (g_NetTeamSaveFlags) {
		sysLogPrintf(LOG_NOTE, "TEAM: this server's save flags put back into its save: Net.Team.SaveFlags=0x%x", g_NetTeamSaveFlags);
	}
}

// Net.Server.UnlockAll (default 1) / --no-unlock-all: a dedicated server
// plays with everything unlocked - what Unlock Everything in the cheats menu
// does (gamefileUnlockEverything): every mission, the special ones included,
// every challenge and so every Combat Simulator feature, every weapon, the
// firing range and the device training. A lobby that is there to test
// campaign progression runs with --no-unlock-all (or the key at 0) and goes
// by its own save. A listen host is a player with a save and a cheats menu:
// it is never touched.
//
// Held in memory, not written: the cheat marks the game file modified so it
// saves on the way out of the menu, and that mark is taken back here. A
// server that later saves its game file for a reason of its own writes the
// unlocks with it - which is why a progression lobby wants a save volume of
// its own, never one an unlocked server has used.
s32 g_NetServerUnlockAll = 1;

static s32 netServerUnlocksOn(void)
{
	static s32 off = -1;
	if (off < 0) {
		off = sysArgCheck("--no-unlock-all") ? 1 : 0;
	}
	return g_NetMode == NETMODE_SERVER && g_NetDedicatedMode && g_NetServerUnlockAll && !off;
}

// every frame on a server (netTeamLobbyTick). Asks the save itself, so a
// game file loaded after the server came up is unlocked again.
static void netServerUnlockTick(void)
{
	static s32 said = 0;

	if (!netServerUnlocksOn()) {
		if (!said && g_NetMode == NETMODE_SERVER && g_NetDedicatedMode) {
			said = 1;
			sysLogPrintf(LOG_NOTE, "NET: server unlocks: off (%s) - missions and features go by this server's save",
					g_NetServerUnlockAll ? "--no-unlock-all" : "Net.Server.UnlockAll=0");
		}
		return;
	}
	if (g_GameFile.besttimes[NUM_SOLOSTAGES - 1][0] != 0 && g_GameFile.weaponsfound[0] == 0xff
			&& g_GameFile.coopcompletions[0] == 0x1fffff) {
		return;
	}
	const u32 was = g_Vars.modifiedfiles & MODFILE_GAME;
	gamefileUnlockEverything();
	if (!was) {
		g_Vars.modifiedfiles &= ~MODFILE_GAME;
	}
	sysLogPrintf(LOG_NOTE, "NET: server unlocks: everything is unlocked on this server (Net.Server.UnlockAll; --no-unlock-all turns it off)");
	said = 1;
}

s32 netTeamStageUnlocked(s32 stageindex)
{
	if (stageindex < 0 || stageindex >= NUM_SOLOSTAGES) {
		return 0;
	}
	// a server with unlocks on offers every mission whatever the save holds
	// at this moment (netServerUnlockTick fills the save in as well)
	if (netServerUnlocksOn() || (s_teamEarned & (1u << stageindex))) {
		return 1;
	}

	if (stageindex <= SOLOSTAGEINDEX_SKEDARRUINS) {
		for (s32 i = 0; i < stageindex; i++) {
			s32 complete = 0;
			for (s32 j = 0; j < ARRAYCOUNT(g_GameFile.besttimes[i]); j++) {
				if (g_GameFile.besttimes[i][j] != 0 || (g_GameFile.coopcompletions[j] & (1 << i))) {
					complete = 1;
				}
			}
			if (!complete) {
				return 0;
			}
		}
		return 1;
	}

	const s32 nspecial = getNumUnlockedSpecialStages(true);
	for (s32 k = 0; k < nspecial; k++) {
		if (func0f104720(k) == stageindex) {
			return 1;
		}
	}
	return 0;
}

s32 netTeamSetStage(s32 stageindex)
{
	if (!netTeamStageUnlocked(stageindex)) {
		return 0;
	}
	if (g_NetTeamStageIndex != stageindex) {
		g_NetTeamStageIndex = stageindex;
		s_lobbyDirty = 1;
	}
	return 1;
}

void netTeamSetDifficulty(s32 difficulty)
{
	difficulty = (difficulty < DIFF_A) ? DIFF_A : (difficulty > DIFF_PD) ? DIFF_PD : difficulty;
	if (g_NetTeamDifficulty != difficulty) {
		g_NetTeamDifficulty = difficulty;
		s_lobbyDirty = 1;
	}
}

/* the mission loadout (game/loadout.c): the host's table, set from the lobby */

static s32 netTeamLoadoutSeatOk(const u8 *roles, s32 seat)
{
	return seat >= 0 && seat < MAX_PLAYERS
		&& (roles[seat] == PLAYERROLE_BOND || roles[seat] == PLAYERROLE_COOP);
}

void netTeamLoadoutName(s32 weaponnum, char *out, u32 outlen)
{
	const char *name = (loadoutIsDealable(weaponnum) && g_Weapons[weaponnum]) ? bgunGetName(weaponnum) : NULL;
	u32 n = 0;

	if (!outlen) {
		return;
	}
	while (name && *name && *name != '\n' && n + 1 < outlen) {
		out[n++] = *name++;
	}
	out[n] = '\0';
	if (!n) {
		snprintf(out, outlen, "item 0x%02x", (u32)weaponnum);
	}
}

s32 netTeamLoadoutHolder(const struct netteamlobby *lb, s32 index)
{
	if (index >= 0 && index < lb->numitems && netTeamLoadoutSeatOk(lb->roles, lb->holders[index])) {
		return lb->holders[index];
	}
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (lb->roles[i] == PLAYERROLE_BOND) {
			return i;
		}
	}
	return 0;
}

/**
 * Host. Keep g_Loadout on the picked stage and difficulty, and give back to
 * the operative anything held by a seat the roles no longer put on the
 * operative's side. Hub only: the read loads the stage's setup file, and a
 * mission in progress keeps the table it started with.
 */
void netTeamLoadoutSync(void)
{
	if (g_NetMode != NETMODE_SERVER || netArenaIsServer()
			|| g_StageNum != STAGE_CITRAINING || g_MainChangeToStageNum >= 0
			|| g_NetTeamStageIndex < 0 || g_NetTeamStageIndex >= NUM_SOLOSTAGES) {
		return;
	}

	loadoutRebuild(g_SoloStages[g_NetTeamStageIndex].stagenum, g_NetTeamDifficulty);

	for (s32 i = 0; i < g_Loadout.numitems; i++) {
		const s32 seat = g_Loadout.holders[i];
		if (seat >= 0 && (!netTeamLoadoutSeatOk(g_NetTeamRoles, seat) || g_NetTeamRoles[seat] == PLAYERROLE_BOND)) {
			g_Loadout.holders[i] = -1;
		}
	}
}

s32 netTeamSetLoadout(s32 weaponnum, s32 seat, char *why, u32 whylen)
{
	netTeamLoadoutSync();

	if (g_StageNum != STAGE_CITRAINING || g_MainChangeToStageNum >= 0) {
		snprintf(why, whylen, "a mission is running - the loadout is set in the lobby");
		return 0;
	}
	for (s32 i = 0; i < g_Loadout.numitems; i++) {
		if (g_Loadout.weaponnums[i] != weaponnum) {
			continue;
		}
		if (seat >= 0 && !netTeamLoadoutSeatOk(g_NetTeamRoles, seat)) {
			snprintf(why, whylen, "seat %d is not on the operative's side", seat + 1);
			return 0;
		}
		if (seat >= 0 && g_NetTeamRoles[seat] == PLAYERROLE_BOND) {
			seat = -1; // stored as "whoever is the operative", as the solo menu has it
		}
		if (g_Loadout.holders[i] != seat) {
			g_Loadout.holders[i] = (s8)seat;
			s_lobbyDirty = 1;
		}
		return 1;
	}
	snprintf(why, whylen, "this mission has no item 0x%02x", (u32)weaponnum);
	return 0;
}

void netTeamSetRole(s32 seat, u8 role)
{
	if (seat < 0 || seat >= MAX_PLAYERS || role > PLAYERROLE_BOND) {
		return;
	}
	if (g_NetTeamRoles[seat] == role) {
		return;
	}
	// the operative moves, it is never removed: giving a seat BOND makes the
	// old operative's seat co-op; taking BOND off a seat is refused (give it
	// to another seat instead). The host's seat (0) never goes empty.
	if (g_NetTeamRoles[seat] == PLAYERROLE_BOND) {
		return;
	}
	if (seat == 0 && role == PLAYERROLE_NONE) {
		return;
	}
	if (role == PLAYERROLE_BOND) {
		for (s32 i = 0; i < MAX_PLAYERS; i++) {
			if (g_NetTeamRoles[i] == PLAYERROLE_BOND) {
				g_NetTeamRoles[i] = PLAYERROLE_COOP;
			}
		}
	}
	g_NetTeamRoles[seat] = role;
	netTeamRolesToCfg();
	s_lobbyDirty = 1;
}

/**
 * Host: take a whole role list at once (the console's roles, --team-roles'
 * shape). Refuses with why rather than normalising: two operatives, none, or
 * an empty host seat. Returns 1 when taken.
 */
s32 netTeamSetRoles(const u8 *roles, char *why, u32 whylen)
{
	s32 bonds = 0;
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		if (roles[i] > PLAYERROLE_BOND) {
			if (why && whylen) snprintf(why, whylen, "seat %d has no such role", i + 1);
			return 0;
		}
		bonds += roles[i] == PLAYERROLE_BOND;
	}
	if (bonds != 1) {
		if (why && whylen) snprintf(why, whylen, bonds ? "only one operative" : "someone has to be the operative");
		return 0;
	}
	if (roles[0] == PLAYERROLE_NONE) {
		if (why && whylen) snprintf(why, whylen, "the host's seat needs a role");
		return 0;
	}
	if (memcmp(g_NetTeamRoles, roles, sizeof(g_NetTeamRoles)) != 0) {
		memcpy(g_NetTeamRoles, roles, sizeof(g_NetTeamRoles));
		netTeamRolesToCfg();
		s_lobbyDirty = 1;
	}
	return 1;
}

s32 netTeamCanStart(char *why, u32 whylen)
{
	#define WHY(...) do { if (why && whylen) { snprintf(why, whylen, __VA_ARGS__); } } while (0)

	if (g_NetMode != NETMODE_SERVER) {
		WHY("not hosting");
		return 0;
	}
	if (!netTeamInHub()) {
		WHY("not in the hub");
		return 0;
	}
	if (g_NetTeamStageIndex < 0 || g_NetTeamStageIndex >= NUM_SOLOSTAGES) {
		WHY("pick a stage");
		return 0;
	}
	if (!netTeamStageUnlocked(g_NetTeamStageIndex)) {
		WHY("that stage is locked on this save");
		return 0;
	}

	netTeamLobbyBuild();
	s32 seated = 0;
	s32 bondseated = 0;
	for (s32 i = 0; i < g_NetTeamLobby.numclients; i++) {
		const s32 seat = g_NetTeamLobby.clients[i].seat;
		if (seat < 0) {
			continue;
		}
		if (g_NetTeamRoles[seat] == PLAYERROLE_BOND) {
			bondseated = 1;
		}
		if (seat == 0) {
			// the host: a listen host with a role is a player and can start
			// alone (a team mission seats one); a --dedicated host is not
			if (!g_NetDedicatedLatch && g_NetTeamRoles[seat] != PLAYERROLE_NONE) {
				seated++;
			}
			continue;
		}
		if (g_NetTeamRoles[seat] == PLAYERROLE_NONE) {
			WHY("%s has no role", g_NetTeamLobby.clients[i].name);
			return 0;
		}
		seated++;
	}
	if (seated == 0) {
		WHY(g_NetDedicatedLatch ? "nobody has joined yet" : "nobody is seated");
		return 0;
	}
	if (!bondseated) {
		WHY("nobody sits in the operative's seat");
		return 0;
	}
	WHY("ready");
	return 1;
	#undef WHY
}

/**
 * The roles a start actually seats: seats nobody sits in carry no role, so
 * fojo's players[] stays dense and the manifest seats exactly the clients
 * in the lobby. Both ways in (the window and --team-wait) go through this;
 * passing g_NetTeamRoles verbatim spawned idle no-profile pawns for every
 * configured seat nobody had joined.
 */
static void netTeamSeatedRoles(u8 *roles)
{
	s32 next = 0;

	netTeamLobbyBuild();
	memset(roles, PLAYERROLE_NONE, MAX_SEATS);
	for (s32 i = 0; i < g_NetTeamLobby.numclients; i++) {
		const s32 seat = g_NetTeamLobby.clients[i].seat;
		if (seat >= 0 && seat < MAX_PLAYERS) {
			roles[seat] = g_NetTeamRoles[seat];
			if (seat + 1 > next) {
				next = seat + 1;
			}
		}
	}

	// the Perfect Buddies sit in the seats after the people (proto 102). The
	// people's seats are the first ones (netTeamLobbyBuild hands them out in
	// order), so players[] stays dense and wire playernum is still the seat.
	for (s32 k = netTeamBuddySeats(next); k > 0 && next < MAX_SEATS; k--) {
		roles[next++] = PLAYERROLE_BUDDY;
	}
}

/**
 * How many Perfect Buddies a start gives this many seated people: the count
 * the lobby asks for, as far as the seats go.
 */
s32 netTeamBuddySeats(s32 seated)
{
	s32 room = MAX_SEATS - seated;
	s32 n = g_NetTeamBuddies;

	if (room < 0) {
		room = 0;
	}
	if (n > room) {
		n = room;
	}
	return n < 0 ? 0 : n;
}

/**
 * The lobby's operative picks on the seats a start gave buddies: the first
 * buddy seat gets the first pick, and so on. 0 everywhere else.
 */
static void netTeamSeatedBuddyOps(const u8 *roles, u32 *ops)
{
	s32 k = 0;

	for (s32 i = 0; i < MAX_SEATS; i++) {
		ops[i] = 0;
		if (roles[i] == PLAYERROLE_BUDDY && k < (s32)ARRAYCOUNT(g_NetTeamBuddyOps)) {
			ops[i] = g_NetTeamBuddyOps[k++];
		}
	}
}

void netTeamSetBuddyOp(s32 index, u32 ophash)
{
	if (index < 0 || index >= (s32)ARRAYCOUNT(g_NetTeamBuddyOps)) {
		return;
	}
	if (g_NetTeamBuddyOps[index] != ophash) {
		g_NetTeamBuddyOps[index] = ophash;
		s_lobbyDirty = 1;
	}
}

s32 netTeamSetBuddies(s32 count)
{
	count = count < 0 ? 0 : count > MAX_SEATS - 1 ? MAX_SEATS - 1 : count;
	if (g_NetTeamBuddies != count) {
		g_NetTeamBuddies = count;
		s_lobbyDirty = 1;
	}
	return count;
}

s32 netTeamStart(void)
{
	if (!netTeamCanStart(NULL, 0)) {
		return 0;
	}

	u8 roles[MAX_SEATS];
	u32 ops[MAX_SEATS];
	netTeamSeatedRoles(roles);
	netTeamSeatedBuddyOps(roles, ops);

	const s32 idx = g_NetTeamStageIndex;
	s_teamArmedTick = 0;
	netTeamEnterStage(idx, g_NetTeamDifficulty, roles, ops);
	return 1;
}

/* ------------------------------------------------------------------------
 * The hub ready-up and the way back (proto 91). See net.h.
 * ---------------------------------------------------------------------- */

static u32 s_readyStartTick = 0;
static u32 s_hubAtTick = 0;

void netTeamClientReady(struct netclient *cl, s32 ready)
{
	if (!cl || g_NetMode != NETMODE_SERVER || !netTeamInHub()) {
		return;
	}
	ready = ready ? 1 : 0;
	if (cl->ready == ready) {
		return;
	}
	cl->ready = ready;
	s_lobbyDirty = 1;
	netChatPrintf(NULL, "%s is %s", cl->settings.name, ready ? "ready" : "not ready");
}

/* ------------------------------------------------------------------------
 * Host or join from anywhere.
 *
 * A session starts in the hub: a host waits there, a joiner is seated there,
 * and SVC_STAGE_START takes everyone on from it. The windows used to say so
 * and nothing more ("host or join from the hub"). Now the ask is kept, the
 * game leaves whatever it is in for the solo Institute - the same way out a
 * dropped client takes (netDisconnect) - and the session starts the frame
 * the hub is up. Whatever was being played is given up, unsaved: the caller
 * says so before asking.
 *
 * Not from the title or the boot's file select: there is no player to seat
 * yet.
 * ---------------------------------------------------------------------- */

static u8 s_hubPending = 0;         // 0 nothing, 1 host, 2 join
static char s_hubJoinAddr[NET_MAX_ADDR + 1];
static u16 s_hubHostPort = 0;
static s32 s_hubHostMax = 0;
static u32 s_hubPendingFrames = 0;

s32 netHubPending(void)
{
	return s_hubPending;
}

s32 netHubReady(char *why, u32 whylen)
{
	if (g_NetMode != NETMODE_NONE) {
		if (why && whylen) snprintf(why, whylen, "already in a session");
		return 0;
	}
	if (netTeamInHub()) {
		return 1;
	}
	if (g_StageNum >= STAGE_TITLE || g_MainChangeToStageNum >= 0) {
		if (why && whylen) snprintf(why, whylen, "once the game is past the title screen");
		return 0;
	}
	return 2;
}

static void netHubGo(void)
{
	const s32 prevmpplayer = g_MpPlayerNum;

	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		g_MpPlayerNum = i;
		for (s32 guard = 0; guard < 16 && g_Menus[i].depth > 0; guard++) {
			menuPopDialog();
		}
		if (g_Vars.players[i]) {
			// no "save your player?" on the way out
			g_PlayerConfigsArray[i].options |= OPTION_ASKEDSAVEPLAYER;
		}
	}
	g_MpPlayerNum = prevmpplayer;

	sysLogPrintf(LOG_NOTE, "NET: leaving stage 0x%02x for the hub (a %s is waiting on it)", g_StageNum,
			s_hubPending == 1 ? "host" : "join");

	// netDisconnect's way out of a running stage, without the session
	mainEndStage();
	mpSetPaused(MPPAUSEMODE_UNPAUSED);
	g_MpSetup.chrslots = 1;
	g_Vars.mplayerisrunning = false;
	g_Vars.normmplayerisrunning = false;
	g_Vars.lvmpbotlevel = 0;
	g_MissionConfig.iscoop = false;
	g_MissionConfig.isanti = false;
	g_MissionConfig.isteam = false;
	g_MissionConfig.pdmode = false;
	titleSetNextStage(STAGE_CITRAINING);
	setNumPlayers(1);
	titleSetNextMode(TITLEMODE_SKIP);
	mainChangeToStage(STAGE_CITRAINING);
}

static s32 netHubAsk(u8 what)
{
	char why[64];
	const s32 ready = netHubReady(why, sizeof(why));

	if (!ready) {
		netChatLogPush(why);
		return -1;
	}
	if (ready == 1) {
		return 1;
	}
	s_hubPending = what;
	s_hubPendingFrames = 0;
	netHubGo();
	return 0;
}

s32 netHubThenJoin(const char *addr)
{
	s32 r;

	if (!addr || !addr[0]) {
		return -1;
	}
	snprintf(s_hubJoinAddr, sizeof(s_hubJoinAddr), "%s", addr);
	r = netHubAsk(2);
	return r == 1 ? netStartClient(s_hubJoinAddr) : r;
}

s32 netHubThenHost(u16 port, s32 maxclients)
{
	s32 r;

	s_hubHostPort = port;
	s_hubHostMax = maxclients;
	r = netHubAsk(1);
	return r == 1 ? netStartServer(port, maxclients) : r;
}

void netHubPendingTick(void)
{
	u8 what = s_hubPending;

	if (!what) {
		return;
	}
	if (g_NetMode != NETMODE_NONE) {
		s_hubPending = 0; // something else started a session first
		return;
	}
	if (!netTeamInHub() || g_Vars.lvframe60 < 30) {
		// a stage change that never lands must not leave the ask armed forever
		if (++s_hubPendingFrames > 60u * 60u) {
			s_hubPending = 0;
			netChatLogPush("never reached the hub - try again from the Institute");
			sysLogPrintf(LOG_WARNING, "NET: a pending %s gave up waiting for the hub", what == 1 ? "host" : "join");
		}
		return;
	}
	s_hubPending = 0;
	if (what == 2) {
		if (netStartClient(s_hubJoinAddr) != 0) {
			netChatLogPush("could not start the join - bad address?");
		}
	} else if (netStartServer(s_hubHostPort, s_hubHostMax) != 0) {
		netChatLogPush("could not host - is the port in use?");
	}
}

/* ------------------------------------------------------------------------
 * The crew skips a cutscene (proto 98).
 *
 * A cutscene in a team mission belongs to the wire: the host's script plays
 * it and SVC_CUTSCENE mirrors it, so one player skipping locally tore that
 * machine's intro out from under the scene (player.c, playerTickCutscene).
 * A press is a vote instead. Every player gets one per cutscene - the whole
 * run of shots, however many animations the script chains (Defection's intro
 * is five) - and when more than half of the players in the mission have
 * asked, the host presses the button itself and the scene ends for everyone,
 * down the same path a host's own skip always took. A dedicated host has no player and no vote. A listen
 * host's press is a vote like anyone's under Net.Team.CutsceneSkip=1; with
 * the setting at 0 only a listen host can skip, as before.
 * ---------------------------------------------------------------------- */

s32 g_NetTeamCutsceneSkip = 1;

static u32 s_skipVotes = 0;      // bit per client id, for the cutscene playing now
static u8 s_skipPassed = 0;      // the host presses until the cutscene is over
static u32 s_skipSentTick = 0;   // client: when our last ask went out

static s32 netTeamCutscenePlaying(void)
{
	// tickmode alone, not in_cutscene: that one is only true while the
	// current shot has frames left, and the votes have to last the whole
	// chain of shots
	return g_Vars.tickmode == TICKMODE_CUTSCENE;
}

static s32 netTeamCutsceneVoter(const struct netclient *cl)
{
	if (cl->state < CLSTATE_GAME || cl->is_spectator || !cl->player) {
		return 0;
	}
	// --dedicated: the host's seat is a ghost nobody plays
	return !(cl == g_NetLocalClient && g_NetHostGhost);
}

static void netTeamCutsceneCount(s32 *votes, s32 *voters)
{
	*votes = 0;
	*voters = 0;
	for (s32 i = 0; i < g_NetMaxClients; i++) {
		const struct netclient *cl = &g_NetClients[i];
		if (!netTeamCutsceneVoter(cl)) {
			continue;
		}
		(*voters)++;
		if (s_skipVotes & (1u << cl->id)) {
			(*votes)++;
		}
	}
}

void netTeamCutsceneVote(struct netclient *cl, s16 animnum)
{
	s32 votes, voters;

	if (g_NetMode != NETMODE_SERVER || !cl || !g_NetTeamCutsceneSkip || !NET_COOP_GAME()
			|| !netTeamCutscenePlaying() || !netTeamCutsceneVoter(cl) || cl->id >= 32) {
		sysLogPrintf(LOG_NOTE, "TEAM: cutscene skip from client %d (anim 0x%04x) not counted: setting=%d playing=%d voter=%d",
				cl ? (s32)cl->id : -1, (u32)(u16)animnum, g_NetTeamCutsceneSkip, netTeamCutscenePlaying(),
				cl ? netTeamCutsceneVoter(cl) : 0);
		return;
	}
	if (s_skipPassed || (s_skipVotes & (1u << cl->id))) {
		return;
	}
	s_skipVotes |= 1u << cl->id;
	netTeamCutsceneCount(&votes, &voters);
	netChatPrintf(NULL, "[server] %s wants to skip the cutscene (%d of %d, %d needed)",
			cl->settings.name, votes, voters, voters / 2 + 1);
}

/**
 * Host, every frame. The count is taken again each frame so a voter leaving
 * (or the last holdout leaving) settles the vote without another press.
 */
void netTeamCutsceneTick(void)
{
	s32 votes, voters;

	if (g_NetMode == NETMODE_CLIENT) {
		// A client asks from here, not from playerTickCutscene: that only
		// runs for a player with a body, and a seat the scene hides (every
		// seat but the operative's, in most intros) has none, so its press
		// was never read. The local player's input is always pad 0.
		// Asked again at most once a second while a button is down: the host
		// keeps one vote per player, and an ask it could not count yet (the
		// scene had not started there) is not lost.
		if (g_NetLocalClient && NET_COOP_GAME() && netTeamCutscenePlaying()
				&& g_CutsceneCurTotalFrame60f > 30
				&& (joyGetButtons(0, 0xffffffff) || inputKeyJustPressed(VK_ESCAPE))
				&& (s_skipSentTick == 0 || g_NetTick - s_skipSentTick >= 60u)) {
			s_skipSentTick = g_NetTick ? g_NetTick : 1;
			sysLogPrintf(LOG_NOTE, "NET: asked the host to skip the cutscene (anim 0x%04x)", (u32)(u16)g_CutsceneAnimNum);
			netbufStartWrite(&g_NetMsgRel);
			netmsgClcCutsceneSkipWrite(&g_NetMsgRel, g_CutsceneAnimNum);
			netSend(NULL, &g_NetMsgRel, true, NETCHAN_CONTROL);
		}
		return;
	}
	if (g_NetMode != NETMODE_SERVER) {
		return;
	}
	if (!netTeamCutscenePlaying()) {
		s_skipVotes = 0;
		s_skipPassed = 0;
		return;
	}
	if (s_skipPassed || !s_skipVotes) {
		return;
	}
	netTeamCutsceneCount(&votes, &voters);
	if (voters > 0 && votes * 2 > voters) {
		s_skipPassed = 1;
		netChatPrintf(NULL, "[server] skipping the cutscene (%d of %d)", votes, voters);
		sysLogPrintf(LOG_NOTE, "TEAM: cutscene 0x%04x skipped by vote, %d of %d", (u32)(u16)g_CutsceneAnimNum, votes, voters);
	}
}

/**
 * playerTickCutscene hands over the buttons it read for the current player
 * and gets back the ones that count. Offline and outside a team mission:
 * untouched.
 *   client   never a local skip (the vote is netTeamCutsceneTick's)
 *   host     its own press is a vote too when the crew decides; and once a
 *            vote has passed the host presses, whoever's turn it is
 */
u32 netTeamCutscenePress(u32 buttons)
{
	if (!g_NetMode || !NET_COOP_GAME()) {
		return buttons;
	}
	if (g_NetMode == NETMODE_CLIENT) {
		// the ask goes out from netTeamCutsceneTick; here the press is only
		// kept from skipping this machine's copy of the scene
		return 0;
	}
	if (s_skipPassed) {
		return buttons | A_BUTTON;
	}
	if (buttons && g_NetTeamCutsceneSkip && g_NetLocalClient && netTeamCutsceneVoter(g_NetLocalClient)) {
		s32 others = 0;
		for (s32 i = 0; i < g_NetMaxClients; i++) {
			if (&g_NetClients[i] != g_NetLocalClient && netTeamCutsceneVoter(&g_NetClients[i])) {
				others++;
			}
		}
		if (others > 0) {
			netTeamCutsceneVote(g_NetLocalClient, g_CutsceneAnimNum);
			return 0;
		}
	}
	return buttons;
}

s32 netClientSendConsole(const char *line)
{
	if (g_NetMode != NETMODE_CLIENT || !g_NetLocalClient) {
		return 0;
	}
	netbufStartWrite(&g_NetMsgRel);
	netmsgClcConsoleWrite(&g_NetMsgRel, line);
	netSend(NULL, &g_NetMsgRel, true, NETCHAN_CONTROL);
	return 1;
}

void netTeamSetReady(s32 ready)
{
	if (!g_NetLocalClient || !netTeamInHub()) {
		return;
	}
	if (g_NetMode == NETMODE_SERVER) {
		netTeamClientReady(g_NetLocalClient, ready);
	} else if (g_NetMode == NETMODE_CLIENT) {
		netbufStartWrite(&g_NetMsgRel);
		netmsgClcTeamReadyWrite(&g_NetMsgRel, ready ? 1 : 0);
		netSend(NULL, &g_NetMsgRel, true, NETCHAN_CONTROL);
	}
}

s32 netTeamLocalReady(void)
{
	if (!g_NetLocalClient) {
		return 0;
	}
	if (g_NetMode == NETMODE_SERVER) {
		return g_NetLocalClient->ready;
	}
	for (s32 i = 0; i < g_NetTeamLobby.numclients; i++) {
		if (g_NetTeamLobby.clients[i].id == g_NetLocalClient->id) {
			return g_NetTeamLobby.clients[i].ready;
		}
	}
	return 0;
}

/**
 * Host, every frame in the hub when no count start is armed: once every
 * seated player is ready (a --dedicated host is not a player), start after a
 * three second count; anyone unreadying, leaving or joining cancels it.
 */
static void netTeamReadyTick(void)
{
	char why[96];
	s32 waiting = 0;
	s32 readies = 0;

	// a Combat Simulator lobby's ready-up starts a match, not a mission
	// (netArenaServerTick)
	if (netArenaIsServer() || !netTeamInHub() || !netTeamCanStart(why, sizeof(why))) {
		s_readyStartTick = 0;
		return;
	}

	for (s32 i = 0; i < g_NetTeamLobby.numclients; i++) {
		const struct netteamlobbyclient *lc = &g_NetTeamLobby.clients[i];
		if (lc->seat < 0 || (lc->id == 0 && g_NetDedicatedLatch)) {
			continue;
		}
		if (lc->ready) {
			readies++;
		} else {
			waiting++;
		}
	}

	if (waiting || !readies) {
		if (s_readyStartTick) {
			netChatPrintf(NULL, "[server] start cancelled - not everyone is ready");
			s_readyStartTick = 0;
		}
		return;
	}

	if (s_readyStartTick == 0) {
		s_readyStartTick = g_NetTick + 180u;
		netChatPrintf(NULL, "[server] everyone is ready - starting in 3");
		return;
	}
	if (g_NetTick < s_readyStartTick) {
		return;
	}
	s_readyStartTick = 0;
	netTeamStart();
}

/**
 * Host, every frame: a team mission's endscreen came up - ten seconds to
 * read it, then everyone goes back to the hub (SVC_TEAM_HUB) instead of the
 * endscreen waiting on a Continue nobody at a dedicated host can press.
 */
static u32 s_emptyAtTick = 0;

/**
 * Host (--dedicated), every frame: a team mission nobody is playing any more.
 * Late joiners are refused while one runs (no seat to give them), so a
 * dedicated host left alone in the stage would turn every newcomer away until
 * it restarted. Two seconds after the last remote leaves, go back to the hub.
 * A listen host is a player and may carry on alone; this is dedicated only.
 *
 * A Combat Simulator match is the same: with no human left in it the sims
 * fight on by themselves, and a human who comes back is seated as a late
 * joiner - a spectator with nobody to watch, mouse look off, waiting for a
 * round that only ends on the score or time limit. So a match with no seated
 * human (a late joiner still waiting does not count) goes back to the lobby
 * the same way, through netArenaReturnToLobby so a waiting joiner goes too.
 */
static s32 netTeamEmptyMissionTick(void)
{
	const s32 arena = netArenaIsServer();

	if (!g_NetDedicatedLatch || !(g_MissionConfig.isteam || arena) || netTeamInHub() || g_MainChangeToStageNum >= 0) {
		s_emptyAtTick = 0;
		return 0;
	}
	for (s32 i = 0; i < NET_MAX_CLIENTS + 1; i++) {
		const struct netclient *cl = &g_NetClients[i];
		if (cl != g_NetLocalClient && cl->state >= CLSTATE_LOBBY
				&& !(arena && (cl->is_spectator || cl->jip_pending_unspectate))) {
			s_emptyAtTick = 0;
			return 0;
		}
	}
	if (s_emptyAtTick == 0) {
		s_emptyAtTick = g_NetTick + 120u;
		sysLogPrintf(LOG_NOTE, "NET: everyone left the %s, back to the lobby in 2s", arena ? "match" : "mission");
		return 0;
	}
	if (g_NetTick < s_emptyAtTick) {
		return 0;
	}
	s_emptyAtTick = 0;
	if (arena) {
		netArenaReturnToLobby();
	} else {
		netTeamReturnToHub();
	}
	return 1;
}

/* ------------------------------------------------------------------------
 * The endscreen's choice (proto 99).
 *
 * A team mission's endscreen is the solo one: Accept loads the next mission,
 * Replay the same one, Decline the Institute - each on the machine that
 * pressed it. Online that took one client off into a mission of its own while
 * the host counted down to the lobby (her run of 2026-12-11: Defection beaten,
 * Accept, the client alone in Investigation until it timed out).
 *
 * Now the choice is the host's to carry out. Whoever presses first decides:
 * the lobby's mission becomes the one that choice names, and everyone goes
 * back to the lobby there and then. The mission after the one just played is
 * only given when its objectives were completed on the host; it is then
 * startable for as long as this server runs, whatever the host's save says.
 * ---------------------------------------------------------------------- */

void netTeamEndscreenAsk(struct netclient *cl, s32 want)
{
	const s32 cur = g_NetTeamStageIndex;
	const char *who = cl ? cl->settings.name : "?";

	if (g_NetMode != NETMODE_SERVER || !cl || !g_MissionConfig.isteam || !g_MainIsEndscreen
			|| netTeamInHub() || g_MainChangeToStageNum >= 0
			|| cl->state < CLSTATE_GAME || cl->is_spectator) {
		sysLogPrintf(LOG_NOTE, "TEAM: endscreen choice %d from client %d not taken (endscreen=%d hub=%d)",
				want, cl ? (s32)cl->id : -1, (s32)g_MainIsEndscreen, netTeamInHub());
		return;
	}

	if (want == cur + 1 && want < NUM_SOLOSTAGES) {
		if (!objectiveIsAllComplete()) {
			netChatPrintf(NULL, "[server] %s asked for the next mission, but this one was not completed", who);
			return;
		}
		netTeamEarn(want);
		g_NetTeamStageIndex = want;
		s_lobbyDirty = 1;
		netChatPrintf(NULL, "[server] %s accepted the next mission", who);
	} else if (want == cur - 1 && want >= 0 && netTeamStageUnlocked(want)) {
		g_NetTeamStageIndex = want;
		s_lobbyDirty = 1;
		netChatPrintf(NULL, "[server] %s picked the previous mission", who);
	} else {
		// the same mission again, a decline, or anything else: the lobby as it is
		netChatPrintf(NULL, "[server] %s: back to the lobby", who);
	}
	sysLogPrintf(LOG_NOTE, "TEAM: endscreen choice by client %d: stage index %d -> %d, lobby now", (s32)cl->id, cur, g_NetTeamStageIndex);
	s_hubAtTick = g_NetTick ? g_NetTick : 1; // netTeamPostMissionTick sends everyone back this frame
}

s32 netTeamEndscreenChoice(s32 stageindex)
{
	if (!g_NetMode || !g_NetLocalClient || !g_MissionConfig.isteam || netTeamInHub()) {
		return 0;
	}
	if (g_NetMode == NETMODE_CLIENT) {
		sysLogPrintf(LOG_NOTE, "NET: endscreen choice sent to the host: stage index %d", stageindex);
		netbufStartWrite(&g_NetMsgRel);
		netmsgClcTeamNextWrite(&g_NetMsgRel, (s8)stageindex);
		netSend(NULL, &g_NetMsgRel, true, NETCHAN_CONTROL);
	} else {
		netTeamEndscreenAsk(g_NetLocalClient, stageindex);
	}
	return 1;
}

static void netTeamPostMissionTick(void)
{
	if (netTeamEmptyMissionTick()) {
		s_hubAtTick = 0;
		return;
	}
	if (!g_MissionConfig.isteam || !g_MainIsEndscreen || netTeamInHub() || g_MainChangeToStageNum >= 0) {
		s_hubAtTick = 0;
		return;
	}
	if (s_hubAtTick == 0) {
		s_hubAtTick = g_NetTick + 600u;
		netChatPrintf(NULL, "[server] back to the lobby in 10");
		return;
	}
	if (g_NetTick < s_hubAtTick) {
		return;
	}
	s_hubAtTick = 0;
	netbufStartWrite(&g_NetMsgRel);
	netmsgSvcTeamHubWrite(&g_NetMsgRel);
	netSend(NULL, &g_NetMsgRel, true, NETCHAN_CONTROL);
	netTeamReturnToHub();
}

/**
 * Both ends: leave the stage for the hub the way the endscreen's decline does
 * (endscreenHandleDeclineMission), with every local menu emptied instead of
 * its two pops, and the local profile back in slot 0 - the hub seats one
 * local player there, and during the mission that slot held a remote's
 * settings.
 */
void netTeamReturnToHub(void)
{
	const s32 prevmpplayer = g_MpPlayerNum;
	for (s32 i = 0; i < MAX_PLAYERS; i++) {
		g_MpPlayerNum = i;
		for (s32 guard = 0; guard < 16 && g_Menus[i].depth > 0; guard++) {
			menuPopDialog();
		}
	}
	g_MpPlayerNum = prevmpplayer;

	mpSetPaused(MPPAUSEMODE_UNPAUSED);
	g_Vars.mplayerisrunning = false;
	g_MissionConfig.iscoop = false;
	g_MissionConfig.isanti = false;
	g_MissionConfig.isteam = false;
	g_MissionConfig.pdmode = false;
	g_Vars.normmplayerisrunning = false;
	g_Vars.lvmpbotlevel = 0;

	for (s32 i = 0; i < NET_MAX_CLIENTS + 1; i++) {
		struct netclient *cl = &g_NetClients[i];
		cl->ready = 0;
		if (cl->state >= CLSTATE_LOBBY) {
			cl->state = CLSTATE_LOBBY;
		}
		// a late joiner waiting for the next round is in the lobby now like
		// everyone else. Left a spectator, the arena's ready count passed
		// over them (netArenaHumans), so a lobby of late joiners could never
		// start; only mpStartMatch cleared the flag, and it never ran.
		if (g_NetMode == NETMODE_SERVER && cl->jip_pending_unspectate) {
			cl->jip_pending_unspectate = 0;
			cl->jip_snapshot_sent = 0;
			cl->is_spectator = 0;
		}
	}
	// the same on this side: a client is only a spectator here while it
	// waits as a late joiner, and the next stage start says what it is.
	// Left set, netPlayerOwnsMouse kept mouse look off in the next match.
	if (g_NetMode == NETMODE_CLIENT && g_NetLocalClient) {
		g_NetLocalClient->is_spectator = 0;
	}
	netSpectateStop();
	s_lobbyDirty = 1;
	netRestoreLocalProfileToSlot0();

	sysLogPrintf(LOG_CHAT, "NET: back to the lobby");
	netChatLogPush("back to the lobby");

	titleSetNextStage(STAGE_CITRAINING);
	setNumPlayers(1);
	titleSetNextMode(TITLEMODE_SKIP);
	mainChangeToStage(STAGE_CITRAINING);
}

/* ------------------------------------------------------------------------
 * The host ghost (--dedicated). See net.h.
 * ---------------------------------------------------------------------- */

u8 g_NetHostGhost = 0;

static struct player *netGhostPlayer(void)
{
	if (!g_NetMode || !g_NetHostGhost || !g_MissionConfig.isteam || netTeamInHub()) {
		return NULL;
	}
	// the host's netclient is wire id 0 on every machine
	for (s32 i = 0; i < g_NetMaxClients; i++) {
		if (g_NetClients[i].state >= CLSTATE_LOBBY && g_NetClients[i].id == 0) {
			return g_NetClients[i].player;
		}
	}
	return NULL;
}

/**
 * The flags an ailist unset_chr_chrflag may clear on chr: all of them, except
 * HIDDEN on the host's ghost. A client re-runs a setup list's unhide of the
 * co-op seat every frame (measured: ~once a frame for chr ids 248 and 245 on
 * a Defection client, once on the host), which would undo the ghost.
 */
u32 netGhostUnsetMask(struct chrdata *chr, u32 flags)
{
	struct player *pl = netGhostPlayer();
	if (pl && pl->prop && pl->prop->chr == chr) {
		return flags & ~CHRCFLAG_HIDDEN;
	}
	return flags;
}

void netGhostTick(void)
{
	if (g_NetMode == NETMODE_SERVER) {
		g_NetHostGhost = g_NetDedicatedLatch ? 1 : 0;
	}
	struct player *pl = netGhostPlayer();
	if (!pl || !pl->prop || !pl->prop->chr) {
		return;
	}

	pl->prop->chr->chrflags |= CHRCFLAG_HIDDEN | CHRCFLAG_INVINCIBLE;
	pl->prop->chr->hidden |= CHRHFLAG_CLOAKED;
	pl->invincible = 1;
}

/* ------------------------------------------------------------------------
 * Chat ring. Everything the console used to print at LOG_CHAT lands here
 * too, so the window can show it.
 * ---------------------------------------------------------------------- */

static char s_chatLog[NET_CHATLOG_LINES][NET_CHATLOG_LEN];
static s32 s_chatHead = 0;   // next write
static s32 s_chatCount = 0;

// a control byte in a string another machine wrote (chat, a server name)
// indexed the PD font table below zero, and an escape sequence reached the
// terminal; draw it as '?'. bytes >= 0x80 stay: imgui draws them as UTF-8
// and the PD text renderers skip them without a JPN glyph cache.
static void netChatPrintable(char *s)
{
	for (; *s; s++) {
		const u8 c = (u8)*s;
		if (c < 0x20 || c == 0x7f) {
			*s = '?';
		}
	}
}

void netChatLogPush(const char *line)
{
	if (!line) {
		return;
	}
	strncpy(s_chatLog[s_chatHead], line, NET_CHATLOG_LEN - 1);
	s_chatLog[s_chatHead][NET_CHATLOG_LEN - 1] = '\0';
	netChatPrintable(s_chatLog[s_chatHead]);
	s_chatHead = (s_chatHead + 1) % NET_CHATLOG_LINES;
	if (s_chatCount < NET_CHATLOG_LINES) {
		s_chatCount++;
	}
}

s32 netChatLogCount(void)
{
	return s_chatCount;
}

const char *netChatLogGet(s32 index)
{
	if (index < 0 || index >= s_chatCount) {
		return "";
	}
	const s32 oldest = (s_chatHead - s_chatCount + NET_CHATLOG_LINES) % NET_CHATLOG_LINES;
	return s_chatLog[(oldest + index) % NET_CHATLOG_LINES];
}

void netChatLogClear(void)
{
	s_chatHead = 0;
	s_chatCount = 0;
}

void netChatSend(const char *text)
{
	if (!text || !text[0]) {
		return;
	}
	if (netConsoleExec(text, 1)) {
		return;
	}
	netChat(NULL, text);
}

/* ------------------------------------------------------------------------
 * Cutscene history (client). A ring of the anims SVC_CUTSCENE started, each
 * with whether it has ended. The intro list on a client waits on these.
 * ---------------------------------------------------------------------- */

#define NET_CUTSCENE_HISTORY 16
static s16 s_csAnim[NET_CUTSCENE_HISTORY];
static u8 s_csEnded[NET_CUTSCENE_HISTORY];
static s32 s_csCount = 0;

// the scene the client's own scripts last started (their 0111). the wire
// re-points g_CutsceneAnimNum the moment the host cuts to the next shot, but
// a list still on the previous shot has to ask about ITS shot, or it waits
// out the next one too and every shot's choreography (the defection
// jumpship) plays one camera cut late.
static s16 s_csScriptAnim = -1;
static const u8 *s_csScriptList = NULL; // the ailist whose 0111 set s_csScriptAnim

// a scene the host cut short: its end arrived while the shot still had frames
// left, so the host's list took its skip branch. the client's copy of that
// list never saw a press (a client's buttons don't skip), so it walked on to
// the next shot's 0111 and waited there for a start that never comes - never
// reaching the end-of-intro block (mute the channels, hide the jumpship, place
// the seats). the list that started the cut scene takes the skip branch too.
static const u8 *s_csCutList = NULL;

void netCutsceneHistoryReset(void)
{
	s_csCount = 0;
	s_csScriptAnim = -1;
	s_csScriptList = NULL;
	s_csCutList = NULL;
	// a new stage: the same scene may play again, and gets a fresh vote
	s_skipVotes = 0;
	s_skipPassed = 0;
	s_skipSentTick = 0;
}

void netCutsceneScriptStarted(s16 animnum)
{
	s_csScriptAnim = animnum;
	s_csScriptList = g_Vars.ailist;
}

void netCutsceneEndedEarly(s16 animnum, s32 framesleft)
{
	// half a second of slack: a client a few frames behind the host sees a
	// shot that ran out as having a little left
	if (framesleft <= 30 || !s_csScriptList) {
		return;
	}
	s_csCutList = s_csScriptList;
	sysLogPrintf(LOG_NOTE, "NET: the host cut cutscene 0x%04x short (%d frames left), its list takes the skip branch",
			(u32)(u16)animnum, framesleft);
}

s32 netCutsceneListWasCut(void)
{
	return s_csCutList && s_csCutList == g_Vars.ailist;
}

s16 netCutsceneScriptAnim(void)
{
	return s_csScriptAnim;
}

void netCutsceneHistoryNote(s32 active, s16 animnum)
{
	if (active) {
		// a re-send of the running scene (heartbeat) is not a new start
		if (s_csCount > 0 && s_csAnim[s_csCount - 1] == animnum && !s_csEnded[s_csCount - 1]) {
			return;
		}
		// a new scene: a cut list has long since taken its skip branch
		s_csCutList = NULL;
		// a new start ends whatever was running
		if (s_csCount > 0) {
			s_csEnded[s_csCount - 1] = 1;
		}
		if (s_csCount == NET_CUTSCENE_HISTORY) {
			memmove(s_csAnim, s_csAnim + 1, sizeof(s_csAnim) - sizeof(s_csAnim[0]));
			memmove(s_csEnded, s_csEnded + 1, sizeof(s_csEnded) - sizeof(s_csEnded[0]));
			s_csCount--;
		}
		s_csAnim[s_csCount] = animnum;
		s_csEnded[s_csCount] = 0;
		s_csCount++;
	} else if (s_csCount > 0) {
		s_csEnded[s_csCount - 1] = 1;
	}
}

s32 netCutsceneStarted(s16 animnum)
{
	for (s32 i = s_csCount - 1; i >= 0; i--) {
		if (s_csAnim[i] == animnum) {
			return 1;
		}
	}
	return 0;
}

s32 netCutsceneEnded(s16 animnum)
{
	for (s32 i = s_csCount - 1; i >= 0; i--) {
		if (s_csAnim[i] == animnum) {
			return s_csEnded[i];
		}
	}
	return 0;
}
