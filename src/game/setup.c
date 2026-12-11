#include <ultra64.h>
#include <math.h>
#include "constants.h"
#include "game/cheats.h"
#include "game/game_00b820.h"
#include "game/mainmenu.h"
#include "game/setup.h"
#include "game/objectives.h"
#include "game/playerreset.h"
#include "game/botmgr.h"
#include "game/chr.h"
#include "game/chraction.h"
#include "game/chrmgr.h"
#include "game/body.h"
#include "game/prop.h"
#include "game/setuputils.h"
#include "game/atan2f.h"
#include "game/inv.h"
#include "game/playermgr.h"
#include "game/bg.h"
#include "game/stagetable.h"
#include "game/file.h"
#include "game/lv.h"
#include "game/mplayer/scenarios.h"
#include "game/challenge.h"
#include "game/lang.h"
#include "game/mplayer/mplayer.h"
#include "game/pad.h"
#include "game/propobj.h"
#include "bss.h"
#include "lib/args.h"
#include "lib/memp.h"
#include "lib/model.h"
#include "lib/path.h"
#include "lib/rng.h"
#include "lib/mtx.h"
#include "lib/ailist.h"
#include "lib/anim.h"
#include "lib/collision.h"
#ifndef PLATFORM_N64
#include "editspawn.h"
#endif
#include "data.h"
#include "types.h"
#ifndef PLATFORM_N64
#include <string.h>
#include "system.h"
#include "game/terrain.h"
#endif

s32 g_SetupCurMpLocation;

struct tvscreen var80061a80 = {
	g_TvCmdlist00, // cmdlist
	0,           // offset
	0xffff,      // pause60
	0,           // tconfig
	0,           // rot
	1,           // xscale
	0,           // xscalefrac
	0,           // xscaleinc
	1,           // xscaleold
	1,           // xscalenew
	1,           // yscale
	0,           // yscalefrac
	0,           // yscaleinc
	1,           // yscaleold
	1,           // yscalenew
	0.5,         // xmid
	0,           // xmidfrac
	0,           // xmidinc
	0.5,         // xmidold
	0.5,         // xmidnew
	0.5,         // ymid
	0,           // ymidfrac
	0,           // ymidinc
	0.5,         // ymidold
	0.5,         // ymidnew
	0xff,        // red
	0xff,        // redold
	0xff,        // rednew
	0xff,        // green
	0xff,        // greenold
	0xff,        // greennew
	0xff,        // blue
	0xff,        // blueold
	0xff,        // bluenew
	0xff,        // alpha
	0xff,        // alphaold
	0xff,        // alphanew
	1,           // colfrac
	0,           // colinc
};

struct tvscreen var80061af4 = {
	var8006aaa0, // cmdlist
	0,           // offset
	0xffff,      // pause60
	0,           // tconfig
	0,           // rot
	1,           // xscale
	0,           // xscalefrac
	0,           // xscaleinc
	1,           // xscaleold
	1,           // xscalenew
	1,           // yscale
	0,           // yscalefrac
	0,           // yscaleinc
	1,           // yscaleold
	1,           // yscalenew
	0.5,         // xmid
	0,           // xmidfrac
	0,           // xmidinc
	0.5,         // xmidold
	0.5,         // xmidnew
	0.5,         // ymid
	0,           // ymidfrac
	0,           // ymidinc
	0.5,         // ymidold
	0.5,         // ymidnew
	0xff,        // red
	0xff,        // redold
	0xff,        // rednew
	0xff,        // green
	0xff,        // greenold
	0xff,        // greennew
	0xff,        // blue
	0xff,        // blueold
	0xff,        // bluenew
	0xff,        // alpha
	0xff,        // alphaold
	0xff,        // alphanew
	1,           // colfrac
	0,           // colinc
};

struct tvscreen var80061b68 = {
	var8006aae4, // cmdlist
	0,           // offset
	0xffff,      // pause60
	0,           // tconfig
	0,           // rot
	1,           // xscale
	0,           // xscalefrac
	0,           // xscaleinc
	1,           // xscaleold
	1,           // xscalenew
	1,           // yscale
	0,           // yscalefrac
	0,           // yscaleinc
	1,           // yscaleold
	1,           // yscalenew
	0.5,         // xmid
	0,           // xmidfrac
	0,           // xmidinc
	0.5,         // xmidold
	0.5,         // xmidnew
	0.5,         // ymid
	0,           // ymidfrac
	0,           // ymidinc
	0.5,         // ymidold
	0.5,         // ymidnew
	0xff,        // red
	0xff,        // redold
	0xff,        // rednew
	0xff,        // green
	0xff,        // greenold
	0xff,        // greennew
	0xff,        // blue
	0xff,        // blueold
	0xff,        // bluenew
	0xff,        // alpha
	0xff,        // alphaold
	0xff,        // alphanew
	1,           // colfrac
	0,           // colinc
};

u32 var80061bdc = 0x00000000;
f32 g_DoorScale = 1;
u32 var80061be4 = 0x00000000;
u32 var80061be8 = 0x00000000;
u32 var80061bec = 0x00000000;

void propsReset(void)
{
	s32 i;

	for (i = 0; i < ARRAYCOUNT(g_Lifts); i++) {
		g_Lifts[i] = NULL;
	}

	g_MaxWeaponSlots = 50;
#ifndef PLATFORM_N64
	g_NumEnemiesKilled = 0;

	// A gun in a chr's hand holds its slot for as long as she lives, so 50
	// arms 50 chrs, or 25 with a gun in each hand. Where the stage has room
	// for chrs to be made as it runs (editspawnReserve, which is none in
	// netplay), there are two more guns for each of them.
	g_MaxWeaponSlots += 2 * editspawnReserve(g_Vars.stagenum);
#endif
	g_MaxHatSlots = 10;
	g_MaxAmmoCrates = 20;
	g_MaxDebrisSlots = 15;
	g_MaxProjectiles = IS4MB() ? 20 : 100;
	g_MaxEmbedments = IS4MB() ? 40 : 80;

	if (g_Vars.stagenum >= STAGE_TITLE) {
		g_MaxWeaponSlots = 0;
		g_MaxHatSlots = 0;
		g_MaxAmmoCrates = 0;
		g_MaxDebrisSlots = 0;
		g_MaxProjectiles = 0;
		g_MaxEmbedments = 0;
	}

	setupReset0f00cc8c();
	setupResetProxyMines();

	g_AlarmTimer = 0;
	g_AlarmAudioHandle = NULL;
	g_AlarmSpeakerWeight = 64;

	g_GasReleaseTimer240 = 0;
	g_GasReleasing = false;
	g_GasPos.x = 0;
	g_GasPos.y = 0;
	g_GasPos.z = 0;
	g_GasLastCough60 = 0;
	g_GasSoundTimer240 = 0;
	g_GasAudioHandle = NULL;

	g_CountdownTimerOff = COUNTDOWNTIMERREASON_AI;
	g_CountdownTimerRunning = false;
	g_CountdownTimerValue60 = 0;

	g_PlayersDetonatingMines = 0;
	g_TintedGlassEnabled = false;

	if (g_MaxWeaponSlots == 0) {
		g_WeaponSlots = NULL;
	} else {
		g_WeaponSlots = mempAlloc(ALIGN16(g_MaxWeaponSlots * sizeof(struct weaponobj)), MEMPOOL_STAGE);

		for (i = 0; i < g_MaxWeaponSlots; i++) {
			g_WeaponSlots[i].base.prop = NULL;
		}

		g_NextWeaponSlot = 0;
	}

	if (g_MaxHatSlots == 0) {
		g_HatSlots = NULL;
	} else {
		g_HatSlots = mempAlloc(ALIGN16(g_MaxHatSlots * sizeof(struct hatobj)), MEMPOOL_STAGE);

		for (i = 0; i < g_MaxHatSlots; i++) {
			g_HatSlots[i].base.prop = NULL;
		}

		g_NextHatSlot = 0;
	}

	if (g_MaxAmmoCrates == 0) {
		g_AmmoCrates = NULL;
	} else {
		g_AmmoCrates = mempAlloc(ALIGN16(g_MaxAmmoCrates * sizeof(struct ammocrateobj)), MEMPOOL_STAGE);

		for (i = 0; i < g_MaxAmmoCrates; i++) {
			g_AmmoCrates[i].base.prop = NULL;
		}
	}

	if (g_MaxDebrisSlots == 0) {
		g_DebrisSlots = NULL;
	} else {
		g_DebrisSlots = mempAlloc(ALIGN16(g_MaxDebrisSlots * sizeof(struct defaultobj)), MEMPOOL_STAGE);

		for (i = 0; i < g_MaxDebrisSlots; i++) {
			g_DebrisSlots[i].prop = NULL;
		}
	}

	if (g_MaxProjectiles == 0) {
		g_Projectiles = NULL;
	} else {
		g_Projectiles = mempAlloc(ALIGN16(g_MaxProjectiles * sizeof(struct projectile)), MEMPOOL_STAGE);

		for (i = 0; i < g_MaxProjectiles; i++) {
			g_Projectiles[i].flags = PROJECTILEFLAG_FREE;
		}
	}

	if (g_MaxEmbedments == 0) {
		g_Embedments = NULL;
	} else {
		g_Embedments = mempAlloc(ALIGN16(g_MaxEmbedments * sizeof(struct embedment)), MEMPOOL_STAGE);

		for (i = 0; i < g_MaxEmbedments; i++) {
			g_Embedments[i].flags = EMBEDMENTFLAG_FREE;
		}
	}

	g_LiftDoors = NULL;
	g_PadlockedDoors = NULL;
	g_SafeItems = NULL;
	g_LinkedScenery = NULL;
	g_BlockedPaths = NULL;

	g_EmbedProp = NULL;
	g_EmbedHitPart = -1;
	g_CctvWaitScale = 1;
	g_CctvDamageRxScale = 1;
	g_AutogunAccuracyScale = 1;
	g_AutogunDamageTxScale = 1;
	g_AutogunDamageRxScale = 1;
	g_AmmoQuantityScale = 1;

	g_MaxThrownLaptops = g_Vars.normmplayerisrunning ? 12 : PLAYERCOUNT();

	g_ThrownLaptops = mempAlloc(ALIGN16(g_MaxThrownLaptops * sizeof(struct autogunobj)), MEMPOOL_STAGE);
	g_ThrownLaptopBeams = mempAlloc(ALIGN16(g_MaxThrownLaptops * sizeof(struct beam)), MEMPOOL_STAGE);

	for (i = 0; i < g_MaxThrownLaptops; i++) {
		g_ThrownLaptops[i].base.prop = NULL;
	}
}

void setupCreateLiftDoor(struct linkliftdoorobj *link)
{
	link->next = g_LiftDoors;
	g_LiftDoors = link;
}

void setupCreatePadlockedDoor(struct padlockeddoorobj *link)
{
	link->next = g_PadlockedDoors;
	g_PadlockedDoors = link;
}

void setupCreateSafeItem(struct safeitemobj *link)
{
	link->next = g_SafeItems;
	g_SafeItems = link;
}

void setupCreateConditionalScenery(struct linksceneryobj *link)
{
	link->next = g_LinkedScenery;
	g_LinkedScenery = link;
}

void setupCreateBlockedPath(struct blockedpathobj *blockedpath)
{
	blockedpath->next = g_BlockedPaths;
	g_BlockedPaths = blockedpath;
}

void setupReset0f00cc8c(void)
{
	struct tvscreen tmp1;
	struct tvscreen tmp2;
	struct tvscreen tmp3;

	tmp1 = var80061a80;
	var8009ce98 = tmp1;

	tmp2 = var80061af4;
	var8009cf10 = tmp2;

	tmp3 = var80061b68;
	var8009cf88 = tmp3;
}

void setupResetProxyMines(void)
{
	s32 i;

	for (i = 0; i < ARRAYCOUNT(g_Proxies); i++) {
		g_Proxies[i] = NULL;
	}
}

s32 setupCountCommandType(u32 type)
{
	struct defaultobj *obj = (struct defaultobj *)g_StageSetup.props;
	s32 count = 0;

	if (obj) {
		while (obj->type != OBJTYPE_END) {
			if (obj->type == (u8)type) {
				count++;
			}

			obj = (struct defaultobj *)((u32 *)obj + setupGetCmdLength((u32 *)obj));
		}
	}

	return count;
}

void setupCreateObject(struct defaultobj *obj, s32 cmdindex)
{
	f32 f0;
	s32 modelnum;
	struct pad pad;
	Mtxf mtx;
	struct coord centre;
	f32 scale;
	struct coord pos;
	RoomNum rooms[8];
	struct prop *prop2;
	u32 flag40;
	u32 stack;
	struct chrdata *chr;
	struct prop *prop;

	modelnum = obj->modelnum;
	setupLoadModeldef(modelnum);
	scale = obj->extrascale * (1.0f / 256.0f);

	if (g_Vars.normmplayerisrunning || g_Vars.lvmpbotlevel) {
		obj->hidden2 |= OBJH2FLAG_CANREGEN;
	}

	if (obj->flags & OBJFLAG_INSIDEANOTHEROBJ) {
		if (obj->type == OBJTYPE_WEAPON) {
			func0f08ae0c((struct weaponobj *)obj, g_ModelStates[modelnum].modeldef);
		} else {
			objInitWithModelDef(obj, g_ModelStates[modelnum].modeldef);
		}

		modelSetScale(obj->model, obj->model->scale * scale);
		return;
	}

	if (obj->flags & OBJFLAG_ASSIGNEDTOCHR) {
		chr = chrFindByLiteralId(obj->pad);

		if (chr && chr->prop && chr->model) {
			if (obj->type == OBJTYPE_WEAPON) {
				prop = func0f08ae0c((struct weaponobj *)obj, g_ModelStates[modelnum].modeldef);
			} else {
				prop = objInitWithModelDef(obj, g_ModelStates[modelnum].modeldef);
			}

			modelSetScale(obj->model, obj->model->scale * scale);
			propReparent(prop, chr->prop);
		}
	} else {
		if (obj->pad < 0) {
			if (obj->type == OBJTYPE_WEAPON) {
				func0f08ae0c((struct weaponobj *)obj, g_ModelStates[modelnum].modeldef);
			} else {
				objInitWithModelDef(obj, g_ModelStates[modelnum].modeldef);
			}

			modelSetScale(obj->model, obj->model->scale * scale);
			return;
		}

		padUnpack(obj->pad, PADFIELD_POS | PADFIELD_LOOK | PADFIELD_UP | PADFIELD_BBOX | PADFIELD_ROOM, &pad);

		if (pad.room > 0) {
			mtx00016d58(&mtx, 0, 0, 0, -pad.look.x, -pad.look.y, -pad.look.z, pad.up.x, pad.up.y, pad.up.z);

			pos.x = pad.pos.x;
			pos.y = pad.pos.y;
			pos.z = pad.pos.z;

			rooms[0] = pad.room;
			rooms[1] = -1;

			if (!padHasBboxData(obj->pad)) {
				if (obj->flags & OBJFLAG_00000002) {
					centre.x = pad.pos.x;
					centre.y = pad.pos.y;
					centre.z = pad.pos.z;
				} else {
					centre.x = pad.pos.x;
					centre.y = pad.pos.y;
					centre.z = pad.pos.z;
				}
			} else {
				padGetCentre(obj->pad, &centre);
				centre.x += (pad.bbox.ymin - pad.bbox.ymax) * 0.5f * pad.up.x;
				centre.y += (pad.bbox.ymin - pad.bbox.ymax) * 0.5f * pad.up.y;
				centre.z += (pad.bbox.ymin - pad.bbox.ymax) * 0.5f * pad.up.z;
			}

			if (obj->type == OBJTYPE_WEAPON) {
				prop2 = func0f08ae0c((struct weaponobj *)obj, g_ModelStates[modelnum].modeldef);
			} else {
				prop2 = objInitWithAutoModel(obj);
			}

			if (padHasBboxData(obj->pad)) {
				struct modelrodata_bbox *bbox = objFindBboxRodata(obj);

				if (bbox != NULL) {
					f32 xscale = 1.0f;
					f32 yscale = 1.0f;
					f32 zscale = 1.0f;
					f32 minscale;
					f32 maxscale;

					flag40 = OBJFLAG_YTOPADBOUNDS;

					if (obj->flags & OBJFLAG_XTOPADBOUNDS) {
						if (bbox->xmin < bbox->xmax) {
							if (obj->flags & OBJFLAG_00000002) {
								xscale = (pad.bbox.xmax - pad.bbox.xmin) / ((bbox->xmax - bbox->xmin) * obj->model->scale);
							} else {
								xscale = (pad.bbox.xmax - pad.bbox.xmin) / ((bbox->xmax - bbox->xmin) * obj->model->scale);
							}
						}
					}

					if (obj->flags & flag40) {
						if (bbox->ymin < bbox->ymax) {
							if (obj->flags & OBJFLAG_00000002) {
								zscale = (pad.bbox.zmax - pad.bbox.zmin) / ((bbox->ymax - bbox->ymin) * obj->model->scale);
							} else {
								yscale = (pad.bbox.ymax - pad.bbox.ymin) / ((bbox->ymax - bbox->ymin) * obj->model->scale);
							}
						}
					}

					if (obj->flags & OBJFLAG_ZTOPADBOUNDS) {
						if (bbox->zmin < bbox->zmax) {
							if (obj->flags & OBJFLAG_00000002) {
								yscale = (pad.bbox.ymax - pad.bbox.ymin) / ((bbox->zmax - bbox->zmin) * obj->model->scale);
							} else {
								zscale = (pad.bbox.zmax - pad.bbox.zmin) / ((bbox->zmax - bbox->zmin) * obj->model->scale);
							}
						}
					}

					minscale = xscale;

					if (yscale < minscale) {
						minscale = yscale;
					}

					if (zscale < minscale) {
						minscale = zscale;
					}

					maxscale = xscale;

					if (yscale > maxscale) {
						maxscale = yscale;
					}

					if (zscale > maxscale) {
						maxscale = zscale;
					}

					if ((obj->flags & OBJFLAG_XTOPADBOUNDS) == 0) {
						if (obj->flags & OBJFLAG_00000002) {
							if (bbox->xmax == bbox->xmin) {
								xscale = maxscale;
							}
						} else if (bbox->xmax == bbox->xmin) {
							xscale = maxscale;
						}
					}

					if ((u32)(obj->flags & flag40) == 0) {
						if (obj->flags & OBJFLAG_00000002) {
							if (bbox->ymax == bbox->ymin) {
								zscale = maxscale;
							}
						} else if (bbox->ymax == bbox->ymin) {
							yscale = maxscale;
						}
					}

					if ((obj->flags & OBJFLAG_ZTOPADBOUNDS) == 0) {
						if (obj->flags & OBJFLAG_00000002) {
							if (bbox->zmax == bbox->zmin) {
								yscale = maxscale;
							}
						} else if (bbox->zmax == bbox->zmin) {
							zscale = maxscale;
						}
					}

					xscale /= maxscale;
					yscale /= maxscale;
					zscale /= maxscale;

					if (xscale <= 0.000001f || yscale <= 0.000001f || zscale <= 0.000001f) {
						xscale = yscale = zscale = 1;
					}

					mtx00015e24(xscale, &mtx);
					mtx00015e80(yscale, &mtx);
					mtx00015edc(zscale, &mtx);

					modelSetScale(obj->model, obj->model->scale * maxscale);
				}
			}

			modelSetScale(obj->model, obj->model->scale * scale);
			mtx00015f04(obj->model->scale, &mtx);

			if (obj->flags2 & OBJFLAG2_DONTPAUSE) {
				prop2->flags |= PROPFLAG_DONTPAUSE;
			}

			if (obj->flags & OBJFLAG_00000002) {
				func0f06ab60(obj, &pos, &mtx, rooms, &centre);
			} else {
				func0f06a730(obj, &pos, &mtx, rooms, &centre);
			}

			if (obj->hidden & OBJHFLAG_00008000) {
				propActivateThisFrame(prop2);
			} else {
				propActivate(prop2);
			}

			propEnable(prop2);
		}
	}
}

/**
 * Assigns a weapon to its home.
 *
 * Its home is a chr's hand or a pad, as defined in the stage's setup file.
 *
 * The Marquis of Queensbury Rules (everyone unarmed) and Enemy Rockets cheats
 * are implemented here.
 */
void setupPlaceWeapon(struct weaponobj *weapon, s32 cmdindex)
{
	if (weapon->base.flags & OBJFLAG_ASSIGNEDTOCHR) {
		u32 stack[2];
		struct chrdata *chr = chrFindByLiteralId(weapon->base.pad);

		if (chr && chr->prop && chr->model) {
			if (cheatIsActive(CHEAT_MARQUIS)) {
				// NTSC 1.0 and newer simplifies the Marquis logic
#if VERSION >= VERSION_NTSC_1_0
				weapon->base.flags &= ~OBJFLAG_DEACTIVATED;
				weapon->base.flags |= OBJFLAG_WEAPON_AICANNOTUSE;
				modelmgrLoadProjectileModeldefs(weapon->weaponnum);
				func0f08b25c(weapon, chr);
#else
				if (g_Vars.stagenum == STAGE_INVESTIGATION
						&& lvGetDifficulty() == DIFF_PA
						&& weapon->weaponnum == WEAPON_K7AVENGER) {
					modelmgrLoadProjectileModeldefs(weapon->weaponnum);
					func0f08b25c(weapon, chr);
				} else if (g_Vars.stagenum == STAGE_ATTACKSHIP) {
					weapon->base.flags &= ~OBJFLAG_DEACTIVATED;
					weapon->base.flags |= OBJFLAG_WEAPON_AICANNOTUSE;
					modelmgrLoadProjectileModeldefs(weapon->weaponnum);
					func0f08b25c(weapon, chr);
				} else {
					weapon->weaponnum = WEAPON_NONE;
				}
#endif
			} else {
				if (cheatIsActive(CHEAT_ENEMYROCKETS)) {
					switch (weapon->weaponnum) {
					case WEAPON_FALCON2:
					case WEAPON_FALCON2_SILENCER:
					case WEAPON_FALCON2_SCOPE:
					case WEAPON_MAGSEC4:
					case WEAPON_MAULER:
					case WEAPON_PHOENIX:
					case WEAPON_DY357MAGNUM:
					case WEAPON_DY357LX:
					case WEAPON_CMP150:
					case WEAPON_CYCLONE:
					case WEAPON_CALLISTO:
					case WEAPON_RCP120:
					case WEAPON_LAPTOPGUN:
					case WEAPON_DRAGON:
					case WEAPON_AR34:
					case WEAPON_SUPERDRAGON:
					case WEAPON_SHOTGUN:
					case WEAPON_REAPER:
					case WEAPON_SNIPERRIFLE:
					case WEAPON_FARSIGHT:
					case WEAPON_DEVASTATOR:
					case WEAPON_ROCKETLAUNCHER:
					case WEAPON_SLAYER:
					case WEAPON_COMBATKNIFE:
					case WEAPON_CROSSBOW:
					case WEAPON_TRANQUILIZER:
					case WEAPON_GRENADE:
					case WEAPON_NBOMB:
					case WEAPON_TIMEDMINE:
					case WEAPON_PROXIMITYMINE:
					case WEAPON_REMOTEMINE:
						weapon->weaponnum = WEAPON_ROCKETLAUNCHER;
						weapon->base.modelnum = MODEL_CHRDYROCKET;
						weapon->base.extrascale = 256;
						break;
					case WEAPON_K7AVENGER:
						// Don't replace the K7 guard's weapon in Investigation
						// because it would make an objective impossible.
						// @bug: It's still replaced on PD mode difficulty.
						if (g_Vars.stagenum != STAGE_INVESTIGATION || lvGetDifficulty() != DIFF_PA) {
							weapon->weaponnum = WEAPON_ROCKETLAUNCHER;
							weapon->base.modelnum = MODEL_CHRDYROCKET;
							weapon->base.extrascale = 256;
						}
						break;
					}
				}

				modelmgrLoadProjectileModeldefs(weapon->weaponnum);
				func0f08b25c(weapon, chr);
			}
		}
	} else {
		bool createweapon = true;

		if (g_Vars.normmplayerisrunning || g_Vars.lvmpbotlevel) {
			struct mpweapon *mpweapon;
			s32 locationindex;

			g_SetupCurMpLocation = -1;

			switch (weapon->weaponnum) {
			case WEAPON_MPLOCATION00:
			case WEAPON_MPLOCATION01:
			case WEAPON_MPLOCATION02:
			case WEAPON_MPLOCATION03:
			case WEAPON_MPLOCATION04:
			case WEAPON_MPLOCATION05:
			case WEAPON_MPLOCATION06:
			case WEAPON_MPLOCATION07:
			case WEAPON_MPLOCATION08:
			case WEAPON_MPLOCATION09:
			case WEAPON_MPLOCATION10:
			case WEAPON_MPLOCATION11:
			case WEAPON_MPLOCATION12:
			case WEAPON_MPLOCATION13:
			case WEAPON_MPLOCATION14:
			case WEAPON_MPLOCATION15:
				locationindex = weapon->weaponnum - WEAPON_MPLOCATION00;
				mpweapon = mpGetMpWeaponByLocation(locationindex);
				g_SetupCurMpLocation = locationindex;
				weapon->weaponnum = mpweapon->weaponnum;
				weapon->base.modelnum = mpweapon->model;
				weapon->base.extrascale = mpweapon->extrascale;
				createweapon = mpweapon->hasweapon;

				if (mpweapon->weaponnum == WEAPON_MPSHIELD) {
					struct shieldobj *shield = (struct shieldobj *)weapon;
					shield->base.modelnum = MODEL_CHRSHIELD;
					shield->base.type = OBJTYPE_SHIELD;
					shield->base.flags |= OBJFLAG_01000000 | OBJFLAG_INVINCIBLE;
					shield->base.flags2 |= OBJFLAG2_IMMUNETOEXPLOSIONS | OBJFLAG2_IMMUNETOGUNFIRE;
					shield->initialamount = 1;
					shield->amount = 1;
					setupCreateObject(&shield->base, cmdindex);
					createweapon = false;
				}
				break;
			}
		}

		if (weapon->weaponnum != WEAPON_NONE && createweapon) {
			modelmgrLoadProjectileModeldefs(weapon->weaponnum);
			setupCreateObject(&weapon->base, cmdindex);
		}
	}
}

void setupCreateHat(struct hatobj *hat, s32 cmdindex)
{
	if (hat->base.flags & OBJFLAG_ASSIGNEDTOCHR) {
		struct chrdata *chr = chrFindByLiteralId(hat->base.pad);

		if (chr && chr->prop && chr->model) {
			hatAssignToChr(hat, chr);
		}
	} else {
		setupCreateObject(&hat->base, cmdindex);
	}
}

void setupCreateKey(struct keyobj *key, s32 cmdindex)
{
	setupCreateObject(&key->base, cmdindex);
}

void setupCreateMine(struct mineobj *mine, s32 cmdindex)
{
	mine->base.type = OBJTYPE_WEAPON;

	setupCreateObject(&mine->base, cmdindex);

	if (g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0) {
		mine->base.hidden = (mine->base.hidden & 0x0fffffff) | (2 << 28);
	}

	mine->base.prop->forcetick = true;
}

void setupCreateCctv(struct cctvobj *cctv, s32 cmdindex)
{
	struct defaultobj *obj = &cctv->base;

	setupCreateObject(obj, cmdindex);

	if (cctv->lookatpadnum >= 0) {
		struct coord lenspos;
		union modelrodata *lens = modelGetPartRodata(obj->model->definition, MODELPART_CCTV_CASING);
		struct pad pad;
		f32 xdiff;
		f32 ydiff;
		f32 zdiff;

		padUnpack(cctv->lookatpadnum, PADFIELD_POS, &pad);

		lenspos.x = lens->position.pos.x;
		lenspos.y = lens->position.pos.y;
		lenspos.z = lens->position.pos.z;

		mtx00016208(obj->realrot, &lenspos);

		lenspos.x += obj->prop->pos.x;
		lenspos.y += obj->prop->pos.y;
		lenspos.z += obj->prop->pos.z;

		xdiff = lenspos.x - pad.pos.x;
		ydiff = lenspos.y - pad.pos.y;
		zdiff = lenspos.z - pad.pos.z;

		if (ydiff) {
			// empty
		}

		mtx00016d58(&cctv->camrotm, 0.0f, 0.0f, 0.0f, xdiff, ydiff, zdiff, 0.0f, 1.0f, 0.0f);
		mtx00015f04(obj->model->scale, &cctv->camrotm);

		cctv->toleft = 0;
		cctv->yleft = *(s32 *)&cctv->yleft * M_BADTAU / 65536.0f;
		cctv->yright = *(s32 *)&cctv->yright * M_BADTAU / 65536.0f;
		cctv->yspeed = 0.0f;
		cctv->ymaxspeed = *(s32 *)&cctv->ymaxspeed * M_BADTAU / 65536.0f;
		cctv->maxdist = *(s32 *)&cctv->maxdist;
		cctv->yrot = cctv->yleft;

		cctv->yzero = atan2f(xdiff, zdiff);
		cctv->xzero = M_BADTAU - atan2f(ydiff, sqrtf(xdiff * xdiff + zdiff * zdiff));

		if (xdiff || zdiff) {
			// empty
		}

		cctv->seebondtime60 = 0;
	}
}

void setupCreateAutogun(struct autogunobj *autogun, s32 cmdindex)
{
	setupCreateObject(&autogun->base, cmdindex);

	autogun->maxspeed = *(s32 *)&autogun->maxspeed * PALUPF(M_BADTAU) / 65536.0f;
	autogun->aimdist = *(s32 *)&autogun->aimdist * 100.0f / 65536.0f;
	autogun->ymaxleft = *(s32 *)&autogun->ymaxleft * M_BADTAU / 65536.0f;
	autogun->ymaxright = *(s32 *)&autogun->ymaxright * M_BADTAU / 65536.0f;

	autogun->firecount = 0;
	autogun->lastseebond60 = -1;
	autogun->lastaimbond60 = -1;
	autogun->allowsoundframe = -1;
	autogun->yrot = 0;
	autogun->yspeed = 0;
	autogun->yzero = 0;
	autogun->xrot = 0;
	autogun->xspeed = 0;
	autogun->xzero = 0;
	autogun->barrelspeed = 0;
	autogun->barrelrot = 0;
	autogun->beam = mempAlloc(ALIGN16(sizeof(struct beam)), MEMPOOL_STAGE);
	autogun->beam->age = -1;
	autogun->firing = false;
	autogun->ammoquantity = 255;
	autogun->shotbondsum = 0;

	if (autogun->targetpad >= 0) {
		u32 stack1;
		f32 xdiff;
		f32 ydiff;
		f32 zdiff;
		u32 stack2;
		struct pad pad;

		padUnpack(autogun->targetpad, PADFIELD_POS, &pad);

		xdiff = pad.pos.x - autogun->base.prop->pos.x;
		ydiff = pad.pos.y - autogun->base.prop->pos.y;
		zdiff = pad.pos.z - autogun->base.prop->pos.z;

		autogun->yzero = atan2f(xdiff, zdiff);
		autogun->xzero = atan2f(ydiff, sqrtf(xdiff * xdiff + zdiff * zdiff));
	} else if (autogun->base.modelnum == MODEL_CETROOFGUN) {
		// Deep Sea roofgun
		autogun->xzero = -1.5705462694168f;
	}
}

void setupCreateHangingMonitors(struct hangingmonitorsobj *monitors, s32 cmdindex)
{
	setupCreateObject(&monitors->base, cmdindex);
}

void setupCreateSingleMonitor(struct singlemonitorobj *monitor, s32 cmdindex)
{
	u32 stack[2];

	monitor->screen = var8009ce98;
	tvscreenSetImageByNum(&monitor->screen, monitor->imagenum);

	// In GE, monitors with a negative pad are hanging TVs which attach to a
	// hangingmonitors object, which is actually just the mount. In PD, hanging
	// monitors do not exist in the setup files so this code is unused.
	if (monitor->base.pad < 0 && (monitor->base.flags & OBJFLAG_INSIDEANOTHEROBJ) == 0) {
		s32 modelnum = monitor->base.modelnum;
		struct defaultobj *owner = (struct defaultobj *)setupGetCmdByIndex(cmdindex + monitor->owneroffset);
		struct prop *prop;
		f32 scale;
		struct coord spa4;
		Mtxf sp64;
		Mtxf sp24;

		setupLoadModeldef(modelnum);

		scale = monitor->base.extrascale * (1.0f / 256.0f);

		if (g_Vars.normmplayerisrunning || g_Vars.lvmpbotlevel) {
			monitor->base.hidden2 |= OBJH2FLAG_CANREGEN;
		}

		prop = objInitWithAutoModel(&monitor->base);
		monitor->base.embedment = embedmentAllocate();

		if (prop && monitor->base.embedment) {
			monitor->base.hidden |= OBJHFLAG_EMBEDDED;
			modelSetScale(monitor->base.model, monitor->base.model->scale * scale);
			monitor->base.model->attachedtomodel = owner->model;

			if (monitor->ownerpart == MODELPART_0000) {
				monitor->base.model->attachedtonode = modelGetPart(owner->model->definition, MODELPART_0000);
			} else if (monitor->ownerpart == MODELPART_0001) {
				monitor->base.model->attachedtonode = modelGetPart(owner->model->definition, MODELPART_0001);
			} else if (monitor->ownerpart == MODELPART_0002) {
				monitor->base.model->attachedtonode = modelGetPart(owner->model->definition, MODELPART_0002);
			} else {
				monitor->base.model->attachedtonode = modelGetPart(owner->model->definition, MODELPART_0003);
			}

			propReparent(prop, owner->prop);
			mtx4LoadXRotation(0.3664608001709f, &sp64);
			mtx00015f04(monitor->base.model->scale / owner->model->scale, &sp64);
			modelGetRootPosition(monitor->base.model, &spa4);

			spa4.x = -spa4.x;
			spa4.y = -spa4.y;
			spa4.z = -spa4.z;

			mtx4LoadTranslation(&spa4, &sp24);
			mtx00015be4(&sp64, &sp24, &monitor->base.embedment->matrix);
		}
	} else {
		setupCreateObject(&monitor->base, cmdindex);
	}

	if (monitor->base.prop && (monitor->base.flags & OBJFLAG_MONITOR_RENDERPOSTBG)) {
		monitor->base.prop->flags |= PROPFLAG_RENDERPOSTBG;
	}
}

void setupCreateMultiMonitor(struct multimonitorobj *monitor, s32 cmdindex)
{
	monitor->screens[0] = var8009ce98;
	tvscreenSetImageByNum(&monitor->screens[0], monitor->imagenums[0]);

	monitor->screens[1] = var8009ce98;
	tvscreenSetImageByNum(&monitor->screens[1], monitor->imagenums[1]);

	monitor->screens[2] = var8009ce98;
	tvscreenSetImageByNum(&monitor->screens[2], monitor->imagenums[2]);

	monitor->screens[3] = var8009ce98;
	tvscreenSetImageByNum(&monitor->screens[3], monitor->imagenums[3]);

	setupCreateObject(&monitor->base, cmdindex);
}

s32 setupGetPortalByPad(s32 padnum)
{
	f32 mult;
	struct coord centre;
	struct coord coord;
	u32 stack;
	struct pad pad;

	padGetCentre(padnum, &centre);
	padUnpack(padnum, PADFIELD_BBOX | PADFIELD_UP, &pad);

	mult = (pad.bbox.ymax - pad.bbox.ymin) * 0.5f + 10;

	coord.x = pad.up.x * mult + centre.x;
	coord.y = pad.up.y * mult + centre.y;
	coord.z = pad.up.z * mult + centre.z;

	centre.x = centre.x - pad.up.x * mult;
	centre.y = centre.y - pad.up.y * mult;
	centre.z = centre.z - pad.up.z * mult;

	return bgFindPortalBetweenPositions(&centre, &coord);
}

s32 setupGetPortalByDoorPad(s32 padnum)
{
	f32 mult;
	struct coord centre;
	struct coord coord;
	u32 stack;
	struct pad pad;

	padGetCentre(padnum, &centre);
	padUnpack(padnum, PADFIELD_BBOX | PADFIELD_NORMAL, &pad);

	mult = (pad.bbox.xmax - pad.bbox.xmin) * 0.5f + 10;

	coord.x = pad.normal.x * mult + centre.x;
	coord.y = pad.normal.y * mult + centre.y;
	coord.z = pad.normal.z * mult + centre.z;

	centre.x = centre.x - pad.normal.x * mult;
	centre.y = centre.y - pad.normal.y * mult;
	centre.z = centre.z - pad.normal.z * mult;

	return bgFindPortalBetweenPositions(&centre, &coord);
}

void setupCreateDoor(struct doorobj *door, s32 cmdindex)
{
	f32 scale;
	s32 modelnum = door->base.modelnum;
	s32 portalnum = -1;
	struct pad pad;

	setupLoadModeldef(modelnum);

	if (door->doorflags & DOORFLAG_ROTATEDPAD) {
		padRotateForDoor(door->base.pad);
	}

	if (door->base.flags & OBJFLAG_DOOR_HASPORTAL) {
		portalnum = setupGetPortalByDoorPad(door->base.pad);
	}

	padUnpack(door->base.pad, PADFIELD_POS | PADFIELD_LOOK | PADFIELD_UP | PADFIELD_NORMAL | PADFIELD_BBOX | PADFIELD_ROOM, &pad);

	if (g_DoorScale != 1) {
		pad.bbox.xmin *= g_DoorScale;
		pad.bbox.xmax *= g_DoorScale;

		// If the door has a portal, adjust the pad's bbox to match the portal's dimensions
		if (portalnum >= 0) {
			struct portalmetric *ptr = &g_PortalMetrics[portalnum];
			f32 f0 = pad.pos.f[0] * ptr->normal.f[0] + pad.pos.f[1] * ptr->normal.f[1] + pad.pos.f[2] * ptr->normal.f[2];
			f32 min = ptr->min;
			struct coord sp150;
			f0 = (f0 - min) * (g_DoorScale - 1);

			sp150.x = ptr->normal.x * f0;
			sp150.y = ptr->normal.y * f0;
			sp150.z = ptr->normal.z * f0;

			f0 = sp150.f[0] * pad.normal.f[0] + sp150.f[1] * pad.normal.f[1] + sp150.f[2] * pad.normal.f[2];
			pad.bbox.xmin += f0;
			pad.bbox.xmax += f0;

			f0 = sp150.f[0] * pad.up.f[0] + sp150.f[1] * pad.up.f[1] + sp150.f[2] * pad.up.f[2];
			pad.bbox.ymin += f0;
			pad.bbox.ymax += f0;

			f0 = sp150.f[0] * pad.look.f[0] + sp150.f[1] * pad.look.f[1] + sp150.f[2] * pad.look.f[2];
			pad.bbox.zmin += f0;
			pad.bbox.zmax += f0;
		}

		// Write the modified bbox into the pad file data
		padCopyBboxFromPad(door->base.pad, &pad);
	}

	if (pad.room > 0) {
		Mtxf sp110;
		struct prop *prop;
		s32 siblingcmdindex;
		struct coord pos;
		RoomNum rooms[8];
		Mtxf finalmtx;
		struct coord centre;
		Mtxf zrotmtx;
		struct coord sp54;
		f32 xscale;
		f32 yscale;
		f32 zscale;
		struct modelrodata_bbox *bbox;

		bbox = modeldefFindBboxRodata(g_ModelStates[modelnum].modeldef);

		mtx00016d58(&sp110, 0, 0, 0,
				-pad.look.x, -pad.look.y, -pad.look.z,
				pad.up.x, pad.up.y, pad.up.z);
		mtx4LoadXRotation(1.5705462694168f, &finalmtx);
		mtx4LoadZRotation(1.5705462694168f, &zrotmtx);
		mtx4MultMtx4InPlace(&zrotmtx, &finalmtx);
		mtx4MultMtx4InPlace(&sp110, &finalmtx);

		padGetCentre(door->base.pad, &centre);

		xscale = (pad.bbox.ymax - pad.bbox.ymin) / (bbox->xmax - bbox->xmin);
		yscale = (pad.bbox.zmax - pad.bbox.zmin) / (bbox->ymax - bbox->ymin);
		zscale = (pad.bbox.xmax - pad.bbox.xmin) / (bbox->zmax - bbox->zmin);

		if (xscale <= 0.000001f || yscale <= 0.000001f || zscale <= 0.000001f) {
			xscale = yscale = zscale = 1;
		}

		mtx00015e24(xscale, &finalmtx);
		mtx00015e80(yscale, &finalmtx);
		mtx00015edc(zscale, &finalmtx);

		pos.x = pad.pos.x;
		pos.y = pad.pos.y;
		pos.z = pad.pos.z;

		rooms[0] = pad.room;
		rooms[1] = -1;

		if (door->doortype == DOORTYPE_VERTICAL || door->doortype == DOORTYPE_FALLAWAY) {
			sp54.x = pad.look.f[0] * (pad.bbox.zmax - pad.bbox.zmin);
			sp54.y = pad.look.f[1] * (pad.bbox.zmax - pad.bbox.zmin);
			sp54.z = pad.look.f[2] * (pad.bbox.zmax - pad.bbox.zmin);
		} else {
			sp54.x = pad.up.f[0] * (pad.bbox.ymin - pad.bbox.ymax);
			sp54.y = pad.up.f[1] * (pad.bbox.ymin - pad.bbox.ymax);
			sp54.z = pad.up.f[2] * (pad.bbox.ymin - pad.bbox.ymax);
		}

		// These values are stored in the setup files as integers, but at
		// runtime they are floats. Hence reading a "float" as an integer,
		// converting it to a float and writing it back to the same property.
		door->maxfrac = *(s32 *) &door->maxfrac / 65536.0f;
		door->perimfrac = *(s32 *) &door->perimfrac / 65536.0f;
		door->accel = PALUPF(*(s32 *) &door->accel) / 65536000.0f;
		door->decel = PALUPF(*(s32 *) &door->decel) / 65536000.0f;
		door->maxspeed = PALUPF(*(s32 *) &door->maxspeed) / 65536.0f;

		// The sibling door is stored as a relative command number,
		// but at runtime it's a pointer.
		if (door->sibling) {
			siblingcmdindex = *(s32 *) &door->sibling + cmdindex;
			door->sibling = (struct doorobj *) setupGetCmdByIndex(siblingcmdindex);
		}

		prop = doorInit(door, &pos, &finalmtx, rooms, &sp54, &centre);

		if (door->base.flags & OBJFLAG_DOOR_HASPORTAL) {
			door->portalnum = portalnum;

			if (door->portalnum >= 0 && door->frac == 0) {
				doorDeactivatePortal(door);
			}
		}

		if (door->base.model) {
			scale = xscale;

			if (yscale > scale) {
				scale = yscale;
			}

			if (zscale > scale) {
				scale = zscale;
			}

			modelSetScale(door->base.model, door->base.model->scale * scale);
		}

		propActivate(prop);
		propEnable(prop);
	} else {
		door->base.prop = NULL;
	}
}

void setupCreateHov(struct defaultobj *obj, struct hov *hov)
{
	hov->bobycur = 0;
	hov->bobytarget = 0;
	hov->bobyspeed = 0;
	hov->yrot = atan2f(obj->realrot[2][0], obj->realrot[2][2]);
	hov->bobpitchcur = 0;
	hov->bobpitchtarget = 0;
	hov->bobpitchspeed = 0;
	hov->bobrollcur = 0;
	hov->bobrolltarget = 0;
	hov->bobrollspeed = 0;
	hov->groundpitch = 0;
	hov->y = 0;
	hov->ground = 0;
	hov->prevframe60 = -1;
	hov->prevgroundframe60 = -1;
}

void setupLoadBriefing(s32 stagenum, u8 *buffer, s32 bufferlen, struct briefing *briefing)
{
	if (stagenum < STAGE_TITLE) {
		s32 stageindex = stageGetIndex(stagenum);
		struct defaultobj *start;
		// s32, not u16: stage file ids become mod-tagged (owner in the high
		// 16 bits) once stageGetFileId lands, and a u16 here would drop the
		// owner between the stage table and fileLoadToAddr.
		s32 setupfilenum;
		s32 setupfilesize;
		struct objective *objective;
		struct briefingobj *briefingobj;
		s32 i;
		u8 *langbuffer;
		s32 langbufferlen;
		struct stagesetup *setup;

		if (stageindex < 0) {
			stageindex = 0;
		}

		setupfilenum = g_Stages[stageindex].setupfileid;
#ifdef PLATFORM_N64 // bug?
		g_LoadType = LOADTYPE_LANG;
#else
		g_LoadType = LOADTYPE_SETUP;
#endif

		fileLoadToAddr(setupfilenum, FILELOADMETHOD_DEFAULT, buffer, bufferlen);

		setup = (struct stagesetup *)buffer;
		setupfilesize = fileGetLoadedSize(setupfilenum);
		langbuffer = &buffer[setupfilesize];
		langbufferlen = bufferlen - setupfilesize;

		briefing->langbank = langGetLangBankIndexFromStagenum(stagenum);

		langLoadToAddr(briefing->langbank, langbuffer, langbufferlen);

		start = (struct defaultobj *)((uintptr_t)setup + (uintptr_t)setup->props);

		if (start != NULL) {
			struct defaultobj *obj;
			s32 wanttype = BRIEFINGTYPE_TEXT_PA;

			if (lvGetDifficulty() == DIFF_A) {
				wanttype = BRIEFINGTYPE_TEXT_A;
			}

			if (lvGetDifficulty() == DIFF_SA) {
				wanttype = BRIEFINGTYPE_TEXT_SA;
			}

			for (i = 0; (u32)(i < ARRAYCOUNT(briefing->objectivenames)); i++) {
				briefing->objectivenames[i] = 0;
			}

			briefing->briefingtextnum = L_MISC_042; // "No briefing for this mission"

			obj = start;

			while (obj->type != OBJTYPE_END) {
				if (1);
				switch (obj->type) {
				case OBJTYPE_BRIEFING:
					briefingobj = (struct briefingobj *) obj;

					if (briefingobj->type == BRIEFINGTYPE_TEXT_PA) {
						briefing->briefingtextnum = briefingobj->text;
					}

					if (briefingobj->type == wanttype) {
						briefing->briefingtextnum = briefingobj->text;
					}
					break;
				case OBJTYPE_BEGINOBJECTIVE:
					objective = (struct objective *) obj;

					if (objective->index < 7U) {
						briefing->objectivenames[objective->index] = objective->text;
						briefing->objectivedifficulties[objective->index] = objective->difficulties;
					}
					break;
				}

				obj = (struct defaultobj *)((u32 *)obj + setupGetCmdLength((u32 *)obj));
			}
		}
	}
}

#ifndef PLATFORM_N64
/**
 * intro: pad_objects (INTROCMD_PADOBJECTS). One plain object on every pad from
 * a first pad to the stage's last.
 *
 * Returns the next pad_objects command at or after cmd, or NULL. Every intro
 * command has a fixed length, in words. If a pad_object_sizes command comes
 * before it, *sizes is that command, else NULL. *baked is whether its
 * objects are to be baked into the terrain: a pad_objects_baked came before
 * it, there are sizes to make boxes from, and the stage is a terrain stage.
 *
 * tickets is which of the pads are this command's: every pad holds a ticket
 * from 0 to 99 (setupPadObjectTicket), and the command has the ones from
 * tickets[0] up to but not tickets[1]. A pad_objects_share before it gives
 * it that many, starting where the last share stopped, which is what
 * *claimed keeps count of from one call to the next. With no share it has
 * every ticket not yet shared out: all of them, in a setup that uses none.
 */
static f32 setupPadObjectFrac(u32 seed, u32 padnum, u32 which);

/**
 * A pad a waypoint stands on is the route finder's, and holds no ticket:
 * pad_objects never puts anything on one. The pads file says which those
 * are; this reads it once a stage and keeps a flag a pad.
 */
static s32 setupPadGetWaypoint(s32 padnum)
{
	static s16 *nums = NULL; // by pad: its waypoint's number plus one, or 0
	static void *numsfor = NULL;
	static s32 numnums = 0;
	struct padsfileheader *header = (struct padsfileheader *) g_StageSetup.padfiledata;

	if (!header) {
		return -1;
	}

	if (numsfor != header) {
		struct waypoint *waypoints = (struct waypoint *) ((uintptr_t) header + header->waypointsoffset);
		s32 i;

		if (nums) {
			sysMemFree(nums);
		}

		numsfor = header;
		numnums = header->numpads;
		nums = sysMemZeroAlloc(sizeof(s16) * (numnums > 0 ? numnums : 1));

		for (i = 0; nums && header->waypointsoffset && waypoints[i].padnum >= 0 && i < 32766; i++) {
			if (waypoints[i].padnum < numnums) {
				nums[waypoints[i].padnum] = i + 1;
			}
		}
	}

	return nums && padnum >= 0 && padnum < numnums ? nums[padnum] - 1 : -1;
}

static bool setupPadIsWaypoint(s32 padnum)
{
	return setupPadGetWaypoint(padnum) >= 0;
}

// Set once the waypoints' links have been cut to fit what is baked in.
static void *g_SetupWaypointsPrunedFor = NULL;

/**
 * Whether a pad is in one of the sets pad_objects_on names. Before the
 * waypoints have been pruned, which is when the pools are being sized, every
 * waypoint's pad counts as open: too many is the safe way to be wrong there.
 */
static bool setupPadIsInSet(s32 padnum, s32 set)
{
	s32 waypoint = setupPadGetWaypoint(padnum);

	if (set == PADSET_OPEN) {
		if (waypoint < 0) {
			return false;
		}

		if (g_SetupWaypointsPrunedFor != g_StageSetup.padfiledata || !g_StageSetup.waypoints) {
			return true;
		}

		return g_StageSetup.waypoints[waypoint].neighbours[0] >= 0;
	}

	return waypoint < 0;
}

/** A pad's ticket, 0 to 99. */
static s32 setupPadObjectTicket(s32 padnum)
{
	s32 ticket = (s32) (setupPadObjectFrac(0x51a7e, padnum, 7) * 100.0f);

	return ticket > 99 ? 99 : ticket;
}

#define PADBAKE_BOX   1 // pad_objects_baked: a box the size it was given
#define PADBAKE_SHAPE 2 // pad_objects_baked_shape: the model's own shape, as ground

// *baked comes back as 0 or one of those two, and *set as the set of pads
// the command uses. claimed is how many tickets have been shared out so
// far, apart for each set and apart for baked commands [0] and objects [1].
// How many words each intro command takes, by command number.
static const u8 g_IntroCmdLengths[] = { 3, 4, 4, 8, 2, 2, 10, 3, 2, 3, 3, 2, 1, 6, 8, 1, 2, 1, 2, 4, 4 };

/**
 * How many words an intro command takes, or 0 for one this build does not
 * know, where a walker has to stop and not guess.
 */
s32 setupIntroCmdLength(s32 cmd)
{
	if (cmd < 0 || cmd >= ARRAYCOUNT(g_IntroCmdLengths)) {
		return 0;
	}

	return g_IntroCmdLengths[cmd];
}

static s32 *setupFindPadObjects(s32 *cmd, s32 **sizes, bool *baked, s32 claimed[2][2], s32 tickets[2], s32 *set)
{
	s32 *mysizes = NULL;
	s32 askedbaked = 0;
	s32 share = -1;
	s32 myset = PADSET_SCATTER;

	if (sizes) {
		*sizes = NULL;
	}

	if (baked) {
		*baked = false;
	}

	while (cmd && *cmd != INTROCMD_END) {
		if (*cmd == INTROCMD_PADOBJECTS) {
			if (sizes) {
				*sizes = mysizes;
			}

			{
				s32 isbaked = mysizes && terrainIsActive() ? askedbaked : 0;
				s32 *mine = &claimed[isbaked ? 0 : 1][myset];

				if (baked) {
					*baked = isbaked;
				}

				*set = myset;
				tickets[0] = *mine;
				tickets[1] = 100;

				if (share >= 0) {
					tickets[1] = *mine + share > 100 ? 100 : *mine + share;
					*mine = tickets[1];
				}
			}

			return cmd;
		}

		if (*cmd == INTROCMD_PADOBJECTSON) {
			myset = cmd[1] == PADSET_OPEN ? PADSET_OPEN : PADSET_SCATTER;
		}

		if (*cmd == INTROCMD_PADOBJECTSSHARE) {
			share = cmd[1] < 0 ? 0 : cmd[1];
		}

		if (*cmd == INTROCMD_PADOBJECTSIZES) {
			mysizes = cmd;
		}

		if (*cmd == INTROCMD_PADOBJECTSBAKED) {
			askedbaked = PADBAKE_BOX;
		}

		if (*cmd == INTROCMD_PADOBJECTSBAKEDSHAPE) {
			askedbaked = PADBAKE_SHAPE;
		}

		if (setupIntroCmdLength(*cmd) == 0) {
			return NULL; // not a command this build knows: stop, do not guess
		}

		cmd += setupIntroCmdLength(*cmd);
	}

	return NULL;
}

/**
 * How many objects the stage's pad_objects commands will make, so the model
 * and prop pools are sized for them. numpads is passed in because this runs
 * before the pads are prepared. Baked ones are not objects.
 */
static s32 setupCountPadObjects(s32 numpads)
{
	bool baked;
	s32 claimed[2][2] = { { 0, 0 }, { 0, 0 } };
	s32 tickets[2];
	s32 set;
	s32 *cmd = setupFindPadObjects(g_StageSetup.intro, NULL, &baked, claimed, tickets, &set);
	s32 count = 0;
	s32 padnum;

	while (cmd) {
		if (!baked && cmd[2] >= 0 && cmd[2] < numpads) {
			for (padnum = cmd[2]; padnum < numpads; padnum++) {
				s32 ticket = setupPadObjectTicket(padnum);

				if (ticket >= tickets[0] && ticket < tickets[1] && setupPadIsInSet(padnum, set)) {
					count++;
				}
			}
		}

		cmd = setupFindPadObjects(cmd + 6, NULL, &baked, claimed, tickets, &set);
	}

	return count;
}

/**
 * pad_object_sizes: a number from 0 up to 1 that depends only on the seed,
 * the pad and which of the three sizes is being picked. Not the game's rng:
 * that would give every machine in a net game different sizes.
 */
static f32 setupPadObjectFrac(u32 seed, u32 padnum, u32 which)
{
	u32 h = (seed * 0x9e3779b1u) ^ ((padnum + 0x7f4a7c15u) * 0x85ebca6bu) ^ ((which + 1) * 0xc2b2ae35u);

	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	h *= 0x846ca68bu;
	h ^= h >> 16;

	return (h >> 8) / 16777216.0f;
}

/**
 * Make one pad object at a given size. setupCreateObject can only stretch a
 * model to a box the pad itself carries, so this is the part of it that
 * does that, with the box coming from the command.
 */
static void setupCreateSizedPadObject(struct defaultobj *obj, f32 width, f32 height, f32 length)
{
	struct modelrodata_bbox *bbox;
	struct prop *prop;
	struct pad pad;
	struct coord pos;
	struct coord centre;
	RoomNum rooms[2];
	Mtxf mtx;
	f32 xscale = 1.0f;
	f32 yscale = 1.0f;
	f32 zscale = 1.0f;
	f32 maxscale;
	f32 base;
	f32 ground;
	u32 fall;
	s32 i;

	setupLoadModeldef(obj->modelnum);
	padUnpack(obj->pad, PADFIELD_POS | PADFIELD_LOOK | PADFIELD_UP | PADFIELD_ROOM, &pad);

	if (pad.room <= 0) {
		return;
	}

	prop = objInitWithAutoModel(obj);

	if (!prop || !obj->model) {
		return;
	}

	mtx00016d58(&mtx, 0, 0, 0, -pad.look.x, -pad.look.y, -pad.look.z, pad.up.x, pad.up.y, pad.up.z);

	bbox = objFindBboxRodata(obj);

	if (bbox && bbox->xmin < bbox->xmax && bbox->ymin < bbox->ymax && bbox->zmin < bbox->zmax) {
		xscale = width / ((bbox->xmax - bbox->xmin) * obj->model->scale);
		yscale = height / ((bbox->ymax - bbox->ymin) * obj->model->scale);
		zscale = length / ((bbox->zmax - bbox->zmin) * obj->model->scale);
	}

	maxscale = xscale;

	if (yscale > maxscale) {
		maxscale = yscale;
	}

	if (zscale > maxscale) {
		maxscale = zscale;
	}

	if (maxscale > 0.000001f) {
		xscale /= maxscale;
		yscale /= maxscale;
		zscale /= maxscale;
	}

	if (xscale <= 0.000001f || yscale <= 0.000001f || zscale <= 0.000001f) {
		xscale = yscale = zscale = 1;
		maxscale = 1;
	}

	mtx00015e24(xscale, &mtx);
	mtx00015e80(yscale, &mtx);
	mtx00015edc(zscale, &mtx);

	modelSetScale(obj->model, obj->model->scale * maxscale);
	mtx00015f04(obj->model->scale, &mtx);

	// stand it on the lowest ground under its footprint, or, where its pad
	// is on something baked into the terrain, on top of that
	base = pad.pos.y;

	if (terrainGetGroundAt(pad.pos.x, pad.pos.z, &ground)) {
		f32 surface = ground;

		base = ground;
		terrainGetSurfaceAt(pad.pos.x, pad.pos.z, &surface);

		if (surface > ground + 1.0f) {
			base = surface;
		}

		for (i = 0; i < 4 && surface <= ground + 1.0f; i++) {
			f32 x = pad.pos.x + ((i & 1) ? width : -width) * 0.5f;
			f32 z = pad.pos.z + ((i & 2) ? length : -length) * 0.5f;

			if (terrainGetGroundAt(x, z, &ground) && ground < base) {
				base = ground;
			}
		}
	}

	pos.x = pad.pos.x;
	pos.y = pad.pos.y;
	pos.z = pad.pos.z;

	centre.x = pad.pos.x;
	centre.y = base;
	centre.z = pad.pos.z;

	rooms[0] = pad.room;
	rooms[1] = -1;

	// OBJFLAG_FALL would drop it onto the ground under its middle, which
	// leaves a wide one hanging over a slope. It is put back afterwards for
	// whatever else reads it.
	fall = obj->flags & OBJFLAG_FALL;
	obj->flags &= ~OBJFLAG_FALL;
	func0f06a730(obj, &pos, &mtx, rooms, &centre);
	obj->flags |= fall;

	propActivate(prop);
	propEnable(prop);
}

/**
 * pad_objects_baked: what setupCreateSizedPadObject would have made, as a
 * box in the terrain and nothing else. Same footprint, turned the way the
 * pad faces, standing on the lowest ground under it.
 */
static bool setupBakePadObject(s32 padnum, f32 width, f32 height, f32 length)
{
	struct pad pad;
	f32 xz[4][2];
	f32 fx;
	f32 fz;
	f32 len;
	f32 base;
	f32 ground;
	s32 i;

	padUnpack(padnum, PADFIELD_POS | PADFIELD_LOOK, &pad);

	// the pad's look, flat: length runs along it and width across it
	fx = pad.look.x;
	fz = pad.look.z;
	len = sqrtf(fx * fx + fz * fz);

	if (len < 0.001f) {
		fx = 0.0f;
		fz = 1.0f;
	} else {
		fx /= len;
		fz /= len;
	}

	for (i = 0; i < 4; i++) {
		f32 w = (i == 0 || i == 3 ? -width : width) * 0.5f;
		f32 l = (i < 2 ? -length : length) * 0.5f;

		xz[i][0] = pad.pos.x + w * fz + l * fx;
		xz[i][1] = pad.pos.z - w * fx + l * fz;
	}

	base = pad.pos.y;

	if (terrainGetGroundAt(pad.pos.x, pad.pos.z, &ground)) {
		base = ground;

		for (i = 0; i < 4; i++) {
			if (terrainGetGroundAt(xz[i][0], xz[i][1], &ground) && ground < base) {
				base = ground;
			}
		}
	}

	return terrainBakeBox(xz, base, base + height);
}

/**
 * The triangles of a model as it stands when nothing is moving it, in its
 * own units. A model is a tree of nodes; the ones that draw hold a display
 * list and the vertices it draws from, measured from the nearest position
 * node above them, and a position node is measured from the one above it.
 *
 * Writes three corners a triangle to out, up to max triangles, and returns
 * how many there are; with out NULL it only counts. Where a model has the
 * same part at several levels of detail, only the nearest one is taken.
 */
static s32 setupWalkModelDl(Gfx *gdl, Vtx *vertices, struct coord *offset, struct coord *out, s32 max, s32 n)
{
	struct coord loaded[16];
	s32 guard = 0;
	s32 k;

	memset(loaded, 0, sizeof(loaded));

	// the same reading of these commands as bgTestHitOnObj's
	for (; gdl->dma.cmd != G_ENDDL && guard < 20000; gdl++, guard++) {
		if (gdl->dma.cmd == G_VTX) {
			s32 first = gdl->bytes[GFX_W0_BYTE(1)] & 0xf;
			s32 count = (((u32) gdl->bytes[GFX_W0_BYTE(1)] >> 4) & 0xf) + 1;
			uintptr_t at = (gdl->words.w1 & 1) ? (UNSEGADDR(gdl->words.w1) & 0xffffff) : gdl->words.w1 - (uintptr_t) vertices;
			Vtx *vtx = (Vtx *) ((uintptr_t) vertices + at);

			for (k = 0; k < count && first + k < 16; k++) {
				loaded[first + k].x = vtx[k].x + offset->x;
				loaded[first + k].y = vtx[k].y + offset->y;
				loaded[first + k].z = vtx[k].z + offset->z;
			}
		} else if (gdl->dma.cmd == G_TRI1 || gdl->dma.cmd == G_TRI4) {
			s32 tris[4][3];
			s32 numtris = 1;

			if (gdl->dma.cmd == G_TRI1) {
				tris[0][0] = gdl->tri.tri.v[GFX_TRI_VTX(0)] / 10;
				tris[0][1] = gdl->tri.tri.v[GFX_TRI_VTX(1)] / 10;
				tris[0][2] = gdl->tri.tri.v[GFX_TRI_VTX(2)] / 10;
			} else {
				tris[0][0] = gdl->tri4.x1; tris[0][1] = gdl->tri4.y1; tris[0][2] = gdl->tri4.z1;
				tris[1][0] = gdl->tri4.x2; tris[1][1] = gdl->tri4.y2; tris[1][2] = gdl->tri4.z2;
				tris[2][0] = gdl->tri4.x3; tris[2][1] = gdl->tri4.y3; tris[2][2] = gdl->tri4.z3;
				tris[3][0] = gdl->tri4.x4; tris[3][1] = gdl->tri4.y4; tris[3][2] = gdl->tri4.z4;
				numtris = 4;
			}

			for (k = 0; k < numtris; k++) {
				if (tris[k][0] == 0 && tris[k][1] == 0 && tris[k][2] == 0) {
					break; // an empty slot ends a packet of four
				}

				if (out && n < max) {
					out[n * 3 + 0] = loaded[tris[k][0] & 0xf];
					out[n * 3 + 1] = loaded[tris[k][1] & 0xf];
					out[n * 3 + 2] = loaded[tris[k][2] & 0xf];
				}

				n++;
			}
		}
	}

	return n;
}

static s32 setupWalkModelNodes(struct modelnode *node, struct coord *offset, struct coord *out, s32 max, s32 n, s32 depth)
{
	for (; node && depth < 32; node = node->next) {
		struct modelnode *child = node->child;
		struct coord childoffset = *offset;

		switch (node->type & 0xff) {
		case MODELNODETYPE_POSITION:
			childoffset.x += node->rodata->position.pos.x;
			childoffset.y += node->rodata->position.pos.y;
			childoffset.z += node->rodata->position.pos.z;
			break;
		case MODELNODETYPE_DISTANCE:
			// one level of detail of several: the one seen from nearest
			child = node->rodata->distance.near <= 0.0f ? node->rodata->distance.target : NULL;
			break;
		case MODELNODETYPE_TOGGLE:
			child = node->rodata->toggle.target;
			break;
		case MODELNODETYPE_DL:
			{
				struct modelrodata_dl *dl = &node->rodata->dl;

				// where func0f0849dc finds a node's lists and vertices
				if (dl->opagdl && dl->vertices) {
					n = setupWalkModelDl((Gfx *) ((uintptr_t) dl->colours + ((uintptr_t) UNSEGADDR(dl->opagdl) & 0xffffff)),
							dl->vertices, offset, out, max, n);
				}

				if (dl->xlugdl && dl->vertices) {
					n = setupWalkModelDl((Gfx *) ((uintptr_t) dl->colours + ((uintptr_t) UNSEGADDR(dl->xlugdl) & 0xffffff)),
							dl->vertices, offset, out, max, n);
				}
			}
			break;
		}

		if (child) {
			n = setupWalkModelNodes(child, &childoffset, out, max, n, depth + 1);
		}
	}

	return n;
}

#define PADSHAPE_CELLS 12                   // across the shape, each way
#define PADSHAPE_SIDE  (PADSHAPE_CELLS + 3) // heights each way: a ring of ground round it

/**
 * pad_objects_baked_shape: bake a model into the terrain as ground.
 *
 * The model is stretched to the size given and looked at from straight
 * above: a square of heights is laid over it, and each is the ground there
 * raised by the height of the model's highest point there. Where there is
 * no model the height is the ground's. So the shape lies along the ground
 * it is on. The heights are then made into tiles the way the terrain's
 * own are, two triangles a square, which the terrain files as floor or wall
 * by how steep they come out.
 *
 * So the shape is the model's top and nothing under it: an overhang is
 * filled in down to the ground, and the edge of the model runs down to the
 * terrain round it in one square's width. It is the model as a mound.
 */
static bool setupBakePadShape(s32 modelnum, s32 padnum, f32 width, f32 height, f32 length)
{
	struct modeldef *modeldef;
	struct coord zero = { 0.0f, 0.0f, 0.0f };
	struct coord *tris;
	struct coord *points;
	struct coord min;
	struct coord max;
	struct pad pad;
	f32 top[PADSHAPE_SIDE][PADSHAPE_SIDE];
	f32 ys[PADSHAPE_SIDE][PADSHAPE_SIDE];
	f32 xs[PADSHAPE_SIDE][PADSHAPE_SIDE];
	f32 zs[PADSHAPE_SIDE][PADSHAPE_SIDE];
	f32 fx;
	f32 fz;
	f32 len;
	f32 ground;
	s32 numtris;
	s32 numpoints = 0;
	bool ok;
	s32 i;
	s32 s;
	s32 t;

	if (modelnum < 0 || modelnum >= NUM_MODELS) {
		return false;
	}

	setupLoadModeldef(modelnum);
	modeldef = g_ModelStates[modelnum].modeldef;

	if (!modeldef || !modeldef->rootnode) {
		return false;
	}

	numtris = setupWalkModelNodes(modeldef->rootnode, &zero, NULL, 0, 0, 0);

	if (numtris <= 0) {
		return false;
	}

	tris = sysMemAlloc(sizeof(struct coord) * 3 * numtris);
	points = sysMemAlloc(sizeof(struct coord) * 3 * 2 * (PADSHAPE_SIDE - 1) * (PADSHAPE_SIDE - 1));

	if (!tris || !points) {
		if (tris) sysMemFree(tris);
		if (points) sysMemFree(points);
		return false;
	}

	setupWalkModelNodes(modeldef->rootnode, &zero, tris, numtris, 0, 0);

	min = max = tris[0];

	for (i = 1; i < numtris * 3; i++) {
		if (tris[i].x < min.x) min.x = tris[i].x;
		if (tris[i].y < min.y) min.y = tris[i].y;
		if (tris[i].z < min.z) min.z = tris[i].z;
		if (tris[i].x > max.x) max.x = tris[i].x;
		if (tris[i].y > max.y) max.y = tris[i].y;
		if (tris[i].z > max.z) max.z = tris[i].z;
	}

	if (max.x - min.x < 1.0f || max.y - min.y < 1.0f || max.z - min.z < 1.0f) {
		sysMemFree(tris);
		sysMemFree(points);
		return false;
	}

	// The model's highest point over each height of the square, as a share
	// of its full height; under 0 where it has nothing. Height s is at
	// (s - 1) / PADSHAPE_CELLS of the way across, so 0 and the last are
	// outside the model on either side.
	for (s = 0; s < PADSHAPE_SIDE; s++) {
		for (t = 0; t < PADSHAPE_SIDE; t++) {
			top[s][t] = -1.0f;
		}
	}

	for (i = 0; i < numtris; i++) {
		f32 u[3];
		f32 v[3];
		f32 h[3];
		f32 area;
		s32 s0 = PADSHAPE_SIDE;
		s32 s1 = -1;
		s32 t0 = PADSHAPE_SIDE;
		s32 t1 = -1;
		s32 k;

		for (k = 0; k < 3; k++) {
			u[k] = (tris[i * 3 + k].x - min.x) / (max.x - min.x) * PADSHAPE_CELLS + 1.0f;
			v[k] = (tris[i * 3 + k].z - min.z) / (max.z - min.z) * PADSHAPE_CELLS + 1.0f;
			h[k] = (tris[i * 3 + k].y - min.y) / (max.y - min.y);

			if ((s32) floorf(u[k]) < s0) s0 = (s32) floorf(u[k]);
			if ((s32) ceilf(u[k]) > s1) s1 = (s32) ceilf(u[k]);
			if ((s32) floorf(v[k]) < t0) t0 = (s32) floorf(v[k]);
			if ((s32) ceilf(v[k]) > t1) t1 = (s32) ceilf(v[k]);
		}

		area = (u[1] - u[0]) * (v[2] - v[0]) - (u[2] - u[0]) * (v[1] - v[0]);

		if (area > -0.0001f && area < 0.0001f) {
			continue; // seen edge on from above
		}

		if (s0 < 0) s0 = 0;
		if (t0 < 0) t0 = 0;
		if (s1 > PADSHAPE_SIDE - 1) s1 = PADSHAPE_SIDE - 1;
		if (t1 > PADSHAPE_SIDE - 1) t1 = PADSHAPE_SIDE - 1;

		for (s = s0; s <= s1; s++) {
			for (t = t0; t <= t1; t++) {
				// how much of each corner this height is: all three from 0 to 1 inside
				f32 w1 = ((s - u[0]) * (v[2] - v[0]) - (u[2] - u[0]) * (t - v[0])) / area;
				f32 w2 = ((u[1] - u[0]) * (t - v[0]) - (s - u[0]) * (v[1] - v[0])) / area;
				f32 w0 = 1.0f - w1 - w2;

				if (w0 >= -0.001f && w1 >= -0.001f && w2 >= -0.001f) {
					f32 here = w0 * h[0] + w1 * h[1] + w2 * h[2];

					if (here > top[s][t]) {
						top[s][t] = here;
					}
				}
			}
		}
	}

	sysMemFree(tris);

	// where each height is in the world: the same footprint a box would
	// have, turned the way the pad faces
	padUnpack(padnum, PADFIELD_POS | PADFIELD_LOOK, &pad);

	fx = pad.look.x;
	fz = pad.look.z;
	len = sqrtf(fx * fx + fz * fz);

	if (len < 0.001f) {
		fx = 0.0f;
		fz = 1.0f;
	} else {
		fx /= len;
		fz /= len;
	}

	for (s = 0; s < PADSHAPE_SIDE; s++) {
		for (t = 0; t < PADSHAPE_SIDE; t++) {
			f32 w = ((f32) (s - 1) / PADSHAPE_CELLS - 0.5f) * width;
			f32 l = ((f32) (t - 1) / PADSHAPE_CELLS - 0.5f) * length;

			xs[s][t] = pad.pos.x + w * fz + l * fx;
			zs[s][t] = pad.pos.z - w * fx + l * fz;
		}
	}

	// Each height is the ground there with the model's height on top, so
	// the shape lies along a slope the way the ground does and no part of
	// it is left in the air or buried.
	for (s = 0; s < PADSHAPE_SIDE; s++) {
		for (t = 0; t < PADSHAPE_SIDE; t++) {
			ground = pad.pos.y;
			terrainGetGroundAt(xs[s][t], zs[s][t], &ground);

			ys[s][t] = ground;

			if (top[s][t] >= 0.0f) {
				ys[s][t] += top[s][t] * height;
			}
		}
	}

	// a square with any of the model in it becomes two triangles, split the
	// way the terrain splits its cells
	for (s = 0; s + 1 < PADSHAPE_SIDE; s++) {
		for (t = 0; t + 1 < PADSHAPE_SIDE; t++) {
			static const s32 corners[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };

			if (top[s][t] < 0.0f && top[s + 1][t] < 0.0f && top[s][t + 1] < 0.0f && top[s + 1][t + 1] < 0.0f) {
				continue;
			}

			for (i = 0; i < 6; i++) {
				s32 cs = s + corners[i][0];
				s32 ct = t + corners[i][1];

				points[numpoints].x = xs[cs][ct];
				points[numpoints].y = ys[cs][ct];
				points[numpoints].z = zs[cs][ct];
				numpoints++;
			}
		}
	}

	ok = numpoints > 0 && terrainBakeTriangles(points, numpoints / 3);

	sysMemFree(points);

	return ok;
}

/**
 * Whether a character can walk straight from one place to another across
 * the ground and whatever has been baked into it: nothing along the way,
 * nor a little to either side, rises or drops faster than a slope it could
 * take. A tower in the way is a rise of its whole height in one step.
 */
static bool setupIsLinkWalkable(struct coord *from, struct coord *to)
{
	f32 dx = to->x - from->x;
	f32 dz = to->z - from->z;
	f32 len = sqrtf(dx * dx + dz * dz);
	s32 steps = (s32) (len / 100.0f) + 1;
	f32 limit = len / steps * 1.2f; // 50 degrees, where ground becomes wall
	s32 side;
	s32 k;

	if (len < 1.0f) {
		return true;
	}

	for (side = -1; side <= 1; side++) {
		// a character is about this far from its middle to its edge
		f32 ox = -dz / len * side * 40.0f;
		f32 oz = dx / len * side * 40.0f;
		f32 prev = 0.0f;
		f32 here;

		for (k = 0; k <= steps; k++) {
			if (!terrainGetSurfaceAt(from->x + ox + dx * k / steps, from->z + oz + dz * k / steps, &here)) {
				return false;
			}

			if (k > 0 && (here - prev > limit || prev - here > limit)) {
				return false;
			}

			prev = here;
		}
	}

	return true;
}

static void setupUnlinkWaypoint(struct waypoint *from, s32 tonum)
{
	s32 *read = from->neighbours;
	s32 *write = from->neighbours;

	for (; *read >= 0; read++) {
		if ((*read & 0x3fff) != tonum) {
			*write++ = *read;
		}
	}

	*write = -1;
}

/**
 * The stage's waypoints were linked up by a tool that knew the ground and
 * nothing else. Once everything is baked into the terrain, cut the links
 * that now run through something, and the ones to a waypoint that has been
 * built over. Then bring the waygroups' lists of neighbours back in step:
 * the route finder goes group by group first, and would set off for a group
 * no link reaches any more.
 */
static void setupPruneWaypoints(void)
{
	struct waypoint *waypoints = g_StageSetup.waypoints;
	struct waygroup *groups = g_StageSetup.waygroups;
	s32 numwaypoints = 0;
	s32 numgroups = 0;
	s32 links = 0;
	s32 cut = 0;
	s32 alone = 0;
	s32 builtover = 0;
	s32 i;
	s32 j;
	s32 g;

	if (!terrainIsActive() || !waypoints || waypoints[0].padnum < 0) {
		return;
	}

	while (waypoints[numwaypoints].padnum >= 0) {
		numwaypoints++;
	}

	while (groups && groups[numgroups].neighbours != NULL) {
		numgroups++;
	}

	// A waypoint's pad was put a little above the ground. Where something
	// has been baked in under it since, lift it onto that: a mound is
	// ground to walk on like any other, and a pad left inside it could not
	// be seen from anywhere, which is how a character picks its nearest.
	for (i = 0; i < numwaypoints; i++) {
		struct pad pad;
		f32 surface;

		padUnpack(waypoints[i].padnum, PADFIELD_POS, &pad);

		if (terrainGetSurfaceAt(pad.pos.x, pad.pos.z, &surface) && surface > pad.pos.y - 50.0f) {
			builtover++;
			padSetHeight(waypoints[i].padnum, surface + 100.0f);
		}
	}

	for (i = 0; i < numwaypoints; i++) {
		struct pad pad;
		s32 n = 0;

		padUnpack(waypoints[i].padnum, PADFIELD_POS, &pad);

		while (waypoints[i].neighbours[n] >= 0) {
			struct pad other;

			j = waypoints[i].neighbours[n] & 0x3fff;

			if (j <= i || j >= numwaypoints) {
				n++; // looked at from its other end
				continue;
			}

			links++;
			padUnpack(waypoints[j].padnum, PADFIELD_POS, &other);

			if (setupIsLinkWalkable(&pad.pos, &other.pos)) {
				n++;
			} else {
				setupUnlinkWaypoint(&waypoints[i], j);
				setupUnlinkWaypoint(&waypoints[j], i);
				cut++;
			}
		}
	}

	for (i = 0; i < numwaypoints; i++) {
		if (waypoints[i].neighbours[0] < 0) {
			alone++;
		}
	}

	for (g = 0; g < numgroups && cut > 0; g++) {
		s32 *read = groups[g].neighbours;
		s32 *write = groups[g].neighbours;

		for (; *read >= 0; read++) {
			bool reached = false;
			s32 *member;

			for (member = groups[g].waypoints; *member >= 0 && !reached; member++) {
				s32 *link;

				for (link = waypoints[*member].neighbours; *link >= 0 && !reached; link++) {
					if (waypoints[*link & 0x3fff].groupnum == *read) {
						reached = true;
					}
				}
			}

			if (reached) {
				*write++ = *read;
			}
		}

		*write = -1;
	}

	sysLogPrintf(LOG_NOTE, "setup: waypoints: %d in %d groups, %d links; %d waypoints lifted onto something baked into the terrain, %d links cut by it, leaving %d waypoints with none",
			numwaypoints, numgroups, links, builtover, cut, alone);
}

/**
 * Once everything is baked, a pad that something was baked over is inside
 * it, where it is no use to anything. Move each one straight up onto the
 * top of what is there. The scatter's pads end up on the roofs and tops of
 * the things they placed. Waypoints' pads are seen to in setupPruneWaypoints.
 */
static void setupReseatPads(void)
{
	s32 numpads = g_PadsFile ? g_PadsFile->numpads : 0;
	s32 moved = 0;
	s32 stuck = 0;
	s32 padnum;

	if (!terrainIsActive() || terrainGetNumBaked() == 0) {
		struct terrainreport report;

		terrainGetReport(&report);

		if (!terrainIsActive() || report.bakedmounds == 0) {
			return;
		}
	}

	for (padnum = 0; padnum < numpads; padnum++) {
		struct pad pad;
		f32 ground;
		f32 surface;

		if (setupPadIsWaypoint(padnum)) {
			continue;
		}

		padUnpack(padnum, PADFIELD_POS, &pad);

		if (terrainGetGroundAt(pad.pos.x, pad.pos.z, &ground)
				&& terrainGetSurfaceAt(pad.pos.x, pad.pos.z, &surface)
				&& surface > ground + 1.0f) {
			// a little above it: ground is only found under a position
			if (padSetHeight(padnum, surface + 50.0f)) {
				moved++;
			} else {
				stuck++;
			}
		}
	}

	sysLogPrintf(LOG_NOTE, "setup: %d pads moved onto the top of what was baked over them", moved);

	if (stuck > 0) {
		sysLogPrintf(LOG_WARNING, "setup: %d pads could not be moved that high: their positions are packed as 16-bit", stuck);
	}
}

static void setupCreatePadObjects(void)
{
	s32 *sizes;
	bool baked;
	s32 claimed[2][2];
	s32 tickets[2];
	s32 set;
	s32 *cmd;
	s32 numpads = g_PadsFile ? g_PadsFile->numpads : 0;
	s32 pass;

	// Everything to be baked first, then the pads and the waypoints are
	// fitted to the result, then the objects, which stand on it.
	for (pass = 0; pass < 2; pass++) {
	memset(claimed, 0, sizeof(claimed));
	cmd = setupFindPadObjects(g_StageSetup.intro, &sizes, &baked, claimed, tickets, &set);

	while (cmd) {
		s32 modelnum = cmd[1];
		s32 firstpad = cmd[2];
		s32 count = firstpad >= 0 && firstpad < numpads ? numpads - firstpad : 0;
		s32 mine = 0; // of those, the pads this command has
		s32 placed = 0;
		f32 *room = NULL; // per pad: how far a side may reach before the nearest other pad
		f32 tallest = 0;
		f32 widest = 0;
		s32 i;
		s32 j;

		if ((baked != 0) != (pass == 0)) {
			cmd = setupFindPadObjects(cmd + 6, &sizes, &baked, claimed, tickets, &set);
			continue;
		}

		if (count > 0 && sizes) {
			// positions once, then every pair: a few thousand pads at most
			struct coord *at = sysMemAlloc(sizeof(struct coord) * count);

			room = sysMemAlloc(sizeof(f32) * count);

			if (at && room) {
				for (i = 0; i < count; i++) {
					struct pad pad;
					padUnpack(firstpad + i, PADFIELD_POS, &pad);
					at[i] = pad.pos;
					room[i] = 1e12f;
				}

				if (baked) {
					// Baked boxes may stand in each other: the ones that do
					// fuse into one shape. What they keep clear of is the
					// pads before the first, which are not theirs: the
					// spawn, for one.
					for (i = 0; i < count; i++) {
						for (j = 0; j < firstpad; j++) {
							struct pad pad;
							f32 dx;
							f32 dz;

							padUnpack(j, PADFIELD_POS, &pad);
							dx = at[i].x - pad.pos.x;
							dz = at[i].z - pad.pos.z;

							if (dx * dx + dz * dz < room[i]) room[i] = dx * dx + dz * dz;
						}
					}

					for (i = 0; i < count; i++) {
						// a square this wide, turned any way, stops ten
						// metres short of the pad
						room[i] = (sqrtf(room[i]) - 1000.0f) * 1.41421356f;
					}
				} else {
					for (i = 0; i < count; i++) {
						if (!setupPadIsInSet(firstpad + i, set)) {
							continue; // nothing will stand there
						}

						for (j = i + 1; j < count; j++) {
							f32 dx = at[i].x - at[j].x;
							f32 dz = at[i].z - at[j].z;
							f32 d2 = dx * dx + dz * dz;

							if (!setupPadIsInSet(firstpad + j, set)) {
								continue;
							}

							if (d2 < room[i]) room[i] = d2;
							if (d2 < room[j]) room[j] = d2;
						}
					}

					for (i = 0; i < count; i++) {
						// two squares this wide, the worst way round, with a
						// metre between them
						room[i] = sqrtf(room[i]) * 0.70710678f - 100.0f;
					}
				}
			} else if (room) {
				sysMemFree(room);
				room = NULL;
			}

			if (at) {
				sysMemFree(at);
			}
		}

		if (count > 0) {
			// one allocation for the lot: these live as long as the stage
			struct defaultobj *objs;

			// the pads that hold one of this command's tickets
			for (i = 0; i < count; i++) {
				s32 ticket = setupPadObjectTicket(firstpad + i);

				if (ticket >= tickets[0] && ticket < tickets[1] && setupPadIsInSet(firstpad + i, set)) {
					mine++;
				}
			}

			objs = baked || mine == 0 ? NULL : mempAlloc(ALIGN16(sizeof(struct defaultobj) * mine), MEMPOOL_STAGE);

			if (objs || baked) {
				s32 next = 0;

				if (objs) {
					memset(objs, 0, sizeof(struct defaultobj) * mine);
				}

				for (i = 0; i < count; i++) {
					struct defaultobj *obj;
					s32 padnum = firstpad + i;
					s32 ticket = setupPadObjectTicket(padnum);

					if (ticket < tickets[0] || ticket >= tickets[1] || !setupPadIsInSet(padnum, set)) {
						continue;
					}

					obj = objs ? &objs[next++] : NULL;

					if (obj) {
						// what a stdobject in the props list starts out as
						obj->extrascale = 0x100;
						obj->type = OBJTYPE_BASIC;
						obj->modelnum = modelnum;
						obj->pad = padnum;
						obj->flags = cmd[3];
						obj->flags2 = cmd[4];
						obj->flags3 = cmd[5];
						obj->maxdamage = 1000;
						obj->floorcol = 0xfff;
					}

					if (sizes) {
						u32 seed = sizes[1];
						f32 width = sizes[2] + setupPadObjectFrac(seed, padnum, 0) * (sizes[3] - sizes[2]);
						f32 length = sizes[4] + setupPadObjectFrac(seed, padnum, 1) * (sizes[5] - sizes[4]);
						f32 height = sizes[6] + setupPadObjectFrac(seed, padnum, 2) * (sizes[7] - sizes[6]);

						if (room) {
							if (width > room[i]) width = room[i];
							if (length > room[i]) length = room[i];
						}

						if (baked) {
							// For a baked box the room is what keeps it off the
							// spawn, so it comes before the low limit, and a
							// box with no room at all is not baked.
							if (width < 100.0f || length < 100.0f) {
								continue;
							}
						} else {
							if (width < sizes[2]) width = sizes[2];
							if (length < sizes[4]) length = sizes[4];
						}

						if (width < 1.0f) width = 1.0f;
						if (length < 1.0f) length = 1.0f;
						if (height < 1.0f) height = 1.0f;

						if (height > tallest) tallest = height;
						if (width > widest) widest = width;
						if (length > widest) widest = length;

						if (baked == PADBAKE_SHAPE) {
							if (setupBakePadShape(modelnum, padnum, width, height, length)) {
								placed++;
							}
						} else if (baked) {
							if (setupBakePadObject(padnum, width, height, length)) {
								placed++;
							}
						} else {
							setupCreateSizedPadObject(obj, width, height, length);
						}
					} else {
						setupCreateObject(obj, 0);
					}

					if (obj && obj->prop) {
						placed++;
					}
				}
			}
		}

		if (room) {
			sysMemFree(room);
		}

		if (baked == PADBAKE_SHAPE) {
			sysLogPrintf(LOG_NOTE, "setup: pad_objects: pads %d to %d, %d in a hundred of them: %d of %d baked into the terrain in the shape of model 0x%04x",
					firstpad, numpads - 1, tickets[1] - tickets[0], placed, mine, modelnum);
		} else if (baked) {
			sysLogPrintf(LOG_NOTE, "setup: pad_objects: pads %d to %d, %d in a hundred of them: %d of %d baked into the terrain as boxes",
					firstpad, numpads - 1, tickets[1] - tickets[0], placed, mine);
		} else {
			sysLogPrintf(LOG_NOTE, "setup: pad_objects: model 0x%04x on the %s pads from %d, %d in a hundred of them: %d of %d placed",
					modelnum, set == PADSET_OPEN ? "open" : "scatter", firstpad, tickets[1] - tickets[0], placed, mine);
		}

		if (sizes) {
			sysLogPrintf(LOG_NOTE, "setup: pad_object_sizes: seed %d, tallest %.0f, widest side %.0f",
					sizes[1], tallest, widest);
		}

		cmd = setupFindPadObjects(cmd + 6, &sizes, &baked, claimed, tickets, &set);
	}

	if (pass == 0) {
		setupReseatPads();
		setupPruneWaypoints();
		g_SetupWaypointsPrunedFor = g_StageSetup.padfiledata;
	}
	}

	if (terrainIsActive()) {
		struct terrainreport report;

		terrainGetReport(&report);

		if (report.bakedmounds > 0) {
			sysLogPrintf(LOG_NOTE, "setup: %d shapes baked into the terrain as %d tiles", report.bakedmounds, report.bakedmoundtiles);
		}

		if (report.bakedabove > 0) {
			sysLogPrintf(LOG_WARNING, "setup: %d of %d baked boxes reach above the stage's room boxes; raise the terrain's room_above",
					report.bakedabove, report.baked);
		}
	}
}
#endif

void setupLoadFiles(s32 stagenum)
{
	s32 i;
	s32 j;
	struct ailist tmp;
	s32 numchrs = 0;
	s32 numobjs = 0;
	s32 extra;
	struct stagesetup *setup;
	// s32, not u16 - see setupLoadBriefing: this carries a stage file id and
	// must be able to hold an owner tag.
	s32 filenum;
	bool modified;

	g_PadEffects = NULL;
	g_LastPadEffectIndex = -1;

	g_DoorScale = 1;

	for (i = 0; i < NUM_MODELS; i++) {
		g_ModelStates[i].modeldef = NULL;
	}

	if (stagenum < STAGE_TITLE) {
		if (g_Vars.normmplayerisrunning) {
			filenum = g_Stages[g_StageIndex].mpsetupfileid;
		} else {
			filenum = g_Stages[g_StageIndex].setupfileid;
		}

		g_LoadType = LOADTYPE_SETUP;

		g_GeCreditsData = (u8 *)fileLoadToNew(filenum, FILELOADMETHOD_DEFAULT, LOADTYPE_SETUP);
		setup = (struct stagesetup *)g_GeCreditsData;
		langLoad(langGetLangBankIndexFromStagenum(stagenum));

		g_StageSetup.intro = (s32 *)((uintptr_t)setup + (uintptr_t)setup->intro);
		g_StageSetup.props = (u32 *)((uintptr_t)setup + (uintptr_t)setup->props);
		g_StageSetup.paths = (struct path *)((uintptr_t)setup + (uintptr_t)setup->paths);
		g_StageSetup.ailists = (struct ailist *)((uintptr_t)setup + (uintptr_t)setup->ailists);

		g_LoadType = LOADTYPE_PADS;

		g_StageSetup.padfiledata = fileLoadToNew(g_Stages[g_StageIndex].padsfileid, FILELOADMETHOD_DEFAULT, LOADTYPE_PADS);

		g_StageSetup.waypoints = NULL;
		g_StageSetup.waygroups = NULL;
		g_StageSetup.cover = NULL;

		// Convert ailist pointers from file-local to proper pointers
		if (g_StageSetup.ailists) {
			for (i = 0; g_StageSetup.ailists[i].list != NULL; i++) {
				g_StageSetup.ailists[i].list = (u8 *)((uintptr_t)setup + (uintptr_t)g_StageSetup.ailists[i].list);
			}
		}

		// Sort the global AI lists by ID asc
		do {
			modified = false;

			for (i = 0; g_GlobalAilists[i + 1].list != NULL; i++) {
				if (g_GlobalAilists[i + 1].id < g_GlobalAilists[i].id) {
					// Swap them
					tmp = g_GlobalAilists[i];
					g_GlobalAilists[i] = g_GlobalAilists[i + 1];
					g_GlobalAilists[i + 1] = tmp;

					modified = true;
				}
			}
		} while (modified);

		// Sort the stage AI lists by ID asc. The loop reads entry i + 1, so it
		// needs at least one list before the terminator: a setup with no stage
		// lists at all (a scripted-nothing sandbox) has only the terminator, and
		// the read went one past it - into whatever was allocated next, here the
		// pads file - and swapped that in as a list.
		if (g_StageSetup.ailists[0].list != NULL) do {
			modified = false;

			for (i = 0; g_StageSetup.ailists[i + 1].list != NULL; i++) {
				if (g_StageSetup.ailists[i + 1].id < g_StageSetup.ailists[i].id) {
					// Swap them
					tmp = g_StageSetup.ailists[i];
					g_StageSetup.ailists[i] = g_StageSetup.ailists[i + 1];
					g_StageSetup.ailists[i + 1] = tmp;

					modified = true;
				}
			}
		} while (modified);

		// Count the AI lists
		for (g_NumGlobalAilists = 0; g_GlobalAilists[g_NumGlobalAilists].list != NULL; g_NumGlobalAilists++);
		for (g_NumLvAilists = 0; g_StageSetup.ailists[g_NumLvAilists].list != NULL; g_NumLvAilists++);

		// Convert path pad pointers from file-local to proper pointers
		// and calculate the path lengths
		if (g_StageSetup.paths) {
			for (i = 0; g_StageSetup.paths[i].pads != NULL; i++) {
				g_StageSetup.paths[i].pads = (s32 *)((uintptr_t)g_StageSetup.paths[i].pads + (uintptr_t)setup);

				for (j = 0; g_StageSetup.paths[i].pads[j] >= 0; j++);

				g_StageSetup.paths[i].len = j;
			}
		}

		// Count the number of chrs and objects so enough model slots can be allocated
		numchrs += setupCountCommandType(OBJTYPE_CHR);

		if (aiBuddiesActive()) {
			numchrs += g_Vars.numaibuddies;
			// fojo: room for a pair each. vanilla counted one, short for the
			// Hotshot buddy, and an operative can carry two
			numobjs += g_Vars.numaibuddies * 2;
		}

		numobjs += setupCountCommandType(OBJTYPE_WEAPON);
		numobjs += setupCountCommandType(OBJTYPE_KEY);
		numobjs += setupCountCommandType(OBJTYPE_HAT);
		numobjs += setupCountCommandType(OBJTYPE_DOOR);
		numobjs += setupCountCommandType(OBJTYPE_CCTV);
		numobjs += setupCountCommandType(OBJTYPE_AUTOGUN);
		numobjs += setupCountCommandType(OBJTYPE_HANGINGMONITORS);
		numobjs += setupCountCommandType(OBJTYPE_SINGLEMONITOR);
		numobjs += setupCountCommandType(OBJTYPE_MULTIMONITOR);
		numobjs += setupCountCommandType(OBJTYPE_SHIELD);
		numobjs += setupCountCommandType(OBJTYPE_BASIC);
#ifndef PLATFORM_N64
		if (g_StageSetup.padfiledata) {
			numobjs += setupCountPadObjects(((struct padsfileheader *) g_StageSetup.padfiledata)->numpads);
		}
#endif
		numobjs += setupCountCommandType(OBJTYPE_DEBRIS);
		numobjs += setupCountCommandType(OBJTYPE_GLASS);
		numobjs += setupCountCommandType(OBJTYPE_TINTEDGLASS);
		numobjs += setupCountCommandType(OBJTYPE_SAFE);
		numobjs += setupCountCommandType(OBJTYPE_29);
		numobjs += setupCountCommandType(OBJTYPE_GASBOTTLE);
		numobjs += setupCountCommandType(OBJTYPE_ALARM);
		numobjs += setupCountCommandType(OBJTYPE_AMMOCRATE);
		numobjs += setupCountCommandType(OBJTYPE_MULTIAMMOCRATE);
		numobjs += setupCountCommandType(OBJTYPE_TRUCK);
		numobjs += setupCountCommandType(OBJTYPE_TANK);
		numobjs += setupCountCommandType(OBJTYPE_LIFT);
		numobjs += setupCountCommandType(OBJTYPE_HOVERBIKE);
		numobjs += setupCountCommandType(OBJTYPE_HOVERPROP);
		numobjs += setupCountCommandType(OBJTYPE_FAN);
		numobjs += setupCountCommandType(OBJTYPE_HOVERCAR);
		numobjs += setupCountCommandType(OBJTYPE_CHOPPER);
		numobjs += setupCountCommandType(OBJTYPE_HELI);
		numobjs += setupCountCommandType(OBJTYPE_ESCASTEP);

		if (g_Vars.normmplayerisrunning) {
			numobjs += scenarioNumProps();
		}

#ifndef PLATFORM_N64
		// editor spawns: room for EDITSPAWN_RESERVE models of each kind, since
		// a spawned chr's gun is a second model (editspawn.c)
		modelmgrAllocateSlots(numobjs + editspawnReserve(stagenum), numchrs + editspawnReserve(stagenum));
#else
		modelmgrAllocateSlots(numobjs, numchrs);
#endif
	} else {
		// cover isn't set to NULL here... I guess it's not important
		g_StageSetup.waypoints = NULL;
		g_StageSetup.waygroups = NULL;
		g_StageSetup.intro = 0;
		g_StageSetup.props = 0;
		g_StageSetup.paths = NULL;
		g_StageSetup.ailists = NULL;
		g_StageSetup.padfiledata = NULL;

		modelmgrAllocateSlots(0, 0);
	}

	if (IS4MB()) {
		extra = 40;
	} else {
		extra = 60;
	}

	if (IS4MB());

	g_Vars.maxprops = numobjs + numchrs + extra + 40;
#ifndef PLATFORM_N64
	// editor spawns, x2 for a chr and the gun in its hand
	g_Vars.maxprops += editspawnReserve(stagenum) * 2;
#endif
}

static void setupMarkLiftDoors()
{
	s32 index = 0;

	struct defaultobj *obj = (struct defaultobj *)g_StageSetup.props;
	while (obj->type != OBJTYPE_END) {
		if (obj->type == OBJTYPE_LIFT) {
			struct liftobj *lift = (struct liftobj *)obj;
			for (int i = 0; i < ARRAYCOUNT(lift->doors); i++) {
				if (lift->doors[i]) {
					s32 doorindex = index + *(s32*)&lift->doors[i];
					struct doorobj *door = (struct doorobj *)setupGetCmdByIndex(doorindex);
					// we use this 'extra1' field here to mark the door, since its not used anywhere else
					door->extra1 = 1;

					if (door->sibling) {
						s32 siblingidx = *(s32 *) &door->sibling + doorindex;
						struct doorobj *sibling = (struct doorobj *) setupGetCmdByIndex(siblingidx);
						sibling->extra1 = 1;
					}
				}
			}
		}
		obj = (struct defaultobj *) ((u32 *) obj + setupGetCmdLength((u32 *) obj));
		index++;
	}
}

void setupCreateProps(s32 stagenum)
{
	s32 withchrs = !argFindByPrefix(1, "-nochr") && !argFindByPrefix(1, "-noprop");
	s32 withobjs = !argFindByPrefix(1, "-noobj") && !argFindByPrefix(1, "-noprop");
	s32 withhovercars;
	s32 escstepx;
	s32 escstepy;
	struct defaultobj *obj;
	s32 i;
	s32 j;

	withhovercars = !(stagenum == STAGE_EXTRACTION || stagenum == STAGE_DEFECTION)
		|| !(g_Vars.coopplayernum >= 0 || g_Vars.antiplayernum >= 0);

	escstepx = 0;
	escstepy = 0;
	g_Vars.textoverrides = NULL;

	for (j = 0; j != ARRAYCOUNT(g_Briefing.objectivenames); j++) {
		g_Briefing.objectivenames[j] = 0;
		g_Briefing.objectivedifficulties[j] = 0;
	}

	g_Briefing.briefingtextnum = L_MISC_042; // "No briefing for this mission"

#ifndef PLATFORM_N64
	editspawnStageInit();
#endif

	if (stagenum < STAGE_TITLE) {
		if (g_StageSetup.padfiledata) {
			setupPreparePads();
		}

		setupLoadWaypoints();

		if (withchrs) {
			s32 numchrs = 0;

			numchrs += setupCountCommandType(OBJTYPE_CHR);

			if (aiBuddiesActive()) {
				numchrs += g_Vars.numaibuddies;
			}

#ifndef PLATFORM_N64
			chrmgrConfigure(numchrs + editspawnReserve(stagenum));
		} else {
			chrmgrConfigure(editspawnReserve(stagenum));
#else
			chrmgrConfigure(numchrs);
		} else {
			chrmgrConfigure(0);
#endif
		}

		for (j = 0; j < PLAYERCOUNT(); j++) {
			setCurrentPlayerNum(j);
			invInit(setupCountCommandType(OBJTYPE_LINKGUNS));
		}

		if (g_StageSetup.props) {
			u32 diffflag = 0;
			s32 index;

			diffflag |= 1 << (lvGetDifficulty() + 4);

			if (g_Vars.mplayerisrunning) {
				if (PLAYERCOUNT() == 2) {
					diffflag |= OBJFLAG2_EXCLUDE_2P;
				} else if (PLAYERCOUNT() == 3) {
					diffflag |= OBJFLAG2_EXCLUDE_3P;
				} else if (PLAYERCOUNT() == 4) {
					diffflag |= OBJFLAG2_EXCLUDE_4P;
				}
			}

			botmgrRemoveAll();
			index = 0;

            bool nodoors = (g_MpSetup.options & MPOPTION_NODOORS) != 0;
            
			if (nodoors) {
				setupMarkLiftDoors();
			}

			obj = (struct defaultobj *)g_StageSetup.props;

			while (obj->type != OBJTYPE_END) {
				switch (obj->type) {
				case OBJTYPE_GRENADEPROB:
					{
						struct grenadeprobobj *grenadeprob = (struct grenadeprobobj *)obj;
						u8 probability = grenadeprob->probability;
						struct chrdata *chr = chrFindByLiteralId(grenadeprob->chrnum);

						if (chr && chr->prop && chr->model) {
							chr->grenadeprob = probability;
						}
					}
					break;
				case OBJTYPE_CHR:
					if (withchrs) {
						bodyAllocateChr(stagenum, (struct packedchr *) obj, index);
					}
					break;
				case OBJTYPE_DOOR: {
					struct doorobj *door = (struct doorobj *) obj;
					// dont skip doors that are locked or are lift doors
					bool skipdoor = nodoors && g_Vars.normmplayerisrunning && door->keyflags == 0 && door->extra1 == 0;
					if (!skipdoor && withobjs && (obj->flags2 & diffflag) == 0) {
						setupCreateDoor(door, index);
					}
					break;
				}
				case OBJTYPE_DOORSCALE:
					{
						struct doorscaleobj *scale = (struct doorscaleobj *)obj;
						g_DoorScale = scale->scale / 65536.0f;
					}
					break;
				case OBJTYPE_WEAPON:
					if (withchrs && (obj->flags2 & diffflag) == 0) {
						setupPlaceWeapon((struct weaponobj *)obj, index);
					}
					break;
				case OBJTYPE_KEY:
					if (withchrs && (obj->flags2 & diffflag) == 0) {
						setupCreateKey((struct keyobj *)obj, index);
					}
					break;
				case OBJTYPE_HAT:
					if (withchrs && (obj->flags2 & diffflag) == 0) {
						setupCreateHat((struct hatobj *)obj, index);
					}
					break;
				case OBJTYPE_CCTV:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						setupCreateCctv((struct cctvobj *)obj, index);
					}
					break;
				case OBJTYPE_AUTOGUN:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						setupCreateAutogun((struct autogunobj *)obj, index);
					}
					break;
				case OBJTYPE_HANGINGMONITORS:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						setupCreateHangingMonitors((struct hangingmonitorsobj *)obj, index);
					}
					break;
				case OBJTYPE_SINGLEMONITOR:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						setupCreateSingleMonitor((struct singlemonitorobj *)obj, index);
					}
					break;
				case OBJTYPE_MULTIMONITOR:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						setupCreateMultiMonitor((struct multimonitorobj *)obj, index);
					}
					break;
				case OBJTYPE_SHIELD:
					if (withobjs) {
#if VERSION >= VERSION_JPN_FINAL
						if ((obj->flags2 & diffflag) == 0)
#else
						if ((obj->flags2 & diffflag) == 0 || g_Jpn)
#endif
						{
							struct shieldobj *shield = (struct shieldobj *)obj;
							shield->initialamount = *(s32 *)&shield->initialamount / 65536.0f;
							shield->amount = shield->initialamount;
							setupCreateObject(obj, index);
						}
					}
					break;
				case OBJTYPE_TINTEDGLASS:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						if (obj->flags & OBJFLAG_GLASS_HASPORTAL) {
							struct tintedglassobj *glass = (struct tintedglassobj *)obj;
							glass->portalnum = setupGetPortalByPad(obj->pad);
							glass->unk64 = *(s32 *)&glass->unk64 / 65536.0f;
						}

						setupCreateObject(obj, index);
					}
					break;
				case OBJTYPE_LIFT:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						struct liftobj *lift = (struct liftobj *)obj;
						struct modelstate *modelstate;
						s32 modelnum = obj->modelnum;
						struct prop *prop;
						s32 i;

						lift->accel = PALUPF(*(s32 *)&lift->accel) / 65536.0f;
						lift->maxspeed = PALUPF(*(s32 *)&lift->maxspeed) / 65536.0f;
						lift->dist = 0;
						lift->speed = 0;
						lift->levelcur = 0;
						lift->levelaim = 0;

						for (i = 0; i < ARRAYCOUNT(lift->doors); i++) {
							if (lift->doors[i]) {
								lift->doors[i] = (struct doorobj *)setupGetCmdByIndex(index + *(s32*)&lift->doors[i]);
							}
						}

						obj->geocount = 1;
						setupLoadModeldef(modelnum);
						modelstate = &g_ModelStates[modelnum];

						if (modelstate->modeldef) {
							if (modelGetPartRodata(modelstate->modeldef, MODELPART_LIFT_WALL1)) {
								obj->geocount++;
							}
							if (modelGetPartRodata(modelstate->modeldef, MODELPART_LIFT_WALL2)) {
								obj->geocount++;
							}
							if (modelGetPartRodata(modelstate->modeldef, MODELPART_LIFT_WALL3)) {
								obj->geocount++;
							}
							if (modelGetPartRodata(modelstate->modeldef, MODELPART_LIFT_DOORBLOCK)) {
								obj->geocount++;
							}
							if (modelGetPartRodata(modelstate->modeldef, MODELPART_LIFT_FLOORNONRECT2)) {
								obj->geocount++;
							}
						}

						obj->flags &= ~OBJFLAG_00000100;

						setupCreateObject(obj, index);

						prop = obj->prop;

						if (prop) {
							lift->prevpos.x = prop->pos.x;
							lift->prevpos.y = prop->pos.y;
							lift->prevpos.z = prop->pos.z;

							liftUpdateTiles(lift, true);
						}
					}
					break;
				case OBJTYPE_HOVERPROP:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						struct hoverpropobj *hoverprop = (struct hoverpropobj *)obj;

						setupCreateObject(obj, index);
						setupCreateHov(obj, &hoverprop->hov);
					}
					break;
				case OBJTYPE_HOVERBIKE:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						struct hoverbikeobj *bike = (struct hoverbikeobj *)obj;

						setupCreateObject(obj, index);
						setupCreateHov(obj, &bike->hov);

						bike->speed[0] = 0;
						bike->speed[1] = 0;
						bike->w = 0;
						bike->rels[0] = 0;
						bike->rels[1] = 0;
						bike->exreal = 0;
						bike->ezreal = 0;
						bike->ezreal2 = 0;
						bike->leanspeed = 0;
						bike->leandiff = 0;
						bike->maxspeedtime240 = 0;
						bike->speedabs[0] = 0;
						bike->speedabs[1] = 0;
						bike->speedrel[0] = 0;
						bike->speedrel[1] = 0;
					}
					break;
				case OBJTYPE_FAN:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						struct fanobj *fan = (struct fanobj *)obj;

						fan->yrot = 0;
						fan->ymaxspeed = PALUPF(*(s32 *)&fan->ymaxspeed) / 65536.0f;
						fan->yaccel = PALUPF(*(s32 *)&fan->yaccel) / 65536.0f;

						setupCreateObject(obj, index);
					}
					break;
				case OBJTYPE_GLASS:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						if (obj->flags & OBJFLAG_GLASS_HASPORTAL) {
							struct glassobj *glass = (struct glassobj *)obj;
							glass->portalnum = setupGetPortalByPad(obj->pad);
						}

						setupCreateObject(obj, index);
					}
					break;
				case OBJTYPE_ESCASTEP:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						struct escalatorobj *step = (struct escalatorobj *)obj;
						struct prop *prop;

#ifdef AVOID_UB
						Mtxf sp1a8;
#else
						// TODO: There is a stack problem here that should be
						// resolved. sp1a8 is really an Mtxf which doesn't fit
						// in its current location in the stack.
						f32 sp1a8[12];
#endif
						f32 sp184[3][3];

						setupCreateObject(obj, index);

						prop = obj->prop;

						if (prop) {
							step->prevpos.x = prop->pos.x;
							step->prevpos.y = prop->pos.y;
							step->prevpos.z = prop->pos.z;
						}

						if (obj->flags & OBJFLAG_ESCSTEP_ZALIGNED) {
							step->frame = escstepy;
							escstepy += 40;
							mtx4LoadYRotation(4.7116389274597f, (Mtxf *) &sp1a8);
							mtx4ToMtx3((Mtxf *) &sp1a8, sp184);
							mtx00016110(sp184, obj->realrot);
						} else {
							step->frame = escstepx;
							escstepx += 40;
							mtx4LoadYRotation(M_BADPI, (Mtxf *) &sp1a8);
							mtx4ToMtx3((Mtxf *) &sp1a8, sp184);
							mtx00016110(sp184, obj->realrot);
						}
					}
					break;
				case OBJTYPE_BASIC:
				case OBJTYPE_ALARM:
				case OBJTYPE_AMMOCRATE:
				case OBJTYPE_DEBRIS:
				case OBJTYPE_GASBOTTLE:
				case OBJTYPE_29:
				case OBJTYPE_SAFE:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						setupCreateObject(obj, index);
					}
					break;
				case OBJTYPE_MULTIAMMOCRATE:
					{
						struct multiammocrateobj *crate = (struct multiammocrateobj *)obj;
						s32 ammoqty = 1;
						s32 i;

						if (g_Vars.normmplayerisrunning && g_SetupCurMpLocation >= 0) {
							struct mpweapon *mpweapon = mpGetMpWeaponByLocation(g_SetupCurMpLocation);
							ammoqty = mpweapon->priammoqty;

							if (mpweapon->priammotype > 0 && mpweapon->priammotype < 20) {
								crate->slots[mpweapon->priammotype - 1].quantity = ammoqty;
							}

							if (mpweapon->secammotype > 0 && mpweapon->secammotype < 20) {
								crate->slots[mpweapon->secammotype - 1].quantity = mpweapon->secammoqty;
							}
						}

						if (ammoqty > 0 && withobjs && (obj->flags2 & diffflag) == 0) {
							for (i = 0; i < ARRAYCOUNT(crate->slots); i++) {
								if (crate->slots[i].quantity > 0 && crate->slots[i].modelnum != 0xffff) {
									setupLoadModeldef(crate->slots[i].modelnum);
								}
							}

							setupCreateObject(obj, index);
						}
					}
					break;
				case OBJTYPE_TRUCK:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						struct truckobj *truck = (struct truckobj *)obj;

						setupCreateObject(obj, index);

						if (obj->model) {
							struct modelnode *node = modelGetPart(obj->model->definition, MODELPART_TRUCK_0005);

							if (node) {
								// The truck model doesn't exist in PD, so I'm assuming this is a toggle node
								union modelrwdata *rwdata = modelGetNodeRwData(obj->model, node);
								rwdata->toggle.visible = ((obj->flags & OBJFLAG_DEACTIVATED) == 0);
							}
						}

						truck->speed = 0;
						truck->wheelxrot = 0;
						truck->wheelyrot = 0;
						truck->speedaim = 0;
						truck->speedtime60 = -1;
						truck->turnrot60 = 0;
						truck->roty = 0;
						truck->ailist = ailistFindById((uintptr_t)truck->ailist);
						truck->aioffset = 0;
						truck->aireturnlist = -1;
						truck->path = NULL;
						truck->nextstep = 0;
					}
					break;
				case OBJTYPE_HOVERCAR:
					if (withhovercars && withobjs && (obj->flags2 & diffflag) == 0) {
						struct hovercarobj *car = (struct hovercarobj *)obj;
						struct prop *prop;

						setupCreateObject(obj, index);

						prop = obj->prop;

						car->speed = 0;
						car->speedaim = 0;
						car->turnrot60 = 0;
						car->roty = 0;
						car->rotx = 0;
						car->speedtime60 = -1;
						car->ailist = ailistFindById((uintptr_t)car->ailist);
						car->aioffset = 0;
						car->aireturnlist = -1;
						car->path = NULL;
						car->nextstep = 0;

						if (obj->flags & OBJFLAG_CHOPPER_INACTIVE) {
							prop->pos.y = cdFindFloorYColourTypeAtPos(&prop->pos, prop->rooms, NULL, 0) + 30;
						}

						prop->forcetick = true;
					}
					break;
				case OBJTYPE_CHOPPER:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						struct chopperobj *chopper = (struct chopperobj *)obj;

						setupCreateObject(obj, index);

						obj->flags |= OBJFLAG_CHOPPER_INIT;
						obj->prop->forcetick = true;

						chopper->turnrot60 = 0;
						chopper->roty = 0;
						chopper->rotx = 0;
						chopper->gunroty = 0;
						chopper->gunrotx = 0;
						chopper->barrelrot = 0;
						chopper->barrelrotspeed = 0;
						chopper->ailist = ailistFindById((uintptr_t)chopper->ailist);
						chopper->aioffset = 0;
						chopper->aireturnlist = -1;
						chopper->path = NULL;
						chopper->nextstep = 0;
						chopper->target = -1;
						chopper->targetvisible = false;
						chopper->attackmode = CHOPPERMODE_PATROL;
						chopper->vz = 0;
						chopper->vy = 0;
						chopper->vx = 0;
						chopper->otz = 0;
						chopper->oty = 0;
						chopper->otx = 0;
						chopper->power = 0;
						chopper->bob = 0;
						chopper->bobstrength = 0.05f;
						chopper->timer60 = 0;
						chopper->patroltimer60 = 0;
						chopper->cw = 0;
						chopper->weaponsarmed = true;
						chopper->fireslotthing = mempAlloc(sizeof(struct fireslotthing), MEMPOOL_STAGE);
						chopper->fireslotthing->beam = mempAlloc(ALIGN16(sizeof(struct beam)), MEMPOOL_STAGE);
						chopper->fireslotthing->beam->age = -1;
						chopper->fireslotthing->unk08 = -1;
						chopper->fireslotthing->unk00 = 0;
						chopper->fireslotthing->unk01 = 0;
						chopper->fireslotthing->unk0c = 0.85f;
						chopper->fireslotthing->unk10 = 0.2f;
						chopper->fireslotthing->unk14 = 0;
						chopper->dead = false;
					}
					break;
				case OBJTYPE_HELI:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						struct heliobj *heli = (struct heliobj *)obj;

						setupCreateObject(obj, index);

						heli->speed = 0;
						heli->speedaim = 0;
						heli->rotoryrot = 0;
						heli->rotoryspeed = 0;
						heli->rotoryspeedaim = 0;
						heli->yrot = 0;
						heli->speedtime60 = -1;
						heli->rotoryspeedtime = -1;
						heli->ailist = ailistFindById((uintptr_t)heli->ailist);
						heli->aioffset = 0;
						heli->aireturnlist = -1;
						heli->path = NULL;
						heli->nextstep = 0;
					}
					break;
				case OBJTYPE_TAG:
					{
						struct tag *tag = (struct tag *)obj;
						struct defaultobj *taggedobj = setupGetObjByCmdIndex(index + tag->cmdoffset);
						tag->obj = taggedobj;

						if (taggedobj) {
							taggedobj->hidden |= OBJHFLAG_TAGGED;
						}

						tagInsert(tag);
					}
					break;
				case OBJTYPE_RENAMEOBJ:
					{
						struct textoverride *override = (struct textoverride *)obj;
						struct defaultobj *targetobj = setupGetObjByCmdIndex(override->objoffset + index);
						override->obj = targetobj;

						if (targetobj) {
							targetobj->hidden |= OBJHFLAG_HASTEXTOVERRIDE;
						}

						invInsertTextOverride(override);
					}
					break;
				case OBJTYPE_BRIEFING:
					{
						struct briefingobj *briefing = (struct briefingobj *)obj;
						s32 wanttype = BRIEFINGTYPE_TEXT_PA;

						briefingInsert(briefing);

						if (lvGetDifficulty() == DIFF_A) {
							wanttype = BRIEFINGTYPE_TEXT_A;
						}

						if (lvGetDifficulty() == DIFF_SA) {
							wanttype = BRIEFINGTYPE_TEXT_SA;
						}

						if (briefing->type == wanttype) {
							g_Briefing.briefingtextnum = briefing->text;
						}
					}
					break;
				case OBJTYPE_CAMERAPOS:
					{
						struct cameraposobj *camera = (struct cameraposobj *)obj;
						camera->x = *(s32 *)&camera->x / 100.0f;
						camera->y = *(s32 *)&camera->y / 100.0f;
						camera->z = *(s32 *)&camera->z / 100.0f;
						camera->theta = *(s32 *)&camera->theta / 65536.0f;
						camera->verta = *(s32 *)&camera->verta / 65536.0f;
					}
					break;
				case OBJTYPE_BEGINOBJECTIVE:
					{
						struct objective *objective = (struct objective *)obj;

						objectiveInsert(objective);

						if ((u32)objective->index < 7) {
							g_Briefing.objectivenames[objective->index] = objective->text;
							g_Briefing.objectivedifficulties[objective->index] = objective->difficulties;
						}
					}
					break;
				case OBJECTIVETYPE_ENTERROOM:
					objectiveAddRoomEnteredCriteria((struct criteria_roomentered *)obj);
					break;
				case OBJECTIVETYPE_THROWINROOM:
					objectiveAddThrowInRoomCriteria((struct criteria_throwinroom *)obj);
					break;
				case OBJECTIVETYPE_HOLOGRAPH:
					objectiveAddHolographCriteria((struct criteria_holograph *)obj);
					break;
				case OBJTYPE_PADEFFECT:
					{
						struct padeffectobj *padeffect = (struct padeffectobj *)obj;
						if (g_LastPadEffectIndex == -1) {
							g_PadEffects = padeffect;
						}
						g_LastPadEffectIndex++;
					}
					break;
				case OBJTYPE_MINE:
					if (withobjs && (obj->flags2 & diffflag) == 0) {
						setupCreateMine((struct mineobj *)obj, index);
					}
					break;
				}

				obj = (struct defaultobj *)((u32 *)obj + setupGetCmdLength((u32 *)obj));
				index++;
			}

			index = 0;

			if (g_Vars.normmplayerisrunning && mpHasSimulants()) {
				u32 stack[4];
				s32 i;
				s32 slotsdone[MAX_BOTS];
				s32 chrnum = 0;
				s32 maxsimulants;
				s32 slotnum;

				if (challengeIsFeatureUnlocked(MPFEATURE_8BOTS)) {
					maxsimulants = MAX_BOTS;
				} else {
					maxsimulants = 4;
				}

				for (i = 0; i < MAX_BOTS; i++) {
					slotsdone[i] = false;
				}

				for (i = 0; i < maxsimulants; i++) {
					slotnum = rngRandom() % maxsimulants;

					while (slotsdone[slotnum]) {
						slotnum = (slotnum + 1) % maxsimulants;
					}

					if ((g_MpSetup.chrslots & (1 << (slotnum + 4)))
							&& mpIsSimSlotEnabled(slotnum)) {
						botmgrAllocateBot(chrnum, slotnum);
						chrnum++;
					}

					slotsdone[slotnum] = true;
				}
			}

			if (g_Vars.normmplayerisrunning) {
				scenarioInitProps();
			}

			obj = (struct defaultobj *)g_StageSetup.props;

			while (obj->type != OBJTYPE_END) {
				switch (obj->type) {
				case OBJTYPE_BASIC:
				case OBJTYPE_KEY:
				case OBJTYPE_AMMOCRATE:
				case OBJTYPE_WEAPON:
				case OBJTYPE_SINGLEMONITOR:
				case OBJTYPE_DEBRIS:
				case OBJTYPE_MULTIAMMOCRATE:
				case OBJTYPE_SHIELD:
				case OBJTYPE_GASBOTTLE:
				case OBJTYPE_29:
				case OBJTYPE_GLASS:
				case OBJTYPE_SAFE:
				case OBJTYPE_TINTEDGLASS:
					if (obj->prop && (obj->flags & OBJFLAG_INSIDEANOTHEROBJ)) {
						s32 offset = obj->pad;
						struct defaultobj *owner = setupGetObjByCmdIndex(index + offset);

						if (owner && owner->prop) {
							obj->hidden |= OBJHFLAG_HASOWNER;
							modelSetScale(obj->model, obj->model->scale);
							propReparent(obj->prop, owner->prop);
						}
					}
					break;
				case OBJTYPE_LINKGUNS:
					{
						struct linkgunsobj *link = (struct linkgunsobj *)obj;
						struct weaponobj *gun1 = (struct weaponobj *)setupGetCmdByIndex(link->offset1 + index);
						struct weaponobj *gun2 = (struct weaponobj *)setupGetCmdByIndex(link->offset2 + index);

						if (gun1 && gun2
								&& gun1->base.type == OBJTYPE_WEAPON
								&& gun2->base.type == OBJTYPE_WEAPON) {
							propweaponSetDual(gun1, gun2);
						}
					}
					break;
				case OBJTYPE_LINKLIFTDOOR:
					{
						struct linkliftdoorobj *link = (struct linkliftdoorobj *)obj;
						uintptr_t dooroffset = (uintptr_t)link->door;
						uintptr_t liftoffset = (uintptr_t)link->lift;
						struct defaultobj *door = setupGetObjByCmdIndex(index + dooroffset);
						struct defaultobj *lift = setupGetObjByCmdIndex(index + liftoffset);

						if (door && door->prop && lift && lift->prop) {
							link->door = door->prop;
							link->lift = lift->prop;

							setupCreateLiftDoor(link);

							door->hidden |= OBJHFLAG_LIFTDOOR;
						}
					}
					break;
				case OBJTYPE_SAFEITEM:
					{
						struct safeitemobj *link = (struct safeitemobj *)obj;
						uintptr_t itemoffset = (uintptr_t)link->item;
						uintptr_t safeoffset = (uintptr_t)link->safe;
						uintptr_t dooroffset = (uintptr_t)link->door;
						struct defaultobj *item = setupGetObjByCmdIndex(index + itemoffset);
						struct defaultobj *safe = setupGetObjByCmdIndex(index + safeoffset);
						struct defaultobj *door = setupGetObjByCmdIndex(index + dooroffset);

						if (item && item->prop
								&& safe && safe->prop && safe->type == OBJTYPE_SAFE
								&& door && door->prop && door->type == OBJTYPE_DOOR) {
							link->item = item;
							link->safe = (struct safeobj *)safe;
							link->door = (struct doorobj *)door;

							setupCreateSafeItem(link);

							item->flags2 |= OBJFLAG2_LINKEDTOSAFE;
							door->flags2 |= OBJFLAG2_LINKEDTOSAFE;
						}
					}
					break;
				case OBJTYPE_PADLOCKEDDOOR:
					{
						struct padlockeddoorobj *link = (struct padlockeddoorobj *)obj;
						uintptr_t dooroffset = (uintptr_t)link->door;
						uintptr_t lockoffset = (uintptr_t)link->lock;
						struct defaultobj *door = setupGetObjByCmdIndex(index + dooroffset);
						struct defaultobj *lock = setupGetObjByCmdIndex(index + lockoffset);

						if (door && door->prop && lock && lock->prop
								&& door->type == OBJTYPE_DOOR) {
							link->door = (struct doorobj *)door;
							link->lock = lock;

							setupCreatePadlockedDoor(link);

							door->hidden |= OBJHFLAG_PADLOCKEDDOOR;
						}
					}
					break;
				case OBJTYPE_CONDITIONALSCENERY:
					{
						struct linksceneryobj *link = (struct linksceneryobj *)obj;
						uintptr_t triggeroffset = (uintptr_t)link->trigger;
						uintptr_t unexpoffset = (uintptr_t)link->unexp;
						uintptr_t expoffset = (uintptr_t)link->exp;
						struct defaultobj *trigger = setupGetObjByCmdIndex(index + triggeroffset);
						struct defaultobj *unexp = NULL;
						struct defaultobj *exp = NULL;
						s32 alwayszero = 0;

						if (unexpoffset) {
							unexp = setupGetObjByCmdIndex(index + unexpoffset);
						}

						if (expoffset) {
							exp = setupGetObjByCmdIndex(index + expoffset);
						}

						if (trigger && trigger->prop
								&& (unexpoffset == 0 || (unexp && unexp->prop))
								&& (expoffset == 0 || (exp && exp->prop))) {
							link->trigger = trigger;
							link->unexp = unexp;
							link->exp = exp;

							setupCreateConditionalScenery(link);

							trigger->hidden |= OBJHFLAG_CONDITIONALSCENERY;

							if (unexpoffset) {
								unexp->hidden |= OBJHFLAG_CONDITIONALSCENERY;
							}

							// This gets optimised out but makes v0 unavailable
							// for storing OBJHFLAG_CONDITIONALSCENERY, which is required
							// for a match. Any function call would work.
							if (alwayszero) {
								rngRandom();
							}

							if (expoffset) {
								exp->hidden |= OBJHFLAG_CONDITIONALSCENERY;
								exp->flags2 |= OBJFLAG2_INVISIBLE;
							}

							if (trigger->hidden & OBJHFLAG_BLOCKEDPATH) {
								objSetBlockedPathUnblocked(trigger, false);
							}
						}
					}
					break;
				case OBJTYPE_BLOCKEDPATH:
					{
						struct blockedpathobj *blockedpath = (struct blockedpathobj *)obj;
						uintptr_t objoffset = (uintptr_t)blockedpath->blocker;
						struct defaultobj *blocker = setupGetObjByCmdIndex(index + objoffset);

						if (blocker && blocker->prop) {
							blockedpath->blocker = blocker;

							setupCreateBlockedPath(blockedpath);

							blocker->hidden |= OBJHFLAG_BLOCKEDPATH;

							if (blocker->hidden & OBJHFLAG_CONDITIONALSCENERY) {
								objSetBlockedPathUnblocked(blocker, false);
							}
						}
					}
					break;
				}

				obj = (struct defaultobj *)((u32 *)obj + setupGetCmdLength((u32 *)obj));
				index++;
			}
		}

#ifndef PLATFORM_N64
		if (g_StageSetup.padfiledata) {
			setupCreatePadObjects();
		}
#endif
	} else {
		chrmgrConfigure(0);
	}

	stageAllocateBgChrs();
}
