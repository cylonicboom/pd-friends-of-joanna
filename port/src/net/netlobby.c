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
#include "game/challenge.h"
#include "game/lang.h"
#include "mpsetups.h"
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

// g_MpSetup holds a captain's own setup (netArenaTakeSetup), not a row:
// s_arenaEntry then only names it and counts its sims
static u8 s_arenaCustom = 0;

// a one-row playlist's row, moved to another arena after a match
// (netArenaAdvance): s_arenaEntry names the arena it is on now
static u8 s_arenaMoved = 0;

// the last playlist row applied, which a captain's own setup in between
// doesn't change: the row after it plays next
static s16 s_arenaRow = -1;

// picks made during a match, for the lobby that follows it
#define ARENA_NOPICK (-2)
static s32 s_pendMatch = ARENA_NOPICK;
static s32 s_pendSims = -1;
static s32 s_pendDiff = -1;
static struct netmatchsetup s_pendSetup;
static u8 s_pendHaveSetup = 0;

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

/*
 * The arenas this server can play (proto 104). A server loads only the mod
 * arenas whose files its image ships (a mod that names a file it does not
 * have is refused at boot), so its g_MpArenas can be shorter than a
 * client's. A captain picking a row the server lacks was refused and the
 * menu went back to the server's arena. SVC_ARENAS goes to each client
 * right after SVC_AUTH: every row of the server's g_MpArenas (vanilla, mod,
 * the Random rows) as stage slots, so a mod arena travels by its name and
 * lands on this machine's row for it. The Captain menu's arena list then
 * shows a row only when the server sent it. A mod arena this machine lacks
 * reads as NETSTAGE_UNKNOWN and marks nothing.
 */
static struct {
	u8 valid;
	u8 bits[NETSTAGE_BITS];
} s_netServerArenas;

u32 netmsgSvcArenasWrite(struct netbuf *dst)
{
	u8 nums[255];
	u32 count = 0;

	for (s32 i = 0; i < mpGetNumStages() && count < ARRAYCOUNT(nums); i++) {
		nums[count++] = g_MpArenas[i].stagenum;
	}
	netbufWriteU8(dst, SVC_ARENAS);
	netbufWriteStageList(dst, nums, count);
	return dst->error;
}

u32 netmsgSvcArenasRead(struct netbuf *src, struct netclient *srccl)
{
	u8 bits[NETSTAGE_BITS];
	const u32 n = netbufReadStageList(src, bits);

	if (src->error) {
		sysLogPrintf(LOG_WARNING, "NET: malformed SVC_ARENAS");
		return src->error;
	}
	memcpy(s_netServerArenas.bits, bits, sizeof(bits));
	s_netServerArenas.valid = 1;
	sysLogPrintf(LOG_NOTE, "NET: server can play %u arena%s that this machine has", n, n == 1 ? "" : "s");
	return 0;
}

void netServerArenasReset(void)
{
	memset(&s_netServerArenas, 0, sizeof(s_netServerArenas));
}

s32 netArenaListed(u8 stagenum)
{
	if (g_NetMode != NETMODE_CLIENT || !s_netServerArenas.valid) {
		// the host's own list is the server's; an old server sent none
		return 1;
	}
	return (s_netServerArenas.bits[stagenum >> 3] >> (stagenum & 7)) & 1;
}

static s32 netArenaInHub(void)
{
	return g_StageNum == STAGE_CITRAINING && g_MainChangeToStageNum < 0;
}

s32 netArenaIsServer(void)
{
	return g_NetMode == NETMODE_SERVER
		&& ((g_NetDedicatedMode && g_NetPlaylist.count > 0) || g_NetHostArena);
}

/**
 * A listen host's Combat Simulator (the Host tab's mode) has no playlist:
 * its match is whatever g_MpSetup holds - the host's own Combat Sim setup,
 * loaded from its save when the server started, or what the host or a
 * captain put there since through Match Setup. Noted as custom so `sims`
 * edits that setup in place instead of applying a playlist row.
 */
static void netArenaNoteHostSetup(void)
{
	s32 sims = 0;

	for (s32 i = 0; i < NET_MAX_BOTS; i++) {
		if (g_MpSetup.chrslots & MPCHRSLOT(i + MAX_PLAYERS)) {
			sims++;
		}
	}
	memset(&s_arenaEntry, 0, sizeof(s_arenaEntry));
	s_arenaEntry.stagenum = g_MpSetup.stagenum;
	s_arenaEntry.scenario = (s8)g_MpSetup.scenario;
	s_arenaEntry.scorelimit = g_MpSetup.scorelimit;
	s_arenaEntry.timelimit = g_MpSetup.timelimit;
	s_arenaEntry.teamscorelimit = g_MpSetup.teamscorelimit;
	s_arenaEntry.mp_options = g_MpSetup.options;
	s_arenaEntry.weaponpreset = -1;
	s_arenaEntry.bot_count = (u8)sims;
	s_arenaEntry.bot_difficulty = sims ? g_BotConfigsArray[0].difficulty : BOTDIFF_NORMAL;
	snprintf(s_arenaEntry.name, sizeof(s_arenaEntry.name), "%s", netArenaStageName(g_MpSetup.stagenum));
	s_arenaIndex = -1;
	s_arenaHave = 1;
	s_arenaCustom = 1;
	s_arenaMoved = 0;
}

// the match to play when nothing is applied: a playlist's first row, or the
// listen host's own setup
static void netArenaApplyFirst(void);

/**
 * Host, at netStartServer: an arena session starts with nothing applied and
 * nothing pending. A listen host can host more than once in a run, and the
 * last session's match or picks are not this one's.
 */
void netArenaReset(void)
{
	s_arenaHave = 0;
	s_arenaCustom = 0;
	s_arenaMoved = 0;
	s_arenaIndex = -1;
	s_arenaRow = -1;
	s_pendMatch = ARENA_NOPICK;
	s_pendSims = -1;
	s_pendDiff = -1;
	s_pendHaveSetup = 0;
	s_arenaStartTick = 0;
}

/**
 * Host: the listen host's own Match Setup ("Use for the next match" on the
 * host). The offline screens already wrote it into g_MpSetup, so there is
 * nothing to send: it is the next match at once. Only in the lobby - during
 * a match g_MpSetup is the match being played, and the menu hides the entry.
 */
s32 netArenaHostSetup(char *why, u32 whylen)
{
	if (!netArenaIsServer()) {
		if (why) snprintf(why, whylen, "this is not a Combat Simulator server");
		return 0;
	}
	if (!netArenaInHub()) {
		if (why) snprintf(why, whylen, "a match is running - set up the next one from the lobby");
		return 0;
	}
	netArenaNoteHostSetup();
	sysLogPrintf(LOG_NOTE, "ARENA: the host set up the next match: stage 0x%02x scenario %u, %u sims",
			(u32)g_MpSetup.stagenum, (u32)g_MpSetup.scenario, (u32)s_arenaEntry.bot_count);
	netChatPrintf(NULL, "[server] the host set up the next match: %s", s_arenaEntry.name);
	return 1;
}

void netArenaNoteApplied(const struct playlistentry *resolved, s32 index)
{
	if (!resolved) {
		return;
	}
	s_arenaEntry = *resolved;
	s_arenaIndex = (index >= 0 && index < g_NetPlaylist.count) ? (s16)index : -1;
	s_arenaHave = 1;
	s_arenaCustom = 0;
	s_arenaMoved = 0;
	if (s_arenaIndex >= 0) {
		s_arenaRow = s_arenaIndex;
	}
}

const char *netArenaNextName(void)
{
	return s_arenaHave ? s_arenaEntry.name : "";
}

s32 netArenaIsCustom(void)
{
	return s_arenaHave && s_arenaCustom;
}

/**
 * A captain's setup into g_MpSetup, the way kai's admin push commits one,
 * less the start: the humans stay the ones the host seats (mpStartMatch does
 * that again anyway), the weapon slots carry no preset's function bans (the
 * offline Weapons screen has none to give), and what the setup needs is
 * force-unlocked, as on the admin path.
 */
static void netArenaApplySetup(const struct netmatchsetup *in)
{
	const u32 humans = g_MpSetup.chrslots & MPCHRSLOTS_PLAYERS_MASK;

	netMatchSetupCommit(in);
	g_MpSetup.chrslots = (g_MpSetup.chrslots & ~(u32)MPCHRSLOTS_PLAYERS_MASK) | humans;
	memset(g_MpSlotFnFlags, 0, sizeof(g_MpSlotFnFlags));
	challengeForceUnlockBotFeatures();

	memset(&s_arenaEntry, 0, sizeof(s_arenaEntry));
	s_arenaEntry.stagenum = in->stagenum;
	s_arenaEntry.scenario = (s8)in->scenario;
	s_arenaEntry.scorelimit = in->scorelimit;
	s_arenaEntry.timelimit = in->timelimit;
	s_arenaEntry.teamscorelimit = in->teamscorelimit;
	s_arenaEntry.mp_options = in->options;
	s_arenaEntry.weaponpreset = -1;
	s_arenaEntry.bot_count = in->botcount;
	s_arenaEntry.bot_difficulty = (in->numbots && in->bots[0].diff <= BOTDIFF_DARK) ? in->bots[0].diff : BOTDIFF_NORMAL;
	snprintf(s_arenaEntry.name, sizeof(s_arenaEntry.name), "the captain's match");
	s_arenaIndex = -1;
	s_arenaHave = 1;
	s_arenaCustom = 1;
}

// a captain's setup's sim count or difficulty changed from the lobby's own
// controls (`sims`): keep the sims it has, make the new ones from the stock
// profile, drop the ones past the count
static void netArenaCustomSims(s32 count, s32 diff)
{
	const s32 had = s_arenaEntry.bot_count;
	const u8 prof = diff >= 0 ? (u8)diff
			: (s_arenaEntry.bot_difficulty <= BOTDIFF_DARK ? s_arenaEntry.bot_difficulty : (u8)BOTDIFF_NORMAL);

	for (s32 i = 0; i < NET_MAX_BOTS; i++) {
		if (i >= count) {
			g_MpSetup.chrslots &= ~(u32)MPCHRSLOT(i + MAX_PLAYERS);
			continue;
		}
		if (i >= had || !(g_MpSetup.chrslots & MPCHRSLOT(i + MAX_PLAYERS))) {
			mpCreateBotFromProfile(i, prof);
		} else if (diff >= 0) {
			g_BotConfigsArray[i].difficulty = (u8)diff;
		}
	}
	g_BotCount = count;
	s_arenaEntry.bot_count = (u8)count;
	if (diff >= 0) {
		s_arenaEntry.bot_difficulty = (u8)diff;
	}
}

/**
 * Host: a client's Match Setup (CLC_ADMIN_SETUP from someone who is not the
 * admin in control). It needs the `match` right - Net.ClientAllow, or a
 * captain's rights and Captain.Allow - and an arena this build has. In the
 * lobby it is the next match at once; during a match it is kept and applied
 * when the lobby comes back, over whatever the vote chose, like a `match`
 * pick. The latest pick of either kind wins.
 */
s32 netArenaTakeSetup(struct netclient *cl, const struct netmatchsetup *in, char *why, u32 whylen)
{
	s32 known = 0;
	struct netmatchsetup clean;

	if (!netArenaIsServer()) {
		if (why) snprintf(why, whylen, "this is not a Combat Simulator server");
		return 0;
	}
	if (g_NetAdminController != NET_NULL_CLIENT) {
		if (why) snprintf(why, whylen, "an admin is running this server by hand");
		return 0;
	}
	const s32 may = netConClientMay(cl, "match");
	if (!may) {
		if (why) snprintf(why, whylen, "not yours to set up - that is the host's, or a captain's");
		return 0;
	}
	for (s32 i = 0; i < mpGetNumStages(); i++) {
		if (g_MpArenas[i].stagenum == in->stagenum) {
			known = 1;
			break;
		}
	}
	if (!known) {
		// a mod arena this server's image did not load (its files are not
		// there): the captain's list hides these once SVC_ARENAS is in
		if (why) snprintf(why, whylen, "this server doesn't have that arena loaded");
		return 0;
	}
	if (in->scenario >= MPSCENARIO_COUNT || in->botcount > NET_MAX_BOTS || in->numbots > NET_MAX_BOTS) {
		if (why) snprintf(why, whylen, "this server can't play that setup");
		return 0;
	}

	// sims as the offline screens make them, kept in the server's ranges
	clean = *in;
	for (s32 i = 0; i < clean.numbots; i++) {
		if (clean.bots[i].team >= MAX_TEAMS) {
			clean.bots[i].team = 0;
		}
		if (clean.bots[i].type > BOTTYPE_VENGE) {
			clean.bots[i].type = BOTTYPE_GENERAL;
		}
	}

	if (may == 2) {
		sysLogPrintf(LOG_NOTE, "CAPTAIN match %s id=%u setup stage=0x%02x scenario=%u sims=%u%s",
				cl->settings.name, cl->id, (u32)clean.stagenum, (u32)clean.scenario, (u32)clean.botcount,
				netArenaInHub() ? "" : " later");
	}

	if (!netArenaInHub()) {
		s_pendSetup = clean;
		s_pendHaveSetup = 1;
		s_pendMatch = ARENA_NOPICK;
		netChatPrintf(cl, "[server] your match setup plays after this match");
		return 2;
	}
	netArenaApplySetup(&clean);
	sysLogPrintf(LOG_NOTE, "ARENA: %s set up the next match: stage 0x%02x scenario %u, %u sims",
			cl->settings.name, (u32)clean.stagenum, (u32)clean.scenario, (u32)clean.botcount);
	netChatPrintf(NULL, "[server] %s set up the next match: %s", cl->settings.name, netArenaStageName(clean.stagenum));
	return 1;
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

static void netArenaApplyFirst(void)
{
	if (g_NetPlaylist.count > 0) {
		netArenaApply(0);
	} else {
		netArenaNoteHostSetup();
	}
}

s32 netArenaSetMatch(s32 index, char *why, u32 whylen)
{
	if (!netArenaIsServer()) {
		if (why) snprintf(why, whylen, "this is not a Combat Simulator server");
		return 0;
	}
	if (g_NetPlaylist.count == 0) {
		if (why) snprintf(why, whylen, "this host plays its own setup - change it with Match Setup");
		return 0;
	}
	if (index >= g_NetPlaylist.count) {
		if (why) snprintf(why, whylen, "the playlist has %d rows (match list)", (s32)g_NetPlaylist.count);
		return 0;
	}
	if (!netArenaInHub()) {
		s_pendMatch = index < 0 ? -1 : index;
		s_pendHaveSetup = 0;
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
	if (s_arenaCustom) {
		// playlistApply would put back the row the captain's setup replaced
		netArenaCustomSims(count, diff);
		return 1;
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
		if (cl->state < CLSTATE_LOBBY || cl->is_spectator) {
			continue;
		}
		// a dedicated server's own client is nobody; a listen host plays
		if (cl == g_NetLocalClient && g_NetDedicatedMode) {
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
		netArenaApplyFirst();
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
		netArenaApplyFirst();
	}
	// what a captain asked for while the last match ran
	if (s_pendMatch != ARENA_NOPICK) {
		netArenaApply(s_pendMatch);
		s_pendMatch = ARENA_NOPICK;
	}
	if (s_pendHaveSetup) {
		netArenaApplySetup(&s_pendSetup);
		s_pendHaveSetup = 0;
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

/**
 * A one-row playlist's next match: its row on another of the host's
 * arenas, at random, every other setting the row's own. Every arena the
 * host has counts (g_MpArenas, mod arenas included, the Random rows left
 * out), not only the ones its save unlocks. 0 when there is no other.
 */
static s32 netArenaMoveRow(void)
{
	s16 stages[256];
	s32 n = 0;
	const s32 played = g_MpSetup.stagenum;
	struct playlistentry resolved;

	for (s32 i = 0; i < mpGetNumStages() && n < (s32)ARRAYCOUNT(stages); i++) {
		const s16 stagenum = g_MpArenas[i].stagenum;
		s32 seen = 0;
		if (stagenum <= STAGE_MP_RANDOM_GEX || stagenum == played) {
			continue;
		}
		for (s32 j = 0; j < n; j++) {
			if (stages[j] == stagenum) {
				seen = 1;
				break;
			}
		}
		if (!seen) {
			stages[n++] = stagenum;
		}
	}
	if (n == 0) {
		return 0;
	}

	const u64 rng = ((u64)g_NetTick * 0x9E3779B97F4A7C15ULL) ^ sysGetMicroseconds();
	playlistResolveRandoms(&g_NetPlaylist.entries[0], &resolved);
	resolved.stagenum = stages[rng % (u64)n];
	snprintf(resolved.name, sizeof(resolved.name), "%s", netArenaStageName(resolved.stagenum));
	playlistApply(&resolved);
	netArenaNoteApplied(&resolved, 0);
	s_arenaMoved = 1;
	return 1;
}

/**
 * Host, at game over on a Combat Simulator server: the next match is the
 * playlist row after the last one played, in order, wrapping; no vote. A
 * playlist of one row moves that row to another arena instead. A pick a
 * captain made during the match still wins: netArenaServerTick applies it
 * in the lobby that follows.
 */
void netArenaAdvance(void)
{
	if (!netArenaIsServer()) {
		return;
	}
	if (g_NetPlaylist.count == 0) {
		// a listen host's match: the same setup again, until someone changes it
		sysLogPrintf(LOG_NOTE, "ARENA: no playlist, next is the same `%s`", s_arenaEntry.name);
	} else if (g_NetPlaylist.count == 1 && netArenaMoveRow()) {
		sysLogPrintf(LOG_NOTE, "ARENA: one row, next on %s", s_arenaEntry.name);
	} else {
		netArenaApply(s_arenaRow >= 0 ? (s_arenaRow + 1) % g_NetPlaylist.count : 0);
		sysLogPrintf(LOG_NOTE, "ARENA: next row %d `%s`", (s32)s_arenaIndex, s_arenaEntry.name);
	}
	netChatPrintf(NULL, "[server] next match: %s", s_arenaEntry.name);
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
	if (s_arenaHave && s_arenaMoved && s_arenaIndex >= 0 && s_arenaIndex < lb->nummatches) {
		snprintf(lb->matches[s_arenaIndex], sizeof(lb->matches[s_arenaIndex]), "%s", s_arenaEntry.name);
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
