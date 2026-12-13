// fojOS for four-player Team Missions: Seats (pad, profile, role and kb+m per
// seat, before and during a mission), add and drop a player, KB+M handoff.
// Registered through fojos.h; the shell is imgui_overlay.cpp.

#include "fojos_internal.h"
#include "mpprofiles.h"
#include "optionsmenu.h"

extern "C" s32 mainmenuSeatRoleOptions(s32 seat, const s32 **options);
extern "C" bool mainmenuSetSeatRole(s32 seat, s32 role);
extern "C" const uintptr_t g_PlayerRoleNames[];
extern "C" void joyReset(void);
extern "C" bool menuChangeRealitySoon(void);

static bool g_ImGuiOverlayShowSeats = false;
static bool g_ImGuiDropLastPlayerPending = false;
static bool g_ImGuiSeatsFocusFree = false;
static s32 g_ImGuiSeatsDrawnFrame = -10;
static char g_ImGuiSeatsMessage[96] = "";

// one seat change, run by imguiOverlayRunPlayerRequests after the frame
enum { SEATREQ_NONE, SEATREQ_SEAT, SEATREQ_UNSEAT, SEATREQ_ADD };
static s32 g_ImGuiSeatsReq = SEATREQ_NONE;
static struct fileguid g_ImGuiSeatsReqGuid = { 0, 0 };
static s32 g_ImGuiSeatsReqSeat = -1;

static void imguiSeatsSay(const char *msg)
{
	snprintf(g_ImGuiSeatsMessage, sizeof(g_ImGuiSeatsMessage), "%s", msg);
}

// A person who sits down in a seat that a buddy or nobody holds is playing:
// the seat becomes a Co-Operative one. Only between missions, only for a seat
// with a pad (mainmenuSetSeatRole refuses the rest), never under netplay.
static void imguiSeatsMakeHuman(s32 seat)
{
	if (seat <= 0 || seat >= MAX_PLAYERS || g_NetMode || mpProfileSeatsLocked()) {
		return;
	}

	const s32 role = g_Vars.playerroles[seat];

	if (role == PLAYERROLE_BUDDY || role == PLAYERROLE_NONE) {
		mainmenuSetSeatRole(seat, PLAYERROLE_COOP);
	}
}

static void imguiSeatsRunClaim(void)
{
	if (inputClaimSeat() < 0) {
		return;
	}

	// a claim lives only while its popup is on screen: a press of A in the
	// game must never move a pad
	if (g_ImGuiSeatsDrawnFrame != ImGui::GetFrameCount()) {
		inputClaimCancel();
		return;
	}

	s32 from = -1;
	const s32 seat = inputClaimPoll(&from);

	if (seat < 0) {
		return;
	}

	char msg[96];

	if (from == seat) {
		snprintf(msg, sizeof(msg), "that pad is already seat %d", seat + 1);
	} else {
		if (from >= 0) {
			imguiOverlayPadSlotsSwapped(seat, from);
		}
		joyReset();
		saveQueueMarkConfig();
		imguiSeatsMakeHuman(seat);

		if (from >= 0) {
			snprintf(msg, sizeof(msg), "pad moved to seat %d, seat %d's pad to seat %d", seat + 1, seat + 1, from + 1);
		} else {
			snprintf(msg, sizeof(msg), "pad moved to seat %d", seat + 1);
		}
	}

	imguiSeatsSay(msg);
}

// Seat changes and hot join are deferred to after the overlay renders, like
// the Lua reload and the saves flush - a player must not appear, vanish or
// change profile half way through a frame that is iterating players.
static void imguiOverlayRunPlayerRequests(void)
{
	imguiSeatsRunClaim();

	if (g_ImGuiDropLastPlayerPending) {
		g_ImGuiDropLastPlayerPending = false;

		if (hotjoinAvailable() && g_MainChangeToStageNum < 0) {
			hotjoinDropLastPlayer();
		} else {
			sysLogPrintf(LOG_NOTE, "IMGUI: drop player: no team mission running");
		}
	}

	const s32 req = g_ImGuiSeatsReq;
	const s32 seat = g_ImGuiSeatsReqSeat;

	if (req == SEATREQ_NONE) {
		return;
	}

	g_ImGuiSeatsReq = SEATREQ_NONE;

	if (req == SEATREQ_ADD) {
		if (hotjoinAvailable() && g_MainChangeToStageNum < 0) {
			hotjoinAddPlayer(&g_ImGuiSeatsReqGuid);
		} else {
			sysLogPrintf(LOG_NOTE, "IMGUI: add player: no team mission running");
		}
		return;
	}

	// the window greys the picker, but the request runs a frame later and
	// something may have been edited in between
	if (saveQueueIsDirty()) {
		imguiSeatsSay("edits still waiting to be written; nothing done");
		return;
	}

	s32 ret;
	const struct fileguid prev = g_PlayerConfigsArray[seat].fileguid;

	if (req == SEATREQ_UNSEAT) {
		ret = mpProfileUnseat(seat);
	} else {
		ret = mpProfileSeat(&g_ImGuiSeatsReqGuid, seat);
	}

	char msg[96];

	if (ret == MPPROFILE_SEAT_OK) {
		const struct fileguid *now = &g_PlayerConfigsArray[seat].fileguid;
		const bool changed = now->fileid != prev.fileid || now->deviceserial != prev.deviceserial;

		if (req == SEATREQ_SEAT) {
			imguiSeatsMakeHuman(seat);
		}

		// Player 1's profile is who plays the Reality, and the Institute
		// they stand in was built for the one before (the head among it).
		// Until a seat can take a new player live, a new player 1 picks
		// the Reality again, as Switch Reality does.
		if (seat == 0 && changed && menuChangeRealitySoon()) {
			snprintf(msg, sizeof(msg), "player 1 changed: pick the Reality again");
		} else {
			snprintf(msg, sizeof(msg), req == SEATREQ_SEAT ? "seated in %d" : "seat %d back to its default", seat + 1);
		}
	} else {
		snprintf(msg, sizeof(msg), "seat %d: %s", seat + 1, imguiProfilesSeatError(ret));
	}

	imguiSeatsSay(msg);
}

// Hand the keyboard and mouse to a seat and save it. The live owner falls
// through to the next seated player while that seat is empty.
static void imguiOverlayKbmGive(s32 seat)
{
	if (seat < 0 || seat >= MAX_PLAYERS) {
		return;
	}
	inputKbmSetSaved(seat);
	saveQueueMarkConfig();
	sysLogPrintf(LOG_NOTE, "input: keyboard+mouse -> player %d%s", seat + 1,
			inputKbmPlayer() == seat ? "" : " (not seated: next live seat has it until then)");
}

// The pad cell: which device the seat reads. Its number is the device's, so
// two pads of the same make can be told apart; Buzz finds which is which.
static void imguiSeatsDrawPad(s32 seat)
{
	const s32 id = inputGetAssignedControllerId(seat);

	if (id >= 0) {
		ImGui::TextUnformatted(inputGetConnectedControllerName(id));
	} else {
		ImGui::TextDisabled("-");
	}
}

// Claim moves whichever pad presses A next into this seat; Buzz rumbles the
// seat's pad so its holder knows.
static void imguiSeatsDrawClaim(s32 seat)
{
	const s32 claiming = inputClaimSeat();

	ImGui::BeginDisabled(claiming >= 0 && claiming != seat);
	if (ImGui::Button("Claim")) {
		if (inputClaimStart(seat)) {
			ImGui::OpenPopup("##claim");
		} else {
			imguiSeatsSay("no pads connected");
		}
	}
	ImGui::EndDisabled();
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Whoever presses A on their pad next sits in seat %d.", seat + 1);
	}

	if (ImGui::BeginPopup("##claim")) {
		if (inputClaimSeat() != seat) {
			// a pad took the seat last frame
			ImGui::CloseCurrentPopup();
		}
		ImGui::Text("Seat %d: press A on the pad.", seat + 1);
		ImGui::TextDisabled("B cancels.");
		ImGui::EndPopup();
	} else if (claiming == seat) {
		// B, Escape or a click elsewhere closed it
		inputClaimCancel();
	}

	if (inputGetAssignedControllerId(seat) >= 0) {
		ImGui::SameLine();
		if (ImGui::Button("Buzz")) {
			inputRumble(seat, 0.6f, 0.4f);
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Rumble seat %d's pad.", seat + 1);
		}
	}
}

// The profile cell. Between missions: the seat's profile, and a list to put
// another in it. During a team mission: who is playing, and for the next free
// seat a list to bring someone in (hot join).
static void imguiSeatsDrawProfile(s32 seat, bool live, s32 count, s32 freeslot)
{
	const bool locked = mpProfileSeatsLocked() != 0;
	const bool between = !locked && !g_NetMode;
	const bool joinable = live && seat == freeslot && !g_NetMode;
	const char *name;

	if (live && seat < count && g_Vars.players[seat]) {
		name = g_PlayerConfigsArray[g_Vars.playerstats[seat].mpindex].base.name;
	} else if (live) {
		name = NULL;
	} else {
		name = optionsmenuPlayerName(seat);
	}

	if (!between && !joinable) {
		if (name && name[0]) {
			ImGui::TextUnformatted(name);
		} else {
			ImGui::TextDisabled("-");
		}
		if (live && seat < count && g_Vars.players[seat] && g_Vars.players[seat]->isdead) {
			ImGui::SameLine();
			ImGui::TextColored(imguiOverlayColourBad(), "dead");
		}
		return;
	}

	const bool busy = g_ImGuiSeatsReq != SEATREQ_NONE || (between && saveQueueIsDirty());
	char label[48];

	snprintf(label, sizeof(label), "%s##prof", joinable ? "Add..." : (name ? name : "-"));

	if (joinable && g_ImGuiSeatsFocusFree) {
		ImGui::SetKeyboardFocusHere();
		g_ImGuiSeatsFocusFree = false;
	}

	ImGui::BeginDisabled(busy);
	if (ImGui::Button(label)) {
		hotjoinInvalidateProfiles();
		ImGui::OpenPopup("##profiles");
	}
	ImGui::EndDisabled();
	if (busy && between && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
		ImGui::SetTooltip("Edits are waiting to be written. Seats unlock when the save queue\n"
				"flushes (next idle frame, %u frames at most).",
				saveQueueDeadlineFrames() - saveQueueFramesPending());
	}

	if (!ImGui::BeginPopup("##profiles")) {
		return;
	}

	const struct mpplayerconfig *cfg = &g_PlayerConfigsArray[seat];
	const bool hasfile = (cfg->fileguid.fileid || cfg->fileguid.deviceserial) && cfg->fileguid.deviceserial != 0xFFFF;

	if (between && hasfile) {
		if (ImGui::Selectable("(default)")) {
			g_ImGuiSeatsReq = SEATREQ_UNSEAT;
			g_ImGuiSeatsReqSeat = seat;
		}
		ImGui::Separator();
	}

	const s32 nprof = hotjoinProfileCount();

	if (nprof == 0) {
		ImGui::TextDisabled("No profiles on any pak yet.");
	}

	for (s32 i = 0; i < nprof; i++) {
		char pname[32];
		struct fileguid guid;
		s32 bound = -1;

		if (!hotjoinProfileInfo(i, pname, sizeof(pname), &guid, &bound)) {
			continue;
		}

		const s32 at = between ? mpProfileSeatOf(&guid) : bound;

		ImGui::PushID(i);
		ImGui::BeginDisabled(at >= 0);
		if (ImGui::Selectable(pname[0] ? pname : "(unnamed)", at == seat)) {
			g_ImGuiSeatsReq = between ? SEATREQ_SEAT : SEATREQ_ADD;
			g_ImGuiSeatsReqGuid = guid;
			g_ImGuiSeatsReqSeat = seat;
		}
		ImGui::EndDisabled();
		if (at >= 0) {
			ImGui::SameLine();
			ImGui::TextDisabled("seat %d", at + 1);
		}
		ImGui::PopID();
	}

	ImGui::EndPopup();
}

// The role cell: what the Player Roles menu offers this seat, between
// missions; read-only otherwise. Seat 1 is always the Operative.
static void imguiSeatsDrawRole(s32 seat)
{
	const s32 role = g_Vars.playerroles[seat];
	const char *now = (role >= PLAYERROLE_NONE && role <= PLAYERROLE_BUDDY)
		? (const char *)g_PlayerRoleNames[role] : "?";
	const s32 *options;
	const s32 count = mainmenuSeatRoleOptions(seat, &options);

	if (mpProfileSeatsLocked() || g_NetMode || count <= 1) {
		ImGui::TextDisabled("%s", now);
		return;
	}

	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
	if (ImGui::BeginCombo("##role", now)) {
		for (s32 i = 0; i < count; i++) {
			ImGui::PushID(i);
			if (ImGui::Selectable((const char *)g_PlayerRoleNames[options[i]], options[i] == role)) {
				mainmenuSetSeatRole(seat, options[i]);
			}
			ImGui::PopID();
		}
		ImGui::EndCombo();
	}
}

static void imguiSeatsDrawKbm(s32 seat)
{
	const s32 kbmlive = inputKbmPlayer();
	const s32 kbmsaved = inputKbmGetSaved();

	ImGui::BeginDisabled(g_NetMode && seat != 0);
	if (ImGui::RadioButton("##kbm", seat == kbmsaved)) {
		imguiOverlayKbmGive(seat);
	}
	ImGui::EndDisabled();
	if (ImGui::IsItemHovered()) {
		if (seat == kbmsaved && kbmsaved != kbmlive) {
			ImGui::SetTooltip("Keyboard and mouse come back here when this seat fills.\n"
					"Player %d has them until then.", kbmlive + 1);
		} else if (seat == kbmsaved) {
			ImGui::SetTooltip("This seat has the keyboard and mouse.");
		} else {
			ImGui::SetTooltip("Give the keyboard and mouse to this seat.");
		}
	}
}

// Window > Seats. One row per seat, numbered 1-4 as the game's menus do; the
// engine's playernum is one less. Seat N plays with the pad in controller
// slot N, so moving a pad here is moving who plays which player.
static void imguiOverlayDrawSeatsPanel(void)
{
	const s32 count = PLAYERCOUNT();
	const s32 freeslot = hotjoinFreeSlot();
	const s32 lastslot = hotjoinLastSlot();
	const bool live = hotjoinAvailable();

	g_ImGuiSeatsDrawnFrame = ImGui::GetFrameCount();

	if (ImGui::BeginTable("##fojoseats", 6, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		ImGui::TableSetupColumn("seat");
		ImGui::TableSetupColumn("pad", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("profile");
		ImGui::TableSetupColumn("role");
		ImGui::TableSetupColumn("kb+m");
		ImGui::TableSetupColumn("##act");
		ImGui::TableHeadersRow();

		for (s32 i = 0; i < MAX_PLAYERS; i++) {
			const bool mine = !g_NetMode || i == 0;

			ImGui::PushID(i);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			imguiOverlayTextMono("%d", i + 1);
			ImGui::TableNextColumn();
			imguiSeatsDrawPad(i);
			ImGui::TableNextColumn();
			imguiSeatsDrawProfile(i, live, count, freeslot);
			ImGui::TableNextColumn();
			imguiSeatsDrawRole(i);
			ImGui::TableNextColumn();
			imguiSeatsDrawKbm(i);
			ImGui::TableNextColumn();
			if (mine) {
				imguiSeatsDrawClaim(i);
			}
			if (live && i < count && g_Vars.players[i] && i == lastslot && i != g_Vars.bondplayernum) {
				ImGui::SameLine();
				ImGui::BeginDisabled(g_ImGuiDropLastPlayerPending);
				if (ImGui::Button("Drop")) {
					g_ImGuiDropLastPlayerPending = true;
				}
				ImGui::EndDisabled();
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Only the last seat can leave for now.");
				}
			}
			ImGui::PopID();
		}

		ImGui::EndTable();
	}

	if (g_ImGuiSeatsMessage[0]) {
		ImGui::Separator();
		ImGui::TextDisabled("%s", g_ImGuiSeatsMessage);
	}
	if (hotjoinLastMessage()[0]) {
		ImGui::TextDisabled("%s", hotjoinLastMessage());
	}
}

static const struct fojosWindow g_FojosPort4pWindows[] = {
	{ 180, "Seats",       "Fojo Seats",       &g_ImGuiOverlayShowSeats,       imguiOverlayDrawSeatsPanel,       560.0f, 220.0f, 0.5f, 0.35f, NULL, kFojoUser },
};

// Hot join: a friend walks into or out of a running team mission. Both go
// through hotjoin.c and run after the overlay renders (imguiOverlayRunPlayerRequests).
static void imguiOverlayCmdDropLastPlayer(void) { g_ImGuiDropLastPlayerPending = true; }
static void imguiOverlayCmdAddPlayer(void)
{
	g_ImGuiOverlayShowSeats = true;
	imguiOverlayBringFlagToCurrentWorkspace(&g_ImGuiOverlayShowSeats);
	g_ImGuiSeatsFocusFree = true;
}

// keyboard+mouse ownership; the Seats window's kb+m column does the same
static void imguiOverlayCmdKbmNext(void)
{
	const s32 cur = inputKbmPlayer();
	for (s32 n = 1; n <= MAX_PLAYERS; n++) {
		const s32 i = (cur + n) % MAX_PLAYERS;
		if (g_Vars.players[i]) {
			imguiOverlayKbmGive(i);
			return;
		}
	}
}
static void imguiOverlayCmdKbm1(void) { imguiOverlayKbmGive(0); }
static void imguiOverlayCmdKbm2(void) { imguiOverlayKbmGive(1); }
static void imguiOverlayCmdKbm3(void) { imguiOverlayKbmGive(2); }
static void imguiOverlayCmdKbm4(void) { imguiOverlayKbmGive(3); }

static const struct fojosCommand g_FojosPort4pCommands[] = {
	{ 210, "Add player",               imguiOverlayCmdAddPlayer },
	{ 220, "Drop last player",         imguiOverlayCmdDropLastPlayer },
	{ 230, "Pass KB+M to next player", imguiOverlayCmdKbmNext },
	{ 240, "KB+M to player 1",         imguiOverlayCmdKbm1 },
	{ 250, "KB+M to player 2",         imguiOverlayCmdKbm2 },
	{ 260, "KB+M to player 3",         imguiOverlayCmdKbm3 },
	{ 270, "KB+M to player 4",         imguiOverlayCmdKbm4 },
};

// what the debugger shows for four-player Team Missions
void fojosPort4pRegister(void)
{
	for (size_t i = 0; i < sizeof(g_FojosPort4pWindows) / sizeof(g_FojosPort4pWindows[0]); ++i) {
		fojosRegisterWindow(&g_FojosPort4pWindows[i]);
	}
	for (size_t i = 0; i < sizeof(g_FojosPort4pCommands) / sizeof(g_FojosPort4pCommands[0]); ++i) {
		fojosRegisterCommand(&g_FojosPort4pCommands[i]);
	}
	fojosRegisterAfterRender(imguiOverlayRunPlayerRequests);
}
