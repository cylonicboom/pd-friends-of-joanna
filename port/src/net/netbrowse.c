/**
 * What this server says about itself to a browser, and how a browser's row
 * reads (board c-net-server-browser #603). The layout of the block and the
 * row model are in net/netbrowse.h; the rows themselves are kept beside
 * kai's browser in netmaster.c, which owns the socket.
 *
 * Mode is worked out, not configured: a server is running Team Missions
 * when a team mission is being played, or when it sits in the hub with a
 * team stage picked (--team, Net.Team.Stage, the lobby window). Anything
 * else is the Combat Simulator.
 */

#include <stdio.h>
#include <string.h>
#include <ctype.h>
#ifndef _WIN32
#include <strings.h>
#endif
#include "platform.h"
#include "config.h"
#include "types.h"
#include "constants.h"
#include "data.h"
#include "bss.h"
#include "game/lang.h"
#include "game/stagetable.h"
#include "lib/main.h"
#include "system.h"
#include "net/net.h"
#include "net/netmsg.h"
#include "net/netbuild.h"
#include "net/netmods.h"
#include "net/netservers.h"
#include "net/netbrowse.h"
#include "savequeue.h"

extern s32 g_MainChangeToStageNum; // pdmain.c

// what the browser hides (net/netbrowse.h). Both faces read and set this
// one, so the native menu and the fojOS tab agree; it is kept in pd.ini.
struct netbrowsefilter g_NetBrowseFilter;
s32 g_NetBrowseStaleHours = NETBROWSE_STALE_HOURS;

PD_CONSTRUCTOR static void netBrowseConfigInit(void)
{
	configRegisterInt("Net.Browse.StaleHours", &g_NetBrowseStaleHours, 0, 24 * 365);
	configRegisterInt("Net.Browse.ShowSilent", &g_NetBrowseFilter.showsilent, 0, 1);
	configRegisterInt("Net.Browse.ShowStale", &g_NetBrowseFilter.showstale, 0, 1);
	configRegisterInt("Net.Browse.Mode", &g_NetBrowseFilter.mode, 0, NETBROWSE_MODE_TEAM);
	configRegisterInt("Net.Browse.MyMods", &g_NetBrowseFilter.mymods, 0, 1);
	configRegisterInt("Net.Browse.FreeSeat", &g_NetBrowseFilter.openseats, 0, 1);
	configRegisterInt("Net.Browse.NoSignin", &g_NetBrowseFilter.nosignin, 0, 1);
	configRegisterInt("Net.Browse.ShowOtherPorts", &g_NetBrowseFilter.showforeign, 0, 1);
}

void netBrowseFilterChanged(void)
{
	saveQueueMarkConfig();
}

s32 netBrowseShownCount(void)
{
	struct netbrowserow row;
	const s32 n = netBrowseCount();
	s32 shown = 0;

	for (s32 i = 0; i < n; i++) {
		shown += netBrowseRow(i, &row) && netBrowseRowShown(&row, &g_NetBrowseFilter);
	}
	return shown;
}

s32 netBrowseShownRow(s32 k)
{
	struct netbrowserow row;
	const s32 n = netBrowseCount();

	for (s32 i = 0; i < n && k >= 0; i++) {
		if (netBrowseRow(i, &row) && netBrowseRowShown(&row, &g_NetBrowseFilter) && k-- == 0) {
			return i;
		}
	}
	return -1;
}

s32 netBrowseShownPos(s32 want)
{
	struct netbrowserow row;
	const s32 n = netBrowseCount();
	s32 k = 0;

	for (s32 i = 0; i < n; i++) {
		if (!netBrowseRow(i, &row) || !netBrowseRowShown(&row, &g_NetBrowseFilter)) {
			continue;
		}
		if (i == want) {
			return k;
		}
		k++;
	}
	return -1;
}

// ---------------------------------------------------------------- the host

u32 netBrowseModsDigest(u8 *outcount)
{
	const struct netmodlist *mods = netModsLocal();
	u32 digest = 0;

	for (s32 i = 0; mods && i < mods->count; i++) {
		digest = netBrowseModsDigestAdd(digest, mods->mods[i].name, mods->mods[i].version);
	}
	if (outcount) {
		*outcount = mods ? mods->count : 0;
	}
	return digest;
}

static u8 netBrowseRoleLetter(u8 role)
{
	switch (role) {
	case PLAYERROLE_BOND: return 'b';
	case PLAYERROLE_COOP: return 'c';
	case PLAYERROLE_ANTI: return 'a';
	}
	return 0;
}

void netBrowseDescribe(struct netbrowseinfo *out)
{
	const s32 inhub = g_StageNum == STAGE_CITRAINING && g_MainChangeToStageNum < 0;
	const s32 team = g_MissionConfig.isteam || (inhub && g_NetTeamStageIndex >= 0 && g_NetTeamStageIndex < NUM_SOLOSTAGES);
	const char *stage = NULL;

	memset(out, 0, sizeof(*out));
	out->mode = team ? NETBROWSE_MODE_TEAM : NETBROWSE_MODE_COMBAT;
	if (netVerifyRequired()) {
		out->flags |= NETBROWSE_F_SIGNIN;
	}
	if (g_NetCaptainEnable) {
		out->flags |= NETBROWSE_F_CAPTAINS;
		if (g_NetCaptainElect) {
			out->flags |= NETBROWSE_F_ELECTS;
		}
	}
	if (inhub) {
		out->flags |= NETBROWSE_F_INHUB;
	}
	out->modsdigest = netBrowseModsDigest(&out->nummods);

	// which build: the bundle id beside the protocol, and the ordered mod set
	{
		const struct netbuild *b = netBuildLocal();
		out->hasbuildinfo = 1;
		out->hasbuild = b->hasbundle;
		memcpy(out->build, b->bundle, NETBROWSE_HASH_LEN);
		snprintf(out->buildlabel, sizeof(out->buildlabel), "%s", b->label);
		out->channel = b->channel;
		memcpy(out->modset, b->modset, NETBROWSE_HASH_LEN);
		for (s32 i = 0; i < b->nummods && out->listed < NETBROWSE_LISTED; i++) {
			snprintf(out->mods[out->listed].name, sizeof(out->mods[0].name), "%s", b->mods[i].name);
			memcpy(out->mods[out->listed].hash, b->mods[i].hash, NETBROWSE_MODHASH_LEN);
			out->listed++;
		}
	}

	if (team) {
		out->difficulty = (u8)g_NetTeamDifficulty;
		if (g_NetTeamStageIndex >= 0 && g_NetTeamStageIndex < NUM_SOLOSTAGES) {
			stage = stageGetName(g_SoloStages[g_NetTeamStageIndex].stagenum);
		}

		// the seats the lobby shows: every role that is somebody's, and
		// whether a player is in it. netTeamLobbyBuild is the lobby's own
		// seating, so a browser and the lobby window cannot disagree.
		netTeamLobbyBuild();
		for (s32 i = 0; i < MAX_PLAYERS && out->numseats < NETBROWSE_SEATS; i++) {
			u8 taken = NETBROWSE_SEAT_OPEN;
			u8 letter = netBrowseRoleLetter(g_NetTeamRoles[i]);
#ifdef PLAYERROLE_BUDDY
			if (g_NetTeamRoles[i] == PLAYERROLE_BUDDY) {
				letter = 'c';
				taken = NETBROWSE_SEAT_BUDDY;
			}
#endif
			if (!letter) {
				continue;
			}
			s32 ghost = 0;
			for (s32 c = 0; c < g_NetTeamLobby.numclients; c++) {
				if (g_NetTeamLobby.clients[c].seat == i) {
					taken = NETBROWSE_SEAT_TAKEN;
					// a --dedicated host holds a seat nobody plays from
					ghost = g_NetDedicatedLatch && g_NetLocalClient && g_NetTeamLobby.clients[c].id == g_NetLocalClient->id;
				}
			}
			if (ghost) {
				continue;
			}
			out->seatrole[out->numseats] = letter;
			out->seattaken[out->numseats] = taken;
			out->numseats++;
		}

		// the Perfect Buddies the next start seats after the people (proto
		// 102): co-op seats a buddy fills, as many as fit beside the lobby
		s32 seated = 0;
		for (s32 c = 0; c < g_NetTeamLobby.numclients; c++) {
			if (g_NetTeamLobby.clients[c].seat >= 0) {
				seated++;
			}
		}
		for (s32 k = netTeamBuddySeats(seated); k > 0 && out->numseats < NETBROWSE_SEATS; k--) {
			out->seatrole[out->numseats] = 'c';
			out->seattaken[out->numseats] = NETBROWSE_SEAT_BUDDY;
			out->numseats++;
		}
	} else {
		stage = stageGetName(g_MpSetup.stagenum);
	}
	if (stage) {
		snprintf(out->stage, sizeof(out->stage), "%s", stage);
	}

	for (s32 i = 0; i < g_NetMaxClients; i++) {
		const struct netclient *cl = &g_NetClients[i];
		const s32 kind = netCaptainRights(cl);
		if (kind == NETCAPTAIN_NONE) {
			continue;
		}
		// a standing captain is named ahead of the chair (which is dormant
		// while one is aboard anyway)
		if (!out->numcaptains || kind > out->captainkind) {
			out->captainkind = (u8)kind;
			snprintf(out->captain, sizeof(out->captain), "%s", cl->settings.name);
		}
		out->numcaptains++;
	}
}

// ---------------------------------------------------------------- reading a row

const char *netBrowseModeName(u8 mode)
{
	switch (mode) {
	case NETBROWSE_MODE_TEAM:   return "Team Missions";
	case NETBROWSE_MODE_COMBAT: return "Combat Simulator";
	}
	return "?";
}

static const char *netBrowseDiffName(u8 diff)
{
	switch (diff) {
	case DIFF_A:  return "agent";
	case DIFF_SA: return "special agent";
	case DIFF_PA: return "perfect agent";
	case DIFF_PD: return "perfect dark";
	}
	return "?";
}

void netBrowseStageLabel(const struct netbrowseinfo *info, char *out, u32 outlen)
{
	out[0] = '\0';
	if (!info->stage[0]) {
		snprintf(out, outlen, "no stage picked");
		return;
	}

	const s32 row = stageGetIndexByName(info->stage);
	if (row >= 0 && info->mode == NETBROWSE_MODE_TEAM) {
		for (s32 i = 0; i < NUM_SOLOSTAGES; i++) {
			if (g_SoloStages[i].stagenum == g_Stages[row].id) {
				char a[64], b[64];
				snprintf(a, sizeof(a), "%s", langGet(g_SoloStages[i].name1));
				snprintf(b, sizeof(b), "%s", langGet(g_SoloStages[i].name2));
				for (char *p = a; *p; p++) if (*p == '\n') *p = ' ';
				for (char *p = b; *p; p++) if (*p == '\n') *p = ' ';
				snprintf(out, outlen, "%s %s", a, b);
				for (s32 n = (s32)strlen(out); n > 0 && out[n - 1] == ' '; n--) {
					out[n - 1] = '\0';
				}
				return;
			}
		}
	}

	// an arena, or a stage this install does not have: the row name itself,
	// without its prefix, and marked when it is nothing we know
	const char *name = info->stage;
	if (strncasecmp(name, "STAGE_", 6) == 0) {
		name += 6;
	}
	snprintf(out, outlen, "%s%s", name, row >= 0 ? "" : " (not on this install)");
	for (char *p = out; *p && *p != ' '; p++) {
		*p = (char)tolower((unsigned char)*p);
	}
}

static const char *netBrowseGameName(const char *game)
{
	if (!strcmp(game, "pd")) return "Perfect Dark";
	if (!strcmp(game, "ge")) return "GoldenEye";
	return game;
}

void netBrowseWhyNot(const struct netbrowserow *row, char *out, u32 outlen)
{
	out[0] = '\0';
	// another game or port: nothing it answers can make it joinable here
	if (row->foreign) {
		snprintf(out, outlen, "a %s server running %s, this is %s",
				netBrowseGameName(row->game[0] ? row->game : NETBROWSE_GAME),
				row->client[0] ? row->client : NETBROWSE_CLIENT, NETBROWSE_CLIENT);
		return;
	}
	if (row->state != NETBROWSE_UP) {
		if (row->proto && row->proto != NET_PROTOCOL_VER) {
			snprintf(out, outlen, "runs version %u, this is %u", row->proto, (u32)NET_PROTOCOL_VER);
		}
		return;
	}
	if (row->proto != NET_PROTOCOL_VER) {
		snprintf(out, outlen, "runs version %u, this is %u", row->proto, (u32)NET_PROTOCOL_VER);
	} else if (row->hasinfo && !row->modsmatch) {
		snprintf(out, outlen, "its mods are not this install's");
	} else if (row->hasinfo && row->info.mode == NETBROWSE_MODE_TEAM && (row->qflags & NET_QF_INPROGRESS)) {
		snprintf(out, outlen, "a mission is in progress");
	} else if (row->maxplayers && row->players >= row->maxplayers) {
		snprintf(out, outlen, "full");
	} else if (row->hasinfo && (row->info.flags & NETBROWSE_F_SIGNIN) && !netVerifyHaveTicket()) {
		snprintf(out, outlen, "it needs sign-in and there is no ticket here (sign in first)");
	}
}

/**
 * Is signing in the one thing between this machine and that row? Then a
 * Connect can offer to sign in instead of being greyed out.
 */
s32 netBrowseOnlyNeedsSignin(const struct netbrowserow *row)
{
	if (row->foreign) {
		return 0;
	}
	if (row->state != NETBROWSE_UP || row->proto != NET_PROTOCOL_VER || !row->hasinfo || !row->modsmatch) {
		return 0;
	}
	if (row->info.mode == NETBROWSE_MODE_TEAM && (row->qflags & NET_QF_INPROGRESS)) {
		return 0;
	}
	if (row->maxplayers && row->players >= row->maxplayers) {
		return 0;
	}
	return (row->info.flags & NETBROWSE_F_SIGNIN) && !netVerifyHaveTicket();
}

void netBrowseLine(const struct netbrowserow *row, s32 n, char *out, u32 outlen)
{
	char stage[96], why[96];
	s32 w;

	w = snprintf(out, outlen, "#%d %s %s - ", n, row->name[0] ? row->name : "(no name)", row->addr);
	if (w < 0 || (u32)w >= outlen) {
		return;
	}
#define ADD(...) do { if ((u32)w < outlen) { w += snprintf(out + w, outlen - w, __VA_ARGS__); } } while (0)

	netBrowseWhyNot(row, why, sizeof(why));
	if (row->state == NETBROWSE_ASKING) {
		ADD("no answer yet");
	} else if (row->state == NETBROWSE_SILENT) {
		ADD("not answering");
	} else {
		ADD("up %ums", (u32)row->ping);
		if (row->hasinfo) {
			const struct netbrowseinfo *in = &row->info;
			netBrowseStageLabel(in, stage, sizeof(stage));
			ADD(", %s, %s", netBrowseModeName(in->mode), stage);
			if (in->mode == NETBROWSE_MODE_TEAM) {
				s32 taken = 0, open = 0;
				ADD(", %s", netBrowseDiffName(in->difficulty));
				for (s32 i = 0; i < in->numseats; i++) {
					if (in->seattaken[i] == NETBROWSE_SEAT_OPEN) {
						open++;
					} else {
						taken++;
					}
				}
				ADD(", seats %d/%d", taken, taken + open);
				if (open) {
					ADD(" (open:");
					for (s32 i = 0; i < in->numseats; i++) {
						if (in->seattaken[i] == NETBROWSE_SEAT_OPEN) {
							ADD(" %s", in->seatrole[i] == 'b' ? "operative" : in->seatrole[i] == 'a' ? "counter-op" : "coop");
						}
					}
					ADD(")");
				}
			} else {
				ADD(", players %u/%u", (u32)row->players, (u32)row->maxplayers);
				if (row->sims) {
					ADD(", %u sims", (u32)row->sims);
				}
			}
			if (in->captain[0]) {
				ADD(", captain %s (%s)", in->captain, in->captainkind == NETCAPTAIN_STANDING ? "standing" : "the chair");
			} else if (in->flags & NETBROWSE_F_ELECTS) {
				ADD(", no captain (the crew votes)");
			}
			if (in->flags & NETBROWSE_F_SIGNIN) {
				ADD(", needs sign-in");
			}
		} else {
			// kai's summary alone: a server that sent no block
			ADD(", players %u/%u", (u32)row->players, (u32)row->maxplayers);
		}
		if (row->qflags & NET_QF_INPROGRESS) {
			ADD(", in progress");
		}
		if (row->qflags & NET_QF_PASSWORD) {
			ADD(", password");
		}
	}
	if (row->stale) {
		ADD(", stale (listed %s)", row->updated);
	}
	if (row->game[0] || row->client[0]) {
		ADD(", %s/%s", row->game[0] ? row->game : "?", row->client[0] ? row->client : "?");
	}
	if (why[0]) {
		ADD(" [cannot join: %s]", why);
	}
	if (!netBrowseRowShown(row, &g_NetBrowseFilter)) {
		ADD(" [hidden by Filters]");
	}
#undef ADD
}

/**
 * `servers` | `servers refresh`: the browser's rows, a line each. Runs on
 * the machine it is typed on - a client's own game answers, the host is not
 * asked. The first call opens the browser and most rows read `no answer
 * yet`; a moment later they have their answers.
 */
void netConServers(const char *arg)
{
	struct netbrowserow row;
	char line[300];

	// a client's game answers `servers` itself; a remote line asking the
	// host would run a browse here and print this machine's paths
	const struct netconorigin *from = netConOrigin();
	if (from && from->kind == NETCON_CLIENT) {
		netConPrintf("servers: only on your own machine");
		return;
	}

	if (strcmp(arg, "menu") == 0) {
		const char *why = netMenuOpenOnline();
		netConPrintf(why ? "servers: no menu - %s" : "servers: the Online menu is up%s", why ? why : "");
		return;
	}
	if (*arg && strcmp(arg, "refresh") != 0) {
		netConPrintf("servers: `servers`, `servers refresh` or `servers menu`");
		return;
	}
	netBrowseOpen();
	if (*arg) {
		netBrowseRefresh();
	}

	const s32 count = netBrowseCount();
	const char *err = netServersError();
	if (err[0]) {
		netConPrintf("servers: %s%s (%s)", count ? "showing the last good list - the file: " : "no list - ", err, netServersPath());
	}
	if (!count) {
		if (!err[0]) {
			netConPrintf("servers: the list is empty (%s)", netServersPath());
		}
		return;
	}
	for (s32 i = 0; i < count; i++) {
		if (netBrowseRow(i, &row)) {
			netBrowseLine(&row, i + 1, line, sizeof(line));
			netConPrintf("%s", line);
		}
	}
	netConPrintf("%d listed (%s)", count, netServersPath());
}
