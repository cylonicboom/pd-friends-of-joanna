// fojo-servers: the server browser, outside the game.
//
// The same list file the game reads (servers.json, fojo-sock's shape), the
// same question asked of every server in it (kai's PDQM summary query), the
// same reply codec and the same filters - netservers.c and netbrowseinfo.c
// are the game's own files, built here the way their tests build them. No
// pd, no ROM, no HTTP: what fetches the list is fojo-helper, as in the game.
//
//   fojo-servers [--file servers.json] [--pd path/to/pd]
//
//   --file   the list. default: $FOJO_SERVERS, else ./servers.json. re-read
//            when it changes on disk.
//   --pd     the game. with it a row gets a Join button that starts
//            `pd --connect host:port`. without it, Copy address.
//
// IPv4 only for now; not on Windows yet (sockets, and starting the game).

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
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
#include <unistd.h>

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

#define ASK_EVERY   3.0 // seconds between questions to one server
#define SILENT_AFTER 3  // unanswered questions in a row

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
	return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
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
			if (!s.resolved || s.row.foreign || (s.asked && t - s.asked < ASK_EVERY)) {
				continue; // another game's server speaks another query: not asked
			}
			if (s.waiting && ++s.unanswered >= SILENT_AFTER) {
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
	return s;
}

static void join(const char *addr)
{
	const pid_t pid = fork();
	if (pid == 0) {
		// the game finds its basedir from where it is, as when started by hand
		std::string dir = g_pd;
		const size_t slash = dir.rfind('/');
		if (slash != std::string::npos) {
			dir.resize(slash);
			if (chdir(dir.c_str()) != 0) {
				_exit(127);
			}
		}
		execl(g_pd.c_str(), g_pd.c_str(), "--connect", addr, (char *)nullptr);
		_exit(127);
	}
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

	const float detail = g_selected >= 0 ? 150.0f : 0.0f;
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
		if (!g_pd.empty()) {
			ImGui::SameLine();
			ImGui::BeginDisabled(r.state != NETBROWSE_UP || r.foreign);
			if (ImGui::Button("Join")) {
				join(r.addr);
			}
			ImGui::EndDisabled();
		}
	}

	ImGui::End();
}

int main(int argc, char **argv)
{
	const char *shot = nullptr; // --shot file.ppm: draw a few seconds, save the frame, leave (for a check with no person at it)
	const char *envfile = getenv("FOJO_SERVERS");
	g_path = envfile && envfile[0] ? envfile : "servers.json";
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--file") && i + 1 < argc) {
			g_path = argv[++i];
		} else if (!strcmp(argv[i], "--pd") && i + 1 < argc) {
			g_pd = argv[++i];
		} else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
			shot = argv[++i];
		} else {
			fprintf(stderr, "usage: fojo-servers [--file servers.json] [--pd path/to/pd]\n");
			return 2;
		}
	}

	g_sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (g_sock < 0) {
		perror("socket");
		return 1;
	}
	fcntl(g_sock, F_SETFL, fcntl(g_sock, F_GETFL, 0) | O_NONBLOCK);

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
			loadFile();
			askAgain();
		}
		pollFile();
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
