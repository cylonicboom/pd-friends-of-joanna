// fojOS for netplay: the Netplay window (imgui_netplay.cpp) and the Console
// window, which is the netconsole with somewhere to type.
// Registered through fojos.h; the shell is imgui_overlay.cpp.

#include "fojos_internal.h"

#include <string>
#include <vector>

extern "C" s32 netConsoleQueue(const char *line, void (*reply)(void *ctx, const char *line));

static bool g_ImGuiOverlayShowNetplay = false;
static bool g_ImGuiOverlayShowConsole = false;

// --- console -------------------------------------------------------------
//
// A line typed here runs as root, the same as one typed at the terminal, and
// its replies come back here instead of going to chat. It is queued and run
// from the scheduler (netConsoleRunQueued), because this is drawn in the
// middle of a frame's render and a verb may change the stage.

static std::vector<std::string> s_ConLines;
static std::vector<std::string> s_ConHistory;
static int s_ConHistoryPos = -1;
static char s_ConInput[256] = "";
static bool s_ConScroll = false;
static bool s_ConFocus = true;

static void fojosConsolePush(const char *line)
{
	if (s_ConLines.size() >= 600) {
		s_ConLines.erase(s_ConLines.begin(), s_ConLines.begin() + 100);
	}

	s_ConLines.emplace_back(line);
	s_ConScroll = true;
}

static std::string s_ConEcho;

static void fojosConsoleReply(void *ctx, const char *line)
{
	(void)ctx;

	// the console echoes a root line back for the chat's benefit; it is
	// already on the screen here
	if (!s_ConEcho.empty() && s_ConEcho == line) {
		s_ConEcho.clear();
		return;
	}

	fojosConsolePush(line);
}

static int fojosConsoleInputCallback(ImGuiInputTextCallbackData *data)
{
	if (data->EventFlag != ImGuiInputTextFlags_CallbackHistory || s_ConHistory.empty()) {
		return 0;
	}

	const int last = (int)s_ConHistory.size() - 1;

	if (data->EventKey == ImGuiKey_UpArrow) {
		s_ConHistoryPos = s_ConHistoryPos < 0 ? last : (s_ConHistoryPos > 0 ? s_ConHistoryPos - 1 : 0);
	} else if (data->EventKey == ImGuiKey_DownArrow && s_ConHistoryPos >= 0) {
		s_ConHistoryPos = s_ConHistoryPos < last ? s_ConHistoryPos + 1 : -1;
	}

	data->DeleteChars(0, data->BufTextLen);

	if (s_ConHistoryPos >= 0) {
		data->InsertChars(0, s_ConHistory[s_ConHistoryPos].c_str());
	}

	return 0;
}

static void fojosConsoleSubmit(void)
{
	const char *p = s_ConInput;

	while (*p == ' ' || *p == '\t') {
		p++;
	}

	if (*p == '\0') {
		return;
	}

	std::string echo = std::string("> ") + p;
	fojosConsolePush(echo.c_str());
	s_ConEcho = echo;

	if (s_ConHistory.empty() || s_ConHistory.back() != p) {
		s_ConHistory.emplace_back(p);
	}

	s_ConHistoryPos = -1;

	if (!netConsoleQueue(p, fojosConsoleReply)) {
		fojosConsolePush("too many lines waiting - try again in a moment");
	}

	s_ConInput[0] = '\0';
}

static void fojosConsoleDrawPanel(void)
{
	const float footer = ImGui::GetStyle().ItemSpacing.y + ImGui::GetFrameHeightWithSpacing();

	if (ImGui::BeginChild("##conlines", ImVec2(0.0f, -footer), false)) {
		if (s_ConLines.empty()) {
			ImGui::TextDisabled("help lists the verbs. man <verb> is the page for one.");
		}

		for (const std::string &line : s_ConLines) {
			if (line.size() > 1 && line[0] == '>' && line[1] == ' ') {
				ImGui::TextDisabled("%s", line.c_str());
			} else {
				ImGui::TextWrapped("%s", line.c_str());
			}
		}

		// follow the tail unless she has scrolled up to read
		if (s_ConScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - ImGui::GetTextLineHeight() * 3.0f) {
			ImGui::SetScrollHereY(1.0f);
		}

		s_ConScroll = false;
	}

	ImGui::EndChild();
	ImGui::Separator();

	if (s_ConFocus || ImGui::IsWindowAppearing()) {
		ImGui::SetKeyboardFocusHere();
		s_ConFocus = false;
	}

	ImGui::SetNextItemWidth(-60.0f);

	if (ImGui::InputText("##coninput", s_ConInput, sizeof(s_ConInput),
				ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory,
				fojosConsoleInputCallback)) {
		fojosConsoleSubmit();
		s_ConFocus = true;
	}

	ImGui::SameLine();

	if (ImGui::Button("clear")) {
		s_ConLines.clear();
	}
}

static const struct fojosWindow g_FojosNetWindows[] = {
	{ 210, "Netplay",     "Fojo Netplay",     &g_ImGuiOverlayShowNetplay,     imguiNetplayDrawPanel,            520.0f, 560.0f, 0.5f, 0.45f, NULL, kFojoUser },
	{ 220, "Console",     "Fojo Console",     &g_ImGuiOverlayShowConsole,     fojosConsoleDrawPanel,            640.0f, 360.0f, 0.5f, 0.90f, NULL, kFojoDev  },
};

// what the debugger shows for netplay
void fojosNetRegister(void)
{
	for (size_t i = 0; i < sizeof(g_FojosNetWindows) / sizeof(g_FojosNetWindows[0]); ++i) {
		fojosRegisterWindow(&g_FojosNetWindows[i]);
	}
}
