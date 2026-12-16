/**
 * Signing in from inside the game: see net/netsignin.h.
 */

// setenv, kill and usleep are POSIX, not ISO C: with -std=c11 glibc only
// declares them when asked. clang refuses the implicit declarations; gcc 12
// only warned, and called them unprototyped.
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "platform.h"
#include "net/netenet.h"
#include "net/net.h"
#include "net/netpass.h"
#include "net/netsignin.h"
#include "net/netservers.h"
#include "types.h"
#include "config.h"
#include "system.h"
#include "fs.h"

#ifndef _WIN32
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <errno.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
extern char **environ;
#endif

#include <SDL.h>

char g_NetHelperPath[256] = "";
char g_NetAuthUrl[200] = "";
char g_NetCaBundle[256] = "";
char g_NetDirectoryUrl[256] = "";

// the sign-in service this build names when pd.ini leaves Net.Auth empty
// (CMake FOJO_NET_AUTH_DEFAULT). Empty: whatever the helper remembers
#ifndef FOJO_NET_AUTH_DEFAULT
#define FOJO_NET_AUTH_DEFAULT ""
#endif

static struct netsignin s_signin;
static char s_run[20];          // this sign-in's label, echoed in the status file
static char s_statusPath[600];
static u32 s_lastPoll;
static u32 s_started;
#ifndef _WIN32
static pid_t s_pid = 0;
#endif

// the helper says nothing for this long after starting: it is not there
#define SIGNIN_START_WAIT_MS 20000u
#define SIGNIN_POLL_MS 400u

PD_CONSTRUCTOR static void netSigninConfigInit(void)
{
	configRegisterString("Net.Helper", g_NetHelperPath, sizeof(g_NetHelperPath) - 1);
	configRegisterString("Net.Auth", g_NetAuthUrl, sizeof(g_NetAuthUrl) - 1);
	configRegisterString("Net.CaBundle", g_NetCaBundle, sizeof(g_NetCaBundle) - 1);
	configRegisterString("Net.Directory", g_NetDirectoryUrl, sizeof(g_NetDirectoryUrl) - 1);
}

const char *netAuthUrl(void)
{
	return g_NetAuthUrl[0] ? g_NetAuthUrl : FOJO_NET_AUTH_DEFAULT;
}

const struct netsignin *netSigninGet(void)
{
	return &s_signin;
}

s32 netSigninBusy(void)
{
	return s_signin.state == NETSIGNIN_STARTING || s_signin.state == NETSIGNIN_WAITING;
}

s32 netSigninSecondsLeft(void)
{
	if (s_signin.state != NETSIGNIN_WAITING || !s_signin.expiresunix) {
		return -1;
	}
	const s64 left = s_signin.expiresunix - (s64)time(NULL);
	return left > 0 ? (s32)left : 0;
}

static void signinFail(const char *why)
{
	memset(&s_signin, 0, sizeof(s_signin));
	s_signin.state = NETSIGNIN_FAILED;
	snprintf(s_signin.note, sizeof(s_signin.note), "%s", why);
	sysLogPrintf(LOG_WARNING, "NET: sign-in: %s", why);
}

// only what a sign-in address is made of, and https (or this machine, for a
// stack under test): nothing here goes near a shell, but it is handed to the
// desktop to open
static s32 signinUrlOk(const char *url)
{
	if (strncmp(url, "https://", 8) != 0 && strncmp(url, "http://127.0.0.1", 16) != 0) {
		return 0;
	}
	for (const char *p = url; *p; p++) {
		const char c = *p;
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || strchr(":/.-_?=&%~", c))) {
			return 0;
		}
	}
	return 1;
}

/** The folder the ticket file is in: where the helper is told to keep everything. */
static void signinDataDir(char *out, size_t outlen)
{
	snprintf(out, outlen, "%s", fsFullPath(g_NetTicketFile[0] ? g_NetTicketFile : "$S/ticket.json"));
	char *slash = strrchr(out, '/');
#ifdef _WIN32
	char *back = strrchr(out, '\\');
	if (back && (!slash || back > slash)) {
		slash = back;
	}
#endif
	if (slash && slash != out) {
		*slash = '\0';
	} else {
		snprintf(out, outlen, ".");
	}
}

static void signinHelperPath(char *out, size_t outlen)
{
	if (g_NetHelperPath[0]) {
		snprintf(out, outlen, "%s", fsFullPath(g_NetHelperPath));
		return;
	}
	char dir[512];
	sysGetExecutablePath(dir, sizeof(dir));
#ifdef _WIN32
	snprintf(out, outlen, "%s\\fojo-helper.exe", dir);
#else
	snprintf(out, outlen, "%s/fojo-helper", dir);
#endif
}

s32 netSigninStart(void)
{
	if (netSigninBusy()) {
		return 1;
	}
	memset(&s_signin, 0, sizeof(s_signin));

#ifdef _WIN32
	signinFail("not from inside the game on Windows yet - run `fojo-helper login --code` yourself");
	return 0;
#else
	char helper[600], dir[560], logpath[600];
	const char *auth = netAuthUrl();
	u8 rnd[8];

	signinHelperPath(helper, sizeof(helper));
	if (access(helper, X_OK) != 0) {
		char why[170];
		snprintf(why, sizeof(why), "no fojo-helper beside the game (%.90s); set Net.Helper in pd.ini", helper);
		signinFail(why);
		return 0;
	}
	if (auth[0] && !signinUrlOk(auth)) {
		signinFail("Net.Auth is not an https address");
		return 0;
	}
	signinDataDir(dir, sizeof(dir));
	snprintf(s_statusPath, sizeof(s_statusPath), "%s/signin.json", dir);
	snprintf(logpath, sizeof(logpath), "%s/signin.log", dir);

	if (!netRandomBytes(rnd, sizeof(rnd))) {
		const u32 t = enet_time_get();
		memcpy(rnd, &t, sizeof(t));
	}
	for (s32 i = 0; i < 8; i++) {
		snprintf(s_run + i * 2, 3, "%02x", rnd[i]);
	}

	char *argv[16];
	s32 n = 0;
	argv[n++] = helper;
	argv[n++] = "--data-dir";
	argv[n++] = dir;
	argv[n++] = "login";
	argv[n++] = "--code";
	argv[n++] = "--status-file";
	argv[n++] = s_statusPath;
	argv[n++] = "--run";
	argv[n++] = s_run;
	if (auth[0]) {
		argv[n++] = "--auth";
		argv[n++] = (char *)auth;
	}
	argv[n] = NULL;

	// a private CA for a LAN stack reaches the helper the way it reads it
	if (g_NetCaBundle[0]) {
		setenv("FOJO_CA_BUNDLE", fsFullPath(g_NetCaBundle), 1);
	}

	// what the helper prints goes to a file beside the status, not our log:
	// it is for a person looking into a sign-in that went wrong
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 1, logpath, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	posix_spawn_file_actions_adddup2(&fa, 1, 2);
	pid_t pid = 0;
	const int rc = posix_spawn(&pid, helper, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	if (rc != 0) {
		char why[170];
		snprintf(why, sizeof(why), "could not start fojo-helper: %s", strerror(rc));
		signinFail(why);
		return 0;
	}
	static s32 hooked = 0;
	if (!hooked) {
		hooked = 1;
		atexit(netSigninShutdown); // no helper left behind when the game goes
	}
	s_pid = pid;
	s_signin.state = NETSIGNIN_STARTING;
	s_started = enet_time_get();
	s_lastPoll = 0;
	sysLogPrintf(LOG_NOTE, "NET: sign-in: started fojo-helper (pid %d)", (s32)pid);
	return 1;
#endif
}

#ifndef _WIN32
/** Has the child gone? Returns 1 and its exit code once, when it has. */
static s32 signinReap(s32 *code)
{
	if (s_pid <= 0) {
		return 0;
	}
	int st = 0;
	const pid_t r = waitpid(s_pid, &st, WNOHANG);
	if (r == 0) {
		return 0;
	}
	s_pid = 0;
	*code = (r > 0 && WIFEXITED(st)) ? WEXITSTATUS(st) : -1;
	return 1;
}
#endif

static void signinStop(void)
{
#ifndef _WIN32
	if (s_pid > 0) {
		kill(s_pid, SIGTERM);
		// it is ours to collect; it takes a moment to go
		for (s32 i = 0; i < 50; i++) {
			int st;
			if (waitpid(s_pid, &st, WNOHANG) != 0) {
				break;
			}
			usleep(2000);
		}
		s_pid = 0;
	}
#endif
}

void netSigninCancel(void)
{
	if (netSigninBusy()) {
		sysLogPrintf(LOG_NOTE, "NET: sign-in: cancelled");
	}
	signinStop();
	memset(&s_signin, 0, sizeof(s_signin));
}

void netSigninShutdown(void)
{
	signinStop();
}

/* ------------------------------------------------------------------------
 * The directory: the published list of servers (fojo-sock's discovered.json),
 * fetched by the helper into the file the browser already reads and watches
 * (net/netservers.h). pd still speaks no HTTP: it starts `fojo-helper servers`
 * and goes back to drawing; the file's own watch picks the new list up.
 * Where to ask is ours alone to say - Net.Directory, or the sign-in
 * service's host (Net.Auth, else the build's default) -
 * never something a server sent.
 * ---------------------------------------------------------------------- */

#define DIRECTORY_MIN_MS 5000u  // Refresh held down is not a helper per press
#define DIRECTORY_MAX_MS 45000u // the helper gives up on its own after 30 s

#ifndef _WIN32
static pid_t s_dirPid = 0;
static u32 s_dirStarted = 0;

static void directoryShutdown(void)
{
	if (s_dirPid > 0) {
		kill(s_dirPid, SIGTERM);
		waitpid(s_dirPid, NULL, 0);
		s_dirPid = 0;
	}
}

static void directoryTick(void)
{
	if (s_dirPid <= 0) {
		return;
	}
	int st = 0;
	const pid_t r = waitpid(s_dirPid, &st, WNOHANG);
	if (r == 0) {
		if ((enet_time_get() - s_dirStarted) > DIRECTORY_MAX_MS) {
			kill(s_dirPid, SIGTERM); // reaped on a later tick
		}
		return;
	}
	s_dirPid = 0;
	if (r > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) {
		return; // the file is rewritten; netServersPoll sees it
	}
	sysLogPrintf(LOG_WARNING, "NET: servers: the list could not be fetched (see servers.log beside the ticket); the last one stays");
}
#endif

s32 netDirectoryFetch(void)
{
#ifdef _WIN32
	return 0; // no helper launch from the game on Windows yet
#else
	const u32 now = enet_time_get();
	if (s_dirPid > 0 || (s_dirStarted && (now - s_dirStarted) < DIRECTORY_MIN_MS)) {
		return 1;
	}

	char url[320];
	if (g_NetDirectoryUrl[0]) {
		snprintf(url, sizeof(url), "%s", g_NetDirectoryUrl);
	} else if (netAuthUrl()[0]) {
		const char *auth = netAuthUrl();
		size_t n = strlen(auth);
		while (n > 0 && auth[n - 1] == '/') {
			n--;
		}
		snprintf(url, sizeof(url), "%.*s/fojo/discovered.json", (int)n, auth);
	} else {
		return 0; // nowhere named: the file stays whatever it is
	}
	if (!signinUrlOk(url)) {
		static s32 said = 0;
		if (!said) {
			said = 1;
			sysLogPrintf(LOG_WARNING, "NET: servers: Net.Directory / Net.Auth is not an https address; the list is not fetched");
		}
		return 0;
	}

	char helper[600], dir[560], logpath[600], out[FS_MAXPATH + 1];
	snprintf(out, sizeof(out), "%s", netServersPath());
	if (!out[0]) {
		return 0;
	}
	signinHelperPath(helper, sizeof(helper));
	if (access(helper, X_OK) != 0) {
		return 0; // no helper: a hand-kept file still works
	}
	signinDataDir(dir, sizeof(dir));
	snprintf(logpath, sizeof(logpath), "%s/servers.log", dir);

	char *argv[10];
	s32 n = 0;
	argv[n++] = helper;
	argv[n++] = "--data-dir";
	argv[n++] = dir;
	argv[n++] = "servers";
	argv[n++] = "--url";
	argv[n++] = url;
	argv[n++] = "--out";
	argv[n++] = out;
	argv[n] = NULL;

	if (g_NetCaBundle[0]) {
		setenv("FOJO_CA_BUNDLE", fsFullPath(g_NetCaBundle), 1);
	}

	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 1, logpath, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	posix_spawn_file_actions_adddup2(&fa, 1, 2);
	pid_t pid = 0;
	const int rc = posix_spawn(&pid, helper, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	if (rc != 0) {
		sysLogPrintf(LOG_WARNING, "NET: servers: could not start fojo-helper: %s", strerror(rc));
		return 0;
	}
	static s32 hooked = 0;
	if (!hooked) {
		hooked = 1;
		atexit(directoryShutdown);
	}
	s_dirPid = pid;
	s_dirStarted = now ? now : 1u;
	sysLogPrintf(LOG_NOTE, "NET: servers: asking %s (fojo-helper pid %d)", url, (s32)pid);
	return 1;
#endif
}

/** Lift the status file's `qr` (rows of 0/1 joined by '/') into the grid. */
static void signinReadQr(const char *rows)
{
	s32 size = 0;
	while (rows[size] && rows[size] != '/') {
		size++;
	}
	s_signin.qrsize = 0;
	if (size < 21 || size > 64) {
		return;
	}
	const char *p = rows;
	for (s32 y = 0; y < size; y++) {
		for (s32 x = 0; x < size; x++) {
			if (*p != '0' && *p != '1') {
				return;
			}
			s_signin.qr[y * size + x] = *p++ == '1';
		}
		if (y + 1 < size) {
			if (*p != '/') {
				return;
			}
			p++;
		}
	}
	if (*p == '\0') {
		s_signin.qrsize = size;
	}
}

static void signinReadStatus(void)
{
	static char buf[8192];
	static char qr[64 * 65 + 8];
	char state[16], run[24], note[170];

	FILE *f = fopen(s_statusPath, "rb");
	if (!f) {
		return;
	}
	const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';

	// a file from some earlier sign-in is not this one's
	if (netFlatJsonString(buf, "run", run, sizeof(run)) < 0 || strcmp(run, s_run) != 0) {
		return;
	}
	if (netFlatJsonString(buf, "state", state, sizeof(state)) <= 0) {
		return;
	}
	netFlatJsonString(buf, "note", note, sizeof(note));

	if (strcmp(state, "waiting") == 0) {
		if (s_signin.state != NETSIGNIN_WAITING) {
			struct netsignin fresh;
			memset(&fresh, 0, sizeof(fresh));
			netFlatJsonString(buf, "code", fresh.code, sizeof(fresh.code));
			netFlatJsonString(buf, "url", fresh.url, sizeof(fresh.url));
			netFlatJsonString(buf, "open", fresh.open, sizeof(fresh.open));
			fresh.expiresunix = netFlatJsonInt(buf, "expires_unix");
			if (!fresh.code[0] || !signinUrlOk(fresh.url) || (fresh.open[0] && !signinUrlOk(fresh.open))) {
				signinStop();
				signinFail("the helper named a sign-in address this game will not show");
				return;
			}
			fresh.state = NETSIGNIN_WAITING;
			s_signin = fresh;
			if (netFlatJsonString(buf, "qr", qr, sizeof(qr)) > 0) {
				signinReadQr(qr);
			}
			sysLogPrintf(LOG_NOTE, "NET: sign-in: enter %s at %s", s_signin.code, s_signin.url);
		}
	} else if (strcmp(state, "done") == 0) {
		memset(&s_signin, 0, sizeof(s_signin));
		s_signin.state = NETSIGNIN_DONE;
		snprintf(s_signin.note, sizeof(s_signin.note), "%s", note);
		sysLogPrintf(LOG_NOTE, "NET: sign-in: signed in as %s", note[0] ? note : "?");
		netVerifyRefreshTicket(); // the pass is there now
	} else if (strcmp(state, "failed") == 0) {
		signinFail(note[0] ? note : "the helper could not sign in");
	}
}

static void hostVerifyTick(void);

void netSigninTick(void)
{
	hostVerifyTick();
#ifndef _WIN32
	directoryTick(); // a list fetch in flight, if any
#endif
	if (!netSigninBusy()) {
		return;
	}
	const u32 now = enet_time_get();
	if (s_lastPoll && (now - s_lastPoll) < SIGNIN_POLL_MS) {
		return;
	}
	s_lastPoll = now ? now : 1u;

	signinReadStatus();

#ifndef _WIN32
	s32 code = 0;
	if (signinReap(&code) && netSigninBusy()) {
		// it left: one more look for its last word, then it is a failure
		signinReadStatus();
		if (netSigninBusy()) {
			char why[170];
			snprintf(why, sizeof(why), "fojo-helper stopped (exit %d) - see signin.log beside the ticket", code);
			signinFail(why);
		}
		return;
	}
#endif
	if (s_signin.state == NETSIGNIN_STARTING && (now - s_started) > SIGNIN_START_WAIT_MS) {
		signinStop();
		signinFail("fojo-helper did not answer - is the sign-in server reachable?");
	} else if (s_signin.state == NETSIGNIN_WAITING && netSigninSecondsLeft() == 0) {
		signinStop();
		signinFail("the code ran out before anyone signed in");
	}
}

/**
 * Sign out: the helper deletes the ticket, the pass and the device key in it
 * (`fojo-helper logout`). It is the helper's store, so the helper empties it;
 * pd waits for it (it touches two files) and reads the store again. Nothing
 * is told to any server: a pass somebody copied first is still good until it
 * runs out or its key is put on a revoked list.
 */
s32 netSigninSignOut(char *why, u32 whylen)
{
	if (why && whylen) {
		why[0] = '\0';
	}
#ifdef _WIN32
	snprintf(why, whylen, "not from inside the game on Windows yet - run `fojo-helper logout`");
	return 0;
#else
	char helper[600], dir[560];

	netSigninCancel();
	signinHelperPath(helper, sizeof(helper));
	if (access(helper, X_OK) != 0) {
		snprintf(why, whylen, "no fojo-helper to sign out with; set Net.Helper in pd.ini");
		return 0;
	}
	signinDataDir(dir, sizeof(dir));
	char *argv[] = { helper, "--data-dir", dir, "logout", NULL };
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_adddup2(&fa, 1, 2);
	pid_t pid = 0;
	const int rc = posix_spawn(&pid, helper, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	if (rc != 0) {
		snprintf(why, whylen, "could not start fojo-helper: %s", strerror(rc));
		return 0;
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	netVerifyRefreshTicket();
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		snprintf(why, whylen, "fojo-helper logout did not finish");
		return 0;
	}
	sysLogPrintf(LOG_NOTE, "NET: sign-in: signed out");
	return 1;
#endif
}

s32 netSigninOpenBrowser(void)
{
	const char *url = s_signin.open[0] ? s_signin.open : s_signin.url;
	if (s_signin.state != NETSIGNIN_WAITING || !url[0] || !signinUrlOk(url)) {
		return 0;
	}
	return SDL_OpenURL(url) == 0;
}

/**
 * `signin` | `signin browser` | `signin cancel`
 * Bare: start a sign-in if none is going, and say where it stands.
 */
void netConSignin(const char *arg)
{
	// a remote player's line never starts a program or a browser on this
	// machine, whatever the verb table lets through
	const struct netconorigin *from = netConOrigin();
	if (from && from->kind == NETCON_CLIENT) {
		netConPrintf("signin: only on your own machine");
		return;
	}
	if (strcmp(arg, "cancel") == 0) {
		const s32 was = netSigninBusy();
		netSigninCancel();
		netConPrintf(was ? "signin: cancelled" : "signin: nothing to cancel");
		return;
	}
	if (strcmp(arg, "browser") == 0) {
		netConPrintf(netSigninOpenBrowser() ? "signin: opened %s" : "signin: no address to open yet%s",
				s_signin.state == NETSIGNIN_WAITING ? s_signin.url : "");
		return;
	}
	const s32 statusonly = strcmp(arg, "status") == 0;
	if (*arg && !statusonly) {
		netConPrintf("signin: `signin`, `signin status`, `signin browser` or `signin cancel`");
		return;
	}
	if (!statusonly && !netSigninBusy() && !netSigninStart()) {
		netConPrintf("signin: failed - %s", s_signin.note);
		return;
	}
	switch (s_signin.state) {
		case NETSIGNIN_STARTING:
			netConPrintf("signin: starting - ask again in a moment (`signin status`)");
			break;
		case NETSIGNIN_WAITING:
			netConPrintf("signin: on any browser open %s and enter %s (%d s left)", s_signin.url, s_signin.code, netSigninSecondsLeft());
			break;
		case NETSIGNIN_DONE:
			netConPrintf("signin: signed in as %s", s_signin.note[0] ? s_signin.note : "?");
			break;
		case NETSIGNIN_FAILED:
			netConPrintf("signin: failed - %s", s_signin.note);
			break;
		default:
			netConPrintf("signin: nothing going - %s", netVerifyHaveTicket() ? "there is a ticket or a pass here" : "no ticket or pass here");
			break;
	}
}

/* ------------------------------------------------------------------------
 * A listen host's sign-in check (net/netsignin.h, NETHOSTVERIFY_*): the
 * helper answers the intercom's `join` events the way the sidecar does on a
 * dedicated box. Every argument is pd's own: the helper, the data folder,
 * api.json's path and the sign-in service (netAuthUrl) - nothing from the
 * network.
 * ---------------------------------------------------------------------- */

#define HOSTVERIFY_SUB_WAIT_MS 15000u // started, never subscribed: it is not working

static s32 s_hvState = NETHOSTVERIFY_OFF;
static char s_hvNote[170];
static u32 s_hvStarted = 0;
#ifndef _WIN32
static pid_t s_hvPid = 0;
#endif

static void hostVerifyFail(const char *why)
{
	s_hvState = NETHOSTVERIFY_FAILED;
	snprintf(s_hvNote, sizeof(s_hvNote), "%s", why);
	sysLogPrintf(LOG_WARNING, "NET: verify: %s", why);
}

s32 netHostVerifyState(const char **note)
{
	if (note) {
		*note = s_hvNote;
	}
	return s_hvState;
}

void netHostVerifyStop(void)
{
#ifndef _WIN32
	if (s_hvPid > 0) {
		kill(s_hvPid, SIGTERM);
		waitpid(s_hvPid, NULL, 0);
		s_hvPid = 0;
	}
#endif
	s_hvState = NETHOSTVERIFY_OFF;
	s_hvNote[0] = '\0';
}

s32 netHostVerifyStart(void)
{
	netHostVerifyStop();
	s_hvStarted = enet_time_get();
	if (!netApiEnsureOpen()) {
		hostVerifyFail("the intercom could not open, so nobody can check passes - joins will be turned away");
		return 0;
	}
#ifdef _WIN32
	hostVerifyFail("not from inside the game on Windows yet - run `fojo-helper verify` yourself");
	return 0;
#else
	char helper[600], dir[560], logpath[600], api[FS_MAXPATH + 1];
	const char *auth = netAuthUrl();

	signinHelperPath(helper, sizeof(helper));
	if (access(helper, X_OK) != 0) {
		char why[170];
		snprintf(why, sizeof(why), "no fojo-helper beside the game (%.80s) - joins will be turned away", helper);
		hostVerifyFail(why);
		return 0;
	}
	if (auth[0] && !signinUrlOk(auth)) {
		hostVerifyFail("Net.Auth is not an https address - joins will be turned away");
		return 0;
	}
	signinDataDir(dir, sizeof(dir));
	snprintf(logpath, sizeof(logpath), "%s/verify.log", dir);
	snprintf(api, sizeof(api), "%s", netApiInfoPath());

	char *argv[12];
	s32 n = 0;
	argv[n++] = helper;
	argv[n++] = "--data-dir";
	argv[n++] = dir;
	argv[n++] = "verify";
	argv[n++] = "--api";
	argv[n++] = api;
	if (auth[0]) {
		argv[n++] = "--auth";
		argv[n++] = (char *)auth;
	}
	argv[n] = NULL;

	if (g_NetCaBundle[0]) {
		setenv("FOJO_CA_BUNDLE", fsFullPath(g_NetCaBundle), 1);
	}

	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 1, logpath, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	posix_spawn_file_actions_adddup2(&fa, 1, 2);
	pid_t pid = 0;
	const int rc = posix_spawn(&pid, helper, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	if (rc != 0) {
		char why[170];
		snprintf(why, sizeof(why), "could not start fojo-helper: %s - joins will be turned away", strerror(rc));
		hostVerifyFail(why);
		return 0;
	}
	static s32 hooked = 0;
	if (!hooked) {
		hooked = 1;
		atexit(netHostVerifyStop); // no helper left behind when the game goes
	}
	s_hvPid = pid;
	s_hvState = NETHOSTVERIFY_STARTING;
	sysLogPrintf(LOG_NOTE, "NET: verify: started fojo-helper verify (pid %d)", (s32)pid);
	return 1;
#endif
}

static void hostVerifyTick(void)
{
#ifndef _WIN32
	if (s_hvPid <= 0) {
		return;
	}
	int st = 0;
	const pid_t r = waitpid(s_hvPid, &st, WNOHANG);
	if (r != 0) {
		char why[170];
		s_hvPid = 0;
		if (r > 0 && WIFEXITED(st)) {
			snprintf(why, sizeof(why), "fojo-helper stopped (exit %d) - see verify.log beside the ticket; joins will be turned away", WEXITSTATUS(st));
		} else {
			snprintf(why, sizeof(why), "fojo-helper stopped - see verify.log beside the ticket; joins will be turned away");
		}
		hostVerifyFail(why);
		return;
	}
	if (netApiSubscribed()) {
		if (s_hvState != NETHOSTVERIFY_ON) {
			sysLogPrintf(LOG_NOTE, "NET: verify: fojo-helper is listening for joins");
		}
		s_hvState = NETHOSTVERIFY_ON;
		s_hvNote[0] = '\0';
	} else if (s_hvState == NETHOSTVERIFY_ON
			|| (enet_time_get() - s_hvStarted) > HOSTVERIFY_SUB_WAIT_MS) {
		// running but not listening: say so, and keep it - it may come back
		s_hvState = NETHOSTVERIFY_STARTING;
		snprintf(s_hvNote, sizeof(s_hvNote), "fojo-helper isn't answering - joins will be turned away until it does");
	}
#endif
}
