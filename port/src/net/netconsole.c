/**
 * The server console: a Quake-style command line on the server's terminal
 * (`--console`, read from stdin once a frame) and in the host's fojOS chat
 * line (a line starting with '/'). Both feed one small dispatcher.
 *
 * Replies go out as chat: on a host they are logged, pushed into the chat
 * ring and broadcast to every client (netChatPrintf), so the terminal, the
 * host's chat window and every client's chat window show the same lines.
 * Offline they are logged and pushed into the local ring only.
 *
 * Every line arrives with an ORIGIN (struct netconorigin): the terminal and
 * the host's own chat line are root and may run anything; a remote player's
 * line (CLC_CONSOLE) may run only the player verbs and what
 * `Net.ClientAllow` lists, plus what `Captain.Allow` lists when that player
 * holds a captain's rights - on the standing list, or in the chair the crew
 * voted them into (netCaptainRights, c-net-captain #526); the
 * intercom (c-net-api-port) may run only what `Api.Allow` lists, and a few
 * verbs are a hard floor no allow-list opens (lua, quit). netConAllowed()
 * is the one place that rule lives. Replies follow the origin: broadcast as
 * chat for root, to that one client for a client, to the origin's reply
 * callback for the intercom. The terminal is the server's own; whoever has
 * it already has a shell on the box.
 *
 * This is fojo's set, not kai's netConsoleCommand (net.c), which has no
 * callers here and assumes features that were not ported.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifndef _WIN32
#include <poll.h>
#include <strings.h>
#include <unistd.h>
#endif
#include "types.h"
#include "constants.h"
#include "data.h"
#include "bss.h"
#include "game/lang.h"
#include "game/stagetable.h"
#include "game/luaai.h"
#include "lib/main.h"
#include "system.h"
#include "config.h"
#include "mod.h"
#include "net/net.h"
#include "net/playlist.h"
#include "net/netbrowse.h"
#include "net/netsignin.h"
#include "prof.h"

#define NETCON_LINE 256

extern s32 g_MainChangeToStageNum; // lib/main.c

static s32 s_conInit = 0;
static s32 s_conOn = 0;
static char s_conBuf[NETCON_LINE];
static s32 s_conLen = 0;

// the origin of the line being run right now; NULL outside netConsoleExecFrom
static struct netconorigin *s_conFrom = NULL;

// Api.Allow: the verbs the intercom origin may run, comma separated. The
// default is the sidecar's (verdict, standing) and the read-only world
// verbs fojo-tui polls (state, list, squad). teleport and order are not in it: a
// dev box that wants the map's clicks to act adds them in pd.ini.
char g_NetConApiAllow[128] = "verdict,standing,state,list,squad";

// Net.ClientAllow: the verbs a remote player's line (CLC_CONSOLE) may run on
// the host beyond the player verbs. order is in by default - netconworld.c
// limits it to chrs on that player's side; teleport is a host's call.
char g_NetConClientAllow[128] = "order";

// Captain.Allow: the verbs a captain's line may run on the host on top of a
// player's (c-net-captain #526, her 2026-10-27 ruling: a captain holds lobby
// rights - stage, difficulty, roles, options, kick). `options` here opens
// the setting form of that verb; reading it is anyone's. match and sims are
// the Combat Simulator lobby's two (proto 97), set forms likewise. start is not in
// it: the ready-up starts a mission, and skipping it is a host's call.
// Whatever is written here, a CONV_FLOOR or CONV_NOCAPTAIN verb stays shut,
// and a captain's kick keeps its own floor (netConCaptainKickRefusal).
char g_NetConCaptainAllow[128] = "stage,diff,roles,options,kick,match,sims";

// the verb table: name, who may run it, help text. CONV_PLAYER verbs are any
// origin's; CONV_FLOOR verbs are root's whatever an allow-list says; the
// rest are root's, or an origin's when its allow-list names them.
#define CONV_PLAYER  0x1
#define CONV_FLOOR   0x2
#define CONV_FORWARD 0x4 // on a client, sent to the host as CLC_CONSOLE and run there
#define CONV_NOCAPTAIN 0x8 // never a captain's, whatever Captain.Allow says: promoting and admitting stay the operator's
#define CONV_FORWARDSET 0x10 // as CONV_FORWARD, but only with an argument: bare, it reads this machine's own
struct netconverb {
	const char *name;
	u32 flags;
};
// A verb added here owes a line in `help` and a page in netconman.c, in the
// same commit; a sub-command owes its form in the verb's page and a sub page
// if it takes arguments. tools/bin/conman-check fails on a verb with no page
// and cannot see a sub-command, so that one is yours to remember.
// docs/console-man.md, "a new verb or a new sub-command".
static const struct netconverb s_conVerbs[] = {
	{ "help",       CONV_PLAYER },
	{ "?",          CONV_PLAYER },
	{ "man",        CONV_PLAYER }, // netconman.c: `man [verb]`, the manual page for a verb
	{ "mark",       CONV_PLAYER }, // `mark <text>`: a marker in the --profdump trace and pd.log
	{ "status",     0 },
	{ "players",    0 },
	{ "servers",    CONV_PLAYER }, // netbrowse.c: the browser's rows, read on the machine it is typed on
	{ "signin",     CONV_PLAYER }, // netsignin.c: start the helper's sign-in by code on the machine it is typed on
	{ "kick",       CONV_FORWARD },    // root's on the host; a client's goes there for Captain.Allow to judge
	{ "say",        0 },
	{ "stage",      CONV_FORWARDSET }, // a pick, or `stage list` (the host's save decides what is unlocked)
	{ "roles",      CONV_FORWARDSET },
	{ "diff",       CONV_FORWARDSET },
	{ "ready",      CONV_PLAYER },
	{ "unready",    CONV_PLAYER },
	{ "options",    CONV_PLAYER | CONV_FORWARD }, // the mission's knobs: anyone reads them on the host; setting re-checks the rights (netConMaySet)
	{ "loadout",    CONV_PLAYER | CONV_FORWARD }, // a Team Mission's items and who holds each: anyone reads it on the host; dealing re-checks the rights as `roles`
	{ "buddies",    CONV_PLAYER | CONV_FORWARD }, // a Team Mission's Perfect Buddies: anyone reads them on the host; setting re-checks the rights as `roles`
	{ "match",      CONV_PLAYER | CONV_FORWARD }, // a Combat Simulator lobby's next match: anyone reads it on the host; picking re-checks the rights (netConMaySet)
	{ "sims",       CONV_PLAYER | CONV_FORWARD }, // ...and its simulants, the same way
	{ "captain",    CONV_PLAYER }, // bare: who holds rights; `key [new]` is the player's own; `standing ...` re-checks as `standing`; the rest is root's
	{ "nominate",   CONV_PLAYER | CONV_FORWARD }, // the crew's: open a vote on a captain (netcaptainvote.c)
	{ "vote",       CONV_PLAYER | CONV_FORWARD }, // the crew's: yes | no on the open nomination
	{ "standing",   CONV_NOCAPTAIN }, // list | reload | add <who> | rm <who>; Api.Allow's default opens it for the sidecar
	{ "start",      CONV_FORWARD },    // not in Captain.Allow's default; forwarded so an operator who lists it gets what they asked for
	{ "verdict",    CONV_NOCAPTAIN },
	{ "state",      0 },           // netconworld.c: who is where, paged
	{ "list",       0 },           // rooms | pads | chrs | weapons, paged
	{ "squad",      0 },           // the issuer's side: health, shield, guns
	{ "teleport",   CONV_FORWARD }, // a player to an anchor: the issuer's own, or `player <n>` / `players` for root
	{ "place",      CONV_FLOOR },   // a chr to an anchor, now: no walking
	{ "order",      CONV_FORWARD }, // a chr's queue: goto <anchor> | wait | release
	{ "body",       0 },           // netconbody.c: the proportion editor's joint scales
	{ "view",       0 },           // third | first, the issuer's own camera
	{ "headfit",    0 },           // netconbody.c: one head on one body, adjusted live
	{ "endmission", CONV_FLOOR },
	{ "lua",        CONV_FLOOR },
	{ "quit",       CONV_FLOOR },
};

static const struct netconverb *netConFindVerb(const char *cmd)
{
	for (u32 i = 0; i < ARRAYCOUNT(s_conVerbs); i++) {
		if (strcmp(s_conVerbs[i].name, cmd) == 0) {
			return &s_conVerbs[i];
		}
	}
	return NULL;
}

// is `verb` in the comma-separated allow-list `list`? exact, case-insensitive
static s32 netConListHas(const char *list, const char *verb)
{
	const size_t n = strlen(verb);
	const char *p = list;

	while (*p) {
		while (*p == ',' || *p == ' ') {
			p++;
		}
		const char *e = p;
		while (*e && *e != ',' && *e != ' ') {
			e++;
		}
		if ((size_t)(e - p) == n && strncasecmp(p, verb, n) == 0) {
			return 1;
		}
		p = e;
	}
	return 0;
}

/**
 * Is this one of the verbs a standing captain holds? What Captain.Allow
 * lists, less the hard floor: a CONV_FLOOR verb (lua, quit, endmission,
 * place) and a CONV_NOCAPTAIN one (standing, verdict) are never a captain's.
 * A ban verb, when there is one, wants one of those two flags.
 */
s32 netConCaptainVerb(const char *verb)
{
	const struct netconverb *v = netConFindVerb(verb);

	if (!v || (v->flags & (CONV_FLOOR | CONV_NOCAPTAIN))) {
		return 0;
	}
	return netConListHas(g_NetConCaptainAllow, verb);
}

/**
 * May this client set what `verb` sets, when it asks outside the console
 * (a captain's Match Setup comes as CLC_ADMIN_SETUP, not as a line)? The
 * rule netConMaySet applies to a client's line: Net.ClientAllow, or a
 * captain's rights and Captain.Allow. 2 when only the captain's rights
 * opened it - a captain action, which owes the diary a CAPTAIN line.
 */
s32 netConClientMay(const struct netclient *cl, const char *verb)
{
	if (g_NetMode != NETMODE_SERVER || !cl) {
		return 0;
	}
	if (cl == g_NetLocalClient || netConListHas(g_NetConClientAllow, verb)) {
		return 1;
	}
	if (netCaptainRights(cl) != NETCAPTAIN_NONE && netConCaptainVerb(verb)) {
		return 2;
	}
	return 0;
}

// the captain a line came from, or NULL. Asked of the client every time,
// never remembered: a captain is one for as long as netCaptainRights says so
// (on the standing list, or in the chair) - in the lobby, in a mission and
// back again.
static const struct netclient *netConCaptainFrom(const struct netconorigin *from)
{
	if (g_NetMode != NETMODE_SERVER || !from || from->kind != NETCON_CLIENT || !from->cl || from->cl == g_NetLocalClient) {
		return NULL;
	}
	return netCaptainRights(from->cl) != NETCAPTAIN_NONE ? from->cl : NULL;
}

/**
 * May this origin run this verb? Root may run anything. The floor verbs are
 * root's only. Player verbs are anyone's. Beyond that, a client may run
 * what Net.ClientAllow lists, a client who is a standing captain what
 * Captain.Allow lists as well (netConCaptainVerb, c-net-captain #526),
 * and the intercom may run what Api.Allow lists. An unknown verb is nobody's but root's, so
 * the unknown-command reply still comes from the root path.
 */
s32 netConAllowed(const struct netconorigin *from, const char *verb)
{
	const struct netconverb *v = netConFindVerb(verb);

	if (!from || from->kind == NETCON_ROOT) {
		return 1;
	}
	if (!v || (v->flags & CONV_FLOOR)) {
		return 0;
	}
	if (v->flags & CONV_PLAYER) {
		return 1;
	}
	switch (from->kind) {
	case NETCON_API:
		return netConListHas(g_NetConApiAllow, verb);
	case NETCON_CLIENT:
		if (netConListHas(g_NetConClientAllow, verb)) {
			return 1;
		}
		return netConCaptainFrom(from) && netConCaptainVerb(verb);
	default:
		return 0;
	}
}

// how many reply lines have gone back to an origin's own channel
static u32 s_conReplies = 0;

void netConPrintf(const char *fmt, ...)
{
	char tmp[400];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);

	// the intercom gets its replies back on its own channel, never as chat;
	// so does anything else that brought somewhere to put them (the console
	// window)
	if (s_conFrom && (s_conFrom->kind == NETCON_API || s_conFrom->reply)) {
		s_conReplies++;

		if (s_conFrom->reply) {
			s_conFrom->reply(s_conFrom->ctx, tmp);
		}
		return;
	}

	if (g_NetMode == NETMODE_SERVER && g_NetLocalClient && g_NetLocalClient->state >= CLSTATE_LOBBY) {
		// a remote player's line is answered to that player alone
		struct netclient *dst = (s_conFrom && s_conFrom->kind == NETCON_CLIENT) ? s_conFrom->cl : NULL;
		netChatPrintf(dst, "[server] %s", tmp);
	} else {
		char line[420];
		snprintf(line, sizeof(line), "[server] %s", tmp);
		sysLogPrintf(LOG_CHAT, "%s", line);
		netChatLogPush(line);
	}
}

struct netconorigin *netConOrigin(void)
{
	return s_conFrom;
}

// the captain whose rights the line being run now is running on, or NULL: a
// client's line whose verb only Captain.Allow opened. Root, the intercom and
// a verb any player may run are not captain actions and write no diary line.
static const struct netclient *s_conCaptain = NULL;

/**
 * A line in the server diary (pd.log, what the sidecar tails) for something
 * done or refused on a captain's rights: `CAPTAIN <verb> <name> id=<n>
 * <rest>`, the family the `CAPTAIN standing` line on admission started.
 * Nothing when the line being run is not a captain's.
 */
static void netConCaptainDiary(const char *verb, const char *fmt, ...)
{
	char rest[320];
	va_list ap;

	if (!s_conCaptain) {
		return;
	}
	va_start(ap, fmt);
	vsnprintf(rest, sizeof(rest), fmt, ap);
	va_end(ap);
	sysLogPrintf(LOG_NOTE, "CAPTAIN %s %s id=%u %s", verb, s_conCaptain->settings.name, s_conCaptain->id, rest);
}

static s32 netConIsHost(void)
{
	if (g_NetMode != NETMODE_SERVER) {
		netConPrintf("not hosting");
		return 0;
	}
	return 1;
}

static s32 netConInHub(void)
{
	return g_StageNum == STAGE_CITRAINING && g_MainChangeToStageNum < 0;
}

// langGet's stage names carry '\n' width markers; one line here
static void netConStageName(s32 idx, char *out, s32 outlen)
{
	char a[64], b[64];

	snprintf(a, sizeof(a), "%s", langGet(g_SoloStages[idx].name1));
	snprintf(b, sizeof(b), "%s", langGet(g_SoloStages[idx].name2));
	for (char *p = a; *p; p++) if (*p == '\n') *p = ' ';
	for (char *p = b; *p; p++) if (*p == '\n') *p = ' ';
	snprintf(out, outlen, "%s %s", a, b);
	// trim trailing spaces the markers left
	for (s32 n = strlen(out); n > 0 && out[n - 1] == ' '; n--) {
		out[n - 1] = '\0';
	}
}

static const char *netConDiffName(s32 diff)
{
	switch (diff) {
	case DIFF_A:  return "agent";
	case DIFF_SA: return "special agent";
	case DIFF_PA: return "perfect agent";
	case DIFF_PD: return "perfect dark";
	}
	return "?";
}

static char netConRoleLetter(u8 role)
{
	switch (role) {
	case PLAYERROLE_BOND: return 'b';
	case PLAYERROLE_COOP: return 'c';
	case PLAYERROLE_ANTI: return 'a';
	}
	return 'n';
}

static void netConRolesString(char *out, s32 outlen)
{
	s32 n = 0;
	for (s32 i = 0; i < MAX_PLAYERS && n + 2 < outlen; i++) {
		if (i) {
			out[n++] = ',';
		}
		out[n++] = netConRoleLetter(g_NetTeamRoles[i]);
	}
	out[n] = '\0';
}

// does an <id|name> argument name this client?
static s32 netConClientIs(const struct netclient *cl, const char *arg)
{
	char *end;
	const long id = strtol(arg, &end, 10);
	const s32 byid = (*arg && *end == '\0');

	return byid ? (cl->id == (u32)id) : (strcasecmp(cl->settings.name, arg) == 0);
}

struct netclient *netConFindClient(const char *arg)
{
	for (s32 i = 1; i < NET_MAX_CLIENTS; i++) {
		struct netclient *cl = &g_NetClients[i];
		if (cl->state < CLSTATE_CONNECTING || cl == g_NetLocalClient) {
			continue;
		}
		if (netConClientIs(cl, arg)) {
			return cl;
		}
	}
	return NULL;
}

/**
 * Why this captain may not kick this client now, or NULL when they may
 * (c-net-captain #526). The floor under a captain's kick, whatever
 * Captain.Allow says: lobby only in v1, never the server's own seat (the
 * host, the operator's), never a standing captain - which covers the captain
 * themselves, and is why several captains cannot kick each other. Root's
 * kick does not come through here.
 */
const char *netConCaptainKickRefusal(const struct netclient *by, const struct netclient *target, s32 inhub)
{
	if (!by || !target) {
		return "nobody to kick";
	}
	if (!inhub) {
		return "a captain kicks in the lobby, not during a mission";
	}
	if (target == g_NetLocalClient || target == &g_NetClients[0]) {
		return "the host's seat is not a captain's to kick";
	}
	if (target == by) {
		return "a captain does not kick themselves";
	}
	if (netCaptainIsStanding(target)) {
		return "a standing captain is not another's to kick";
	}
	return NULL;
}

static const char *netConStateName(u32 state)
{
	switch (state) {
	case CLSTATE_CONNECTING: return "connecting";
	case CLSTATE_AUTH:       return "auth";
	case CLSTATE_LOBBY:      return "hub";
	case CLSTATE_GAME:       return "in mission";
	}
	return "?";
}

static void netConHelp(void)
{
	netConPrintf("man [verb]  - the manual page for a verb; man alone lists them");
	netConPrintf("status | players | kick <id|name> | say <text> | servers [refresh] | signin [status|browser|cancel]");
	netConPrintf("stage [n|name|list] | roles [b,c,a,n] | diff [0-3] | start | ready | unready");
	netConPrintf("options [enemyhealth|enemydamage|enemyaccuracy [0-255]]");
	netConPrintf("loadout [<item> <seat 1-%d|op>]   (a Team Mission's items; the item is its number in the list)", MAX_PLAYERS);
	netConPrintf("buddies [0-%d] | buddies pick <n> <operative|random>   (a Team Mission's Perfect Buddies, in the seats after the people)", MAX_SEATS - 1);
	netConPrintf("match [list|random|n|name] | sims [0-8 [meat|easy|normal|hard|perfect|dark]]   (a Combat Simulator lobby's)");
	netConPrintf("captain | nominate <id|name> | vote yes|no | captain <id|name> | captain none|veto|sign");
	netConPrintf("verdict <joinid> accept|deny [account:<x>] [owns-uuid] [reason] | endmission | lua <code> | quit");
	netConPrintf("captain key [new] | standing [list|reload|add <id|name|principal>|rm <principal>]");
	netConPrintf("mark <text>  - a marker in the --profdump trace and pd.log");
	netConPrintf("state [from n] | squad | list rooms|pads|chrs|weapons [from n] | teleport <anchor>");
	netConPrintf("body [map] | latch [chrnum] | set <group> <len> <width> <depth> | joint <mtx> <x> <y> <z> | isolate on|off | measure | reset | release | view third|first");
	netConPrintf("body shape | for <body|any> [as <operative>] set <group> <len> <width> <depth> | clear | dump | body bake body|operative|outfit | body dump");
	netConPrintf("body for <body|any> [as <operative>] ratio <parts>.<len|width|depth>:<parts>.<axis> <value> | ratio clear | height <cm>|free | heightirl <5'8\"|173cm>|free | body ruler [auto|engine cm per real cm] | body height|heightirl <h>|free (the latched chr)");
	netConPrintf("headfit [show] | latch <head> <body> | offset <n> | scale <x> | release | seed ge-on-pd|pd-on-ge <x>");
	netConPrintf("order <chr> goto <anchor> | wait | release | order release all   (anchor: pad|chr|room <n>, pos <x> <y> <z>)");
	netConPrintf("teleport player <n> <anchor> | teleport players <anchor> | place <chr> <anchor>");
}

// `standing list|reload|add|rm` - the two-source standing list (netcaptain.c).
// `captain standing ...` is the same verb; netConCaptain re-checks the rights
// as `standing` before handing over, so the player-level `captain` does not
// smuggle it in.
static void netConStanding(const char *arg)
{
	char sub[16], rest[NET_ACCOUNT_LEN + 16];
	s32 n = 0;

	while (*arg && *arg != ' ' && n < (s32)sizeof(sub) - 1) {
		sub[n++] = (char)tolower((unsigned char)*arg++);
	}
	sub[n] = '\0';
	while (*arg == ' ') {
		arg++;
	}
	snprintf(rest, sizeof(rest), "%s", arg);

	if (!*sub || strcmp(sub, "list") == 0) {
		char e[NET_ACCOUNT_LEN + 16];
		s32 fromfile, i = 0;
		while (netCaptainStandingEntry(i, e, sizeof(e), &fromfile)) {
			netConPrintf("%s%s", e, fromfile ? "  (file)" : "");
			i++;
		}
		netConPrintf("%d standing captain%s", i, i == 1 ? "" : "s");
		return;
	}
	if (strcmp(sub, "reload") == 0) {
		const s32 c = netCaptainStandingReload();
		netConPrintf("reloaded %d", c);
		return;
	}
	if (strcmp(sub, "add") == 0 || strcmp(sub, "rm") == 0) {
		if (!netConIsHost()) {
			return;
		}
		if (!*rest) {
			netConPrintf("standing %s: who? a player (id or name) or a principal (pk:... / account:...)", sub);
			return;
		}
		char principal[NET_ACCOUNT_LEN + 16];
		if (strncmp(rest, "pk:", 3) == 0 || strncmp(rest, "account:", 8) == 0 || strncmp(rest, "uuid:", 5) == 0) {
			snprintf(principal, sizeof(principal), "%s", rest);
		} else {
			struct netclient *cl = netConFindClient(rest);
			if (!cl) {
				netConPrintf("standing %s: no player %s (players lists them)", sub, rest);
				return;
			}
			if (!netCaptainPrincipalFor(cl, principal, sizeof(principal))) {
				netConPrintf("standing %s: %s has no key and no account - they run `captain key new` and rejoin", sub, cl->settings.name);
				return;
			}
		}
		const s32 r = strcmp(sub, "add") == 0 ? netCaptainStandingAdd(principal) : netCaptainStandingRm(principal);
		if (r < 0 && s_conFrom) {
			s_conFrom->ok = 0; // the intercom's reply says refused
		}
		if (strcmp(sub, "add") == 0) {
			netConPrintf(r > 0 ? "standing: added %s" : r == 0 ? "standing: %s is already listed" : "standing: refused %s (the log says why)", principal);
		} else {
			netConPrintf(r > 0 ? "standing: removed %s" : r == 0 ? "standing: %s is not in the ini list (a file entry goes by the file)" : "standing: refused %s (the log says why)", principal);
		}
		return;
	}
	netConPrintf("standing: list | reload | add <id|name|principal> | rm <principal>");
}

// `captain`: bare, who holds a captain's rights and the open vote
// (netcaptainvote.c). `captain key [new]` shows or rotates this machine's
// captain key. `captain standing ...` is `standing`. Anything else is the
// operator's thumb - `captain <id|name>` appoints, `captain none | veto |
// sign` - and is root's alone: the terminal or the host's chat line, never
// a player and never the intercom (her 2026-10-28 ruling).
static void netConCaptain(const char *arg)
{
	char sub[NET_MAX_NAME + 1], rest[NET_MAX_NAME + 1];
	s32 n = 0;

	while (*arg && *arg != ' ' && n < (s32)sizeof(sub) - 1) {
		sub[n++] = (char)tolower((unsigned char)*arg++);
	}
	sub[n] = '\0';
	while (*arg == ' ') {
		arg++;
	}
	snprintf(rest, sizeof(rest), "%s", arg);

	if (strcmp(sub, "standing") == 0) {
		// the sidecar's nudge is spelled `captain standing reload`; same rights as `standing`
		if (!netConAllowed(s_conFrom, "standing")) {
			if (s_conFrom) {
				s_conFrom->ok = 0;
			}
			netConPrintf("standing: not yours to run");
			return;
		}
		netConStanding(arg);
		return;
	}
	if (!*sub) {
		netCaptainShow();
		return;
	}
	if (strcmp(sub, "key") != 0) {
		if (s_conFrom && s_conFrom->kind != NETCON_ROOT) {
			s_conFrom->ok = 0;
			netConPrintf("captain %s: not yours to run - appointing, none, veto and sign are the operator's", sub);
			return;
		}
		netCaptainOperator(sub, rest);
		return;
	}
	// the key is this machine's: a client's game never forwards `captain key`,
	// so a remote line asking for it is a hand-built one aimed at the host's
	if (s_conFrom && s_conFrom->kind == NETCON_CLIENT) {
		s_conFrom->ok = 0;
		netConPrintf("captain key: only on your own machine");
		return;
	}
	if (strcmp(rest, "new") == 0) {
		if (!netCaptainKeyNew()) {
			netConPrintf("captain key: could not mint one (no random source)");
			return;
		}
		netConPrintf("captain key rotated - rejoin for it to count");
	} else if (*rest) {
		netConPrintf("captain key: `captain key` shows it, `captain key new` rotates it");
		return;
	}
	netCaptainKeyLoad();
	{
		u8 pk[32], sig[64];
		u8 zero[32] = { 0 };
		char b64[45];
		if (netCaptainKeySign(zero, zero, pk, sig)) {
			netPkBase64(pk, b64);
			netConPrintf("captain key pk:%s", b64);
		} else {
			netConPrintf("captain key: none");
		}
	}
}

static void netConStatus(void)
{
	char name[96], roles[16];
	const s32 idx = g_NetTeamStageIndex;

	netConRolesString(roles, sizeof(roles));
	if (idx >= 0 && idx < NUM_SOLOSTAGES) {
		netConStageName(idx, name, sizeof(name));
	} else {
		snprintf(name, sizeof(name), "none");
	}

	netConPrintf("%s, port %u, %d client(s)",
			g_NetMode == NETMODE_SERVER ? "hosting" : g_NetMode == NETMODE_CLIENT ? "client" : "offline",
			g_NetServerPort, g_NetNumClients);
	netConPrintf("stage %d (%s), %s, roles %s", idx, name, netConDiffName(g_NetTeamDifficulty), roles);
	netConPrintf("%s", netConInHub() ? "in the hub" : "in a mission");
}

static void netConPlayers(void)
{
	s32 any = 0;

	netTeamLobbyBuild();

	for (s32 i = 0; i < NET_MAX_CLIENTS; i++) {
		struct netclient *cl = &g_NetClients[i];
		u16 ping = 0;

		if (cl->state < CLSTATE_CONNECTING) {
			continue;
		}
		for (s32 j = 0; j < g_NetTeamLobby.numclients; j++) {
			if (g_NetTeamLobby.clients[j].id == cl->id) {
				ping = g_NetTeamLobby.clients[j].ping;
			}
		}
		netConPrintf("#%u %s - %s, seat %d, %ums%s%s", cl->id, cl->settings.name,
				netConStateName(cl->state), cl->playernum, ping,
				cl == g_NetLocalClient ? " (host)" : "",
				netCaptainRights(cl) == NETCAPTAIN_STANDING ? " [standing captain]" : netCaptainRights(cl) == NETCAPTAIN_ELECTED ? " [captain]" : "");
		any = 1;
	}

	if (!any) {
		netConPrintf("nobody");
	}
}

// case-insensitive "needle anywhere in hay"
static s32 netConStrCaseHas(const char *hay, const char *needle)
{
	const size_t n = strlen(needle);
	for (; *hay; hay++) {
		if (strncasecmp(hay, needle, n) == 0) {
			return 1;
		}
	}
	return 0;
}

/**
 * A stage argument is a solo stage index ("0"), a STAGE_* row name
 * ("STAGE_EXTRACTION", case-insensitive), or any part of the display name
 * ("defection", "dataDyne"). Names, not numbers, are the identity of anything
 * mods fill in (her 2026-10-29 requirement); the solo list is vanilla-fixed
 * today, so this is the console learning the habit before it matters.
 * Returns the solo stage index or -1.
 */
static s32 netConStageLookup(const char *arg)
{
	char name[96];
	s32 alldigits = *arg != '\0';

	for (const char *p = arg; *p; p++) {
		if (!isdigit((unsigned char)*p)) {
			alldigits = 0;
		}
	}
	if (alldigits) {
		return atoi(arg);
	}

	const s32 row = stageGetIndexByName(arg);
	if (row >= 0) {
		for (s32 i = 0; i < NUM_SOLOSTAGES; i++) {
			if (g_SoloStages[i].stagenum == g_Stages[row].id) {
				return i;
			}
		}
	}

	for (s32 i = 0; i < NUM_SOLOSTAGES; i++) {
		netConStageName(i, name, sizeof(name));
		if (netConStrCaseHas(name, arg)) {
			return i;
		}
	}
	return -1;
}

static void netConStage(const char *arg)
{
	char name[96];

	if (strcmp(arg, "list") == 0) {
		for (s32 i = 0; i < NUM_SOLOSTAGES; i++) {
			if (netTeamStageUnlocked(i)) {
				netConStageName(i, name, sizeof(name));
				netConPrintf("%d %s", i, name);
			}
		}
		return;
	}

	if (*arg) {
		if (!netConIsHost()) {
			return;
		}
		const s32 idx = netConStageLookup(arg);
		if (idx < 0) {
			netConPrintf("stage: no stage called '%s' (stage list)", arg);
			return;
		}
		if (!netTeamSetStage(idx)) {
			netConPrintf("stage %d is locked or out of range (stage list)", idx);
			return;
		}
		netConStageName(idx, name, sizeof(name));
		netConCaptainDiary("stage", "%d %s", idx, name);
	}

	const s32 cur = g_NetTeamStageIndex;
	if (cur >= 0 && cur < NUM_SOLOSTAGES) {
		netConStageName(cur, name, sizeof(name));
		netConPrintf("stage %d %s", cur, name);
	} else {
		netConPrintf("no stage picked");
	}
}

static void netConRoles(const char *arg)
{
	char roles[16];

	if (*arg) {
		if (!netConIsHost()) {
			return;
		}
		// one letter per seat, as --team-roles: exactly one b (the operative,
		// any seat), and the host's seat (the first) needs a role
		u8 want[MAX_PLAYERS];
		char why[64];
		s32 seat = 0;
		memset(want, PLAYERROLE_NONE, sizeof(want));
		for (const char *p = arg; *p; p++) {
			u8 role;
			switch (tolower((unsigned char)*p)) {
			case ',': case ' ': continue;
			case 'b': case 'o': role = PLAYERROLE_BOND; break;
			case 'c': role = PLAYERROLE_COOP; break;
			case 'a': role = PLAYERROLE_ANTI; break;
			case 'n': role = PLAYERROLE_NONE; break;
			default:
				netConPrintf("roles: '%c' is not b, c, a or n", *p);
				return;
			}
			if (seat >= MAX_PLAYERS) {
				netConPrintf("roles: %d seats at most", MAX_PLAYERS);
				return;
			}
			want[seat++] = role;
		}
		if (!netTeamSetRoles(want, why, sizeof(why))) {
			netConPrintf("roles: %s", why);
			return;
		}
		netConRolesString(roles, sizeof(roles));
		netConCaptainDiary("roles", "%s", roles);
	}

	netConRolesString(roles, sizeof(roles));
	netConPrintf("roles %s", roles);
}

static void netConDiff(const char *arg)
{
	if (*arg) {
		if (!netConIsHost()) {
			return;
		}
		const s32 d = atoi(arg);
		if (d < DIFF_A || d > DIFF_PD || !isdigit((unsigned char)arg[0])) {
			netConPrintf("diff: 0 agent, 1 special agent, 2 perfect agent, 3 perfect dark");
			return;
		}
		netTeamSetDifficulty(d);
		netConCaptainDiary("diff", "%d %s", d, netConDiffName(d));
	}
	netConPrintf("difficulty %d (%s)", g_NetTeamDifficulty, netConDiffName(g_NetTeamDifficulty));
}

/**
 * May the origin of the line being run SET what `verb` shows to anyone? The
 * verbs whose bare form is a player's read (options) ask this before they
 * change anything: root may; the intercom when Api.Allow lists the verb; a
 * player when Net.ClientAllow does, or when they hold a captain's rights and
 * Captain.Allow does - and then the line is a captain action and owes the
 * diary one (s_conCaptain).
 */
static s32 netConMaySet(const char *verb)
{
	const struct netconorigin *from = s_conFrom;

	if (!from || from->kind == NETCON_ROOT) {
		return 1;
	}
	if (from->kind == NETCON_API) {
		return netConListHas(g_NetConApiAllow, verb);
	}
	if (from->kind == NETCON_CLIENT) {
		if (netConListHas(g_NetConClientAllow, verb)) {
			return 1;
		}
		const struct netclient *captain = netConCaptainFrom(from);
		if (captain && netConCaptainVerb(verb)) {
			s_conCaptain = captain;
			return 1;
		}
	}
	return 0;
}

// the mission's knobs `options` carries. Today the three pd mode ones the
// host sends with every team stage start (SVC_STAGE_START), 0..255 with 128
// the game's own: each machine scales damage by the same numbers.
static const char *const s_conOptions[] = { "enemyhealth", "enemydamage", "enemyaccuracy" };

static u8 *netConOptionPtr(s32 i)
{
	switch (i) {
	case 0: return &g_MissionConfig.pdmodehealth;
	case 1: return &g_MissionConfig.pdmodedamage;
	default: return &g_MissionConfig.pdmodeaccuracy;
	}
}

// `options` | `options <name>` | `options <name> <0-255>`: read by anyone,
// set by root or whoever netConMaySet says. A change made during a mission
// is the next mission's, as a stage or difficulty pick is.
/**
 * buddies: how many Perfect Buddies the next Team Mission seats, in the seats
 * after the people. A `roles` right, as `loadout` is: who is on the team is
 * part of who plays what.
 */
static void netConBuddiesReply(void)
{
	s32 seated = 0;

	netTeamLobbyBuild();
	for (s32 i = 0; i < g_NetTeamLobby.numclients; i++) {
		if (g_NetTeamLobby.clients[i].seat >= 0) {
			seated++;
		}
	}

	const s32 fit = netTeamBuddySeats(seated);
	if (fit < g_NetTeamBuddies) {
		netConPrintf("buddies %d (%d fit beside %d %s)", g_NetTeamBuddies, fit, seated, seated == 1 ? "player" : "players");
	} else {
		netConPrintf("buddies %d", g_NetTeamBuddies);
	}

	// who each one is, when the mods have operatives to wear
	if (modOperativeCount() > 0) {
		for (s32 i = 0; i < g_NetTeamBuddies && i < (s32)ARRAYCOUNT(g_NetTeamBuddyOps); i++) {
			const s32 op = modOperativeIndexForHash(g_NetTeamBuddyOps[i]);
			const struct modoperative *o = op >= 0 ? modOperativeAt(op) : NULL;
			netConPrintf("buddy %d: %s", i + 1, o ? o->name : "random");
		}
	}
}

// an operative by name or short name, any case; -1 for none
static s32 netConOperativeNamed(const char *name)
{
	const s32 n = modOperativeCount();

	for (s32 pass = 0; pass < 2; pass++) {
		for (s32 i = 0; i < n; i++) {
			const struct modoperative *o = modOperativeAt(i);
			if (o && strcasecmp(pass == 0 ? o->name : o->shortname, name) == 0) {
				return i;
			}
		}
	}
	return -1;
}

// buddies pick <n> <operative|random>: who buddy n wears
static s32 netConBuddiesPick(const char *arg)
{
	char *end;
	const long n = strtol(arg, &end, 10);

	while (*end == ' ') {
		end++;
	}
	if (end == arg || n < 1 || n > (long)ARRAYCOUNT(g_NetTeamBuddyOps) || !*end) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("buddies: buddies pick <1-%d> <operative|random>", (s32)ARRAYCOUNT(g_NetTeamBuddyOps));
		return 0;
	}

	u32 hash = 0;
	if (strcasecmp(end, "random") != 0) {
		const s32 op = netConOperativeNamed(end);
		if (op < 0) {
			if (s_conFrom) {
				s_conFrom->ok = 0;
			}
			netConPrintf(modOperativeCount() > 0
					? "buddies: no operative is called %s"
					: "buddies: the mods have no operatives - every buddy is the game's own (%s)", end);
			return 0;
		}
		hash = modOperativeHash(op);
	}
	if (!netConMaySet("roles")) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("buddies: not yours to set - that is the host's, or a captain's");
		return 0;
	}
	netTeamSetBuddyOp((s32)n - 1, hash);
	netConCaptainDiary("buddies", "pick %ld %s", n, end);
	return 1;
}

static void netConBuddies(const char *arg)
{
	if (!netConIsHost()) {
		return;
	}
	if (netArenaIsServer()) {
		netConPrintf("buddies: a Team Missions lobby's - this is a Combat Simulator one");
		return;
	}

	if (strncasecmp(arg, "pick", 4) == 0 && (arg[4] == ' ' || arg[4] == '\0')) {
		if (!netConBuddiesPick(arg[4] ? arg + 5 : arg + 4)) {
			return;
		}
	} else if (*arg) {
		char *end;
		const long n = strtol(arg, &end, 10);

		while (*end == ' ') {
			end++;
		}
		if (end == arg || *end || n < 0 || n > MAX_SEATS - 1) {
			if (s_conFrom) {
				s_conFrom->ok = 0;
			}
			netConPrintf("buddies: buddies <0-%d>", MAX_SEATS - 1);
			return;
		}
		if (!netConMaySet("roles")) {
			if (s_conFrom) {
				s_conFrom->ok = 0;
			}
			netConPrintf("buddies: not yours to set - that is the host's, or a captain's");
			return;
		}
		netTeamSetBuddies((s32)n);
		netConCaptainDiary("buddies", "%ld", n);
	}

	netConBuddiesReply();
}

/**
 * loadout: the picked mission's items and who holds each (game/loadout.c).
 * The table is the host's. Dealing an item is a `roles` right: who carries
 * what is part of who plays what, and the lobby's rights mask has no bit to
 * spare for a right of its own.
 */
static void netConLoadout(const char *arg)
{
	char why[80];
	char name[48];

	if (!netConIsHost()) {
		return;
	}
	if (netArenaIsServer()) {
		netConPrintf("loadout: a Team Missions lobby's - this is a Combat Simulator one");
		return;
	}

	netTeamLobbyBuild(); // syncs the table to the picked stage when in the hub
	const struct netteamlobby *lb = &g_NetTeamLobby;

	if (*arg) {
		char *end;
		const long weaponnum = strtol(arg, &end, 0);
		s32 seat = -2;

		while (*end == ' ') {
			end++;
		}
		if (end != arg && (strcasecmp(end, "op") == 0 || strcasecmp(end, "operative") == 0)) {
			seat = -1;
		} else if (end != arg && isdigit((unsigned char)end[0]) && end[1] == '\0'
				&& end[0] >= '1' && end[0] < '1' + MAX_PLAYERS) {
			seat = end[0] - '1';
		}
		if (seat == -2) {
			if (s_conFrom) {
				s_conFrom->ok = 0;
			}
			netConPrintf("loadout: loadout <item> <seat 1-%d|op> - the item is its number in the list", MAX_PLAYERS);
			return;
		}
		if (!netConMaySet("roles")) {
			if (s_conFrom) {
				s_conFrom->ok = 0;
			}
			netConPrintf("loadout: not yours to set - that is the host's, or a captain's");
			return;
		}
		if (!netTeamSetLoadout((s32)weaponnum, seat, why, sizeof(why))) {
			if (s_conFrom) {
				s_conFrom->ok = 0;
			}
			netConPrintf("loadout: %s", why);
			return;
		}
		netTeamLobbyBuild();
		netTeamLoadoutName((s32)weaponnum, name, sizeof(name));
		for (s32 i = 0; i < lb->numitems; i++) {
			if (lb->items[i] == weaponnum) {
				const s32 holder = netTeamLoadoutHolder(lb, i);
				netConCaptainDiary("loadout", "0x%02x %s seat=%d", (u32)weaponnum, name, holder + 1);
				netConPrintf("loadout 0x%02x %s: seat %d%s", (u32)weaponnum, name, holder + 1,
						lb->holders[i] < 0 ? " (the operative)" : "");
			}
		}
		return;
	}

	if (!lb->numitems) {
		netConPrintf("loadout: this mission deals no items");
		return;
	}
	for (s32 i = 0; i < lb->numitems; i++) {
		netTeamLoadoutName(lb->items[i], name, sizeof(name));
		netConPrintf("loadout 0x%02x %s: seat %d%s", (u32)lb->items[i], name, netTeamLoadoutHolder(lb, i) + 1,
				lb->holders[i] < 0 ? " (the operative)" : "");
	}
}

static void netConOptions(const char *arg)
{
	char name[24], val[16];
	s32 n = 0;

	if (!netConIsHost()) {
		return;
	}
	while (*arg && *arg != ' ' && n < (s32)sizeof(name) - 1) {
		name[n++] = (char)tolower((unsigned char)*arg++);
	}
	name[n] = '\0';
	while (*arg == ' ') {
		arg++;
	}
	snprintf(val, sizeof(val), "%s", arg);

	if (!*name) {
		netConPrintf("options %s %u, %s %u, %s %u", s_conOptions[0], *netConOptionPtr(0),
				s_conOptions[1], *netConOptionPtr(1), s_conOptions[2], *netConOptionPtr(2));
		return;
	}

	s32 which = -1;
	for (s32 i = 0; i < (s32)ARRAYCOUNT(s_conOptions); i++) {
		if (strcmp(name, s_conOptions[i]) == 0) {
			which = i;
		}
	}
	if (which < 0) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("options: no option %s - %s, %s, %s", name, s_conOptions[0], s_conOptions[1], s_conOptions[2]);
		return;
	}

	if (*val) {
		char *end;
		const long v = strtol(val, &end, 10);
		if (!isdigit((unsigned char)val[0]) || *end != '\0' || v < 0 || v > 255) {
			if (s_conFrom) {
				s_conFrom->ok = 0;
			}
			netConPrintf("options: %s takes 0 to 255 (128 is the game's own)", name);
			return;
		}
		if (!netConMaySet("options")) {
			if (s_conFrom) {
				s_conFrom->ok = 0;
			}
			netConPrintf("options: not yours to set - that is the host's, or a captain's");
			return;
		}
		const u8 was = *netConOptionPtr(which);
		*netConOptionPtr(which) = (u8)v;
		netConCaptainDiary("options", "%s %ld was=%u", name, v, was);
		netConPrintf("options %s %ld (was %u)%s", name, v, was, netConInHub() ? "" : " - from the next mission");
		return;
	}

	netConPrintf("options %s %u", name, *netConOptionPtr(which));
}

static const char *const s_conSimDiffs[] = { "meat", "easy", "normal", "hard", "perfect", "dark" };

// `match` | `match list` | `match random` | `match <n|name>`: a Combat
// Simulator lobby's next match, a row of the server's playlist. Read by
// anyone, picked by root or whoever netConMaySet says. A pick made while a
// match runs is kept for the lobby after it.
static void netConMatch(const char *arg)
{
	const struct netteamlobby *lb = &g_NetTeamLobby;
	char why[96];

	if (!netConIsHost()) {
		return;
	}
	if (!netArenaIsServer()) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("match: this is not a Combat Simulator server");
		return;
	}
	netTeamLobbyBuild();

	if (!*arg) {
		if (netArenaIsCustom()) {
			netConPrintf("match: a captain's own setup on %s, %u sims", netArenaStageName(g_MpSetup.stagenum), lb->numsims);
		} else if (lb->next >= 0) {
			netConPrintf("match %d %s, %u sims", (s32)lb->next, netArenaNextName(), lb->numsims);
		} else {
			netConPrintf("match: none picked yet");
		}
		return;
	}
	if (strcasecmp(arg, "list") == 0) {
		for (s32 i = 0; i < g_NetPlaylist.count; i++) {
			netConPrintf("%d %s%s", i, g_NetPlaylist.entries[i].name, i == lb->next ? "  (next)" : "");
		}
		return;
	}

	s32 idx = -2;
	if (strcasecmp(arg, "random") == 0) {
		idx = -1;
	} else if (isdigit((unsigned char)arg[0])) {
		char *end;
		const long v = strtol(arg, &end, 10);
		if (*end == '\0' && v >= 0 && v < g_NetPlaylist.count) {
			idx = (s32)v;
		}
	} else {
		// any part of a row's name, case-insensitive; the first row that has it
		for (s32 i = 0; i < g_NetPlaylist.count && idx < 0; i++) {
			const char *name = g_NetPlaylist.entries[i].name;
			const size_t n = strlen(arg);
			for (const char *p = name; *p; p++) {
				if (strncasecmp(p, arg, n) == 0) {
					idx = i;
					break;
				}
			}
		}
	}
	if (idx == -2) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("match: no row called '%s' (match list)", arg);
		return;
	}
	if (!netConMaySet("match")) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("match: not yours to pick - that is the host's, or a captain's");
		return;
	}

	const s32 r = netArenaSetMatch(idx, why, sizeof(why));
	if (!r) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("match: %s", why);
		return;
	}
	if (r == 2) {
		netConCaptainDiary("match", "%d later", idx);
		if (idx < 0) {
			netConPrintf("match random - after this match");
		} else {
			netConPrintf("match %d %s - after this match", idx, g_NetPlaylist.entries[idx].name);
		}
		return;
	}
	netTeamLobbyBuild();
	netConCaptainDiary("match", "%d %s", (s32)lb->next, lb->next >= 0 ? g_NetPlaylist.entries[lb->next].name : "?");
	netConPrintf("match %d %s, %u sims", (s32)lb->next, lb->next >= 0 ? g_NetPlaylist.entries[lb->next].name : "?", lb->numsims);
}

// `sims` | `sims <0-8>` | `sims <0-8> <difficulty>`: how many simulants the
// next match has and how hard they are. Same rights as `match`.
static void netConSims(const char *arg)
{
	const struct netteamlobby *lb = &g_NetTeamLobby;
	char cnt[8], dif[16], why[96];
	s32 n = 0;

	if (!netConIsHost()) {
		return;
	}
	if (!netArenaIsServer()) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("sims: this is not a Combat Simulator server");
		return;
	}
	netTeamLobbyBuild();

	while (*arg && *arg != ' ' && n < (s32)sizeof(cnt) - 1) {
		cnt[n++] = *arg++;
	}
	cnt[n] = '\0';
	while (*arg == ' ') {
		arg++;
	}
	snprintf(dif, sizeof(dif), "%s", arg);

	if (!*cnt) {
		netConPrintf("sims %u %s", lb->numsims, s_conSimDiffs[lb->simdiff <= BOTDIFF_DARK ? lb->simdiff : BOTDIFF_NORMAL]);
		return;
	}

	char *end;
	const long count = strtol(cnt, &end, 10);
	s32 diff = -1;
	if (*dif) {
		for (s32 i = 0; i < (s32)ARRAYCOUNT(s_conSimDiffs); i++) {
			if (strcasecmp(dif, s_conSimDiffs[i]) == 0) {
				diff = i;
			}
		}
		if (diff < 0 && isdigit((unsigned char)dif[0]) && dif[1] == '\0' && dif[0] - '0' <= BOTDIFF_DARK) {
			diff = dif[0] - '0';
		}
	}
	if (!isdigit((unsigned char)cnt[0]) || *end != '\0' || count < 0 || count > NET_MAX_BOTS || (*dif && diff < 0)) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("sims: 0 to %d, then meat, easy, normal, hard, perfect or dark (or 0 to 5)", NET_MAX_BOTS);
		return;
	}
	if (!netConMaySet("sims")) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("sims: not yours to set - that is the host's, or a captain's");
		return;
	}

	const s32 r = netArenaSetSims((s32)count, diff, why, sizeof(why));
	if (!r) {
		if (s_conFrom) {
			s_conFrom->ok = 0;
		}
		netConPrintf("sims: %s", why);
		return;
	}
	netConCaptainDiary("sims", "%ld %s%s", count, diff >= 0 ? s_conSimDiffs[diff] : "-", r == 2 ? " later" : "");
	if (r == 2) {
		netConPrintf("sims %ld%s%s - after this match", count, diff >= 0 ? " " : "", diff >= 0 ? s_conSimDiffs[diff] : "");
		return;
	}
	netTeamLobbyBuild();
	netConPrintf("sims %u %s", lb->numsims, s_conSimDiffs[lb->simdiff <= BOTDIFF_DARK ? lb->simdiff : BOTDIFF_NORMAL]);
}

static void netConStart(void)
{
	char why[96];

	if (!netConIsHost()) {
		return;
	}
	// a Combat Simulator lobby starts its match, ready or not
	if (netArenaIsServer()) {
		if (!netArenaStart(why, sizeof(why))) {
			netConPrintf("can't start: %s", why);
		} else {
			netConPrintf("starting");
		}
		return;
	}
	if (!netTeamCanStart(why, sizeof(why))) {
		netConPrintf("can't start: %s", why);
		return;
	}
	netConPrintf("starting");
	netTeamStart();
}

/**
 * Run one console line as root. fromchat: it came from the local chat line,
 * so it needs the leading '/' and runs only on the host. From the terminal
 * the slash is optional. Returns 1 when the line was taken as a command.
 */
s32 netConsoleExec(const char *line, s32 fromchat)
{
	struct netconorigin from = { NETCON_ROOT, fromchat, NULL, NULL, NULL, 1 };
	return netConsoleExecFrom(line, &from);
}

/**
 * Lines typed somewhere that is not a good place to run them - the console
 * window is drawn in the middle of a frame's render - wait here and run as
 * root from the scheduler, beside the intercom's.
 */
#define NETCON_QUEUE_MAX 8
static char s_conQueue[NETCON_QUEUE_MAX][256];
static void (*s_conQueueReply[NETCON_QUEUE_MAX])(void *ctx, const char *line);
static s32 s_conQueueNum = 0;

s32 netConsoleQueue(const char *line, void (*reply)(void *ctx, const char *line))
{
	if (!line || s_conQueueNum >= NETCON_QUEUE_MAX) {
		return 0;
	}

	snprintf(s_conQueue[s_conQueueNum], sizeof(s_conQueue[0]), "%s", line);
	s_conQueueReply[s_conQueueNum] = reply;
	s_conQueueNum++;
	return 1;
}

void netConsoleRunQueued(void)
{
	const s32 num = s_conQueueNum;

	for (s32 i = 0; i < num; i++) {
		struct netconorigin from = { NETCON_ROOT, 0, NULL, s_conQueueReply[i], NULL, 1 };
		const u32 said = s_conReplies;
		const s32 taken = netConsoleExecFrom(s_conQueue[i], &from);

		// a line that was refused without a word still gets an answer
		if (s_conQueueReply[i] && said == s_conReplies && (!taken || !from.ok)) {
			s_conQueueReply[i](NULL, "no such command - help lists them");
		}
	}

	// a line that queued another while it ran keeps its place for next time
	for (s32 i = num; i < s_conQueueNum; i++) {
		memcpy(s_conQueue[i - num], s_conQueue[i], sizeof(s_conQueue[0]));
		s_conQueueReply[i - num] = s_conQueueReply[i];
	}
	s_conQueueNum -= num;
}

/**
 * Run one console line from an origin. The slash is required when the line
 * came from a chat box (from->fromchat), optional otherwise. Rights are
 * netConAllowed()'s; replies follow the origin (netConPrintf). Returns 1 when
 * the line was taken as a command, whether or not it was allowed; from->ok
 * says whether it ran (0: refused or unknown).
 */
static s32 netConExecLine(const char *line, struct netconorigin *from);

s32 netConsoleExecFrom(const char *line, struct netconorigin *from)
{
	// whose captaincy a line runs on is that line's alone
	const struct netclient *prevcaptain = s_conCaptain;
	s_conCaptain = NULL;
	const s32 r = netConExecLine(line, from);
	s_conCaptain = prevcaptain;
	return r;
}

static s32 netConExecLine(const char *line, struct netconorigin *from)
{
	char cmd[32];
	s32 ci = 0;
	const char *p = line;
	const s32 fromchat = from && from->fromchat;
	struct netconorigin *prevfrom = s_conFrom;
	const s32 r = 1;

	while (*p == ' ' || *p == '\t') {
		p++;
	}
	if (*p == '/') {
		p++;
	} else if (fromchat) {
		return 0;
	}
	if (*p == '\0') {
		return 1;
	}

	while (*p && *p != ' ' && *p != '\t' && ci < (s32)sizeof(cmd) - 1) {
		cmd[ci++] = (char)tolower((unsigned char)*p++);
	}
	cmd[ci] = '\0';
	while (*p == ' ' || *p == '\t') {
		p++;
	}
	const char *arg = p;

	// ready / unready are the player's own; everything else is the host's
	// servers reads this machine's own browser: nothing for the host to decide
	const s32 playercmd = strcmp(cmd, "ready") == 0 || strcmp(cmd, "unready") == 0 || strcmp(cmd, "servers") == 0 || strcmp(cmd, "signin") == 0;
	const struct netconverb *fwd = netConFindVerb(cmd);
	// man reads a page out of this binary: nothing for the host to decide
	const s32 localread = strcmp(cmd, "man") == 0;
	// the verbs a client hands to the host whole. The lobby verbs are among
	// them (c-net-captain #526): this machine cannot know whether the host
	// has it down as a standing captain, so the host's rules decide and its
	// answer, a refusal included, comes back as chat.
	// `captain` goes too, all but `captain key`, which is this machine's own.
	const s32 forward = g_NetMode == NETMODE_CLIENT && fwd
		&& ((fwd->flags & CONV_FORWARD) || ((fwd->flags & CONV_FORWARDSET) && *arg)
			|| (strcmp(cmd, "captain") == 0 && strncasecmp(arg, "key", 3) != 0));
	if (fromchat && g_NetMode == NETMODE_CLIENT && !playercmd && !localread && !forward) {
		netChatLogPush("commands are host only - /ready, /unready, /order, /teleport, /man, /options, /match, /sims, /captain, /nominate, /vote and /servers are yours; /stage, /roles, /diff and /kick are a captain's");
		return 1;
	}

	s_conFrom = from;
	from->ok = 1;

	const struct netclient *captain = netConCaptainFrom(from);

	if (!netConAllowed(from, cmd)) {
		from->ok = 0;
		if (fwd && captain) {
			// a captain reaching past their rights is worth a diary line; a
			// player's refusal is already in the log as the line they sent
			s_conCaptain = captain;
			netConCaptainDiary("refused", "%s%s%s - not a captain's verb", cmd, *arg ? " " : "", arg);
			netConPrintf("%s: not yours to run - not one of a captain's verbs here", cmd);
		} else if (fwd && from->kind == NETCON_CLIENT && netConCaptainVerb(cmd)) {
			netConPrintf("%s: not yours to run - that is the host's, or a captain's", cmd);
		} else if (fwd) {
			netConPrintf("%s: not yours to run", cmd);
		} else {
			netConPrintf("unknown command %s (help lists them)", cmd);
		}
		s_conFrom = prevfrom;
		return r;
	}

	// a client's line that only Captain.Allow let through is a captain action
	// and owes the diary a line (c-net-captain #526). stage, roles, diff and
	// kick write theirs where it is known what came of it; anything else the
	// operator opened is logged as it was typed.
	if (captain && !(fwd->flags & CONV_PLAYER) && !netConListHas(g_NetConClientAllow, cmd)) {
		s_conCaptain = captain;
		if (strcmp(cmd, "stage") != 0 && strcmp(cmd, "roles") != 0 && strcmp(cmd, "diff") != 0 && strcmp(cmd, "kick") != 0) {
			netConCaptainDiary(cmd, "%s", arg);
		}
	}

	// a client's world and lobby verbs act on the host's: send the whole line
	// there (CLC_CONSOLE) and let the host's rules decide. Its answer comes
	// back as chat, which the intercom's subscriber also gets as an event.
	if (forward) {
		if (netClientSendConsole(line)) {
			netConPrintf("%s: sent to the host", cmd);
		} else {
			from->ok = 0;
			netConPrintf("%s: not connected to a host", cmd);
		}
		s_conFrom = prevfrom;
		return r;
	}

	if (strcmp(cmd, "say") == 0) {
		if (*arg) {
			netConPrintf("%s", arg);
		}
		s_conFrom = prevfrom;
		return r;
	}

	// echo, so everyone reading the chat sees what was done; the intercom
	// knows what it sent
	if (!from || from->kind != NETCON_API) {
		netConPrintf("> %s%s%s", cmd, *arg ? " " : "", arg);
	}

	if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
		netConHelp();
	} else if (strcmp(cmd, "man") == 0) {
		netConMan(arg);
	} else if (strcmp(cmd, "mark") == 0 && from->kind == NETCON_CLIENT) {
		// a remote player's text doesn't go into the host's log or trace
		from->ok = 0;
		netConPrintf("mark: only on your own machine");
	} else if (strcmp(cmd, "mark") == 0) {
		profMark(arg);
		netConPrintf(g_ProfOn ? "marked: %s" : "mark: profiler is off (--prof / --profdump); logged only: %s", arg);
		if (!g_ProfOn) {
			sysLogPrintf(LOG_NOTE, "mark %s", arg);
		}
	} else if (strcmp(cmd, "status") == 0) {
		netConStatus();
	} else if (strcmp(cmd, "players") == 0) {
		netConPlayers();
	} else if (strcmp(cmd, "kick") == 0) {
		if (!netConIsHost()) {
			s_conFrom = prevfrom;
			return r;
		}
		struct netclient *cl = *arg ? netConFindClient(arg) : NULL;
		if (s_conCaptain && !cl && *arg && netConClientIs(g_NetLocalClient, arg)) {
			// root's kick never finds the host; a captain's is told no out loud
			cl = g_NetLocalClient;
		}
		const char *no = (s_conCaptain && cl) ? netConCaptainKickRefusal(s_conCaptain, cl, netConInHub()) : NULL;
		if (!cl) {
			netConPrintf("kick: no client %s (players lists them)", *arg ? arg : "named");
		} else if (no) {
			from->ok = 0;
			netConCaptainDiary("kick", "refused target=%u %s - %s", cl->id, cl->settings.name, no);
			netConPrintf("kick: %s", no);
		} else {
			netConCaptainDiary("kick", "target=%u %s", cl->id, cl->settings.name);
			netConPrintf("kicking #%u %s", cl->id, cl->settings.name);
			netServerKick(cl, DISCONNECT_KICKED);
		}
	} else if (strcmp(cmd, "stage") == 0) {
		netConStage(arg);
	} else if (strcmp(cmd, "roles") == 0) {
		netConRoles(arg);
	} else if (strcmp(cmd, "diff") == 0) {
		netConDiff(arg);
	} else if (strcmp(cmd, "servers") == 0) {
		netConServers(arg);
	} else if (strcmp(cmd, "signin") == 0) {
		netConSignin(arg);
	} else if (strcmp(cmd, "options") == 0) {
		netConOptions(arg);
	} else if (strcmp(cmd, "loadout") == 0) {
		netConLoadout(arg);
	} else if (strcmp(cmd, "buddies") == 0) {
		netConBuddies(arg);
	} else if (strcmp(cmd, "match") == 0) {
		netConMatch(arg);
	} else if (strcmp(cmd, "sims") == 0) {
		netConSims(arg);
	} else if (strcmp(cmd, "captain") == 0) {
		netConCaptain(arg);
	} else if (strcmp(cmd, "nominate") == 0) {
		netConNominate(arg);
	} else if (strcmp(cmd, "vote") == 0) {
		netConVote(arg);
	} else if (strcmp(cmd, "standing") == 0) {
		netConStanding(arg);
	} else if (playercmd) {
		if (!g_NetMode) {
			netConPrintf("not in a network game");
		} else if (!netConInHub()) {
			netConPrintf("ready is for the lobby");
		} else {
			netTeamSetReady(strcmp(cmd, "ready") == 0);
		}
	} else if (strcmp(cmd, "start") == 0) {
		netConStart();
	} else if (strcmp(cmd, "verdict") == 0) {
		char why[160];
		if (!netConIsHost()) {
			s_conFrom = prevfrom;
			return r;
		}
		if (!netVerifyVerdict(arg, why, sizeof(why))) {
			from->ok = 0;
		}
		netConPrintf("%s", why);
	} else if (strcmp(cmd, "state") == 0) {
		netConState(arg);
	} else if (strcmp(cmd, "list") == 0) {
		netConList(arg);
	} else if (strcmp(cmd, "squad") == 0) {
		netConSquad(arg);
	} else if (strcmp(cmd, "teleport") == 0) {
		netConTeleport(arg);
	} else if (strcmp(cmd, "place") == 0) {
		netConPlace(arg);
	} else if (strcmp(cmd, "order") == 0) {
		netConOrder(arg);
	} else if (strcmp(cmd, "body") == 0) {
		netConBody(arg);
	} else if (strcmp(cmd, "view") == 0) {
		netConView(arg);
	} else if (strcmp(cmd, "headfit") == 0) {
		netConHeadFit(arg);
	} else if (strcmp(cmd, "endmission") == 0) {
		if (netConInHub()) {
			netConPrintf("not in a mission");
		} else if (g_NetMode == NETMODE_CLIENT) {
			netConPrintf("the host ends the mission");
		} else {
			mainEndStage();
		}
	} else if (strcmp(cmd, "lua") == 0) {
		luaaiConsoleCommand(*arg ? arg : NULL);
	} else if (strcmp(cmd, "quit") == 0) {
		netConPrintf("shutting down");
		exit(0); // what SIGTERM does (main.c handleTermSignal)
	} else {
		from->ok = 0;
		netConPrintf("unknown command %s (help lists them)", cmd);
	}

	s_conFrom = prevfrom;
	return r;
}

PD_CONSTRUCTOR static void netConsoleConfigInit(void)
{
	configRegisterString("Api.Allow", g_NetConApiAllow, sizeof(g_NetConApiAllow) - 1);
	configRegisterString("Net.ClientAllow", g_NetConClientAllow, sizeof(g_NetConClientAllow) - 1);
	configRegisterString("Captain.Allow", g_NetConCaptainAllow, sizeof(g_NetConCaptainAllow) - 1);
}

/**
 * Once a frame: take whatever whole lines the terminal has typed. Off unless
 * --console; it turns itself off when stdin closes (a server started with
 * </dev/null, or the terminal went away).
 */
void netConsoleTick(void)
{
#ifndef _WIN32
	if (!s_conInit) {
		s_conInit = 1;
		s_conOn = sysArgCheck("--console");
		if (s_conOn) {
			sysLogPrintf(LOG_NOTE, "console: reading commands from the terminal - help lists them");
		}
	}

	while (s_conOn) {
		struct pollfd pfd = { STDIN_FILENO, POLLIN, 0 };
		char chunk[128];

		if (poll(&pfd, 1, 0) <= 0 || !(pfd.revents & (POLLIN | POLLHUP))) {
			return;
		}

		const ssize_t n = read(STDIN_FILENO, chunk, sizeof(chunk));
		if (n <= 0) {
			s_conOn = 0;
			sysLogPrintf(LOG_NOTE, "console: stdin closed, console off");
			return;
		}

		for (ssize_t i = 0; i < n; i++) {
			const char c = chunk[i];
			if (c == '\n' || c == '\r') {
				s_conBuf[s_conLen] = '\0';
				if (s_conLen) {
					netConsoleExec(s_conBuf, 0);
				}
				s_conLen = 0;
			} else if (s_conLen < NETCON_LINE - 1) {
				s_conBuf[s_conLen++] = c;
			}
		}
	}
#endif
}
