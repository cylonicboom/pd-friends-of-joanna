/**
 * The elected chair and the vote (board c-net-captain #526, her 2026-10-27
 * rulings; plan: The Crew Picks a Captain).
 *
 * Captain.Enable is the master switch, off by default: with it off nobody
 * holds a captain's rights - not the standing list, not a chair - and the
 * verbs below say so. The standing list is still read and still labels who
 * is on it (netCaptainIsStanding, the diary, netdiag's standing=); it only
 * stops giving them anything.
 *
 * Three ways to hold a captain's rights, asked of the client on every line
 * and never remembered past it (netCaptainRights):
 *
 *   standing   on the standing list (netcaptain.c). Rights on connect, all
 *              standing captains at once, mutiny-proof.
 *   the chair  ONE client the crew voted in, or the operator appointed from
 *              the console. Only while no standing captain is connected: a
 *              standing captain joining displaces the chair (back to crew,
 *              not kicked), and when the last one leaves the chair is vacant
 *              and the crew votes fresh.
 *   none       crew.
 *
 * The operator is root and outside all of it: not nominable, not a voter.
 *
 * The vote: `nominate <id|name>` from any crew member opens one (the
 * nominator's vote is a yes); `vote yes|no` from each. It closes when yes is
 * more than half of the crew connected, when no is half or more, when the
 * nominee leaves, when a standing captain joins, or when Captain.VoteSecs
 * runs out - a tie or a timeout fails. A won vote seats the nominee, unless
 * Captain.Cosign is on: then it waits for the operator's `captain sign` on
 * the same clock. A mutiny is a nomination of someone other than the chair
 * that wins.
 *
 * The operator's thumb, console and host chat only (not the intercom, her
 * 2026-10-28 ruling): `captain <id|name>` appoints with no vote, `captain
 * veto` kills the open vote and bars the nominee for Captain.VetoCooldown,
 * `captain sign` completes a pending one, `captain none` clears the chair
 * and suspends the standing captains' rights until the server restarts.
 *
 * The chair is a client record, not a pak uuid: it lasts as long as that
 * connection does (through missions and back to the lobby), and a captain
 * who drops and rejoins is crew again. Nothing here is on the wire: the
 * crew learns of a vote from the chat lines, and the lobby window's badges
 * and vote strip are a later slice.
 *
 * Every change of state writes a `CAPTAIN <verb> k=v ...` line to the diary
 * (pd.log). The sidecar reads elected / appoint as seating and displaced /
 * none / left as clearing; the fields are name= (spaces as '_'), id=, and
 * uuid= / account= when the client has them.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#include "platform.h"
#include "net/netenet.h"
#include "net/net.h"
#include "types.h"
#include "config.h"
#include "system.h"

s32 g_NetCaptainEnable = 0;         // Captain.Enable: the master switch. 0 = nobody holds a captain's rights
s32 g_NetCaptainElect = 0;          // Captain.Elect: 1 = the crew may nominate and vote
s32 g_NetCaptainCosign = 0;         // Captain.Cosign: 1 = a won vote waits for `captain sign`
u32 g_NetCaptainVoteSecs = 60;      // Captain.VoteSecs
u32 g_NetCaptainVetoCooldown = 300; // Captain.VetoCooldown, seconds

#define VETO_MAX 8

static struct netclient *s_chair = NULL; // the elected or appointed captain, or NULL
static s32 s_suspended = 0;              // `captain none`: standing rights off until restart

static struct {
	s32 open;                  // a nomination is being voted on, or is waiting for a signature
	s32 won;                   // it passed; Captain.Cosign is holding it for `captain sign`
	struct netclient *nominee;
	struct netclient *nominator;
	u32 yes, no;               // one bit per g_NetClients index
	u32 deadline;              // enet_time_get() ms
} s_vote;

static struct {
	char name[NET_MAX_NAME];
	u32 until;
} s_veto[VETO_MAX];

// ---------------------------------------------------------------- who is who

static s32 netVoteIndex(const struct netclient *cl)
{
	return (s32)(cl - g_NetClients);
}

// crew: a remote player who has been admitted. The host's own seat is the
// operator's and is neither a voter nor a candidate.
static s32 netVoteIsCrew(const struct netclient *cl)
{
	return cl && cl != g_NetLocalClient && cl->state >= CLSTATE_LOBBY;
}

static s32 netVoteCrewMask(u32 *mask)
{
	s32 n = 0;
	*mask = 0;
	for (s32 i = 0; i < NET_MAX_CLIENTS + 1; i++) {
		if (netVoteIsCrew(&g_NetClients[i])) {
			*mask |= 1u << i;
			n++;
		}
	}
	return n;
}

static s32 netVoteBits(u32 v)
{
	s32 n = 0;
	for (; v; v &= v - 1) {
		n++;
	}
	return n;
}

// a standing captain whose rights are live is connected
static s32 netCaptainStandingAboard(void)
{
	if (s_suspended) {
		return 0;
	}
	for (s32 i = 0; i < NET_MAX_CLIENTS + 1; i++) {
		if (netVoteIsCrew(&g_NetClients[i]) && netCaptainIsStanding(&g_NetClients[i])) {
			return 1;
		}
	}
	return 0;
}

/**
 * Whose rights does this client hold right now? NETCAPTAIN_STANDING,
 * NETCAPTAIN_ELECTED (the chair, voted or appointed) or NETCAPTAIN_NONE.
 * The one question netconsole.c asks before a captain's verb runs.
 */
s32 netCaptainRights(const struct netclient *cl)
{
	if (!g_NetCaptainEnable || g_NetMode != NETMODE_SERVER || !netVoteIsCrew(cl)) {
		return NETCAPTAIN_NONE;
	}
	if (!s_suspended && netCaptainIsStanding(cl)) {
		return NETCAPTAIN_STANDING;
	}
	if (cl == s_chair && !netCaptainStandingAboard()) {
		return NETCAPTAIN_ELECTED;
	}
	return NETCAPTAIN_NONE;
}

s32 netCaptainSuspended(void)
{
	return s_suspended;
}

// ---------------------------------------------------------------- the diary

// name=... id=... [uuid=...] [account=...] for a diary line. The sidecar
// splits on whitespace, so a name's spaces go out as '_'.
static const char *netVoteWho(const struct netclient *cl, char *out, s32 outlen)
{
	char name[NET_MAX_NAME];
	s32 n;

	snprintf(name, sizeof(name), "%s", cl->settings.name[0] ? cl->settings.name : "-");
	for (char *p = name; *p; p++) {
		if (isspace((unsigned char)*p)) {
			*p = '_';
		}
	}
	n = snprintf(out, outlen, "name=%s id=%u", name, cl->id);
	if (cl->uuid[0] && n < outlen) {
		n += snprintf(out + n, outlen - n, " uuid=%s", cl->uuid);
	}
	if (cl->account[0] && n < outlen) {
		snprintf(out + n, outlen - n, " account=%s", cl->account);
	}
	return out;
}

static void netVoteDiary(const char *fmt, ...)
{
	char line[400];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	sysLogPrintf(LOG_NOTE, "CAPTAIN %s", line);
}

// the whole room hears about a vote: it is theirs
static void netVoteSay(const char *fmt, ...)
{
	char line[300];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	netChatPrintf(NULL, "[server] %s", line);
}

// ---------------------------------------------------------------- the chair

static void netVoteClear(void)
{
	memset(&s_vote, 0, sizeof(s_vote));
}

// seat `cl`. how: "elected" or "appoint"; extra: the fields after who
static void netCaptainSeat(struct netclient *cl, const char *how, const char *extra)
{
	char who[160];

	if (s_chair && s_chair != cl) {
		netVoteSay("%s is no longer captain", s_chair->settings.name);
	}
	s_chair = cl;
	netVoteDiary("%s %s %s", how, netVoteWho(cl, who, sizeof(who)), extra);
}

static void netVoteTally(s32 *yes, s32 *no, s32 *of)
{
	u32 crew;

	*of = netVoteCrewMask(&crew);
	*yes = netVoteBits(s_vote.yes & crew);
	*no = netVoteBits(s_vote.no & crew);
}

static void netVoteFail(const char *why, const char *say)
{
	char who[160];
	s32 yes, no, of;

	netVoteTally(&yes, &no, &of);
	netVoteDiary("failed %s yes=%d no=%d of=%d why=%s", netVoteWho(s_vote.nominee, who, sizeof(who)), yes, no, of, why);
	netVoteSay("the vote for %s %s (%d yes, %d no of %d)", s_vote.nominee->settings.name, say, yes, no, of);
	netVoteClear();
}

static void netVoteWin(const char *signedby)
{
	char extra[96];
	s32 yes, no, of;
	struct netclient *cl = s_vote.nominee;

	netVoteTally(&yes, &no, &of);
	snprintf(extra, sizeof(extra), "yes=%d no=%d of=%d%s%s", yes, no, of, signedby ? " signed=" : "", signedby ? signedby : "");
	netVoteClear();
	netCaptainSeat(cl, "elected", extra);
	netVoteSay("%s is captain (%d yes, %d no of %d)", cl->settings.name, yes, no, of);
}

// close the vote if the count says so. Called after every vote and every tick.
static void netVoteJudge(void)
{
	s32 yes, no, of;

	if (!s_vote.open || s_vote.won) {
		return;
	}
	netVoteTally(&yes, &no, &of);
	if (yes * 2 > of) {
		if (g_NetCaptainCosign) {
			char who[160];
			s_vote.won = 1;
			netVoteDiary("pending %s yes=%d no=%d of=%d", netVoteWho(s_vote.nominee, who, sizeof(who)), yes, no, of);
			netVoteSay("the vote for %s passed (%d yes, %d no of %d) - waiting for the operator to sign it", s_vote.nominee->settings.name, yes, no, of);
		} else {
			netVoteWin(NULL);
		}
	} else if (no * 2 >= of) {
		netVoteFail("voted-down", "failed");
	}
}

/**
 * Once a frame on a host. Notices who left (the chair, the nominee), lets a
 * standing captain displace the chair, runs the vote's clock, and forgets
 * spent vetoes. Nothing here needs a hook in the disconnect path: a slot
 * that emptied is below CLSTATE_LOBBY for at least a frame before it can be
 * anyone else's.
 */
void netCaptainVoteTick(void)
{
	char who[160];
	const u32 now = enet_time_get();

	if (g_NetMode != NETMODE_SERVER || !g_NetCaptainEnable) {
		if (s_chair || s_vote.open || s_suspended) {
			s_chair = NULL;
			s_suspended = 0;
			netVoteClear();
			memset(s_veto, 0, sizeof(s_veto));
		}
		return;
	}

	if (s_chair && !netVoteIsCrew(s_chair)) {
		// the record is the one they left; its name is still theirs
		netVoteDiary("left %s", netVoteWho(s_chair, who, sizeof(who)));
		netVoteSay("the captain left - the chair is empty");
		s_chair = NULL;
	}

	if (s_chair && netCaptainStandingAboard()) {
		netVoteDiary("displaced %s by=standing", netVoteWho(s_chair, who, sizeof(who)));
		netVoteSay("a standing captain is aboard - %s is crew again", s_chair->settings.name);
		s_chair = NULL;
	}

	if (s_vote.open) {
		if (!netVoteIsCrew(s_vote.nominee)) {
			netVoteFail("left", "is off: they left");
		} else if (netCaptainStandingAboard()) {
			netVoteFail("displaced", "is off: a standing captain is aboard");
		} else if ((s32)(now - s_vote.deadline) >= 0) {
			netVoteFail("timeout", s_vote.won ? "ran out unsigned" : "ran out");
		} else {
			// someone leaving can decide it
			netVoteJudge();
		}
	}

	for (s32 i = 0; i < VETO_MAX; i++) {
		if (s_veto[i].name[0] && (s32)(now - s_veto[i].until) >= 0) {
			s_veto[i].name[0] = '\0';
		}
	}
}

static s32 netVoteVetoSecsLeft(const struct netclient *cl)
{
	const u32 now = enet_time_get();

	for (s32 i = 0; i < VETO_MAX; i++) {
		if (s_veto[i].name[0] && strcasecmp(s_veto[i].name, cl->settings.name) == 0 && (s32)(s_veto[i].until - now) > 0) {
			return (s32)((s_veto[i].until - now + 999) / 1000);
		}
	}
	return 0;
}

// ---------------------------------------------------------------- the verbs

static void netVoteRefuse(const char *fmt, ...)
{
	char line[300];
	va_list ap;
	struct netconorigin *from = netConOrigin();

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (from) {
		from->ok = 0;
	}
	netConPrintf("%s", line);
}

// the crew member a line came from, or NULL with the refusal already said
static struct netclient *netVoteAsker(const char *verb)
{
	struct netconorigin *from = netConOrigin();

	if (g_NetMode != NETMODE_SERVER) {
		netVoteRefuse("%s: not hosting", verb);
		return NULL;
	}
	if (!from || from->kind != NETCON_CLIENT || !netVoteIsCrew(from->cl)) {
		netVoteRefuse("%s: that is the crew's - the operator appoints with `captain <id|name>`", verb);
		return NULL;
	}
	if (!g_NetCaptainEnable) {
		netVoteRefuse("%s: captains are off on this server (Captain.Enable)", verb);
		return NULL;
	}
	if (!g_NetCaptainElect) {
		netVoteRefuse("%s: this server holds no elections (Captain.Elect is off)", verb);
		return NULL;
	}
	return from->cl;
}

/** `nominate <id|name>`: open a vote on a crew member. Crew only. */
void netConNominate(const char *arg)
{
	char who[160];
	struct netclient *by = netVoteAsker("nominate");

	if (!by) {
		return;
	}
	if (!*arg) {
		netVoteRefuse("nominate: who? `nominate <id|name>` (players lists them)");
		return;
	}
	if (netCaptainStandingAboard()) {
		netVoteRefuse("nominate: a standing captain is aboard - there is no chair to vote on");
		return;
	}
	if (s_vote.open) {
		netVoteRefuse("nominate: a vote on %s is already open - `vote yes` or `vote no`", s_vote.nominee->settings.name);
		return;
	}
	struct netclient *cl = netConFindClient(arg);
	if (!cl || !netVoteIsCrew(cl)) {
		netVoteRefuse("nominate: no player %s (players lists them)", arg);
		return;
	}
	if (cl == s_chair) {
		netVoteRefuse("nominate: %s is the captain already", cl->settings.name);
		return;
	}
	const s32 veto = netVoteVetoSecsLeft(cl);
	if (veto) {
		netVoteRefuse("nominate: the operator vetoed %s - %d s before they can be put up again", cl->settings.name, veto);
		return;
	}

	netVoteClear();
	s_vote.open = 1;
	s_vote.nominee = cl;
	s_vote.nominator = by;
	s_vote.yes = 1u << netVoteIndex(by);
	s_vote.deadline = enet_time_get() + g_NetCaptainVoteSecs * 1000;
	netVoteDiary("nominate %s by=%u", netVoteWho(cl, who, sizeof(who)), by->id);
	netVoteSay("%s nominates %s for captain - /vote yes or /vote no, %u s", by->settings.name, cl->settings.name, g_NetCaptainVoteSecs);
	netVoteJudge();
}

/** `vote yes|no`: on the open nomination. Crew only; the last one counts. */
void netConVote(const char *arg)
{
	struct netclient *by = netVoteAsker("vote");
	s32 yes;

	if (!by) {
		return;
	}
	if (strcasecmp(arg, "yes") == 0 || strcasecmp(arg, "y") == 0) {
		yes = 1;
	} else if (strcasecmp(arg, "no") == 0 || strcasecmp(arg, "n") == 0) {
		yes = 0;
	} else {
		netVoteRefuse("vote: `vote yes` or `vote no`");
		return;
	}
	if (!s_vote.open) {
		netVoteRefuse("vote: nothing to vote on - `nominate <id|name>` opens one");
		return;
	}
	if (s_vote.won) {
		netVoteRefuse("vote: it already passed - waiting for the operator to sign it");
		return;
	}

	const u32 bit = 1u << netVoteIndex(by);
	s_vote.yes &= ~bit;
	s_vote.no &= ~bit;
	if (yes) {
		s_vote.yes |= bit;
	} else {
		s_vote.no |= bit;
	}

	s32 y, n, of;
	netVoteTally(&y, &n, &of);
	netConPrintf("vote: %s on %s (%d yes, %d no of %d)", yes ? "yes" : "no", s_vote.nominee->settings.name, y, n, of);
	netVoteJudge();
}

/** bare `captain`: who holds rights and why, and the open vote. Anyone's. */
void netCaptainShow(void)
{
	s32 any = 0;

	if (g_NetMode != NETMODE_SERVER) {
		netConPrintf("captain: not hosting");
		return;
	}
	if (!g_NetCaptainEnable) {
		netConPrintf("captain: captains are off on this server (Captain.Enable)");
		return;
	}
	for (s32 i = 0; i < NET_MAX_CLIENTS + 1; i++) {
		struct netclient *cl = &g_NetClients[i];
		const s32 r = netCaptainRights(cl);
		if (r) {
			netConPrintf("captain: #%u %s (%s)", cl->id, cl->settings.name, r == NETCAPTAIN_STANDING ? "standing" : "the chair");
			any = 1;
		}
	}
	if (!any) {
		netConPrintf("captain: nobody%s", s_suspended ? " - the operator struck the colours (captain none)" : "");
	}
	if (s_vote.open) {
		s32 y, n, of;
		const s32 left = (s32)(s_vote.deadline - enet_time_get() + 999) / 1000;
		netVoteTally(&y, &n, &of);
		netConPrintf("vote: %s, %d yes, %d no of %d, %d s left%s", s_vote.nominee->settings.name, y, n, of,
				left > 0 ? left : 0, s_vote.won ? " - passed, waiting for `captain sign`" : "");
	} else if (!g_NetCaptainElect) {
		netConPrintf("no elections here (Captain.Elect is off)");
	}
}

/**
 * The operator's captain verbs: `captain <id|name>` (sub is the name),
 * `captain none`, `captain veto`, `captain sign`. Root only, and root is the
 * terminal or the host's chat line: the caller has checked.
 */
void netCaptainOperator(const char *sub, const char *arg)
{
	char who[160];

	if (g_NetMode != NETMODE_SERVER) {
		netVoteRefuse("captain: not hosting");
		return;
	}
	if (!g_NetCaptainEnable) {
		netVoteRefuse("captain: captains are off on this server - set Captain.Enable=1 in pd.ini and restart");
		return;
	}

	if (strcmp(sub, "none") == 0) {
		if (s_vote.open) {
			netVoteFail("none", "is off: the operator struck the colours");
		}
		s_chair = NULL;
		s_suspended = 1;
		netVoteDiary("none by=console");
		netVoteSay("the operator struck the colours - nobody is captain");
		return;
	}

	if (strcmp(sub, "veto") == 0) {
		if (!s_vote.open) {
			netVoteRefuse("captain veto: no vote is open");
			return;
		}
		struct netclient *cl = s_vote.nominee;
		for (s32 i = 0; i < VETO_MAX; i++) {
			if (!s_veto[i].name[0] || i == VETO_MAX - 1) {
				snprintf(s_veto[i].name, sizeof(s_veto[i].name), "%s", cl->settings.name);
				s_veto[i].until = enet_time_get() + g_NetCaptainVetoCooldown * 1000;
				break;
			}
		}
		netVoteDiary("veto by=console %s", netVoteWho(cl, who, sizeof(who)));
		netVoteFail("veto", "was vetoed by the operator");
		return;
	}

	if (strcmp(sub, "sign") == 0) {
		if (!s_vote.open || !s_vote.won) {
			netVoteRefuse("captain sign: no passed vote is waiting%s", g_NetCaptainCosign ? "" : " (Captain.Cosign is off: a won vote seats at once)");
			return;
		}
		netVoteWin("console");
		return;
	}

	// anything else names a player to appoint
	char name[96];
	snprintf(name, sizeof(name), "%s%s%s", sub, *arg ? " " : "", arg);
	struct netclient *cl = netConFindClient(name);
	if (!cl || !netVoteIsCrew(cl)) {
		netVoteRefuse("captain: no player %s (players lists them) - or none | veto | sign | key | standing", name);
		return;
	}
	if (!s_suspended && netCaptainIsStanding(cl)) {
		netVoteRefuse("captain: %s is a standing captain already", cl->settings.name);
		return;
	}
	if (netCaptainStandingAboard()) {
		// a chair seated now would be displaced on the next frame
		netVoteRefuse("captain: a standing captain is aboard, so there is no chair to fill - `captain none` first if you mean to overrule them");
		return;
	}
	if (s_vote.open) {
		netVoteFail("appoint", "is off: the operator appointed a captain");
	}
	netCaptainSeat(cl, "appoint", "by=console");
	netVoteSay("the operator appointed %s captain", cl->settings.name);
}

PD_CONSTRUCTOR static void netCaptainVoteConfigInit(void)
{
	configRegisterInt("Captain.Enable", &g_NetCaptainEnable, 0, 1);
	configRegisterInt("Captain.Elect", &g_NetCaptainElect, 0, 1);
	configRegisterInt("Captain.Cosign", &g_NetCaptainCosign, 0, 1);
	configRegisterUInt("Captain.VoteSecs", &g_NetCaptainVoteSecs, 5, 600);
	configRegisterUInt("Captain.VetoCooldown", &g_NetCaptainVetoCooldown, 0, 86400);
}
