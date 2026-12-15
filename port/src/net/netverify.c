/**
 * Join verification (board c-net-api-port / c-net-two-tiers): the hold in
 * CLSTATE_AUTH while the sidecar decides.
 *
 * Net.Verify = off | required. off is kai's behaviour: CLC_AUTH that passes
 * the password and the mod handshake is admitted on the spot. required: the
 * client stays parked in CLSTATE_AUTH (where kai's connect path already put
 * it - there is no app-level timer on either side, and CLC_SETTINGS is not
 * state-gated, so what arrives meanwhile still applies), pd pushes a `join`
 * event on the intercom carrying the ticket the client brought, and nothing
 * moves until a `verdict <joinid> accept|deny` comes back. No verdict
 * within Net.Verify.Timeout seconds is a deny: public servers fail closed
 * (her 10-25 ruling); deploy restarts the sidecar so that lockout lasts
 * seconds, and seated players are never touched by any of this.
 *
 * pd never reads the ticket. It is bytes from --ticket or the ticket file -
 * or a pass and pd's proof that it holds the pass's key (net/netpass.h) -
 * handed to the sidecar, which answers with an opaque account principal that pd stores
 * and byte-compares. account is set here and nowhere else.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "platform.h"
#include "net/netenet.h"
#include "net/net.h"
#include "net/netbuf.h"
#include "net/netmsg.h"
#include "types.h"
#include "config.h"
#include "system.h"
#include "fs.h"
#include <time.h>
#include "net/netpass.h"

char g_NetVerifyCfg[16] = "off";     // Net.Verify: off | required
u32 g_NetVerifyTimeoutSecs = 10;      // Net.Verify.Timeout
char g_NetJoinTicket[NET_TICKET_LEN]; // --ticket: what this client hands the server

static u32 s_nextJoinId = 1;

s32 g_NetHostVerify = -1;
s32 g_NetHostVerifyPick = 0;

s32 netVerifyRequired(void)
{
	if (g_NetHostVerify >= 0) {
		return g_NetHostVerify;
	}
	return strcasecmp(g_NetVerifyCfg, "required") == 0
			|| strcasecmp(g_NetVerifyCfg, "on") == 0
			|| strcmp(g_NetVerifyCfg, "1") == 0;
}

// Net.TicketFile: where the helper leaves the ticket. Read again at every
// join, because a ticket lasts ten minutes and a game lasts longer: sign in
// again outside the game and the next join carries the new one. --ticket
// names another file for this run.
char g_NetTicketFile[256] = "$S/ticket.json";
static char s_ticketArg[512]; // --ticket, when given

// Net.PassFile: the helper's pass.json (net/netpass.h) - the pass and the
// device key it is bound to. Empty, the default: pass.json beside the ticket
// file, which is where the helper puts it. --ticket turns the pass off for
// that run: a ticket named on the command line is what gets sent.
char g_NetPassFile[256] = "";
static struct netpassfile s_pass; // holds the device key: never logged
static s32 s_havePass = 0;

static void netVerifyPassPath(char *out, size_t outlen)
{
	if (g_NetPassFile[0]) {
		snprintf(out, outlen, "%s", fsFullPath(g_NetPassFile));
		return;
	}
	out[0] = '\0';
	if (!g_NetTicketFile[0]) {
		return;
	}
	char dir[512];
	snprintf(dir, sizeof(dir), "%s", fsFullPath(g_NetTicketFile));
	char *slash = strrchr(dir, '/');
#ifdef _WIN32
	char *back = strrchr(dir, '\\');
	if (back && (!slash || back > slash)) {
		slash = back;
	}
#endif
	if (slash) {
		slash[1] = '\0';
	} else {
		dir[0] = '\0';
	}
	snprintf(out, outlen, "%spass.json", dir);
}

/**
 * Read pass.json again. Quiet unless what it found changed: this runs
 * before every join and once a second while a browser is asking.
 */
static char s_passHandle[80]; // pass.json's "handle", "" when it has none

static void netVerifyReadPass(void)
{
	static char lastnote[160];
	static char buf[8192];
	char path[600];
	char note[160];
	struct netpassfile fresh;
	const char *why = "";
	s32 have = 0;

	note[0] = '\0';
	if (!s_ticketArg[0]) {
		netVerifyPassPath(path, sizeof(path));
		FILE *f = path[0] ? fopen(path, "rb") : NULL;
		if (f) {
			const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
			fclose(f);
			buf[n] = '\0';
			have = netPassParse(buf, &fresh, &why);
			// who it is for, as the helper noted it: for the menus, never checked
			if (!have || netFlatJsonString(buf, "handle", s_passHandle, sizeof(s_passHandle)) < 0) {
				s_passHandle[0] = '\0';
			}
			memset(buf, 0, sizeof(buf)); // the key was in there
			if (have) {
				snprintf(note, sizeof(note), "NET: pass: found (%d bytes, good until %lld)", (s32)strlen(fresh.pass), (long long)fresh.expunix);
			} else {
				snprintf(note, sizeof(note), "NET: pass: the pass file is not usable: %s", why);
			}
		}
	}

	netPassWipe(&s_pass);
	s_havePass = have;
	if (!have) {
		s_passHandle[0] = '\0';
	}
	if (have) {
		s_pass = fresh;
		netPassWipe(&fresh);
	}
	if (strcmp(note, lastnote) != 0) {
		snprintf(lastnote, sizeof(lastnote), "%s", note);
		if (note[0]) {
			sysLogPrintf((have ? LOG_NOTE : LOG_WARNING) | LOGFLAG_NOCON, "%s", note);
		}
	}
}

/** Is there a pass here that has not, by this machine's clock, run out? */
static s32 netVerifyPassUsable(void)
{
	return s_havePass && (s_pass.expunix == 0 || (int64_t)time(NULL) < s_pass.expunix);
}

/**
 * Who this machine is signed in as, for a menu to show: the handle the
 * helper kept beside the pass, "" when there is no pass that has not run
 * out (or the file names nobody). Looked up like netVerifyHaveTicket.
 */
const char *netVerifySignedInAs(s32 *signedin)
{
	netVerifyHaveTicket();
	const s32 in = netVerifyPassUsable();
	if (signedin) {
		*signedin = in;
	}
	return in ? s_passHandle : "";
}

/**
 * What this client hands a server in CLC_AUTH's ticket field, built once
 * the server's challenge is in hand: the pass with a proof for exactly this
 * challenge when there is a pass, else the ticket, else nothing. Returns 2
 * for a pass, 1 for a ticket, 0 for neither.
 */
s32 netVerifyJoinToken(char *out, s32 outlen)
{
	out[0] = '\0';
	if (netVerifyPassUsable() && g_NetHaveChallenge
			&& netPassPresent(&s_pass, g_NetChallengeNonce, g_NetChallengeServerId, out, outlen) > 0) {
		sysLogPrintf(LOG_NOTE | LOGFLAG_NOCON, "NET: join: signing in with the pass");
		return 2;
	}
	if (s_havePass && !netVerifyPassUsable()) {
		sysLogPrintf(LOG_WARNING, "NET: join: the sign-in pass has run out - sign in again%s",
				g_NetJoinTicket[0] ? " (sending the ticket instead)" : "");
	}
	out[0] = '\0';
	if ((s32)strlen(g_NetJoinTicket) < outlen) {
		strcpy(out, g_NetJoinTicket);
	}
	return out[0] ? 1 : 0;
}

/**
 * The ticket file: the helper's ticket.json, or a file holding the bare
 * ticket string. No JSON parser: a file that starts with '{' is scanned for
 * "ticket":" and the string up to the next quote is taken; anything else is
 * the ticket itself, trimmed. `quiet`: a file that is not there is not worth
 * a warning (the default path, on a machine that never signed in).
 */
static void netVerifyReadTicket(const char *path, s32 quiet)
{
	g_NetJoinTicket[0] = '\0';
	if (!path || !*path) {
		return;
	}

	FILE *f = fopen(path, "rb");
	if (!f) {
		if (!quiet) {
			sysLogPrintf(LOG_WARNING, "NET: --ticket: cannot open %s", path);
		}
		return;
	}
	static char buf[NET_TICKET_LEN * 4];
	const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';

	const char *s = buf;
	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
		s++;
	}
	const char *e;
	if (*s == '{') {
		const char *k = strstr(s, "\"ticket\"");
		if (!k) {
			sysLogPrintf(LOG_WARNING, "NET: --ticket: no \"ticket\" in %s", path);
			return;
		}
		k = strchr(k + 8, '"');
		if (!k) {
			return;
		}
		s = k + 1;
		e = strchr(s, '"');
		if (!e) {
			return;
		}
	} else {
		e = s;
		while (*e && *e != ' ' && *e != '\t' && *e != '\r' && *e != '\n') {
			e++;
		}
	}
	const size_t len = (size_t)(e - s);
	if (len >= sizeof(g_NetJoinTicket)) {
		sysLogPrintf(LOG_WARNING, "NET: --ticket: ticket longer than %d bytes, not sent", NET_TICKET_LEN - 1);
		return;
	}
	memcpy(g_NetJoinTicket, s, len);
	g_NetJoinTicket[len] = '\0';
	sysLogPrintf(LOG_NOTE | LOGFLAG_NOCON, "NET: ticket: %d bytes from %s", (s32)len, path);
}

/** --ticket <file> at launch: remember the path and read it once now. */
void netVerifyLoadTicket(const char *path)
{
	s_ticketArg[0] = '\0';
	if (path && *path) {
		snprintf(s_ticketArg, sizeof(s_ticketArg), "%s", path);
	}
	netVerifyRefreshTicket();
}

/** Read the ticket file again: --ticket's, else Net.TicketFile; and the pass. Before every join. */
void netVerifyRefreshTicket(void)
{
	netVerifyReadPass();
	if (s_ticketArg[0]) {
		netVerifyReadTicket(s_ticketArg, 0);
	} else if (g_NetTicketFile[0]) {
		char path[512];
		// fsFullPath answers from a buffer every caller shares
		snprintf(path, sizeof(path), "%s", fsFullPath(g_NetTicketFile));
		netVerifyReadTicket(path, 1);
	} else {
		g_NetJoinTicket[0] = '\0';
	}
}

/**
 * Is there a ticket or a pass on this machine to offer a server that wants
 * one? pd does not read either, so this cannot say whether it is still
 * good: only that the file has one (and, for a pass, that the helper's own
 * note of its expiry has not passed). Looked up at most once a second (a browser asks per
 * row, per frame).
 */
s32 netVerifyHaveTicket(void)
{
	static u32 last = 0;
	const u32 now = enet_time_get();

	if (!last || (now - last) >= 1000u) {
		last = now ? now : 1u;
		netVerifyRefreshTicket();
	}
	return g_NetJoinTicket[0] != '\0' || netVerifyPassUsable();
}

// deny with a reason the player sees: SVC_DENIED carries the text, then the
// disconnect code names the category
static void netVerifyDeny(struct netclient *cl, const char *reason)
{
	sysLogPrintf(LOG_NOTE, "NET: verify: join %u (%s) denied: %s", cl->joinid, cl->settings.name, reason);
	netbufStartWrite(&cl->out);
	netmsgSvcDeniedWrite(&cl->out, reason);
	netSend(cl, NULL, true, NETCHAN_CONTROL);
	netServerKickAfterSend(cl, DISCONNECT_VERIFY);
	cl->verifyheld = 0;
}

/**
 * Called from netmsgClcAuthRead once the password and the mods have passed
 * and the name is stored. Returns 1 when the client was held (the caller
 * must not admit), 0 to admit now.
 */
s32 netVerifyHold(struct netclient *cl, const char *ticket)
{
	if (!netVerifyRequired()) {
		return 0;
	}

	cl->joinid = s_nextJoinId++;
	if (!s_nextJoinId) {
		s_nextJoinId = 1;
	}
	cl->verifyheld = 1;
	cl->holdsince = enet_time_get();

	static char fields[NET_TICKET_LEN * 2 + 512];
	s32 n = snprintf(fields, sizeof(fields), "\"joinid\":%u,\"name\":\"", cl->joinid);
	n = netApiJsonEscape(fields, sizeof(fields), n, cl->settings.name);
	n += snprintf(fields + n, sizeof(fields) - n, "\",\"uuid\":\"");
	n = netApiJsonEscape(fields, sizeof(fields), n, cl->uuid);
	n += snprintf(fields + n, sizeof(fields) - n, "\",\"ticket\":\"");
	n = netApiJsonEscape(fields, sizeof(fields), n, ticket ? ticket : "");
	// the challenge this client answered: a pass's proof is a signature over
	// it, and the sidecar is the one that checks (net/netpass.h)
	n += snprintf(fields + n, sizeof(fields) - n, "\",\"nonce\":\"");
	for (s32 i = 0; i < 32; i++) {
		n += snprintf(fields + n, sizeof(fields) - n, "%02x", cl->nonce[i]);
	}
	n += snprintf(fields + n, sizeof(fields) - n, "\",\"serverid\":\"");
	for (s32 i = 0; i < 32; i++) {
		n += snprintf(fields + n, sizeof(fields) - n, "%02x", g_NetServerId[i]);
	}
	snprintf(fields + n, sizeof(fields) - n, "\"");

	sysLogPrintf(LOG_NOTE, "NET: verify: holding client %u (%s) as join %u%s", cl->id, cl->settings.name,
			cl->joinid, netApiIsOn() ? "" : " - no intercom, this will time out");
	netApiEvent("join", fields);
	return 1;
}

/**
 * The verdict verb's work. line is what follows "verdict ":
 *   <joinid> accept|deny [account:<x>] [owns-uuid] [reason...]
 * Writes a one-line result to out; returns 1 on success, 0 on a bad line
 * or an unknown join (the console reports ok:false).
 */
s32 netVerifyVerdict(const char *line, char *out, s32 outlen)
{
	char *end;
	const unsigned long id = strtoul(line, &end, 10);
	if (end == line || id == 0) {
		snprintf(out, outlen, "verdict: <joinid> accept|deny [account:<x>] [owns-uuid] [reason]");
		return 0;
	}
	while (*end == ' ') {
		end++;
	}
	s32 accept;
	if (strncmp(end, "accept", 6) == 0 && (end[6] == ' ' || end[6] == '\0')) {
		accept = 1;
		end += 6;
	} else if (strncmp(end, "deny", 4) == 0 && (end[4] == ' ' || end[4] == '\0')) {
		accept = 0;
		end += 4;
	} else {
		snprintf(out, outlen, "verdict: expected accept or deny");
		return 0;
	}

	struct netclient *cl = NULL;
	for (s32 i = 1; i < NET_MAX_CLIENTS; i++) {
		if (g_NetClients[i].state == CLSTATE_AUTH && g_NetClients[i].verifyheld
				&& g_NetClients[i].joinid == (u32)id) {
			cl = &g_NetClients[i];
			break;
		}
	}
	if (!cl) {
		snprintf(out, outlen, "verdict: no held join %lu", id);
		return 0;
	}

	char account[NET_ACCOUNT_LEN] = "";
	s32 owns = 0;
	const char *reason = NULL;
	const char *p = end;
	while (*p) {
		while (*p == ' ') {
			p++;
		}
		if (!*p) {
			break;
		}
		if (strncmp(p, "account:", 8) == 0) {
			const char *v = p + 8;
			const char *ve = v;
			while (*ve && *ve != ' ') {
				ve++;
			}
			const size_t len = (size_t)(ve - v);
			if (len == 0 || len >= sizeof(account)) {
				snprintf(out, outlen, "verdict: account principal empty or longer than %d", NET_ACCOUNT_LEN - 1);
				return 0;
			}
			memcpy(account, v, len);
			account[len] = '\0';
			p = ve;
		} else if (strncmp(p, "owns-uuid", 9) == 0 && (p[9] == ' ' || p[9] == '\0')) {
			owns = 1;
			p += 9;
		} else {
			reason = p; // the rest of the line
			break;
		}
	}

	if (accept) {
		strcpy(cl->account, account);
		cl->uuidowned = (u8)owns;
		cl->verifyheld = 0;
		sysLogPrintf(LOG_NOTE, "NET: verify: join %u (%s) accepted%s%s%s", cl->joinid, cl->settings.name,
				account[0] ? " as " : "", account, owns ? ", owns its uuid" : "");
		netServerAdmit(cl);
		snprintf(out, outlen, "admitted #%u %s%s%s", cl->id, cl->settings.name, account[0] ? " as " : "", account);
	} else {
		netVerifyDeny(cl, reason && *reason ? reason : "sign-in refused");
		snprintf(out, outlen, "denied #%u %s", cl->id, cl->settings.name);
	}
	return 1;
}

/**
 * Once a frame on a server: deny every held join past the timeout.
 */
#define NET_AUTH_TIMEOUT_MS 15000u

void netVerifyTick(void)
{
	if (g_NetMode != NETMODE_SERVER) {
		return;
	}
	const u32 now = enet_time_get();
	for (s32 i = 1; i < NET_MAX_CLIENTS; i++) {
		struct netclient *cl = &g_NetClients[i];
		if (cl->state == CLSTATE_AUTH && cl->verifyheld
				&& now - cl->holdsince > g_NetVerifyTimeoutSecs * 1000u) {
			netVerifyDeny(cl, "no verdict - the server could not verify you in time");
		} else if (cl->state == CLSTATE_AUTH && !cl->verifyheld && cl->peer
				&& cl->peer->state == ENET_PEER_STATE_CONNECTED
				&& now - cl->holdsince > NET_AUTH_TIMEOUT_MS) {
			// connected and never sent a CLC_AUTH the server accepted: it held
			// a seat for nothing (a client answers the challenge at once)
			sysLogPrintf(LOG_WARNING, "NET: client %u sent no auth in %u s, disconnecting", cl->id, NET_AUTH_TIMEOUT_MS / 1000u);
			netServerKick(cl, DISCONNECT_TIMEOUT);
		}
	}
}

PD_CONSTRUCTOR static void netVerifyConfigInit(void)
{
	configRegisterString("Net.Verify", g_NetVerifyCfg, sizeof(g_NetVerifyCfg) - 1);
	configRegisterString("Net.TicketFile", g_NetTicketFile, sizeof(g_NetTicketFile) - 1);
	configRegisterString("Net.PassFile", g_NetPassFile, sizeof(g_NetPassFile) - 1);
	configRegisterUInt("Net.Verify.Timeout", &g_NetVerifyTimeoutSecs, 1, 600);
	configRegisterInt("Net.Host.SignIn", &g_NetHostVerifyPick, 0, 1);
}
