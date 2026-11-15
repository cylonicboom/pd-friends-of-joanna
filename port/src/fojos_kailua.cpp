// fojOS for kai's lua and the spectator: Lua, noclip, teleport.
// Registered through fojos.h; the shell is imgui_overlay.cpp.

#include "fojos_internal.h"

static bool g_ImGuiOverlayShowLua = false;

// Reload and run are asked for while the panel draws and done once the
// overlay has rendered, between two game frames.
static bool g_ImGuiLuaReloadPending = false;
static bool g_ImGuiLuaRunPending = false;
static char g_ImGuiLuaInput[256];
static char g_ImGuiLuaResult[512];
static bool g_ImGuiLuaResultOk = true;

void fojosSetFreeCamQuery(bool (*isOn)(void))
{
	g_ImGuiOverlayFreeCamQuery = isOn;
}

static void imguiOverlayDrawLuaPanel(void)
{
	if (!g_LuaAiEnabled) {
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextDisabled("Lua is off: there is no scripts/init.lua, or Game.LuaAiMode is 0. "
				"It is decided at startup.");
		ImGui::PopTextWrapPos();
		return;
	}

	ImGui::Text("State: %s", luaaiGetState() ? "loaded" : "not built yet");
	ImGui::Text("Director entries: %d", luaMenuCount());

	if (ImGui::Button("Reload scripts")) {
		g_ImGuiLuaReloadPending = true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Close the Lua state and run scripts/init.lua again.\n"
				"Effects the old scripts turned on stay on until the next stage.");
	}

	ImGui::SeparatorText("Readouts");
	{
		bool fps = g_LuaShowFps != 0;
		bool mem = g_LuaShowMem != 0;

		if (ImGui::Checkbox("Frame rate", &fps)) {
			g_LuaShowFps = fps;
		}
		if (ImGui::Checkbox("Vertex pool", &mem)) {
			g_LuaShowMem = mem;
		}
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextDisabled("Drawn on the HUD. pd.perf() reports both switches.");
		ImGui::PopTextWrapPos();

		s32 texlabels = gfx_texlabels_max;
		ImGui::SetNextItemWidth(120.0f);
		if (ImGui::SliderInt("Texture tags", &texlabels, 0, 64)) {
			gfx_texlabels_max = texlabels;
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("pd.texlabels(n): tag the n textures nearest the screen centre with\n"
					"their texnum (m: the model file num). pd.tex_visible() reads the same list.");
		}
	}

	ImGui::SeparatorText("Run");
	ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Run").x - ImGui::GetStyle().FramePadding.x * 2.0f
			- ImGui::GetStyle().ItemSpacing.x);
	if (ImGui::InputText("##LuaInput", g_ImGuiLuaInput, sizeof(g_ImGuiLuaInput),
				ImGuiInputTextFlags_EnterReturnsTrue)) {
		g_ImGuiLuaRunPending = true;
		ImGui::SetKeyboardFocusHere(-1);
	}
	ImGui::SameLine();
	if (ImGui::Button("Run")) {
		g_ImGuiLuaRunPending = true;
	}
	ImGui::PushTextWrapPos(0.0f);
	ImGui::TextDisabled("One line, under the AI instruction budget. An expression shows its value.");
	ImGui::PopTextWrapPos();

	if (g_ImGuiLuaResult[0] != '\0') {
		if (g_ImGuiLuaResultOk) {
			ImGui::TextWrapped("%s", g_ImGuiLuaResult);
		} else {
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
			ImGui::TextWrapped("%s", g_ImGuiLuaResult);
			ImGui::PopStyleColor();
		}
	}
}

// Runs after the overlay has rendered: the game frame is finished and the
// next has not started, so no Lua call or AI tick is under way.
static void imguiOverlayRunLuaRequests(void)
{
	if (g_ImGuiLuaReloadPending) {
		g_ImGuiLuaReloadPending = false;
		luaaiReload();
		snprintf(g_ImGuiLuaResult, sizeof(g_ImGuiLuaResult), "reloaded scripts/init.lua");
		g_ImGuiLuaResultOk = true;
	}

	if (g_ImGuiLuaRunPending) {
		g_ImGuiLuaRunPending = false;
		if (g_ImGuiLuaInput[0] != '\0') {
			g_ImGuiLuaResultOk = luaMenusRunString(g_ImGuiLuaInput, g_ImGuiLuaResult,
					sizeof(g_ImGuiLuaResult)) != 0;
		}
	}
}

// The bar queues a place to go; the spectator is what can take you there.
static void imguiOverlayRunTeleportRequest(void)
{
	if (g_ImGuiTeleportPending) {
		g_ImGuiTeleportPending = false;

		if (g_MainChangeToStageNum < 0 && g_Vars.currentplayer && g_Vars.currentplayer->prop) {
			// A prop is a thing to stand beside; modSpectateTeleportNear
			// finds the clear spot (the pd.teleport_to_chr recipe). Only when
			// nothing around it is clear do we land on the bare position.
			if (!(g_ImGuiTeleportProp && imguiOverlayPropIsCurrent(g_ImGuiTeleportProp)
					&& modSpectateTeleportNear(g_ImGuiTeleportProp))) {
				modSpectateTeleport(&g_ImGuiTeleportPos, g_ImGuiTeleportEye);
			}
		}
		g_ImGuiTeleportProp = NULL;
	}
}

static const struct fojosWindow g_FojosKaiLuaWindows[] = {
	{ 160, "Lua",         "Fojo Lua",         &g_ImGuiOverlayShowLua,         imguiOverlayDrawLuaPanel,         420.0f, 300.0f, 0.0f, 0.75f, NULL, kFojoDev  },
};

static void imguiOverlayCmdReloadLua(void)   { g_ImGuiLuaReloadPending = true; }
// Noclip is DabDavis's spectator (modspectate.c): the player prop kept, not
// collided with or noticed, rooms from the portal walk. Nothing else toggles
// it live - --spectate and the ini only - so this is the way in.
static void imguiOverlayCmdNoclip(void)      { modSpectateSetOn(!modSpectateIsOn()); }
static void imguiOverlayCmdTeleport(void) { /* argument stage does the work */ }

static const struct fojosCommand g_FojosKaiLuaCommands[] = {
	{ 100, "Reload Lua",               imguiOverlayCmdReloadLua },
	{ 160, "Noclip",                   imguiOverlayCmdNoclip },
	{ 190, "Teleport to",              imguiOverlayCmdTeleport, kFojoArgAnchor, imguiOverlayVerbTeleport },
};

static void fojosKaiLuaRuntimeView(void)
{
	bool noclip = modSpectateIsOn();
	if (ImGui::Checkbox("Noclip", &noclip)) {
		modSpectateSetOn(noclip);
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Spectator: the player prop flies, is not collided with and not noticed.\n"
				"Look + move to fly; ! in the bar teleports to a pad, an entity or a room.");
	}
}

static bool fojosKaiLuaFreeCam(void)
{
	return modSpectateIsOn();
}

// what the debugger shows for kai's lua and spectator
void fojosKaiLuaRegister(void)
{
	fojosSetFreeCamQuery(fojosKaiLuaFreeCam);
	fojosRegisterSection("Runtime/view", fojosKaiLuaRuntimeView);
	for (size_t i = 0; i < sizeof(g_FojosKaiLuaWindows) / sizeof(g_FojosKaiLuaWindows[0]); ++i) {
		fojosRegisterWindow(&g_FojosKaiLuaWindows[i]);
	}
	for (size_t i = 0; i < sizeof(g_FojosKaiLuaCommands) / sizeof(g_FojosKaiLuaCommands[0]); ++i) {
		fojosRegisterCommand(&g_FojosKaiLuaCommands[i]);
	}
	fojosRegisterAfterRender(imguiOverlayRunLuaRequests);
	fojosRegisterAfterRender(imguiOverlayRunTeleportRequest);
}
