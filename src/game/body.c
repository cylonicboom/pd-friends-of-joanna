#include <ultra64.h>
#include "constants.h"
#include "game/cheats.h"
#include "game/chraction.h"
#include "game/chr.h"
#include "game/body.h"
#include "game/prop.h"
#include "game/atan2f.h"
#include "game/modelmgr.h"
#include "game/lv.h"
#include "game/modeldef.h"
#include "game/mplayer/mplayer.h"
#include "game/pad.h"
#include "game/propobj.h"
#include "bss.h"
#include "game/playermgr.h"
#include "lib/memp.h"
#include "lib/model.h"
#include "lib/mema.h"
#include "lib/rng.h"
#include "lib/mtx.h"
#include "lib/ailist.h"
#include "system.h"
#include "lib/anim.h"
#include "lib/collision.h"
#include "data.h"
#include "mod.h"
#ifndef PLATFORM_N64
#include "romdata.h"
#include "game/texdecompress.h"
#endif
#include "types.h"

s32 g_NumActiveHeadsPerGender;
u32 var8009cd24;
s32 g_ActiveMaleHeads[8];
s32 g_ActiveFemaleHeads[8];

s32 g_NumBondBodies = 0;
s32 g_NumMaleGuardHeads = 0;
s32 g_NumFemaleGuardHeads = 0;
s32 g_NumMaleGuardTeamHeads = 0;
s32 g_NumFemaleGuardTeamHeads = 0;
s32 var80062b14 = 0;
s32 var80062b18 = 0;

s32 g_BondBodies[] = {
	BODY_DJBOND,
	BODY_CONNERY,
	BODY_DALTON,
	BODY_MOORE,
	-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

s32 g_MaleGuardHeads[] = {
	HEAD_BEAU1,
	HEAD_CHRIST,
	HEAD_DARLING,
	HEAD_JON,
	HEAD_ROSS,
	HEAD_RUSS,
	HEAD_MARK2,
	HEAD_JAMIE,
	HEAD_DUNCAN2,
	HEAD_BRIAN,
	HEAD_STEVEM,
	HEAD_KEITH,
	HEAD_GRANT,
	HEAD_PENNY,
	HEAD_DAVEC,
	HEAD_JONES,
	HEAD_GRAHAM,
	HEAD_SHAUN,
	HEAD_NEIL2,
	HEAD_EDMCG,
	HEAD_MATT_C,
	HEAD_PEER_S,
	HEAD_ANDY_R,
	HEAD_BEN_R,
	HEAD_STEVE_K,
	HEAD_SCOTT_H,
	HEAD_SANCHEZ,
	HEAD_COOK,
	HEAD_PRYCE,
	HEAD_SILKE,
	HEAD_SMITH,
	HEAD_GARETH,
	HEAD_MURCHIE,
	HEAD_WONG,
	HEAD_CARTER,
	HEAD_TINTIN,
	HEAD_MUNTON,
	HEAD_PHELPS,
	HEAD_KEN,
	HEAD_JOEL,
	HEAD_TIM,
	HEAD_ROBIN,
	-1,
};

s32 g_MaleGuardTeamHeads[] = {
	HEAD_BEAU1,
	HEAD_CHRIST,
	HEAD_DARLING,
	HEAD_JON,
	HEAD_ROSS,
	HEAD_RUSS,
	HEAD_MARK2,
	HEAD_JAMIE,
	HEAD_DUNCAN2,
	HEAD_BRIAN,
	HEAD_STEVEM,
	HEAD_KEITH,
	HEAD_GRANT,
	HEAD_PENNY,
	HEAD_DAVEC,
	HEAD_JONES,
	-1,
};

s32 g_FemaleGuardHeads[] = {
	HEAD_LESLIE_S,
	HEAD_ANKA,
	HEAD_EILEEN_T,
	HEAD_EILEEN_H,
	-1,
};

s32 g_FemaleGuardTeamHeads[] = {
	HEAD_LESLIE_S,
	HEAD_ANKA,
	HEAD_EILEEN_T,
	HEAD_EILEEN_H,
	-1,
};

s32 var80062c80 = 0;
s32 g_ActiveMaleHeadsIndex = 0;
s32 g_ActiveFemaleHeadsIndex = 0;

s32 g_FemGuardHeads[3] = {
	HEAD_ALEX,
	HEAD_JULIANNE,
	HEAD_LAURA,
};

u32 bodyGetRace(s32 bodynum)
{
	switch (bodynum) {
	case BODY_SKEDAR:
	case BODY_MINISKEDAR:
	case BODY_SKEDARKING:
		return RACE_SKEDAR;
	case BODY_DRCAROLL:
		return RACE_DRCAROLL;
	case BODY_EYESPY:
		return RACE_EYESPY;
	case BODY_CHICROB:
		return RACE_ROBOT;
	}

	return RACE_HUMAN;
}

bool bodyLoad(s32 bodynum)
{
	if (!g_HeadsAndBodies[bodynum].modeldef) {
		g_HeadsAndBodies[bodynum].modeldef = modeldefLoadToNew(g_HeadsAndBodies[bodynum].filenum);
		return true;
	}

	return false;
}

struct model *body0f02ce8c(s32 bodynum, s32 headnum, struct modeldef *bodymodeldef, struct modeldef *headmodeldef, bool sunglasses, struct model *model, bool isplayer, u8 varyheight)
{
	f32 scale = g_HeadsAndBodies[bodynum].scale * 0.10000001f;
	f32 animscale = g_HeadsAndBodies[bodynum].animscale;
	struct modelnode *node = NULL;
	u32 stack[2];

	// sysLogPrintf(LOG_NOTE, "DEBUG body0f02ce8c ENTER bodynum=%d headnum=%d bodymodeldef=%p headmodeldef=%p isplayer=%d",
	//	bodynum, headnum, (void *)bodymodeldef, (void *)headmodeldef, isplayer);

	if (cheatIsActive(CHEAT_DKMODE)) {
		scale *= 0.8f;
	}

	if (bodymodeldef == NULL) {
		if (g_HeadsAndBodies[bodynum].modeldef == NULL) {
			g_HeadsAndBodies[bodynum].modeldef = modeldefLoadToNew(g_HeadsAndBodies[bodynum].filenum);
		}

		bodymodeldef = g_HeadsAndBodies[bodynum].modeldef;
	}

	modelAllocateRwData(bodymodeldef);

	if (!g_HeadsAndBodies[bodynum].unk00_01) {
		if (bodymodeldef->skel == &g_SkelChr) {
			node = modelGetPart(bodymodeldef, MODELPART_CHR_HEADSPOT);

			if (node != NULL) {
				if (headnum < 0) {
					headmodeldef = func0f18e57c(-1 - headnum, &headnum);
					bodymodeldef->rwdatalen += headmodeldef->rwdatalen;
				} else if (headnum > 0) {
					if (headmodeldef == NULL) {
						// sysLogPrintf(LOG_NOTE, "DEBUG body0f02ce8c: headmodeldef is NULL, loading fresh for headnum=%d normmplay=%d", headnum, g_Vars.normmplayerisrunning);
						if (g_Vars.normmplayerisrunning && !IS4MB()) {
							headmodeldef = modeldefLoadToNew(g_HeadsAndBodies[headnum].filenum);
							g_HeadsAndBodies[headnum].modeldef = headmodeldef;
							g_FileInfo[g_HeadsAndBodies[headnum].filenum & 0xFFFF].loadedsize = 0;
							bodyCalculateHeadOffset(headmodeldef, headnum, bodynum);
						} else {
							headmodeldef = modeldefLoadToNew(g_HeadsAndBodies[headnum].filenum);
							g_HeadsAndBodies[headnum].modeldef = headmodeldef;
							bodyCalculateHeadOffset(headmodeldef, headnum, bodynum);
							}
					} else {
						// sysLogPrintf(LOG_NOTE, "DEBUG body0f02ce8c: headmodeldef NOT NULL (%p), SKIPPING bodyCalculateHeadOffset for headnum=%d", (void *)headmodeldef, headnum);
					}

					modelAllocateRwData(headmodeldef);

					bodymodeldef->rwdatalen += headmodeldef->rwdatalen;

					if (g_HeadsAndBodies[bodynum].canvaryheight && varyheight) {
						// Set height to between 95% and 115%
						f32 frac = RANDOMFRAC() * 0.05f;
						scale *= 2.0f * frac - 0.05f + 1.0f;
					}
				}

				if (!isplayer) {
					if (cheatIsActive(CHEAT_SMALLCHARACTERS)) {
						scale *= 0.4f;
					}

					if (cheatIsActive(CHEAT_DKMODE)) {
						scale *= 1.25f;
					}
				} else {
					if (cheatIsActive(CHEAT_SMALLJO)) {
						scale *= 0.4f;
					}
				}
			}
		} else if (bodymodeldef->skel == &g_SkelSkedar) {
			if (g_HeadsAndBodies[bodynum].canvaryheight && varyheight && bodynum == BODY_SKEDAR) {
				// Set height to between 65% and 85%
				f32 frac = RANDOMFRAC();
				scale *= 2.0f * (0.1f * frac) - 0.1f + 0.75f;
			}

			if (1);
		}
	}

	if (model) {
		if (model->rwdatalen < bodymodeldef->rwdatalen);
	} else {
		model = modelmgrInstantiateModelWithAnim(bodymodeldef);
	}

	if (model) {
		modelSetScale(model, scale);
		modelSetAnimScale(model, animscale);

		if (headmodeldef && !g_HeadsAndBodies[bodynum].unk00_01 && node == NULL) {
			// A body whose skeleton is not g_SkelChr, or has no head spot,
			// cannot take a head: node is still NULL here and
			// modelmgrAttachHead would dereference it. A modconfig that
			// declares such a body (a full-body model like Skedar or
			// Dr Caroll) without `hasownhead 1` lands here from the
			// character previewer. Render the body bare and say why, once.
#ifndef PLATFORM_N64
			static s32 s_lastWarnedBody = -1;
			if (s_lastWarnedBody != bodynum) {
				s_lastWarnedBody = bodynum;
				sysLogPrintf(LOG_WARNING, "body %d has no head spot (skel %p, headspot %s) but hasownhead is 0; head %d not attached - declare `hasownhead 1` on it",
						bodynum, (void *)bodymodeldef->skel, bodymodeldef->skel == &g_SkelChr ? "missing" : "n/a", headnum);
			}
#endif
			headmodeldef = NULL;
		}

		if (headmodeldef && !g_HeadsAndBodies[bodynum].unk00_01) {
			bodymodeldef->rwdatalen -= headmodeldef->rwdatalen;

			modelmgrAttachHead(model, node, headmodeldef);

			if ((s16)*(s32 *)&headmodeldef->skel == SKEL_HEAD) {
				struct modelnode *node2;

				if (!sunglasses) {
					node2 = modelGetPart(headmodeldef, MODELPART_HEAD_SUNGLASSES);

					if (node2) {
						union modelrwdata *rwdata = modelGetNodeRwData(model, node2);
						rwdata->toggle.visible = false;
					}
				}

				node2 = modelGetPart(headmodeldef, MODELPART_HEAD_HUDPIECE);

				if (node2) {
					union modelrwdata *rwdata = modelGetNodeRwData(model, node2);
					rwdata->toggle.visible = false;
				}
			}
		}
	}

	return model;
}

struct model *body0f02d338(s32 bodynum, s32 headnum, struct modeldef *bodymodeldef, struct modeldef *headmodeldef, bool sunglasses, u8 varyheight)
{
	return body0f02ce8c(bodynum, headnum, bodymodeldef, headmodeldef, sunglasses, NULL, false, varyheight);
}

struct model *bodyAllocateModel(s32 bodynum, s32 headnum, u32 spawnflags)
{
	bool sunglasses = false;
	u8 varyheight = true;

	if (spawnflags & SPAWNFLAG_FORCESUNGLASSES) {
		sunglasses = true;
	} else if (spawnflags & SPAWNFLAG_MAYBESUNGLASSES) {
		sunglasses = rngRandom() % 2 == 0;
	}

	if (spawnflags & SPAWNFLAG_FIXEDHEIGHT) {
		varyheight = false;
	}

	return body0f02d338(bodynum, headnum, NULL, NULL, sunglasses, varyheight);
}

s32 body0f02d3f8(void)
{
	return g_BondBodies[var80062c80];
}

s32 bodyChooseHead(s32 bodynum)
{
	s32 head;

	if (g_HeadsAndBodies[bodynum].ismale) {
		head = g_ActiveMaleHeads[g_ActiveMaleHeadsIndex++];

		if (g_ActiveMaleHeadsIndex == g_NumActiveHeadsPerGender) {
			g_ActiveMaleHeadsIndex = 0;
		}
	} else if (bodynum == BODY_FEM_GUARD) {
		head = g_FemGuardHeads[rngRandom() % 3];
	} else {
		head = g_ActiveFemaleHeads[g_ActiveFemaleHeadsIndex++];

		if (g_ActiveFemaleHeadsIndex == g_NumActiveHeadsPerGender) {
			g_ActiveFemaleHeadsIndex = 0;
		}
	}

	return head;
}

/**
 * Read a "packed" chr definition and create a runtime chr from it.
 *
 * Chr definitions are stored in a packed format in each stage's setup file.
 * The packed format is used for space saving reasons.
 */
void bodyAllocateChr(s32 stagenum, struct packedchr *packed, s32 cmdindex)
{
	struct pad pad;
	RoomNum rooms[2];
	struct chrdata *chr;
	struct modeldef *headmodeldef;
	struct model *model;
	struct prop *prop;
	s32 bodynum;
	s32 headnum;
	f32 angle;
	s32 index;

	padUnpack(packed->padnum, PADFIELD_POS | PADFIELD_LOOK | PADFIELD_ROOM, &pad);

	rooms[0] = pad.room;
	rooms[1] = -1;

	if (cdTestVolume(&pad.pos, 20, rooms, CDTYPE_ALL, CHECKVERTICAL_YES, 200, -200) == CDRESULT_COLLISION
			&& packed->chair == -1
			&& (packed->spawnflags & SPAWNFLAG_IGNORECOLLISION) == 0) {
		return;
	}

	if (packed->spawnflags & (SPAWNFLAG_ONLYONA | SPAWNFLAG_ONLYONSA | SPAWNFLAG_ONLYONPA)) {
		if ((packed->spawnflags & (SPAWNFLAG_ONLYONA | SPAWNFLAG_ONLYONSA | SPAWNFLAG_ONLYONPA)) == 0) {
			return;
		}

		if (((packed->spawnflags & SPAWNFLAG_ONLYONA) && lvGetDifficulty() == DIFF_A)
				|| ((packed->spawnflags & SPAWNFLAG_ONLYONSA) && lvGetDifficulty() == DIFF_SA)
				|| ((packed->spawnflags & SPAWNFLAG_ONLYONPA) && lvGetDifficulty() == DIFF_PA)) {
			// ok
		} else {
			return;
		}
	}

	headnum = -55555;
	headmodeldef = NULL;

	if (packed->bodynum == 255) {
		bodynum = body0f02d3f8();
	} else {
		bodynum = packed->bodynum;
	}

	if (!g_HeadsAndBodies[bodynum].unk00_01) {
		if (packed->headnum >= 0) {
			headnum = packed->headnum;
		} else if (headnum == -55555) {
			headnum = bodyChooseHead(bodynum);
		}
	}

	if (headnum < 0) {
		index = -1 - headnum;

		if (index >= 0 && index < 22) {
			headmodeldef = func0f18e57c(index, &headnum);
		}

		model = body0f02ce8c(bodynum, headnum, NULL, headmodeldef, false, NULL, false, false);
	} else {
		model = bodyAllocateModel(bodynum, headnum, packed->spawnflags);
	}

	if (model != NULL) {
		angle = atan2f(pad.look.x, pad.look.z);
		prop = chrAllocate(model, &pad.pos, rooms, angle, ailistFindById(packed->ailistnum));

		if (prop != NULL) {
			propActivate(prop);
			propEnable(prop);

			chr = prop->chr;
			chrSetChrnum(chr, packed->chrnum);
			chr->hearingscale = packed->hearscale / 1000.0f;
			chr->visionrange = packed->viewdist;
			chr->padpreset1 = packed->padpreset;
			chr->chrpreset1 = packed->chrpreset;
			chr->headnum = headnum;
			chr->bodynum = bodynum;
			chr->race = bodyGetRace(chr->bodynum);

			chr->rtracked = false;

			if (bodynum == BODY_DRCAROLL) {
				chr->drcarollimage_left = 0;
				chr->drcarollimage_right = 0;
				chr->height = 185;
				chr->radius = 30;
			} else if (bodynum == BODY_CHICROB) {
				chr->unk348[0] = mempAlloc(sizeof(struct fireslotthing), MEMPOOL_STAGE);
				chr->unk348[1] = mempAlloc(sizeof(struct fireslotthing), MEMPOOL_STAGE);
				chr->unk348[0]->beam = mempAlloc(ALIGN16(sizeof(struct beam)), MEMPOOL_STAGE);
				chr->unk348[1]->beam = mempAlloc(ALIGN16(sizeof(struct beam)), MEMPOOL_STAGE);
				chr->unk348[0]->beam->age = -1;
				chr->unk348[1]->beam->age = -1;
				chr->height = 200;
				chr->radius = 42;
			}

			if (packed->spawnflags & SPAWNFLAG_INVINCIBLE) {
				chr->chrflags |= CHRCFLAG_INVINCIBLE;
			}

			if (packed->spawnflags & SPAWNFLAG_BASICGUARD) {
				chr->hidden |= CHRHFLAG_BASICGUARD;
			}

			if (packed->spawnflags & SPAWNFLAG_ANTINONINTERACTABLE) {
				chr->hidden |= CHRHFLAG_ANTINONINTERACTABLE;
			}

			if (packed->spawnflags & SPAWNFLAG_DONTSHOOTME) {
				chr->hidden |= CHRHFLAG_DONTSHOOTME;
			}

			if (packed->spawnflags & SPAWNFLAG_HIDDEN) {
				chr->chrflags |= CHRCFLAG_HIDDEN;
			}

			if (packed->spawnflags & SPAWNFLAG_RTRACKED) {
				chr->rtracked = true;
			}

			if (packed->spawnflags & SPAWNFLAG_NOBLOOD) {
				chr->noblood = true;
			}

			if (packed->spawnflags & SPAWNFLAG_BLUESIGHT) {
				chr->hidden2 |= CHRH2FLAG_BLUESIGHT;
			}

			chr->flags = packed->flags;
			chr->flags2 = packed->flags2;

			if (cheatIsActive(CHEAT_MARQUIS)) {
				chr->flags2 &= ~CHRFLAG1_NOHANDCOMBAT;
				chr->flags2 |= CHRFLAG1_HANDCOMBATONLY;
			}

			chr->team = packed->team;
			chr->squadron = packed->squadron;
			chr->aibot = NULL;

			if (packed->tude != 4) {
				chr->tude = packed->tude;
			} else {
				chr->tude = rngRandom() % 4;
			}

			chr->voicebox = rngRandom() % 3;

			if (!g_HeadsAndBodies[chr->bodynum].ismale) {
				chr->voicebox = VOICEBOX_FEMALE;
			}

			chr->naturalanim = packed->naturalanim;
			chr->myspecial = packed->chair;
			chr->yvisang = packed->yvisang;

			packed->chrindex = chrslotIndexOf(chr);

			chr->teamscandist = packed->teamscandist;
			chr->convtalk = packed->convtalk;

			if (chr->flags & CHRFLAG0_CAN_HEARSPAWN) {
				chr->chrflags |= CHRCFLAG_CLONEABLE;
			}

			if (!g_Vars.normmplayerisrunning && g_MissionConfig.iscoop && g_Vars.numaibuddies > 0) {
				chr->flags |= CHRFLAG0_AIVSAI;
			}

			if (rngRandom() % 5 == 0) {
				// Make chr punch slower
				chr->flags2 |= CHRFLAG1_ADJUSTPUNCHSPEED;
			}

			if (CHRRACE(chr) == RACE_SKEDAR) {
				chr->chrflags |= CHRCFLAG_FORCEAUTOAIM;
			}
		}
	}
}

struct prop *bodyAllocateEyespy(struct pad *pad, RoomNum room)
{
	RoomNum rooms[2];
	struct prop *prop;
	struct chrdata *chr;
	struct model *model;
	s32 inlift;
	struct prop *lift;
	f32 ground;

	rooms[0] = room;
	rooms[1] = -1;

#if PIRACYCHECKS
	{
		u32 stack[2];
		u32 checksum = 0;
		s32 *ptr = (s32 *)&lvReset;
		s32 *end = (s32 *)&lvConfigureFade;

		while (ptr < end) {
			checksum <<= 1;
			checksum ^= *ptr;
			ptr++;
		}

		if (checksum != CHECKSUM_PLACEHOLDER) {
			s32 *ptr2 = (s32 *)_memaFree;
			s32 *end2 = (s32 *)memaInit;

			while (ptr2 < end2) {
				ptr2[0] = 0;
				ptr2++;
			}
		}
	}
#endif

	model = bodyAllocateModel(BODY_EYESPY, 0, 0);

	if (model) {
		prop = chrAllocate(model, &pad->pos, rooms, 0, ailistFindById(GAILIST_IDLE));

		if (prop) {
			propActivate(prop);
			propEnable(prop);
			chr = prop->chr;
			chrSetChrnum(chr, chrsGetNextUnusedChrnum());
			chr->bodynum = BODY_EYESPY;
			chr->padpreset1 = 0;
			chr->chrpreset1 = 0;
			chr->headnum = 0;
			chr->hearingscale = 0;
			chr->visionrange = 0;
			chr->race = bodyGetRace(chr->bodynum);

			ground = cdFindGroundInfoAtCyl(&pad->pos, 30, rooms, NULL, NULL, NULL, NULL, &inlift, &lift);
			chr->ground = ground;
			chr->manground = ground;

			chr->flags = 0;
			chr->flags2 = 0;
			chr->team = 0;
			chr->squadron = 0;
			chr->maxdamage = 2;
			chr->tude = rngRandom() & 3;
			chr->voicebox = rngRandom() % 3;
			chr->naturalanim = 0;
			chr->myspecial = 0;
			chr->yvisang = 0;
			chr->teamscandist = 0;
			chr->convtalk = 0;
			chr->radius = 26;
			chr->height = 200;
			func0f02e9a0(chr, 0);
			chr->chrflags |= CHRCFLAG_HIDDEN;

#if VERSION >= VERSION_NTSC_1_0
			chr->hidden2 |= CHRH2FLAG_CONSIDERPROXIES;
#else
			chr->hidden |= CHRHFLAG_CONSIDERPROXIES;
#endif

			return prop;
		}
	}

	return NULL;
}

void body0f02ddbf(void)
{
	// empty
}

/**
 * Head bakes.
 *
 * A head's y offset is baked into its vertices, so changing it later means
 * knowing what a given copy already carries. This table remembers that, keyed
 * by the head modeldef's address.
 *
 * Every bake records, a zero one included: the menu buffer and gun memory
 * load new heads at addresses they have used before, and an entry left over
 * from the last head there would be wrong.
 *
 * A head that was never baked (the shared perfect heads) is never in here,
 * and bodyRebakeHead leaves those alone.
 *
 * Size: one private head copy per chr with a head, plus one per player and
 * one per menu model. A stage's chr slots are its setup chrs + players + 10;
 * entries for chrs that have since been freed stay until bodiesReset, so the
 * table is a few times bigger than any vanilla stage needs.
 */
#define MAX_HEADBAKES 512

struct headbake {
	struct modeldef *modeldef;
	s32 headnum;
	s32 offset;
};

static struct headbake g_HeadBakes[MAX_HEADBAKES];
static s32 g_NumHeadBakes = 0;

/**
 * Live adjustment for one head on one body, for a debug panel.
 *
 * While headnum and bodynum match the latched pair, g_HeadFitDebugOffset is
 * added to that pair's offset and g_HeadFitDebugScale multiplies its neck
 * joint scale. The scale shows on the next frame by itself. The offset is
 * baked, so call bodyRebakeHead on each head copy that should move.
 *
 * -1 / -1 latches nothing.
 */
s32 g_HeadFitDebugHeadnum = -1;
s32 g_HeadFitDebugBodynum = -1;
s32 g_HeadFitDebugOffset = 0;
f32 g_HeadFitDebugScale = 1.0f;

static bool headFitDebugMatches(s32 headnum, s32 bodynum)
{
	return g_HeadFitDebugHeadnum >= 0
		&& headnum == g_HeadFitDebugHeadnum
		&& bodynum == g_HeadFitDebugBodynum;
}

/**
 * Head fit.
 *
 * Types 6 and 7 are the GoldenEye families. A GE head is bigger than a PD
 * one and its neck loop sits somewhere else entirely, so a pair with a GE
 * entry in it gets a scale on the neck joint (bodyGetHeadScale) and an
 * offset worked out from where the two neck loops are (bodyGetHeadOffset).
 * The two are independent: the offset is the same at any scale.
 *
 * The pair scales are starting points and are meant to be tuned live.
 * tools/headfit has the measurements behind the constants.
 */
f32 g_HeadFitScaleGeOnPd = 0.92f; // GE head on a PD body
f32 g_HeadFitScalePdOnGe = 1.09f; // PD head on a GE body

#define HEADFIT_NONE 0x7fff

// The top of the neck loop for each type: where most of its heads (rim) and
// bodies (collar) have it. An entry's own rimy / collary is read against
// these. Mr Blonde's body is 30 rather than its measured 69: the vanilla
// offsets for that type only make sense with the collar at his head's rim.
// Maian models were not measured.
static const s16 g_HeadFitRims[8] = { 69, 29, 73, HEADFIT_NONE, 54, 30, 2, -11 };
static const s16 g_HeadFitCollars[8] = { 69, 29, 73, HEADFIT_NONE, 55, 30, 2, -11 };

static bool headFitIsGe(s32 type)
{
	return type == HEADBODYTYPE_GEMALE || type == HEADBODYTYPE_GEFEMALE;
}

static bool headFitIsPd(s32 type)
{
	return !headFitIsGe(type) && type != HEADBODYTYPE_MAIAN;
}

void bodyHeadBakesReset(void)
{
	g_NumHeadBakes = 0;
}

static struct headbake *headBakeFind(struct modeldef *headmodeldef)
{
	s32 i;

	for (i = 0; i < g_NumHeadBakes; i++) {
		if (g_HeadBakes[i].modeldef == headmodeldef) {
			return &g_HeadBakes[i];
		}
	}

	return NULL;
}

static void headBakeRecord(struct modeldef *headmodeldef, s32 headnum, s32 offset)
{
	struct headbake *bake = headBakeFind(headmodeldef);

	if (bake == NULL) {
		if (g_NumHeadBakes >= MAX_HEADBAKES) {
#ifndef PLATFORM_N64
			static bool warned = false;

			if (!warned) {
				warned = true;
				sysLogPrintf(LOG_WARNING, "head bake table is full (%d); heads loaded from here on can't be re-baked until the next stage", MAX_HEADBAKES);
			}
#endif
			return;
		}

		bake = &g_HeadBakes[g_NumHeadBakes++];
		bake->modeldef = headmodeldef;
	}

	bake->headnum = headnum;
	bake->offset = offset;
}

/**
 * The total scale on the neck joint for this head on this body.
 *
 * The in-game joint hook (chrHandleJointPositioned) and the menu model hook
 * both ask here, so anything that scales a head is decided in one place.
 * bodynum is -1 where there is no body, as in the head-only menu preview.
 *
 * That is the head entry's scale, times the pair scale when one of the two
 * is a GE type and the other a PD type. Maians pair at 1.
 *
 * Returns 1 when there is nothing to apply.
 */
f32 bodyGetHeadScale(s32 headnum, s32 bodynum)
{
	f32 scale = 1.0f;

	if (headnum >= 0 && headnum < g_NumHeadsAndBodies) {
		f32 headscale = g_HeadsAndBodies[headnum].scale;

		if (headscale > 0.0f) {
			scale = headscale;
		}
	}

	// headnum 0 is not a head, and a body with its own head has no pair
	if (headnum > 0 && headnum < g_NumHeadsAndBodies
			&& bodynum >= 0 && bodynum < g_NumHeadsAndBodies
			&& !g_HeadsAndBodies[bodynum].unk00_01) {
		s32 headtype = g_HeadsAndBodies[headnum].type;
		s32 bodytype = g_HeadsAndBodies[bodynum].type;
		f32 pairscale = 1.0f;

		if (headFitIsGe(headtype) && headFitIsPd(bodytype)) {
			pairscale = g_HeadFitScaleGeOnPd;
		} else if (headFitIsPd(headtype) && headFitIsGe(bodytype)) {
			pairscale = g_HeadFitScalePdOnGe;
		}

		if (pairscale > 0.0f) {
			scale *= pairscale;
		}
	}

	if (headFitDebugMatches(headnum, bodynum) && g_HeadFitDebugScale > 0.0f) {
		scale *= g_HeadFitDebugScale;
	}

	return scale;
}

/**
 * The head type x body type part of the offset: the vanilla table.
 *
 * jpnoffset is the JPN head/body number term. JPN adds the head type's term
 * to it; the other versions set the value and so discard it.
 */
static s32 headTypeOffset(s32 headtype, s32 bodytype, s32 jpnoffset)
{
	s32 offset = jpnoffset;

#if VERSION >= VERSION_JPN_FINAL
	switch (headtype) {
	default:
	case HEADBODYTYPE_FEMALE:
		offset += 0;
		break;
	case HEADBODYTYPE_MAIAN:
		offset += 0;
		break;
	case HEADBODYTYPE_DEFAULT:
		offset -= 35;
		break;
	case HEADBODYTYPE_MRBLONDE:
		offset += 0;
		break;
	case HEADBODYTYPE_CASS:
		offset -= 20;
		break;
	case HEADBODYTYPE_FEMALEGUARD:
		offset -= 40;
		break;
	}
#else
	// Same as JPN, but sets the value rather than adjusts
	switch (headtype) {
	default:
	case HEADBODYTYPE_FEMALE:
		offset = 0;
		break;
	case HEADBODYTYPE_MAIAN:
		offset = 0;
		break;
	case HEADBODYTYPE_DEFAULT:
		offset = -35;
		break;
	case HEADBODYTYPE_MRBLONDE:
		offset = 0;
		break;
	case HEADBODYTYPE_CASS:
		offset = -20;
		break;
	case HEADBODYTYPE_FEMALEGUARD:
		offset = -40;
		break;
	}
#endif

	switch (bodytype) {
	case HEADBODYTYPE_FEMALE:
		break;
	case HEADBODYTYPE_MAIAN:
		offset -= 30;
		break;
	case HEADBODYTYPE_DEFAULT:
		offset += 35;
		break;
	case HEADBODYTYPE_MRBLONDE:
		break;
	case HEADBODYTYPE_CASS:
		offset += 20;
		break;
	case HEADBODYTYPE_FEMALEGUARD:
		offset += 40;
		break;
	}

	if (bodytype == HEADBODYTYPE_FEMALE) {
		if (headtype == HEADBODYTYPE_DEFAULT
				|| headtype == HEADBODYTYPE_MRBLONDE) {
			offset -= 10;
		} else if (headtype == HEADBODYTYPE_CASS
				|| headtype == HEADBODYTYPE_FEMALEGUARD) {
			offset -= 5;
		}
	} else if (bodytype == HEADBODYTYPE_CASS
			&& (headtype == HEADBODYTYPE_DEFAULT
				|| headtype == HEADBODYTYPE_MRBLONDE)) {
		offset -= 5;
	}

	return offset;
}

/**
 * JPN only: Joanna's heads sit lower on anyone else's body.
 */
static s32 headJpnOffset(s32 headnum, s32 bodynum)
{
	s32 offset = 0;

#if VERSION >= VERSION_JPN_FINAL
	switch (headnum) {
	case HEAD_DARK_COMBAT:
	case HEAD_DARK_FROCK:
	case HEAD_DARKAQUA:
	case HEAD_DARK_SNOW:
		switch (bodynum) {
		case BODY_DARK_COMBAT:
		case BODY_DARK_FROCK:
		case BODY_DARK_TRENCH:
		case BODY_DARK_RIPPED:
		case BODY_DARK_AF1:
		case BODY_DARKWET:
		case BODY_DARKAQUALUNG:
		case BODY_DARKSNOW:
		case BODY_DARKLAB:
		case BODY_DARK_LEATHER:
		case BODY_DARK_NEGOTIATOR:
			break;
		default:
			offset = -12;
			break;
		}
		break;
	}
#endif

	return offset;
}

/**
 * The offset the vanilla game gives this pair, the entry's yoffset included.
 *
 * Same type and nothing else to add is 0 without consulting the table. That
 * is not the same as the table's answer: a Maian head on a Maian body would
 * come out at -30.
 */
static s32 headVanillaOffset(s32 headnum, s32 bodynum)
{
	s32 headtype = g_HeadsAndBodies[headnum].type;
	s32 bodytype = g_HeadsAndBodies[bodynum].type;
	s32 jpnoffset = headJpnOffset(headnum, bodynum);

	if (headtype == bodytype && jpnoffset == 0 && g_HeadsAndBodies[headnum].yoffset == 0) {
		return 0;
	}

	return headTypeOffset(headtype, bodytype, jpnoffset) + g_HeadsAndBodies[headnum].yoffset;
}

/**
 * The offset that puts the top of the head's neck loop level with the top of
 * the body's, for a pair the vanilla table can't answer on its own: one with
 * a GE type in it, or with an entry that carries its own rimy / collary.
 *
 *     N = F + (RIM[headtype] - rimy) + (collary - COL[bodytype])
 *
 * F is the vanilla table's number when both types are PD ones, and
 * COL[bodytype] - RIM[headtype] when either is GE. An entry without a number
 * of its own adds nothing for its bracket. The head entry's yoffset goes on
 * top, as it always has.
 *
 * The head scale does not come into it. The body's collar is drawn on the
 * neck joint too, so whatever scales the head scales the collar with it,
 * about the same origin, and two loops that are level at one scale are level
 * at every scale.
 *
 * Two GE entries of the same type still go through here: a head on its own
 * body comes out at 0 because its rimy is that body's collary, and any other
 * pair needs the difference.
 */
static s32 headFitOffset(s32 headnum, s32 bodynum)
{
	struct headorbody *head = &g_HeadsAndBodies[headnum];
	struct headorbody *body = &g_HeadsAndBodies[bodynum];
	s32 headtype = head->type;
	s32 bodytype = body->type;
	s32 rim = g_HeadFitRims[headtype];
	s32 collar = g_HeadFitCollars[bodytype];
	s32 offset;

	if (headFitIsGe(headtype) || headFitIsGe(bodytype)) {
		offset = collar - rim;
	} else if (headtype == bodytype) {
		offset = 0;
	} else {
		offset = headTypeOffset(headtype, bodytype, 0);
	}

	if (head->hasrimy && rim != HEADFIT_NONE) {
		offset += rim - head->rimy;
	}

	if (body->hascollary && collar != HEADFIT_NONE) {
		offset += body->collary - collar;
	}

	return offset + headJpnOffset(headnum, bodynum) + head->yoffset;
}

/**
 * The y offset this head should carry on this body, in head model units.
 *
 * Reads the tables only; touches no model.
 *
 * Two vanilla types with no rimy / collary on either entry get exactly the
 * vanilla number. So does a GE type against a Maian, which has no constants:
 * the vanilla table treats 6 and 7 as it always did, as nothing in particular.
 */
s32 bodyGetHeadOffset(s32 headnum, s32 bodynum)
{
	s32 headtype = g_HeadsAndBodies[headnum].type;
	s32 bodytype = g_HeadsAndBodies[bodynum].type;
	bool ge = headFitIsGe(headtype) || headFitIsGe(bodytype);
	bool maian = headtype == HEADBODYTYPE_MAIAN || bodytype == HEADBODYTYPE_MAIAN;
	bool fields = g_HeadsAndBodies[headnum].hasrimy || g_HeadsAndBodies[bodynum].hascollary;
	s32 offset;

	if ((ge && !maian) || (!ge && fields)) {
		offset = headFitOffset(headnum, bodynum);
	} else {
		offset = headVanillaOffset(headnum, bodynum);
	}

	if (headFitDebugMatches(headnum, bodynum)) {
		offset += g_HeadFitDebugOffset;
	}

	return offset;
}

/**
 * Move a head's vertices and bbox by delta.
 *
 * Vertices are s16. If any of them would leave that range nothing is moved
 * and false is returned, so the recorded offset stays true.
 */
static bool headBakeApply(struct modeldef *headmodeldef, s32 delta)
{
	struct modelnode *node;
	struct modelnode *prev;
	struct modelrodata_bbox *bbox;
	Gfx *gdl;
	s32 i;

	if (delta == 0) {
		return true;
	}

	node = NULL;

	do {
		prev = node;

		modelIterateDisplayLists(headmodeldef, &node, &gdl);

		if (node && node != prev && node->type == MODELNODETYPE_DL) {
			struct modelrodata_dl *rodata = &node->rodata->dl;

			for (i = 0; i < rodata->numvertices; i++) {
				s32 y = rodata->vertices[i].y + delta;

				if (y < -32768 || y > 32767) {
#ifndef PLATFORM_N64
					sysLogPrintf(LOG_WARNING, "head offset %d would take a vertex out of range (y %d); head left where it was", delta, y);
#endif
					return false;
				}
			}
		}
	} while (node);

	node = NULL;

	do {
		prev = node;

		modelIterateDisplayLists(headmodeldef, &node, &gdl);

		if (node && node != prev && node->type == MODELNODETYPE_DL) {
			struct modelrodata_dl *rodata = &node->rodata->dl;

			for (i = 0; i < rodata->numvertices; i++) {
				rodata->vertices[i].y += delta;
			}
		}
	} while (node);

	bbox = modeldefFindBboxRodata(headmodeldef);

	if (bbox != NULL) {
		bbox->ymin += delta;
		bbox->ymax += delta;
	}

	return true;
}

static bool headIsBakeable(struct modeldef *headmodeldef)
{
	return (s16)(*(s32 *)&headmodeldef->skel) == SKEL_HEAD;
}

/**
 * Tweak the head's Y offset to suit the body.
 *
 * By default, heads and their matching bodies align perfectly and don't need
 * any tweaking. This function is used in multiplayer where players can put any
 * heads on any bodies.
 *
 * Call this once, on a freshly loaded head. To change the offset of a head
 * that has been through here, use bodyRebakeHead.
 */
void bodyCalculateHeadOffset(struct modeldef *headmodeldef, s32 headnum, s32 bodynum)
{
	s32 offset = 0;

	// sysLogPrintf(LOG_NOTE, "DEBUG bodyCalculateHeadOffset ENTER headnum=%d bodynum=%d headtype=%d bodytype=%d yoffset=%d",
	//	headnum, bodynum, g_HeadsAndBodies[headnum].type, g_HeadsAndBodies[bodynum].type, g_HeadsAndBodies[headnum].yoffset);

	if (headIsBakeable(headmodeldef)) {
		offset = bodyGetHeadOffset(headnum, bodynum);

		// sysLogPrintf(LOG_NOTE, "DEBUG bodyCalculateHeadOffset final offset=%d (yoffset=%d)", offset, g_HeadsAndBodies[headnum].yoffset);

		if (!headBakeApply(headmodeldef, offset)) {
			offset = 0;
		}
	}

	headBakeRecord(headmodeldef, headnum, offset);
}

/**
 * Bring a baked head to the offset its pair asks for now.
 *
 * For when the answer has changed since the head was loaded: an entry's
 * yoffset, rimy or collary was edited, or the debug pair moved. Only the difference
 * is applied.
 *
 * Does nothing to a head that bodyCalculateHeadOffset has not seen, or that
 * it saw as a different head. That keeps the shared perfect heads, which are
 * never baked, out of reach, and covers an address a different head has
 * since been loaded at without a bake.
 *
 * bodynum may differ from the one the head was baked for.
 */
void bodyRebakeHead(struct modeldef *headmodeldef, s32 headnum, s32 bodynum)
{
	struct headbake *bake;
	s32 offset;

	if (headmodeldef == NULL) {
		return;
	}

	bake = headBakeFind(headmodeldef);

	if (bake == NULL || bake->headnum != headnum || !headIsBakeable(headmodeldef)) {
		return;
	}

	offset = bodyGetHeadOffset(headnum, bodynum);

	if (headBakeApply(headmodeldef, offset - bake->offset)) {
		bake->offset = offset;
	}
}
