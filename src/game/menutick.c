#include <ultra64.h>
#include "constants.h"
#include "game/bossfile.h"
#include "game/game_006900.h"
#include "game/title.h"
#include "game/pdmode.h"
#include "game/bondgun.h"
#include "game/player.h"
#include "game/menugfx.h"
#include "game/menu.h"
#include "game/filelist.h"
#include "game/filemgr.h"
#include "game/mainmenu.h"
#include "game/endscreen.h"
#include "game/playermgr.h"
#include "game/lv.h"
#include "game/music.h"
#include "game/mplayer/ingame.h"
#include "game/mplayer/setup.h"
#include "game/challenge.h"
#include "game/training.h"
#include "game/gamefile.h"
#include "game/mplayer/mplayer.h"
#include "bss.h"
#include "lib/vi.h"
#include "lib/joy.h"
#include "lib/main.h"
#include "lib/snd.h"
#include "data.h"
#include "types.h"

#define DEBUG_MENU(fmt, ...) \
	do { if (g_DebugMenu) printf(fmt, ##__VA_ARGS__); } while (0)

#ifndef PLATFORM_N64 // All in One Mod
#include "system.h"
#include "mod.h"
#ifndef PLATFORM_N64
#include "net/net.h"
#endif
#endif

u8 g_FileState = 0;

extern s32 g_MainChangeToStageNum;
static bool g_MenuChangeRealityPending = false;

/*
 * Back to the Institute with no Reality, where the file select opens: what
 * "Switch Reality..." does once its warning closes. Unsaved progress in the
 * Reality is not written, as in the original.
 */
static void menuChangeRealityNow(void)
{
	menuStop();
	g_FileState = FILESTATE_CHANGINGAGENT;
	filemgrForgetDefaultReality();
	gamefileLoadDefaults(&g_GameFile);
	gamefileApplyOptions(&g_GameFile);
	mainChangeToStage(IS4MB() ? STAGE_4MBMENU : STAGE_CITRAINING);
	musicQueueStopAllEvent();
}

#ifndef PLATFORM_N64
/*
 * fojo: a switch plays the beta melody where the stock game played an
 * explosion, then reloads. Music does not survive the reload (the stage
 * change stops everything and the Institute's intro starts its own track),
 * so the reload waits for the melody: frames waited, -1 when not waiting.
 */
static s32 g_MenuRealityMelodyWait60 = -1;
static bool g_MenuRealityMelodyStarted = false;
#endif

static void menuChangeReality(void)
{
#ifndef PLATFORM_N64
	if (g_MenuRealityMelodyWait60 < 0) {
		menuStop();
		g_MenuRealityMelodyWait60 = 0;
		g_MenuRealityMelodyStarted = false;
	}
#else
	menuChangeRealityNow();
#endif
}

/*
 * The same from outside the menus, at the start of the next menu tick (the
 * caller may be iterating players). Only at the Institute with a Reality
 * chosen, never under netplay. True if it will happen.
 */
bool menuChangeRealitySoon(void)
{
	if (IS4MB() || g_FileState != FILESTATE_SELECTED || g_Vars.stagenum != STAGE_CITRAINING
			|| g_MainChangeToStageNum >= 0
#ifndef PLATFORM_N64
			|| g_NetMode
#endif
			) {
		return false;
	}

	g_MenuChangeRealityPending = true;
	return true;
}
u8 var80062944 = 0;
u8 var80062948 = 0;
u8 var8006294c = 0;


extern struct menudialogdef g_TeamMissionPlayerProfilesHubMenu;
extern struct menudialogdef g_TeamMissionsHubMenuDialog;

// TODO: find a better place for this



void menuTickHandleTeamMissionsDoneJoining(void) {
	// Future: handle Team Missions Done Joining
}

void menuTickHandleTeamMissionsJoin(s32 playernum)
{
	s32 i = playernum;
	g_Vars.waitingtojoin[i] = false;

	if (g_MpSetup.chrslots & (1 << i)) {
		g_MpPlayerNum = i;

		if (g_Vars.mpsetupmenu == MPSETUPMENU_TEAMMISSIONS) {
			g_MpNumJoined++;
			mpDecidePlayerMenuAndPush(true, i);
		} else if (g_MpNumJoined == 0) {
			g_MpNumJoined++;

			menuPushRootDialog(&g_TeamMissionsHubMenuDialog, MENUROOT_TEAMMISSIONS);
		} else {
			g_Vars.waitingtojoin[i] = true;
		}
	}
}

void menuTickHandleTeamMissionsBeforeJoining(void)
{
	// TODO: idk maybe handle some sanity checks here?
	// change Jo's body to Velvet depending on the circumstances
	g_Vars.mpsetupmenu = MPSETUPMENU_TEAMMISSIONS;
}

void menuTickHandleCsPlayersBeforeJoining(void)
{
	if (g_Vars.usingadvsetup) {
		g_Vars.mpsetupmenu = MPSETUPMENU_ADVSETUP;
	} else {
		g_Vars.mpsetupmenu = MPSETUPMENU_GENERAL;
	}
}

void menuTickHandleCsPlayersDoneJoining(void)
{
	// If there is a 4MB setup, play an explosion sound
	if (g_MpSetup.chrslots & 0xf) {
		sndStart(var80095200, SFX_EXPLOSION_8098, 0, -1, -1, -1, -1, -1);
		playerPause(IS4MB() ? MENUROOT_4MBMAINMENU : MENUROOT_MPSETUP);
	}
}



void menuTickHandleCsPlayerJoin(s32 i)
{
	g_Vars.waitingtojoin[i] = false;

	if (g_MpSetup.chrslots & (1 << i)) {
		g_MpPlayerNum = i;

		if (g_Vars.mpsetupmenu == MPSETUPMENU_ADVSETUP) {
			g_MpNumJoined++;
			mpDecidePlayerMenuAndPush(true, i);
		} else if (g_MpNumJoined == 0) {
			g_MpNumJoined++;

			if (IS4MB()) {
				menuPushRootDialog(&g_MainMenu4MbMenuDialog, MENUROOT_4MBMAINMENU);
			} else {
				menuPushRootDialog(&g_CombatSimulatorMenuDialog, MENUROOT_MPSETUP);
			}
		} else {
			g_Vars.waitingtojoin[i] = true;
		}
	}
}

const char var7f1a85b0[] = "lvup: %d\n";
const char var7f1a85bc[] = "file id %x-%x";
const char var7f1a85cc[] = " ticking: ";
const char var7f1a85d8[] = "1";
const char var7f1a85dc[] = "0";
const char var7f1a85e0[] = "Live: %d\n";
const char var7f1a85ec[] = "current:";
const char var7f1a85f8[] = " numactive %d ";

void menuCountDialogs(void)
{
	s32 i;
	g_MenuData.count = 0;

	for (i = 0; i < ARRAYCOUNT(g_Menus); i++) {
		if (g_Menus[i].curdialog) {
			g_MenuData.count++;
		}
	}
}

void menuTick(void)
{
	s32 i;
	s32 j;
	s32 k;
	s32 isdialogopen;
	s32 sp340 = true;
	s32 anyopen = false;

#ifndef PLATFORM_N64
	// MENUWATCH (#364), temporary
	extern void menuWatchTick(void);
	menuWatchTick();
#endif

#if PAL
	g_ScaleX = 1;
#else
	g_ScaleX = g_ViRes == VIRES_HI ? 2 : 1;
#endif

	menuTickTimers();

#ifndef PLATFORM_N64
	if (g_MenuRealityMelodyWait60 >= 0) {
		g_PlayersWithControl[0] = false;
		g_MenuRealityMelodyWait60 += g_Vars.diffframe60;

		if (!g_MenuRealityMelodyStarted) {
			// once the switch's menus are closed and the pause is over, or
			// a closing menu's music end would stop the melody
			if ((g_MenuData.count == 0 && g_Vars.currentplayer->pausemode == PAUSEMODE_UNPAUSED)
					|| g_MenuRealityMelodyWait60 > 60 * 2) {
				g_MenuRealityMelodyStarted = true;
				g_MenuRealityMelodyWait60 = 0;

				if (!g_SndDisabled) {
					musicStartRealityMelody();
				}
			}
		} else if ((g_MenuRealityMelodyWait60 > 30 && !musicRealityMelodyIsPlaying())
				|| g_MenuRealityMelodyWait60 > 60 * 10) {
			// over once its channel has stopped, and never longer than 10 s
			g_MenuRealityMelodyWait60 = -1;
			menuChangeRealityNow();
		}

		return;
	}
#endif

	if (g_MenuChangeRealityPending) {
		g_MenuChangeRealityPending = false;

		if (g_FileState == FILESTATE_SELECTED && g_MainChangeToStageNum < 0) {
			menuChangeReality();
			return;
		}
	}

	if (g_MenuData.count) {
		// empty
	}

	menuCountDialogs();

	for (i = 0; i < ARRAYCOUNT(g_Menus); i++) {
		if (i);

		if (g_Menus[i].openinhibit > 0) {
			g_Menus[i].openinhibit--;
		}

		if (g_Menus[i].curdialog) {
			anyopen = true;
		}
	}

	if (!anyopen && g_MenuData.bg != 0 && g_MenuData.nextbg == 255) {
		g_MenuData.nextbg = 0;
	}

	if (anyopen && g_MenuData.unk66e > 0 && g_IsModalMenuMode) {
		s32 bVar12 = 50;
		s32 bVar11 = false;

		for (j = 0; j < ARRAYCOUNT(g_Menus); j++) {
			if (g_Menus[j].curdialog) {
				if (g_Menus[j].curdialog->state == MENUDIALOGSTATE_OPENING
						|| g_Menus[j].curdialog->state == MENUDIALOGSTATE_POPULATING
						|| g_Menus[j].curdialog->state == MENUDIALOGSTATE_PREOPEN) {
					bVar11 = true;
				}
			}
		}

		if (g_Vars.normmplayerisrunning) {
			bVar12 = 40;
		}

		if (g_MenuData.unk66f > bVar12 || !bVar11) {
			menuTrySave(g_MenuData.unk66e - 1);
		} else {
			g_MenuData.unk66f++;
		}
	}

	if (g_MenuData.nextbg != 255) {
		if (g_MenuData.nextbg == g_MenuData.bg) {
			g_MenuData.nextbg = 255;
		} else {
			f32 mult = 0.02f;

			if (g_MenuData.bg == 0) {
				mult = mult + mult;
			}

			if (g_MenuData.nextbg == 0) {
				mult = mult + mult;
			}

			if (g_MenuData.nextbg == MENUBG_8) {
				mult = mult / 5.0f;
			}

			if (g_MenuData.nextbg == MENUBG_SUCCESS || g_MenuData.nextbg == MENUBG_SUCCESS_SLOW) {
				mult = mult / 3.0f;
			}

			if (g_MenuData.nextbg == MENUBG_6) {
				mult = mult / 10.0f;
			}

			if (g_MenuData.nextbg == 0) {
				g_IsModalMenuMode = false;

				if (g_Vars.currentplayer->gunctrl.gunmemowner != GUNMEMOWNER_BONDGUN) {
					g_Vars.currentplayer->gunctrl.loadall = true;
				}
			}

			if (g_MenuData.screenshottimer == 0 || g_MenuData.bg != 0) {
#if VERSION >= VERSION_PAL_BETA
				f32 diffframe = g_Vars.diffframe60freal;
#else
				f32 diffframe = g_Vars.diffframe60f;
#endif

				if (diffframe > 4) {
					diffframe = 4;
				}

				g_MenuData.unk010 += mult * diffframe;
			}

			if (g_MenuData.unk010 > 1) {
				if (g_MenuData.nextbg) {
					g_IsModalMenuMode = true;
				}

				g_MenuData.unk010 = 0;
			DEBUG_MENU("menuTick: BG TRANSITION - bg changing from %d to %d (nextbg=%d->255)\n",
				g_MenuData.bg, g_MenuData.nextbg, g_MenuData.nextbg);
			// leaving the slow stars resets them, so they come back fresh
			if (g_MenuData.bg == MENUBG_SUCCESS_SLOW) {
				menugfxResetBgSuccessSlow();
			}

				g_MenuData.bg = g_MenuData.nextbg;
				g_MenuData.nextbg = 255;

				if (g_MenuData.root == MENUROOT_ENDSCREEN) {
					if (g_MenuData.bg == MENUBG_BLUR) {
						g_MenuData.nextbg = MENUBG_6;
					}

					if (g_MenuData.bg == MENUBG_6) {
						menugfxFreeParticles();
						g_MenuData.bg = MENUBG_BLUR;
						g_MenuData.nextbg = MENUBG_8;
					}

					if (g_MenuData.bg == MENUBG_8) {
						g_MenuData.nextbg = MENUBG_SUCCESS;
					}
				}

				if (g_MenuData.bg == 0) {
					func0f0fa6ac();
				}
			}

			if (g_MenuData.nextbg == MENUBG_FAILURE) {
				g_IsModalMenuMode = true;
			}

			if (g_IsModalMenuMode && g_Vars.currentplayer->gunmem2) {
				playerRemoveChrBody();

				if (g_Vars.currentplayer->gunmem2);
			}
		}
	} else {
		g_MenuData.unk010 = 0;
		g_IsModalMenuMode = g_MenuData.bg == 0 ? false : true;
	}

	// Logic for special return to menu sequence (ie team missions or combat simulator)
	// that deviates from the camera swiveling behind Jo's head at her computer
	// and going to 'Perfect Menu':
	if (g_MenuTransitionFlags > 0) {
		if (g_Vars.lvframenum >= 4) {
			if (g_Vars.stagenum == STAGE_CITRAINING || g_Vars.stagenum == STAGE_4MBMENU) {
				viBlack(false);
				g_MpNumJoined = 0;

				if (g_MenuTransitionFlags & MENU_TRANSITIONFLAG_SETUPSCREEN) {
					menuTickHandleCsPlayersBeforeJoining();
				} else if (g_MenuTransitionFlags & MENU_TRANSITIONFLAG_TEAMMISSIONS) {
					// menuTickHandleTeamMissionsBeforeJoining();
				}

				for (i = 0; i < MAX_PLAYERS; i++) {
					if (g_MenuTransitionFlags & MENU_TRANSITIONFLAG_SETUPSCREEN) {
						menuTickHandleCsPlayerJoin(i);
					} else if (g_MenuTransitionFlags & MENU_TRANSITIONFLAG_TEAMMISSIONS) {
						// menuTickHandleTeamMissionsJoin(i);
					}
				}

				g_MpPlayerNum = 0;

				if (g_MenuTransitionFlags & MENU_TRANSITIONFLAG_SETUPSCREEN) {
					menuTickHandleCsPlayersDoneJoining();
				} else if (g_MenuTransitionFlags & MENU_TRANSITIONFLAG_TEAMMISSIONS) {
					// menuTickHandleTeamMissionsDoneJoining();
			}

			}

			g_MenuTransitionFlags = 0;
		} else {
			viBlack(true);
			g_PlayersWithControl[0] = false;
		}
	}

	// If a game file hasn't been selected (ie. just powered on),
	// force the file select menu open
	if (g_FileState == FILESTATE_UNSELECTED && g_Vars.stagenum == STAGE_CITRAINING) {
		g_PlayersWithControl[0] = false;

		if (g_Vars.lvframenum > 30 && g_Vars.tickmode != TICKMODE_CUTSCENE) {
			s32 defaultprofileresult = filemgrTryLoadDefaultProfile(0);

			if (defaultprofileresult == 2) {
				return;
			}

#ifndef PLATFORM_N64
			// a CLI-latched session (--host / --connect) is started from the
			// file select's place (netDedicatedBootTick), and a Reality loaded
			// here would mean that place is never reached: it loads the
			// default Reality itself
			s32 defaultrealityresult = (g_NetHostLatch || g_NetJoinLatch) ? 0 : filemgrTryLoadDefaultReality();
#else
			s32 defaultrealityresult = filemgrTryLoadDefaultReality();
#endif

			if (defaultrealityresult == 1 || filemgrDefaultRealityLoaded()) {
				g_FileState = FILESTATE_SELECTED;
				g_PlayersWithControl[0] = true;
				return;
			}

			if (defaultrealityresult == 2) {
				return;
			}

			g_Menus[0].openinhibit = 0;
			g_Menus[1].openinhibit = 0;
			g_Menus[2].openinhibit = 0;
			g_Menus[3].openinhibit = 0;
			g_Vars.currentplayer->pausemode = PAUSEMODE_UNPAUSED;
			playerPause(MENUROOT_FILEMGR);
			g_FileState = FILESTATE_SELECTED;
		}
	}

	g_Vars.unk000498 = 0;

	if (g_MenuData.count > 0) {
		var8006294c = 1;

		if (g_MenuData.root == MENUROOT_MPSETUP || g_MenuData.root == MENUROOT_4MBMAINMENU || g_MenuData.root == MENUROOT_TEAMMISSIONS) {
			if (g_MenuData.prevmenuroot == MENUROOT_RESET) {
				g_MpSetup.chrslots &= 0xfff0;
			}

			g_MpNumJoined = 0;

			for (i = 0; i < ARRAYCOUNT(g_Menus); i++) {
				if (g_Menus[i].curdialog) {
					g_Menus[i].playernum = g_MpNumJoined++;

					if (g_MenuData.prevmenuroot ==  MENUROOT_RESET) {
						g_MpSetup.chrslots |= (1 << i);
					}
				}
			}

			mpCalculateLockIfLastWinnerOrLoser();
			challengePerformSanityChecks();
		}

		for (i = 0; i < MAX_PLAYERS; i++) {
			g_MpPlayerNum = i;

			if (g_Menus[g_MpPlayerNum].curdialog) {
				if (g_Menus[g_MpPlayerNum].curdialog->definition == &g_MpReadyMenuDialog) {
					g_Vars.unk000498 = 1;
				} else {
					sp340 = false;
				}
			}
		}

		for (i = 0; i < MAX_PLAYERS; i++) {
			g_MpPlayerNum = i;

			if (g_Menus[g_MpPlayerNum].curdialog) {
				// Player has a dialog open - tick it
				s32 prevplayernum = g_Vars.currentplayernum;

				if (g_Menus[g_MpPlayerNum].playernum < PLAYERCOUNT()) {
					setCurrentPlayerNum(g_Menus[g_MpPlayerNum].playernum);
				}

				menuProcessInput();
				setCurrentPlayerNum(prevplayernum);
			} else {
				if (g_MenuData.root == MENUROOT_MPSETUP || g_MenuData.root == MENUROOT_4MBMAINMENU || (g_MenuData.root == MENUROOT_TEAMMISSIONS)) {
					// Check if player is joining the game
					bool canjoin;
					u32 buttons = joyGetButtonsPressedThisFrame(i, 0xffffffff);

					if (g_MenuData.root == MENUROOT_4MBMAINMENU) {
						if (g_Vars.mpsetupmenu == MPSETUPMENU_GENERAL) {
							// Limit to 2 players? But in a roundabout kind of way
							canjoin = true;

							for (j = 0; j < MAX_PLAYERS; j++) {
								if (g_Vars.waitingtojoin[j]) {
									canjoin = false;
								}
							}
						} else {
							// Quick go or advanced setup - limit to 2 players
							canjoin = g_MpNumJoined < 2;
						}
					} else {
						// 8MB - no restrictions on joining
						canjoin = true;
					}

					if (g_BossFile.locktype == MPLOCKTYPE_CHALLENGE) {
						g_PlayerConfigsArray[i].base.team = 0;
					}

					if (canjoin && (buttons & START_BUTTON)) {
						// g_PlayerConfigsArray[i].handicap = 128;

						if (g_Vars.mpsetupmenu == MPSETUPMENU_GENERAL || (g_MenuData.root == MENUROOT_TEAMMISSIONS && g_Vars.mpsetupmenu == MPSETUPMENU_TEAMMISSIONS)) {
							// Joining from a general area such as the Combat
							// Simulator menu. We can't open dialogs for other
							// players here, so they are waiting to join.
#if VERSION >= VERSION_NTSC_1_0
							if (!g_Vars.waitingtojoin[i]) {
								sndStart(var80095200, SFX_EXPLOSION_809A, 0, -1, -1, -1, -1, -1);
							}
							g_Vars.waitingtojoin[i] = true;
#else
							g_Vars.waitingtojoin[i] = true;
							sndStart(var80095200, SFX_EXPLOSION_809A, 0, -1, -1, -1, -1, -1);
#endif

						} else if (g_Vars.mpsetupmenu == MPSETUPMENU_QUICKGO) {
							// Joining from quick go - open Quick Go dialog
							g_MpNumJoined++;

							if (IS4MB()) {
								menuPushRootDialog(&g_MpQuickGo4MbMenuDialog, MENUROOT_4MBMAINMENU);
							} else {
								menuPushRootDialog(&g_MpQuickGoMenuDialog, MENUROOT_MPSETUP);
							}
						} else {
							// Joining from advanced setup
							g_MpNumJoined++;
							mpDecidePlayerMenuAndPush(false, i);
						}
					}

					if ((buttons & START_BUTTON) == 0) {
						if (buttons & B_BUTTON) {
							// No dialog open and pressing B -> no longer
							// waiting to join
							if (g_Vars.mpsetupmenu == MPSETUPMENU_GENERAL) {
								g_Vars.waitingtojoin[i] = false;
							}
						} else if (g_Vars.waitingtojoin[i]) {
							if (g_Vars.mpsetupmenu == MPSETUPMENU_QUICKGO) {
								// Player was waiting to join and we have just
								// reached the quick go layer - open the dialog
								g_Vars.waitingtojoin[i] = false;
								g_MpNumJoined++;

								if (IS4MB()) {
									menuPushRootDialog(&g_MpQuickGo4MbMenuDialog, MENUROOT_4MBMAINMENU);
								} else {
									menuPushRootDialog(&g_MpQuickGoMenuDialog, MENUROOT_MPSETUP);
								}
							} else if (g_Vars.mpsetupmenu == MPSETUPMENU_ADVSETUP || (g_MenuData.root == MENUROOT_TEAMMISSIONS && g_Vars.mpsetupmenu == MPSETUPMENU_TEAMMISSIONS)) {
								// Player was waiting to join and we have just
								// reached the adv setup layer - open the dialog
								g_Vars.waitingtojoin[i] = false;
								g_MpNumJoined++;
								mpDecidePlayerMenuAndPush(false, i);
							}
						}
					}
				} else {
					g_Vars.mpsetupmenu = 0;
					g_Vars.waitingtojoin[i] = false;
				}

				// Note that MPENDSCREEN also refers to coop and anti modes.
				// Handle re-opening the endscreen by pressing B.
				if (g_MenuData.root == MENUROOT_MPENDSCREEN) {
					u32 buttons2 = joyGetButtonsPressedThisFrame(g_PlayerConfigsArray[i].contpad1, 0xffffffff);

					if (buttons2 & B_BUTTON) {
						s32 playernum = -1;
						s32 k;

						for (k = 0; k < PLAYERCOUNT(); k++) {
							if (g_Vars.playerstats[k].mpindex == i) {
								playernum = k;
							}
						}

						if (playernum >= 0) {
							bool handled = false;
							// fojo: the team endscreen is for team missions only.
							// In a Combat Sim match it showed the stage index's
							// mission (index 0, Defection) as completed, then its
							// next-mission dialog. A dedicated Combat Sim server
							// that took the press logged this call just before
							// each of its silent restarts.
							if (g_MissionConfig.isteam && g_Vars.players[playernum]) {
								s32 prevplayernum = g_Vars.currentplayernum;
								setCurrentPlayerNum(playernum);
								printf("menuTick: before endscreenPushTeam (player %d, menuroot %d)\n", playernum, g_MenuData.root);
								endscreenPushTeam();
								setCurrentPlayerNum(prevplayernum);
								handled = true;
							}
							if (!handled) {
								mpPushEndscreenDialog(playernum, i);
							}
						}
					}
				}
			}
		}

		if (sp340 &&
				(g_MenuData.root == MENUROOT_MPSETUP || g_MenuData.root == MENUROOT_4MBMAINMENU)) {
			menuSaveAndRecordPrevMenuRoot(NULL, MENUROOT_MPMATCHSTARTING);
		}
	} else {
		var8006294c = 0;
	}

	if (var8006294c) {
		if (var80062948 == 0 &&
				(g_MenuData.root == MENUROOT_MPSETUP || g_MenuData.root == MENUROOT_4MBMAINMENU || g_MenuData.root == MENUROOT_TEAMMISSIONS)) {
			var80062948 = 1;
			filelistCreate(0, FILETYPE_MPPLAYER);
		}

		if (var80062944) {
			filelistsTick();
		}
	} else {
		if (var80062944 == 1) {
			menuStop();
		}
	}

	g_MpPlayerNum = 0;
	isdialogopen = false;

	for (i = 0; i < ARRAYCOUNT(g_Menus); i++) {
		if (g_Menus[i].curdialog) {
			isdialogopen = true;
		}
	}

	// if there's a dialog open that was opened in the previous frame,
	// handle it here
	if ((g_MenuData.isdialogopen || g_MenuData.prevmenuroot != MENUROOT_RESET) && isdialogopen == false) {
		if ((g_MenuData.root == MENUROOT_MPSETUP || g_MenuData.root == MENUROOT_4MBMAINMENU)
				&& g_MenuData.prevmenuroot == MENUROOT_RESET) {
			if (g_Vars.mpsetupmenu == MPSETUPMENU_GENERAL) {
				g_MenuData.prevmenuroot = MENUROOT_MAINMENU;
				g_MenuData.prevmenudialog = IS4MB() ? &g_CiMenuViaPauseMenuDialog : &g_CiMenuViaPcMenuDialog;
			} else if (IS4MB()) {
				g_MenuData.prevmenuroot = MENUROOT_4MBMAINMENU;
				g_MenuData.prevmenudialog = &g_MainMenu4MbMenuDialog;
			} else {
				g_MenuData.prevmenuroot = MENUROOT_MPSETUP;
				g_MenuData.prevmenudialog = &g_CombatSimulatorMenuDialog;
			}
		}
		if (g_MenuData.root == MENUROOT_TEAMMISSIONS && g_MenuData.prevmenuroot == MENUROOT_RESET) {
			g_MenuData.prevmenuroot = MENUROOT_MAINMENU;
			g_MenuData.prevmenudialog = IS4MB() ? &g_CiMenuViaPauseMenuDialog : &g_CiMenuViaPcMenuDialog;
		}

		if (g_MenuData.prevmenuroot != MENUROOT_RESET) {
			if (g_MenuData.prevmenuroot == MENUROOT_MPMATCHSTARTING) {
				// Match is beginning
				mpStartMatch();
				menuStop();

				if (g_Vars.modifiedfiles & MODFILE_MPSETUP) {
					bossfileSave();
					g_Vars.modifiedfiles &= ~MODFILE_MPSETUP;
				}
			} else if (g_MenuData.prevmenuroot == MENUROOT_MPMATCHENDING) {
				// Match is ending
				s32 playernum = 0;

				if (g_Vars.normmplayerisrunning) {
					func0f0fd548(4);
				}

				for (i = 0; i < MAX_PLAYERS; i++) {
					if (g_MpSetup.chrslots & (1 << i)) {
						// fojo: the team endscreen belongs to team missions. Run for
						// every Combat Sim match it showed stage index 0 (Defection)
						// as completed and then its next-mission dialog, and on a
						// dedicated server it was the last thing logged before each
						// silent restart at game over.
						if (g_MissionConfig.isteam) {
							s32 prevplayernum = g_Vars.currentplayernum;
							printf("menuTick: before endscreenPushTeam (player %d, menuroot %d)\n", i, g_MenuData.prevmenuroot);
							setCurrentPlayerNum(playernum);
							endscreenPushTeam();
							setCurrentPlayerNum(prevplayernum);
							isdialogopen = true;
						}

						if (g_Vars.coopplayernum < 0 && g_Vars.antiplayernum < 0) {
							mpPushEndscreenDialog(playernum, i);
							isdialogopen = true;

							if (g_PlayerConfigsArray[i].fileguid.fileid && g_PlayerConfigsArray[i].fileguid.deviceserial) {
								func0f0fd548(i);
							}
						}

						playernum++;
					}
				}
			} else if (g_MenuData.prevmenuroot == MENUROOT_CHANGINGAGENT) {
				menuChangeReality();
			} else {
				bool startmusic = false;
				menuPushRootDialog(g_MenuData.prevmenudialog, g_MenuData.prevmenuroot);
				isdialogopen = true;

				if (g_MenuData.root == MENUROOT_MPSETUP || g_MenuData.root == MENUROOT_4MBMAINMENU) {
					startmusic = true;
					sndStart(var80095200, SFX_EXPLOSION_8098, 0, -1, -1, -1, -1, -1);
				}

				if (g_MenuData.root == MENUROOT_MAINMENU || g_MenuData.root == MENUROOT_TRAINING) {
					struct trainingdata *dtdata = dtGetData();

					if ((g_Vars.stagenum == STAGE_CITRAINING || g_Vars.stagenum == STAGE_4MBMENU)
							&& ((g_Vars.currentplayer->prop->rooms[0] >= 0x16 && g_Vars.currentplayer->prop->rooms[0] <= 0x19)
								|| g_Vars.currentplayer->prop->rooms[0] == 0x0a
								|| g_Vars.currentplayer->prop->rooms[0] == 0x1e
								|| (dtdata && dtdata->intraining))) {
						startmusic = false;
					} else {
						startmusic = true;
					}
				}

				if (startmusic) {
					musicStartMenu();
				}
			}

			g_MenuData.prevmenudialog = NULL;
			g_MenuData.prevmenuroot = MENUROOT_RESET;
		} else {
			switch (g_MenuData.root) {
			case MENUROOT_MPPAUSE:
				break;
			// HACK: Friends of Joanna: lets treat these as the same
			case MENUROOT_COOPCONTINUE:
			case MENUROOT_MPENDSCREEN:
			case MENUROOT_ENDSCREEN:
				if (g_Vars.normmplayerisrunning) {
					g_MenuTransitionFlags = (MENU_TRANSITIONFLAG_MATCHENDING | MENU_TRANSITIONFLAG_SETUPSCREEN);
				}
				if (g_MissionConfig.isteam) {
					// g_MenuTransitionFlags = (MENU_TRANSITIONFLAG_MATCHENDING | MENU_TRANSITIONFLAG_TEAMMISSIONS);
				}

				if (!g_Vars.mplayerisrunning || (g_Vars.mplayerisrunning && g_MissionConfig.isteam)) {
					endscreenDecideAndPushNextTeam();
				} else if (g_Vars.restartlevel) {
					mainChangeToStage(mainGetStageNum());
				} else {
					mpSetPaused(MPPAUSEMODE_UNPAUSED);
					menuResetToTraining();

				}
				break;
			}
		}
	}

	menuCountDialogs();

	if (g_MenuData.count == 0) {
		if (g_MenuData.nextbg != 255) {
			if (g_MenuData.nextbg != 0) {
				DEBUG_MENU("menuTick: BG TRANSITION (count=0) - bg changing from %d to %d (nextbg=%d->0)\n",
					g_MenuData.bg, g_MenuData.nextbg, g_MenuData.nextbg);
				g_MenuData.bg = g_MenuData.nextbg;
				g_MenuData.nextbg = 0;
				g_MenuData.unk010 = 1.0f - g_MenuData.unk010;
			}
		} else {
			if (g_MenuData.bg != 0) {
				DEBUG_MENU("menuTick: Setting nextbg to 0 (current bg=%d)\n", g_MenuData.bg);
				g_MenuData.nextbg = 0;
			}
		}

		if (g_Vars.currentplayer->gunctrl.gunmemowner == GUNMEMOWNER_INVMENU && g_Vars.stagenum != STAGE_CITRAINING) {
			g_MenuData.unk5d5_01 = true;

			// Only a borrowed buffer is given back. A model holding its own
			// allocation is not the reason the gun cannot have gunmem, and
			// dropping its pointer here would have it allocate another one
			// next frame - memp has no free, so that is a leak per tick as
			// well as the flicker this was fixing.
			if (g_Menus[0].menumodel.allocstart && !g_Menus[0].menumodel.ownsalloc) {
				BRIEFDIAG("menuTick drops borrowed menu[0] model buffer %p (stagenum=0x%02x)",
					(void *)g_Menus[0].menumodel.allocstart, g_Vars.stagenum);
				bgunFreeGunMem();
				g_Menus[0].menumodel.allocstart = NULL;
			}
		}
	}

	g_Vars.paksneededformenu = 0;

	for (i = 0; i < PLAYERCOUNT(); i++) {
		s32 mpindex = -1;

		if (g_Vars.mplayerisrunning) {
			mpindex = g_Vars.playerstats[i].mpindex;
		} else if (i == 0) {
			mpindex = 0;
		}

		if (mpindex >= 0 && g_Vars.players[i]) {
			if (g_MenuData.nextbg != 255U
					|| g_MenuData.bg
					|| g_MenuData.unk5d5_05
					|| g_MenuData.unk5d4
					|| g_Menus[mpindex].curdialog
					|| g_MenuData.bannernum != -1) {
				g_Vars.players[i]->menuisactive = true;
			} else {
				g_Vars.players[i]->menuisactive = false;
			}

			switch (g_MenuData.root) {
			case MENUROOT_ENDSCREEN:
			case MENUROOT_MAINMENU:
			case MENUROOT_MPSETUP:
			case MENUROOT_MPENDSCREEN:
			case MENUROOT_FILEMGR:
			case MENUROOT_BOOTPAKMGR:
			case MENUROOT_4MBFILEMGR:
			case MENUROOT_4MBMAINMENU:
			case MENUROOT_TRAINING:
				if (g_Menus[mpindex].curdialog) {
					g_Vars.paksneededformenu = 0x1f;
				}
				break;
			}

			g_Vars.players[i]->devicesinhibit = 0;

			if ((g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0)
					&& PLAYERCOUNT() >= 2
					&& g_Menus[mpindex].curdialog) {
				g_Vars.players[i]->devicesinhibit = 0
					| DEVICE_NIGHTVISION
					| DEVICE_XRAYSCANNER
					| DEVICE_EYESPY
					| DEVICE_IRSCANNER;
			}
		}
	}

	g_ScaleX = 1;
	g_MenuData.isdialogopen = isdialogopen ? true : false;
}

void menuHandleReturningFromMPMatch(void) {

}
