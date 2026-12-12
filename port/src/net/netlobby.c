/**
 * The lobby both modes share, and the Combat Simulator's half of it (proto 97).
 *
 * A Team Missions server has had a lobby since proto 91: wait in the hub,
 * ready up, play, come back (netteam.c). A Combat Simulator dedicated server
 * (kai's playlist server: --dedicated with a playlist) had none - it started
 * the playlist's first row a second after anyone joined and rolled from vote
 * to match until it emptied. Here it gets the same loop:
 *
 *   hub: the next match is already applied to g_MpSetup, so kai's
 *        SVC_LOBBY_STATE shows it. Everyone readies -> three seconds -> start.
 *   match -> game over -> kai's vote picks and applies the next row ->
 *        SVC_TEAM_HUB, everyone back to the hub with that row waiting.
 *
 * The lobby itself rides SVC_TEAM_LOBBY (g_NetTeamLobby, mode NETLOBBY_ARENA)
 * so one message, one ready flag and one set of windows serve both modes.
 *
 * It also says who is a captain and what Captain.Allow gives one here
 * (NETRIGHT_*), which is all a client needs to draw a captain's controls.
 * A control never changes anything itself: it sends the console line a
 * captain could have typed (netLobbyCmdf -> CLC_CONSOLE) and the host's own
 * rules judge it (netConAllowed). The bits decide what is drawn, nothing else.
 *
 * The captain's arena verbs are `match` and `sims` (netconsole.c); a pick made
 * while a match runs is kept and applied when the lobby comes back, over
 * whatever the vote chose.
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "types.h"
#include "constants.h"
#include "data.h"
#include "bss.h"
#include "game/mplayer/mplayer.h"
#include "game/mplayer/setup.h"
#include "game/lang.h"
#include "game/title.h"
#include "lib/main.h"
#include "system.h"
#include "net/net.h"
#include "net/netmsg.h"
#include "net/playlist.h"

extern s32 g_MainChangeToStageNum; // pdmain.c

// what g_MpSetup holds for the next start, and which playlist row it came from
static struct playlistentry s_arenaEntry;
static s16 s_arenaIndex = -1;
static u8 s_arenaHave = 0;

// picks made during a match, for the lobby that follows it
#define ARENA_NOPICK (-2)
static s32 s_pendMatch = ARENA_NOPICK;
static s32 s_pendSims = -1;
static s32 s_pendDiff = -1;

static u32 s_arenaStartTick = 0;

/**
 * An arena's name by its stagenum: any row of the arena table (g_MpArenas,
 * mod arenas included), its custom name first. "?" for a stagenum the table
 * does not have.
 */
const char *netArenaStageName(s32 stagenum)
{
	for (s32 i = 0; i < mpGetNumStages(); i++) {
		if (g_MpArenas[i].stagenum == stagenum) {
			if (g_MpArenas[i].customname && g_MpArenas[i].customname[0]) {
				return g_MpArenas[i].customname;
			}
			return langGet(g_MpArenas[i].name);
		}
	}
	return "?";
}

static s32 netArenaInHub(void)
{
	return g_StageNum == STAGE_CITRAINING && g_MainChangeToStageNum < 0;
}

s32 netArenaIsServer(void)
{
	return g_NetMode == NETMODE_SERVER && g_NetDedicatedMode && g_NetPlaylist.count > 0;
}

void netArenaNoteApplied(const struct playlistentry *resolved, s32 index)
{
	if (!resolved) {
		return;
	}
	s_arenaEntry = *resolved;
	s_arenaIndex = (index >= 0 && index < g_NetPlaylist.count) ? (s16)index : -1;
	s_arenaHave = 1;
}

static void netArenaApply(s32 index)
{
	struct playlistentry resolved;

	if (index < 0) {
		u64 rng = ((u64)g_NetTick * 0xBF58476D1CE4E5B9ULL) ^ sysGetMicroseconds();
		index = playlistPick(&g_NetPlaylist, &rng);
		if (index < 0) {
			return;
		}
	}
	playlistResolveRandoms(&g_NetPlaylist.entries[index], &resolved);
	playlistApply(&resolved);
	netArenaNoteApplied(&resolved, index);
}

s32 netArenaSetMatch(s32 index, char *why, u32 whylen)
{
	if (!netArenaIsServer()) {
		if (why) snprintf(why, whylen, "this is not a Combat Simulator server");
		return 0;
	}
	if (index >= g_NetPlaylist.count) {
		if (why) snprintf(why, whylen, "the playlist has %d rows (match list)", (s32)g_NetPlaylist.count);
		return 0;
	}
	if (!netArenaInHub()) {
		s_pendMatch = index < 0 ? -1 : index;
		return 2;
	}
	netArenaApply(index);
	return 1;
}

s32 netArenaSetSims(s32 count, s32 diff, char *why, u32 whylen)
{
	if (!netArenaIsServer()) {
		if (why) snprintf(why, whylen, "this is not a Combat Simulator server");
		return 0;
	}
	if (count < 0 || count > NET_MAX_BOTS) {
		if (why) snprintf(why, whylen, "0 to %d simulants", NET_MAX_BOTS);
		return 0;
	}
	if (diff > BOTDIFF_DARK) {
		if (why) snprintf(why, whylen, "difficulty is 0 (meat) to %d (dark)", BOTDIFF_DARK);
		return 0;
	}
	if (!netArenaInHub() || !s_arenaHave) {
		s_pendSims = count;
		if (diff >= 0) {
			s_pendDiff = diff;
		}
		return 2;
	}
	s_arenaEntry.bot_count = (u8)count;
	if (diff >= 0) {
		s_arenaEntry.bot_difficulty = (u8)diff;
	}
	playlistApply(&s_arenaEntry);
	return 1;
}

static void netArenaHumans(s32 *humans, s32 *readies)
{
	*humans = 0;
	*readies = 0;
	for (s32 i = 0; i < g_NetMaxClients; i++) {
		const struct netclient *cl = &g_NetClients[i];
		if (cl == g_NetLocalClient || cl->state < CLSTATE_LOBBY || cl->is_spectator) {
			continue;
		}
		(*humans)++;
		if (cl->ready) {
			(*readies)++;
		}
	}
}

s32 netArenaStart(char *why, u32 whylen)
{
	s32 humans, readies;

	if (!netArenaIsServer()) {
		if (why) snprintf(why, whylen, "this is not a Combat Simulator server");
		return 0;
	}
	if (!netArenaInHub()) {
		if (why) snprintf(why, whylen, "a match is running");
		return 0;
	}
	netArenaHumans(&humans, &readies);
	if (humans < 1) {
		if (why) snprintf(why, whylen, "nobody is here to play");
		return 0;
	}
	if (!s_arenaHave) {
		netArenaApply(0);
	}
	s_arenaStartTick = 0;
	sysLogPrintf(LOG_NOTE, "ARENA: starting `%s` (row %d) humans=%d sims=%d", s_arenaEntry.name,
			(s32)s_arenaIndex, humans, (s32)s_arenaEntry.bot_count);
	mpStartMatch();
	return 1;
}

/**
 * Host, every frame (netEndFrame). In the hub: keep a match applied, and
 * start it three seconds after every player here is ready. The playlist's
 * min_humans_to_start still holds, with a floor of one - a lobby nobody is
 * in has nobody to start for. An admin who took control (kai's /admin take)
 * drives the server by hand, as before.
 */
void netArenaServerTick(void)
{
	s32 humans, readies;

	if (!netArenaIsServer() || g_NetAdminController != NET_NULL_CLIENT || !netArenaInHub()) {
		s_arenaStartTick = 0;
		return;
	}

	if (!s_arenaHave) {
		netArenaApply(0);
	}
	// what a captain asked for while the last match ran
	if (s_pendMatch != ARENA_NOPICK) {
		netArenaApply(s_pendMatch);
		s_pendMatch = ARENA_NOPICK;
	}
	if (s_pendSims >= 0) {
		const s32 count = s_pendSims, diff = s_pendDiff;
		s_pendSims = -1;
		s_pendDiff = -1;
		netArenaSetSims(count, diff, NULL, 0);
	}

	netArenaHumans(&humans, &readies);
	s32 needed = (s32)g_NetPlaylist.min_humans_to_start;
	if (needed < 1) {
		needed = 1;
	}

	if (humans < needed || readies < humans) {
		if (s_arenaStartTick) {
			netChatPrintf(NULL, "[server] start cancelled - not everyone is ready");
			s_arenaStartTick = 0;
		}
		return;
	}
	if (s_arenaStartTick == 0) {
		s_arenaStartTick = g_NetTick + 180u;
		netChatPrintf(NULL, "[server] everyone is ready - %s starts in 3", s_arenaEntry.name[0] ? s_arenaEntry.name : "the match");
		return;
	}
	if (g_NetTick < s_arenaStartTick) {
		return;
	}
	netArenaStart(NULL, 0);
}

/**
 * Host: the match is over and the vote has applied its winner (or there was
 * nobody left to vote). Everyone goes back to the hub the way a team mission
 * ends - SVC_TEAM_HUB, netTeamReturnToHub on both ends - with the next match
 * waiting on a ready-up instead of starting by itself.
 */
void netArenaReturnToLobby(void)
{
	sysLogPrintf(LOG_NOTE, "ARENA: match over, back to the lobby (next `%s`)", s_arenaHave ? s_arenaEntry.name : "?");
	netbufStartWrite(&g_NetMsgRel);
	netmsgSvcTeamHubWrite(&g_NetMsgRel);
	netSend(NULL, &g_NetMsgRel, true, NETCHAN_CONTROL);
	netTeamReturnToHub();
}

void netArenaLobbyFill(struct netteamlobby *lb)
{
	lb->mode = NETLOBBY_ARENA;
	lb->next = s_arenaHave ? s_arenaIndex : -1;
	lb->numsims = s_arenaHave ? s_arenaEntry.bot_count : 0;
	lb->simdiff = s_arenaHave ? s_arenaEntry.bot_difficulty : 0;
	lb->nummatches = 0;
	for (s32 i = 0; i < g_NetPlaylist.count && i < NETLOBBY_MATCHES; i++) {
		snprintf(lb->matches[i], sizeof(lb->matches[i]), "%s", g_NetPlaylist.entries[i].name);
		lb->nummatches++;
	}
}

/* ------------------------------------------------------------------------
 * who may change what, for a window to draw
 * ---------------------------------------------------------------------- */

u8 netLobbyRightsMask(void)
{
	static const struct { const char *verb; u8 bit; } map[] = {
		{ "stage", NETRIGHT_STAGE }, { "diff", NETRIGHT_DIFF }, { "roles", NETRIGHT_ROLES },
		{ "options", NETRIGHT_OPTIONS }, { "kick", NETRIGHT_KICK }, { "start", NETRIGHT_START },
		{ "match", NETRIGHT_MATCH }, { "sims", NETRIGHT_SIMS },
	};
	u8 mask = 0;

	if (!g_NetCaptainEnable) {
		return 0;
	}
	for (u32 i = 0; i < ARRAYCOUNT(map); i++) {
		if (netConCaptainVerb(map[i].verb)) {
			mask |= map[i].bit;
		}
	}
	return mask;
}

s32 netLobbyLocalCaptain(void)
{
	const struct netteamlobby *lb = &g_NetTeamLobby;

	if (!g_NetLocalClient || !lb->valid) {
		return NETCAPTAIN_NONE;
	}
	for (s32 i = 0; i < lb->numclients; i++) {
		if (lb->clients[i].id == g_NetLocalClient->id) {
			return lb->clients[i].captain;
		}
	}
	return NETCAPTAIN_NONE;
}

u8 netLobbyLocalRights(void)
{
	if (g_NetMode == NETMODE_SERVER) {
		return NETRIGHT_ALL; // the person at the host is root
	}
	if (g_NetMode != NETMODE_CLIENT || netLobbyLocalCaptain() == NETCAPTAIN_NONE) {
		return 0;
	}
	return g_NetTeamLobby.rights;
}

s32 netLobbyCmdf(const char *fmt, ...)
{
	char line[200];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);

	if (g_NetMode == NETMODE_SERVER) {
		return netConsoleExec(line, 0);
	}
	return netClientSendConsole(line);
}

void netLobbyRolesLine(const u8 *roles, char *out, u32 outlen)
{
	u32 n = 0;

	for (s32 i = 0; i < MAX_PLAYERS && n + 2 < outlen; i++) {
		if (i) {
			out[n++] = ',';
		}
		switch (roles[i]) {
		case PLAYERROLE_BOND: out[n++] = 'b'; break;
		case PLAYERROLE_COOP: out[n++] = 'c'; break;
		case PLAYERROLE_ANTI: out[n++] = 'a'; break;
		default: out[n++] = 'n'; break;
		}
	}
	out[n] = '\0';
}
