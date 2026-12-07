// fojOS for four-player Team Missions: Players, add and drop a player, KB+M handoff.
// Registered through fojos.h; the shell is imgui_overlay.cpp.

#include "fojos_internal.h"

static bool g_ImGuiOverlayShowPlayers = false;
static bool g_ImGuiDropLastPlayerPending = false;
static bool g_ImGuiAddPlayerPending = false;
static struct fileguid g_ImGuiAddPlayerGuid;
static bool g_ImGuiPlayersFocusPicker = false;
static s32 g_ImGuiPlayersPick = -1;

// Hot join. Both requests are deferred to after the overlay renders, like the
// Lua reload and the saves flush - a player must not appear or vanish half way
// through a frame that is iterating players.
static void imguiOverlayRunPlayerRequests(void)
{
	if (g_ImGuiDropLastPlayerPending) {
		g_ImGuiDropLastPlayerPending = false;

		if (hotjoinAvailable() && g_MainChangeToStageNum < 0) {
			hotjoinDropLastPlayer();
		} else {
			sysLogPrintf(LOG_NOTE, "IMGUI: drop player: no team mission running");
		}
	}

	if (g_ImGuiAddPlayerPending) {
		g_ImGuiAddPlayerPending = false;

		if (hotjoinAvailable() && g_MainChangeToStageNum < 0) {
			hotjoinAddPlayer(&g_ImGuiAddPlayerGuid);
		} else {
			sysLogPrintf(LOG_NOTE, "IMGUI: add player: no team mission running");
		}
	}
}

// Window > Players. One row per slot; the last live slot can leave, the first
// free slot can be filled from the profile list. Slot numbers are shown 1-based
// as the game's menus do; the engine's playernum is one less.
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

static void imguiOverlayDrawPlayersPanel(void)
{
	const s32 count = PLAYERCOUNT();
	const s32 freeslot = hotjoinFreeSlot();
	const s32 lastslot = hotjoinLastSlot();
	const bool live = hotjoinAvailable();

	if (!live) {
		ImGui::TextDisabled("Players can join and leave a running Team Mission.");
		if (g_Vars.stagenum < STAGE_TITLE && !g_MissionConfig.isteam) {
			ImGui::TextDisabled("This is not a team mission.");
		}
	}

	const s32 kbmlive = inputKbmPlayer();
	const s32 kbmsaved = inputKbmGetSaved();

	if (ImGui::BeginTable("##fojoplayers", 5, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		ImGui::TableSetupColumn("slot");
		ImGui::TableSetupColumn("profile", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("state");
		ImGui::TableSetupColumn("kb+m");
		ImGui::TableSetupColumn("##act");
		ImGui::TableHeadersRow();

		for (s32 i = 0; i < MAX_PLAYERS; i++) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			imguiOverlayTextMono("%d", i + 1);
			ImGui::TableNextColumn();

			if (i < count && g_Vars.players[i]) {
				const struct mpplayerconfig *cfg = &g_PlayerConfigsArray[g_Vars.playerstats[i].mpindex];
				const bool bound = cfg->fileguid.fileid || cfg->fileguid.deviceserial;

				ImGui::TextUnformatted(cfg->base.name);
				ImGui::TableNextColumn();
				if (i == g_Vars.bondplayernum) {
					ImGui::TextDisabled("operative");
				} else if (g_Vars.players[i]->isdead) {
					ImGui::TextColored(ImVec4(0.9f, 0.45f, 0.45f, 1.0f), "dead");
				} else {
					ImGui::TextColored(ImVec4(0.5f, 0.86f, 0.6f, 1.0f), bound ? "live" : "live, no file");
				}
				ImGui::TableNextColumn();
				ImGui::PushID(i);
				if (ImGui::RadioButton("##kbm", i == kbmlive)) {
					imguiOverlayKbmGive(i);
				}
				if (ImGui::IsItemHovered()) {
					if (i == kbmlive && kbmsaved != kbmlive) {
						ImGui::SetTooltip("Keyboard and mouse are here because player %d is not seated.\nThey go back when player %d is.", kbmsaved + 1, kbmsaved + 1);
					} else if (i == kbmlive) {
						ImGui::SetTooltip("This player has the keyboard and mouse.");
					} else {
						ImGui::SetTooltip("Give the keyboard and mouse to this player.");
					}
				}
				ImGui::TableNextColumn();
				ImGui::BeginDisabled(i != lastslot || g_ImGuiDropLastPlayerPending);
				if (ImGui::Button("Drop")) {
					g_ImGuiDropLastPlayerPending = true;
				}
				ImGui::EndDisabled();
				if (i != lastslot && i != g_Vars.bondplayernum && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					ImGui::SetTooltip("Only the last slot can leave for now.");
				}
				ImGui::PopID();
			} else {
				ImGui::TextDisabled("-");
				ImGui::TableNextColumn();
				ImGui::TextDisabled("free");
				ImGui::TableNextColumn();
				if (i == kbmsaved && kbmsaved != kbmlive) {
					ImGui::TextDisabled("saved");
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Keyboard and mouse come back here when this seat fills.");
					}
				}
				ImGui::TableNextColumn();
				ImGui::PushID(i);
				ImGui::BeginDisabled(i != freeslot);
				if (ImGui::Button("Add...")) {
					g_ImGuiPlayersFocusPicker = true;
				}
				ImGui::EndDisabled();
				ImGui::PopID();
			}
		}

		ImGui::EndTable();
	}

	if (freeslot >= 0) {
		ImGui::SeparatorText("Profile for the next seat");

		// the list is a snapshot: rescan when the panel comes up, or on demand
		static int lastDrawnFrame = -10;
		if (ImGui::GetFrameCount() - lastDrawnFrame > 1) {
			hotjoinInvalidateProfiles();
		}
		lastDrawnFrame = ImGui::GetFrameCount();

		const s32 nprof = hotjoinProfileCount();

		if (ImGui::SmallButton("Rescan paks")) {
			hotjoinInvalidateProfiles();
			g_ImGuiPlayersPick = -1;
		}
		ImGui::SameLine();
		ImGui::TextDisabled("%d profile%s", nprof, nprof == 1 ? "" : "s");

		if (nprof == 0) {
			ImGui::TextDisabled("No profiles on any pak yet.");
		}

		if (g_ImGuiPlayersFocusPicker) {
			ImGui::SetKeyboardFocusHere();
			g_ImGuiPlayersFocusPicker = false;
		}

		if (ImGui::BeginListBox("##fojoprofiles", ImVec2(-FLT_MIN, ImGui::GetTextLineHeightWithSpacing() * 6.5f))) {
			for (s32 i = 0; i < nprof; i++) {
				char name[32];
				struct fileguid guid;
				s32 bound;

				if (!hotjoinProfileInfo(i, name, sizeof(name), &guid, &bound)) {
					continue;
				}

				ImGui::PushID(i);
				ImGui::BeginDisabled(bound >= 0);
				if (ImGui::Selectable(name[0] ? name : "(unnamed)", g_ImGuiPlayersPick == i)) {
					g_ImGuiPlayersPick = i;
				}
				ImGui::EndDisabled();
				if (bound >= 0) {
					ImGui::SameLine();
					ImGui::TextDisabled("in slot %d", bound + 1);
				}
				ImGui::PopID();
			}
			ImGui::EndListBox();
		}

		{
			char name[32];
			struct fileguid guid;
			s32 bound = -1;
			const bool havepick = g_ImGuiPlayersPick >= 0
				&& hotjoinProfileInfo(g_ImGuiPlayersPick, name, sizeof(name), &guid, &bound)
				&& bound < 0;

			ImGui::BeginDisabled(!havepick || g_ImGuiAddPlayerPending);
			if (ImGui::Button("Load & spawn")) {
				g_ImGuiAddPlayerGuid = guid;
				g_ImGuiAddPlayerPending = true;
				g_ImGuiPlayersPick = -1;
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::TextDisabled("into slot %d", freeslot + 1);
		}
	}

	if (hotjoinLastMessage()[0]) {
		ImGui::Separator();
		ImGui::TextDisabled("%s", hotjoinLastMessage());
	}
}

static const struct fojosWindow g_FojosPort4pWindows[] = {
	{ 180, "Players",     "Fojo Players",     &g_ImGuiOverlayShowPlayers,     imguiOverlayDrawPlayersPanel,     420.0f, 340.0f, 0.5f, 0.35f, NULL, kFojoUser },
};

// Hot join: a friend walks into or out of a running team mission. Both go
// through hotjoin.c and run after the overlay renders (imguiOverlayRunPlayerRequests).
static void imguiOverlayCmdDropLastPlayer(void) { g_ImGuiDropLastPlayerPending = true; }
static void imguiOverlayCmdAddPlayer(void)
{
	g_ImGuiOverlayShowPlayers = true;
	imguiOverlayBringFlagToCurrentWorkspace(&g_ImGuiOverlayShowPlayers);
	g_ImGuiPlayersFocusPicker = true;
}

// Editor pause: every ailist stops advancing at chraiExecute, the rest of
// the tick runs. A chr mid-action finishes the action; that is c-ai-pause.
// keyboard+mouse ownership; the Players panel's kb+m column does the same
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
