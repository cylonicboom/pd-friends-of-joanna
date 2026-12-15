// A standing captain's lobby rights (board c-net-captain #526): the real
// netconsole.c and netcaptain.c (and netconman.c, where the tree has it)
// against a stubbed host. Lines
// go in the way CLC_CONSOLE hands them over (netConsoleExecFrom with a
// NETCON_CLIENT origin) and the test watches what the host would have done:
// which setters and kicks were called, what went to the diary, what the
// player was told.
//
// What it proves: who may run what (netConAllowed with the real verb table
// and Captain.Allow), the floor no list opens, a captain's kick rules
// (netConCaptainKickRefusal), that root and the intercom are untouched, that
// captaincy is asked of the client every line, and which lines a client
// forwards. What it cannot: that a kick drops a real peer, that the lobby
// window follows a captain's pick, or anything else that needs two games
// and a wire. That half is in-game.
//
// Run it with tools/ci/nettest-romfree <build dir>, which borrows the
// engine's defines and include set from a configured build the way
// conworld-test does. No ROM, no window, no network.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "types.h"
#include "constants.h"
#include "data.h"
#include "bss.h"
#include "config.h"
#include "net/net.h"
#include "net/playlist.h"
#include "mod.h"

// ------------------------------------------------------------ the host

struct netclient g_NetClients[NET_MAX_CLIENTS + 1];
struct netclient *g_NetLocalClient = &g_NetClients[0];
s32 g_NetMode = NETMODE_SERVER;
s32 g_NetNumClients;
u32 g_NetServerPort = 27100;
s32 g_StageNum = STAGE_CITRAINING;
s32 g_MainChangeToStageNum = -1;
s32 g_NetTeamStageIndex = 0;
s32 g_NetTeamDifficulty = 0;
u8 g_NetTeamRoles[MAX_PLAYERS] = { PLAYERROLE_BOND, PLAYERROLE_COOP, PLAYERROLE_COOP, PLAYERROLE_COOP };
struct netteamlobby g_NetTeamLobby;
struct solostage g_SoloStages[NUM_SOLOSTAGES];
struct stagetableentry g_Stages[sizeof(g_Stages) / sizeof(g_Stages[0])];
bool g_ProfOn;


// what the host was asked to do
static struct netclient *s_kicked[8];
static s32 s_numKicked;
static s32 s_starts, s_luas, s_ends, s_orders, s_readies;
static char s_sent[4][256]; // CLC_CONSOLE lines a client forwarded
static s32 s_numSent;

// the diary (pd.log) and what each player was shown
#define NLINES 64
static char s_diary[NLINES][400];
static s32 s_numDiary;
static struct { struct netclient *dst; char text[400]; } s_chat[NLINES];
static s32 s_numChat;
static char s_local[NLINES][400]; // the local chat ring
static s32 s_numLocal;

static void reset(void)
{
	s_numKicked = s_starts = s_luas = s_ends = s_orders = s_readies = 0;
	s_numSent = s_numDiary = s_numChat = s_numLocal = 0;
}

void sysLogPrintf(s32 level, const char *fmt, ...)
{
	va_list ap;
	(void)level;
	if (s_numDiary < NLINES) {
		va_start(ap, fmt);
		vsnprintf(s_diary[s_numDiary++], sizeof(s_diary[0]), fmt, ap);
		va_end(ap);
	}
}

void netChatPrintf(struct netclient *dst, const char *fmt, ...)
{
	va_list ap;
	if (s_numChat < NLINES) {
		s_chat[s_numChat].dst = dst;
		va_start(ap, fmt);
		vsnprintf(s_chat[s_numChat++].text, sizeof(s_chat[0].text), fmt, ap);
		va_end(ap);
	}
}

void netChatLogPush(const char *line)
{
	if (s_numLocal < NLINES) {
		snprintf(s_local[s_numLocal++], sizeof(s_local[0]), "%s", line);
	}
}

void netServerKick(struct netclient *cl, const u32 reason)
{
	(void)reason;
	if (s_numKicked < 8) {
		s_kicked[s_numKicked++] = cl;
	}
}

s32 netTeamStageUnlocked(s32 i) { return i >= 0 && i < 10; } // 10 and up are locked here
s32 netTeamSetStage(s32 i) { if (!netTeamStageUnlocked(i)) return 0; g_NetTeamStageIndex = i; return 1; }
void netTeamSetDifficulty(s32 d) { g_NetTeamDifficulty = d; }
s32 netTeamSetRoles(const u8 *roles, char *why, u32 whylen) { (void)why; (void)whylen; memcpy(g_NetTeamRoles, roles, sizeof(g_NetTeamRoles)); return 1; }
s32 netTeamCanStart(char *why, u32 whylen) { (void)why; (void)whylen; return 1; }
s32 netTeamStart(void) { s_starts++; return 1; }
void netTeamSetReady(s32 ready) { (void)ready; s_readies++; }
// the arena (netlobby.c), as much of it as the `match` and `sims` verbs touch
struct playlist g_NetPlaylist;
static s32 s_arena = 0, s_arenaNext = -1, s_arenaSims = 1, s_arenaDiff = 2;
s32 netArenaIsServer(void) { return s_arena; }
s32 netArenaSetMatch(s32 index, char *why, u32 whylen)
{
	if (index >= g_NetPlaylist.count) { snprintf(why, whylen, "the playlist has %d rows (match list)", (s32)g_NetPlaylist.count); return 0; }
	if (g_StageNum != STAGE_CITRAINING) { return 2; }
	s_arenaNext = index < 0 ? 0 : index;
	return 1;
}
s32 netArenaSetSims(s32 count, s32 diff, char *why, u32 whylen)
{
	(void)why; (void)whylen;
	if (g_StageNum != STAGE_CITRAINING) { return 2; }
	s_arenaSims = count;
	if (diff >= 0) { s_arenaDiff = diff; }
	return 1;
}
struct mpsetup g_MpSetup;
s32 netArenaIsCustom(void) { return 0; }
const char *netArenaStageName(s32 stagenum) { (void)stagenum; return "Arena"; }
const char *netArenaNextName(void) { return s_arenaNext >= 0 ? g_NetPlaylist.entries[s_arenaNext].name : ""; }
s32 netArenaStart(char *why, u32 whylen) { (void)why; (void)whylen; s_starts++; return 1; }
// the buddies and the loadout (netteam.c): a lobby with no mod operatives and
// a mission that deals no items
s32 g_NetTeamBuddies = 0;
u32 g_NetTeamBuddyOps[MAX_SEATS - 1];
s32 netTeamBuddySeats(s32 seated) { (void)seated; return g_NetTeamBuddies; }
s32 netTeamSetBuddies(s32 count) { g_NetTeamBuddies = count; return count; }
void netTeamSetBuddyOp(s32 index, u32 ophash) { g_NetTeamBuddyOps[index] = ophash; }
s32 modOperativeCount(void) { return 0; }
const struct modoperative *modOperativeAt(s32 index) { (void)index; return NULL; }
u32 modOperativeHash(s32 index) { (void)index; return 0; }
s32 modOperativeIndexForHash(u32 hash) { (void)hash; return -1; }
s32 netTeamSetLoadout(s32 weaponnum, s32 seat, char *why, u32 whylen) { (void)weaponnum; (void)seat; snprintf(why, whylen, "this mission deals no items"); return 0; }
s32 netTeamLoadoutHolder(const struct netteamlobby *lb, s32 index) { (void)lb; (void)index; return 0; }
void netTeamLoadoutName(s32 weaponnum, char *out, u32 outlen) { (void)weaponnum; snprintf(out, outlen, "item"); }
void netTeamLobbyBuild(void)
{
	g_NetTeamLobby.next = (s16)s_arenaNext;
	g_NetTeamLobby.numsims = (u8)s_arenaSims;
	g_NetTeamLobby.simdiff = (u8)s_arenaDiff;
}
s32 netClientSendConsole(const char *line)
{
	if (g_NetMode != NETMODE_CLIENT) {
		return 0;
	}
	if (s_numSent < 4) {
		snprintf(s_sent[s_numSent++], sizeof(s_sent[0]), "%s", line);
	}
	return 1;
}

// the rest of what the three files link against; none of it is on trial
char *langGet(s32 textid) { (void)textid; return "Stage"; }
s32 stageGetIndexByName(const char *name) { (void)name; return -1; }
void luaaiConsoleCommand(const char *arg) { (void)arg; s_luas++; }
void mainEndStage(void) { s_ends++; }
void profMark(const char *name) { (void)name; }
s32 sysArgCheck(const char *arg) { (void)arg; return 0; }
void configRegisterString(const char *key, char *var, u32 maxstr) { (void)key; (void)var; (void)maxstr; }
const char *fsFullPath(const char *rel) { return rel; }
static u32 s_now; // the host's clock, ms: the vote's deadline and the veto's cooldown read it
u32 enet_time_get(void) { return s_now; }
void configRegisterInt(const char *key, s32 *var, s32 min, s32 max) { (void)key; (void)var; (void)min; (void)max; }
void configRegisterUInt(const char *key, u32 *var, u32 min, u32 max) { (void)key; (void)var; (void)min; (void)max; }
struct missionconfig g_MissionConfig;
void netConServers(const char *arg) { (void)arg; } // netbrowse.c: the browser's rows, not this test's
void netConSignin(const char *arg) { (void)arg; } // netsignin.c: starts a helper, not this test's

// a frame on the host, `ms` later
static void tick(u32 ms)
{
	s_now += ms;
	netCaptainVoteTick();
}
s32 netVerifyRequired(void) { return 1; }
s32 netVerifyVerdict(const char *arg, char *out, s32 outlen) { (void)arg; snprintf(out, outlen, "verdict ran"); return 1; }
void netCaptainKeyLoad(void) {}
s32 netCaptainKeyNew(void) { return 0; }
s32 netCaptainKeySign(const u8 nonce[32], const u8 serverid[32], u8 pk[32], u8 sig[64]) { (void)nonce; (void)serverid; (void)pk; (void)sig; return 0; }
void netConState(const char *arg) { (void)arg; }
void netConList(const char *arg) { (void)arg; }
void netConSquad(const char *arg) { (void)arg; }
void netConTeleport(const char *arg) { (void)arg; }
void netConPlace(const char *arg) { (void)arg; }
void netConOrder(const char *arg) { (void)arg; s_orders++; }
void netConBody(const char *arg) { (void)arg; }
void netConView(const char *arg) { (void)arg; }
void netConHeadFit(const char *arg) { (void)arg; }

// the principal's spelling only has to be the same both times it is asked for
void netPkBase64(const u8 pk[32], char out[45])
{
	for (s32 i = 0; i < 43; i++) {
		out[i] = (char)('A' + (pk[i % 32] + i) % 26);
	}
	out[43] = '=';
	out[44] = '\0';
}

// ------------------------------------------------------------ the checks

static s32 s_fail = 0;
static s32 s_checks = 0;
static s32 s_done = 0;

static void check(const char *id, const char *what, s32 ok)
{
	printf("%s %s  %s\n", ok ? "PASS" : "FAIL", id, what);
	s_checks++;
	if (!ok) {
		s_fail++;
	}
}

// `quit` is exit(0): if the floor ever let one through, say so on the way out
static void early(void)
{
	if (!s_done) {
		printf("FAIL X00  the test was ended early (a `quit` got past the floor?)\n");
		fflush(stdout);
		_exit(1);
	}
}

static struct netclient *HOST, *ALICE, *BOB, *CAROL, *DAVE;

static struct netclient *seat(s32 i, const char *name)
{
	struct netclient *cl = &g_NetClients[i];
	memset(cl, 0, sizeof(*cl));
	cl->id = i;
	cl->state = CLSTATE_LOBBY;
	cl->playernum = i;
	snprintf(cl->settings.name, sizeof(cl->settings.name), "%s", name);
	return cl;
}

// a line from a remote player, the way netmsgClcConsoleRead runs it
static s32 asclient(struct netclient *cl, const char *line)
{
	struct netconorigin from = { NETCON_CLIENT, 0, cl, NULL, NULL, 1 };
	netConsoleExecFrom(line, &from);
	return from.ok;
}

static s32 asroot(const char *line)
{
	struct netconorigin from = { NETCON_ROOT, 0, NULL, NULL, NULL, 1 };
	netConsoleExecFrom(line, &from);
	return from.ok;
}

static s32 may(s32 kind, struct netclient *cl, const char *verb)
{
	struct netconorigin from = { kind, 0, cl, NULL, NULL, 1 };
	return netConAllowed(&from, verb);
}

// `man` is the manual's verb, and the manual is a layer above this test's
// home: with it linked (CAPTAINTEST_MAN) anyone may read it, without it
// there is no such verb to ask about
#ifdef CAPTAINTEST_MAN
#define MAY_MAN(who) may(NETCON_CLIENT, (who), "man")
#else
#define MAY_MAN(who) 1
#endif

static s32 diaryhas(const char *text)
{
	for (s32 i = 0; i < s_numDiary; i++) {
		if (strstr(s_diary[i], text)) {
			return 1;
		}
	}
	return 0;
}

static s32 diarycaptain(void)
{
	s32 n = 0;
	for (s32 i = 0; i < s_numDiary; i++) {
		n += strncmp(s_diary[i], "CAPTAIN ", 8) == 0;
	}
	return n;
}

// was `cl` (and nobody else) told something holding `text`?
static s32 told(struct netclient *cl, const char *text)
{
	s32 hit = 0;
	for (s32 i = 0; i < s_numChat; i++) {
		if (strstr(s_chat[i].text, text)) {
			if (s_chat[i].dst != cl) {
				return 0;
			}
			hit = 1;
		}
	}
	return hit;
}

static s32 localhas(const char *text)
{
	for (s32 i = 0; i < s_numLocal; i++) {
		if (strstr(s_local[i], text)) {
			return 1;
		}
	}
	return 0;
}

static void hub(void) { g_StageNum = STAGE_CITRAINING; g_MainChangeToStageNum = -1; }
static void mission(void) { g_StageNum = STAGE_CITRAINING + 1; g_MainChangeToStageNum = -1; }

int main(void)
{
	char pk[45];
	const char *why;

	atexit(early);

	// the host's own seat and four remotes. alice is a standing captain by
	// verified account, bob by a proved key; carol and dave are players
	HOST = seat(0, "host");
	ALICE = seat(1, "alice");
	BOB = seat(2, "bob");
	CAROL = seat(3, "carol");
	DAVE = seat(4, "dave");
	g_NetNumClients = 5;
	strcpy(ALICE->account, "did:plc:alice");
	BOB->haspk = 1;
	memset(BOB->pk, 7, sizeof(BOB->pk));
	// a key nobody listed, and an account nobody listed
	CAROL->haspk = 1;
	memset(CAROL->pk, 9, sizeof(CAROL->pk));
	strcpy(DAVE->account, "did:plc:dave");

	netPkBase64(BOB->pk, pk);
	snprintf(g_NetCaptainStanding, sizeof(g_NetCaptainStanding), "account:did:plc:alice,pk:%s", pk);
	check("S01", "the standing list took both principals", netCaptainStandingReload() == 2);
	check("S02", "alice and bob are standing, carol and dave are not",
			netCaptainIsStanding(ALICE) && netCaptainIsStanding(BOB) && !netCaptainIsStanding(CAROL) && !netCaptainIsStanding(DAVE));
	check("N01", "Captain.Enable is off by default", g_NetCaptainEnable == 0);
	check("N02", "with it off a standing captain holds nothing", netCaptainIsStanding(ALICE) && netCaptainRights(ALICE) == NETCAPTAIN_NONE
			&& !may(NETCON_CLIENT, ALICE, "stage") && !asclient(ALICE, "stage 3") && diarycaptain() == 0);
	g_NetCaptainElect = 1;
	reset();
	check("N03", "nobody nominates, and is told which switch", !asclient(CAROL, "nominate dave") && told(CAROL, "captains are off on this server (Captain.Enable)"));
	reset();
	check("N04", "the operator cannot appoint, and is told how to turn it on", !asroot("captain carol") && told(NULL, "set Captain.Enable=1") && netCaptainRights(CAROL) == NETCAPTAIN_NONE);
	reset();
	check("N05", "a bare `captain` says captains are off", asclient(DAVE, "captain") && told(DAVE, "captains are off on this server"));
	g_NetCaptainElect = 0;
	g_NetCaptainEnable = 1;
	reset();
	check("N06", "switched on, the standing captain has the rights", netCaptainRights(ALICE) == NETCAPTAIN_STANDING && may(NETCON_CLIENT, ALICE, "stage"));
	check("S03", "the default Captain.Allow is stage,diff,roles,options,kick,match,sims", strcmp(g_NetConCaptainAllow, "stage,diff,roles,options,kick,match,sims") == 0);

	// ---- who may run what
	check("R01", "a player may not run the lobby verbs",
			!may(NETCON_CLIENT, CAROL, "stage") && !may(NETCON_CLIENT, CAROL, "diff") && !may(NETCON_CLIENT, CAROL, "roles") && !may(NETCON_CLIENT, CAROL, "kick"));
	check("R02", "a player keeps the player verbs and Net.ClientAllow",
			may(NETCON_CLIENT, CAROL, "ready") && MAY_MAN(CAROL) && may(NETCON_CLIENT, CAROL, "order"));
	check("R03", "a standing captain may run what Captain.Allow lists",
			may(NETCON_CLIENT, ALICE, "stage") && may(NETCON_CLIENT, ALICE, "diff") && may(NETCON_CLIENT, ALICE, "roles") && may(NETCON_CLIENT, ALICE, "kick"));
	check("R04", "a second standing captain holds the same rights at the same time",
			may(NETCON_CLIENT, BOB, "stage") && may(NETCON_CLIENT, BOB, "diff") && may(NETCON_CLIENT, BOB, "roles") && may(NETCON_CLIENT, BOB, "kick")
			&& may(NETCON_CLIENT, ALICE, "stage"));
	check("R05", "a captain may not run what Captain.Allow does not list",
			!may(NETCON_CLIENT, ALICE, "start") && !may(NETCON_CLIENT, ALICE, "status") && !may(NETCON_CLIENT, ALICE, "say")
			&& !may(NETCON_CLIENT, ALICE, "teleport") && !may(NETCON_CLIENT, ALICE, "body"));
	check("R06", "a captain keeps a player's own verbs",
			may(NETCON_CLIENT, ALICE, "ready") && may(NETCON_CLIENT, ALICE, "order") && may(NETCON_CLIENT, ALICE, "captain"));
	check("R07", "root may run anything",
			may(NETCON_ROOT, NULL, "kick") && may(NETCON_ROOT, NULL, "lua") && may(NETCON_ROOT, NULL, "quit") && may(NETCON_ROOT, NULL, "standing")
			&& may(NETCON_ROOT, NULL, "endmission") && may(NETCON_ROOT, NULL, "nosuchverb"));
	check("R08", "the intercom is Api.Allow's, not Captain.Allow's",
			may(NETCON_API, NULL, "verdict") && may(NETCON_API, NULL, "standing") && !may(NETCON_API, NULL, "kick") && !may(NETCON_API, NULL, "stage"));
	check("R09", "an unknown verb is nobody's but root's", !may(NETCON_CLIENT, ALICE, "nosuchverb") && !may(NETCON_CLIENT, ALICE, "ban"));
	check("R10", "a client origin with no client is not a captain", !may(NETCON_CLIENT, NULL, "stage"));
	check("R11", "the host's own seat as a client origin is not a captain", !may(NETCON_CLIENT, HOST, "stage"));

	// the floor: listed or not, these stay shut
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,kick,start,say,lua,quit,endmission,place,standing,verdict,ban");
	check("F01", "lua, quit, endmission and place stay root's when Captain.Allow lists them",
			!may(NETCON_CLIENT, ALICE, "lua") && !may(NETCON_CLIENT, ALICE, "quit") && !may(NETCON_CLIENT, ALICE, "endmission") && !may(NETCON_CLIENT, ALICE, "place"));
	check("F02", "standing and verdict stay shut to a captain when Captain.Allow lists them (no promoting, no admitting)",
			!may(NETCON_CLIENT, ALICE, "standing") && !may(NETCON_CLIENT, ALICE, "verdict"));
	check("F03", "a verb that does not exist (ban) is not opened by listing it", !may(NETCON_CLIENT, ALICE, "ban"));
	check("F04", "an operator can open more to a captain (start, say)", may(NETCON_CLIENT, ALICE, "start") && may(NETCON_CLIENT, ALICE, "say"));
	check("F05", "and that opens nothing to a player", !may(NETCON_CLIENT, CAROL, "start") && !may(NETCON_CLIENT, CAROL, "say") && !may(NETCON_CLIENT, CAROL, "kick"));
	check("F06", "netConCaptainVerb agrees: the list less the floor",
			netConCaptainVerb("stage") && netConCaptainVerb("start") && !netConCaptainVerb("lua") && !netConCaptainVerb("standing") && !netConCaptainVerb("ban"));

	reset();
	check("F07", "a captain's `lua` does not run", !asclient(ALICE, "lua os.exit()") && s_luas == 0);
	check("F08", "and is told so, alone, and the diary has it", told(ALICE, "lua: not yours to run") && diaryhas("CAPTAIN refused alice id=1 lua os.exit()"));
	reset();
	check("F09", "a captain's `quit` and `endmission` do not run", !asclient(ALICE, "quit") && !asclient(ALICE, "endmission") && s_ends == 0);
	reset();
	check("F10", "`captain standing add` is still `standing`: refused for a captain",
			!asclient(ALICE, "captain standing add carol") && told(ALICE, "standing: not yours to run") && !netCaptainIsStanding(CAROL));
	reset();
	check("F11", "`standing add` straight is refused for a captain", !asclient(ALICE, "standing add carol") && !netCaptainIsStanding(CAROL));
	strcpy(g_NetConCaptainAllow, "");
	check("F12", "an empty Captain.Allow leaves a captain a player", !may(NETCON_CLIENT, ALICE, "stage") && !may(NETCON_CLIENT, ALICE, "kick") && may(NETCON_CLIENT, ALICE, "ready"));
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,kick");

	// ---- a captain's kick, the rule on its own
	hub();
	check("K01", "lobby: a captain may kick a player", netConCaptainKickRefusal(ALICE, CAROL, 1) == NULL);
	why = netConCaptainKickRefusal(ALICE, HOST, 1);
	check("K02", "lobby: not the host's seat (the server, the operator)", why && strstr(why, "host"));
	why = netConCaptainKickRefusal(ALICE, BOB, 1);
	check("K03", "lobby: not another standing captain", why && strstr(why, "standing captain"));
	check("K04", "and not the other way round either", netConCaptainKickRefusal(BOB, ALICE, 1) != NULL);
	check("K05", "lobby: not themselves", netConCaptainKickRefusal(ALICE, ALICE, 1) != NULL);
	why = netConCaptainKickRefusal(ALICE, CAROL, 0);
	check("K06", "mission: not even a player", why && strstr(why, "lobby"));
	check("K07", "mission: the host and a captain are refused there too",
			netConCaptainKickRefusal(ALICE, HOST, 0) != NULL && netConCaptainKickRefusal(ALICE, BOB, 0) != NULL);
	check("K08", "nobody is not kickable", netConCaptainKickRefusal(ALICE, NULL, 1) != NULL);

	// ---- lines, end to end
	reset();
	g_NetTeamStageIndex = 0;
	check("E01", "a player's `stage 3` is refused and changes nothing", !asclient(CAROL, "stage 3") && g_NetTeamStageIndex == 0);
	check("E02", "the player is told why, alone", told(CAROL, "stage: not yours to run - that is the host's, or a captain's"));
	check("E03", "a player's refusal is not a CAPTAIN line", diarycaptain() == 0);

	reset();
	check("E04", "a captain's `stage 3` picks the stage", asclient(ALICE, "stage 3") && g_NetTeamStageIndex == 3);
	check("E05", "the diary has `CAPTAIN stage alice id=1 3 ...`", diaryhas("CAPTAIN stage alice id=1 3 ") && diarycaptain() == 1);
	check("E06", "the reply goes to the captain alone", told(ALICE, "stage 3"));

	reset();
	check("E07", "the other captain's pick lands on top: last write wins", asclient(BOB, "stage 5") && g_NetTeamStageIndex == 5 && diaryhas("CAPTAIN stage bob id=2 5 "));
	reset();
	check("E08", "a locked stage is refused for a captain like anyone, and is no diary line",
			asclient(ALICE, "stage 12") && g_NetTeamStageIndex == 5 && diarycaptain() == 0 && told(ALICE, "locked"));
	reset();
	check("E09", "a captain's bare `stage` and `stage list` write no diary line", asclient(ALICE, "stage") && asclient(ALICE, "stage list") && diarycaptain() == 0);

	reset();
	check("E10", "a captain's `diff 2`", asclient(ALICE, "diff 2") && g_NetTeamDifficulty == 2 && diaryhas("CAPTAIN diff alice id=1 2 perfect agent"));
	reset();
	check("E11", "a captain's `roles c,b,a,n`", asclient(BOB, "roles c,b,a,n") && g_NetTeamRoles[1] == PLAYERROLE_BOND && g_NetTeamRoles[2] == PLAYERROLE_ANTI
			&& diaryhas("CAPTAIN roles bob id=2 c,b,a,n"));
	reset();
	check("E12", "a player's `diff 3` and `roles b,c,c,c` are refused", !asclient(DAVE, "diff 3") && !asclient(DAVE, "roles b,c,c,c")
			&& g_NetTeamDifficulty == 2 && g_NetTeamRoles[1] == PLAYERROLE_BOND && diarycaptain() == 0);

	reset();
	check("E13", "lobby: a captain kicks a player by name", asclient(ALICE, "kick carol") && s_numKicked == 1 && s_kicked[0] == CAROL);
	check("E14", "the diary has `CAPTAIN kick alice id=1 target=3 carol`", diaryhas("CAPTAIN kick alice id=1 target=3 carol") && diarycaptain() == 1);
	reset();
	check("E15", "and by id", asclient(BOB, "kick 4") && s_numKicked == 1 && s_kicked[0] == DAVE && diaryhas("CAPTAIN kick bob id=2 target=4 dave"));

	reset();
	check("E16", "a captain's kick of the other captain is refused", !asclient(ALICE, "kick bob") && s_numKicked == 0);
	check("E17", "refused out loud and in the diary", told(ALICE, "kick: a standing captain is not another's to kick")
			&& diaryhas("CAPTAIN kick alice id=1 refused target=2 bob"));
	reset();
	check("E18", "a captain's kick of the host's seat is refused, by name", !asclient(ALICE, "kick host") && s_numKicked == 0
			&& told(ALICE, "kick: the host's seat") && diaryhas("CAPTAIN kick alice id=1 refused target=0 host"));
	reset();
	check("E19", "and by id 0", !asclient(BOB, "kick 0") && s_numKicked == 0 && diaryhas("CAPTAIN kick bob id=2 refused target=0 host"));
	reset();
	check("E20", "a captain cannot kick themselves", !asclient(ALICE, "kick alice") && s_numKicked == 0);
	reset();
	check("E21", "a player's kick is refused whoever it names", !asclient(CAROL, "kick dave") && !asclient(CAROL, "kick alice") && s_numKicked == 0 && diarycaptain() == 0);

	mission();
	reset();
	check("E22", "mission: a captain's kick is refused", !asclient(ALICE, "kick carol") && s_numKicked == 0
			&& told(ALICE, "kick: a captain kicks in the lobby") && diaryhas("CAPTAIN kick alice id=1 refused target=3 carol"));
	reset();
	check("E23", "mission: root's kick is as it was", asroot("kick carol") && s_numKicked == 1 && s_kicked[0] == CAROL && diarycaptain() == 0);
	reset();
	check("E24", "mission: the captain is still one (the next pick is taken)", asclient(ALICE, "stage 4") && g_NetTeamStageIndex == 4);
	hub();
	reset();
	check("E25", "back in the lobby the same captain kicks again: captaincy rode the loop", asclient(ALICE, "kick carol") && s_numKicked == 1 && s_kicked[0] == CAROL);

	reset();
	check("E26", "root kicks a standing captain: the operator is outside all of this", asroot("kick bob") && s_numKicked == 1 && s_kicked[0] == BOB && diarycaptain() == 0);
	reset();
	check("E27", "root's kick still cannot find the host", asroot("kick host") && s_numKicked == 0);
	reset();
	check("E28", "root's lobby verbs write no CAPTAIN line", asroot("stage 2") && asroot("diff 1") && g_NetTeamStageIndex == 2 && diarycaptain() == 0);

	reset();
	check("E29", "a captain's player verbs are not captain actions", asclient(ALICE, "ready") && asclient(ALICE, "order 5 wait") && s_readies == 1 && s_orders == 1 && diarycaptain() == 0);

	reset();
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,kick,start");
	check("E30", "a verb the operator opened runs and is logged as typed", asclient(ALICE, "start") && s_starts == 1 && diaryhas("CAPTAIN start alice id=1"));
	check("E31", "and stays shut to a player", !asclient(CAROL, "start") && s_starts == 1);
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,kick");

	// rights follow the standing list as it is now, not as it was on join
	reset();
	check("E32", "off the standing list, the rights go with the next line", netCaptainStandingRm("account:did:plc:alice") == 1
			&& !asclient(ALICE, "stage 6") && g_NetTeamStageIndex == 2 && !may(NETCON_CLIENT, ALICE, "kick"));
	check("E33", "and the one still listed can now kick them", netConCaptainKickRefusal(BOB, ALICE, 1) == NULL);
	check("E34", "back on the list, back in force", netCaptainStandingAdd("account:did:plc:alice") == 1 && asclient(ALICE, "stage 6") && g_NetTeamStageIndex == 6);


	// ---- options: the mission's knobs (her 2026-10-27 ruling makes them a captain's)
	g_MissionConfig.pdmodehealth = g_MissionConfig.pdmodedamage = g_MissionConfig.pdmodeaccuracy = 128;
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,options,kick");
	reset();
	check("O01", "anyone reads the options, and is answered alone", asclient(CAROL, "options") && told(CAROL, "options enemyhealth 128, enemydamage 128, enemyaccuracy 128"));
	reset();
	check("O02", "a player cannot set one", !asclient(CAROL, "options enemyhealth 200") && g_MissionConfig.pdmodehealth == 128 && told(CAROL, "not yours to set") && diarycaptain() == 0);
	reset();
	check("O03", "a captain sets one, and the diary has it", asclient(ALICE, "options enemyhealth 200") && g_MissionConfig.pdmodehealth == 200
			&& diaryhas("CAPTAIN options alice id=1 enemyhealth 200 was=128") && told(ALICE, "options enemyhealth 200 (was 128)"));
	reset();
	check("O04", "a value out of range and an option that is not one are refused", !asclient(ALICE, "options enemydamage 256") && !asclient(ALICE, "options enemydamage -1")
			&& !asclient(ALICE, "options enemydamage 12x") && !asclient(ALICE, "options friendlyfire 1") && g_MissionConfig.pdmodedamage == 128 && diarycaptain() == 0);
	reset();
	check("O05", "root sets one with no captain line", asroot("options enemyaccuracy 0") && g_MissionConfig.pdmodeaccuracy == 0 && diarycaptain() == 0);
	reset();
	check("O06", "one name reads one option", asclient(DAVE, "options enemyaccuracy") && told(DAVE, "options enemyaccuracy 0"));
	reset();
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,kick");
	check("O07", "off Captain.Allow, a captain reads but does not set", asclient(ALICE, "options") && !asclient(ALICE, "options enemyhealth 10") && g_MissionConfig.pdmodehealth == 200);
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,options,kick");
	{
		struct netconorigin api = { NETCON_API, 0, NULL, NULL, NULL, 1 };
		netConsoleExecFrom("options enemyhealth 1", &api);
		check("O08", "the intercom does not set one unless Api.Allow says so", !api.ok && g_MissionConfig.pdmodehealth == 200);
	}
	reset();
	mission();
	check("O09", "set during a mission, it is the next mission's", asclient(ALICE, "options enemyhealth 128") && g_MissionConfig.pdmodehealth == 128 && told(ALICE, "from the next mission"));
	hub();

	// ---- match and sims: a Combat Simulator lobby's two (proto 97)
	reset();
	hub();
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,options,kick,match,sims");
	check("M01", "off an arena server the verbs say so", !asclient(ALICE, "match 1") && told(ALICE, "match: this is not a Combat Simulator server")
			&& !asclient(ALICE, "sims 2") && told(ALICE, "sims: this is not a Combat Simulator server"));
	s_arena = 1;
	g_NetPlaylist.count = 3;
	strcpy(g_NetPlaylist.entries[0].name, "Complex");
	strcpy(g_NetPlaylist.entries[1].name, "Felicity");
	strcpy(g_NetPlaylist.entries[2].name, "Temple - Capture the Case");
	s_arenaNext = 0;
	reset();
	check("M02", "anyone reads the match, and is answered alone", asclient(CAROL, "match") && told(CAROL, "match 0 Complex, 1 sims") && diarycaptain() == 0);
	reset();
	check("M03", "a player cannot pick one", !asclient(CAROL, "match 1") && s_arenaNext == 0 && told(CAROL, "match: not yours to pick") && diarycaptain() == 0);
	reset();
	check("M04", "a captain picks by number, and the diary has it", asclient(ALICE, "match 1") && s_arenaNext == 1
			&& diaryhas("CAPTAIN match alice id=1 1 Felicity") && told(ALICE, "match 1 Felicity, 1 sims"));
	reset();
	check("M05", "a captain picks by part of the name", asclient(ALICE, "match capture") && s_arenaNext == 2 && told(ALICE, "match 2 Temple - Capture the Case"));
	reset();
	check("M06", "a row that is not there is refused before the rights are asked", !asclient(ALICE, "match 7") && !asclient(ALICE, "match nowhere")
			&& s_arenaNext == 2 && told(ALICE, "match: no row called 'nowhere' (match list)") && diarycaptain() == 0);
	reset();
	check("M07", "the list marks the next row", asclient(DAVE, "match list") && told(DAVE, "2 Temple - Capture the Case  (next)") && told(DAVE, "0 Complex"));
	reset();
	check("M08", "a captain sets the sims, and the diary has it", asclient(ALICE, "sims 4 hard") && s_arenaSims == 4 && s_arenaDiff == 3
			&& diaryhas("CAPTAIN sims alice id=1 4 hard") && told(ALICE, "sims 4 hard"));
	reset();
	check("M09", "the count alone keeps the difficulty; a digit reads as one", asclient(ALICE, "sims 2") && s_arenaSims == 2 && s_arenaDiff == 3
			&& asclient(ALICE, "sims 2 0") && s_arenaDiff == 0 && told(ALICE, "sims 2 meat"));
	reset();
	check("M10", "sims out of range or misspelt are refused", !asclient(ALICE, "sims 9") && !asclient(ALICE, "sims -1") && !asclient(ALICE, "sims 2 brutal")
			&& !asclient(ALICE, "sims two") && s_arenaSims == 2 && diarycaptain() == 0);
	reset();
	check("M11", "a player reads the sims and cannot set them", asclient(CAROL, "sims") && told(CAROL, "sims 2 meat") && !asclient(CAROL, "sims 3")
			&& s_arenaSims == 2 && told(CAROL, "sims: not yours to set"));
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,options,kick");
	reset();
	check("M12", "off Captain.Allow, a captain reads but does not pick", asclient(ALICE, "match") && !asclient(ALICE, "match 0") && !asclient(ALICE, "sims 1") && s_arenaNext == 2 && s_arenaSims == 2);
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,options,kick,match,sims");
	reset();
	check("M13", "root picks with no captain line", asroot("match 0") && s_arenaNext == 0 && asroot("sims 1 normal") && s_arenaSims == 1 && diarycaptain() == 0);
	reset();
	mission();
	check("M14", "picked during a match, it is kept for the lobby after it", asclient(ALICE, "match 1") && s_arenaNext == 0 && told(ALICE, "match 1 Felicity - after this match")
			&& asclient(ALICE, "sims 3 easy") && s_arenaSims == 1 && told(ALICE, "sims 3 easy - after this match"));
	hub();
	reset();
	check("M15", "start is not a captain's by default, and root's starts the match", !asclient(ALICE, "start") && s_starts == 0 && asroot("start") && s_starts == 1);
	s_arena = 0;
	g_NetPlaylist.count = 0;
	strcpy(g_NetConCaptainAllow, "stage,diff,roles,options,kick");

	// ---- the vote: no standing captain aboard, four crew
	netCaptainStandingRm("account:did:plc:alice");
	{
		char bobpk[64];
		netCaptainPrincipalFor(BOB, bobpk, sizeof(bobpk));
		netCaptainStandingRm(bobpk);
	}
	tick(0);
	reset();
	check("V01", "with Captain.Elect off nobody nominates", !asclient(CAROL, "nominate dave") && told(CAROL, "Captain.Elect is off") && diarycaptain() == 0);
	g_NetCaptainElect = 1;
	reset();
	check("V02", "root does not nominate or vote: the operator appoints", !asroot("nominate dave") && !asroot("vote yes") && diarycaptain() == 0);
	reset();
	check("V03", "a crew member opens a vote and the room is told", asclient(CAROL, "nominate dave") && diaryhas("CAPTAIN nominate name=dave id=4 account=did:plc:dave by=3")
			&& told(NULL, "carol nominates dave for captain"));
	check("V04", "one yes of four seats nobody", netCaptainRights(DAVE) == NETCAPTAIN_NONE && !may(NETCON_CLIENT, DAVE, "stage"));
	reset();
	check("V05", "a second nomination waits for the first", !asclient(ALICE, "nominate bob") && told(ALICE, "already open"));
	check("V06", "a vote wants yes or no", !asclient(ALICE, "vote maybe"));
	reset();
	check("V07", "half is not a majority", asclient(ALICE, "vote yes") && netCaptainRights(DAVE) == NETCAPTAIN_NONE && !diaryhas("CAPTAIN elected"));
	check("V08", "more than half seats the nominee", asclient(BOB, "vote yes") && netCaptainRights(DAVE) == NETCAPTAIN_ELECTED
			&& diaryhas("CAPTAIN elected name=dave id=4 account=did:plc:dave yes=3 no=0 of=4") && told(NULL, "dave is captain"));
	reset();
	check("V09", "the elected captain holds the lobby verbs", asclient(DAVE, "stage 7") && g_NetTeamStageIndex == 7 && diaryhas("CAPTAIN stage dave id=4 7")
			&& asclient(DAVE, "options enemydamage 90") && g_MissionConfig.pdmodedamage == 90);
	check("V10", "and nobody else gained them", !asclient(CAROL, "stage 1") && g_NetTeamStageIndex == 7 && netCaptainRights(CAROL) == NETCAPTAIN_NONE);
	reset();
	check("V11", "an elected captain does not kick themselves or the host", !asclient(DAVE, "kick dave") && !asclient(DAVE, "kick 0") && s_numKicked == 0);
	check("V12", "but kicks crew in the lobby", asclient(DAVE, "kick carol") && s_numKicked == 1 && s_kicked[0] == CAROL);
	check("V13", "nominating the sitting captain is refused", !asclient(BOB, "nominate dave"));

	// a mutiny is a nomination of someone else that wins
	reset();
	check("V14", "a mutiny: a nomination of someone else", asclient(ALICE, "nominate carol") && asclient(DAVE, "vote no") && asclient(BOB, "vote yes")
			&& netCaptainRights(DAVE) == NETCAPTAIN_ELECTED);
	check("V15", "that wins: the chair changes hands", asclient(CAROL, "vote yes") && netCaptainRights(CAROL) == NETCAPTAIN_ELECTED && netCaptainRights(DAVE) == NETCAPTAIN_NONE
			&& diaryhas("CAPTAIN elected name=carol id=3 yes=3 no=1 of=4") && !asclient(DAVE, "stage 2"));

	// voted down, a changed mind, the clock
	reset();
	check("V16", "no from half the crew ends it", asclient(BOB, "nominate dave") && asclient(ALICE, "vote no") && asclient(CAROL, "vote no")
			&& diaryhas("CAPTAIN failed name=dave id=4 account=did:plc:dave yes=1 no=2 of=4 why=voted-down") && netCaptainRights(CAROL) == NETCAPTAIN_ELECTED);
	reset();
	asclient(DAVE, "nominate alice");
	asclient(BOB, "vote yes");
	asclient(BOB, "vote no");
	check("V17", "a voter's last word is the one counted", !diaryhas("CAPTAIN elected") && !diaryhas("CAPTAIN failed") && told(BOB, "(1 yes, 1 no of 4)"));
	tick(59000);
	check("V18", "the vote is still open a second before time", !diaryhas("CAPTAIN failed"));
	tick(1000);
	check("V19", "and fails when Captain.VoteSecs runs out", diaryhas("CAPTAIN failed name=alice id=1 account=did:plc:alice yes=1 no=1 of=4 why=timeout") && netCaptainRights(ALICE) == NETCAPTAIN_NONE);

	// people leaving
	reset();
	asclient(DAVE, "nominate bob");
	BOB->state = CLSTATE_DISCONNECTED;
	tick(16);
	check("V20", "a nominee who leaves takes the vote with them", diaryhas("why=left") && asclient(DAVE, "nominate alice"));
	BOB->state = CLSTATE_LOBBY;
	// alice is up with dave's yes; of three crew, a second yes is a majority
	reset();
	asclient(ALICE, "vote no");
	asclient(BOB, "vote no");
	check("V21", "(the open vote is voted down)", diaryhas("why=voted-down"));
	reset();
	CAROL->state = CLSTATE_DISCONNECTED;
	tick(16);
	check("V22", "a captain who leaves empties the chair", diaryhas("CAPTAIN left name=carol id=3") && told(NULL, "the chair is empty"));
	CAROL->state = CLSTATE_LOBBY;
	tick(16);
	check("V23", "and coming back does not put them in it", netCaptainRights(CAROL) == NETCAPTAIN_NONE && !asclient(CAROL, "stage 1"));

	// the operator's thumb
	reset();
	check("V24", "the operator appoints with no vote", asroot("captain dave") && netCaptainRights(DAVE) == NETCAPTAIN_ELECTED && diaryhas("CAPTAIN appoint name=dave id=4 account=did:plc:dave by=console"));
	reset();
	{
		struct netconorigin api = { NETCON_API, 0, NULL, NULL, NULL, 1 };
		netConsoleExecFrom("captain carol", &api);
		check("V25", "appointing is not a player's, a captain's or the intercom's", !api.ok && !asclient(CAROL, "captain carol") && !asclient(DAVE, "captain carol")
				&& !asclient(DAVE, "captain none") && !asclient(CAROL, "captain veto") && netCaptainRights(DAVE) == NETCAPTAIN_ELECTED && diarycaptain() == 0);
	}
	reset();
	check("V26", "anyone asks who the captain is, and is answered alone", asclient(BOB, "captain") && told(BOB, "captain: #4 dave (the chair)"));
	reset();
	check("V27", "an appointed captain can be mutinied like an elected one", asclient(ALICE, "nominate bob") && asclient(BOB, "vote yes") && asclient(CAROL, "vote yes")
			&& netCaptainRights(BOB) == NETCAPTAIN_ELECTED && netCaptainRights(DAVE) == NETCAPTAIN_NONE);
	reset();
	asclient(ALICE, "nominate carol");
	check("V28", "a veto kills the open vote", asroot("captain veto") && diaryhas("CAPTAIN veto by=console name=carol id=3") && diaryhas("why=veto") && netCaptainRights(BOB) == NETCAPTAIN_ELECTED);
	reset();
	check("V29", "and bars the nominee for Captain.VetoCooldown", !asclient(ALICE, "nominate carol") && told(ALICE, "vetoed carol") && asclient(ALICE, "nominate dave"));
	asroot("captain veto");
	tick(300000);
	check("V30", "after which they can be put up again", asclient(ALICE, "nominate carol"));
	asroot("captain veto");
	tick(300000);
	check("V31", "a veto with nothing open is refused", !asroot("captain veto"));

	// Captain.Cosign
	g_NetCaptainCosign = 1;
	reset();
	asclient(ALICE, "nominate dave");
	asclient(CAROL, "vote yes");
	asclient(BOB, "vote yes");
	check("V32", "with Captain.Cosign a won vote waits", diaryhas("CAPTAIN pending name=dave") && netCaptainRights(DAVE) == NETCAPTAIN_NONE && netCaptainRights(BOB) == NETCAPTAIN_ELECTED
			&& !asclient(DAVE, "vote no"));
	check("V33", "the operator's signature seats them", asroot("captain sign") && netCaptainRights(DAVE) == NETCAPTAIN_ELECTED && diaryhas("yes=3 no=0 of=4 signed=console"));
	reset();
	asclient(ALICE, "nominate carol");
	asclient(BOB, "vote yes");
	asclient(CAROL, "vote yes");
	tick(60000);
	check("V34", "unsigned, it runs out on the same clock", diaryhas("why=timeout") && netCaptainRights(DAVE) == NETCAPTAIN_ELECTED && !asroot("captain sign"));
	g_NetCaptainCosign = 0;

	// a standing captain and the chair
	reset();
	netCaptainStandingAdd("account:did:plc:alice");
	tick(16);
	check("V35", "a standing captain aboard displaces the chair: crew again, not kicked", diaryhas("CAPTAIN displaced name=dave id=4 account=did:plc:dave by=standing")
			&& netCaptainRights(DAVE) == NETCAPTAIN_NONE && netCaptainRights(ALICE) == NETCAPTAIN_STANDING && s_numKicked == 0 && !asclient(DAVE, "stage 1"));
	reset();
	check("V36", "no vote while a standing captain is aboard", !asclient(BOB, "nominate carol") && told(BOB, "a standing captain is aboard"));
	check("V37", "and no appointment either", !asroot("captain carol") && netCaptainRights(CAROL) == NETCAPTAIN_NONE);
	netCaptainStandingRm("account:did:plc:alice");
	tick(16);
	check("V38", "when the last one leaves the chair is vacant: the displaced captain does not get it back", netCaptainRights(DAVE) == NETCAPTAIN_NONE && asclient(BOB, "nominate carol"));
	asclient(ALICE, "vote no");
	asclient(DAVE, "vote no");

	// names with spaces, for the sidecar's k=v reader
	reset();
	strcpy(DAVE->settings.name, "joanna dark");
	strcpy(DAVE->uuid, "018f-test");
	check("V39", "a name's spaces go to the diary as underscores, with the uuid", asroot("captain 4") && diaryhas("CAPTAIN appoint name=joanna_dark id=4 uuid=018f-test account=did:plc:dave by=console"));
	strcpy(DAVE->settings.name, "dave");
	DAVE->uuid[0] = '\0';

	// striking the colours
	netCaptainStandingAdd("account:did:plc:alice");
	tick(16);
	reset();
	check("V40", "`captain none` clears the chair and suspends the standing captains", asroot("captain none") && diaryhas("CAPTAIN none by=console")
			&& netCaptainRights(ALICE) == NETCAPTAIN_NONE && netCaptainRights(DAVE) == NETCAPTAIN_NONE && !asclient(ALICE, "stage 3") && netCaptainSuspended());
	check("V41", "a suspended standing captain still cannot be kicked by a captain", asroot("captain carol") && netCaptainRights(CAROL) == NETCAPTAIN_ELECTED && !asclient(CAROL, "kick alice") && s_numKicked == 0);
	asroot("stage 6");

	// ---- the manual's who: line
	reset();
#ifdef CAPTAINTEST_MAN
	asroot("man kick");
	check("M01", "`man kick` says a captain may", told(NULL, "captain on this host (Captain.Allow)"));
	reset();
	asroot("man lua");
	check("M02", "`man lua` does not", !told(NULL, "captain on this host") && told(NULL, "Root only"));
	reset();
	asroot("man standing");
	check("M03", "`man standing` does not", !told(NULL, "captain on this host"));
#endif

	// ---- a client's side: what it hands to the host
	g_NetMode = NETMODE_CLIENT;
	g_NetLocalClient = &g_NetClients[NET_MAX_CLIENTS];
	seat(NET_MAX_CLIENTS, "alice");
	{
		struct netconorigin chat = { NETCON_ROOT, 1, NULL, NULL, NULL, 1 };
		reset();
		netConsoleExecFrom("/stage 3", &chat);
		netConsoleExecFrom("/kick carol", &chat);
		netConsoleExecFrom("/roles b,c,a,n", &chat);
		netConsoleExecFrom("/diff 2", &chat);
		check("C01", "a client's chat sends stage, kick, roles and diff lines to the host whole",
				s_numSent == 4 && !strcmp(s_sent[0], "/stage 3") && !strcmp(s_sent[1], "/kick carol") && !strcmp(s_sent[2], "/roles b,c,a,n") && !strcmp(s_sent[3], "/diff 2"));
		check("C02", "and changes nothing on the client itself", s_numKicked == 0 && g_NetTeamStageIndex == 6);
		reset();
		netConsoleExecFrom("/start", &chat);
		netConsoleExecFrom("/stage list", &chat);
		check("C03", "start and `stage list` go to the host too", s_numSent == 2 && !strcmp(s_sent[0], "/start") && !strcmp(s_sent[1], "/stage list"));
		reset();
		netConsoleExecFrom("/stage", &chat);
		netConsoleExecFrom("/status", &chat);
		netConsoleExecFrom("/lua x", &chat);
		netConsoleExecFrom("/standing add carol", &chat);
		check("C04", "a bare stage, status, lua and standing are not sent from chat", s_numSent == 0 && s_luas == 0 && localhas("commands are host only"));
		reset();
		netConsoleExecFrom("/order 5 wait", &chat);
		check("C05", "order still goes, as before", s_numSent == 1 && s_orders == 0);
	}
	{
		struct netconorigin chat = { NETCON_ROOT, 1, NULL, NULL, NULL, 1 };
		reset();
		netConsoleExecFrom("/nominate carol", &chat);
		netConsoleExecFrom("/vote yes", &chat);
		netConsoleExecFrom("/options enemyhealth 9", &chat);
		netConsoleExecFrom("/captain", &chat);
		check("C08", "nominate, vote, options and a bare captain go to the host",
				s_numSent == 4 && !strcmp(s_sent[0], "/nominate carol") && !strcmp(s_sent[1], "/vote yes") && !strcmp(s_sent[2], "/options enemyhealth 9") && !strcmp(s_sent[3], "/captain"));
		reset();
		netConsoleExecFrom("/captain key", &chat);
		check("C09", "`captain key` is this machine's own and is not sent", s_numSent == 0);
	}
	reset();
	asroot("stage");
	check("C06", "a client's own console reads a bare `stage` locally", s_numSent == 0);
	reset();
	check("C07", "a client is never a captain on its own say-so", !may(NETCON_CLIENT, ALICE, "stage"));

	printf("%d checks, %d failed\n", s_checks, s_fail);
	fflush(stdout);
	s_done = 1;
	return s_fail ? 1 : 0;
}
