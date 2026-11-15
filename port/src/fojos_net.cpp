// fojOS for netplay: the Netplay window (imgui_netplay.cpp).
// Registered through fojos.h; the shell is imgui_overlay.cpp.

#include "fojos_internal.h"

static bool g_ImGuiOverlayShowNetplay = false;

static const struct fojosWindow g_FojosNetWindows[] = {
	{ 210, "Netplay",     "Fojo Netplay",     &g_ImGuiOverlayShowNetplay,     imguiNetplayDrawPanel,            520.0f, 560.0f, 0.5f, 0.45f, NULL, kFojoUser },
};

// what the debugger shows for netplay
void fojosNetRegister(void)
{
	for (size_t i = 0; i < sizeof(g_FojosNetWindows) / sizeof(g_FojosNetWindows[0]); ++i) {
		fojosRegisterWindow(&g_FojosNetWindows[i]);
	}
}
