// Netplay, in fojOS.
//
// One window, two faces. In the hub it is the lobby: host or join, then the
// seat table (seat, name, role, ping), the host's stage and difficulty, and
// Start. In a mission it is the roster: the same seats with dead/alive and
// health, and Leave. Chat sits under both.
//
// All of the wire work is in port/src/net (netteam.c for the Team Missions
// side); this file is only the window. It drives the same netTeam* entry
// points the CLI flags do, so tools/nettest keeps proving the same path.
//
// Rules (Catherine, 2026-10-21):
//  - the host is seat 0 and the operative; clients fill seats in join order
//  - the host assigns a role per seat; clients see theirs read-only
//  - the stage list is the Team Missions menu's, gated by the host's save
//  - Start only when every seated client has a role
//  - the mission's end returns everyone to this lobby, still connected
//  - direct address joins; no master
//
// And (Catherine, 2026-11-21): a Servers tab. It draws whatever is in the
// servers file (net/netservers.h) - fojo-helper writes it, pd only reads
// it. Refresh re-reads the file; nothing here fetches anything.
//  - the window shows the server's mods and yours, side by side
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include "bss.h"
#include "constants.h"
#include "data.h"
#include "types.h"
#include "config.h"
// the net headers have no C++ guards of their own
extern "C" {
#include "game/lang.h"
#include "net/net.h"
#include "mod.h"
#include "net/netmsg.h"
#include "net/netmods.h"
#include "net/netservers.h"
#include "net/netbrowse.h"
#include "net/netsignin.h"
#include "net/netupnp.h"
}
// types.h defines bool as s32 for the C side; ImGui wants the real thing
#undef bool
#undef true
#undef false
#include "imgui.h"
#include "fojos_mono.h"
#include "fojos_theme.h"
#include "imgui_netplay.h"

extern "C" s32 g_MainChangeToStageNum;

static char s_joinAddr[NET_MAX_ADDR + 1];
static char s_joinPassword[NET_MAX_PASSWORD];
static char s_hostPassword[NET_MAX_PASSWORD];
static int s_hostPort = 0;
static int s_hostReach = NETREACH_LAN; // the Host tab's pick: NETREACH_LAN or NETREACH_INTERNET
static int s_hostSignIn = 0; // the Host tab's pick: 0 anyone, 1 sign-in required
static int s_hostMode = 0; // the Host tab's pick: 0 Team Missions, 1 Combat Simulator
static char s_chatInput[NET_CHATLOG_LEN];
static int s_chatSeen = 0;
static bool s_chatScrollToEnd = false;
static bool s_inited = false;

static const char *const kRoleNames[] = { "none", "co-op", "counter-op", "operative", "buddy" };
static const char *const kDiffNames[] = { "Agent", "Special Agent", "Perfect Agent", "Perfect Dark" };

// langGet strings carry '\n' width markers; the window wants one line.
static void imguiNetplayCleanName(char *dst, u32 len, const char *src)
{
	u32 n = 0;
	for (; src && *src && n + 1 < len; src++) {
		if (*src == '\n') {
			break;
		}
		dst[n++] = *src;
	}
	dst[n] = '\0';
}

static const char *imguiNetplayStageName(s32 stageindex, char *buf, u32 len)
{
	if (stageindex < 0 || stageindex >= NUM_SOLOSTAGES) {
		snprintf(buf, len, "(none)");
		return buf;
	}
	char a[48], b[48];
	imguiNetplayCleanName(a, sizeof(a), langGet(g_SoloStages[stageindex].name1));
	imguiNetplayCleanName(b, sizeof(b), langGet(g_SoloStages[stageindex].name2));
	if (b[0]) {
		snprintf(buf, len, "%s: %s", a, b);
	} else {
		snprintf(buf, len, "%s", a);
	}
	return buf;
}

static void imguiNetplayInit(void)
{
	if (s_inited) {
		return;
	}
	s_inited = true;
	strncpy(s_joinAddr, g_NetLastJoinAddr, NET_MAX_ADDR);
	s_joinAddr[NET_MAX_ADDR] = '\0';
	if (!s_joinAddr[0]) {
		snprintf(s_joinAddr, sizeof(s_joinAddr), "127.0.0.1:%u", g_NetServerPort);
	}
	s_hostPort = (int)g_NetServerPort;
	strncpy(s_hostPassword, g_NetServerPassword, NET_MAX_PASSWORD - 1);
	s_hostReach = g_NetHostReachPick == NETREACH_INTERNET ? NETREACH_INTERNET : NETREACH_LAN;
	s_hostMode = g_NetHostModePick == 1 ? 1 : 0;
	s_hostSignIn = g_NetHostVerifyPick == 1 ? 1 : 0;
}

static bool imguiNetplayInHub(void)
{
	return g_StageNum == STAGE_CITRAINING && g_MainChangeToStageNum < 0;
}

// how wide a button with this label comes out, at whatever the scale is: the
// room to leave for one at the right edge
static float imguiNetplayButtonWidth(const char *label)
{
	return ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

/* ---------------------------------------------------------------- chat --- */

static void imguiNetplayDrawChat(void)
{
	const s32 count = netChatLogCount();

	const float footer = ImGui::GetFrameHeightWithSpacing();
	if (ImGui::BeginChild("##netchat", ImVec2(0.0f, -footer), ImGuiChildFlags_FrameStyle)) {
		for (s32 i = 0; i < count; i++) {
			ImGui::TextWrapped("%s", netChatLogGet(i));
		}
		if (count != s_chatSeen || s_chatScrollToEnd) {
			ImGui::SetScrollHereY(1.0f);
			s_chatSeen = count;
			s_chatScrollToEnd = false;
		}
	}
	ImGui::EndChild();

	ImGui::SetNextItemWidth(-(imguiNetplayButtonWidth("Send") + ImGui::GetStyle().ItemSpacing.x));
	bool send = ImGui::InputText("##chatline", s_chatInput, sizeof(s_chatInput), ImGuiInputTextFlags_EnterReturnsTrue);
	ImGui::SameLine();
	send = ImGui::Button("Send") || send;
	if (send && s_chatInput[0]) {
		netChatSend(s_chatInput);
		s_chatInput[0] = '\0';
		s_chatScrollToEnd = true;
		ImGui::SetKeyboardFocusHere(-1);
	}
}

/* ----------------------------------------------------------------- mods --- */

static const ImVec4 kModOk(0.55f, 0.85f, 0.55f, 1.0f);
static const ImVec4 kModWarn(0.95f, 0.80f, 0.35f, 1.0f);
static const ImVec4 kModBad(0.95f, 0.45f, 0.40f, 1.0f);

static const char *imguiNetplayModVer(const struct netmodentry *e)
{
	return e->version[0] ? e->version : "(no version)";
}

// One cell against the reference side: the version, coloured by how it
// compares - green same, yellow same version / different content, red
// missing or another version. ref NULL = this column is the reference.
static void imguiNetplayModCell(const struct netmodentry *e, const struct netmodentry *ref, bool isref)
{
	if (!e) {
		ImGui::TextColored(kModBad, "missing");
		return;
	}
	if (isref) {
		ImGui::TextUnformatted(imguiNetplayModVer(e));
	} else if (!ref) {
		ImGui::TextColored(kModBad, "%s", imguiNetplayModVer(e));
	} else if (strcmp(e->version, ref->version) != 0) {
		ImGui::TextColored(kModBad, "%s", imguiNetplayModVer(e));
	} else if (e->hash != ref->hash) {
		ImGui::TextColored(kModWarn, "%s *", imguiNetplayModVer(e));
	} else {
		ImGui::TextColored(kModOk, "%s", imguiNetplayModVer(e));
	}
	if (ImGui::IsItemHovered()) {
		if (ref && !isref && e->hash != ref->hash && strcmp(e->version, ref->version) == 0) {
			ImGui::SetTooltip("same version, different content (%08x vs %08x)\nmodconfig.txt or filetable.dat differs", e->hash, ref->hash);
		} else {
			ImGui::SetTooltip("%08x", e->hash);
		}
	}
}

// Client (or offline, after a join): yours against the server's.
static void imguiNetplayDrawModsVsServer(void)
{
	static struct netmodrow rows[NET_MAX_MODS * 2];
	const struct netmodlist *mine = netModsLocal();
	const struct netmodlist *srv = g_NetServerMods.valid ? &g_NetServerMods.list : NULL;
	const s32 n = netModsRows(srv, mine, rows, (s32)(sizeof(rows) / sizeof(rows[0])));

	if (!srv) {
		ImGui::TextDisabled("The server's list arrives once the join is accepted.");
	} else if (g_NetServerMods.verdict == NETMODS_REJECTED) {
		ImGui::TextColored(kModBad, "The server turned these mods away. Red rows are why.");
	}

	if (ImGui::BeginTable("##netmods", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) {
		ImGui::TableSetupColumn("Mod", ImGuiTableColumnFlags_WidthStretch, 2.0f);
		ImGui::TableSetupColumn("Server", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableSetupColumn("You", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableHeadersRow();
		for (s32 i = 0; i < n; i++) {
			const struct netmodentry *any = rows[i].a ? rows[i].a : rows[i].b;
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(any->name);
			ImGui::TableNextColumn();
			if (srv) {
				imguiNetplayModCell(rows[i].a, NULL, true);
			} else {
				ImGui::TextDisabled("?");
			}
			ImGui::TableNextColumn();
			if (srv) {
				imguiNetplayModCell(rows[i].b, rows[i].a, false);
			} else {
				imguiNetplayModCell(rows[i].b, NULL, true);
			}
		}
		ImGui::EndTable();
	}
}

// Host: the server's list, one column per admitted client. Every admitted
// client matched by {name, version}, so the colour that can still show is
// yellow - same version, different content.
static void imguiNetplayDrawModsHost(void)
{
	enum { MAXCOLS = 6 };
	const struct netmodlist *mine = netModsLocal();
	const struct netclient *cols[MAXCOLS];
	const struct netmodlist *lists[MAXCOLS];
	s32 ncols = 0;
	s32 more = 0;

	for (s32 i = 0; i < NET_MAX_CLIENTS + 1; i++) {
		const struct netclient *cl = &g_NetClients[i];
		const struct netmodlist *l;
		if (cl == g_NetLocalClient || cl->state < CLSTATE_LOBBY || !(l = netModsClient(cl->id))) {
			continue;
		}
		if (ncols < MAXCOLS) {
			cols[ncols] = cl;
			lists[ncols] = l;
			ncols++;
		} else {
			more++;
		}
	}

	if (ImGui::BeginTable("##netmodshost", 2 + ncols, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) {
		ImGui::TableSetupColumn("Mod", ImGuiTableColumnFlags_WidthStretch, 2.0f);
		ImGui::TableSetupColumn("Server", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		for (s32 c = 0; c < ncols; c++) {
			ImGui::TableSetupColumn(cols[c]->settings.name[0] ? cols[c]->settings.name : "client", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		}
		ImGui::TableHeadersRow();
		for (u8 i = 0; i < mine->count; i++) {
			const struct netmodentry *m = &mine->mods[i];
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(m->name);
			ImGui::TableNextColumn();
			imguiNetplayModCell(m, NULL, true);
			for (s32 c = 0; c < ncols; c++) {
				const struct netmodentry *t = NULL;
				for (u8 k = 0; k < lists[c]->count; k++) {
					if (strcasecmp(lists[c]->mods[k].name, m->name) == 0) {
						t = &lists[c]->mods[k];
						break;
					}
				}
				ImGui::TableNextColumn();
				imguiNetplayModCell(t, m, false);
			}
		}
		ImGui::EndTable();
	}
	if (more) {
		ImGui::TextDisabled("+%d more client%s not shown", more, more == 1 ? "" : "s");
	}
	if (!ncols) {
		ImGui::TextDisabled("No one has joined. A joiner needs the same mods at the same versions.");
	}
}

static void imguiNetplayDrawModsBody(void);

static void imguiNetplayDrawMods(void)
{
	char label[48];
	const s32 count = netModsLocal()->count;
	const bool rejected = g_NetServerMods.valid && g_NetServerMods.verdict == NETMODS_REJECTED;
	snprintf(label, sizeof(label), "Mods (%d)###netmodshdr", count);
	ImGui::SetNextItemOpen(rejected, rejected ? ImGuiCond_Always : ImGuiCond_Once);
	if (!ImGui::CollapsingHeader(label)) {
		return;
	}
	imguiNetplayDrawModsBody();
}

static void imguiNetplayDrawModsBody(void)
{
	if (g_NetMode == NETMODE_SERVER) {
		imguiNetplayDrawModsHost();
	} else {
		imguiNetplayDrawModsVsServer();
	}
	ImGui::TextDisabled("* same version, different content - hover for the hashes");
}

// Offline: what the last session said on its way out (a refusal's reason
// lands in the chat log, and the offline face has no chat of its own).
static void imguiNetplayDrawLastSession(void)
{
	const s32 count = netChatLogCount();
	if (!count) {
		return;
	}
	ImGui::SeparatorText("Last session");
	const s32 first = count > 6 ? count - 6 : 0;
	for (s32 i = first; i < count; i++) {
		ImGui::TextWrapped("%s", netChatLogGet(i));
	}
}

/* ------------------------------------------------------------ not joined --- */

// join s_joinAddr with s_joinPassword; the Join tab and a Servers row both end here
static void imguiNetplayJoin(void)
{
	strncpy(g_NetJoinPassword, s_joinPassword, NET_MAX_PASSWORD - 1);
	g_NetJoinPassword[NET_MAX_PASSWORD - 1] = '\0';
	netChatLogClear();
	// from anywhere: away from the hub the game goes there first (netteam.c)
	if (netHubThenJoin(s_joinAddr) > 0) {
		netChatLogPush("could not start the join - bad address?");
	}
}

// The servers file as a table. A row whose server says it runs another
// protocol is greyed and cannot be joined; one that does not say is let
// through, and the handshake has the last word either way.
// the join a sign-in was started for: made once the pass is there
static char s_signinThenJoin[sizeof(s_joinAddr)];

/**
 * A sign-in the player started (net/netsignin.h): the code, where to type it,
 * and the same as a QR code for a phone. Drawn wherever the offline face is.
 */
static void imguiNetplayDrawSignin(void)
{
	const struct netsignin *si = netSigninGet();

	if (si->state == NETSIGNIN_IDLE) {
		return;
	}
	ImGui::SeparatorText("Sign in");
	switch (si->state) {
		case NETSIGNIN_STARTING:
			ImGui::TextDisabled("Asking for a code...");
			break;
		case NETSIGNIN_WAITING: {
			if (si->qrsize) {
				// black on white, whole pixels a module, four modules of margin
				const float px = 4.0f;
				const int quiet = 4;
				const float side = (si->qrsize + quiet * 2) * px;
				const ImVec2 o = ImGui::GetCursorScreenPos();
				ImDrawList *dl = ImGui::GetWindowDrawList();
				dl->AddRectFilled(o, ImVec2(o.x + side, o.y + side), IM_COL32(255, 255, 255, 255));
				for (int y = 0; y < si->qrsize; y++) {
					for (int x = 0; x < si->qrsize; x++) {
						if (si->qr[y * si->qrsize + x]) {
							const ImVec2 a(o.x + (quiet + x) * px, o.y + (quiet + y) * px);
							dl->AddRectFilled(a, ImVec2(a.x + px, a.y + px), IM_COL32(0, 0, 0, 255));
						}
					}
				}
				ImGui::Dummy(ImVec2(side, side));
				ImGui::SameLine();
			}
			ImGui::BeginGroup();
			ImGui::TextUnformatted("On your phone or any browser, open");
			ImGui::Text("  %s", si->url);
			ImGui::TextUnformatted("and enter this code");
			ImGui::Text("  %s", si->code);
			const s32 left = netSigninSecondsLeft();
			if (left >= 0) {
				ImGui::TextDisabled("good for %d:%02d", left / 60, left % 60);
			}
			if (ImGui::Button("Open a browser here")) {
				netSigninOpenBrowser();
			}
			ImGui::EndGroup();
			break;
		}
		case NETSIGNIN_DONE:
			ImGui::Text("Signed in as %s", si->note[0] ? si->note : "?");
			if (s_signinThenJoin[0]) {
				snprintf(s_joinAddr, sizeof(s_joinAddr), "%s", s_signinThenJoin);
				s_signinThenJoin[0] = '\0';
				imguiNetplayJoin();
			}
			break;
		case NETSIGNIN_FAILED:
			ImGui::PushStyleColor(ImGuiCol_Text, kModBad);
			ImGui::TextWrapped("Could not sign in: %s", si->note);
			ImGui::PopStyleColor();
			if (ImGui::Button("Try again")) {
				netSigninStart();
			}
			break;
		default:
			break;
	}
	if (si->state != NETSIGNIN_DONE) {
		ImGui::SameLine();
		if (ImGui::Button(si->state == NETSIGNIN_FAILED ? "Dismiss" : "Cancel")) {
			s_signinThenJoin[0] = '\0';
			netSigninCancel();
		}
	}
	ImGui::Separator();
}

static void imguiNetplayDrawServers(void)
{
	// the rows are the list file's, each with what its server last answered
	// (net/netbrowse.h). calling this every frame is what keeps them asked.
	netBrowseOpen();

	const s32 count = netBrowseCount();
	const char *err = netServersError();

	if (ImGui::Button("Refresh")) {
		netBrowseRefresh();
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Reads the file again and asks every server again. Both also happen by themselves.");
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(netSigninBusy());
	if (ImGui::Button("Sign in")) {
		netSigninStart();
	}
	ImGui::EndDisabled();
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
		ImGui::SetTooltip("Shows a short code to enter on your phone or any browser. Lasts about a month.");
	}
	ImGui::SameLine();
	ImGui::TextDisabled("%s", netServersPath());

	if (err[0]) {
		// with rows still showing, they are the last list that read cleanly
		ImGui::TextColored(count ? kModWarn : kModBad, count ? "Showing the last good list. The file: %s." : "No list: %s.", err);
	}
	if (!count) {
		if (!err[0]) {
			ImGui::TextDisabled("The list is empty.");
		}
		ImGui::TextDisabled("fojo-helper writes this file: fojo-helper servers --url <a servers.json> --out <the path above>");
		return;
	}

	ImGui::SetNextItemWidth(200.0f);
	ImGui::InputText("Password", s_joinPassword, sizeof(s_joinPassword), ImGuiInputTextFlags_Password);
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Sent to the server you join. Leave empty for an open one.");
	}

	// the filters both faces share (net/netbrowse.h, g_NetBrowseFilter)
	{
		struct netbrowsefilter *f = &g_NetBrowseFilter;
		const auto check = [](const char *label, s32 *field, const char *tip) {
			bool v = *field != 0;
			if (ImGui::Checkbox(label, &v)) {
				*field = v ? 1 : 0;
				netBrowseFilterChanged();
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("%s", tip);
			}
		};
		static const char *const modes[] = { "Any mode", "Team Missions", "Combat Simulator" };
		static const s32 modeval[] = { 0, NETBROWSE_MODE_TEAM, NETBROWSE_MODE_COMBAT };
		int modeidx = 0;
		for (int k = 0; k < 3; k++) {
			if (modeval[k] == f->mode) {
				modeidx = k;
			}
		}
		check("Not answering", &f->showsilent, "Show servers that stopped answering.");
		ImGui::SameLine();
		check("Other ports", &f->showforeign, "Show servers of other games and ports (GoldenEye, pdz, ...). They cannot be joined from here.");
		ImGui::SameLine();
		char staletip[128];
		if (g_NetBrowseStaleHours > 0) {
			snprintf(staletip, sizeof(staletip), "Show servers whose directory entry is older than %d hours (Net.Browse.StaleHours).", (int)g_NetBrowseStaleHours);
		} else {
			snprintf(staletip, sizeof(staletip), "Stale is off: Net.Browse.StaleHours is 0.");
		}
		check("Stale", &f->showstale, staletip);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(150.0f);
		if (ImGui::Combo("##mode", &modeidx, modes, 3)) {
			f->mode = modeval[modeidx];
			netBrowseFilterChanged();
		}
		check("My mods", &f->mymods, "Only servers running this install's mods.");
		ImGui::SameLine();
		check("Free seat", &f->openseats, "Only servers with room for one more.");
		ImGui::SameLine();
		check("No sign-in", &f->nosignin, "Hide servers that need sign-in.");
	}
	const s32 shown = netBrowseShownCount();
	if (shown < count) {
		ImGui::TextDisabled("%d of %d shown; %d hidden by the filters above.", (int)shown, (int)count, (int)(count - shown));
	}

	if (ImGui::BeginTable("##netservers", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) {
		ImGui::TableSetupColumn("Server", ImGuiTableColumnFlags_WidthStretch, 2.0f);
		ImGui::TableSetupColumn("Playing", ImGuiTableColumnFlags_WidthStretch, 3.0f);
		ImGui::TableSetupColumn("Seats", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableSetupColumn("Captain", ImGuiTableColumnFlags_WidthStretch, 1.5f);
		ImGui::TableSetupColumn("Ping", ImGuiTableColumnFlags_WidthFixed);
		ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
		ImGui::TableHeadersRow();
		for (s32 i = 0; i < count; i++) {
			struct netbrowserow row;
			char why[96], stage[96];
			if (!netBrowseRow(i, &row) || !netBrowseRowShown(&row, &g_NetBrowseFilter)) {
				continue;
			}
			netBrowseWhyNot(&row, why, sizeof(why));
			const bool up = row.state == NETBROWSE_UP;

			ImGui::PushID(i);
			ImGui::TableNextRow();
			// said on the name and on the button, the two places a hand goes
			const auto whynot = [&]() {
				if (why[0] && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					ImGui::SetTooltip("Cannot join: %s.", why);
				}
			};
			ImGui::BeginDisabled(why[0] != '\0');
			ImGui::TableNextColumn();
			if (row.stale) {
				ImGui::TextDisabled("%s (stale)", row.name[0] ? row.name : "(no name)");
			} else {
				ImGui::TextUnformatted(row.name[0] ? row.name : "(no name)");
			}
			whynot();
			if (ImGui::IsItemHovered() && !why[0]) {
				if (row.updated[0]) {
					ImGui::SetTooltip("%s\nlisted %s", row.addr, row.updated);
				} else {
					ImGui::SetTooltip("%s", row.addr);
				}
			}

			ImGui::TableNextColumn();
			if (!up) {
				ImGui::TextDisabled("%s", row.state == NETBROWSE_SILENT ? "not answering" : "asking...");
			} else if (row.hasinfo) {
				netBrowseStageLabel(&row.info, stage, sizeof(stage));
				ImGui::Text("%s: %s%s%s", netBrowseModeName(row.info.mode), stage,
						(row.qflags & NET_QF_INPROGRESS) ? " (in progress)" : "",
						(row.info.flags & NETBROWSE_F_SIGNIN) ? " (needs sign-in)" : "");
			} else {
				ImGui::TextDisabled("did not say");
			}

			ImGui::TableNextColumn();
			if (up && row.hasinfo && row.info.mode == NETBROWSE_MODE_TEAM) {
				s32 taken = 0;
				for (s32 k = 0; k < row.info.numseats; k++) {
					taken += row.info.seattaken[k] != NETBROWSE_SEAT_OPEN;
				}
				imguiOverlayTextMono("%d/%d", (int)taken, (int)row.info.numseats);
			} else if (up) {
				imguiOverlayTextMono("%d/%d", (int)row.players, (int)row.maxplayers);
			} else {
				ImGui::TextDisabled("-");
			}

			ImGui::TableNextColumn();
			if (up && row.hasinfo && row.info.captain[0]) {
				ImGui::Text("%s%s", row.info.captain, row.info.captainkind == 2 ? " (standing)" : "");
			} else if (row.listcaptain[0]) {
				// the directory's word, when the server has not given its own
				ImGui::TextDisabled("%s", row.listcaptain);
			} else {
				ImGui::TextDisabled("-");
			}

			ImGui::TableNextColumn();
			if (up) {
				imguiOverlayTextMono("%d", (int)row.ping);
			} else {
				ImGui::TextDisabled("-");
			}

			ImGui::TableNextColumn();
			if (ImGui::SmallButton("Join")) {
				snprintf(s_joinAddr, sizeof(s_joinAddr), "%s", row.addr);
				imguiNetplayJoin();
			}
			whynot();
			ImGui::EndDisabled();
			// signing in is all this row wants: offer it, and join when it is done
			if (netBrowseOnlyNeedsSignin(&row)) {
				ImGui::SameLine();
				if (ImGui::SmallButton("Sign in")) {
					snprintf(s_signinThenJoin, sizeof(s_signinThenJoin), "%s", row.addr);
					netSigninStart();
				}
			}
			ImGui::PopID();
		}
		ImGui::EndTable();
	}
}

// Under "Hosting on port": who can reach this host, and for an internet
// host what the router said. A --host/--dedicated server (NETREACH_ANY)
// shows the router's word only when it was asked.
static void imguiNetplayDrawReach(void)
{
	const u32 port = g_NetServerPort;

	if (g_NetHostReach == NETREACH_LAN) {
		ImGui::TextDisabled("LAN only: players on your network or tailnet join by your address there.");
		return;
	}
	switch (g_NetUpnpState) {
	case NETUPNP_MAPPED:
		if (g_NetUpnpExternalIP[0]) {
			ImGui::TextDisabled("Open to the internet. Friends join at %s:%u", g_NetUpnpExternalIP, port);
		} else {
			ImGui::TextDisabled("Open to the internet on port %u.", port);
		}
		break;
	case NETUPNP_DISCOVER:
	case NETUPNP_DESCRIBE:
	case NETUPNP_MAPPING:
	case NETUPNP_GETIP:
		ImGui::TextDisabled("Asking your router to open UDP port %u...", port);
		break;
	case NETUPNP_FAILED:
		ImGui::PushStyleColor(ImGuiCol_Text, kModBad);
		ImGui::TextWrapped("Your router didn't open the port. To take players from outside, forward UDP %u to this machine by hand.", port);
		ImGui::PopStyleColor();
		break;
	default:
		if (g_NetHostReach == NETREACH_INTERNET && !g_NetUpnpEnabled) {
			ImGui::TextWrapped("Net.UPnP.Enabled is off: forward UDP %u to this machine by hand.", port);
		}
		break;
	}
}

// Under the reach line: a Host-tab host that requires sign-in, and whether
// fojo-helper is there to check passes. Without it every join is turned away.
static void imguiNetplayDrawSignIn(void)
{
	const char *note = "";

	if (g_NetHostVerify != 1) {
		return;
	}
	switch (netHostVerifyState(&note)) {
	case NETHOSTVERIFY_ON:
		ImGui::TextDisabled("Sign-in required: fojo-helper checks each player's pass.");
		break;
	case NETHOSTVERIFY_STARTING:
		if (note[0]) {
			ImGui::PushStyleColor(ImGuiCol_Text, kModBad);
			ImGui::TextWrapped("Sign-in required, but %s", note);
			ImGui::PopStyleColor();
		} else {
			ImGui::TextDisabled("Sign-in required: starting fojo-helper...");
		}
		break;
	default:
		ImGui::PushStyleColor(ImGuiCol_Text, kModBad);
		ImGui::TextWrapped("Sign-in required, but %s", note[0] ? note : "nobody is checking passes - joins will be turned away");
		ImGui::PopStyleColor();
		break;
	}
}

static void imguiNetplayDrawOffline(void)
{
	// A session starts in the hub, but the ask can come from anywhere: the
	// game leaves what it is in, goes to the Institute and starts there.
	char hubwhy[64] = "";
	const s32 hub = netHubReady(hubwhy, sizeof(hubwhy));
	if (netHubPending()) {
		ImGui::TextDisabled(netHubPending() == 1 ? "Going to the Institute to host..." : "Going to the Institute to join...");
		return;
	}
	if (!hub) {
		ImGui::TextDisabled("Host or join %s.", hubwhy);
		return;
	}
	if (hub == 2) {
		ImGui::PushStyleColor(ImGuiCol_Text, kModBad);
		ImGui::TextWrapped("Hosting or joining from here ends what you are playing, unsaved, and takes you to the Institute first.");
		ImGui::PopStyleColor();
	}

	imguiNetplayDrawSignin();

	if (g_NetLastDisconnect[0]) {
		ImGui::PushStyleColor(ImGuiCol_Text, kModBad);
		ImGui::TextWrapped("%s", g_NetLastDisconnect);
		ImGui::PopStyleColor();
	}

	if (ImGui::BeginTabBar("##netmode")) {
		if (ImGui::BeginTabItem("Host")) {
			// the picks are shared with the Online menu's Host Game: read
			// them fresh, and write a change straight back
			s_hostReach = g_NetHostReachPick == NETREACH_INTERNET ? NETREACH_INTERNET : NETREACH_LAN;
			s_hostMode = g_NetHostModePick == 1 ? 1 : 0;
			s_hostSignIn = g_NetHostVerifyPick == 1 ? 1 : 0;
			ImGui::RadioButton("Team Missions", &s_hostMode, 0);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("A Perfect Dark mission together. You are seat 1, the operative.");
			}
			ImGui::SameLine();
			ImGui::RadioButton("Combat Simulator", &s_hostMode, 1);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("A Combat Sim match. You play too; it starts from your own Combat Sim setup.");
			}
			ImGui::TextDisabled(s_hostMode ? "You play in every match. Friends join by address."
					: "You are seat 1, the operative. Friends join by address.");
			ImGui::SetNextItemWidth(120.0f);
			if (ImGui::InputInt("Port", &s_hostPort, 0, 0)) {
				if (s_hostPort < 1024) s_hostPort = 1024;
				if (s_hostPort > 65535) s_hostPort = 65535;
			}
			ImGui::SetNextItemWidth(200.0f);
			ImGui::InputText("Password", s_hostPassword, sizeof(s_hostPassword), ImGuiInputTextFlags_Password);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Empty = anyone with the address can join.");
			}
			ImGui::RadioButton("LAN only", &s_hostReach, NETREACH_LAN);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Only machines on your own networks can join: your LAN, and your tailnet.\nYour router's port stays closed.");
			}
			ImGui::SameLine();
			ImGui::RadioButton("Internet", &s_hostReach, NETREACH_INTERNET);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Anyone with your address can join.\nThe game asks your router to open the port (UPnP).");
			}
			ImGui::RadioButton("Anyone", &s_hostSignIn, 0);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Players join without signing in.");
			}
			ImGui::SameLine();
			ImGui::RadioButton("Sign-in required", &s_hostSignIn, 1);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Players must be signed in to join.\nfojo-helper on this machine checks each one's pass.");
			}
			g_NetHostReachPick = s_hostReach;
			g_NetHostModePick = s_hostMode;
			g_NetHostVerifyPick = s_hostSignIn;
			if (ImGui::Button(s_hostMode ? "Host a Combat Simulator" : "Host a Team Mission")) {
				g_NetHostReachPick = s_hostReach;
				g_NetHostReach = s_hostReach;
				g_NetHostModePick = s_hostMode;
				g_NetHostArena = s_hostMode;
				g_NetHostVerifyPick = s_hostSignIn;
				g_NetHostVerify = s_hostSignIn;
				g_NetServerPort = (u32)s_hostPort;
				strncpy(g_NetServerPassword, s_hostPassword, NET_MAX_PASSWORD - 1);
				g_NetServerPassword[NET_MAX_PASSWORD - 1] = '\0';
				netChatLogClear();
				g_NetLastDisconnect[0] = '\0';
				if (netHubThenHost((u16)s_hostPort, g_NetMaxClients) > 0) {
					netChatLogPush("could not host - is the port in use?");
				}
			}
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Join")) {
			ImGui::TextDisabled("host:port, as the host sees it from your side of the network.");
			ImGui::SetNextItemWidth(260.0f);
			bool go = ImGui::InputText("Address", s_joinAddr, sizeof(s_joinAddr), ImGuiInputTextFlags_EnterReturnsTrue);
			ImGui::SetNextItemWidth(200.0f);
			ImGui::InputText("Password", s_joinPassword, sizeof(s_joinPassword), ImGuiInputTextFlags_Password);
			go = ImGui::Button("Join") || go;
			if (go && s_joinAddr[0]) {
				imguiNetplayJoin();
			}
			imguiNetplayDrawMods();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Servers")) {
			imguiNetplayDrawServers();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
	imguiNetplayDrawLastSession();
}

/* ----------------------------------------------------------------- lobby --- */

static void imguiNetplayDrawSeatTable(bool inmission)
{
	const bool host = g_NetMode == NETMODE_SERVER;
	const struct netteamlobby *lb = &g_NetTeamLobby;
	const s32 localid = g_NetLocalClient ? (s32)g_NetLocalClient->id : -1;
	// what the person here may change (proto 97): everything at the host, a
	// captain's rights on a client. The host judges every line again.
	const u8 rights = netLobbyLocalRights();
	const bool arena = lb->mode == NETLOBBY_ARENA;
	const bool kicks = (rights & NETRIGHT_KICK) && !inmission;

	const int cols = 5 + (kicks ? 1 : 0); // seat, name, role, then ready (lobby) or state (mission), ping, kick
	if (!ImGui::BeginTable("##seats", cols, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		return;
	}
	ImGui::TableSetupColumn("seat");
	ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableSetupColumn("role", ImGuiTableColumnFlags_WidthFixed, 120.0f);
	ImGui::TableSetupColumn("ping");
	ImGui::TableSetupColumn(inmission ? "state" : "ready");
	if (kicks) {
		ImGui::TableSetupColumn("##kick");
	}
	ImGui::TableHeadersRow();

	for (s32 i = 0; i < lb->numclients; i++) {
		const struct netteamlobbyclient *c = &lb->clients[i];
		const bool me = (s32)c->id == localid;
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		if (c->seat >= 0) {
			imguiOverlayTextMono("%d", c->seat + 1);
		} else {
			ImGui::TextDisabled("-");
		}
		ImGui::TableNextColumn();
		if (me) {
			ImGui::Text("%s (you)", c->name);
		} else {
			ImGui::TextUnformatted(c->name);
		}
		if (c->captain) {
			ImGui::SameLine();
			ImGui::TextColored(imguiOverlayColourGood(), "captain");
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(c->captain == NETCAPTAIN_STANDING ? "A standing captain: on this server's list." : "The chair: voted in by the crew.");
			}
		}
		ImGui::TableNextColumn();
		if (c->seat < 0) {
			ImGui::TextDisabled("no seat");
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Every seat is taken. This player watches, or waits for one.");
			}
		} else if (arena) {
			ImGui::TextDisabled(c->id == 0 && g_NetHostGhost ? "server" : "player");
		} else if ((rights & NETRIGHT_ROLES) && !inmission) {
			// any seat can be the operative; picking it moves it (the old
			// operative's seat turns co-op). The operative's own seat and the
			// host's seat offer no "none": the operative is moved, not removed,
			// and the host is a player until the server seat lands.
			const int role = lb->roles[c->seat] & 3;
			const bool isbond = role == PLAYERROLE_BOND;
			ImGui::PushID(i);
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::BeginCombo("##role", kRoleNames[role])) {
				const int options[] = { PLAYERROLE_BOND, PLAYERROLE_COOP, PLAYERROLE_ANTI, PLAYERROLE_NONE };
				for (int k = 0; k < 4; k++) {
					const bool fixed = isbond && options[k] != PLAYERROLE_BOND;
					const bool hostnone = c->seat == 0 && options[k] == PLAYERROLE_NONE;
					if (hostnone) {
						continue;
					}
					if (fixed) {
						ImGui::BeginDisabled();
					}
					if (ImGui::Selectable(kRoleNames[options[k]], role == options[k])) {
						if (host) {
							netTeamSetRole(c->seat, (u8)options[k]);
						} else {
							// a captain sends the whole list, as `roles` takes it
							u8 want[MAX_PLAYERS];
							char line[2 * MAX_PLAYERS + 2];
							memcpy(want, lb->roles, sizeof(want));
							if (options[k] == PLAYERROLE_BOND) {
								for (int m = 0; m < MAX_PLAYERS; m++) {
									if (want[m] == PLAYERROLE_BOND) {
										want[m] = PLAYERROLE_COOP;
									}
								}
							}
							want[c->seat] = (u8)options[k];
							netLobbyRolesLine(want, line, sizeof(line));
							netLobbyCmdf("roles %s", line);
						}
					}
					if (fixed) {
						ImGui::EndDisabled();
						if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
							ImGui::SetTooltip("Make another seat the operative to move it off this one.");
						}
					}
				}
				ImGui::EndCombo();
			}
			ImGui::PopID();
		} else {
			const u8 role = lb->roles[c->seat] & 3;
			if (role == PLAYERROLE_NONE) {
				ImGui::TextDisabled("waiting for a role");
			} else {
				ImGui::TextUnformatted(kRoleNames[role]);
			}
		}
		ImGui::TableNextColumn();
		if (c->seat == 0) {
			ImGui::TextDisabled("host");
		} else {
			ImGui::Text("%u ms", c->ping);
		}
		if (!inmission) {
			ImGui::TableNextColumn();
			if (c->seat < 0) {
				ImGui::TextDisabled("-");
			} else if (c->id == 0 && g_NetHostGhost) {
				ImGui::TextDisabled("server");
			} else if (c->ready) {
				ImGui::TextColored(imguiOverlayColourGood(), "ready");
			} else {
				ImGui::TextDisabled("not ready");
			}
		}
		if (inmission) {
			ImGui::TableNextColumn();
			const s32 seat = c->seat;
			if (seat >= 0 && seat < PLAYERCOUNT() && g_Vars.players[seat]) {
				const struct player *pl = g_Vars.players[seat];
				if (pl->isdead) {
					ImGui::TextColored(imguiOverlayColourBad(), "dead");
				} else {
					imguiOverlayTextMonoColored(imguiOverlayColourGood(), "%d%%", (int)(pl->bondhealth * 100.0f + 0.5f));
				}
			} else {
				ImGui::TextDisabled("-");
			}
		}
		if (kicks) {
			ImGui::TableNextColumn();
			// never the host's seat or yourself; the host refuses a standing
			// captain and says so in chat
			if (c->id != 0 && !me) {
				ImGui::PushID(1000 + i);
				if (ImGui::SmallButton("Kick")) {
					netLobbyCmdf("kick %u", (unsigned)c->id);
				}
				ImGui::PopID();
			}
		}
	}
	ImGui::EndTable();

	// Perfect Buddies (proto 102): a count, seated after the people at start
	if (!arena) {
		const int n = lb->numbuddies;
		if ((rights & NETRIGHT_ROLES) && !inmission) {
			static const char *const counts[] = { "none", "1", "2", "3", "4", "5" };
			ImGui::SetNextItemWidth(120.0f);
			if (ImGui::BeginCombo("Perfect Buddies", counts[n < MAX_SEATS ? n : 0])) {
				for (int k = 0; k < MAX_SEATS && k < (int)(sizeof(counts) / sizeof(counts[0])); k++) {
					if (ImGui::Selectable(counts[k], k == n)) {
						if (host) {
							netTeamSetBuddies(k);
						} else {
							netLobbyCmdf("buddies %d", k);
						}
					}
				}
				ImGui::EndCombo();
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("They take the seats after the people, six seats in all.");
			}
			// who each one is, from the mods' roster
			const s32 nops = modOperativeCount();
			for (int b = 0; nops > 0 && b < n && b < (int)(sizeof(lb->buddyops) / sizeof(lb->buddyops[0])); b++) {
				const s32 cur = modOperativeIndexForHash(lb->buddyops[b]);
				const struct modoperative *curop = cur >= 0 ? modOperativeAt(cur) : NULL;
				char label[24];
				snprintf(label, sizeof(label), "Buddy %d", b + 1);
				ImGui::SetNextItemWidth(200.0f);
				if (ImGui::BeginCombo(label, curop ? curop->name : "random")) {
					if (ImGui::Selectable("random", cur < 0)) {
						netLobbyCmdf("buddies pick %d random", b + 1);
					}
					for (s32 k = 0; k < nops; k++) {
						const struct modoperative *op = modOperativeAt(k);
						ImGui::PushID(k);
						if (op && ImGui::Selectable(op->name, k == cur)) {
							netLobbyCmdf("buddies pick %d %s", b + 1, op->name);
						}
						ImGui::PopID();
					}
					ImGui::EndCombo();
				}
			}
		} else if (n > 0) {
			ImGui::TextDisabled("+ %d Perfect %s", n, n == 1 ? "Buddy" : "Buddies");
		}
	}
}

// the mission loadout: who holds each item the picked mission deals. Anyone
// in the lobby reads it; whoever may set roles deals it.
static void imguiNetplayDrawLoadout(u8 rights, bool inmission)
{
	const struct netteamlobby *lb = &g_NetTeamLobby;
	const bool deals = (rights & NETRIGHT_ROLES) && !inmission;

	if (lb->mode == NETLOBBY_ARENA || !lb->numitems) {
		return;
	}
	ImGui::SeparatorText("Mission loadout");
	for (int i = 0; i < lb->numitems; i++) {
		char name[48];
		char label[NET_MAX_NAME + 32];
		const int holder = netTeamLoadoutHolder(lb, i);

		netTeamLoadoutName(lb->items[i], name, sizeof(name));
		auto seatlabel = [&](int seat) {
			const char *who = "nobody yet";
			for (int c = 0; c < lb->numclients; c++) {
				if (lb->clients[c].seat == seat) {
					who = lb->clients[c].name;
				}
			}
			snprintf(label, sizeof(label), "seat %d: %s%s", seat + 1, who,
					lb->roles[seat] == PLAYERROLE_BOND ? " (operative)" : "");
		};

		seatlabel(holder);
		if (!deals) {
			ImGui::Text("%s", name);
			ImGui::SameLine(220.0f);
			ImGui::TextDisabled("%s", label);
			continue;
		}
		ImGui::PushID(1000 + i);
		ImGui::SetNextItemWidth(220.0f);
		if (ImGui::BeginCombo(name, label)) {
			for (int seat = 0; seat < MAX_PLAYERS; seat++) {
				const int role = lb->roles[seat];
				if (role != PLAYERROLE_BOND && role != PLAYERROLE_COOP) {
					continue;
				}
				seatlabel(seat);
				if (ImGui::Selectable(label, seat == holder) && seat != holder) {
					if (role == PLAYERROLE_BOND) {
						netLobbyCmdf("loadout %d op", (int)lb->items[i]);
					} else {
						netLobbyCmdf("loadout %d %d", (int)lb->items[i], seat + 1);
					}
				}
			}
			ImGui::EndCombo();
		}
		ImGui::PopID();
	}
}

// the three pd mode knobs, for whoever may set them: a slider's line goes
// out when it is let go, not on every step
static void imguiNetplayDrawOptions(u8 rights)
{
	static const char *const names[] = { "enemyhealth", "enemydamage", "enemyaccuracy" };
	static const char *const labels[] = { "Enemy health", "Enemy damage", "Enemy accuracy" };
	static int edit[3] = { -1, -1, -1 };
	const struct netteamlobby *lb = &g_NetTeamLobby;

	if (!(rights & NETRIGHT_OPTIONS)) {
		return;
	}
	ImGui::SeparatorText("Options");
	for (int i = 0; i < 3; i++) {
		int v = edit[i] >= 0 ? edit[i] : (int)lb->options[i];
		ImGui::SetNextItemWidth(220.0f);
		if (ImGui::SliderInt(labels[i], &v, 0, 255)) {
			edit[i] = v;
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && edit[i] >= 0) {
			netLobbyCmdf("options %s %d", names[i], edit[i]);
			edit[i] = -1;
		} else if (!ImGui::IsItemActive()) {
			edit[i] = -1;
		}
	}
	ImGui::TextDisabled("128 is the game's own.");
}

/**
 * A Combat Simulator server's lobby (proto 97): the next match, who is here,
 * the ready-up, and a captain's picks - the playlist row and the simulants.
 */
static void imguiNetplayDrawArenaLobby(void)
{
	static const char *const kSimDiffs[] = { "Meat", "Easy", "Normal", "Hard", "Perfect", "Dark" };
	const bool host = g_NetMode == NETMODE_SERVER;
	const struct netteamlobby *lb = &g_NetTeamLobby;
	const struct netlobbystate *ls = &g_NetLobbyState;
	const u8 rights = netLobbyLocalRights();

	ImGui::SeparatorText("Next match");
	if (!lb->valid) {
		ImGui::TextDisabled("Waiting for the server...");
		return;
	}

	// no row: a captain's own setup, which the lobby state still names
	const char *nextname = (lb->next >= 0 && lb->next < lb->nummatches) ? lb->matches[lb->next]
		: (host && netArenaNextName()[0]) ? netArenaNextName()
		: (ls->valid && ls->arena_name[0]) ? ls->arena_name : "not picked yet";
	if ((rights & NETRIGHT_MATCH) && lb->nummatches) {
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::BeginCombo("##match", nextname)) {
			for (int i = 0; i < lb->nummatches; i++) {
				ImGui::PushID(i);
				if (ImGui::Selectable(lb->matches[i], i == lb->next)) {
					netLobbyCmdf("match %d", i);
				}
				ImGui::PopID();
			}
			if (ImGui::Selectable("Random", false)) {
				netLobbyCmdf("match random");
			}
			ImGui::EndCombo();
		}
	} else {
		ImGui::TextUnformatted(nextname);
	}
	if (ls->valid && ls->arena_name[0]) {
		ImGui::TextDisabled("%s - %s", ls->scenario_name[0] ? ls->scenario_name : "?", ls->arena_name);
	}
	// a listen host's match is its own Combat Sim setup: the game's Match
	// Setup screens change it (the lobby is the only time they may)
	if (host && g_NetHostArena && !lb->nummatches) {
		if (ImGui::Button("Match Setup...")) {
			netMenuOpenMatchSetup();
		}
		ImGui::SameLine();
		ImGui::TextDisabled("Scenario, arena, weapons, limits, simulants.");
	}

	const int diff = lb->simdiff < 6 ? lb->simdiff : 2;
	if (rights & NETRIGHT_SIMS) {
		int sims = lb->numsims;
		ImGui::SetNextItemWidth(120.0f);
		if (ImGui::InputInt("Simulants", &sims, 1, 1)) {
			sims = sims < 0 ? 0 : sims > NET_MAX_BOTS ? NET_MAX_BOTS : sims;
			if (sims != lb->numsims) {
				netLobbyCmdf("sims %d", sims);
			}
		}
		int d = diff;
		ImGui::SetNextItemWidth(160.0f);
		if (ImGui::Combo("Sim difficulty", &d, kSimDiffs, 6) && d != diff) {
			netLobbyCmdf("sims %d %d", (int)lb->numsims, d);
		}
	} else if (lb->numsims) {
		ImGui::TextDisabled("%u %s simulant%s", lb->numsims, kSimDiffs[diff], lb->numsims == 1 ? "" : "s");
	} else {
		ImGui::TextDisabled("No simulants");
	}

	ImGui::SeparatorText("Players");
	imguiNetplayDrawSeatTable(false);

	if (!(host && g_NetHostGhost)) {
		const bool ready = netTeamLocalReady() != 0;
		if (ImGui::Button(ready ? "Not ready" : "Ready", ImVec2(120.0f, 0.0f))) {
			netTeamSetReady(!ready);
		}
		ImGui::SameLine();
		ImGui::TextDisabled(ready ? "Waiting for the others." : "The match starts when everyone is ready.");
	}
	if (rights & NETRIGHT_START) {
		if (ImGui::Button("Start now", ImVec2(120.0f, 0.0f))) {
			netLobbyCmdf("start");
		}
		ImGui::SameLine();
		ImGui::TextDisabled("Ready or not.");
	}
}

static void imguiNetplayDrawLobby(void)
{
	const bool host = g_NetMode == NETMODE_SERVER;
	const struct netteamlobby *lb = &g_NetTeamLobby;
	char stagename[96];

	if (host) {
		ImGui::Text("Hosting on port %u", g_NetServerPort);
		imguiNetplayDrawReach();
		imguiNetplayDrawSignIn();
	} else {
		ImGui::Text("Joined %s", g_NetLastJoinAddr);
		if (g_NetLocalClient && g_NetLocalClient->state < CLSTATE_LOBBY) {
			ImGui::SameLine();
			ImGui::TextDisabled("- connecting...");
		}
	}
	ImGui::SameLine(ImGui::GetContentRegionAvail().x - imguiNetplayButtonWidth("Leave") + ImGui::GetCursorPosX());
	if (ImGui::Button("Leave")) {
		netDisconnect();
		return;
	}

	// a Combat Simulator server's lobby is its own (proto 97)
	if (lb->valid && lb->mode == NETLOBBY_ARENA) {
		imguiNetplayDrawArenaLobby();
		return;
	}

	// what a captain may change here; at the host, everything (proto 97)
	const u8 rights = netLobbyLocalRights();

	ImGui::SeparatorText("Mission");

	if (host || ((rights & NETRIGHT_STAGE) && lb->valid)) {
		// the host's list, gated by the host's save, like the Team Missions
		// menu; a captain sees the same list from the lobby's unlock bits
		const s32 cur = host ? g_NetTeamStageIndex : (s32)lb->stageindex;
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::BeginCombo("##stage", imguiNetplayStageName(cur, stagename, sizeof(stagename)))) {
			for (s32 i = 0; i < NUM_SOLOSTAGES; i++) {
				const bool unlocked = host ? netTeamStageUnlocked(i) != 0 : (i < 32 && (lb->unlocked & (1u << i)) != 0);
				char name[96];
				imguiNetplayStageName(i, name, sizeof(name));
				ImGui::BeginDisabled(!unlocked);
				if (ImGui::Selectable(name, i == cur)) {
					if (host) {
						netTeamSetStage(i);
					} else {
						netLobbyCmdf("stage %d", (int)i);
					}
				}
				ImGui::EndDisabled();
				if (!unlocked && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					ImGui::SetTooltip(host ? "Locked on this save." : "Locked on the host's save.");
				}
			}
			ImGui::EndCombo();
		}
	} else if (lb->valid) {
		ImGui::TextUnformatted(imguiNetplayStageName(lb->stageindex, stagename, sizeof(stagename)));
	}
	if (host || ((rights & NETRIGHT_DIFF) && lb->valid)) {
		// three, as the Captain menu: pd mode is always on in a team mission,
		// so its sliders already are what Perfect Dark adds
		int diff = host ? g_NetTeamDifficulty : (int)(lb->difficulty & 3);
		if (diff > DIFF_PA) {
			diff = DIFF_PA;
		}
		ImGui::SetNextItemWidth(180.0f);
		if (ImGui::Combo("Difficulty", &diff, kDiffNames, DIFF_PA + 1)) {
			if (host) {
				netTeamSetDifficulty(diff);
			} else {
				netLobbyCmdf("diff %d", diff);
			}
		}
	} else if (lb->valid) {
		ImGui::TextDisabled("%s", kDiffNames[lb->difficulty & 3]);
	}
	if (!host && !lb->valid) {
		ImGui::TextDisabled("Waiting for the host...");
	}

	ImGui::SeparatorText("Seats");
	if (lb->valid) {
		imguiNetplayDrawSeatTable(false);
	}

	// the ready-up: every seated player readies and the mission starts; a
	// --dedicated host is not a player and has no button
	if (!(host && g_NetHostGhost)) {
		const bool ready = netTeamLocalReady() != 0;
		if (ImGui::Button(ready ? "Not ready" : "Ready", ImVec2(120.0f, 0.0f))) {
			netTeamSetReady(!ready);
		}
		ImGui::SameLine();
		ImGui::TextDisabled(ready ? "Waiting for the others." : "The mission starts when everyone is ready.");
	}

	if (host) {
		char why[96];
		const bool can = netTeamCanStart(why, sizeof(why)) != 0;
		ImGui::BeginDisabled(!can);
		if (ImGui::Button("Start now", ImVec2(120.0f, 0.0f))) {
			netTeamStart();
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (can) {
			ImGui::TextDisabled("Everyone seated has a role.");
		} else {
			ImGui::TextDisabled("%s", why);
		}
	} else if (rights & NETRIGHT_START) {
		// only where the host's Captain.Allow lists start
		if (ImGui::Button("Start now", ImVec2(120.0f, 0.0f))) {
			netLobbyCmdf("start");
		}
		ImGui::SameLine();
		ImGui::TextDisabled("Ready or not: the host says why if it can't.");
	} else {
		ImGui::TextDisabled("Or the host starts it.");
	}

	if (lb->valid) {
		imguiNetplayDrawLoadout(rights, false);
		imguiNetplayDrawOptions(rights);
	}
}

/* ---------------------------------------------------------------- roster --- */

/**
 * What the engine actually has, seat by seat - not the lobby's picture. The
 * role column is g_Vars.playerroles[]; "is" is what the bond / coopplayers /
 * antiplayers pointers say, so a disagreement between the two shows. Idle
 * seats (a role, no client) and the host's ghost show here too.
 */
static void imguiNetplayDrawEngineSeats(void)
{
	ImGui::SeparatorText("Engine seats");
	ImGui::TextDisabled("operative %d, co-op %d, counter-op %d, %d player(s)%s",
			g_Vars.bondplayernum, g_Vars.coopplayernum, g_Vars.antiplayernum, PLAYERCOUNT(),
			g_NetHostGhost ? ", host is a ghost" : "");

	if (!ImGui::BeginTable("##engineseats", 6, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		return;
	}
	ImGui::TableSetupColumn("seat");
	ImGui::TableSetupColumn("role");
	ImGui::TableSetupColumn("is");
	ImGui::TableSetupColumn("who", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableSetupColumn("pick");
	ImGui::TableSetupColumn("state");
	ImGui::TableHeadersRow();

	for (s32 i = 0; i < PLAYERCOUNT() && i < MAX_PLAYERS; i++) {
		struct player *pl = g_Vars.players[i];
		if (!pl) {
			continue;
		}

		const char *is = "-";
		if (pl == g_Vars.bond) {
			is = "operative";
		} else if (g_Vars.coopplayers[i] == pl) {
			is = "co-op";
		} else if (g_Vars.antiplayers[i] == pl) {
			is = "counter-op";
		}

		const struct netclient *who = NULL;
		for (s32 c = 0; c < g_NetMaxClients; c++) {
			if (g_NetClients[c].state >= CLSTATE_LOBBY && g_NetClients[c].player == pl) {
				who = &g_NetClients[c];
				break;
			}
		}

		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		imguiOverlayTextMono("%d", i + 1);
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(kRoleNames[(u32)g_Vars.playerroles[i] < ARRAYCOUNT(kRoleNames) ? g_Vars.playerroles[i] : 0]);
		ImGui::TableNextColumn();
		if (pl == g_Vars.bond) {
			ImGui::TextColored(imguiOverlayColourWarn(), "%s", is);
		} else {
			ImGui::TextUnformatted(is);
		}
		ImGui::TableNextColumn();
		if (who) {
			ImGui::Text("%s%s%s", who->settings.name, who == g_NetLocalClient ? " (you)" : "", who->id == 0 ? " (host)" : "");
		} else {
			ImGui::TextDisabled("idle - no player");
		}
		ImGui::TableNextColumn();
		imguiOverlayTextMono("%d", g_PlayerConfigsArray[g_Vars.playerstats[i].mpindex].teamagentindex);
		ImGui::TableNextColumn();
		const struct chrdata *chr = pl->prop ? pl->prop->chr : NULL;
		const bool hidden = chr && (chr->chrflags & CHRCFLAG_HIDDEN);
		const bool cloaked = chr && (chr->hidden & CHRHFLAG_CLOAKED);
		if (pl->isdead) {
			ImGui::TextColored(imguiOverlayColourBad(), "dead");
		} else {
			imguiOverlayTextMono("%d%%", (int)(pl->bondhealth * 100.0f + 0.5f));
		}
		if (hidden || cloaked || pl->invincible) {
			ImGui::SameLine();
			ImGui::TextDisabled("%s%s%s", hidden ? " hidden" : "", cloaked ? " cloaked" : "", pl->invincible ? " invincible" : "");
		}
	}
	ImGui::EndTable();
}

static void imguiNetplayDrawRoster(void)
{
	const bool host = g_NetMode == NETMODE_SERVER;
	char stagename[96];

	if (g_MissionConfig.isteam) {
		ImGui::TextUnformatted(imguiNetplayStageName(g_MissionConfig.stageindex, stagename, sizeof(stagename)));
		ImGui::SameLine();
		ImGui::TextDisabled("%s", kDiffNames[g_MissionConfig.difficulty & 3]);
	} else {
		ImGui::TextDisabled("Not a team mission.");
	}
	ImGui::SameLine(ImGui::GetContentRegionAvail().x - imguiNetplayButtonWidth("Leave") + ImGui::GetCursorPosX());
	if (ImGui::Button("Leave")) {
		netDisconnect();
		return;
	}
	ImGui::TextDisabled(host ? "Hosting." : "Joined. The mission ends on the host's word.");

	ImGui::SeparatorText("Seats");
	if (g_NetTeamLobby.valid) {
		imguiNetplayDrawSeatTable(true);
	}

	imguiNetplayDrawEngineSeats();
}

/* --------------------------------------------------------------- the window --- */

void imguiNetplayDrawPanel(void)
{
	imguiNetplayInit();

	if (g_NetMode == NETMODE_NONE) {
		imguiNetplayDrawOffline();
		return;
	}

	// Three pages and not one long one. On one page the seats, the mods and
	// the chat scrolled past each other and the chat was left a sliver at the
	// bottom; a page each, they fit a Deck without scrolling.
	if (!ImGui::BeginTabBar("##netsession")) {
		return;
	}

	const bool hub = imguiNetplayInHub();
	const bool rejected = g_NetServerMods.valid && g_NetServerMods.verdict == NETMODS_REJECTED;
	char label[48];

	if (ImGui::BeginTabItem(hub ? "Lobby###netmain" : "Mission###netmain")) {
		if (hub) {
			imguiNetplayDrawLobby();
		} else {
			imguiNetplayDrawRoster();
		}
		ImGui::EndTabItem();
	}

	// lines that came in while the chat was not the page in front
	const s32 unread = netChatLogCount() - s_chatSeen;
	if (unread > 0) {
		snprintf(label, sizeof(label), "Chat (%d)###netchattab", unread);
	} else {
		snprintf(label, sizeof(label), "Chat###netchattab");
	}
	if (g_NetMode != NETMODE_NONE && ImGui::BeginTabItem(label)) {
		imguiNetplayDrawChat();
		ImGui::EndTabItem();
	}

	// a refusal over the mods brings its own page to the front, once
	static bool s_modsShown = false;
	snprintf(label, sizeof(label), "Mods (%d)###netmodstab", netModsLocal()->count);
	if (g_NetMode != NETMODE_NONE && ImGui::BeginTabItem(label, NULL,
			(rejected && !s_modsShown) ? ImGuiTabItemFlags_SetSelected : 0)) {
		imguiNetplayDrawModsBody();
		ImGui::EndTabItem();
	}
	s_modsShown = rejected;

	ImGui::EndTabBar();
}
