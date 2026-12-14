/**
 * kai's network menus (murkantor/Perfect-Dark-Kai, port/src/net/netmenu.c),
 * brought into fojo for the native server browser (board
 * c-net-server-browser #603, plan: The Buzzer Panel Goes Native).
 *
 * What is live here: the server browser (list, per-server action, details,
 * join-password prompt), Join Game by address with its favourites, and the
 * Joining dialog. The browser's rows are fojo's - servers.json, each server
 * asked directly (net/netbrowse.h) - not kai's master server, which fojo has
 * switched off (NET_MASTER_ENABLED).
 *
 * What is kept but not compiled (NETMENU_KAI_HOSTING 0): kai's Host Game,
 * Host Online Game, admin match setup, and co-op Match Setup menus. They sit
 * on kai's Combat Simulator lobby and his master, neither of which fojo has
 * ported; fojo hosts from the lobby window. The source stays so the Combat
 * Simulator lobby work has it to start from.
 */

#define NETMENU_KAI_HOSTING 0

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <PR/ultratypes.h>
#include "platform.h"
#include "data.h"
#include "types.h"
#include "game/mainmenu.h"
#include "game/menu.h"
#include "game/gamefile.h"
#include "game/filelist.h"
#include "video.h"
#include "input.h"
#include "lib/vi.h"
#include "game/game_1531a0.h"
#include "config.h"
#include "system.h"
#include "mpsetups.h"
#include "bss.h"
#include "game/lang.h"
#include "game/title.h"   // titleSetNextMode / setNumPlayers (Host Online lobby reload)
#include "game/pdmode.h"  // titleSetNextStage
#include "game/mplayer/mplayer.h" // mpSetPaused
#include "game/mplayer/setup.h"     // the captain's Match Setup
#include "game/mplayer/scenarios.h" // menuhandlerMpOpenOptions
#include "game/pak.h"     // pakIsGamepakReady (netDedicatedBootTick)
#include "lib/main.h"     // mainChangeToStage
#include "mod.h"
#include "net/net.h"
#include "net/netmsg.h"
#include "net/netbrowse.h"
#include "net/netsignin.h"
#include "net/netmaster.h"
#include "net/playlist.h"
#include "spectator.h"
#include "game/propobj.h" // propobjGetCiTagId (Jo's PC, her door)

extern MenuItemHandlerResult menuhandlerMainMenuCombatSimulator(s32 operation, struct menuitem *item, union handlerdata *data);
extern MenuItemHandlerResult menuhandlerMpAdvancedSetup(s32 operation, struct menuitem *item, union handlerdata *data);
extern struct menuitem g_MpPlayerSetup234MenuItems[];
extern struct menudialogdef g_NetJoinPlayerSetupMenuDialog;

// Combat Sim menu handlers + data reused by the admin match-setup menu below.
// Declared here (rather than via setup.h) to match this file's existing pattern
// of externing the specific Combat Sim entry points it drives. The reused
// sub-dialogs g_MpArenaMenuDialog / g_MpWeaponsMenuDialog / g_MpLimitsMenuDialog
// are already declared in data.h.
extern MenuItemHandlerResult menuhandlerMpCheckboxOption(s32 operation, struct menuitem *item, union handlerdata *data);
extern char *mpMenuTextArenaName(struct menuitem *item);
extern void mpCreateBotFromProfile(s32 botnum, u8 difficulty);
extern u8 mpBotProfileForDifficulty(s32 difficulty);

static s32 g_NetMenuMaxPlayers = NET_MAX_CLIENTS;
static s32 g_NetMenuPort = NET_DEFAULT_PORT;
// Host spectator-mode toggles. The host applies these when starting the
// server so the first SVC_LOBBY_STATE broadcast already carries the flag.
// Panel count is host-local — it never goes over the wire.
static s32 g_NetMenuHostSpectator = 0;
static s32 g_NetMenuHostPanels = 1;
static char g_NetJoinAddr[NET_MAX_ADDR + 1];
static s32 g_NetJoinAddrPtr = 0;
static s32 g_NetJoinPasswordPtr = 0; // shared by the manual-join field + browser prompt

#define NET_FAV_MAX      8
#define NET_FAV_NAME_LEN 32

static char g_NetFavName[NET_FAV_MAX][NET_FAV_NAME_LEN];
static char g_NetFavAddr[NET_FAV_MAX][NET_MAX_ADDR + 1];
static char g_NetFavNewName[NET_FAV_NAME_LEN];
static s32  g_NetFavNewNamePtr = 0;
static s32  g_NetJoinHidden = 0;

PD_CONSTRUCTOR static void netmenuConfigInit(void)
{
	char key[64];
	for (s32 i = 0; i < NET_FAV_MAX; i++) {
		snprintf(key, sizeof(key), "Net.Favourites.%d.Name", i);
		configRegisterString(key, g_NetFavName[i], NET_FAV_NAME_LEN - 1);
		snprintf(key, sizeof(key), "Net.Favourites.%d.Addr", i);
		configRegisterString(key, g_NetFavAddr[i], NET_MAX_ADDR);
	}
	configRegisterInt("Net.Client.HideAddress", &g_NetJoinHidden, 0, 1);
}

#if NETMENU_KAI_HOSTING // kai's host, admin and Host Online menus
/* host */

static MenuItemHandlerResult menuhandlerHostMaxPlayers(s32 operation, struct menuitem *item, union handlerdata *data)
{
	switch (operation) {
	case MENUOP_GETSLIDER:
		data->slider.value = g_NetMenuMaxPlayers;
		break;
	case MENUOP_SET:
		if (data->slider.value) {
			g_NetMenuMaxPlayers = data->slider.value;
		}
		break;
	}

	return 0;
}

static MenuItemHandlerResult menuhandlerHostSpectator(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		g_NetMenuHostSpectator = !g_NetMenuHostSpectator;
	}
	return 0;
}

static const char *menutextHostSpectator(struct menuitem *item)
{
	return g_NetMenuHostSpectator ? "On\n" : "Off\n";
}

// Spectator Panels dropdown (1..SPEC_MAX_PANELS). Hidden unless Spectator Mode
// is on, since the panels only exist for a spectating host.
static MenuItemHandlerResult menuhandlerHostPanels(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = { "1", "2", "3", "4" };
	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		return !g_NetMenuHostSpectator;
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = sizeof(opts) / sizeof(opts[0]);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value];
	case MENUOP_SET:
		g_NetMenuHostPanels = (s32)data->checkbox.value + 1;
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = (g_NetMenuHostPanels >= 1) ? g_NetMenuHostPanels - 1 : 0;
		break;
	}
	return 0;
}

MenuItemHandlerResult menuhandlerHostStart(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		if (netStartServer(g_NetMenuPort, g_NetMenuMaxPlayers) == 0) {
			// Dedicated server (CLI --dedicated / --dedicated-windowed):
			// netStartServer already forced is_spectator=1 and panel count=0.
			// Don't let the menu-driven "Host Spectator" toggle clobber that
			// — there's no UI in dedicated mode, g_NetMenuHostSpectator
			// stays at its default 0, and applying it would re-spawn a
			// ghost host player. Same reason we don't touch g_MpSetup.options
			// for HOSTSPECTATOR below in dedicated.
			if (!g_NetDedicatedMode) {
				// Stamp spectator state onto the local client. This survives
				// mpsetupLoadCurrentFile (which clobbers g_MpSetup) and is the
				// authoritative source the spectator code reads at runtime.
				if (g_NetLocalClient) {
					g_NetLocalClient->is_spectator = (u8)(g_NetMenuHostSpectator ? 1 : 0);
				}
				g_SpectatorPanelCount = g_NetMenuHostSpectator ? g_NetMenuHostPanels : 1;
			}

			// load the setup file when entering the Combat Simulator
			mpsetupCopyAllFromPak();
			mpsetupLoadCurrentFile();

			// mpsetupLoadCurrentFile just overwrote g_MpSetup.options from
			// disk, so re-apply MPOPTION_HOSTSPECTATOR here. The bit doesn't
			// gate server-side behaviour (that uses g_NetLocalClient->is_spectator),
			// but SVC_LOBBY_STATE/SVC_STAGE_START ship g_MpSetup.options as-is
			// so remote clients can show "Host Spectator" in their options
			// list.
			if (g_NetDedicatedMode || g_NetMenuHostSpectator) {
				g_MpSetup.options |= MPOPTION_HOSTSPECTATOR;
			} else {
				g_MpSetup.options &= ~MPOPTION_HOSTSPECTATOR;
			}

			menuhandlerMainMenuCombatSimulator(MENUOP_SET, NULL, NULL);
			menuhandlerMpAdvancedSetup(MENUOP_SET, NULL, NULL);
		}
	}

	return 0;
}

/**
 * Direct dedicated/headless boot — the first-class server boot path.
 *
 * A headless process (dedicated server or --headless-client) used to boot
 * like a player: CI training stage, agent file-select, main menu, and only
 * then was the host/join latch consumed by the MAIN MENU's tick handler.
 * Nobody can drive those menus headless, so a fresh save dir (no agent file)
 * stalled the boot forever on the file select — running, never hosting, no
 * error (the 2026-06-10 soak-harness failure).
 *
 * Called from playerTickPauseMenu's MENUROOT_FILEMGR case (the exact moment
 * the boot would otherwise open the file select) when g_NetDedicatedMode and
 * a latch is pending. Replicates what the menu path provided, minus all
 * dialogs: default game file (no agent file needed at all), mpInit, then
 * netStartClient directly (join) or the guts of the Host Game flow (host —
 * menuhandlerHostStart itself opens the Combat Sim root menus, which is the
 * lobby state the admin/playlist flows expect).
 *
 * Returns false while the game pak is still preparing (caller stays in
 * PAUSEMODE_PAUSING and retries next frame); true once the latch is consumed.
 */
s32 netDedicatedBootTick(void)
{
	s32 i;

	// mpsetupCopyAllFromPak (in the host path) reads the game pak; the pak
	// state machine prepares it over the first boot frames.
	if (!pakIsGamepakReady()) {
		return false;
	}

	// What loading an agent file provided: a valid g_GameFile. A server never
	// saves mission progress, so the defaults are the whole requirement.
	gamefileLoadDefaults(&g_GameFile);
	strcpy(g_GameFile.name, "PD");
	netTeamApplySaveFlags();

	// What the file-select dialog's OPEN handler provided.
	mpInit(true);
	for (i = 0; i < MAX_LOCAL_PLAYERS; i++) {
		if (g_PlayerConfigsArray[i].base.name[0] == '\0') {
			sprintf(g_PlayerConfigsArray[i].base.name, "Player %d\n", i + 1);
		}
	}

	if (g_NetJoinLatch) {
		// Headless client (--headless-client / --dedicated + --connect): just
		// connect. No Joining dialog — the connection state machine runs from
		// netStartFrame, the dialog is only UI/watchdog for interactive use.
		g_NetJoinLatch = false;
		g_NetHostLatch = false;
		strncpy(g_NetJoinAddr, g_NetLastJoinAddr, NET_MAX_ADDR);
		g_NetJoinAddr[NET_MAX_ADDR] = '\0';
		if (netStartClient(g_NetJoinAddr) != 0) {
			sysLogPrintf(LOG_ERROR, "NET: headless join to %s failed at boot", g_NetJoinAddr);
		}
	} else if (g_NetHostLatch) {
		// Dedicated server: seed the menu-local port/cap the Host Game dialog
		// would have, then run the Start guts (netStartServer + mpsetup load +
		// Combat Sim lobby entry).
		g_NetHostLatch = false;
		g_NetMenuPort = g_NetServerPort;
		g_NetMenuMaxPlayers = g_NetMaxClients;
		menuhandlerHostStart(MENUOP_SET, NULL, NULL);
	}

	return true;
}

/* admin: lightweight match-setup menu (see docs/PORT_ADMIN_GUI_CONFIGURE.md) */

// Difficulty applied uniformly to the sims configured in this menu. Menu-local;
// the resulting g_MpSetup / g_BotConfigsArray are what the push (CLC_ADMIN_SETUP)
// actually serialises. Weapons are edited via the reused Combat Sim Weapons
// sub-dialog (g_MpWeaponsMenuDialog), which writes g_MpSetup.weapons directly.
static s32 g_NetAdminMenuSimDiff = BOTDIFF_NORMAL;

// Rebuild g_BotConfigsArray for `count` sims at difficulty `diff`, exactly like
// playlistApply's bot block: clear every bot slot (chrslots bit + name), then
// create N from the difficulty profile. g_BotCount is the count the push
// serialises. Pure config — no world props are touched (mpCreateBotFromProfile
// only writes g_BotConfigsArray / chrslots and draws a head/body from the RNG),
// so this is safe to run while the client's lobby world is ticking.
static void netAdminMenuSetSims(s32 count, u8 diff)
{
	if (count < 0) {
		count = 0;
	}
	if (count > NET_MAX_BOTS) {
		count = NET_MAX_BOTS;
	}
	for (s32 i = 0; i < NET_MAX_BOTS; ++i) {
		g_MpSetup.chrslots &= ~MPCHRSLOT(i + MAX_PLAYERS);
		g_BotConfigsArray[i].base.name[0] = '\0';
	}
	for (s32 i = 0; i < count; ++i) {
		// `diff` is a BOTDIFF_*, and mpCreateBotFromProfile takes a PROFILE index
		// -- identity for the six ROM difficulties but NOT for the port-only
		// Demon (7), whose row is appended past the Special block. Identity map
		// for everything this dropdown can currently produce; correct if Demon is
		// ever added to it.
		mpCreateBotFromProfile(i, mpBotProfileForDifficulty(diff));
	}
	g_BotCount = count;
}

static MenuItemHandlerResult menuhandlerNetAdminScenario(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = {
		"Combat", "Hold the Briefcase", "Hacker Central",
		"Pop a Cap", "King of the Hill", "Capture the Case",
		"Graffiti", "Zones", "Race",
	};
	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = sizeof(opts) / sizeof(opts[0]);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value];
	case MENUOP_SET:
		g_MpSetup.scenario = (u8)data->checkbox.value;
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = (g_MpSetup.scenario < sizeof(opts) / sizeof(opts[0])) ? g_MpSetup.scenario : 0;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerNetAdminSims(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = { "0", "1", "2", "3", "4", "5", "6", "7", "8" }; // 0..NET_MAX_BOTS
	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = NET_MAX_BOTS + 1;
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value];
	case MENUOP_SET:
		netAdminMenuSetSims((s32)data->checkbox.value, (u8)g_NetAdminMenuSimDiff);
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = (g_BotCount <= NET_MAX_BOTS) ? (uintptr_t)g_BotCount : NET_MAX_BOTS;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerNetAdminSimDiff(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = { "Meat", "Easy", "Normal", "Hard", "Perfect", "Dark" };
	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = sizeof(opts) / sizeof(opts[0]);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value];
	case MENUOP_SET:
		g_NetAdminMenuSimDiff = (s32)data->checkbox.value;
		// Re-apply the new difficulty to the currently-configured sim count.
		netAdminMenuSetSims(g_BotCount, (u8)g_NetAdminMenuSimDiff);
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = (g_NetAdminMenuSimDiff >= 0 && g_NetAdminMenuSimDiff <= BOTDIFF_DARK)
				? (uintptr_t)g_NetAdminMenuSimDiff : BOTDIFF_NORMAL;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerNetAdminPushStart(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		// Serialise g_MpSetup + bot configs to the server (CLC_ADMIN_SETUP). The
		// server validates admin/control, commits, and runs mpStartMatch;
		// SVC_STAGE_START then transitions every client into the match. (On a
		// listen host this starts the match locally instead.)
		netAdminPushStart();
		menuPopDialog();
	}
	return 0;
}

// Seed the editable setup from the server's broadcast lobby state when the menu
// opens, so the admin starts from the running config rather than stale local
// menu values. Sims are rebuilt to the lobby's bot count (at the menu's current
// difficulty); weapons aren't reconstructable from the lobby display block, so
// they keep their current loadout until a preset is picked.
static s32 netAdminSetupDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	if (operation == MENUOP_OPEN && g_NetLobbyState.valid) {
		g_MpSetup.stagenum       = g_NetLobbyState.stagenum;
		g_MpSetup.scenario       = g_NetLobbyState.scenario;
		g_MpSetup.options        = g_NetLobbyState.options;
		g_MpSetup.scorelimit     = g_NetLobbyState.scorelimit;
		g_MpSetup.timelimit      = g_NetLobbyState.timelimit;
		g_MpSetup.teamscorelimit = g_NetLobbyState.teamscorelimit;
		// Rebuild the sim configs to match the server's current bot count so the
		// pushed g_BotConfigsArray / chrslots / g_BotCount are always consistent,
		// even if the admin pushes without touching the Simulants control.
		netAdminMenuSetSims(g_NetLobbyState.num_bots, (u8)g_NetAdminMenuSimDiff);
	}
	return 0;
}

// Game options live in their own sub-dialog so the main menu stays compact (a
// long flat menu overflowed the screen). Each checkbox reuses
// menuhandlerMpCheckboxOption, which toggles its g_MpSetup.options bit
// (item->param3) — same handler the Combat Sim options menu uses.
static struct menuitem g_NetAdminOptionsMenuItems[] = {
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"One Hit Kills", MPOPTION_ONEHITKILLS,  menuhandlerMpCheckboxOption },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Slow Motion",   MPOPTION_SLOWMOTION_ON, menuhandlerMpCheckboxOption },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Fast Movement", MPOPTION_FASTMOVEMENT, menuhandlerMpCheckboxOption },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Teams",         MPOPTION_TEAMSENABLED, menuhandlerMpCheckboxOption },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"No Radar",      MPOPTION_NORADAR,      menuhandlerMpCheckboxOption },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"No Auto-Aim",   MPOPTION_NOAUTOAIM,    menuhandlerMpCheckboxOption },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Friendly Fire", MPOPTION_FRIENDLYFIRE, menuhandlerMpCheckboxOption },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Kills = Score", MPOPTION_KILLSSCORE,   menuhandlerMpCheckboxOption },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CLOSESDIALOG | MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Back\n", 0, NULL },
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetAdminOptionsMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Match Options",
	g_NetAdminOptionsMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static struct menuitem g_NetAdminSetupMenuItems[] = {
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_OPENSDIALOG | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Arena\n",
		(uintptr_t)&mpMenuTextArenaName,
		(void *)&g_MpArenaMenuDialog,
	},
	{
		MENUITEMTYPE_DROPDOWN,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Scenario",
		0,
		menuhandlerNetAdminScenario,
	},
	{
		MENUITEMTYPE_DROPDOWN,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Simulants",
		0,
		menuhandlerNetAdminSims,
	},
	{
		MENUITEMTYPE_DROPDOWN,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Sim Difficulty",
		0,
		menuhandlerNetAdminSimDiff,
	},
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_OPENSDIALOG | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Weapons\n",
		0,
		(void *)&g_MpWeaponsMenuDialog,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_OPENSDIALOG | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Limits\n",
		0,
		(void *)&g_MpLimitsMenuDialog,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_OPENSDIALOG | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Options\n",
		0,
		(void *)&g_NetAdminOptionsMenuDialog,
	},
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Push & Start Match\n",
		0,
		menuhandlerNetAdminPushStart,
	},
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Back\n",
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetAdminSetupMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Admin: Match Setup",
	g_NetAdminSetupMenuItems,
	netAdminSetupDialogHandler,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

// Admin remote control: open the lightweight "Admin: Match Setup" menu so a
// connected admin can configure the next match (arena, scenario, sims, limits,
// options, weapons) and push it with the in-menu "Push & Start" button
// (or /admin pushstart). Unlike the old menu-configure flow this edits the
// already-synced g_MpSetup / g_BotConfigsArray in place — no mpInit / pak reload
// / world teardown — so it is safe to open while the client's lobby world is
// live. The server stays the sole authority: the push (CLC_ADMIN_SETUP) is
// rejected unless the sender is the logged-in admin holding control, so opening
// and editing the local copy is harmless. Reached from /admin configure.
void netAdminConfigure(void)
{
	if (g_NetMode != NETMODE_CLIENT) {
		sysLogPrintf(LOG_CHAT, "admin: configure only works as a connected client");
		return;
	}
	if (!g_NetLocalClient || g_NetLocalClient->state < CLSTATE_LOBBY) {
		sysLogPrintf(LOG_CHAT, "admin: connect to a server first");
		return;
	}
	// The dialog is pushed onto the (lobby) menu underneath the console; tell the
	// admin to close the console so it's visible. The push it produces is still
	// gated server-side, so remind them to take control first.
	menuPushDialog(&g_NetAdminSetupMenuDialog);
	sysLogPrintf(LOG_CHAT, "admin: opened Match Setup menu - press ~ to close the console (login + take control to push)");
}

/* host: password + public listing */

static s32 g_NetHostPasswordPtr = 0;
static struct menudialogdef g_NetHostPasswordDialog;

// Value shown next to "Password:" in the host menu — masked, or "(none)".
static const char *menutextHostPassword(struct menuitem *item)
{
	static char tmp[NET_MAX_PASSWORD + 2];
	if (!g_NetServerPassword[0]) {
		return "(none)\n";
	}
	s32 n = (s32)strlen(g_NetServerPassword);
	if (n > NET_MAX_PASSWORD) { n = NET_MAX_PASSWORD; }
	s32 i;
	for (i = 0; i < n; i++) { tmp[i] = '*'; }
	tmp[i] = '\n';
	tmp[i + 1] = '\0';
	return tmp;
}

// Editable masked password in the entry dialog.
static const char *menutextHostPasswordEntry(struct menuitem *item)
{
	static char tmp[NET_MAX_PASSWORD + 3];
	s32 n = (s32)strlen(g_NetServerPassword);
	if (n > NET_MAX_PASSWORD) { n = NET_MAX_PASSWORD; }
	s32 i;
	for (i = 0; i < n; i++) { tmp[i] = '*'; }
	tmp[i] = '_';
	tmp[i + 1] = '\n';
	tmp[i + 2] = '\0';
	return tmp;
}

static MenuItemHandlerResult menuhandlerEnterHostPassword(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (!menuIsDialogOpen(&g_NetHostPasswordDialog)) {
		return 0;
	}
	if (inputTextHandler(g_NetServerPassword, NET_MAX_PASSWORD, &g_NetHostPasswordPtr, false) < 0) {
		// ESC / Enter — keep whatever was typed and close
		inputStopTextInput();
		menuPopDialog();
	}
	return 0;
}

static struct menuitem g_NetHostPasswordMenuItems[] = {
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE,
		(uintptr_t)&menutextHostPasswordEntry,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"ESC to save\n",
		0,
		menuhandlerEnterHostPassword,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetHostPasswordDialog = {
	MENUDIALOGTYPE_SUCCESS,
	(uintptr_t)"Set Password (blank = open)",
	g_NetHostPasswordMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_IGNOREBACK | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerHostPassword(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		inputClearLastKey();
		inputClearLastTextChar();
		inputStartTextInput();
		g_NetHostPasswordPtr = (s32)strlen(g_NetServerPassword);
		menuPushDialog(&g_NetHostPasswordDialog);
	}
	return 0;
}

/* host: server name */

static s32 g_NetServerNamePtr = 0;
static struct menudialogdef g_NetServerNameDialog;

// Value shown next to "Server Name:" in the host menu.
static const char *menutextHostServerName(struct menuitem *item)
{
	static char tmp[sizeof(g_NetServerName) + 1];
	snprintf(tmp, sizeof(tmp), "%s\n", g_NetServerName[0] ? g_NetServerName : "(unnamed)");
	return tmp;
}

// Editable name (with a trailing cursor) in the entry dialog.
static const char *menutextHostServerNameEntry(struct menuitem *item)
{
	static char tmp[sizeof(g_NetServerName) + 2];
	snprintf(tmp, sizeof(tmp), "%s_\n", g_NetServerName);
	return tmp;
}

static MenuItemHandlerResult menuhandlerEnterHostServerName(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (!menuIsDialogOpen(&g_NetServerNameDialog)) {
		return 0;
	}
	if (inputTextHandler(g_NetServerName, sizeof(g_NetServerName), &g_NetServerNamePtr, false) < 0) {
		// ESC / Enter — keep whatever was typed and close
		inputStopTextInput();
		menuPopDialog();
	}
	return 0;
}

static struct menuitem g_NetServerNameMenuItems[] = {
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE,
		(uintptr_t)&menutextHostServerNameEntry,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"ESC to save\n",
		0,
		menuhandlerEnterHostServerName,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetServerNameDialog = {
	MENUDIALOGTYPE_SUCCESS,
	(uintptr_t)"Server Name",
	g_NetServerNameMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_IGNOREBACK | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerHostServerName(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		inputClearLastKey();
		inputClearLastTextChar();
		inputStartTextInput();
		g_NetServerNamePtr = (s32)strlen(g_NetServerName);
		menuPushDialog(&g_NetServerNameDialog);
	}
	return 0;
}

struct menuitem g_NetHostMenuItems[] = {
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Server Name:\n",
		(uintptr_t)&menutextHostServerName,
		menuhandlerHostServerName,
	},
	{
		MENUITEMTYPE_SLIDER,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Max Players",
		NET_MAX_CLIENTS,
		menuhandlerHostMaxPlayers,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Password:\n",
		(uintptr_t)&menutextHostPassword,
		menuhandlerHostPassword,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Spectator Mode:\n",
		(uintptr_t)&menutextHostSpectator,
		menuhandlerHostSpectator,
	},
	{
		MENUITEMTYPE_DROPDOWN,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Spectator Panels",
		0,
		menuhandlerHostPanels,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		0,
		L_MPMENU_036, // "Start Game"
		0,
		menuhandlerHostStart,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0,
		0,
		0,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG,
		L_OPTIONS_213, // "Back"
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

struct menudialogdef g_NetHostMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Host Network Game",
	g_NetHostMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

/* Host Online Game: the master spawns a dedicated instance for us, we connect
 * as its auto-admin and drive the full Combat Sim hosting UI. See
 * docs/PORT_HOSTED_SERVER.md. */

extern struct menudialogdef g_NetJoiningDialog; // defined below in the join section

// Auto-admin handshake progress for this session: 0 = waiting for CLSTATE_LOBBY,
// 1 = login+take sent, 2 = hosting UI entered. Reset when a grant is accepted.
static s32 g_NetHostOnlineStep = 0;
static u32 g_NetHostOnlineStepTick = 0;

// Reload a fresh CITRAINING world and re-enter the Combat Sim setup through the
// existing "returning from a multiplayer match" latch (menutick.c, var80087260)
// — the same proven path the post-match return uses, mirroring the netDisconnect
// wasingame return (net.c). The setup menus then open over a virgin 1-player CI
// world (frame >= 4), which is the context they were designed for. Running the
// title-screen setup-load directly over the live connected lobby world is the
// documented shieldhits crash class (docs/PORT_ADMIN_GUI_CONFIGURE.md) — never
// do that.
void netHostOnlineEnterSetup(void)
{
	mpSetPaused(MPPAUSEMODE_UNPAUSED);
	g_MpSetup.chrslots = 1;
	g_Vars.mplayerisrunning = false;
	g_Vars.normmplayerisrunning = false;
	g_Vars.lvmpbotlevel = 0;
	titleSetNextStage(STAGE_CITRAINING);
	setNumPlayers(1);
	titleSetNextMode(TITLEMODE_SKIP);
	mainChangeToStage(STAGE_CITRAINING);
	var80087260 = 3; // arm the post-match menu-reopen latch (menutick.c)
}

// Status line in the wait dialog.
static const char *menutextHostOnlineStatus(struct menuitem *item)
{
	static char tmp[NET_HOSTREQ_REASON_LEN + 2];
	switch (g_NetHostRequestState) {
	case NETHOSTREQ_REQUESTING:
		return "Requesting a server...\n";
	case NETHOSTREQ_GRANTED:
		return "Server granted - connecting...\n";
	case NETHOSTREQ_DENIED:
	case NETHOSTREQ_ERROR:
		snprintf(tmp, sizeof(tmp), "%s\n", g_NetHostDenyReason[0] ? g_NetHostDenyReason : "Request failed");
		return tmp;
	}
	return "\n";
}

// Forward decl: the dialog this handler belongs to, defined below. Needed for
// the re-entry guard.
static struct menudialogdef g_NetHostOnlineWaitDialog;

static MenuItemHandlerResult menuhandlerHostOnlineWait(s32 operation, struct menuitem *item, union handlerdata *data)
{
	// Same re-entry hazard as menuhandlerJoining: this runs several times per
	// frame (CHECKHIDDEN / CHECKDISABLED / size recalc as well as TICK) and
	// inputKeyPressed is level-triggered, so one ESC tap popped this dialog and
	// then kept popping its parents for the rest of the key-down.
	if (!menuIsDialogOpen(&g_NetHostOnlineWaitDialog)) {
		return 0;
	}

	if ((operation == MENUOP_TICK && inputKeyPressed(VK_ESCAPE))
			|| (operation == MENUOP_SET && g_NetHostRequestState != NETHOSTREQ_REQUESTING)) {
		netHostRequestClose();
		menuPopDialog();
	}
	return 0;
}

static s32 netHostOnlineWaitDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	if (operation == MENUOP_TICK) {
		netHostRequestTick();

		if (g_NetHostRequestState == NETHOSTREQ_GRANTED) {
			netHostRequestClose();

			// The instance was spawned with --password <our password>; our own
			// join must supply it in CLC_AUTH like any other client.
			strncpy(g_NetJoinPassword, g_NetServerPassword, NET_MAX_PASSWORD - 1);
			g_NetJoinPassword[NET_MAX_PASSWORD - 1] = '\0';
			strncpy(g_NetJoinAddr, g_NetHostGrantAddr, NET_MAX_ADDR);
			g_NetJoinAddr[NET_MAX_ADDR] = '\0';
			strncpy(g_NetAutoAdminToken, g_NetHostGrantToken, NET_MAX_PASSWORD - 1);
			g_NetAutoAdminToken[NET_MAX_PASSWORD - 1] = '\0';

			if (netStartClient(g_NetJoinAddr) == 0) {
				g_NetHostOnlineMode = 1;
				g_NetHostOnlineStep = 0;
				menuPopDialog(); // this wait dialog
				menuPushDialog(&g_NetJoiningDialog);
			} else {
				strcpy(g_NetHostDenyReason, "Could not connect to the server");
				g_NetHostRequestState = NETHOSTREQ_ERROR;
			}
		}
	} else if (operation == MENUOP_CLOSE) {
		netHostRequestClose(); // no-op if already closed
	}
	return 0;
}

static struct menuitem g_NetHostOnlineWaitMenuItems[] = {
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE,
		(uintptr_t)&menutextHostOnlineStatus,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"ESC to cancel\n",
		0,
		menuhandlerHostOnlineWait,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetHostOnlineWaitDialog = {
	MENUDIALOGTYPE_SUCCESS,
	(uintptr_t)"Host Online Game",
	g_NetHostOnlineWaitMenuItems,
	netHostOnlineWaitDialogHandler,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_IGNOREBACK | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerHostOnlineStart(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		netHostRequestOpen(g_NetServerName, g_NetMenuMaxPlayers, g_NetServerPassword);
		menuPushDialog(&g_NetHostOnlineWaitDialog);
	}
	return 0;
}

// Same name/players/password controls as the local host menu (shared handlers
// and backing globals), minus the port and spectator items — the master picks
// the port, and the requester is a remote admin client, not a local server.
static struct menuitem g_NetHostOnlineMenuItems[] = {
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Server Name:\n",
		(uintptr_t)&menutextHostServerName,
		menuhandlerHostServerName,
	},
	{
		MENUITEMTYPE_SLIDER,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Max Players",
		NET_MAX_CLIENTS,
		menuhandlerHostMaxPlayers,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Password:\n",
		(uintptr_t)&menutextHostPassword,
		menuhandlerHostPassword,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Request Server\n",
		0,
		menuhandlerHostOnlineStart,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG,
		L_OPTIONS_213, // "Back"
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetHostOnlineMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Host Online Game",
	g_NetHostOnlineMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerHostOnlineGame(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		g_NetMenuMaxPlayers = g_NetMaxClients;
		menuPushDialog(&g_NetHostOnlineMenuDialog);
	}
	return 0;
}

#endif // NETMENU_KAI_HOSTING

/* join */

static const char *menutextJoinAddress(struct menuitem *item)
{
	static char tmp[256 + 1];
	if (item && item->flags & MENUITEMFLAG_SELECTABLE_CENTRE) {
		if (g_NetMode == NETMODE_NONE) {
			// Address entry dialog — hide IP from stream if requested
			if (g_NetJoinHidden) {
				return "_\n";
			}
			snprintf(tmp, sizeof(tmp), "%s_\n", g_NetJoinAddr);
		} else if (g_NetLocalClient->state == CLSTATE_CONNECTING) {
			snprintf(tmp, sizeof(tmp), g_NetJoinHidden ? "Connecting...\n" : "Connecting to %s...\n", g_NetJoinAddr);
		} else if (g_NetLocalClient->state == CLSTATE_AUTH) {
			snprintf(tmp, sizeof(tmp), g_NetJoinHidden ? "Authenticating...\n" : "Authenticating with %s...\n", g_NetJoinAddr);
		} else if (g_NetLocalClient->state == CLSTATE_LOBBY && !g_NetLobbyState.valid) {
			snprintf(tmp, sizeof(tmp), "Waiting for host...\n");
		} else {
			return "";
		}
	} else {
		// "Address:" value in the join menu
		if (g_NetJoinHidden) {
			// Show the loaded favourite's name when the address matches one
			for (s32 i = 0; i < NET_FAV_MAX; i++) {
				if (g_NetFavAddr[i][0] && strcmp(g_NetFavAddr[i], g_NetJoinAddr) == 0 && g_NetFavName[i][0]) {
					snprintf(tmp, sizeof(tmp), "%s\n", g_NetFavName[i]);
					return tmp;
				}
			}
			return "\n";
		}
		snprintf(tmp, sizeof(tmp), "%s\n", g_NetJoinAddr);
	}
	return tmp;
}

// Dispatcher: each lobby info line is a MENUITEMTYPE_LABEL whose item->param
// carries a line index. Returns "" (zero height — invisible) when lobby state
// is not yet valid or the slot is empty.
static char *menutextLobbyLine(struct menuitem *item)
{
	static char tmp[256];
	static const char *const s_diff[] = {
		"Meat", "Easy", "Normal", "Hard", "Perfect", "Dark", "?"
	};

	if (!g_NetLobbyState.valid) {
		return "";
	}

	const struct netlobbystate *ls = &g_NetLobbyState;
	const u8 idx = item->param;

	// 0: scenario + arena
	if (idx == 0) {
		snprintf(tmp, sizeof(tmp), "%s - %s\n",
				ls->scenario_name[0] ? ls->scenario_name : "?",
				ls->arena_name[0]    ? ls->arena_name    : "?");
		return tmp;
	}

	// 1: score / time limits (hidden if all zero)
	if (idx == 1) {
		if (!ls->scorelimit && !ls->timelimit && !ls->teamscorelimit) {
			return "";
		}
		tmp[0] = '\0';
		char seg[48];
		if (ls->scorelimit) {
			snprintf(seg, sizeof(seg), "Pts: %d", (s32)ls->scorelimit);
			strncat(tmp, seg, sizeof(tmp) - strlen(tmp) - 1);
		}
		if (ls->timelimit) {
			if (tmp[0]) { strncat(tmp, "  ", sizeof(tmp) - strlen(tmp) - 1); }
			snprintf(seg, sizeof(seg), "Time: %d:00", (s32)ls->timelimit);
			strncat(tmp, seg, sizeof(tmp) - strlen(tmp) - 1);
		}
		if (ls->teamscorelimit) {
			if (tmp[0]) { strncat(tmp, "  ", sizeof(tmp) - strlen(tmp) - 1); }
			snprintf(seg, sizeof(seg), "Team Pts: %d", (s32)ls->teamscorelimit);
			strncat(tmp, seg, sizeof(tmp) - strlen(tmp) - 1);
		}
		strncat(tmp, "\n", sizeof(tmp) - strlen(tmp) - 1);
		return tmp;
	}

	// 2: weapon set name
	if (idx == 2) {
		if (!ls->weaponset_name[0]) { return ""; }
		snprintf(tmp, sizeof(tmp), "Weapons: %s\n", ls->weaponset_name);
		return tmp;
	}

	// 3-4: weapon slot rows (3 slots each)
	if (idx >= 3 && idx <= 4) {
		const s32 row = (s32)(idx - 3);
		tmp[0] = '\0';
		for (s32 col = 0; col < 3; col++) {
			const s32 slot = row * 3 + col;
			if (slot < NUM_MPWEAPONSLOTS && ls->weapon_names[slot][0]) {
				if (tmp[0]) { strncat(tmp, " / ", sizeof(tmp) - strlen(tmp) - 1); }
				strncat(tmp, ls->weapon_names[slot], sizeof(tmp) - strlen(tmp) - 1);
			}
		}
		if (!tmp[0]) { return ""; }
		strncat(tmp, "\n", sizeof(tmp) - strlen(tmp) - 1);
		return tmp;
	}

	// 5: enabled options comma-separated (hidden if none)
	if (idx == 5) {
		// flag is u64: the Classic options live in the high 32 bits of
		// ls->options (a u32 flag would mask them to 0).
		static const struct { u64 flag; const char *name; } s_opts[] = {
			{ MPOPTION_ONEHITKILLS,         "One Hit Kills"    },
			{ MPOPTION_FASTMOVEMENT,        "Fast Movement"    },
			{ MPOPTION_SLOWMOTION_ON,       "Slow Motion"      },
			{ MPOPTION_NORADAR,             "No Radar"         },
			{ MPOPTION_NOAUTOAIM,           "No Auto-Aim"      },
			{ MPOPTION_NOPLAYERHIGHLIGHT,   "No Highlight"     },
			{ MPOPTION_FRIENDLYFIRE,        "Friendly Fire"    },
			{ MPOPTION_SPAWNWITHWEAPON,     "Start w/Weapon"   },
			{ MPOPTION_KILLSSCORE,          "Kills Score"      },
			{ MPOPTION_NODRUGBLUR,          "No Drug Blur"     },
			{ MPOPTION_CONTROLLERS_ONLY,    "Controllers Only" },
			{ MPOPTION_HOSTSPECTATOR,       "Host Spectator"   },
			{ MPOPTION_GOLDENEYE,           "GoldenEye Style"  },
			{ MPOPTION_NODOORS,             "No Doors"         },
			{ MPOPTION_CLASSIC_SNAPLEAN,    "Snap Lean"        },
			{ MPOPTION_CLASSIC_NOCROUCHACC, "No Crouch Acc"    },
			{ MPOPTION_CLASSIC_RELOAD,      "Classic Reloads"  },
			{ MPOPTION_CLASSIC_LEDGEWALL,   "Ledge Walls"      },
			{ MPOPTION_CLASSIC_SIGHT,       "Classic Xhair"    },
			{ MPOPTION_CLASSIC_HIDESIGHT,   "Hide Xhair"       },
			{ MPOPTION_CLASSIC_GEHUD,       "GE HUD"           },
			{ MPOPTION_CLASSIC_NOSECONDARY, "No Secondary"     },
			{ MPOPTION_CLASSIC_NOMIDCROUCH, "No Mid-Crouch"    },
			{ MPOPTION_CLASSIC_NODUALWIELD, "No Dual Wield"    },
			{ MPOPTION_CLASSIC_IFRAMES,     "I-Frames"         },
			{ MPOPTION_CLASSIC_NOBLUR,      "No Blur"          },
			{ MPOPTION_TEAMSENABLED,        "Teams"            },
		};
		char opts[220];
		opts[0] = '\0';
		for (s32 i = 0; i < (s32)(sizeof(s_opts) / sizeof(s_opts[0])); i++) {
			if (ls->options & s_opts[i].flag) {
				if (opts[0]) { strncat(opts, ", ", sizeof(opts) - strlen(opts) - 1); }
				strncat(opts, s_opts[i].name, sizeof(opts) - strlen(opts) - 1);
			}
		}
		if (!opts[0]) { return ""; }
		snprintf(tmp, sizeof(tmp), "Opts: %s\n", opts);
		return tmp;
	}

	// 6: players header (hidden if no clients)
	if (idx == 6) {
		if (!ls->num_clients) { return ""; }
		snprintf(tmp, sizeof(tmp), "Players (%d):\n", (s32)ls->num_clients);
		return tmp;
	}

	// 7-14: player slots 0-7
	if (idx >= 7 && idx <= 14) {
		const s32 slot = (s32)(idx - 7);
		if (slot >= (s32)ls->num_clients) { return ""; }
		const struct netlobbyclient *cl = &ls->clients[slot];
		const bool is_me = g_NetLocalClient
				&& strcmp(cl->name, g_NetLocalClient->settings.name) == 0;
		const bool teams_on = (ls->options & MPOPTION_TEAMSENABLED) != 0;
		char ping[16];
		if (cl->ping == 0) {
			snprintf(ping, sizeof(ping), "--");
		} else {
			snprintf(ping, sizeof(ping), "%dms", (s32)cl->ping);
		}
		const char *spec_tag = cl->is_spectator ? " (spec)" : "";
		if (teams_on && cl->team < MAX_TEAMS) {
			snprintf(tmp, sizeof(tmp), "%s%s%s  %s  %s\n",
					is_me ? "* " : "  ",
					cl->name, spec_tag, ping, ls->teamnames[cl->team]);
		} else {
			snprintf(tmp, sizeof(tmp), "%s%s%s  %s\n",
					is_me ? "* " : "  ",
					cl->name, spec_tag, ping);
		}
		return tmp;
	}

	// 15: sims header (hidden if no bots)
	if (idx == 15) {
		if (!ls->num_bots) { return ""; }
		snprintf(tmp, sizeof(tmp), "Sims (%d):\n", (s32)ls->num_bots);
		return tmp;
	}

	// 16-23: sim slots 0-7
	if (idx >= 16 && idx <= 23) {
		const s32 slot = (s32)(idx - 16);
		if (slot >= (s32)ls->num_bots) { return ""; }
		const struct netlobbybot *bot = &ls->bots[slot];
		const u8 diff = (bot->difficulty < 6u) ? bot->difficulty : 6u;
		const bool teams_on = (ls->options & MPOPTION_TEAMSENABLED) != 0;
		if (teams_on && bot->team < MAX_TEAMS) {
			snprintf(tmp, sizeof(tmp), "  %s  %s  %s\n",
					bot->name, s_diff[diff], ls->teamnames[bot->team]);
		} else {
			snprintf(tmp, sizeof(tmp), "  %s  %s\n", bot->name, s_diff[diff]);
		}
		return tmp;
	}

	return "";
}

#if NETMENU_KAI_HOSTING
// Defined later in this file; referenced here for the co-op join transition.
static struct menudialogdef g_NetCoopHostMenuDialog;
#endif

extern struct menudialogdef g_NetJoiningDialog;

static MenuItemHandlerResult menuhandlerJoining(s32 operation, struct menuitem *item, union handlerdata *data)
{
	// This handler is invoked several times per frame, not once: the item is a
	// SELECTABLE without MENUITEMFLAG_SELECTABLE_OPENSDIALOG, so menu.c calls it
	// for MENUOP_CHECKHIDDEN and MENUOP_CHECKDISABLED (and again from
	// menuIsItemDisabled inside the size recalc) on top of MENUOP_TICK.
	//
	// inputKeyPressed reads raw keyboard STATE, so one ~100ms ESC tap is held
	// across 5-9 frames. Without these guards the first invocation popped
	// "Joining", and the remaining invocations in that same frame popped Join
	// Network Game -> Network Game -> Combat Simulator and kept going until the
	// menu closed entirely — calling netDisconnect() once per invocation, and
	// mutating the dialog stack while menu.c was still walking it.
	//
	// menuIsDialogOpen is the same re-entry guard the sibling handlers in this
	// file already use.
	if (!menuIsDialogOpen(&g_NetJoiningDialog)) {
		return 0;
	}

	// fojo: this is the dialog's one item, so choosing it (A, Enter, a click)
	// is the way out for a pad. ESC is read in the dialog's tick
	// (netJoiningDialogHandler): an item handler is never ticked here, which
	// is why "ESC to abort" did nothing.
	if (operation == MENUOP_SET) {
		netDisconnect();
		menuPopDialog();
		return 0;
	}

	// #4: if the host's lobby state says this is a co-op game, swap the generic
	// Combat-Sim "Joining Game..." window for the co-op Match Setup window (the
	// player's own Body Type editable, host-only settings greyed). Happens once
	// per frame at most, and the open-check above stops it re-firing after the
	// swap (the comment used to claim popping the dialog was enough, but the
	// later invocations in the SAME frame still saw the condition true and
	// re-pushed into a live dialog slot).
#if NETMENU_KAI_HOSTING
	if (operation == MENUOP_TICK
			&& g_NetLobbyState.valid && g_NetLobbyState.iscoop
			&& g_NetLocalClient && g_NetLocalClient->state >= CLSTATE_LOBBY) {
		menuPopDialog();
		menuPushDialog(&g_NetCoopHostMenuDialog);
	}
#else
	// fojo: a Team Missions joiner is let go by the dialog's own tick
	// (netJoiningDialogHandler) - an item handler is never ticked.
#endif

	return 0;
}

#if NETMENU_KAI_HOSTING // the Host Online auto-admin handshake
// Host Online Game auto-admin handshake, pumped once per frame from the Joining
// dialog's MENUOP_TICK while connected to the granted instance. Both admin
// lines ride the reliable ordered control channel, so `login` is always
// processed before `take` and no SVC_ADMIN reply parsing is needed (the
// replies are plain console text; watch the console for confirmation).
static void netHostOnlineJoiningTick(void)
{
	if (!g_NetHostOnlineMode || g_NetHostOnlineStep >= 2
			|| !g_NetLocalClient || g_NetLocalClient->state < CLSTATE_LOBBY) {
		return;
	}

	if (g_NetHostOnlineStep == 0) {
		char line[NET_MAX_PASSWORD + 8];
		snprintf(line, sizeof(line), "login %s", g_NetAutoAdminToken);
		netClientSendAdminLine(line);
		netClientSendAdminLine("take");
		g_NetHostOnlineStep = 1;
		g_NetHostOnlineStepTick = g_NetTick;
		return;
	}

	// Give the server a moment to process login+take, then enter the hosting
	// UI through the fresh-lobby reload. The one-shot setup-load latch makes
	// menutick.c's re-entry block run the Combat Sim setup-load (the same load
	// menuhandlerHostStart does) on the fresh world.
	if ((g_NetTick - g_NetHostOnlineStepTick) >= 30u) {
		g_NetHostOnlineStep = 2;
		menuPopDialog(); // the Joining dialog
		g_NetHostOnlineSetupLoad = 1;
		netHostOnlineEnterSetup();
	}
}

#endif // NETMENU_KAI_HOSTING

extern struct menudialogdef g_NetTeamLobbyDialog; // the Team Missions lobby, below
struct menudialogdef *netMenuLobbyDialog(void);     // ...or the Combat Simulator one, whichever this server has

static s32 netJoiningDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	if (operation == MENUOP_TICK) {
		// The session can die underneath this dialog (server rejected the
		// auth: files/version/password mismatch — netClientEvDisconnect
		// already logged the reason and tore the session down). Without this
		// the dialog sat on "Joining Game..." forever.
		if (g_NetMode == NETMODE_NONE) {
			menuPopDialog();
			return 0;
		}
		if (inputKeyPressed(VK_ESCAPE)) {
			netDisconnect();
			menuPopDialog();
			return 0;
		}
		// fojo: a Team Missions server puts a joiner in the hub with the
		// lobby (SVC_TEAM_LOBBY), and never sends kai's Combat Simulator
		// lobby state this dialog waits on - it sat on "Waiting for host..."
		// for good. The menus have done their job: close them; the lobby
		// window is where the seats and the ready-up are.
		if (g_NetTeamLobby.valid && g_NetLocalClient && g_NetLocalClient->state >= CLSTATE_LOBBY) {
			// ...and what they are in is the lobby: show it (it used to
			// close every menu, and nothing on screen said "you are in")
			// (a Combat Simulator server's lobby is its own dialog, proto 97)
			menuPopDialog();
			menuPushDialog(netMenuLobbyDialog());
			return 0;
		}
#if NETMENU_KAI_HOSTING
		netHostOnlineJoiningTick();
#endif
	}
	return 0;
}

#define LOBBYLINE(n) \
	{ MENUITEMTYPE_LABEL, (n), MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextLobbyLine, 0, NULL }

struct menuitem g_NetJoiningMenuItems[] = {
	// Status row: "Connecting..." / "Waiting for host..." / "" when lobby valid
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE,
		(uintptr_t)&menutextJoinAddress,
		0,
		NULL,
	},
	// Lobby info rows — each collapses to zero height when not applicable
	LOBBYLINE(0),   // scenario - arena
	LOBBYLINE(1),   // score/time limits
	LOBBYLINE(2),   // weapon set name
	LOBBYLINE(3),   // weapon slots 0-2
	LOBBYLINE(4),   // weapon slots 3-5
	LOBBYLINE(5),   // enabled options
	LOBBYLINE(6),   // "Players (N):"
	LOBBYLINE(7),   // player 0
	LOBBYLINE(8),   // player 1
	LOBBYLINE(9),   // player 2
	LOBBYLINE(10),  // player 3
	LOBBYLINE(11),  // player 4
	LOBBYLINE(12),  // player 5
	LOBBYLINE(13),  // player 6
	LOBBYLINE(14),  // player 7
	LOBBYLINE(15),  // "Sims (N):"
	LOBBYLINE(16),  // sim 0
	LOBBYLINE(17),  // sim 1
	LOBBYLINE(18),  // sim 2
	LOBBYLINE(19),  // sim 3
	LOBBYLINE(20),  // sim 4
	LOBBYLINE(21),  // sim 5
	LOBBYLINE(22),  // sim 6
	LOBBYLINE(23),  // sim 7
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Cancel\n",
		0,
		menuhandlerJoining,
	},
	{ MENUITEMTYPE_END },
};

#undef LOBBYLINE

struct menudialogdef g_NetJoiningDialog = {
	MENUDIALOGTYPE_SUCCESS,
	(uintptr_t)"Joining Game...",
	g_NetJoiningMenuItems,
	netJoiningDialogHandler, // Host Online auto-admin handshake (no-op otherwise)
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_IGNOREBACK | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerEnterJoinAddress(s32 operation, struct menuitem *item, union handlerdata *data);

struct menuitem g_NetJoinAddressMenuItems[] = {
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE,
		(uintptr_t)&menutextJoinAddress,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0,
		0,
		0,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"ESC to return\n",
		0,
		menuhandlerEnterJoinAddress,
	},
	{ MENUITEMTYPE_END },
};

struct menudialogdef g_NetJoinAddressDialog = {
	MENUDIALOGTYPE_SUCCESS,
	(uintptr_t)"Enter Address",
	g_NetJoinAddressMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_IGNOREBACK | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerEnterJoinAddress(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (!menuIsDialogOpen(&g_NetJoinAddressDialog)) {
		return 0;
	}

	if (inputTextHandler(g_NetJoinAddr, NET_MAX_ADDR, &g_NetJoinAddrPtr, false) < 0) {
		// escape has been pressed, stop editing
		inputStopTextInput();
		menuPopDialog();
	}

	return 0;
}

static MenuItemHandlerResult menuhandlerJoinAddress(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		inputClearLastKey();
		inputClearLastTextChar();
		inputStartTextInput();
		g_NetJoinAddrPtr = strlen(g_NetJoinAddr);
		menuPushDialog(&g_NetJoinAddressDialog);
	}

	return 0;
}

// fojo: the menus can be reached with a session still up - a joiner the
// Joining dialog let go into the hub opens Online again and picks another
// server. netStartClient refuses while g_NetMode is set and says nothing, so
// Connect did nothing at all. A join from the menus leaves the server it is
// on first; a game this process is hosting is not thrown away for it.
static s32 netMenuStartClient(const char *addr)
{
	if (g_NetMode == NETMODE_CLIENT) {
		sysLogPrintf(LOG_NOTE, "NET: leaving the current server to join %s", addr);
		netDisconnect();
	}
	const s32 rc = netStartClient(addr);
	if (rc != 0 && g_NetMode == NETMODE_SERVER) {
		snprintf(g_NetLastDisconnect, sizeof(g_NetLastDisconnect), "Couldn't join: this game is hosting");
	}
	return rc;
}

MenuItemHandlerResult menuhandlerJoinStart(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		if (netMenuStartClient(g_NetJoinAddr) == 0) {
			menuPushDialog(&g_NetJoiningDialog);
		}
	}

	return 0;
}

static MenuItemHandlerResult menuhandlerJoinPlayerSetup(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		// load MP player file
		filelistCreate(0, FILETYPE_MPPLAYER);
		filelistsTick();
		menuPushDialog(&g_NetJoinPlayerSetupMenuDialog);
	}

	return 0;
}

/* favourites */

static s32 g_NetFavSelected = 0;

static MenuItemHandlerResult menuhandlerEnterFavName(s32 operation, struct menuitem *item, union handlerdata *data);
static struct menudialogdef g_NetFavNameDialog;
static struct menudialogdef g_NetFavActionDialog;
static struct menudialogdef g_NetFavMenuDialog;

static const char *menutextFavEntry(struct menuitem *item)
{
	static char tmp[NET_FAV_NAME_LEN + NET_MAX_ADDR + 8];
	const s32 i = item->param;
	if (!g_NetFavAddr[i][0]) {
		return "";
	}
	if (g_NetFavName[i][0]) {
		snprintf(tmp, sizeof(tmp), "%s\n", g_NetFavName[i]);
	} else {
		snprintf(tmp, sizeof(tmp), "%s\n", g_NetFavAddr[i]);
	}
	return tmp;
}

static const char *menutextFavAdd(struct menuitem *item)
{
	if (!g_NetJoinAddr[0]) {
		return "";
	}
	for (s32 i = 0; i < NET_FAV_MAX; i++) {
		if (g_NetFavAddr[i][0] && strcmp(g_NetFavAddr[i], g_NetJoinAddr) == 0) {
			return "";
		}
	}
	for (s32 i = 0; i < NET_FAV_MAX; i++) {
		if (!g_NetFavAddr[i][0]) {
			return "Add Current Address\n";
		}
	}
	return "";
}

static MenuItemHandlerResult menuhandlerFavAdd(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		for (s32 i = 0; i < NET_FAV_MAX; i++) {
			if (!g_NetFavAddr[i][0]) {
				strncpy(g_NetFavAddr[i], g_NetJoinAddr, NET_MAX_ADDR);
				g_NetFavAddr[i][NET_MAX_ADDR] = '\0';
				g_NetFavName[i][0] = '\0';
				break;
			}
		}
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerFavSelect(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		const s32 i = item->param;
		if (g_NetFavAddr[i][0]) {
			g_NetFavSelected = i;
			menuPushDialog(&g_NetFavActionDialog);
		}
	}
	return 0;
}

static const char *menutextFavActionLabel(struct menuitem *item)
{
	static char tmp[NET_FAV_NAME_LEN + NET_MAX_ADDR + 4];
	const s32 i = g_NetFavSelected;
	if (g_NetFavName[i][0]) {
		snprintf(tmp, sizeof(tmp), "%s\n", g_NetFavName[i]);
	} else {
		snprintf(tmp, sizeof(tmp), "%s\n", g_NetFavAddr[i]);
	}
	return tmp;
}

static MenuItemHandlerResult menuhandlerFavLoad(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		const s32 i = g_NetFavSelected;
		strncpy(g_NetJoinAddr, g_NetFavAddr[i], NET_MAX_ADDR);
		g_NetJoinAddr[NET_MAX_ADDR] = '\0';
		g_NetJoinAddrPtr = strlen(g_NetJoinAddr);
		menuPopDialog();
		menuPopDialog();
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerFavRename(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		strncpy(g_NetFavNewName, g_NetFavName[g_NetFavSelected], NET_FAV_NAME_LEN - 1);
		g_NetFavNewName[NET_FAV_NAME_LEN - 1] = '\0';
		g_NetFavNewNamePtr = strlen(g_NetFavNewName);
		inputClearLastKey();
		inputClearLastTextChar();
		inputStartTextInput();
		menuPushDialog(&g_NetFavNameDialog);
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerFavDelete(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		g_NetFavAddr[g_NetFavSelected][0] = '\0';
		g_NetFavName[g_NetFavSelected][0] = '\0';
		menuPopDialog();
	}
	return 0;
}

static const char *menutextFavNewName(struct menuitem *item)
{
	static char tmp[NET_FAV_NAME_LEN + 4];
	snprintf(tmp, sizeof(tmp), "%s_\n", g_NetFavNewName);
	return tmp;
}

static struct menuitem g_NetFavNameMenuItems[] = {
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE,
		(uintptr_t)&menutextFavNewName,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"ESC to save\n",
		0,
		menuhandlerEnterFavName,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetFavNameDialog = {
	MENUDIALOGTYPE_SUCCESS,
	(uintptr_t)"Favourite Name",
	g_NetFavNameMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_IGNOREBACK | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerEnterFavName(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (!menuIsDialogOpen(&g_NetFavNameDialog)) {
		return 0;
	}

	if (inputTextHandler(g_NetFavNewName, NET_FAV_NAME_LEN - 1, &g_NetFavNewNamePtr, false) < 0) {
		// ESC — save typed name into the selected slot and close
		strncpy(g_NetFavName[g_NetFavSelected], g_NetFavNewName, NET_FAV_NAME_LEN - 1);
		g_NetFavName[g_NetFavSelected][NET_FAV_NAME_LEN - 1] = '\0';
		inputStopTextInput();
		menuPopDialog();
	}

	return 0;
}

static struct menuitem g_NetFavActionMenuItems[] = {
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SMALLFONT,
		(uintptr_t)&menutextFavActionLabel,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Load\n",
		0,
		menuhandlerFavLoad,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Rename\n",
		0,
		menuhandlerFavRename,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Delete\n",
		0,
		menuhandlerFavDelete,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG,
		L_OPTIONS_213, // "Back"
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetFavActionDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Favourite",
	g_NetFavActionMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerFavMenu(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		menuPushDialog(&g_NetFavMenuDialog);
	}
	return 0;
}

static const char *menutextHideAddr(struct menuitem *item)
{
	return g_NetJoinHidden ? "On\n" : "Off\n";
}

static MenuItemHandlerResult menuhandlerHideAddr(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		g_NetJoinHidden = !g_NetJoinHidden;
	}
	return 0;
}

#define FAVLINE(n) \
	{ MENUITEMTYPE_SELECTABLE, (n), MENUITEMFLAG_SMALLFONT, \
	  (uintptr_t)&menutextFavEntry, 0, menuhandlerFavSelect }

static struct menuitem g_NetFavMenuItems[] = {
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		0,
		(uintptr_t)&menutextFavAdd,
		0,
		menuhandlerFavAdd,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	FAVLINE(0),
	FAVLINE(1),
	FAVLINE(2),
	FAVLINE(3),
	FAVLINE(4),
	FAVLINE(5),
	FAVLINE(6),
	FAVLINE(7),
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG,
		L_OPTIONS_213, // "Back"
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetFavMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Favourites",
	g_NetFavMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

/* join: optional password (direct joins to a passworded server) */

static struct menudialogdef g_NetJoinPwEditDialog;

// Value shown next to "Password:" in the Join menu — masked, or "(none)".
static const char *menutextJoinPwValue(struct menuitem *item)
{
	static char tmp[NET_MAX_PASSWORD + 2];
	if (!g_NetJoinPassword[0]) {
		return "(none)\n";
	}
	s32 n = (s32)strlen(g_NetJoinPassword);
	if (n > NET_MAX_PASSWORD) { n = NET_MAX_PASSWORD; }
	s32 i;
	for (i = 0; i < n; i++) { tmp[i] = '*'; }
	tmp[i] = '\n';
	tmp[i + 1] = '\0';
	return tmp;
}

// Editable masked password in the entry dialog.
static const char *menutextJoinPwEntry(struct menuitem *item)
{
	static char tmp[NET_MAX_PASSWORD + 3];
	s32 n = (s32)strlen(g_NetJoinPassword);
	if (n > NET_MAX_PASSWORD) { n = NET_MAX_PASSWORD; }
	s32 i;
	for (i = 0; i < n; i++) { tmp[i] = '*'; }
	tmp[i] = '_';
	tmp[i + 1] = '\n';
	tmp[i + 2] = '\0';
	return tmp;
}

static MenuItemHandlerResult menuhandlerEnterJoinPw(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (!menuIsDialogOpen(&g_NetJoinPwEditDialog)) {
		return 0;
	}
	if (inputTextHandler(g_NetJoinPassword, NET_MAX_PASSWORD, &g_NetJoinPasswordPtr, false) < 0) {
		// ESC / Enter — keep whatever was typed and close
		inputStopTextInput();
		menuPopDialog();
	}
	return 0;
}

static struct menuitem g_NetJoinPwEditMenuItems[] = {
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE,
		(uintptr_t)&menutextJoinPwEntry,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"ESC to save\n",
		0,
		menuhandlerEnterJoinPw,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetJoinPwEditDialog = {
	MENUDIALOGTYPE_SUCCESS,
	(uintptr_t)"Join Password (blank = none)",
	g_NetJoinPwEditMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_IGNOREBACK | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerJoinPassword(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		inputClearLastKey();
		inputClearLastTextChar();
		inputStartTextInput();
		g_NetJoinPasswordPtr = (s32)strlen(g_NetJoinPassword);
		menuPushDialog(&g_NetJoinPwEditDialog);
	}
	return 0;
}

struct menuitem g_NetJoinMenuItems[] = {
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Address:\n",
		(uintptr_t)&menutextJoinAddress,
		menuhandlerJoinAddress,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Favourites\n",
		0,
		menuhandlerFavMenu,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Hide Address:\n",
		(uintptr_t)&menutextHideAddr,
		menuhandlerHideAddr,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Password:\n",
		(uintptr_t)&menutextJoinPwValue,
		menuhandlerJoinPassword,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		0,
		L_MPMENU_028, // "Player Setup"
		0,
		menuhandlerJoinPlayerSetup,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		0,
		L_MPMENU_036, // "Start Game"
		0,
		menuhandlerJoinStart,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0,
		0,
		0,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG,
		L_OPTIONS_213, // "Back"
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

struct menudialogdef g_NetJoinMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Join Network Game",
	g_NetJoinMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

/* server browser (master-server directory + direct per-server queries) */

static s32 g_NetBrowserSelected = 0;
static s32 g_NetDetailsReqTick = 0;
static u32 g_NetBrowserMarquee = 0; // frame counter; scrolls the focused row's long name

static struct menudialogdef g_NetBrowserDialog;
static struct menudialogdef g_NetBrowserActionDialog;
static struct menudialogdef g_NetBrowserDetailsDialog;
static struct menudialogdef g_NetBrowserFiltersDialog;
static struct menudialogdef g_NetJoinPasswordDialog;
static MenuItemHandlerResult menuhandlerBrowserConnect(s32 operation, struct menuitem *item, union handlerdata *data);
static void netBrowserBeginConnect(void);
static s32 netBrowserSelectedNeedsSignin(void);
static void netSigninMenuOpen(s32 thenconnect);

// stagenum / scenario are sent as indices; resolve to display names locally
// (the same tables netmsgSvcLobbyStateWrite uses, available while disconnected).
static const char *netBrowserScenarioName(u8 scenario)
{
	static const char *const names[] = {
		"Combat", "Hold the Briefcase", "Hacker Central",
		"Pop-A-Cap", "King of the Hill", "Capture the Case",
		"Graffiti", "Zones", "Race",
	};
	return (scenario < (u8)(sizeof(names) / sizeof(names[0]))) ? names[scenario] : "?";
}

static const char *netBrowserMapName(u8 stagenum)
{
	for (s32 i = 0; i < 17; i++) {
		if (g_MpArenas[i].stagenum == stagenum) {
			return langGet(g_MpArenas[i].name);
		}
	}
	return "?";
}

// fojo: the list shows the rows g_NetBrowseFilter lets through
// (net/netbrowse.h); g_NetBrowserSelected stays a real row index. With no
// list file open (kai's master list, which is off) every row shows.
static s32 netBrowserListCount(void)
{
	return netBrowseCount() ? netBrowseShownCount() : g_NetServerCount;
}

static s32 netBrowserListRow(s32 k)
{
	return netBrowseCount() ? netBrowseShownRow(k) : (k >= 0 && k < g_NetServerCount ? k : -1);
}

static s32 netBrowserListPos(s32 row)
{
	return netBrowseCount() ? netBrowseShownPos(row) : row;
}

static const char *menutextBrowserHeader(struct menuitem *item)
{
	static char tmp[96];
	// fojo: the rows are the list file's (net/netbrowse.h), not a master's
	if (g_NetBrowserState == NETBROWSER_ERROR) {
		return "Could not open the browser\n";
	}
	if (g_NetServerCount == 0) {
		return "No servers listed (servers.json)\n";
	}
	const s32 shown = netBrowserListCount();
	if (shown < g_NetServerCount) {
		snprintf(tmp, sizeof(tmp), "%d of %d servers shown (%d hidden by Filters):\n",
				shown, g_NetServerCount, g_NetServerCount - shown);
	} else {
		snprintf(tmp, sizeof(tmp), "%d server%s listed:\n",
				g_NetServerCount, g_NetServerCount == 1 ? "" : "s");
	}
	return tmp;
}

// Short game-type label for the narrow Type column.
static const char *netBrowserScenarioShort(u8 scenario)
{
	static const char *const names[] = { "DM", "HtB", "HC", "PaC", "KotH", "CtC" };
	return (scenario < (u8)(sizeof(names) / sizeof(names[0]))) ? names[scenario] : "?";
}

// Render one piece of text at (x, y) in the extra-small font. Copies to a local
// buffer so callers can pass string literals (textRenderProjected wants char*).
// Wrap a batch of these between text0f153628 / text0f153780.
static Gfx *netBrowserText(Gfx *gdl, s32 x, s32 y, const char *s, u32 colour)
{
	char buf[64];
	s32 tx = x;
	s32 ty = y;
	snprintf(buf, sizeof(buf), "%s", s);
	return textRenderProjected(gdl, &tx, &ty, buf, g_CharsHandelGothicXs, g_FontHandelGothicXs,
			(s32)colour, viGetWidth(), viGetHeight(), 0, 0);
}

// Build the name-column text. For the focused row, a name longer than the column
// budget scrolls (marquee) via a character ticker driven by g_NetBrowserMarquee;
// other rows are truncated. NET_QF_PASSWORD shows a leading lock.
static void netBrowserRowName(char *out, s32 outsz, const struct netserverentry *e, s32 focused)
{
	char full[80];
	snprintf(full, sizeof(full), "%s%s", (e->flags & NET_QF_PASSWORD) ? "#" : "", e->name);
	const s32 budget = 15;
	const s32 len = (s32)strlen(full);

	if (len <= budget || !focused) {
		snprintf(out, outsz, "%.*s", budget, full);
		return;
	}

	char loop[100];
	snprintf(loop, sizeof(loop), "%s    ", full); // gap before it wraps
	const s32 looplen = (s32)strlen(loop);
	const s32 off = (s32)((g_NetBrowserMarquee / 8u) % (u32)looplen); // ~8 frames/char
	s32 i;
	for (i = 0; i < budget && i < outsz - 1; i++) {
		out[i] = loop[(off + i) % looplen];
	}
	out[i] = '\0';
}

// Shared column geometry so the header titles and the row cells line up. Each
// column has a divider X (where the '|' bar goes) and a text X a few pixels to
// its right, giving breathing room around the bars.
// fojo: the columns are the list's, for both modes - what a server is
// running comes from the block it adds to its reply (net/netbrowse.h), so a
// Team Missions row and a Combat Simulator row share one table.
struct netbrowsercols {
	s32 name;
	s32 dmode, mode;
	s32 dplaying, playing;
	s32 dseats, seats;
	s32 dping, ping;
};

static void netBrowserCols(struct netbrowsercols *c, s32 x0, s32 w)
{
	const s32 pad = 4; // gap between a divider bar and the text after it
	c->name     = x0 + 2;
	c->dmode    = x0 + w * 32 / 100; c->mode    = c->dmode + pad;
	c->dplaying = x0 + w * 41 / 100; c->playing = c->dplaying + pad;
	c->dseats   = x0 + w * 76 / 100; c->seats   = c->dseats + pad;
	c->dping    = x0 + w * 88 / 100; c->ping    = c->dping + pad;
}

// Custom render for one server row (MENUOP_RENDER on the LIST item). Columns are
// drawn at fixed pixel X (so they truly align), with faint '|' dividers. The menu
// passes the row index in data->list.unk04 and per-row state in renderdata
// (x/y/width/colour, unk10 = focused). Tracks the focused row for activation.
static Gfx *netBrowserRenderRow(union handlerdata *data)
{
	Gfx *gdl = data->type19.gdl;
	struct menuitemrenderdata *rd = data->type19.renderdata2;
	const s32 row = netBrowserListRow((s32)data->list.unk04);
	if (!rd || row < 0 || row >= g_NetServerCount) {
		return gdl;
	}
	const struct netserverentry *e = &g_NetServerList[row];
	if (rd->unk10) {
		g_NetBrowserSelected = row; // focused row → action dialog target
	}

	const s32 x0 = rd->x;
	const s32 w = rd->width;
	const s32 y = rd->y;
	const u32 col = rd->colour;
	const u32 divc = 0xa0a0a050; // faint grey dividers

	struct netbrowsercols c;
	netBrowserCols(&c, x0, w);
	char buf[80];
	struct netbrowserow view;
	char why[96];
	u32 rowcol = col;

	memset(&view, 0, sizeof(view));
	why[0] = '\0';
	if (netBrowseRow(row, &view)) {
		netBrowseWhyNot(&view, why, sizeof(why));
	}
	// a row that cannot be joined, is not answering, or whose directory
	// entry has gone stale (shown only when Filters says so) is drawn faint
	if (why[0] || view.state != NETBROWSE_UP || view.stale) {
		rowcol = (col & 0xffffff00) | 0x70;
	}

	gdl = text0f153628(gdl);

	gdl = netBrowserText(gdl, c.dmode,    y, "|", divc);
	gdl = netBrowserText(gdl, c.dplaying, y, "|", divc);
	gdl = netBrowserText(gdl, c.dseats,   y, "|", divc);
	gdl = netBrowserText(gdl, c.dping,    y, "|", divc);

	netBrowserRowName(buf, sizeof(buf), e, rd->unk10);
	gdl = netBrowserText(gdl, c.name, y, buf, rowcol);

	if (view.state != NETBROWSE_UP) {
		gdl = netBrowserText(gdl, c.playing, y, view.state == NETBROWSE_SILENT ? "not answering" : "asking...", rowcol);
		gdl = netBrowserText(gdl, c.ping, y, "--", rowcol);
	} else {
		const s32 team = view.hasinfo && view.info.mode == NETBROWSE_MODE_TEAM;

		gdl = netBrowserText(gdl, c.mode, y, !view.hasinfo ? "?" : team ? "TM" : "CS", rowcol);

		if (team) {
			char stage[96];
			s32 taken = 0;
			netBrowseStageLabel(&view.info, stage, sizeof(stage));
			snprintf(buf, sizeof(buf), "%.17s", stage); // what fits before the seats column
			gdl = netBrowserText(gdl, c.playing, y, buf, rowcol);
			for (s32 i = 0; i < view.info.numseats; i++) {
				taken += view.info.seattaken[i] != NETBROWSE_SEAT_OPEN;
			}
			snprintf(buf, sizeof(buf), "%d/%d", taken, (s32)view.info.numseats);
		} else {
			// kai's summary names the arena by number, which this install
			// can still read back for its own arenas
			snprintf(buf, sizeof(buf), "%s %.16s", netBrowserScenarioShort(e->scenario), netBrowserMapName(e->stagenum));
			gdl = netBrowserText(gdl, c.playing, y, buf, rowcol);
			snprintf(buf, sizeof(buf), "%d/%d", (s32)e->num_clients, (s32)e->max_clients);
		}
		gdl = netBrowserText(gdl, c.seats, y, buf, rowcol);

		snprintf(buf, sizeof(buf), "%dms", (s32)view.ping);
		gdl = netBrowserText(gdl, c.ping, y, buf, rowcol);
	}

	gdl = text0f153780(gdl);
	return gdl;
}

// Custom-render label drawing the column titles, aligned to the row columns.
static MenuItemHandlerResult menuhandlerBrowserHeader(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation != MENUOP_RENDER) {
		return 0;
	}
	Gfx *gdl = data->type19.gdl;
	struct menuitemrenderdata *rd = data->type19.renderdata2;
	if (!rd) {
		return (intptr_t)gdl;
	}
	const s32 x0 = rd->x;
	const s32 w = rd->width;
	const s32 y = rd->y;
	const u32 col = 0xc8c8c8c0;
	const u32 divc = 0xa0a0a050;
	struct netbrowsercols c;
	netBrowserCols(&c, x0, w);

	gdl = text0f153628(gdl);
	gdl = netBrowserText(gdl, c.dmode,    y, "|", divc);
	gdl = netBrowserText(gdl, c.dplaying, y, "|", divc);
	gdl = netBrowserText(gdl, c.dseats,   y, "|", divc);
	gdl = netBrowserText(gdl, c.dping,    y, "|", divc);
	gdl = netBrowserText(gdl, c.name,    y, "Name",    col);
	gdl = netBrowserText(gdl, c.mode,    y, "Mode",    col);
	gdl = netBrowserText(gdl, c.playing, y, "Playing", col);
	gdl = netBrowserText(gdl, c.seats,   y, "Seats",   col);
	gdl = netBrowserText(gdl, c.ping,    y, "Ping",    col);
	gdl = text0f153780(gdl);

	return (intptr_t)gdl;
}

// The server table itself (MENUITEMTYPE_LIST). The menu handles scrolling +
// focus; we provide the row count, height, current selection, per-row render,
// and open the action dialog when a row is activated.
static MenuItemHandlerResult menuhandlerBrowserList(s32 operation, struct menuitem *item, union handlerdata *data)
{
	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->list.value = netBrowserListCount();
		break;
	case MENUOP_GETOPTIONHEIGHT:
		data->list.value = 9;
		break;
	case MENUOP_GETSELECTEDINDEX: {
		// a selected row the filters now hide puts the focus on the first shown
		const s32 pos = netBrowserListPos(g_NetBrowserSelected);
		data->list.value = pos >= 0 ? pos : 0;
		break;
	}
	case MENUOP_RENDER:
		return (intptr_t)netBrowserRenderRow(data);
	case MENUOP_SET:
		// g_NetBrowserSelected is kept current by the focused row's render.
		if (g_NetBrowserSelected >= 0 && g_NetBrowserSelected < g_NetServerCount
				&& netBrowserListPos(g_NetBrowserSelected) >= 0) {
			menuPushDialog(&g_NetBrowserActionDialog);
		}
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerBrowserRefresh(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		netBrowseRefresh(); // fojo: read the list file again, ask everyone again
	}
	return 0;
}

// Drives the query socket: open/close the standalone UDP socket with the dialog
// and poll it every frame (MENUOP_TICK fires once per frame for the active dialog).
static s32 netBrowserDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	switch (operation) {
	case MENUOP_OPEN:
		netBrowseOpen(); // fojo: the list file's rows, no master
		break;
	case MENUOP_TICK:
		netBrowseOpen(); // still being looked at: keeps the socket from idling out
		netBrowserTick();
		g_NetBrowserMarquee++; // advance the focused-row name scroll
		break;
	case MENUOP_CLOSE:
		netBrowserClose();
		break;
	}
	return 0;
}

static struct menuitem g_NetBrowserMenuItems[] = {
	// status line ("N servers found" / "Searching..." / "Master unreachable")
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextBrowserHeader, 0, NULL },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	// custom-rendered column header (under the line), aligned to the list columns.
	// Needs a (blank) literal text or menuitemLabelRender bails before the custom
	// MENUOP_RENDER call (it early-returns on a null param2/text).
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_LITERAL_TEXT | MENUITEMFLAG_SMALLFONT | MENUITEMFLAG_LIST_CUSTOMRENDER, (uintptr_t)" ", 0, menuhandlerBrowserHeader },
	// the scrollable server table (one custom-rendered row per server). The list
	// keeps the focused row vertically centred, so a shorter area keeps the rows
	// up near the header instead of halfway down the window.
	{
		MENUITEMTYPE_LIST,
		0,
		MENUITEMFLAG_LIST_CUSTOMRENDER,
		0x00000118,
		0x00000030,
		menuhandlerBrowserList,
	},
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_OPENSDIALOG | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Filters\n",
		0,
		(void *)&g_NetBrowserFiltersDialog,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Refresh\n",
		0,
		menuhandlerBrowserRefresh,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG,
		L_OPTIONS_213, // "Back"
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetBrowserDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Server Browser",
	g_NetBrowserMenuItems,
	netBrowserDialogHandler,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

/* browser: Filters (fojo, net/netbrowse.h). One g_NetBrowseFilter for this
 * menu and the fojOS tab, kept in pd.ini. */

#define NETBROWSER_FILTER_SILENT   1
#define NETBROWSER_FILTER_STALE    2
#define NETBROWSER_FILTER_MYMODS   3
#define NETBROWSER_FILTER_OPEN     4
#define NETBROWSER_FILTER_NOSIGNIN 5
#define NETBROWSER_FILTER_FOREIGN  6

static s32 *netBrowserFilterField(uintptr_t which)
{
	switch (which) {
	case NETBROWSER_FILTER_SILENT:   return &g_NetBrowseFilter.showsilent;
	case NETBROWSER_FILTER_STALE:    return &g_NetBrowseFilter.showstale;
	case NETBROWSER_FILTER_MYMODS:   return &g_NetBrowseFilter.mymods;
	case NETBROWSER_FILTER_OPEN:     return &g_NetBrowseFilter.openseats;
	case NETBROWSER_FILTER_NOSIGNIN: return &g_NetBrowseFilter.nosignin;
	case NETBROWSER_FILTER_FOREIGN:  return &g_NetBrowseFilter.showforeign;
	}
	return NULL;
}

static MenuItemHandlerResult menuhandlerBrowserFilterCheck(s32 operation, struct menuitem *item, union handlerdata *data)
{
	s32 *field = netBrowserFilterField(item->param3);

	if (!field) {
		return 0;
	}
	switch (operation) {
	case MENUOP_GET:
		return *field != 0;
	case MENUOP_SET:
		*field = data->checkbox.value ? 1 : 0;
		netBrowseFilterChanged();
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerBrowserFilterMode(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = { "Any", "Team Missions", "Combat Simulator" };
	static const u8 modes[] = { 0, NETBROWSE_MODE_TEAM, NETBROWSE_MODE_COMBAT };

	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = sizeof(opts) / sizeof(opts[0]);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value];
	case MENUOP_SET:
		if (data->checkbox.value < sizeof(modes)) {
			g_NetBrowseFilter.mode = modes[data->checkbox.value];
			netBrowseFilterChanged();
		}
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = 0;
		for (u32 i = 0; i < sizeof(modes); i++) {
			if (modes[i] == g_NetBrowseFilter.mode) {
				data->dropdown.value = i;
			}
		}
		break;
	}
	return 0;
}

static const char *menutextBrowserFiltersNote(struct menuitem *item)
{
	static char tmp[96];
	if (g_NetBrowseStaleHours > 0) {
		snprintf(tmp, sizeof(tmp), "Stale: its directory entry is older than %d hours\n", g_NetBrowseStaleHours);
	} else {
		snprintf(tmp, sizeof(tmp), "Stale: off (Net.Browse.StaleHours is 0)\n");
	}
	return tmp;
}

static struct menuitem g_NetBrowserFiltersMenuItems[] = {
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Show servers not answering", NETBROWSER_FILTER_SILENT,   menuhandlerBrowserFilterCheck },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Show stale servers",         NETBROWSER_FILTER_STALE,    menuhandlerBrowserFilterCheck },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Show other games and ports", NETBROWSER_FILTER_FOREIGN,  menuhandlerBrowserFilterCheck },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Mode", 0, menuhandlerBrowserFilterMode },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Only my mods",               NETBROWSER_FILTER_MYMODS,   menuhandlerBrowserFilterCheck },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Only with a free seat",      NETBROWSER_FILTER_OPEN,     menuhandlerBrowserFilterCheck },
	{ MENUITEMTYPE_CHECKBOX, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Hide ones needing sign-in",  NETBROWSER_FILTER_NOSIGNIN, menuhandlerBrowserFilterCheck },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextBrowserFiltersNote, 0, NULL },
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG,
		L_OPTIONS_213, // "Back"
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetBrowserFiltersDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Filters",
	g_NetBrowserFiltersMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT,
	NULL,
};

/* browser: per-server action menu (Connect / Details / Add Favourite) */

static const char *menutextBrowserActionTitle(struct menuitem *item)
{
	static char tmp[NET_BROWSER_NAME_LEN + 2];
	if (g_NetBrowserSelected < g_NetServerCount) {
		snprintf(tmp, sizeof(tmp), "%s\n", g_NetServerList[g_NetBrowserSelected].name);
		return tmp;
	}
	return "";
}

static MenuItemHandlerResult menuhandlerBrowserDetails(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		menuPushDialog(&g_NetBrowserDetailsDialog);
	}
	return 0;
}

// fojo: one line under the server's name - what it is running, or why a
// join would be turned away (net/netbrowse.h)
static const char *menutextBrowserActionWhat(struct menuitem *item)
{
	static char tmp[200];
	struct netbrowserow view;
	char why[96], stage[96];

	if (!netBrowseRow(g_NetBrowserSelected, &view)) {
		return "";
	}
	netBrowseWhyNot(&view, why, sizeof(why));
	if (why[0]) {
		snprintf(tmp, sizeof(tmp), "Cannot join: %s\n", why);
	} else if (view.state != NETBROWSE_UP) {
		snprintf(tmp, sizeof(tmp), "%s\n", view.state == NETBROWSE_SILENT ? "Not answering" : "Asking...");
	} else if (view.hasinfo) {
		netBrowseStageLabel(&view.info, stage, sizeof(stage));
		snprintf(tmp, sizeof(tmp), "%s: %s%s%s\n", netBrowseModeName(view.info.mode), stage,
				view.info.captain[0] ? "\nCaptain: " : "", view.info.captain);
	} else {
		snprintf(tmp, sizeof(tmp), "%s\n", view.addr);
	}
	// how the last try ended ("Couldn't join: Connection timed out"): the
	// Joining dialog has gone by then and this is the screen under it
	if (g_NetLastDisconnect[0] && g_NetMode == NETMODE_NONE) {
		const size_t n = strlen(tmp);
		snprintf(tmp + n, sizeof(tmp) - n, "%s\n", g_NetLastDisconnect);
	}
	return tmp;
}

static s32 netBrowserSelectedNeedsSignin(void)
{
	struct netbrowserow view;
	return netBrowseRow(g_NetBrowserSelected, &view) && netBrowseOnlyNeedsSignin(&view);
}

static s32 netBrowserSelectedJoinable(void)
{
	struct netbrowserow view;
	char why[96];

	if (!netBrowseRow(g_NetBrowserSelected, &view)) {
		return 1; // not a list row (kai's master list): nothing to say
	}
	netBrowseWhyNot(&view, why, sizeof(why));
	return why[0] == '\0';
}

static MenuItemHandlerResult menuhandlerBrowserAddFav(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET && g_NetBrowserSelected < g_NetServerCount) {
		const struct netserverentry *e = &g_NetServerList[g_NetBrowserSelected];
		for (s32 i = 0; i < NET_FAV_MAX; i++) {
			if (g_NetFavAddr[i][0] && strcmp(g_NetFavAddr[i], e->addr) == 0) {
				return 0; // already saved
			}
		}
		for (s32 i = 0; i < NET_FAV_MAX; i++) {
			if (!g_NetFavAddr[i][0]) {
				strncpy(g_NetFavAddr[i], e->addr, NET_MAX_ADDR);
				g_NetFavAddr[i][NET_MAX_ADDR] = '\0';
				strncpy(g_NetFavName[i], e->name, NET_FAV_NAME_LEN - 1);
				g_NetFavName[i][NET_FAV_NAME_LEN - 1] = '\0';
				break;
			}
		}
	}
	return 0;
}

static struct menuitem g_NetBrowserActionMenuItems[] = {
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SMALLFONT,
		(uintptr_t)&menutextBrowserActionTitle,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SMALLFONT,
		(uintptr_t)&menutextBrowserActionWhat,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Connect\n",
		0,
		menuhandlerBrowserConnect,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Details\n",
		0,
		menuhandlerBrowserDetails,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Add to Favourites\n",
		0,
		menuhandlerBrowserAddFav,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG,
		L_OPTIONS_213, // "Back"
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetBrowserActionDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Server",
	g_NetBrowserActionMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

/* browser: live details (re-queried ~1Hz from the selected server) */

static char *menutextDetailsLine(struct menuitem *item)
{
	static char tmp[160];
	static const char *const s_diff[] = {
		"Meat", "Easy", "Normal", "Hard", "Perfect", "Dark", "?"
	};
	const struct netserverdetails *d = &g_NetServerDetails;
	const u8 idx = item->param;

	if (!d->valid) {
		return (idx == 0) ? "Querying server...\n" : "";
	}

	// 0: server name
	if (idx == 0) {
		snprintf(tmp, sizeof(tmp), "%s\n", d->name[0] ? d->name : "?");
		return tmp;
	}

	// 1: type - map
	if (idx == 1) {
		snprintf(tmp, sizeof(tmp), "%s - %s\n",
				netBrowserScenarioName(d->scenario), netBrowserMapName(d->stagenum));
		return tmp;
	}

	// 2: score / time limits (hidden if all zero)
	if (idx == 2) {
		if (!d->scorelimit && !d->timelimit && !d->teamscorelimit) {
			return "";
		}
		tmp[0] = '\0';
		char seg[48];
		if (d->scorelimit) {
			snprintf(seg, sizeof(seg), "Pts: %d", (s32)d->scorelimit);
			strncat(tmp, seg, sizeof(tmp) - strlen(tmp) - 1);
		}
		if (d->timelimit) {
			if (tmp[0]) { strncat(tmp, "  ", sizeof(tmp) - strlen(tmp) - 1); }
			snprintf(seg, sizeof(seg), "Time: %d:00", (s32)d->timelimit);
			strncat(tmp, seg, sizeof(tmp) - strlen(tmp) - 1);
		}
		if (d->teamscorelimit) {
			if (tmp[0]) { strncat(tmp, "  ", sizeof(tmp) - strlen(tmp) - 1); }
			snprintf(seg, sizeof(seg), "Team Pts: %d", (s32)d->teamscorelimit);
			strncat(tmp, seg, sizeof(tmp) - strlen(tmp) - 1);
		}
		strncat(tmp, "\n", sizeof(tmp) - strlen(tmp) - 1);
		return tmp;
	}

	// 21: server mod + local-compatibility marker (rendered between the
	// limits row and the player list — see the items array order). The join
	// auth rejects a mod-dir mismatch, so warn before a doomed connect;
	// netmaster.c computes modmatch at parse time (netModDirName compare).
	if (idx == 21) {
		if (d->modmatch) {
			if (!d->mod[0]) {
				return ""; // both vanilla — nothing to report
			}
			snprintf(tmp, sizeof(tmp), "Mod: %s\n", d->mod);
		} else {
			snprintf(tmp, sizeof(tmp), "Mod: %s - mismatch, can't join\n",
					d->mod[0] ? d->mod : "none");
		}
		return tmp;
	}

	// 3: "Players (N):"
	if (idx == 3) {
		if (!d->num_players) { return ""; }
		snprintf(tmp, sizeof(tmp), "Players (%d):\n", (s32)d->num_players);
		return tmp;
	}

	// 4-11: player rows
	if (idx >= 4 && idx <= 11) {
		const s32 p = (s32)(idx - 4);
		if (p >= (s32)d->num_players) { return ""; }
		const struct netserverdetailplayer *pl = &d->players[p];
		char ping[12];
		if (pl->ping == 0) {
			snprintf(ping, sizeof(ping), "--");
		} else {
			snprintf(ping, sizeof(ping), "%dms", (s32)pl->ping);
		}
		snprintf(tmp, sizeof(tmp), "  %-12.12s  %d pts  %d d  %s\n",
				pl->name, (s32)pl->score, (s32)pl->deaths, ping);
		return tmp;
	}

	// 12: "Sims (N):"
	if (idx == 12) {
		if (!d->num_sims) { return ""; }
		snprintf(tmp, sizeof(tmp), "Sims (%d):\n", (s32)d->num_sims);
		return tmp;
	}

	// 13-20: sim rows
	if (idx >= 13 && idx <= 20) {
		const s32 s = (s32)(idx - 13);
		if (s >= (s32)d->num_sims) { return ""; }
		const struct netserverdetailsim *si = &d->sims[s];
		const u8 df = (si->difficulty < 6u) ? si->difficulty : 6u;
		snprintf(tmp, sizeof(tmp), "  %-12.12s  %s  %d pts\n",
				si->name, s_diff[df], (s32)si->score);
		return tmp;
	}

	return "";
}

// Keeps the socket pumped while the details dialog is on top of the browser,
// and re-queries the selected server ~1Hz for a live scoreboard.
static s32 netBrowserDetailsDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	switch (operation) {
	case MENUOP_OPEN:
		g_NetServerDetails.valid = 0;
		g_NetDetailsReqTick = 0;
		netBrowserQueryDetails(g_NetBrowserSelected);
		break;
	case MENUOP_TICK:
		netBrowserTick();
		if (++g_NetDetailsReqTick >= 60) { // ~1s at 60fps
			g_NetDetailsReqTick = 0;
			netBrowserQueryDetails(g_NetBrowserSelected);
		}
		break;
	}
	return 0;
}

#define DETAILLINE(n) \
	{ MENUITEMTYPE_LABEL, (n), MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextDetailsLine, 0, NULL }

static struct menuitem g_NetBrowserDetailsMenuItems[] = {
	// Display order is array order; the param (passed to menutextDetailsLine)
	// picks the text. 21 = the mod line, rendered after the limits row.
	DETAILLINE(0),  DETAILLINE(1),  DETAILLINE(2),  DETAILLINE(21),
	DETAILLINE(3),
	DETAILLINE(4),  DETAILLINE(5),  DETAILLINE(6),  DETAILLINE(7),
	DETAILLINE(8),  DETAILLINE(9),  DETAILLINE(10), DETAILLINE(11),
	DETAILLINE(12), DETAILLINE(13), DETAILLINE(14), DETAILLINE(15),
	DETAILLINE(16), DETAILLINE(17), DETAILLINE(18), DETAILLINE(19),
	DETAILLINE(20),
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Connect\n",
		0,
		menuhandlerBrowserConnect,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG,
		L_OPTIONS_213, // "Back"
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

#undef DETAILLINE

static struct menudialogdef g_NetBrowserDetailsDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Server Details",
	g_NetBrowserDetailsMenuItems,
	netBrowserDetailsDialogHandler,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

/* browser: join-password prompt (shown before connecting to a passworded server) */

static char *menutextJoinPassword(struct menuitem *item)
{
	static char tmp[NET_MAX_PASSWORD + 3];
	s32 n = (s32)strlen(g_NetJoinPassword);
	if (n > NET_MAX_PASSWORD) { n = NET_MAX_PASSWORD; }
	s32 i;
	for (i = 0; i < n; i++) { tmp[i] = '*'; }
	tmp[i] = '_';
	tmp[i + 1] = '\n';
	tmp[i + 2] = '\0';
	return tmp;
}

static MenuItemHandlerResult menuhandlerEnterJoinPassword(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (!menuIsDialogOpen(&g_NetJoinPasswordDialog)) {
		return 0;
	}
	const s32 r = inputTextHandler(g_NetJoinPassword, NET_MAX_PASSWORD, &g_NetJoinPasswordPtr, false);
	if (r > 0) {
		// Enter — connect with the entered password
		inputStopTextInput();
		netBrowserBeginConnect();
	} else if (r < 0) {
		// ESC — cancel, return to the action menu
		inputStopTextInput();
		menuPopDialog();
	}
	return 0;
}

static struct menuitem g_NetJoinPasswordMenuItems[] = {
	{
		MENUITEMTYPE_LABEL,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE,
		(uintptr_t)&menutextJoinPassword,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0, 0, 0, 0, NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CENTRE | MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"ENTER to connect, ESC to cancel\n",
		0,
		menuhandlerEnterJoinPassword,
	},
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetJoinPasswordDialog = {
	MENUDIALOGTYPE_SUCCESS,
	(uintptr_t)"Server Password",
	g_NetJoinPasswordMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_IGNOREBACK | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

// Connect to the selected server. Closes every browser dialog first (which
// fires g_NetBrowserDialog's CLOSE handler → destroys the query socket), then
// starts the client and shows the Joining dialog.
static void netBrowserBeginConnect(void)
{
	while (menuIsDialogOpen(&g_NetJoinPasswordDialog)
			|| menuIsDialogOpen(&g_NetBrowserDetailsDialog)
			|| menuIsDialogOpen(&g_NetBrowserActionDialog)
			|| menuIsDialogOpen(&g_NetBrowserDialog)) {
		menuPopDialog();
	}
	if (netMenuStartClient(g_NetJoinAddr) == 0) {
		menuPushDialog(&g_NetJoiningDialog);
	}
}

static MenuItemHandlerResult menuhandlerBrowserConnect(s32 operation, struct menuitem *item, union handlerdata *data)
{
	// fojo: a row that would be turned away is not offered - unless signing
	// in is all it wants, and then Connect signs in first
	const s32 signinfirst = netBrowserSelectedNeedsSignin();
	if (operation == MENUOP_CHECKDISABLED) {
		return !netBrowserSelectedJoinable() && !signinfirst;
	}
	if (operation != MENUOP_SET || g_NetBrowserSelected >= g_NetServerCount || (!netBrowserSelectedJoinable() && !signinfirst)) {
		return 0;
	}
	const struct netserverentry *e = &g_NetServerList[g_NetBrowserSelected];
	strncpy(g_NetJoinAddr, e->addr, NET_MAX_ADDR);
	g_NetJoinAddr[NET_MAX_ADDR] = '\0';
	g_NetJoinAddrPtr = (s32)strlen(g_NetJoinAddr);

	if (signinfirst) {
		g_NetJoinPassword[0] = '\0';
		netSigninMenuOpen(1); // and connect to g_NetJoinAddr once signed in
		return 0;
	}

	if (e->flags & NET_QF_PASSWORD) {
		// prompt for the password, then connect from the prompt handler
		g_NetJoinPassword[0] = '\0';
		g_NetJoinPasswordPtr = 0;
		inputClearLastKey();
		inputClearLastTextChar();
		inputStartTextInput();
		menuPushDialog(&g_NetJoinPasswordDialog);
	} else {
		g_NetJoinPassword[0] = '\0';
		netBrowserBeginConnect();
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerServerBrowser(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		menuPushDialog(&g_NetBrowserDialog);
	}
	return 0;
}

/* main */

#if NETMENU_KAI_HOSTING

MenuItemHandlerResult menuhandlerHostGame(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		g_NetMenuPort = g_NetServerPort;
		g_NetMenuMaxPlayers = g_NetMaxClients;
		menuPushDialog(&g_NetHostMenuDialog);
	}

	return 0;
}

#endif // NETMENU_KAI_HOSTING

MenuItemHandlerResult menuhandlerJoinGame(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		if (g_NetJoinAddr[0] == '\0') {
			strncpy(g_NetJoinAddr, g_NetLastJoinAddr, NET_MAX_ADDR);
			g_NetJoinAddrPtr = strlen(g_NetJoinAddr);
		}
		menuPushDialog(&g_NetJoinMenuDialog);
	}

	return 0;
}

#if NETMENU_KAI_HOSTING
// ---- Cooperative (campaign co-op) online lobby — F0 (docs/PORT_COOP_ONLINE.md) ----
// Host-side front-end that replaces the /coop console command: pick mission +
// difficulty + mutators, Start Hosting (server/lobby), then Launch Mission for
// everyone via netCoopEnterStage. Clients join through the normal Join Game /
// Server Browser; the host's SVC_STAGE_START (NETSTAGEMODE_COOP) pulls them into
// the same stage. The mutator selections (Lives, Body Type) and the profile import
// are stored/stubbed here now; their gameplay/render wiring lands in F1/F2/F3.
static s32 g_NetCoopMenuStageIdx = SOLOSTAGEINDEX_DEFECTION;
static s32 g_NetCoopMenuDiff = DIFF_A;
// Lives mode + count live in net globals g_NetCoopLivesMode / g_NetCoopLivesCount
// (net.h) so they sync to clients in SVC_STAGE_START (F3).
// Body type lives in the net global g_NetCoopBodyMode (net.h) so it can be
// resolved + synced at stage start (F2). COOPBODY_FEMININE/MASCULINE/RANDOM.

static MenuItemHandlerResult menuhandlerNetCoopStage(s32 operation, struct menuitem *item, union handlerdata *data)
{
	// Host-only setting: greyed out (disabled) for clients; the host owns these.
	if (operation == MENUOP_CHECKDISABLED) {
		return (g_NetMode == NETMODE_CLIENT) ? 1 : 0;
	}

	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = NUM_SOLOSTAGES;
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)langGet(g_SoloStages[data->dropdown.value].name3);
	case MENUOP_SET:
		g_NetCoopMenuStageIdx = (s32)data->checkbox.value;
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = (g_NetCoopMenuStageIdx >= 0 && g_NetCoopMenuStageIdx < NUM_SOLOSTAGES) ? g_NetCoopMenuStageIdx : 0;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerNetCoopDifficulty(s32 operation, struct menuitem *item, union handlerdata *data)
{
	// Host-only setting: greyed out (disabled) for clients; the host owns these.
	if (operation == MENUOP_CHECKDISABLED) {
		return (g_NetMode == NETMODE_CLIENT) ? 1 : 0;
	}

	static const char *const opts[] = { "Agent", "Special Agent", "Perfect Agent", "Perfect Dark" };
	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = sizeof(opts) / sizeof(opts[0]);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value];
	case MENUOP_SET:
		g_NetCoopMenuDiff = (s32)data->checkbox.value;
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = (g_NetCoopMenuDiff >= DIFF_A && g_NetCoopMenuDiff <= DIFF_PD) ? g_NetCoopMenuDiff : DIFF_A;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerNetCoopLives(s32 operation, struct menuitem *item, union handlerdata *data)
{
	// Host-only setting: greyed out (disabled) for clients; the host owns these.
	if (operation == MENUOP_CHECKDISABLED) {
		return (g_NetMode == NETMODE_CLIENT) ? 1 : 0;
	}

	// F3 host mutator. Off = stock steal-half-a-buddy's-health revive; Per Player /
	// Shared Pool replace it with a respawn budget. Synced in SVC_STAGE_START.
	static const char *const opts[] = { "Off (Steal Health)", "Per Player", "Shared Pool" };
	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = sizeof(opts) / sizeof(opts[0]);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value];
	case MENUOP_SET:
		g_NetCoopLivesMode = (s32)data->checkbox.value;
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = (g_NetCoopLivesMode >= COOP_LIVES_OFF && g_NetCoopLivesMode <= COOP_LIVES_SHARED) ? g_NetCoopLivesMode : COOP_LIVES_OFF;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerNetCoopLivesCount(s32 operation, struct menuitem *item, union handlerdata *data)
{
	// Host-only setting: greyed out (disabled) for clients; the host owns these.
	if (operation == MENUOP_CHECKDISABLED) {
		return (g_NetMode == NETMODE_CLIENT) ? 1 : 0;
	}

	// F3: lives granted per player (Per Player) or, scaled by player count, the
	// shared pool (Shared Pool). Options 1..9. Only meaningful when Lives != Off.
	static const char *const opts[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9" };
	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = sizeof(opts) / sizeof(opts[0]);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value];
	case MENUOP_SET:
		g_NetCoopLivesCount = (s32)data->checkbox.value + 1;
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = (g_NetCoopLivesCount >= 1 && g_NetCoopLivesCount <= 9) ? g_NetCoopLivesCount - 1 : 2;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerNetCoopBody(s32 operation, struct menuitem *item, union handlerdata *data)
{
	// F2: PER-PLAYER body-type choice. Stored in g_NetCoopBodyMode and pushed to
	// the host via CLC_SETTINGS (netClientSettingsChanged), where it is resolved
	// into the synced per-player bitmask at stage start. "Masculine" falls back to
	// the feminine model until per-outfit masculine art exists. The head is always
	// the player's Combat Sim profile head regardless of this choice.
	static const char *const opts[] = { "Feminine", "Masculine", "Random" };
	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = sizeof(opts) / sizeof(opts[0]);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value];
	case MENUOP_SET:
		g_NetCoopBodyMode = (s32)data->checkbox.value;
		netClientSettingsChanged(); // push the choice to the host (no-op when hosting)
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = (g_NetCoopBodyMode >= COOPBODY_FEMININE && g_NetCoopBodyMode <= COOPBODY_RANDOM) ? g_NetCoopBodyMode : COOPBODY_FEMININE;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerNetCoopImportProfile(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		// F1 (todo): copy the active Combat Sim profile's head/body/name into the
		// local co-op identity and the SVC_STAGE_START co-op manifest.
		sysLogPrintf(LOG_CHAT, "NET: co-op profile import not yet implemented");
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerNetCoopStartHosting(s32 operation, struct menuitem *item, union handlerdata *data)
{
	// Host-only setting: greyed out (disabled) for clients; the host owns these.
	if (operation == MENUOP_CHECKDISABLED) {
		return (g_NetMode == NETMODE_CLIENT) ? 1 : 0;
	}

	if (operation == MENUOP_SET) {
		if (g_NetMode == NETMODE_SERVER) {
			g_NetCoopHosting = 1; // mark co-op so joining clients show the co-op window
			sysLogPrintf(LOG_CHAT, "NET: already hosting — configure, then Launch Mission");
		} else if (netStartServer(g_NetServerPort, g_NetMaxClients) == 0) {
			g_NetCoopHosting = 1; // advertised as netlobbystate.iscoop in SVC_LOBBY_STATE
			sysLogPrintf(LOG_CHAT, "NET: co-op server started — waiting for players, then Launch Mission");
		} else {
			sysLogPrintf(LOG_CHAT, "NET: failed to start co-op server");
		}
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerNetCoopLaunch(s32 operation, struct menuitem *item, union handlerdata *data)
{
	// Host-only setting: greyed out (disabled) for clients; the host owns these.
	if (operation == MENUOP_CHECKDISABLED) {
		return (g_NetMode == NETMODE_CLIENT) ? 1 : 0;
	}

	if (operation == MENUOP_SET) {
		if (g_NetMode != NETMODE_SERVER) {
			sysLogPrintf(LOG_CHAT, "NET: Start Hosting first");
			return 0;
		}
		s32 idx = (g_NetCoopMenuStageIdx >= 0 && g_NetCoopMenuStageIdx < NUM_SOLOSTAGES) ? g_NetCoopMenuStageIdx : SOLOSTAGEINDEX_DEFECTION;
		g_MissionConfig.stageindex = idx;
		// Same entry point as the /coop command; N = g_NetNumClients (host + all
		// connected partners). See netCoopEnterStage / PORT_COOP_8P.md Bucket C.
		sysLogPrintf(LOG_CHAT, "NET: launching co-op (stage %d, difficulty %d, %d players)", idx, g_NetCoopMenuDiff, g_NetNumClients);
		netCoopEnterStage((s32)g_SoloStages[idx].stagenum, g_NetCoopMenuDiff, g_NetNumClients);
	}
	return 0;
}

// Host setup: mission + difficulty + mutators + Start Hosting / Launch Mission.
static struct menuitem g_NetCoopHostMenuItems[] = {
	// Per-player customisation — enabled for everyone (host AND each client).
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Import Combat Sim Profile\n", 0, menuhandlerNetCoopImportProfile },
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"My Body Type", 0, menuhandlerNetCoopBody },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	// Host-only match settings — greyed out for clients (the handlers return
	// MENUOP_CHECKDISABLED when g_NetMode == NETMODE_CLIENT).
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Mission", 0, menuhandlerNetCoopStage },
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Difficulty", 0, menuhandlerNetCoopDifficulty },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Lives", 0, menuhandlerNetCoopLives },
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Lives Count", 0, menuhandlerNetCoopLivesCount },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Start Hosting\n", 0, menuhandlerNetCoopStartHosting },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Launch Mission\n", 0, menuhandlerNetCoopLaunch },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CLOSESDIALOG | MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Back\n", 0, NULL },
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetCoopHostMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Co-op Match Setup",
	g_NetCoopHostMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

// Co-Operative -> Online hub: Match Setup / Join / Server Browser, mirroring the
// Combat Sim network menu (g_NetMenuItems) but kept SEPARATE from it. Join /
// Browser reuse the mode-agnostic handlers (joining is identical; the host's
// SVC_STAGE_START NETSTAGEMODE_COOP is what selects co-op). Non-static dialog:
// referenced from the main-menu "Co-Operative -> Online" entry
// (src/game/mainmenu.c g_CoopModeMenuItems).
static struct menuitem g_NetCoopMenuItems[] = {
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_OPENSDIALOG | MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Match Setup\n", 0, (void *)&g_NetCoopHostMenuDialog },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Join Game\n", 0, menuhandlerJoinGame },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Server Browser\n", 0, menuhandlerServerBrowser },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CLOSESDIALOG | MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Back\n", 0, NULL },
	{ MENUITEMTYPE_END },
};

struct menudialogdef g_NetCoopMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Cooperative",
	g_NetCoopMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

struct menuitem g_NetMenuItems[] = {
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Host Game\n",
		0,
		menuhandlerHostGame,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Host Online Game\n",
		0,
		menuhandlerHostOnlineGame,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Join Game\n",
		0,
		menuhandlerJoinGame,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_LITERAL_TEXT,
		(uintptr_t)"Server Browser\n",
		0,
		menuhandlerServerBrowser,
	},
	{
		MENUITEMTYPE_SEPARATOR,
		0,
		0,
		0,
		0,
		NULL,
	},
	{
		MENUITEMTYPE_SELECTABLE,
		0,
		MENUITEMFLAG_SELECTABLE_CLOSESDIALOG,
		L_OPTIONS_213, // "Back"
		0,
		NULL,
	},
	{ MENUITEMTYPE_END },
};

struct menudialogdef g_NetMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Network Game",
	g_NetMenuItems,
	NULL,
	MENUDIALOGFLAG_MPLOCKABLE | MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

#endif // NETMENU_KAI_HOSTING

/**
 * fojo: the Online menu, reached from the main menu and from inside the
 * Combat Simulator and Team Missions menus (her 2026-12-01 ruling: both).
 * One menu for both modes: a server says which it is running, and the
 * browser shows it. Hosting is not here yet - it is the lobby window's.
 *
 * The two dialogs are the names kai's hooks in mainmenu.c use.
 */
/* sign in (net/netsignin.h) */

static s32 s_signinThenConnect = 0;

extern struct menudialogdef g_NetSigninDialog;

// 0 what to do, 1 the address, 2 "and enter", 3 the code, 4 time left / how it went
static const char *menutextSignin(struct menuitem *item)
{
	static char tmp[5][200];
	const struct netsignin *si = netSigninGet();
	const s32 line = item->param;
	char *out = tmp[line % 5];

	out[0] = '\0';
	switch (si->state) {
		case NETSIGNIN_STARTING:
			if (line == 0) snprintf(out, 200, "Asking for a code...\n");
			break;
		case NETSIGNIN_WAITING:
			if (line == 0) snprintf(out, 200, "On your phone or any browser, open\n");
			if (line == 1) snprintf(out, 200, "%s\n", si->url);
			if (line == 2) snprintf(out, 200, "and enter this code\n");
			if (line == 3) snprintf(out, 200, "%s\n", si->code);
			if (line == 4) {
				const s32 left = netSigninSecondsLeft();
				if (left >= 0) snprintf(out, 200, "The code is good for %d:%02d\n", left / 60, left % 60);
			}
			break;
		case NETSIGNIN_DONE:
			if (line == 0) snprintf(out, 200, "Signed in as %s\n", si->note[0] ? si->note : "?");
			break;
		case NETSIGNIN_FAILED:
			if (line == 0) snprintf(out, 200, "Could not sign in\n");
			if (line == 4) {
				// the reason can be a long line: break it where the dialog ends
				s32 col = 0, o = 0;
				for (const char *p = si->note; *p && o < 190; p++) {
					if (col >= 34 && *p == ' ') {
						out[o++] = '\n';
						col = 0;
						continue;
					}
					out[o++] = *p;
					col++;
				}
				out[o++] = '\n';
				out[o] = '\0';
			}
			break;
		default:
			break;
	}
	return out;
}

#define SIGNIN_QR_QUIET 4 // light modules round the symbol: a reader needs them
#define SIGNIN_QR_PX 2    // menu pixels per module: whole numbers only, so every module is the same size

/**
 * The QR code, drawn as filled rectangles - no texture, no filtering, pure
 * black on pure white, whole pixels per module, a four-module quiet zone
 * (the rules tools/qrtex measured for a symbol that has to scan off this
 * renderer). Drawn from the label's own corner; the blank labels after it
 * are the room it takes.
 */
static MenuItemHandlerResult menuhandlerSigninQr(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation != MENUOP_RENDER) {
		return 0;
	}
	Gfx *gdl = data->type19.gdl;
	struct menuitemrenderdata *rd = data->type19.renderdata2;
	const struct netsignin *si = netSigninGet();
	if (!rd || si->state != NETSIGNIN_WAITING || !si->qrsize) {
		return (intptr_t)gdl;
	}
	const s32 n = si->qrsize;
	const s32 side = (n + SIGNIN_QR_QUIET * 2) * SIGNIN_QR_PX;
	const s32 x0 = rd->x + (rd->width - side) / 2;
	const s32 y0 = rd->y + 2;

	gdl = textSetPrimColour(gdl, 0xffffffff);
	gDPFillRectangleScaled(gdl++, x0, y0, x0 + side, y0 + side);
	gdl = text0f153838(gdl);
	gdl = textSetPrimColour(gdl, 0x000000ff);
	for (s32 y = 0; y < n; y++) {
		const u8 *row = &si->qr[y * n];
		for (s32 x = 0; x < n;) {
			if (!row[x]) {
				x++;
				continue;
			}
			s32 run = 1; // one rectangle per run of dark modules
			while (x + run < n && row[x + run]) {
				run++;
			}
			const s32 px = x0 + (SIGNIN_QR_QUIET + x) * SIGNIN_QR_PX;
			const s32 py = y0 + (SIGNIN_QR_QUIET + y) * SIGNIN_QR_PX;
			gDPFillRectangleScaled(gdl++, px, py, px + run * SIGNIN_QR_PX, py + SIGNIN_QR_PX);
			x += run;
		}
	}
	gdl = text0f153838(gdl);
	return (intptr_t)gdl;
}

// room for the QR code under its label: collapses when there is none
static const char *menutextSigninQrRoom(struct menuitem *item)
{
	const struct netsignin *si = netSigninGet();
	return (si->state == NETSIGNIN_WAITING && si->qrsize) ? " \n" : "";
}

static void netSigninMenuLeave(void)
{
	netSigninCancel();
	s_signinThenConnect = 0;
	if (menuIsDialogOpen(&g_NetSigninDialog)) {
		menuPopDialog();
	}
}

static MenuItemHandlerResult menuhandlerSigninBrowser(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKHIDDEN) {
		return netSigninGet()->state != NETSIGNIN_WAITING;
	}
	if (operation == MENUOP_SET) {
		netSigninOpenBrowser();
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerSigninAgain(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKHIDDEN) {
		return netSigninGet()->state != NETSIGNIN_FAILED;
	}
	if (operation == MENUOP_SET) {
		netSigninStart();
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerSigninCancel(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		netSigninMenuLeave();
	}
	return 0;
}

static s32 netSigninDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	if (operation == MENUOP_TICK) {
		if (!menuIsDialogOpen(&g_NetSigninDialog)) {
			return 0;
		}
		if (inputKeyPressed(VK_ESCAPE)) {
			netSigninMenuLeave();
			return 0;
		}
		if (netSigninGet()->state == NETSIGNIN_DONE) {
			const s32 connect = s_signinThenConnect;
			s_signinThenConnect = 0;
			menuPopDialog();
			if (connect) {
				netBrowserBeginConnect(); // the join that was waiting on this
			}
		}
	}
	return 0;
}

#define SIGNINROOM \
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextSigninQrRoom, 0, NULL }

static struct menuitem g_NetSigninMenuItems[] = {
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT | MENUITEMFLAG_SELECTABLE_CENTRE, (uintptr_t)&menutextSignin, 0, NULL },
	{ MENUITEMTYPE_LABEL, 1, MENUITEMFLAG_SELECTABLE_CENTRE, (uintptr_t)&menutextSignin, 0, NULL },
	{ MENUITEMTYPE_LABEL, 2, MENUITEMFLAG_SMALLFONT | MENUITEMFLAG_SELECTABLE_CENTRE, (uintptr_t)&menutextSignin, 0, NULL },
	{ MENUITEMTYPE_LABEL, 3, MENUITEMFLAG_BIGFONT | MENUITEMFLAG_SELECTABLE_CENTRE, (uintptr_t)&menutextSignin, 0, NULL },
	{ MENUITEMTYPE_LABEL, 4, MENUITEMFLAG_SMALLFONT | MENUITEMFLAG_SELECTABLE_CENTRE, (uintptr_t)&menutextSignin, 0, NULL },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_LITERAL_TEXT | MENUITEMFLAG_SMALLFONT | MENUITEMFLAG_LIST_CUSTOMRENDER, (uintptr_t)" ", 0, menuhandlerSigninQr },
	SIGNINROOM, SIGNINROOM, SIGNINROOM, SIGNINROOM, SIGNINROOM, SIGNINROOM, SIGNINROOM, SIGNINROOM, SIGNINROOM, SIGNINROOM,
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT | MENUITEMFLAG_SELECTABLE_CENTRE, (uintptr_t)"Open a browser on this computer\n", 0, menuhandlerSigninBrowser },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT | MENUITEMFLAG_SELECTABLE_CENTRE, (uintptr_t)"Try again\n", 0, menuhandlerSigninAgain },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT | MENUITEMFLAG_SELECTABLE_CENTRE, (uintptr_t)"Cancel\n", 0, menuhandlerSigninCancel },
	{ MENUITEMTYPE_END },
};

#undef SIGNINROOM

struct menudialogdef g_NetSigninDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Sign In",
	g_NetSigninMenuItems,
	netSigninDialogHandler,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_IGNOREBACK | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

/** Start a sign-in and put its screen up. thenconnect: join g_NetJoinAddr once it is done. */
static void netSigninMenuOpen(s32 thenconnect)
{
	s_signinThenConnect = thenconnect;
	netSigninStart(); // a failure to start is a state too: the screen says why
	if (!menuIsDialogOpen(&g_NetSigninDialog)) {
		menuPushDialog(&g_NetSigninDialog);
	}
}

// fojo: Sign In is for someone who is not signed in. With a pass on this
// machine the menu says whose it is and offers the way out instead - it
// used to offer Sign In regardless, and read as "you have to, every time".
static s32 netMenuSignedIn(void)
{
	s32 in = 0;
	netVerifySignedInAs(&in);
	return in;
}

static MenuItemHandlerResult menuhandlerSignin(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKHIDDEN) {
		return netMenuSignedIn();
	}
	if (operation == MENUOP_SET) {
		netSigninMenuOpen(0);
	}
	return 0;
}

static const char *menutextSignedInAs(struct menuitem *item)
{
	static char tmp[120];
	s32 in = 0;
	const char *who = netVerifySignedInAs(&in);
	if (!in) {
		return "";
	}
	if (who[0]) {
		snprintf(tmp, sizeof(tmp), "Signed in as %s\n", who);
	} else {
		snprintf(tmp, sizeof(tmp), "Signed in\n");
	}
	return tmp;
}

static MenuItemHandlerResult menuhandlerSignOut(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKHIDDEN) {
		return !netMenuSignedIn();
	}
	if (operation == MENUOP_SET) {
		char why[NET_CHATLOG_LEN];
		const s32 out = netSigninSignOut(why, sizeof(why));
		// signed out is out of the server too: the seat was got with that
		// sign-in, and sitting on in it read as still being signed in
		if (out && g_NetMode == NETMODE_CLIENT) {
			sysLogPrintf(LOG_NOTE, "NET: signed out, leaving the server");
			netDisconnect();
		}
		if (out) {
			snprintf(g_NetLastDisconnect, sizeof(g_NetLastDisconnect), "Signed out");
		} else {
			snprintf(g_NetLastDisconnect, sizeof(g_NetLastDisconnect), "Couldn't sign out: %s", why);
		}
	}
	return 0;
}

/* ------------------------------------------------------------------------
 * The Team Missions lobby (fojo). What a joiner sees once the server has let
 * them in: the mission the host picked, who sits where and who is ready, the
 * ready-up, the last lines of chat, and the way out. It draws what
 * SVC_TEAM_LOBBY already carries (g_NetTeamLobby) - the same state the fojOS
 * lobby window shows - and changes nothing on the wire. A client's view only:
 * picking the stage, the difficulty and the roles is still the host's.
 * ---------------------------------------------------------------------- */

#define NETLOBBY_CHATLINES 4
#define NETLOBBY_CHATCOLS  46

// one line of a langGet or wire string: both carry '\n' the menus would break on
static void netLobbyOneLine(char *dst, u32 len, const char *src)
{
	u32 n = 0;
	for (; src && *src && *src != '\n' && n + 1 < len; src++) {
		dst[n++] = *src;
	}
	dst[n] = '\0';
}

static const char *menutextTeamLobbyMission(struct menuitem *item)
{
	static const char *const diffs[] = { "Agent", "Special Agent", "Perfect Agent", "Perfect Dark" };
	static char tmp[160];
	const struct netteamlobby *lb = &g_NetTeamLobby;
	if (!lb->valid) {
		return "Waiting for the server...\n";
	}
	if (lb->stageindex < 0 || lb->stageindex >= NUM_SOLOSTAGES) {
		return "No mission picked yet\n";
	}
	char a[48], b[48];
	netLobbyOneLine(a, sizeof(a), langGet(g_SoloStages[lb->stageindex].name1));
	netLobbyOneLine(b, sizeof(b), langGet(g_SoloStages[lb->stageindex].name2));
	// name2 brings its own dash ("- Defection")
	snprintf(tmp, sizeof(tmp), "%s%s%s  (%s)\n", a, b[0] ? " " : "", b, diffs[lb->difficulty & 3]);
	return tmp;
}

// seat n: who sits there, as what, and whether they are ready. A seat with a
// role and nobody in it is open; a seat with no role is not shown.
static const char *menutextTeamLobbySeat(struct menuitem *item)
{
	static const char *const roles[] = { "", "co-op", "counter-op", "operative", "buddy" };
	static char tmp[MAX_PLAYERS][96];
	const struct netteamlobby *lb = &g_NetTeamLobby;
	const s32 seat = item->param;
	if (!lb->valid || seat < 0 || seat >= MAX_PLAYERS) {
		return "";
	}
	const u8 role = lb->roles[seat];
	const char *rolename = role < ARRAYCOUNT(roles) ? roles[role] : "";
	for (s32 i = 0; i < lb->numclients && i < NET_MAX_CLIENTS; i++) {
		const struct netteamlobbyclient *c = &lb->clients[i];
		if (c->seat != seat) {
			continue;
		}
		char name[NET_MAX_NAME + 1];
		netLobbyOneLine(name, sizeof(name), c->name);
		const s32 me = g_NetLocalClient && c->id == g_NetLocalClient->id;
		snprintf(tmp[seat], sizeof(tmp[seat]), "%d  %s%s%s  %s  %s\n", seat + 1, name,
				me ? " (you)" : c->id == 0 ? " (host)" : "", c->captain ? " (captain)" : "", rolename,
				c->id == 0 ? "" : c->ready ? "READY" : "not ready");
		return tmp[seat];
	}
	if (!rolename[0]) {
		return "";
	}
	snprintf(tmp[seat], sizeof(tmp[seat]), "%d  open  %s\n", seat + 1, rolename);
	return tmp[seat];
}

// the Perfect Buddies the start seats after the people (proto 102), or
// nothing when there are none
static const char *menutextTeamLobbyBuddies(struct menuitem *item)
{
	static char tmp[40];
	const struct netteamlobby *lb = &g_NetTeamLobby;

	if (!lb->valid || lb->mode == NETLOBBY_ARENA || lb->numbuddies == 0) {
		return "";
	}
	snprintf(tmp, sizeof(tmp), "+ %d Perfect %s\n", lb->numbuddies, lb->numbuddies == 1 ? "Buddy" : "Buddies");
	return tmp;
}

static const char *menutextTeamLobbyStatus(struct menuitem *item)
{
	if (!g_NetTeamLobby.valid) {
		return "";
	}
	return netTeamLocalReady() ? "Waiting for the others.\n" : "The mission starts when everyone is ready.\n";
}

// the last NETLOBBY_CHATLINES lines of chat, oldest first; item->param is the row
static const char *menutextTeamLobbyChat(struct menuitem *item)
{
	static char tmp[NETLOBBY_CHATLINES][NETLOBBY_CHATCOLS + 8];
	const s32 row = item->param;
	const s32 count = netChatLogCount();
	const s32 shown = count < NETLOBBY_CHATLINES ? count : NETLOBBY_CHATLINES;
	if (row < 0 || row >= shown) {
		return "";
	}
	const char *line = netChatLogGet(count - shown + row);
	char one[NET_CHATLOG_LEN];
	netLobbyOneLine(one, sizeof(one), line);
	if (strlen(one) > NETLOBBY_CHATCOLS) {
		strcpy(one + NETLOBBY_CHATCOLS - 3, "...");
	}
	snprintf(tmp[row], sizeof(tmp[row]), "%s\n", one);
	return tmp[row];
}

static const char *menutextTeamLobbyReady(struct menuitem *item)
{
	return netTeamLocalReady() ? "Not ready\n" : "Ready\n";
}

static MenuItemHandlerResult menuhandlerTeamLobbyReady(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKDISABLED) {
		return !g_NetTeamLobby.valid;
	}
	if (operation == MENUOP_SET) {
		netTeamSetReady(!netTeamLocalReady());
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerTeamLobbyLeave(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET && menuIsDialogOpen(&g_NetTeamLobbyDialog)) {
		netDisconnect();
		menuPopDialog();
	}
	return 0;
}

// the session can end under the dialog (kicked, the server went away): the
// Online menu beneath says why
static s32 netTeamLobbyDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	if (operation == MENUOP_TICK && g_NetMode == NETMODE_NONE && menuIsDialogOpen(&g_NetTeamLobbyDialog)) {
		menuPopDialog();
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerLobbyCaptain(s32 operation, struct menuitem *item, union handlerdata *data); // below

#define LOBBYSEAT(n) { MENUITEMTYPE_LABEL, (n), MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextTeamLobbySeat, 0, NULL }
#define LOBBYCHAT(n) { MENUITEMTYPE_LABEL, (n), MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextTeamLobbyChat, 0, NULL }

static struct menuitem g_NetTeamLobbyMenuItems[] = {
	{ MENUITEMTYPE_LABEL, 0, 0, (uintptr_t)&menutextTeamLobbyMission, 0, NULL },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	LOBBYSEAT(0),
	LOBBYSEAT(1),
	LOBBYSEAT(2),
	LOBBYSEAT(3),
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextTeamLobbyBuddies, 0, NULL },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, 0, (uintptr_t)&menutextTeamLobbyReady, 0, menuhandlerTeamLobbyReady },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextTeamLobbyStatus, 0, NULL },
	// a captain's controls (proto 97): hidden from everyone else
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Captain...\n", 0, menuhandlerLobbyCaptain },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	LOBBYCHAT(0),
	LOBBYCHAT(1),
	LOBBYCHAT(2),
	LOBBYCHAT(3),
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Leave the server\n", 0, menuhandlerTeamLobbyLeave },
	// not "Back": beside "Leave the server" the two read as one thing
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CLOSESDIALOG | MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Close this, stay in the lobby\n", 0, NULL },
	{ MENUITEMTYPE_END },
};

#undef LOBBYSEAT
#undef LOBBYCHAT

struct menudialogdef g_NetTeamLobbyDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Lobby",
	g_NetTeamLobbyMenuItems,
	netTeamLobbyDialogHandler,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

/* ------------------------------------------------------------------------
 * A captain's controls, and the Combat Simulator lobby (proto 97).
 *
 * SVC_TEAM_LOBBY says who is a captain and what Captain.Allow gives one on
 * this host (NETRIGHT_*). An item here is drawn only for a bit that is set,
 * and choosing it sends the console line a captain could have typed
 * (netLobbyCmdf): the host judges it and answers in the chat lines. The
 * person at a listen host holds every bit.
 * ---------------------------------------------------------------------- */

static s32 netCapHas(u8 bit)
{
	return (netLobbyLocalRights() & bit) != 0;
}

static s32 netCapArena(void)
{
	return g_NetTeamLobby.mode == NETLOBBY_ARENA;
}

// the k-th stage the host's save opens, as a g_SoloStages row; -1 past the end
static s32 netCapStageRow(s32 k)
{
	for (s32 i = 0; i < NUM_SOLOSTAGES && i < 32; i++) {
		if ((g_NetTeamLobby.unlocked & (1u << i)) && k-- == 0) {
			return i;
		}
	}
	return -1;
}

static MenuItemHandlerResult menuhandlerCapStage(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static char name[64];
	s32 row;

	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		return netCapArena() || !netCapHas(NETRIGHT_STAGE);
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = 0;
		while (netCapStageRow(data->dropdown.value) >= 0) {
			data->dropdown.value++;
		}
		break;
	case MENUOP_GETOPTIONTEXT:
		row = netCapStageRow(data->dropdown.value);
		netLobbyOneLine(name, sizeof(name), row >= 0 ? langGet(g_SoloStages[row].name3) : "");
		return (intptr_t)name;
	case MENUOP_SET:
		row = netCapStageRow(data->dropdown.value);
		if (row >= 0) {
			netLobbyCmdf("stage %d", row);
		}
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = 0;
		for (s32 k = 0; (row = netCapStageRow(k)) >= 0; k++) {
			if (row == g_NetTeamLobby.stageindex) {
				data->dropdown.value = k;
			}
		}
		break;
	}
	return 0;
}

// three, not four: a team mission always plays in pd mode (netTeamEnterStage),
// so the Enemy Health/Damage/Accuracy sliders below are already what Perfect
// Dark adds over Perfect Agent. A lobby left on Perfect Dark (pd.ini, `diff 3`)
// shows as Perfect Agent here.
static MenuItemHandlerResult menuhandlerCapDifficulty(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = { "Agent", "Special Agent", "Perfect Agent" };

	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		return netCapArena() || !netCapHas(NETRIGHT_DIFF);
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = ARRAYCOUNT(opts);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value < ARRAYCOUNT(opts) ? data->dropdown.value : DIFF_PA];
	case MENUOP_SET:
		netLobbyCmdf("diff %d", (s32)data->dropdown.value);
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = g_NetTeamLobby.difficulty < DIFF_PA ? g_NetTeamLobby.difficulty : DIFF_PA;
		break;
	}
	return 0;
}

// a seat's role (item->param3 is the seat). The whole list goes back, as
// the `roles` verb takes it; the host keeps it to one operative.
static MenuItemHandlerResult menuhandlerCapRole(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = { "operative", "co-op", "counter-op", "nobody" };
	static const u8 roles[] = { PLAYERROLE_BOND, PLAYERROLE_COOP, PLAYERROLE_ANTI, PLAYERROLE_NONE };
	const s32 seat = item->param3;

	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		return netCapArena() || !netCapHas(NETRIGHT_ROLES) || seat >= MAX_PLAYERS;
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = ARRAYCOUNT(opts);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value & 3];
	case MENUOP_SET: {
		u8 want[MAX_PLAYERS];
		char line[2 * MAX_PLAYERS + 2];
		memcpy(want, g_NetTeamLobby.roles, sizeof(want));
		const u8 role = roles[data->dropdown.value & 3];
		if (role == PLAYERROLE_BOND) {
			// the operative moves: its old seat turns co-op
			for (s32 i = 0; i < MAX_PLAYERS; i++) {
				if (want[i] == PLAYERROLE_BOND) {
					want[i] = PLAYERROLE_COOP;
				}
			}
		}
		want[seat] = role;
		netLobbyRolesLine(want, line, sizeof(line));
		netLobbyCmdf("roles %s", line);
		break;
	}
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = 3;
		for (s32 k = 0; k < 3; k++) {
			if (roles[k] == g_NetTeamLobby.roles[seat]) {
				data->dropdown.value = k;
			}
		}
		break;
	}
	return 0;
}

// how many Perfect Buddies the start seats after the people (proto 102). A
// `roles` right, as the host has it for the `buddies` verb.
static MenuItemHandlerResult menuhandlerCapBuddies(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = { "None", "1", "2", "3", "4", "5" };

	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		return netCapArena() || !netCapHas(NETRIGHT_ROLES);
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = MAX_SEATS < (s32)ARRAYCOUNT(opts) ? MAX_SEATS : ARRAYCOUNT(opts);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)(data->dropdown.value < ARRAYCOUNT(opts) ? opts[data->dropdown.value] : "");
	case MENUOP_SET:
		netLobbyCmdf("buddies %d", (s32)data->dropdown.value);
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = g_NetTeamLobby.numbuddies;
		break;
	}
	return 0;
}

// who buddy n is (item->param3, from 0): Random, or an operative from the
// mods' roster. Hidden past the lobby's count and when there is no roster.
static MenuItemHandlerResult menuhandlerCapBuddyOp(s32 operation, struct menuitem *item, union handlerdata *data)
{
	const s32 index = item->param3;
	const s32 count = modOperativeCount();

	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		return netCapArena() || !netCapHas(NETRIGHT_ROLES) || count <= 0
			|| index >= g_NetTeamLobby.numbuddies || index >= (s32)ARRAYCOUNT(g_NetTeamLobby.buddyops);
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = count + 1;
		break;
	case MENUOP_GETOPTIONTEXT: {
		if (data->dropdown.value == 0) {
			return (intptr_t)"Random";
		}
		const struct modoperative *op = modOperativeAt((s32)data->dropdown.value - 1);
		return (intptr_t)(op ? op->name : "");
	}
	case MENUOP_SET: {
		const struct modoperative *op = data->dropdown.value ? modOperativeAt((s32)data->dropdown.value - 1) : NULL;
		netLobbyCmdf("buddies pick %d %s", index + 1, op ? op->name : "random");
		break;
	}
	case MENUOP_GETSELECTEDINDEX: {
		const s32 op = index < (s32)ARRAYCOUNT(g_NetTeamLobby.buddyops)
			? modOperativeIndexForHash(g_NetTeamLobby.buddyops[index]) : -1;
		data->dropdown.value = op >= 0 ? op + 1 : 0;
		break;
	}
	}
	return 0;
}

// the three pd mode knobs (item->param3: 0 health, 1 damage, 2 accuracy). A
// slider says SET on every step, so the line goes out from the dialog's tick
// once the slider has rested half a second.
static const char *const s_capOptNames[] = { "enemyhealth", "enemydamage", "enemyaccuracy" };
static s32 s_capOptPending[3] = { -1, -1, -1 };
static u32 s_capOptAt[3];

static MenuItemHandlerResult menuhandlerCapOption(s32 operation, struct menuitem *item, union handlerdata *data)
{
	const s32 which = item->param3 < 3 ? item->param3 : 0;

	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		return netCapArena() || !netCapHas(NETRIGHT_OPTIONS);
	case MENUOP_GETSLIDER:
		data->slider.value = s_capOptPending[which] >= 0 ? s_capOptPending[which] : g_NetTeamLobby.options[which];
		break;
	case MENUOP_SET:
		s_capOptPending[which] = data->slider.value & 0xff;
		s_capOptAt[which] = g_NetTick + 30u;
		break;
	case MENUOP_GETSLIDERLABEL:
		sprintf(data->slider.label, "%d\n", (s32)data->slider.value);
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerCapMatch(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static char name[NETLOBBY_MATCHNAME + 2];

	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		return !netCapArena() || !netCapHas(NETRIGHT_MATCH) || !g_NetTeamLobby.nummatches;
	case MENUOP_GETOPTIONCOUNT:
		// a captain's setup is no playlist row: it gets one of its own, last
		data->dropdown.value = g_NetTeamLobby.nummatches + (g_NetTeamLobby.next < 0 ? 1 : 0);
		break;
	case MENUOP_GETOPTIONTEXT:
		if (data->dropdown.value >= g_NetTeamLobby.nummatches) {
			return (intptr_t)"Captain's setup";
		}
		netLobbyOneLine(name, sizeof(name), data->dropdown.value < NETLOBBY_MATCHES ? g_NetTeamLobby.matches[data->dropdown.value] : "");
		return (intptr_t)name;
	case MENUOP_SET:
		if (data->dropdown.value < g_NetTeamLobby.nummatches) {
			netLobbyCmdf("match %d", (s32)data->dropdown.value);
		}
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = g_NetTeamLobby.next >= 0 ? g_NetTeamLobby.next : g_NetTeamLobby.nummatches;
		break;
	}
	return 0;
}

static s32 netCapSetupShown(void);

static MenuItemHandlerResult menuhandlerCapSims(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static char tmp[8];

	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		// the Simulants screen does this, and more, for a captain with `match`
		return !netCapArena() || !netCapHas(NETRIGHT_SIMS) || netCapSetupShown();
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = NET_MAX_BOTS + 1;
		break;
	case MENUOP_GETOPTIONTEXT:
		snprintf(tmp, sizeof(tmp), "%d", (s32)data->dropdown.value);
		return (intptr_t)tmp;
	case MENUOP_SET:
		netLobbyCmdf("sims %d", (s32)data->dropdown.value);
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = g_NetTeamLobby.numsims <= NET_MAX_BOTS ? g_NetTeamLobby.numsims : 0;
		break;
	}
	return 0;
}

static const char *const s_capSimDiffs[] = { "Meat", "Easy", "Normal", "Hard", "Perfect", "Dark" };

static MenuItemHandlerResult menuhandlerCapSimDiff(s32 operation, struct menuitem *item, union handlerdata *data)
{
	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		return !netCapArena() || !netCapHas(NETRIGHT_SIMS) || netCapSetupShown();
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = ARRAYCOUNT(s_capSimDiffs);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)s_capSimDiffs[data->dropdown.value < ARRAYCOUNT(s_capSimDiffs) ? data->dropdown.value : 0];
	case MENUOP_SET:
		netLobbyCmdf("sims %d %d", (s32)g_NetTeamLobby.numsims, (s32)data->dropdown.value);
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = g_NetTeamLobby.simdiff < ARRAYCOUNT(s_capSimDiffs) ? g_NetTeamLobby.simdiff : BOTDIFF_NORMAL;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerCapStart(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKHIDDEN) {
		return !netCapHas(NETRIGHT_START);
	}
	if (operation == MENUOP_SET) {
		netLobbyCmdf("start");
	}
	return 0;
}

// who a captain could kick, row by row: everyone but the host's seat and
// this machine's own player. The host still refuses a standing captain.
static const struct netteamlobbyclient *netCapKickRow(s32 k)
{
	const struct netteamlobby *lb = &g_NetTeamLobby;

	for (s32 i = 0; i < lb->numclients; i++) {
		const struct netteamlobbyclient *c = &lb->clients[i];
		if (c->id == 0 || (g_NetLocalClient && c->id == g_NetLocalClient->id)) {
			continue;
		}
		if (k-- == 0) {
			return c;
		}
	}
	return NULL;
}

static const char *menutextCapKickRow(struct menuitem *item)
{
	static char tmp[NET_MAX_CLIENTS][NET_MAX_NAME + 24];
	const struct netteamlobbyclient *c = netCapKickRow(item->param);
	char name[NET_MAX_NAME + 1];

	if (!c || item->param >= NET_MAX_CLIENTS) {
		return "";
	}
	netLobbyOneLine(name, sizeof(name), c->name);
	snprintf(tmp[item->param], sizeof(tmp[0]), "Kick %s%s\n", name, c->captain == NETCAPTAIN_STANDING ? " (captain)" : "");
	return tmp[item->param];
}

static MenuItemHandlerResult menuhandlerCapKickRow(s32 operation, struct menuitem *item, union handlerdata *data)
{
	const struct netteamlobbyclient *c = netCapKickRow(item->param);

	if (operation == MENUOP_CHECKHIDDEN) {
		return c == NULL;
	}
	if (operation == MENUOP_SET && c) {
		netLobbyCmdf("kick %u", (u32)c->id);
		menuPopDialog();
	}
	return 0;
}

static const char *menutextCapKickNobody(struct menuitem *item)
{
	return netCapKickRow(0) ? "" : "Nobody else is here.\n";
}

#define KICKROW(n) { MENUITEMTYPE_SELECTABLE, (n), 0, (uintptr_t)&menutextCapKickRow, 0, menuhandlerCapKickRow }

static struct menuitem g_NetCaptainKickMenuItems[] = {
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextCapKickNobody, 0, NULL },
	KICKROW(0),
	KICKROW(1),
	KICKROW(2),
	KICKROW(3),
	KICKROW(4),
	KICKROW(5),
	KICKROW(6),
	KICKROW(7),
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CLOSESDIALOG, L_OPTIONS_213, 0, NULL }, // "Back"
	{ MENUITEMTYPE_END },
};

#undef KICKROW

static struct menudialogdef g_NetCaptainKickDialog = {
	MENUDIALOGTYPE_DANGER,
	(uintptr_t)"Kick a player",
	g_NetCaptainKickMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

/* a captain's match setup: the offline Game Setup rows, in the Captain menu
 * itself, opened over the hub's world - a fresh CITRAINING, which is the
 * world they were made for. A `match` right in a Combat Simulator lobby.
 * Every change goes to the host as soon as the Captain menu is on top again
 * (CLC_ADMIN_SETUP, netArenaTakeSetup), so what the rows show is what the
 * next match is. While the menu is open the people's own rows are left off
 * the Teams screen: their teams are the host's, and the setup doesn't carry
 * them. */

extern s32 g_MpArenaListAll; // setup.c: the arena list shows every arena

static struct menudialogdef g_NetCaptainDialog;

static s32 s_capSetupOn = 0;
static u32 s_capSetupHumans = 0;
static u8 s_capSetupSent[1024]; // the setup as the host last had it from us or we had it from the host
static u32 s_capSetupSentLen = 0;

// a listen host edits its own g_MpSetup, the one its lobby plays: what it
// last applied, to put back when netArenaHostSetup refuses a change
static struct mpsetup s_capHostSetup;
static struct mpbotconfig s_capHostBots[MAX_BOTS];
static u8 s_capHostBotCount;

// what the host's lobby says the next match is, to see it change
struct capseen {
	u8 valid, stagenum, scenario, scorelimit, timelimit, numsims, simdiff;
	u16 teamscorelimit;
	s16 next;
	u64 options;
};
static struct capseen s_capSeen;

// after a send the host's two lobby messages catch up one at a time (the
// team lobby at once, the setup on the next heartbeat): until both show it,
// or three heartbeats pass, a change in them is ours on its way, not news
static u32 s_capSetupHoldUntil = 0;

// a listen host's g_MpSetup is the match being played once one starts, so
// its rows are the lobby's only
static s32 netCapSetupHost(void)
{
	return g_NetMode == NETMODE_SERVER && !g_NetDedicatedMode && g_StageNum == STAGE_CITRAINING;
}

static s32 netCapSetupShown(void)
{
	return (g_NetMode == NETMODE_CLIENT || netCapSetupHost()) && netCapArena() && netCapHas(NETRIGHT_MATCH);
}

static void netCapHostKeep(void)
{
	s_capHostSetup = g_MpSetup;
	memcpy(s_capHostBots, g_BotConfigsArray, sizeof(s_capHostBots));
	s_capHostBotCount = g_BotCount;
}

static void netCapSeenNow(struct capseen *out)
{
	const struct netlobbystate *ls = &g_NetLobbyState;

	memset(out, 0, sizeof(*out));
	out->valid = ls->valid;
	out->stagenum = ls->stagenum;
	out->scenario = ls->scenario;
	out->scorelimit = ls->scorelimit;
	out->timelimit = ls->timelimit;
	out->teamscorelimit = ls->teamscorelimit;
	out->options = ls->options;
	out->next = g_NetTeamLobby.next;
	out->numsims = g_NetTeamLobby.numsims;
	out->simdiff = g_NetTeamLobby.simdiff;
}

// the sims the setup has: the Simulants screen sets and clears their slots,
// and leaves g_BotCount alone (botmgr counts that when a stage loads)
static s32 netCapSimCount(void)
{
	s32 n = 0;

	for (s32 i = 0; i < NET_MAX_BOTS; i++) {
		if (g_MpSetup.chrslots & MPCHRSLOT(i + MAX_PLAYERS)) {
			n++;
		}
	}
	return n;
}

// CLC_ADMIN_SETUP as a captain sends it: the sim count from the slots. The
// hub's g_BotCount stays what it is, since its loops walk the hub's sims.
static u32 netCapSetupWrite(struct netbuf *dst)
{
	const u8 had = g_BotCount;
	u32 err;

	if (g_NetMode == NETMODE_CLIENT) {
		g_BotCount = (u8)netCapSimCount();
	}
	err = netmsgClcAdminSetupWrite(dst);
	g_BotCount = had;
	return err;
}

// the setup's bytes as CLC_ADMIN_SETUP carries them
static u32 netCapSetupBytes(u8 *buf, u32 size)
{
	struct netbuf nb;

	nb.data = buf;
	nb.size = size;
	nb.rp = 0;
	netbufStartWrite(&nb);
	if (netCapSetupWrite(&nb)) {
		return 0;
	}
	return nb.wp;
}

static void netCapSetupMarkSent(void)
{
	s_capSetupSentLen = netCapSetupBytes(s_capSetupSent, sizeof(s_capSetupSent));
}

// what the host has applied, as far as its lobby says: the arena, scenario,
// options, limits and the sims (kept as they are here when the count agrees,
// so their heads and names survive). Weapons stay this machine's, which the
// lobby doesn't carry.
static void netCapSetupSeed(void)
{
	const struct netlobbystate *ls = &g_NetLobbyState;
	const s32 numsims = g_NetTeamLobby.numsims <= NET_MAX_BOTS ? g_NetTeamLobby.numsims : NET_MAX_BOTS;

	if (!ls->valid) {
		return;
	}
	g_MpSetup.stagenum = ls->stagenum;
	if (ls->scenario < MPSCENARIO_COUNT) {
		g_MpSetup.scenario = ls->scenario;
	}
	g_MpSetup.options = (g_MpSetup.options & MPOPTION_HOSTSPECTATOR) | (ls->options & ~(u64)MPOPTION_HOSTSPECTATOR);
	g_MpSetup.scorelimit = ls->scorelimit;
	g_MpSetup.timelimit = ls->timelimit;
	g_MpSetup.teamscorelimit = ls->teamscorelimit;

	if (netCapSimCount() != numsims) {
		const u8 diff = g_NetTeamLobby.simdiff <= BOTDIFF_DARK ? g_NetTeamLobby.simdiff : BOTDIFF_NORMAL;

		for (s32 i = 0; i < NET_MAX_BOTS; i++) {
			g_MpSetup.chrslots &= ~(u32)MPCHRSLOT(i + MAX_PLAYERS);
			g_BotConfigsArray[i].base.name[0] = '\0';
		}
		for (s32 i = 0; i < numsims; i++) {
			mpCreateBotFromProfile(i, diff); // the stock profile, as the host makes them (netArenaCustomSims)
		}
		for (s32 i = 0; i < numsims && i < ls->num_bots; i++) {
			struct mpbotconfig *bot = &g_BotConfigsArray[i];

			bot->base.team = ls->bots[i].team;
			if (ls->bots[i].difficulty <= BOTDIFF_DARK) {
				bot->difficulty = ls->bots[i].difficulty;
			}
			if (ls->bots[i].name[0]) {
				snprintf(bot->base.name, sizeof(bot->base.name), "%s", ls->bots[i].name);
			}
		}
	}
}

static void netCapSetupSend(void)
{
	char line[NET_CHATLOG_LEN];

	if (g_NetMode == NETMODE_SERVER) {
		// the listen host's own: nothing to send, the lobby takes g_MpSetup
		char why[96] = "";

		g_MpSetup.chrslots |= s_capSetupHumans;
		const s32 res = netArenaHostSetup(why, sizeof(why));
		g_MpSetup.chrslots &= ~(u32)MPCHRSLOTS_PLAYERS_MASK;
		if (res) {
			netCapHostKeep();
		} else {
			g_MpSetup = s_capHostSetup;
			memcpy(g_BotConfigsArray, s_capHostBots, sizeof(s_capHostBots));
			g_BotCount = s_capHostBotCount;
			snprintf(line, sizeof(line), "match setup not used: %s", why);
			netChatLogPush(line);
		}
		netCapSetupMarkSent();
		return;
	}
	if (!g_NetLocalClient || g_NetLocalClient->state < CLSTATE_LOBBY) {
		netChatLogPush("match setup not sent: not connected to a server");
		return;
	}
	netbufStartWrite(&g_NetMsgRel);
	netCapSetupWrite(&g_NetMsgRel);
	netSend(g_NetLocalClient, &g_NetMsgRel, true, NETCHAN_CONTROL);
	netCapSetupMarkSent();
	s_capSetupHoldUntil = g_NetTick + NET_HEARTBEAT_INTERVAL * 3u;
	snprintf(line, sizeof(line), "next match set: %s", netArenaStageName(g_MpSetup.stagenum));
	netChatLogPush(line);
}

static void netCapSetupBegin(void)
{
	g_MpArenaListAll = 1;
	s_capSetupHumans = (u32)(g_MpSetup.chrslots & MPCHRSLOTS_PLAYERS_MASK);
	g_MpSetup.chrslots &= ~(u32)MPCHRSLOTS_PLAYERS_MASK;
	if (g_NetMode == NETMODE_SERVER) {
		netCapHostKeep(); // already the lobby's setup: nothing to seed
	} else {
		netCapSetupSeed();
	}
	netCapSeenNow(&s_capSeen);
	netCapSetupMarkSent();
	s_capSetupHoldUntil = 0;
	s_capSetupOn = 1;
}

static void netCapSetupEnd(s32 send)
{
	u8 now[sizeof(s_capSetupSent)];
	u32 len;

	if (!s_capSetupOn) {
		return;
	}
	len = netCapSetupBytes(now, sizeof(now));
	if (send && len && (len != s_capSetupSentLen || memcmp(now, s_capSetupSent, len) != 0)) {
		netCapSetupSend();
	}
	g_MpArenaListAll = 0;
	g_MpSetup.chrslots |= s_capSetupHumans;
	s_capSetupOn = 0;
}

// once a frame while the Captain menu is open. Only while it is the dialog on
// top: a screen opened from it is still being changed.
static void netCapSetupTick(void)
{
	struct menudialog *cur = g_Menus[g_MpPlayerNum].curdialog;
	struct capseen seen;
	u8 now[sizeof(s_capSetupSent)];
	u32 len;

	if (!netCapSetupShown()) {
		netCapSetupEnd(0);
		return;
	}
	if (!cur || cur->definition != &g_NetCaptainDialog) {
		return;
	}
	if (!s_capSetupOn) {
		netCapSetupBegin();
		return;
	}
	len = netCapSetupBytes(now, sizeof(now));
	if (len && (len != s_capSetupSentLen || memcmp(now, s_capSetupSent, len) != 0)) {
		netCapSetupSend();
		return;
	}
	netCapSeenNow(&seen);
	if (s_capSetupHoldUntil && g_NetMode == NETMODE_CLIENT) {
		const s32 caught = seen.valid && seen.next < 0 && seen.stagenum == g_MpSetup.stagenum
				&& seen.scenario == g_MpSetup.scenario && seen.numsims == netCapSimCount();

		if (!caught && (s32)(g_NetTick - s_capSetupHoldUntil) < 0) {
			return;
		}
		s_capSetupHoldUntil = 0;
	}
	if (memcmp(&seen, &s_capSeen, sizeof(seen)) != 0) {
		// the host moved on (a playlist row, the end of a match, another
		// captain): show what it has now
		s_capSeen = seen;
		if (g_NetMode == NETMODE_SERVER) {
			netCapHostKeep();
		} else {
			netCapSetupSeed();
		}
		netCapSetupMarkSent();
	}
}

static MenuItemHandlerResult menuhandlerCapSetupRow(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static struct menudialogdef *const screens[] = {
		&g_MpScenarioMenuDialog,
		NULL, // Options: the scenario's own
		&g_MpArenaMenuDialog,
		&g_MpWeaponsMenuDialog,
		&g_MpLimitsMenuDialog,
		&g_MpSimulantsMenuDialog,
		&g_MpTeamsMenuDialog,
	};

	if (operation == MENUOP_CHECKHIDDEN) {
		return !netCapSetupShown();
	}
	if (operation == MENUOP_SET && item->param < ARRAYCOUNT(screens)) {
		if (screens[item->param]) {
			menuPushDialog(screens[item->param]);
		} else {
			menuhandlerMpOpenOptions(operation, item, data);
		}
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerCapKick(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKHIDDEN) {
		return !netCapHas(NETRIGHT_KICK);
	}
	if (operation == MENUOP_SET) {
		menuPushDialog(&g_NetCaptainKickDialog);
	}
	return 0;
}

static const char *menutextCapWho(struct menuitem *item)
{
	if (g_NetMode == NETMODE_SERVER) {
		return "You are the host.\n";
	}
	switch (netLobbyLocalCaptain()) {
	case NETCAPTAIN_STANDING: return "You are a standing captain here.\n";
	case NETCAPTAIN_ELECTED: return "The crew made you captain.\n";
	}
	return "You are not a captain here.\n";
}

// the session can end under it, and a captain can stop being one (displaced,
// vetoed): then there is nothing here to show. Also where a rested slider's
// line goes out.
static s32 netCaptainDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	if (operation == MENUOP_OPEN && s_capSetupOn) {
		// a match started under the last one, which closes no dialog: the
		// stage start set the slots, so drop what was kept, not put it back
		g_MpArenaListAll = 0;
		s_capSetupOn = 0;
		return 0;
	}
	if (operation == MENUOP_CLOSE) {
		netCapSetupEnd(netCapSetupShown());
		return 0;
	}
	if (operation != MENUOP_TICK) {
		return 0;
	}
	netCapSetupTick();
	for (s32 i = 0; i < 3; i++) {
		if (s_capOptPending[i] >= 0 && (s32)(g_NetTick - s_capOptAt[i]) >= 0) {
			if (s_capOptPending[i] != g_NetTeamLobby.options[i]) {
				netLobbyCmdf("options %s %d", s_capOptNames[i], s_capOptPending[i]);
			}
			s_capOptPending[i] = -1;
		}
	}
	if ((g_NetMode == NETMODE_NONE || !netLobbyLocalRights()) && menuIsDialogOpen(dialogdef)) {
		menuPopDialog();
	}
	return 0;
}

/* the mission loadout: a row per item the picked mission deals, each a
 * dropdown of the seats on the operative's side. A `roles` right. */

static char s_capLoadoutNames[NETLOBBY_ITEMS][40];

static void netCapLoadoutNames(void)
{
	const struct netteamlobby *lb = &g_NetTeamLobby;

	for (s32 i = 0; i < NETLOBBY_ITEMS; i++) {
		s_capLoadoutNames[i][0] = '\0';
		if (i < lb->numitems) {
			netTeamLoadoutName(lb->items[i], s_capLoadoutNames[i], sizeof(s_capLoadoutNames[i]));
		}
	}
}

// the k-th seat that can hold an item as the lobby's roles stand, or -1
static s32 netCapLoadoutSeatAt(s32 k)
{
	for (s32 seat = 0; seat < MAX_PLAYERS; seat++) {
		const u8 role = g_NetTeamLobby.roles[seat];
		if ((role == PLAYERROLE_BOND || role == PLAYERROLE_COOP) && k-- == 0) {
			return seat;
		}
	}
	return -1;
}

static const char *netCapLoadoutSeatText(s32 seat)
{
	static char tmp[NET_MAX_NAME + 24];
	const struct netteamlobby *lb = &g_NetTeamLobby;
	const char *who = "nobody yet";

	if (seat < 0) {
		return "";
	}
	for (s32 i = 0; i < lb->numclients; i++) {
		if (lb->clients[i].seat == seat) {
			who = lb->clients[i].name;
		}
	}
	snprintf(tmp, sizeof(tmp), "Seat %d: %s%s", seat + 1, who, lb->roles[seat] == PLAYERROLE_BOND ? " (op)" : "");
	return tmp;
}

static MenuItemHandlerResult menuhandlerCapLoadoutRow(s32 operation, struct menuitem *item, union handlerdata *data)
{
	const struct netteamlobby *lb = &g_NetTeamLobby;
	const s32 index = item->param3;

	switch (operation) {
	case MENUOP_CHECKHIDDEN:
		return index >= lb->numitems;
	case MENUOP_GETOPTIONCOUNT: {
		s32 count = 0;
		while (netCapLoadoutSeatAt(count) >= 0) {
			count++;
		}
		data->dropdown.value = count;
		break;
	}
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)netCapLoadoutSeatText(netCapLoadoutSeatAt(data->dropdown.value));
	case MENUOP_SET: {
		const s32 seat = netCapLoadoutSeatAt(data->dropdown.value);
		if (index < lb->numitems && seat >= 0) {
			if (lb->roles[seat] == PLAYERROLE_BOND) {
				netLobbyCmdf("loadout %d op", (s32)lb->items[index]);
			} else {
				netLobbyCmdf("loadout %d %d", (s32)lb->items[index], seat + 1);
			}
		}
		break;
	}
	case MENUOP_GETSELECTEDINDEX: {
		const s32 holder = netTeamLoadoutHolder(lb, index);
		data->dropdown.value = 0;
		for (s32 k = 0; netCapLoadoutSeatAt(k) >= 0; k++) {
			if (netCapLoadoutSeatAt(k) == holder) {
				data->dropdown.value = k;
			}
		}
		break;
	}
	}
	return 0;
}

static s32 netCapLoadoutDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	if (operation == MENUOP_TICK) {
		netCapLoadoutNames();
		if ((g_NetMode == NETMODE_NONE || netCapArena() || !netCapHas(NETRIGHT_ROLES) || !g_NetTeamLobby.numitems)
				&& menuIsDialogOpen(dialogdef)) {
			menuPopDialog();
		}
	}
	return 0;
}

#define CAPLOADOUT(n) { MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)s_capLoadoutNames[n], n, menuhandlerCapLoadoutRow }

static struct menuitem g_NetCapLoadoutMenuItems[] = {
	CAPLOADOUT(0), CAPLOADOUT(1), CAPLOADOUT(2), CAPLOADOUT(3),
	CAPLOADOUT(4), CAPLOADOUT(5), CAPLOADOUT(6), CAPLOADOUT(7),
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CLOSESDIALOG, L_OPTIONS_213, 0, NULL }, // "Back"
	{ MENUITEMTYPE_END },
};

#undef CAPLOADOUT

static struct menudialogdef g_NetCapLoadoutDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Mission Loadout",
	g_NetCapLoadoutMenuItems,
	netCapLoadoutDialogHandler,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerCapLoadout(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKHIDDEN) {
		return netCapArena() || !netCapHas(NETRIGHT_ROLES);
	}
	if (operation == MENUOP_CHECKDISABLED) {
		return g_NetTeamLobby.numitems == 0; // nothing to deal out on this mission
	}
	if (operation == MENUOP_SET) {
		netCapLoadoutNames();
		menuPushDialog(&g_NetCapLoadoutDialog);
	}
	return 0;
}

#define CAPROLE(n) { MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Seat " #n, (n) - 1, menuhandlerCapRole }
#define CAPBUDDY(n) { MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Buddy " #n, (n) - 1, menuhandlerCapBuddyOp }

static struct menuitem g_NetCaptainMenuItems[] = {
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextCapWho, 0, NULL },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	// a Team Missions lobby's
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Mission", 0, menuhandlerCapStage },
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Difficulty", 0, menuhandlerCapDifficulty },
	CAPROLE(1),
	CAPROLE(2),
	CAPROLE(3),
	CAPROLE(4),
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Perfect Buddies", 0, menuhandlerCapBuddies },
	CAPBUDDY(1),
	CAPBUDDY(2),
	CAPBUDDY(3),
	CAPBUDDY(4),
	CAPBUDDY(5),
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Mission Loadout...\n", 0, menuhandlerCapLoadout },
	{ MENUITEMTYPE_SLIDER, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Enemy Health", 255, menuhandlerCapOption },
	{ MENUITEMTYPE_SLIDER, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Enemy Damage", 255, menuhandlerCapOption },
	{ MENUITEMTYPE_SLIDER, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Enemy Accuracy", 255, menuhandlerCapOption },
	// a Combat Simulator lobby's
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Next Match", 0, menuhandlerCapMatch },
	{ MENUITEMTYPE_SELECTABLE, 0, 0, L_MPMENU_019, (uintptr_t)&mpMenuTextScenarioShortName, menuhandlerCapSetupRow }, // "Scenario"
	{ MENUITEMTYPE_SELECTABLE, 1, 0, L_MPMENU_021, 0, menuhandlerCapSetupRow }, // "Options"
	{ MENUITEMTYPE_SELECTABLE, 2, 0, L_MPMENU_020, (uintptr_t)&mpMenuTextArenaName, menuhandlerCapSetupRow }, // "Arena"
	{ MENUITEMTYPE_SELECTABLE, 3, 0, L_MPMENU_023, 0, menuhandlerCapSetupRow }, // "Weapons"
	{ MENUITEMTYPE_SELECTABLE, 4, 0, L_MPMENU_024, 0, menuhandlerCapSetupRow }, // "Limits"
	{ MENUITEMTYPE_SELECTABLE, 5, 0, L_MPMENU_025, 0, menuhandlerCapSetupRow }, // "Simulants"
	{ MENUITEMTYPE_SELECTABLE, 6, 0, L_MPMENU_022, 0, menuhandlerCapSetupRow }, // "Teams"
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Simulants", 0, menuhandlerCapSims },
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Sim Difficulty", 0, menuhandlerCapSimDiff },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Kick a player...\n", 0, menuhandlerCapKick },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Start now\n", 0, menuhandlerCapStart },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CLOSESDIALOG, L_OPTIONS_213, 0, NULL }, // "Back"
	{ MENUITEMTYPE_END },
};

#undef CAPROLE
#undef CAPBUDDY

static struct menudialogdef g_NetCaptainDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Captain",
	g_NetCaptainMenuItems,
	netCaptainDialogHandler,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

// the lobby dialogs' way in, drawn only for someone who may change something
static MenuItemHandlerResult menuhandlerLobbyCaptain(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKHIDDEN) {
		return !netLobbyLocalRights();
	}
	if (operation == MENUOP_SET) {
		menuPushDialog(&g_NetCaptainDialog);
	}
	return 0;
}

/**
 * The fojOS lobby's Match Setup button (a listen host's Combat Simulator):
 * the Captain menu, whose rows are the setup, opened over whatever is up.
 */
void netMenuOpenMatchSetup(void)
{
	if (menuIsDialogOpen(&g_NetCaptainDialog)) {
		return;
	}
	if (g_Menus[g_MpPlayerNum].curdialog) {
		menuPushDialog(&g_NetCaptainDialog);
	} else {
		menuPushRootDialog(&g_NetCaptainDialog, MENUROOT_MAINMENU);
	}
}

/* the Combat Simulator lobby: the next match, who is here, the ready-up */

static const char *menutextArenaMatch(struct menuitem *item)
{
	static char tmp[160];
	const struct netteamlobby *lb = &g_NetTeamLobby;
	char name[NETLOBBY_MATCHNAME + 1];

	if (!lb->valid) {
		return "Waiting for the server...\n";
	}
	if (lb->next < 0 || lb->next >= lb->nummatches) {
		// a row past what the lobby carries by name, or none yet: kai's
		// lobby state still says what is loaded
		if (g_NetLobbyState.valid && g_NetLobbyState.arena_name[0]) {
			return "Next match\n";
		}
		return "No match picked yet\n";
	}
	netLobbyOneLine(name, sizeof(name), lb->matches[lb->next]);
	snprintf(tmp, sizeof(tmp), "Next: %s\n", name);
	return tmp;
}

// scenario and arena (kai's SVC_LOBBY_STATE, which mirrors the applied
// setup), and the simulants
static const char *menutextArenaDetail(struct menuitem *item)
{
	static char tmp[160];
	const struct netteamlobby *lb = &g_NetTeamLobby;
	const struct netlobbystate *ls = &g_NetLobbyState;
	char sims[48];

	if (!lb->valid) {
		return "";
	}
	if (lb->numsims) {
		snprintf(sims, sizeof(sims), "%u %s sim%s", lb->numsims,
				s_capSimDiffs[lb->simdiff < ARRAYCOUNT(s_capSimDiffs) ? lb->simdiff : BOTDIFF_NORMAL], lb->numsims == 1 ? "" : "s");
	} else {
		snprintf(sims, sizeof(sims), "no sims");
	}
	if (ls->valid && ls->arena_name[0]) {
		snprintf(tmp, sizeof(tmp), "%s - %s, %s\n", ls->scenario_name[0] ? ls->scenario_name : "?", ls->arena_name, sims);
	} else {
		snprintf(tmp, sizeof(tmp), "%s\n", sims);
	}
	return tmp;
}

// player n of the lobby's list (the server's own seat is not a player)
static const char *menutextArenaPlayer(struct menuitem *item)
{
	static char tmp[NET_MAX_CLIENTS][96];
	const struct netteamlobby *lb = &g_NetTeamLobby;
	s32 k = item->param;

	if (!lb->valid || item->param >= NET_MAX_CLIENTS) {
		return "";
	}
	for (s32 i = 0; i < lb->numclients; i++) {
		const struct netteamlobbyclient *c = &lb->clients[i];
		if (c->id == 0 && g_NetHostGhost) {
			continue;
		}
		if (k-- != 0) {
			continue;
		}
		char name[NET_MAX_NAME + 1];
		netLobbyOneLine(name, sizeof(name), c->name);
		const s32 me = g_NetLocalClient && c->id == g_NetLocalClient->id;
		snprintf(tmp[item->param], sizeof(tmp[0]), "%s%s%s  %s\n", name, me ? " (you)" : "",
				c->captain ? " (captain)" : "", c->ready ? "READY" : "not ready");
		return tmp[item->param];
	}
	return "";
}

static const char *menutextArenaStatus(struct menuitem *item)
{
	if (!g_NetTeamLobby.valid) {
		return "";
	}
	return netTeamLocalReady() ? "Waiting for the others.\n" : "The match starts when everyone is ready.\n";
}

static s32 netArenaLobbyDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	if (operation == MENUOP_TICK && g_NetMode == NETMODE_NONE && menuIsDialogOpen(dialogdef)) {
		menuPopDialog();
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerArenaLobbyLeave(s32 operation, struct menuitem *item, union handlerdata *data);

#define ARENAPLAYER(n) { MENUITEMTYPE_LABEL, (n), MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextArenaPlayer, 0, NULL }
#define LOBBYCHAT(n) { MENUITEMTYPE_LABEL, (n), MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextTeamLobbyChat, 0, NULL }

static struct menuitem g_NetArenaLobbyMenuItems[] = {
	{ MENUITEMTYPE_LABEL, 0, 0, (uintptr_t)&menutextArenaMatch, 0, NULL },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextArenaDetail, 0, NULL },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	ARENAPLAYER(0),
	ARENAPLAYER(1),
	ARENAPLAYER(2),
	ARENAPLAYER(3),
	ARENAPLAYER(4),
	ARENAPLAYER(5),
	ARENAPLAYER(6),
	ARENAPLAYER(7),
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, 0, (uintptr_t)&menutextTeamLobbyReady, 0, menuhandlerTeamLobbyReady },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextArenaStatus, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Captain...\n", 0, menuhandlerLobbyCaptain },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	LOBBYCHAT(0),
	LOBBYCHAT(1),
	LOBBYCHAT(2),
	LOBBYCHAT(3),
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Leave the server\n", 0, menuhandlerArenaLobbyLeave },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CLOSESDIALOG | MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Close this, stay in the lobby\n", 0, NULL },
	{ MENUITEMTYPE_END },
};

#undef ARENAPLAYER
#undef LOBBYCHAT

struct menudialogdef g_NetArenaLobbyDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Combat Simulator Lobby",
	g_NetArenaLobbyMenuItems,
	netArenaLobbyDialogHandler,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static MenuItemHandlerResult menuhandlerArenaLobbyLeave(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET && menuIsDialogOpen(&g_NetArenaLobbyDialog)) {
		netDisconnect();
		menuPopDialog();
	}
	return 0;
}

// the lobby this session is in, as a dialog: which one depends on the server
struct menudialogdef *netMenuLobbyDialog(void)
{
	return g_NetTeamLobby.mode == NETLOBBY_ARENA ? &g_NetArenaLobbyDialog : &g_NetTeamLobbyDialog;
}

/**
 * A client, every frame (netEndFrame): arriving in a server's hub with no
 * menu up - back from a mission or a match, or a join from outside the game
 * (--connect) - puts the lobby on screen, once per arrival. A join through
 * the menus is handed over by the Joining dialog instead.
 */
static s32 netMenuInInstituteLobby(void)
{
	return g_NetMode == NETMODE_CLIENT && !g_NetDedicatedMode && g_NetLocalClient
		&& g_NetLocalClient->state == CLSTATE_LOBBY && g_NetTeamLobby.valid
		&& g_Vars.stagenum == STAGE_CITRAINING && g_StageNum == STAGE_CITRAINING;
}

#define CITAG_JOSPC 0x47

static bool netMenuRoomListHas(const RoomNum *rooms, RoomNum room)
{
	for (s32 i = 0; i < 8 && rooms[i] != -1; i++) {
		if (rooms[i] == room) {
			return true;
		}
	}
	return false;
}

// the room Jo's PC stands in, found once per stage load
static RoomNum netMenuJosOffice(void)
{
	static RoomNum s_room = -1;
	static s32 s_lastframe = -1;

	if (g_Vars.lvframenum < s_lastframe) {
		s_room = -1; // the stage loaded again
	}
	s_lastframe = g_Vars.lvframenum;

	if (s_room == -1) {
		for (struct prop *prop = g_Vars.activeprops; prop; prop = prop->next) {
			if (prop->type == PROPTYPE_OBJ && propobjGetCiTagId(prop) == CITAG_JOSPC) {
				s_room = prop->rooms[0];
				break;
			}
		}
	}
	return s_room;
}

/**
 * fojo: while connected in a server's lobby at the Institute, Jo's PC is the
 * way back to the lobby. A client can't use the Institute's objects otherwise
 * (currentPlayerInteract hands every non-door to the host), so it was silent.
 * True if the press was Jo's PC and the lobby is (or already was) up.
 */
bool netMenuLobbyTerminal(struct prop *prop)
{
	if (!prop || prop->type != PROPTYPE_OBJ || !netMenuInInstituteLobby()
			|| propobjGetCiTagId(prop) != CITAG_JOSPC) {
		return false;
	}
	if (!g_Menus[g_MpPlayerNum].curdialog) {
		menuPushRootDialog(netMenuLobbyDialog(), MENUROOT_MAINMENU);
	}
	return true;
}

/**
 * fojo: while connected in a server's lobby at the Institute, Jo's office is
 * locked from the inside: a player in the room Jo's PC stands in can't open
 * its doors. Walking in from outside still works.
 */
bool netMenuLobbyLocksDoor(struct prop *playerprop, struct prop *doorprop)
{
	if (!playerprop || !doorprop || !netMenuInInstituteLobby()) {
		return false;
	}
	const RoomNum office = netMenuJosOffice();
	return office != -1
		&& netMenuRoomListHas(playerprop->rooms, office)
		&& netMenuRoomListHas(doorprop->rooms, office);
}

void netMenuLobbyTick(void)
{
	static u32 s_since = 0;
	static u8 s_shown = 0;
	static u32 s_institute = 0;
	static u8 s_said = 0;
	const s32 atinstitute = g_NetMode == NETMODE_CLIENT && !g_NetDedicatedMode && g_NetLocalClient
		&& g_Vars.stagenum == STAGE_CITRAINING && g_StageNum == STAGE_CITRAINING;
	const s32 inlobby = netMenuInInstituteLobby();

	// fojo: still connected at the Institute with no lobby on screen is a
	// dead end - a client can't use the Institute's objects (Jo's PC stays
	// silent), so say once which half of the lobby test failed
	if (atinstitute && !inlobby) {
		if (s_institute == 0) {
			s_institute = g_NetTick ? g_NetTick : 1;
		} else if (!s_said && g_NetTick - s_institute >= 180u) {
			s_said = 1;
			sysLogPrintf(LOG_WARNING, "NET: at the Institute but not in the lobby: state %d, lobby %s",
					g_NetLocalClient->state, g_NetTeamLobby.valid ? "known" : "not received");
		}
	} else {
		s_institute = 0;
		s_said = 0;
	}

	if (!inlobby) {
		s_since = 0;
		s_shown = 0;
		return;
	}
	if (s_shown) {
		return;
	}
	if (s_since == 0) {
		s_since = g_NetTick ? g_NetTick : 1;
		return;
	}
	// a second and a half for the hub to finish coming up
	if (g_NetTick - s_since < 90u) {
		return;
	}
	// fojo: a dialog still up from the match (its scores, the vote) used to
	// use up the one showing, and the lobby never came; wait for it to close
	if (g_Menus[g_MpPlayerNum].curdialog) {
		return;
	}
	s_shown = 1;
	sysLogPrintf(LOG_NOTE, "NET: showing the lobby");
	menuPushRootDialog(netMenuLobbyDialog(), MENUROOT_MAINMENU);
}

// the Online menu's way back to it, shown only while in a team server's lobby
static MenuItemHandlerResult menuhandlerOnlineLobby(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKHIDDEN) {
		// a client's, or a listen host's (its Captain menu is in there)
		const s32 who = g_NetMode == NETMODE_CLIENT || (g_NetMode == NETMODE_SERVER && !g_NetDedicatedMode);
		return !(who && g_NetTeamLobby.valid);
	}
	if (operation == MENUOP_SET) {
		menuPushDialog(netMenuLobbyDialog());
	}
	return 0;
}

// "Couldn't join: Connection timed out", under the Online menu's entries:
// the Joining dialog is gone by the time there is a reason to show
static const char *menutextLastDisconnect(struct menuitem *item)
{
	static char tmp[200];
	// and while a session is up, which one: Connect would leave it
	if (g_NetMode == NETMODE_CLIENT) {
		snprintf(tmp, sizeof(tmp), "Connected to %s\n", g_NetJoinHidden ? "a server" : g_NetJoinAddr);
		return tmp;
	}
	// a listen host: where it is hosting, and to whom
	if (g_NetMode == NETMODE_SERVER && !g_NetDedicatedMode && !g_NetLastDisconnect[0]) {
		snprintf(tmp, sizeof(tmp), "Hosting on port %u, %s\n", (unsigned)g_NetServerPort,
				g_NetHostReach == NETREACH_LAN ? "LAN only" : "internet");
		return tmp;
	}
	// a host sees only what netMenuStartClient just told it
	if (!g_NetLastDisconnect[0]) {
		return "";
	}
	snprintf(tmp, sizeof(tmp), "%s\n", g_NetLastDisconnect);
	return tmp;
}

/* the Online menu's Host Game: the fojOS Host tab's choices, natively */

static struct menudialogdef g_NetHostNativeDialog;
static struct menudialogdef g_NetHostNativePwDialog;
static char s_hostNativeNote[96];
static s32 s_hostNativePwPtr = 0;
static u32 s_hostNativeTick = 0; // the dialog's frames: scrolls its long help lines

// The dialog's floor (menu units), and the room a help line has inside it:
// the label's own padding (8, and 20 more without LESSLEFTPADDING) comes off.
// The help lines are MENUITEMFLAG_NOWIDEN, so the floor alone sets the width
// and a scrolling line can't make the box breathe.
#define HOSTNATIVE_MINWIDTH 240
#define HOSTNATIVE_LINEPX   (HOSTNATIVE_MINWIDTH - 28)
#define HOSTNATIVE_LINE     120 // characters a help line may hold

static s32 netHostNativeTextWidth(char *text)
{
	s32 h = 0, w = 0;

	textMeasure(&h, &w, text, g_CharsHandelGothicXs, g_FontHandelGothicXs, 0);
	return w;
}

// a help line wider than the dialog scrolls through it, as the server
// browser's focused name does; a short one stands still. The window is as
// many characters as fit in HOSTNATIVE_LINEPX from where the scroll is.
static const char *netHostNativeMarquee(char *out, s32 outsz, const char *full)
{
	char loop[HOSTNATIVE_LINE + 8];
	s32 looplen, off, i;

	snprintf(out, outsz, "%s", full);
	if (netHostNativeTextWidth(out) <= HOSTNATIVE_LINEPX) {
		snprintf(out, outsz, "%s\n", full);
		return out;
	}
	snprintf(loop, sizeof(loop), "%s     ", full); // a gap before it comes round again
	looplen = (s32)strlen(loop);
	off = (s32)((s_hostNativeTick / 8u) % (u32)looplen); // ~8 frames a character
	out[0] = '\0';
	for (i = 0; i < looplen && i < outsz - 2; i++) {
		out[i] = loop[(off + i) % looplen];
		out[i + 1] = '\0';
		if (netHostNativeTextWidth(out) > HOSTNATIVE_LINEPX) {
			break;
		}
	}
	out[i] = '\n';
	out[i + 1] = '\0';
	return out;
}

static MenuItemHandlerResult menuhandlerHostNativeMode(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = { "Team Missions", "Combat Simulator" };

	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = ARRAYCOUNT(opts);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value ? 1 : 0];
	case MENUOP_SET:
		g_NetHostModePick = data->dropdown.value ? 1 : 0;
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = g_NetHostModePick == 1 ? 1 : 0;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerHostNativeReach(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = { "LAN Only", "Internet" };

	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = ARRAYCOUNT(opts);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value ? 1 : 0];
	case MENUOP_SET:
		g_NetHostReachPick = data->dropdown.value ? NETREACH_INTERNET : NETREACH_LAN;
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = g_NetHostReachPick == NETREACH_INTERNET ? 1 : 0;
		break;
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerHostNativeSignIn(s32 operation, struct menuitem *item, union handlerdata *data)
{
	static const char *const opts[] = { "Anyone", "Sign-in Required" };

	switch (operation) {
	case MENUOP_GETOPTIONCOUNT:
		data->dropdown.value = ARRAYCOUNT(opts);
		break;
	case MENUOP_GETOPTIONTEXT:
		return (intptr_t)opts[data->dropdown.value ? 1 : 0];
	case MENUOP_SET:
		g_NetHostVerifyPick = data->dropdown.value ? 1 : 0;
		break;
	case MENUOP_GETSELECTEDINDEX:
		data->dropdown.value = g_NetHostVerifyPick == 1 ? 1 : 0;
		break;
	}
	return 0;
}

// what the picks mean, under them, a line each
static const char *menutextHostNativeAboutReach(struct menuitem *item)
{
	static char tmp[HOSTNATIVE_LINE + 2];

	return netHostNativeMarquee(tmp, sizeof(tmp), g_NetHostReachPick == NETREACH_INTERNET
			? "Anyone with your address can join. The game asks your router to open the port."
			: "Only your own networks can join: your LAN and your tailnet.");
}

static const char *menutextHostNativeAboutJoin(struct menuitem *item)
{
	static char tmp[HOSTNATIVE_LINE + 2];

	return netHostNativeMarquee(tmp, sizeof(tmp), g_NetHostVerifyPick == 1
			? "fojo-helper on this machine checks each player's pass."
			: "Players join without signing in.");
}

static const char *menutextHostNativePort(struct menuitem *item)
{
	static char tmp[16];

	snprintf(tmp, sizeof(tmp), "%u\n", (unsigned)g_NetServerPort);
	return tmp;
}

static const char *menutextHostNativePwValue(struct menuitem *item)
{
	static char tmp[NET_MAX_PASSWORD + 2];
	s32 n = (s32)strlen(g_NetServerPassword);
	s32 i;

	if (n == 0) {
		return "(none)\n";
	}
	if (n > NET_MAX_PASSWORD) {
		n = NET_MAX_PASSWORD;
	}
	for (i = 0; i < n; i++) {
		tmp[i] = '*';
	}
	tmp[i] = '\n';
	tmp[i + 1] = '\0';
	return tmp;
}

static const char *menutextHostNativePwEntry(struct menuitem *item)
{
	static char tmp[NET_MAX_PASSWORD + 3];
	s32 n = (s32)strlen(g_NetServerPassword);
	s32 i;

	if (n > NET_MAX_PASSWORD) {
		n = NET_MAX_PASSWORD;
	}
	for (i = 0; i < n; i++) {
		tmp[i] = '*';
	}
	tmp[i] = '_';
	tmp[i + 1] = '\n';
	tmp[i + 2] = '\0';
	return tmp;
}

static MenuItemHandlerResult menuhandlerEnterHostNativePw(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (!menuIsDialogOpen(&g_NetHostNativePwDialog)) {
		return 0;
	}
	if (inputTextHandler(g_NetServerPassword, NET_MAX_PASSWORD, &s_hostNativePwPtr, false) < 0) {
		// ESC / Enter: keep what was typed
		inputStopTextInput();
		menuPopDialog();
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerHostNativePw(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_SET) {
		inputClearLastKey();
		inputClearLastTextChar();
		inputStartTextInput();
		s_hostNativePwPtr = (s32)strlen(g_NetServerPassword);
		menuPushDialog(&g_NetHostNativePwDialog);
	}
	return 0;
}

// why hosting can't start yet, or why it didn't
static const char *menutextHostNativeNote(struct menuitem *item)
{
	static char tmp[HOSTNATIVE_LINE + 2];
	char full[128];
	char why[64] = "";

	if (s_hostNativeNote[0]) {
		return netHostNativeMarquee(tmp, sizeof(tmp), s_hostNativeNote);
	}
	if (!netHubReady(why, sizeof(why))) {
		snprintf(full, sizeof(full), "Host %s.", why);
		return netHostNativeMarquee(tmp, sizeof(tmp), full);
	}
	return "";
}

// the Host tab's button: the same globals, the same way in
static MenuItemHandlerResult menuhandlerHostNativeStart(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKDISABLED) {
		return !netHubReady(NULL, 0);
	}
	if (operation == MENUOP_SET) {
		s32 r;

		g_NetHostReach = g_NetHostReachPick == NETREACH_INTERNET ? NETREACH_INTERNET : NETREACH_LAN;
		g_NetHostArena = g_NetHostModePick == 1 ? 1 : 0;
		g_NetHostVerify = g_NetHostVerifyPick == 1 ? 1 : 0;
		s_hostNativeNote[0] = '\0';
		netChatLogClear();
		g_NetLastDisconnect[0] = '\0';
		r = netHubThenHost((u16)g_NetServerPort, g_NetMaxClients);
		if (r > 0) {
			snprintf(s_hostNativeNote, sizeof(s_hostNativeNote), "Couldn't host: is port %u in use?", (unsigned)g_NetServerPort);
		} else if (r == 0 && menuIsDialogOpen(&g_NetHostNativeDialog)) {
			// hosting from the hub already; a trip there closed every menu itself
			menuPopDialog();
		}
	}
	return 0;
}

static MenuItemHandlerResult menuhandlerOnlineHost(s32 operation, struct menuitem *item, union handlerdata *data)
{
	if (operation == MENUOP_CHECKHIDDEN) {
		return g_NetMode != NETMODE_NONE;
	}
	if (operation == MENUOP_SET) {
		s_hostNativeNote[0] = '\0';
		menuPushDialog(&g_NetHostNativeDialog);
	}
	return 0;
}

static struct menuitem g_NetHostNativePwMenuItems[] = {
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SELECTABLE_CENTRE, (uintptr_t)&menutextHostNativePwEntry, 0, NULL },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CENTRE | MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"ESC to save\n", 0, menuhandlerEnterHostNativePw },
	{ MENUITEMTYPE_END },
};

static struct menudialogdef g_NetHostNativePwDialog = {
	MENUDIALOGTYPE_SUCCESS,
	(uintptr_t)"Host Password (blank = none)",
	g_NetHostNativePwMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_IGNOREBACK | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

static struct menuitem g_NetHostNativeMenuItems[] = {
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Mode", 0, menuhandlerHostNativeMode },
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Who Can Reach It", 0, menuhandlerHostNativeReach },
	{ MENUITEMTYPE_DROPDOWN, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Who Can Join", 0, menuhandlerHostNativeSignIn },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Password:\n", (uintptr_t)&menutextHostNativePwValue, menuhandlerHostNativePw },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Port:\n", (uintptr_t)&menutextHostNativePort, NULL },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT | MENUITEMFLAG_NOWIDEN, (uintptr_t)&menutextHostNativeAboutReach, 0, NULL },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT | MENUITEMFLAG_NOWIDEN, (uintptr_t)&menutextHostNativeAboutJoin, 0, NULL },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Start Hosting\n", 0, menuhandlerHostNativeStart },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT | MENUITEMFLAG_NOWIDEN, (uintptr_t)&menutextHostNativeNote, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CLOSESDIALOG, L_OPTIONS_213, 0, NULL }, // "Back"
	{ MENUITEMTYPE_END },
};

static s32 netHostNativeDialogHandler(s32 operation, struct menudialogdef *dialogdef, union handlerdata *data)
{
	if (operation == MENUOP_OPEN) {
		s_hostNativeTick = 0;
	} else if (operation == MENUOP_TICK) {
		s_hostNativeTick++;
	}
	return 0;
}

static struct menudialogdef g_NetHostNativeDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Host Game",
	g_NetHostNativeMenuItems,
	netHostNativeDialogHandler,
	MENUDIALOGFLAG_MPLOCKABLE | MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
	HOSTNATIVE_MINWIDTH,
	0,
};

static struct menuitem g_NetOnlineMenuItems[] = {
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Server Browser\n", 0, menuhandlerServerBrowser },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Join by Address\n", 0, menuhandlerJoinGame },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Host Game\n", 0, menuhandlerOnlineHost },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Sign In\n", 0, menuhandlerSignin },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Sign Out\n", 0, menuhandlerSignOut },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_LITERAL_TEXT, (uintptr_t)"Lobby\n", 0, menuhandlerOnlineLobby },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextSignedInAs, 0, NULL },
	{ MENUITEMTYPE_LABEL, 0, MENUITEMFLAG_SMALLFONT, (uintptr_t)&menutextLastDisconnect, 0, NULL },
	{ MENUITEMTYPE_SEPARATOR, 0, 0, 0, 0, NULL },
	{ MENUITEMTYPE_SELECTABLE, 0, MENUITEMFLAG_SELECTABLE_CLOSESDIALOG, L_OPTIONS_213, 0, NULL }, // "Back"
	{ MENUITEMTYPE_END },
};

struct menudialogdef g_NetMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Online",
	g_NetOnlineMenuItems,
	NULL,
	MENUDIALOGFLAG_MPLOCKABLE | MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

struct menudialogdef g_NetCoopMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	(uintptr_t)"Online",
	g_NetOnlineMenuItems,
	NULL,
	MENUDIALOGFLAG_LITERAL_TEXT | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};

/**
 * `servers menu`: put the Online menu up from the console. Only where the
 * game's own menu could be opened - the hub, a person at the screen.
 */
const char *netMenuOpenOnline(void)
{
	if (g_NetDedicatedMode) {
		return "a dedicated server has no screen";
	}
	if (g_Vars.stagenum != STAGE_CITRAINING) {
		return "only from the Institute";
	}
	menuPushRootDialog(&g_NetMenuDialog, MENUROOT_MAINMENU);
	return NULL;
}

struct menudialogdef g_NetJoinPlayerSetupMenuDialog = {
	MENUDIALOGTYPE_DEFAULT,
	L_MPMENU_028, // "Player Setup"
	g_MpPlayerSetup234MenuItems,
	NULL,
	MENUDIALOGFLAG_DROPOUTONCLOSE | MENUDIALOGFLAG_STARTSELECTS,
	NULL,
};
