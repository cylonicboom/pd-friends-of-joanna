// fojo-servers: the server browser, outside the game.
//
// The same list file the game reads (servers.json, fojo-sock's shape), the
// same question asked of every server in it (kai's PDQM summary query), the
// same reply codec and the same filters - netservers.c and netbrowseinfo.c
// are the game's own files, built here the way their tests build them. No
// pd, no ROM, no HTTP: what fetches the list is fojo-helper, as in the game.
//
//   fojo-servers [options]                 the window
//   fojo-servers --list [--json] [options] no window: ask every server once,
//                                          print what answered, leave
//
//   --file F      the list. default: $FOJO_SERVERS, else ./servers.json. the
//                 window re-reads it when it changes on disk.
//   --pd P        the game, for the Join button (`pd --log --connect host:port`,
//                 started from this program's working folder, as you would
//                 start it by hand). default: the pd.* beside fojo-servers,
//                 which is where `pdt build-port` puts both.
//   --player N    the profile Join starts the game with (its --player N)
//   --reality N   the Reality Join starts the game with (its --reality N)
//                 the window offers both from `pd --list-saves`, asked once
//                 at start, and keeps the last picks in fojo-servers.picks
//                 beside the list. neither set: the game's own defaults.
//                 who the game is signed in as is shown too: the handle in
//                 the helper's pass.json (the ini's Net.PassFile, else beside
//                 Net.TicketFile, else beside the ini), read as the game reads
//                 it - shown, never checked.
//   --ini I       a pd.ini to take Net.Helper, Net.Auth and Net.Directory
//                 from, as the game does. default: pd.ini beside the list.
//   --helper H    fojo-helper (else the ini's Net.Helper)
//   --directory U where the list comes from (else Net.Directory, else
//                 <Net.Auth>/fojo/discovered.json). https only.
//   --no-fetch    read the list as it is on disk
//   --wait S      --list: how long to wait for answers (default 3 s)
//
// with a helper and a directory known, the list is fetched first (and again
// on Refresh): `fojo-helper servers --url U --out F`, as the game runs it.
// --list --json prints one object (schema "fojo-servers/1"); exit 1 when no
// list could be read.
//
// IPv4 only for now; not on Windows yet (sockets, and starting the game).

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cerrno>
#include <csignal>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <spawn.h>
#include <unistd.h>
#include <dirent.h>
#include <climits>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

extern char **environ;

#include <SDL.h>
#include <SDL_opengl.h>

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_opengl3.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef int64_t s64;
#define NETBROWSE_TEST
#define NETSERVERS_TEST
extern "C" {
#include "net/netbrowse.h"
#include "net/netservers.h"
}

// kai's query, as net.h and netmsg.h have it
static const u8 kQueryMagic[5] = { 'P', 'D', 'Q', 'M', 0x01 };
#define QUERYTYPE_SUMMARY 0
#define QF_INPROGRESS (1 << 0)
#define QF_PASSWORD   (1 << 1)
#define QF_DEDICATED  (1 << 2)

// the window asks every 3 s and calls a server silent after 3 unanswered;
// --list asks every second until --wait runs out and calls silent what never answered
static double g_askevery = 3.0;
static int g_silentafter = 3;

// NET_PROTOCOL_VER of the game this was built beside (CMakeLists reads it
// from net.h); 0 when unknown, and then no version is judged
#ifndef FOJO_PROTO
#define FOJO_PROTO 0
#endif

struct Server {
	netlistentry e{};
	netbrowserow row{};
	char ownname[64] = "";  // what the server calls itself, once it has said
	sockaddr_in addr{};
	bool resolved = false;
	bool noaddr = false;    // the name did not resolve
	double asked = 0;       // when the last question went out
	bool waiting = false;   // no answer to it yet
	int unanswered = 0;
};

static std::vector<Server> g_servers;
static std::mutex g_mu;            // g_servers' addresses, set by the resolver
static std::atomic<int> g_gen{0};  // bumped on every reload: a late resolver is ignored
static std::string g_path;
static std::string g_pd;
static char g_error[200] = "";
static time_t g_mtime = 0;
static off_t g_size = 0;
static int g_skipped = 0;
static int g_sock = -1;
static netbrowsefilter g_filter{};
static int g_stalehours = NETBROWSE_STALE_HOURS;
static int g_selected = -1;
static bool g_refresh = false; // Refresh was pressed: done after the frame, outside the lock

static double now()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

// ---- the directory: fojo-helper fetches the list, as in the game ----------

static std::string g_ini, g_helper, g_dirurl;
static bool g_nofetch = false;
static pid_t g_fetchpid = -1;
static int g_fetchfd = -1;
static std::string g_fetchout;      // what the helper said, tail kept
static char g_fetchmsg[300] = "";   // the last fetch, for the status line
static double g_fetchstarted = 0;

// ---- who is signed in: the helper's pass.json, as the game's menus read it --

static std::string g_passpath;
static std::string g_handle;     // "" = nobody
static char g_whomsg[160] = "";  // why nobody, when there is a file
static time_t g_passmtime = -1;

// "name": "value" or "name": 123 in flat JSON; the name as a value is skipped
static bool flatValue(const std::string &text, const char *name, std::string &out)
{
	const std::string key = std::string("\"") + name + "\"";
	size_t at = 0;
	while ((at = text.find(key, at)) != std::string::npos) {
		size_t p = at + key.size();
		while (p < text.size() && isspace((unsigned char)text[p])) p++;
		if (p >= text.size() || text[p] != ':') {
			at += key.size();
			continue;
		}
		p++;
		while (p < text.size() && isspace((unsigned char)text[p])) p++;
		out.clear();
		if (p < text.size() && text[p] == '"') {
			for (p++; p < text.size() && text[p] != '"'; p++) {
				if (text[p] == '\\' && p + 1 < text.size()) p++;
				out += text[p];
			}
		} else {
			while (p < text.size() && (isdigit((unsigned char)text[p]) || text[p] == '-')) out += text[p++];
		}
		return true;
	}
	return false;
}

static void readPass()
{
	struct stat st;
	if (g_passpath.empty() || stat(g_passpath.c_str(), &st) != 0) {
		g_passmtime = 0;
		g_handle.clear();
		g_whomsg[0] = '\0';
		return;
	}
	if (st.st_mtime == g_passmtime) {
		return;
	}
	g_passmtime = st.st_mtime;
	g_handle.clear();
	g_whomsg[0] = '\0';
	FILE *f = fopen(g_passpath.c_str(), "rb");
	if (!f) {
		snprintf(g_whomsg, sizeof(g_whomsg), "cannot read the sign-in file");
		return;
	}
	std::string text(8192, '\0');
	text.resize(fread(&text[0], 1, text.size(), f));
	fclose(f);
	std::string handle, exp;
	const bool hashandle = flatValue(text, "handle", handle);
	const bool hasexp = flatValue(text, "exp_unix", exp);
	std::fill(text.begin(), text.end(), '\0'); // the device key was in there
	if (hasexp && atoll(exp.c_str()) > 0 && (long long)time(nullptr) >= atoll(exp.c_str())) {
		snprintf(g_whomsg, sizeof(g_whomsg), "the sign-in ran out");
		return;
	}
	if (!hashandle || handle.empty()) {
		snprintf(g_whomsg, sizeof(g_whomsg), "signed in (the sign-in file does not say as whom)");
		return;
	}
	for (char &c : handle) {
		if ((unsigned char)c < 0x20) c = '?';
	}
	g_handle = handle.substr(0, 80);
}

static std::string whoLine()
{
	if (!g_handle.empty()) return "signed in as " + g_handle;
	if (!strncmp(g_whomsg, "signed in", 9)) return g_whomsg;
	return g_whomsg[0] ? std::string("not signed in: ") + g_whomsg : std::string("not signed in");
}

// Helper, Auth and Directory from a pd.ini's [Net] section
static void readIni()
{
	FILE *f = fopen(g_ini.c_str(), "r");
	if (!f) {
		return;
	}
	char line[1024];
	bool net = false;
	std::string helper, auth, dir, ticketfile, passfile;
	while (fgets(line, sizeof(line), f)) {
		std::string l = line;
		while (!l.empty() && (l.back() == '\n' || l.back() == '\r' || l.back() == ' ' || l.back() == '\t')) l.pop_back();
		size_t b = l.find_first_not_of(" \t");
		if (b == std::string::npos) continue;
		l = l.substr(b);
		if (l[0] == '[') {
			net = l == "[Net]";
			continue;
		}
		if (!net || l[0] == ';' || l[0] == '#') continue;
		const size_t eq = l.find('=');
		if (eq == std::string::npos) continue;
		std::string k = l.substr(0, eq), v = l.substr(eq + 1);
		while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
		b = v.find_first_not_of(" \t");
		v = b == std::string::npos ? "" : v.substr(b);
		if (k == "Helper") helper = v;
		else if (k == "Auth") auth = v;
		else if (k == "Directory") dir = v;
		else if (k == "TicketFile") ticketfile = v;
		else if (k == "PassFile") passfile = v;
	}
	fclose(f);
	// pass.json: Net.PassFile, else beside Net.TicketFile, else beside the ini
	// ($S, the game's save folder, is taken to be the ini's own folder)
	{
		const size_t islash = g_ini.rfind('/');
		const std::string inidir = islash == std::string::npos ? std::string(".") : g_ini.substr(0, islash);
		auto expand = [&](std::string v) {
			if (v.rfind("$S", 0) == 0) v = inidir + v.substr(2);
			return v;
		};
		if (!passfile.empty()) {
			g_passpath = expand(passfile);
		} else if (!ticketfile.empty()) {
			const std::string t = expand(ticketfile);
			const size_t ts = t.rfind('/');
			g_passpath = (ts == std::string::npos ? std::string() : t.substr(0, ts + 1)) + "pass.json";
		} else {
			g_passpath = inidir + "/pass.json";
		}
	}
	if (g_helper.empty()) g_helper = helper;
	if (g_dirurl.empty()) {
		while (!auth.empty() && auth.back() == '/') auth.pop_back();
		g_dirurl = !dir.empty() ? dir : !auth.empty() ? auth + "/fojo/discovered.json" : "";
	}
}

static bool fetchKnown()
{
	return !g_nofetch && !g_helper.empty() && g_dirurl.rfind("https://", 0) == 0;
}

static void startFetch()
{
	if (!fetchKnown() || g_fetchpid > 0) {
		return;
	}
	int fds[2];
	if (pipe(fds) != 0) {
		snprintf(g_fetchmsg, sizeof(g_fetchmsg), "directory: no pipe (%s)", strerror(errno));
		return;
	}
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
	posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
	posix_spawn_file_actions_addclose(&fa, fds[0]);
	char *argv[] = { (char *)g_helper.c_str(), (char *)"servers", (char *)"--url", (char *)g_dirurl.c_str(),
		(char *)"--out", (char *)g_path.c_str(), nullptr };
	pid_t pid = -1;
	const int rc = posix_spawn(&pid, g_helper.c_str(), &fa, nullptr, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	close(fds[1]);
	if (rc != 0) {
		close(fds[0]);
		snprintf(g_fetchmsg, sizeof(g_fetchmsg), "directory: cannot start %s (%s)", g_helper.c_str(), strerror(rc));
		return;
	}
	fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL, 0) | O_NONBLOCK);
	g_fetchpid = pid;
	g_fetchfd = fds[0];
	g_fetchout.clear();
	g_fetchstarted = now();
	snprintf(g_fetchmsg, sizeof(g_fetchmsg), "directory: fetching %s", g_dirurl.c_str());
}

// 1 when a fetch just ended (the list file may have changed)
static int pollFetch()
{
	if (g_fetchpid <= 0) {
		return 0;
	}
	char buf[512];
	ssize_t r;
	while ((r = read(g_fetchfd, buf, sizeof(buf))) > 0) {
		g_fetchout.append(buf, (size_t)r);
		if (g_fetchout.size() > 4000) g_fetchout.erase(0, g_fetchout.size() - 4000);
	}
	int status = 0;
	const pid_t w = waitpid(g_fetchpid, &status, WNOHANG);
	if (w == 0) {
		if (now() - g_fetchstarted > 30) {
			kill(g_fetchpid, SIGTERM);
		}
		return 0;
	}
	while (read(g_fetchfd, buf, sizeof(buf)) > 0) {}
	close(g_fetchfd);
	g_fetchfd = -1;
	g_fetchpid = -1;
	if (w > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
		char when[16];
		const time_t t = time(nullptr);
		strftime(when, sizeof(when), "%H:%M:%S", localtime(&t));
		snprintf(g_fetchmsg, sizeof(g_fetchmsg), "directory: fetched at %s", when);
	} else {
		// the helper's last line says why
		std::string o = g_fetchout;
		while (!o.empty() && (o.back() == '\n' || o.back() == ' ')) o.pop_back();
		const size_t nl = o.rfind('\n');
		if (nl != std::string::npos) o = o.substr(nl + 1);
		snprintf(g_fetchmsg, sizeof(g_fetchmsg), "directory: fetch failed%s%s", o.empty() ? "" : ": ", o.c_str());
	}
	return 1;
}

// the checksum on a query reply (net.c)
static u16 queryCrc(const u8 *data, u32 len)
{
	u16 crc = 0xFFFF;
	for (u32 i = 0; i < len; ++i) {
		u16 x = crc >> 8 ^ data[i];
		x ^= x >> 4;
		crc += (crc << 8) ^ (x << 12) ^ (x << 5) ^ x;
	}
	return crc;
}

// names resolve off the frame: a dead resolver must not freeze the window
static void resolveAll(int gen, std::vector<std::pair<std::string, u16>> hosts)
{
	for (size_t i = 0; i < hosts.size(); i++) {
		addrinfo hints{}, *res = nullptr;
		hints.ai_family = AF_INET;
		hints.ai_socktype = SOCK_DGRAM;
		const int rc = getaddrinfo(hosts[i].first.c_str(), nullptr, &hints, &res);
		std::lock_guard<std::mutex> lock(g_mu);
		if (gen != g_gen.load()) {
			if (res) freeaddrinfo(res);
			return;
		}
		if (i < g_servers.size()) {
			Server &s = g_servers[i];
			if (rc == 0 && res) {
				s.addr = *(sockaddr_in *)res->ai_addr;
				s.addr.sin_port = htons(hosts[i].second);
				s.resolved = true;
			} else {
				s.noaddr = true;
			}
		}
		if (res) freeaddrinfo(res);
	}
}

static void loadFile()
{
	static char buf[NET_SERVERS_FILE_MAX + 1];
	static netlistentry fresh[NET_SERVERS_MAX];
	struct stat st;

	g_error[0] = '\0';
	if (stat(g_path.c_str(), &st) != 0) {
		g_mtime = 0;
		g_size = 0;
		snprintf(g_error, sizeof(g_error), "no file at %s", g_path.c_str());
		return;
	}
	g_mtime = st.st_mtime;
	g_size = st.st_size;
	FILE *f = fopen(g_path.c_str(), "rb");
	if (!f) {
		snprintf(g_error, sizeof(g_error), "cannot read %s", g_path.c_str());
		return;
	}
	const size_t n = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	if (n > NET_SERVERS_FILE_MAX) {
		snprintf(g_error, sizeof(g_error), "larger than %d KB, not read", NET_SERVERS_FILE_MAX / 1024);
		return;
	}
	buf[n] = '\0';
	s32 skipped = 0;
	char err[160] = "";
	const s32 count = netServersParse(buf, fresh, NET_SERVERS_MAX, &skipped, err, sizeof(err));
	if (count < 0) {
		// a file that stops parsing keeps the last good list, as in the game
		snprintf(g_error, sizeof(g_error), "%s", err);
		return;
	}
	g_skipped = skipped;

	std::vector<std::pair<std::string, u16>> hosts;
	{
		std::lock_guard<std::mutex> lock(g_mu);
		std::vector<Server> old;
		old.swap(g_servers);
		for (s32 i = 0; i < count; i++) {
			Server s;
			s.e = fresh[i];
			// a row whose address is still listed keeps what it had heard
			for (const Server &o : old) {
				if (!strcmp(o.e.host, s.e.host) && o.e.port == s.e.port) {
					s.row = o.row;
					memcpy(s.ownname, o.ownname, sizeof(s.ownname));
					s.addr = o.addr;
					s.resolved = o.resolved;
					s.unanswered = o.unanswered;
					break;
				}
			}
			netServersAddr(&s.e, s.row.addr, sizeof(s.row.addr));
			snprintf(s.row.listcaptain, sizeof(s.row.listcaptain), "%.63s", s.e.captain);
			snprintf(s.row.updated, sizeof(s.row.updated), "%s", s.e.updated);
			snprintf(s.row.game, sizeof(s.row.game), "%s", s.e.game);
			snprintf(s.row.client, sizeof(s.row.client), "%s", s.e.client);
			s.row.foreign = (u8)netBrowseIsForeign(s.e.game, s.e.client);
			if (s.row.state != NETBROWSE_UP) {
				s.row.proto = s.e.proto;
			}
			hosts.emplace_back(s.e.host, s.e.port);
			g_servers.push_back(s);
		}
		g_selected = -1;
	}
	std::thread(resolveAll, ++g_gen, std::move(hosts)).detach();
}

static void pollFile()
{
	static double last = 0;
	const double t = now();
	if (t - last < 1.0) {
		return;
	}
	last = t;
	struct stat st;
	const bool there = stat(g_path.c_str(), &st) == 0;
	if ((there && (st.st_mtime != g_mtime || st.st_size != g_size)) || (!there && g_mtime)) {
		loadFile();
	}
}

static void askAgain()
{
	std::lock_guard<std::mutex> lock(g_mu);
	for (Server &s : g_servers) {
		s.asked = 0;
		s.waiting = false;
		s.unanswered = 0;
		if (s.row.state == NETBROWSE_SILENT) {
			s.row.state = NETBROWSE_ASKING;
		}
	}
}

// u16 length (the NUL counted), then the bytes
static const char *readStr(const u8 *d, u32 end, u32 *at)
{
	if (*at + 2 > end) {
		return nullptr;
	}
	const u32 len = (u32)(d[*at] | (d[*at + 1] << 8));
	*at += 2;
	if (len == 0) {
		return "";
	}
	if (*at + len > end || d[*at + len - 1] != '\0') {
		return nullptr;
	}
	const char *s = (const char *)d + *at;
	*at += len;
	return s;
}

static void parseReply(const u8 *d, s32 len, const sockaddr_in &from)
{
	if (len < 9 || memcmp(d, kQueryMagic, sizeof(kQueryMagic)) != 0) {
		return;
	}
	const u32 size = (u32)(d[5] | (d[6] << 8));
	if (size < 9 || (s32)size > len) {
		return;
	}
	if (queryCrc(d, size - 2) != (u16)(d[size - 2] | (d[size - 1] << 8))) {
		return;
	}
	const u32 end = size - 2;
	u32 at = 7;
	if (at + 10 > end) {
		return;
	}
	const u32 proto = (u32)d[at] | ((u32)d[at + 1] << 8) | ((u32)d[at + 2] << 16) | ((u32)d[at + 3] << 24);
	at += 4;
	const u8 flags = d[at++];
	const u8 nc = d[at++];
	const u8 mc = d[at++];
	const u8 ns = d[at++];
	at += 2; // kai's stage and scenario numbers: a fojo server names the stage in its block
	const char *name = readStr(d, end, &at);
	const char *rom = readStr(d, end, &at);
	const char *mod = readStr(d, end, &at);
	if (!name || !rom || !mod) {
		return;
	}
	netbrowseinfo info{};
	const s32 infolen = netBrowseInfoRead(d + at, (s32)(end - at), &info);

	std::lock_guard<std::mutex> lock(g_mu);
	for (Server &s : g_servers) {
		if (!s.resolved || s.addr.sin_addr.s_addr != from.sin_addr.s_addr || s.addr.sin_port != from.sin_port) {
			continue;
		}
		const double rtt = now() - s.asked;
		s.row.state = NETBROWSE_UP;
		s.row.ping = (u16)(rtt > 0 && rtt < 60 ? rtt * 1000.0 : 0);
		s.row.proto = proto;
		s.row.qflags = flags;
		s.row.players = nc;
		s.row.maxplayers = mc;
		s.row.sims = ns;
		s.row.hasinfo = infolen > 0;
		if (infolen > 0) {
			s.row.info = info;
		}
		snprintf(s.ownname, sizeof(s.ownname), "%s", name);
		s.waiting = false;
		s.unanswered = 0;
	}
}

static void pump()
{
	const double t = now();
	const s64 wall = (s64)time(nullptr);
	{
		std::lock_guard<std::mutex> lock(g_mu);
		for (Server &s : g_servers) {
			s.row.stale = (u8)netBrowseIsStale(s.row.updated, wall, g_stalehours);
			if (s.noaddr && s.row.state == NETBROWSE_ASKING) {
				s.row.state = NETBROWSE_SILENT;
			}
			if (!s.resolved || s.row.foreign || (s.asked && t - s.asked < g_askevery)) {
				continue; // another game's server speaks another query: not asked
			}
			if (s.waiting && ++s.unanswered >= g_silentafter) {
				s.row.state = NETBROWSE_SILENT;
			}
			u8 pkt[6];
			memcpy(pkt, kQueryMagic, sizeof(kQueryMagic));
			pkt[5] = QUERYTYPE_SUMMARY;
			sendto(g_sock, pkt, sizeof(pkt), 0, (const sockaddr *)&s.addr, sizeof(s.addr));
			s.asked = t;
			s.waiting = true;
		}
	}
	for (;;) {
		u8 rx[2048];
		sockaddr_in from{};
		socklen_t fl = sizeof(from);
		const ssize_t r = recvfrom(g_sock, rx, sizeof(rx), 0, (sockaddr *)&from, &fl);
		if (r <= 0) {
			break;
		}
		parseReply(rx, (s32)r, from);
	}
}

// "STAGE_AIRFORCEONE" is what crosses machines; this tool has no stage table
static std::string stageLabel(const char *row)
{
	std::string s = row;
	if (s.rfind("STAGE_", 0) == 0) {
		s = s.substr(6);
	}
	bool up = true;
	for (char &c : s) {
		if (c == '_') {
			c = ' ';
			up = true;
		} else {
			c = up ? c : (char)tolower((unsigned char)c);
			up = false;
		}
	}
	return s;
}

static const char *modeName(u8 mode)
{
	return mode == NETBROWSE_MODE_TEAM ? "Team Missions" : mode == NETBROWSE_MODE_COMBAT ? "Combat Simulator" : "?";
}

static const char *diffName(u8 d)
{
	static const char *names[] = { "Agent", "Special Agent", "Perfect Agent", "Perfect Dark" };
	return d < 4 ? names[d] : "?";
}

static std::string playing(const netbrowserow &r)
{
	if (r.state != NETBROWSE_UP) {
		return r.state == NETBROWSE_SILENT ? "not answering" : "asking...";
	}
	if (!r.hasinfo) {
		return (r.qflags & QF_INPROGRESS) ? "in a match" : "in the lobby";
	}
	std::string s = stageLabel(r.info.stage);
	if (r.info.mode == NETBROWSE_MODE_TEAM) {
		s += std::string(" (") + diffName(r.info.difficulty) + ")";
	}
	s += (r.info.flags & NETBROWSE_F_INHUB) ? " - in the lobby" : (r.info.mode == NETBROWSE_MODE_TEAM ? " - in a mission" : " - in a match");
	return s;
}

static std::string seats(const netbrowserow &r)
{
	char buf[48] = "-";
	if (r.state != NETBROWSE_UP) {
		return buf;
	}
	if (r.hasinfo && r.info.mode == NETBROWSE_MODE_TEAM) {
		int taken = 0, buddies = 0;
		for (int i = 0; i < r.info.numseats; i++) {
			taken += r.info.seattaken[i] == NETBROWSE_SEAT_TAKEN;
			buddies += r.info.seattaken[i] == NETBROWSE_SEAT_BUDDY;
		}
		if (buddies) {
			snprintf(buf, sizeof(buf), "%d/%d +%d buddy", taken, (int)r.info.numseats, buddies);
		} else {
			snprintf(buf, sizeof(buf), "%d/%d", taken, (int)r.info.numseats);
		}
	} else {
		snprintf(buf, sizeof(buf), "%d/%d", (int)r.players, (int)r.maxplayers);
	}
	return buf;
}

static std::string notes(const netbrowserow &r)
{
	std::string s;
	auto add = [&](const char *t) {
		if (!s.empty()) s += ", ";
		s += t;
	};
	if (r.foreign) {
		add((std::string(r.game[0] ? r.game : "?") + " / " + (r.client[0] ? r.client : "?")).c_str());
	}
	if (r.hasinfo && (r.info.flags & NETBROWSE_F_SIGNIN)) add("sign-in");
	if (r.hasinfo && (r.info.flags & NETBROWSE_F_CAPTAINS)) add("captains");
	if (r.qflags & QF_PASSWORD) add("password");
	if (r.stale) add("stale");
	if (FOJO_PROTO && r.state == NETBROWSE_UP && !r.foreign && r.proto != (u32)FOJO_PROTO) {
		char v[64];
		snprintf(v, sizeof(v), "version %u, this build %d", r.proto, FOJO_PROTO);
		add(v);
	}
	return s;
}

// ---- --list: the same rows, printed -----------------------------------------

static const char *stateName(const Server &s)
{
	if (s.row.foreign) return "other-port";
	if (s.noaddr) return "unresolved";
	return s.row.state == NETBROWSE_UP ? "up" : s.row.state == NETBROWSE_SILENT ? "silent" : "asking";
}

static std::string js(const char *in)
{
	std::string o = "\"";
	for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
		switch (*p) {
		case '"': o += "\\\""; break;
		case '\\': o += "\\\\"; break;
		case '\n': o += "\\n"; break;
		case '\t': o += "\\t"; break;
		default:
			if (*p < 0x20) {
				char b[8];
				snprintf(b, sizeof(b), "\\u%04x", *p);
				o += b;
			} else {
				o += (char)*p;
			}
		}
	}
	return o + "\"";
}

static std::string hex(const u8 *b, size_t n)
{
	static const char d[] = "0123456789abcdef";
	std::string s;
	for (size_t i = 0; i < n; i++) {
		s += d[b[i] >> 4];
		s += d[b[i] & 15];
	}
	return s;
}

static void printJson(FILE *out)
{
	fprintf(out, "{\n  \"schema\": \"fojo-servers/1\",\n  \"file\": %s,\n  \"error\": %s,\n  \"directory\": %s,\n  \"fetch\": %s,\n  \"protocol\": %d,\n  \"pd\": %s,\n  \"signed_in_as\": %s,\n  \"servers\": [",
			js(g_path.c_str()).c_str(), g_error[0] ? js(g_error).c_str() : "null",
			g_dirurl.empty() ? "null" : js(g_dirurl.c_str()).c_str(), g_fetchmsg[0] ? js(g_fetchmsg).c_str() : "null", FOJO_PROTO,
			g_pd.empty() ? "null" : js(g_pd.c_str()).c_str(),
			g_handle.empty() ? "null" : js(g_handle.c_str()).c_str());
	for (size_t i = 0; i < g_servers.size(); i++) {
		const Server &s = g_servers[i];
		const netbrowserow &r = s.row;
		const bool up = r.state == NETBROWSE_UP;
		fprintf(out, "%s\n    {\"name\": %s, \"own_name\": %s, \"address\": %s, \"host\": %s, \"port\": %u, \"state\": %s,",
				i ? "," : "", js(s.e.name).c_str(), s.ownname[0] ? js(s.ownname).c_str() : "null", js(r.addr).c_str(),
				js(s.e.host).c_str(), (unsigned)s.e.port, js(stateName(s)).c_str());
		fprintf(out, " \"shown\": %s, \"game\": %s, \"client\": %s, \"updated_at\": %s, \"stale\": %s,",
				netBrowseRowShown(&r, &g_filter) ? "true" : "false", js(r.game[0] ? r.game : "pd").c_str(),
				js(r.client[0] ? r.client : "fojo").c_str(), r.updated[0] ? js(r.updated).c_str() : "null", r.stale ? "true" : "false");
		if (!up) {
			fprintf(out, " \"proto\": %s}", r.proto ? std::to_string(r.proto).c_str() : "null");
			continue;
		}
		fprintf(out, " \"ping_ms\": %u, \"proto\": %u, \"proto_ok\": %s, \"players\": %u, \"max_players\": %u, \"sims\": %u,"
				" \"in_progress\": %s, \"password\": %s, \"dedicated\": %s,",
				(unsigned)r.ping, r.proto, (!FOJO_PROTO || r.proto == (u32)FOJO_PROTO) ? "true" : "false",
				(unsigned)r.players, (unsigned)r.maxplayers, (unsigned)r.sims,
				(r.qflags & QF_INPROGRESS) ? "true" : "false", (r.qflags & QF_PASSWORD) ? "true" : "false", (r.qflags & QF_DEDICATED) ? "true" : "false");
		if (!r.hasinfo) {
			fprintf(out, " \"mode\": null}");
			continue;
		}
		const netbrowseinfo &f = r.info;
		fprintf(out, " \"mode\": %s, \"stage\": %s, \"difficulty\": %s, \"in_hub\": %s, \"sign_in\": %s, \"captains\": %s, \"elects\": %s,"
				" \"captain\": %s, \"mods\": %u, \"mods_digest\": \"%08x\",",
				js(f.mode == NETBROWSE_MODE_TEAM ? "team" : f.mode == NETBROWSE_MODE_COMBAT ? "combat" : "unknown").c_str(),
				js(f.stage).c_str(), f.mode == NETBROWSE_MODE_TEAM ? js(diffName(f.difficulty)).c_str() : "null",
				(f.flags & NETBROWSE_F_INHUB) ? "true" : "false", (f.flags & NETBROWSE_F_SIGNIN) ? "true" : "false",
				(f.flags & NETBROWSE_F_CAPTAINS) ? "true" : "false", (f.flags & NETBROWSE_F_ELECTS) ? "true" : "false",
				f.captain[0] ? js(f.captain).c_str() : "null", (unsigned)f.nummods, f.modsdigest);
		// which build (block version 2); a version 1 server says nothing, so null
		if (f.hasbuildinfo) {
			const char *ch = f.channel == NETBROWSE_CHANNEL_STABLE ? "stable" : f.channel == NETBROWSE_CHANNEL_TEST ? "test" : "unpublished";
			fprintf(out, " \"build\": %s, \"build_label\": %s, \"channel\": \"%s\", \"modset\": \"%s\", \"listed_mods\": [",
					f.hasbuild ? ("\"" + hex(f.build, sizeof(f.build)) + "\"").c_str() : "null", js(f.buildlabel).c_str(), ch,
					hex(f.modset, sizeof(f.modset)).c_str());
			for (int k = 0; k < f.listed && k < NETBROWSE_LISTED; k++) {
				fprintf(out, "%s{\"name\": %s, \"hash\": \"%s\"}", k ? ", " : "", js(f.mods[k].name).c_str(),
						hex(f.mods[k].hash, sizeof(f.mods[k].hash)).c_str());
			}
			fprintf(out, "],");
		} else {
			fprintf(out, " \"build\": null, \"build_label\": null, \"channel\": null, \"modset\": null, \"listed_mods\": null,");
		}
		fprintf(out, " \"seats\": [");
		for (int k = 0; k < f.numseats && k < NETBROWSE_SEATS; k++) {
			const char *role = f.seatrole[k] == 'b' ? "operative" : f.seatrole[k] == 'a' ? "counter-op" : "co-op";
			const char *who = f.seattaken[k] == NETBROWSE_SEAT_TAKEN ? "taken" : f.seattaken[k] == NETBROWSE_SEAT_BUDDY ? "buddy" : "open";
			fprintf(out, "%s{\"role\": \"%s\", \"state\": \"%s\"}", k ? ", " : "", role, who);
		}
		fprintf(out, "]}");
	}
	fprintf(out, "%s]\n}\n", g_servers.empty() ? "" : "\n  ");
}

static void printTable(FILE *out)
{
	fprintf(out, "%s\n", whoLine().c_str());
	if (g_fetchmsg[0]) fprintf(out, "%s\n", g_fetchmsg);
	if (g_error[0]) fprintf(out, "%s: %s\n", g_path.c_str(), g_error);
	fprintf(out, "%-36s %-34s %-10s %-16s %-30s %-7s %-6s %s\n", "SERVER", "ADDRESS", "STATE", "MODE", "PLAYING", "SEATS", "PING", "NOTES");
	for (const Server &s : g_servers) {
		const netbrowserow &r = s.row;
		char ping[16] = "";
		if (r.state == NETBROWSE_UP) snprintf(ping, sizeof(ping), "%ums", (unsigned)r.ping);
		std::string n = notes(r);
		if (!netBrowseRowShown(&r, &g_filter)) n += n.empty() ? "(hidden in the window)" : " (hidden in the window)";
		fprintf(out, "%-36.36s %-34.34s %-10s %-16s %-30.30s %-7s %-6s %s\n", s.ownname[0] ? s.ownname : s.e.name, r.addr, stateName(s),
				r.hasinfo ? modeName(r.info.mode) : "", playing(r).c_str(), seats(r).c_str(), ping, n.c_str());
	}
	fprintf(out, "%d server(s) in %s\n", (int)g_servers.size(), g_path.c_str());
}

static int runList(bool json, double wait)
{
	g_askevery = 1.0;
	g_silentafter = 1 << 30; // silent is decided when the wait runs out
	if (fetchKnown()) {
		startFetch();
		while (g_fetchpid > 0) {
			if (pollFetch()) break;
			usleep(20000);
		}
	}
	loadFile();
	if (g_servers.empty() && g_error[0]) {
		if (json) printJson(stdout); else printTable(stderr);
		return 1;
	}
	const double until = now() + wait;
	while (now() < until) {
		pump();
		bool done = true;
		{
			std::lock_guard<std::mutex> lock(g_mu);
			for (const Server &s : g_servers) {
				if (!s.row.foreign && !s.noaddr && s.row.state != NETBROWSE_UP) done = false;
			}
		}
		if (done) break;
		usleep(20000);
	}
	std::lock_guard<std::mutex> lock(g_mu);
	for (Server &s : g_servers) {
		if (s.row.state == NETBROWSE_ASKING && !s.row.foreign) s.row.state = NETBROWSE_SILENT;
	}
	if (json) printJson(stdout); else printTable(stdout);
	return 0;
}

// ---- who joins: the game's own players and Realities ----------------------

static std::vector<std::string> g_players, g_realities; // from `pd --list-saves`
static std::string g_player, g_reality;                 // the picks; "" = the game's default
static pid_t g_savespid = -1;
static int g_savesfd = -1;
static std::string g_savesout;
static char g_savesmsg[160] = "";
static double g_savesstarted = 0;

static std::string picksPath()
{
	const size_t slash = g_path.rfind('/');
	return (slash == std::string::npos ? std::string() : g_path.substr(0, slash + 1)) + "fojo-servers.picks";
}

static void loadPicks()
{
	FILE *f = fopen(picksPath().c_str(), "r");
	if (!f) {
		return;
	}
	char line[200];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (!strncmp(line, "player=", 7) && g_player.empty()) g_player = line + 7;
		if (!strncmp(line, "reality=", 8) && g_reality.empty()) g_reality = line + 8;
	}
	fclose(f);
}

static void savePicks()
{
	const std::string path = picksPath(), tmp = path + ".tmp";
	FILE *f = fopen(tmp.c_str(), "w");
	if (!f) {
		return;
	}
	fprintf(f, "player=%s\nreality=%s\n", g_player.c_str(), g_reality.c_str());
	fclose(f);
	rename(tmp.c_str(), path.c_str());
}

// `pd --list-saves`, from this folder as Join starts it: the game answers
// with one line per file, `reality "name" serial-id` / `player "name" ...`
static void startSaves()
{
	if (g_pd.empty() || g_savespid > 0) {
		return;
	}
	int fds[2];
	if (pipe(fds) != 0) {
		return;
	}
	const int devnull = open("/dev/null", O_WRONLY);
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
	if (devnull >= 0) posix_spawn_file_actions_adddup2(&fa, devnull, 2);
	posix_spawn_file_actions_addclose(&fa, fds[0]);
	char *argv[] = { (char *)g_pd.c_str(), (char *)"--list-saves", nullptr };
	pid_t pid = -1;
	const int rc = posix_spawn(&pid, g_pd.c_str(), &fa, nullptr, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	close(fds[1]);
	if (devnull >= 0) close(devnull);
	if (rc != 0) {
		close(fds[0]);
		snprintf(g_savesmsg, sizeof(g_savesmsg), "cannot ask %s for its saves (%s)", g_pd.c_str(), strerror(rc));
		return;
	}
	fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL, 0) | O_NONBLOCK);
	g_savespid = pid;
	g_savesfd = fds[0];
	g_savesout.clear();
	g_savesstarted = now();
	snprintf(g_savesmsg, sizeof(g_savesmsg), "asking the game for its players and Realities...");
}

static void parseSaves()
{
	g_players.clear();
	g_realities.clear();
	size_t at = 0;
	while (at < g_savesout.size()) {
		size_t nl = g_savesout.find('\n', at);
		if (nl == std::string::npos) nl = g_savesout.size();
		const std::string line = g_savesout.substr(at, nl - at);
		at = nl + 1;
		// the game prints other things on stdout too: only these two shapes count
		const bool player = line.rfind("player \"", 0) == 0, reality = line.rfind("reality \"", 0) == 0;
		if (!player && !reality) continue;
		const size_t q1 = line.find('"'), q2 = line.rfind('"');
		if (q2 <= q1) continue;
		const std::string name = line.substr(q1 + 1, q2 - q1 - 1);
		if (name.empty()) continue;
		(player ? g_players : g_realities).push_back(name);
	}
}

static void pollSaves()
{
	if (g_savespid <= 0) {
		return;
	}
	char buf[512];
	ssize_t r;
	while ((r = read(g_savesfd, buf, sizeof(buf))) > 0) {
		if (g_savesout.size() < 65536) g_savesout.append(buf, (size_t)r);
	}
	int status = 0;
	const pid_t w = waitpid(g_savespid, &status, WNOHANG);
	if (w == 0) {
		if (now() - g_savesstarted > 60) {
			kill(g_savespid, SIGKILL);
		}
		return;
	}
	while ((r = read(g_savesfd, buf, sizeof(buf))) > 0) {
		if (g_savesout.size() < 65536) g_savesout.append(buf, (size_t)r);
	}
	close(g_savesfd);
	g_savesfd = -1;
	g_savespid = -1;
	parseSaves();
	if (w > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
		g_savesmsg[0] = '\0';
	} else if (g_players.empty() && g_realities.empty()) {
		// an older game has no --list-saves and would have opened its window: it was stopped
		snprintf(g_savesmsg, sizeof(g_savesmsg), "the game did not list its saves (it needs --list-saves): the defaults are used");
	}
}

// one picker: the game's default, the names it listed, and whatever is
// picked already even if the list does not have it (--player, or last time)
static void picker(const char *label, const char *id, const std::vector<std::string> &names, std::string &pick)
{
	ImGui::TextUnformatted(label);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(190);
	if (ImGui::BeginCombo(id, pick.empty() ? "(the game's default)" : pick.c_str())) {
		if (ImGui::Selectable("(the game's default)", pick.empty())) {
			pick.clear();
			savePicks();
		}
		bool listed = pick.empty();
		for (const std::string &n : names) {
			listed = listed || n == pick;
			if (ImGui::Selectable(n.c_str(), n == pick)) {
				pick = n;
				savePicks();
			}
		}
		if (!listed) {
			ImGui::Selectable((pick + "  (not in the game's list)").c_str(), true);
		}
		ImGui::EndCombo();
	}
}

// the game beside this program: build/pd.arm64 next to build/fojo-servers.
// pd.<arch> before pd.<region>.<arch>; "" when there is none
static std::string findPd()
{
	char self[PATH_MAX] = "";
#ifdef __APPLE__
	char raw[PATH_MAX];
	uint32_t size = sizeof(raw);
	if (_NSGetExecutablePath(raw, &size) != 0 || !realpath(raw, self)) {
		return "";
	}
#else
	const ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (n <= 0) {
		return "";
	}
	self[n] = '\0';
#endif
	std::string dir = self;
	const size_t slash = dir.rfind('/');
	if (slash == std::string::npos) {
		return "";
	}
	dir.resize(slash);
	DIR *d = opendir(dir.c_str());
	if (!d) {
		return "";
	}
	std::string best;
	int bestdots = 99;
	while (dirent *e = readdir(d)) {
		const char *name = e->d_name;
		if (strncmp(name, "pd.", 3) != 0) continue;
		int dots = 0;
		for (const char *c = name; *c; c++) dots += *c == '.';
		const std::string path = dir + "/" + name;
		struct stat st;
		if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || access(path.c_str(), X_OK) != 0) continue;
		if (dots < bestdots || (dots == bestdots && path < best)) {
			best = path;
			bestdots = dots;
		}
	}
	closedir(d);
	return best;
}

static void join(const char *addr)
{
	const pid_t pid = fork();
	if (pid == 0) {
		// started from this program's working folder, as by hand: that is
		// where the game looks for pd.ini (when none sits beside it) and data/
		// --log: every join leaves a pd.log in this folder (hers, 2026-12-07:
		// a report then comes with the client's side of it)
		std::vector<const char *> argv = { g_pd.c_str(), "--log", "--connect", addr };
		if (!g_player.empty()) {
			argv.push_back("--player");
			argv.push_back(g_player.c_str());
		}
		if (!g_reality.empty()) {
			argv.push_back("--reality");
			argv.push_back(g_reality.c_str());
		}
		argv.push_back(nullptr);
		execv(g_pd.c_str(), (char *const *)argv.data());
		_exit(127);
	}
}

static std::string joinCommand(const char *addr)
{
	std::string c = g_pd + " --log --connect " + addr;
	if (!g_player.empty()) c += " --player " + g_player;
	if (!g_reality.empty()) c += " --reality " + g_reality;
	return c;
}

static void draw()
{
	const ImGuiViewport *vp = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(vp->WorkPos);
	ImGui::SetNextWindowSize(vp->WorkSize);
	ImGui::Begin("fojo servers", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

	std::lock_guard<std::mutex> lock(g_mu);

	std::vector<int> shown;
	for (int i = 0; i < (int)g_servers.size(); i++) {
		if (netBrowseRowShown(&g_servers[i].row, &g_filter)) {
			shown.push_back(i);
		}
	}

	if (ImGui::Button("Refresh")) {
		g_refresh = true;
	}
	ImGui::SameLine();
	ImGui::Text("%d of %d servers shown", (int)shown.size(), (int)g_servers.size());
	if (shown.size() != g_servers.size()) {
		ImGui::SameLine();
		ImGui::TextDisabled("(%d hidden by the filters)", (int)(g_servers.size() - shown.size()));
	}
	ImGui::SameLine();
	ImGui::TextDisabled("%s", g_path.c_str());
	if (g_fetchmsg[0]) {
		ImGui::SameLine();
		ImGui::TextDisabled("  %s", g_fetchmsg);
	}
	{
		// who the game will join as, at the right edge of the top line
		const std::string who = whoLine();
		const float w = ImGui::CalcTextSize(who.c_str()).x;
		ImGui::SameLine(ImGui::GetWindowWidth() - w - ImGui::GetStyle().WindowPadding.x);
		if (g_handle.empty()) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.4f, 1.0f), "%s", who.c_str());
		else ImGui::TextUnformatted(who.c_str());
	}
	if (g_error[0]) {
		ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", g_error);
	} else if (g_skipped) {
		ImGui::TextDisabled("%d row(s) in the file skipped: no name or no usable host", g_skipped);
	}

	bool b;
	b = g_filter.showsilent != 0;
	if (ImGui::Checkbox("Not answering", &b)) g_filter.showsilent = b;
	ImGui::SameLine();
	b = g_filter.showstale != 0;
	if (ImGui::Checkbox("Stale", &b)) g_filter.showstale = b;
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Servers whose directory entry is older than %d hours.", g_stalehours);
	ImGui::SameLine();
	b = g_filter.showforeign != 0;
	if (ImGui::Checkbox("Other games and ports", &b)) g_filter.showforeign = b;
	ImGui::SameLine();
	ImGui::SetNextItemWidth(170);
	const char *modes[] = { "Any mode", "Combat Simulator", "Team Missions" };
	int m = g_filter.mode == NETBROWSE_MODE_COMBAT ? 1 : g_filter.mode == NETBROWSE_MODE_TEAM ? 2 : 0;
	if (ImGui::Combo("##mode", &m, modes, 3)) {
		g_filter.mode = m == 1 ? NETBROWSE_MODE_COMBAT : m == 2 ? NETBROWSE_MODE_TEAM : 0;
	}
	ImGui::SameLine();
	b = g_filter.openseats != 0;
	if (ImGui::Checkbox("Free seat", &b)) g_filter.openseats = b;
	ImGui::SameLine();
	b = g_filter.nosignin != 0;
	if (ImGui::Checkbox("No sign-in", &b)) g_filter.nosignin = b;

	const float detail = g_selected >= 0 ? 175.0f : 0.0f;
	if (ImGui::BeginTable("servers", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY,
				ImVec2(0, ImGui::GetContentRegionAvail().y - detail))) {
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Server", ImGuiTableColumnFlags_WidthStretch, 3.4f);
		ImGui::TableSetupColumn("Mode", ImGuiTableColumnFlags_WidthStretch, 1.3f);
		ImGui::TableSetupColumn("Playing", ImGuiTableColumnFlags_WidthStretch, 2.6f);
		ImGui::TableSetupColumn("Seats", ImGuiTableColumnFlags_WidthFixed, 110.0f);
		ImGui::TableSetupColumn("Ping", ImGuiTableColumnFlags_WidthFixed, 60.0f);
		ImGui::TableSetupColumn("Notes", ImGuiTableColumnFlags_WidthStretch, 1.4f);
		ImGui::TableHeadersRow();
		for (int i : shown) {
			const Server &s = g_servers[i];
			const netbrowserow &r = s.row;
			const bool faint = r.state != NETBROWSE_UP || r.stale || r.foreign;
			ImGui::TableNextRow();
			if (faint) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
			ImGui::TableNextColumn();
			ImGui::PushID(i);
			if (ImGui::Selectable(s.ownname[0] ? s.ownname : s.e.name, g_selected == i, ImGuiSelectableFlags_SpanAllColumns)) {
				g_selected = g_selected == i ? -1 : i;
			}
			ImGui::PopID();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(r.hasinfo ? modeName(r.info.mode) : "");
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(playing(r).c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(seats(r).c_str());
			ImGui::TableNextColumn();
			if (r.state == NETBROWSE_UP) ImGui::Text("%dms", (int)r.ping);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(notes(r).c_str());
			if (faint) ImGui::PopStyleColor();
		}
		ImGui::EndTable();
	}

	if (g_selected >= 0 && g_selected < (int)g_servers.size()) {
		const Server &s = g_servers[g_selected];
		const netbrowserow &r = s.row;
		ImGui::Separator();
		ImGui::Text("%s", s.ownname[0] ? s.ownname : s.e.name);
		ImGui::SameLine();
		ImGui::TextDisabled("listed as %s  -  %s", s.e.name, r.addr);
		if (r.state == NETBROWSE_UP) {
			ImGui::Text("protocol %u%s%s", r.proto, (r.qflags & QF_DEDICATED) ? ", dedicated" : "", (r.qflags & QF_PASSWORD) ? ", password" : "");
			if (r.hasinfo) {
				std::string line;
				for (int k = 0; k < r.info.numseats; k++) {
					const char *role = r.info.seatrole[k] == 'b' ? "operative" : r.info.seatrole[k] == 'a' ? "counter-op" : "co-op";
					const char *who = r.info.seattaken[k] == NETBROWSE_SEAT_TAKEN ? "taken" : r.info.seattaken[k] == NETBROWSE_SEAT_BUDDY ? "buddy" : "open";
					char seat[48];
					snprintf(seat, sizeof(seat), "%s%d %s: %s", k ? "   " : "", k + 1, role, who);
					line += seat;
				}
				if (!line.empty()) ImGui::TextUnformatted(line.c_str());
				ImGui::Text("%d mod(s), set %08x%s%s", (int)r.info.nummods, r.info.modsdigest,
						r.info.captain[0] ? "   captain: " : "", r.info.captain);
			}
		} else if (s.noaddr) {
			ImGui::TextDisabled("the name %s does not resolve", s.e.host);
		}
		if (r.updated[0] || r.listcaptain[0]) {
			ImGui::TextDisabled("directory: %s%s%s%s", r.updated[0] ? "written " : "", r.updated,
					r.listcaptain[0] ? "   captain " : "", r.listcaptain);
		}
		if (ImGui::Button("Copy address")) {
			ImGui::SetClipboardText(r.addr);
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(g_pd.empty() || r.state != NETBROWSE_UP || r.foreign);
		if (ImGui::Button("Join")) {
			join(r.addr);
		}
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			if (g_pd.empty()) ImGui::SetTooltip("No game found beside fojo-servers: start it with --pd path/to/pd");
			else if (r.foreign) ImGui::SetTooltip("Another game or port: this game cannot join it");
			else if (r.state != NETBROWSE_UP) ImGui::SetTooltip("Not answering");
			else ImGui::SetTooltip("%s", joinCommand(r.addr).c_str());
		}
		if (!g_pd.empty()) {
			ImGui::SameLine();
			ImGui::TextDisabled(" as");
			ImGui::SameLine();
			picker("player", "##player", g_players, g_player);
			ImGui::SameLine();
			picker("in Reality", "##reality", g_realities, g_reality);
			if (g_savesmsg[0]) {
				ImGui::TextDisabled("%s", g_savesmsg);
			}
		}
	}

	ImGui::End();
}

int main(int argc, char **argv)
{
	const char *shot = nullptr; // --shot file.ppm: draw a few seconds, save the frame, leave (for a check with no person at it)
	const char *envfile = getenv("FOJO_SERVERS");
	g_path = envfile && envfile[0] ? envfile : "servers.json";
	bool list = false, json = false;
	double wait = 3.0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--file") && i + 1 < argc) {
			g_path = argv[++i];
		} else if (!strcmp(argv[i], "--pd") && i + 1 < argc) {
			g_pd = argv[++i];
		} else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
			shot = argv[++i];
		} else if (!strcmp(argv[i], "--player") && i + 1 < argc) {
			g_player = argv[++i];
		} else if (!strcmp(argv[i], "--reality") && i + 1 < argc) {
			g_reality = argv[++i];
		} else if (!strcmp(argv[i], "--ini") && i + 1 < argc) {
			g_ini = argv[++i];
		} else if (!strcmp(argv[i], "--helper") && i + 1 < argc) {
			g_helper = argv[++i];
		} else if (!strcmp(argv[i], "--directory") && i + 1 < argc) {
			g_dirurl = argv[++i];
		} else if (!strcmp(argv[i], "--no-fetch")) {
			g_nofetch = true;
		} else if (!strcmp(argv[i], "--list")) {
			list = true;
		} else if (!strcmp(argv[i], "--json")) {
			json = list = true;
		} else if (!strcmp(argv[i], "--wait") && i + 1 < argc) {
			wait = atof(argv[++i]);
		} else {
			fprintf(stderr, "usage: fojo-servers [--list [--json] [--wait S]] [--file servers.json] [--pd path/to/pd]\n"
					"                    [--ini pd.ini] [--helper fojo-helper] [--directory URL] [--no-fetch]\n"
					"                    [--player NAME] [--reality NAME]\n");
			return 2;
		}
	}
	if (g_ini.empty()) {
		const size_t slash = g_path.rfind('/');
		g_ini = (slash == std::string::npos ? std::string() : g_path.substr(0, slash + 1)) + "pd.ini";
	}
	readIni();
	readPass();
	if (g_pd.empty()) {
		g_pd = findPd();
	}

	g_sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (g_sock < 0) {
		perror("socket");
		return 1;
	}
	fcntl(g_sock, F_SETFL, fcntl(g_sock, F_GETFL, 0) | O_NONBLOCK);

	if (list) {
		const int rc = runList(json, wait);
		++g_gen;
		close(g_sock);
		fflush(nullptr);
		_exit(rc);
	}

	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
		fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
		return 1;
	}
#ifdef __APPLE__
	const char *glsl = "#version 150";
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
#else
	const char *glsl = "#version 130";
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#endif
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	SDL_Window *win = SDL_CreateWindow("fojo servers", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 980, 520,
			SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
	if (!win) {
		fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
		return 1;
	}
	SDL_GLContext gl = SDL_GL_CreateContext(win);
	if (!gl) {
		fprintf(stderr, "SDL_GL_CreateContext: %s\n", SDL_GetError());
		return 1;
	}
	SDL_GL_MakeCurrent(win, gl);
	SDL_GL_SetSwapInterval(1);

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGui::GetIO().IniFilename = nullptr; // nothing of ours is kept between runs yet
	ImGui::StyleColorsDark();
	ImGui_ImplSDL2_InitForOpenGL(win, gl);
	ImGui_ImplOpenGL3_Init(glsl);

	loadFile();
	startFetch(); // the list on disk is shown while the directory is asked
	loadPicks();  // --player / --reality given on the command line win over last time's
	startSaves();

	const double started = now();
	bool running = true;
	while (running) {
		SDL_Event ev;
		while (SDL_PollEvent(&ev)) {
			ImGui_ImplSDL2_ProcessEvent(&ev);
			if (ev.type == SDL_QUIT) {
				running = false;
			}
		}
		if (g_refresh) {
			g_refresh = false;
			startFetch();
			loadFile();
			askAgain();
		}
		if (pollFetch()) {
			loadFile();
			askAgain();
		}
		pollFile();
		pollSaves();
		{
			static double lastpass = 0;
			if (now() - lastpass > 2.0) { // a sign-in or sign-out in the game shows here
				lastpass = now();
				readPass();
			}
		}
		pump();

		ImGui_ImplOpenGL3_NewFrame();
		ImGui_ImplSDL2_NewFrame();
		ImGui::NewFrame();
		draw();
		ImGui::Render();
		int w, h;
		SDL_GL_GetDrawableSize(win, &w, &h);
		glViewport(0, 0, w, h);
		glClearColor(0.06f, 0.07f, 0.09f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

		if (shot && now() - started > 6.0) {
			std::vector<u8> px((size_t)w * h * 3);
			glPixelStorei(GL_PACK_ALIGNMENT, 1);
			glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px.data());
			if (FILE *f = fopen(shot, "wb")) {
				fprintf(f, "P6\n%d %d\n255\n", w, h);
				for (int y = h - 1; y >= 0; y--) {
					fwrite(&px[(size_t)y * w * 3], 1, (size_t)w * 3, f);
				}
				fclose(f);
			}
			running = false;
		}
		SDL_GL_SwapWindow(win);
	}

	++g_gen; // a resolver still out is told its answer is not wanted
	ImGui_ImplOpenGL3_Shutdown();
	ImGui_ImplSDL2_Shutdown();
	ImGui::DestroyContext();
	SDL_GL_DeleteContext(gl);
	SDL_DestroyWindow(win);
	SDL_Quit();
	close(g_sock);
	fflush(nullptr);
	_exit(0); // a resolver thread may still be out: no static teardown under it
}
