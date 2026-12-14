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

// FoJo additions (Calico/Poplin) are appended at runtime by
// fojoPatchGuardHeads() after modconfig.txt has registered them, so this
// list only carries the vanilla heads at startup.
s32 g_FemaleGuardHeads[] = {
	HEAD_LESLIE_S,
	HEAD_ANKA,
	HEAD_EILEEN_T,
	HEAD_EILEEN_H,
	-1, // placeholder slot for FoJo Calico
	-1, // placeholder slot for FoJo Poplin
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

// Fill the FoJo placeholder slots in g_FemaleGuardHeads with whatever
// HeadsAndBodies indices the active modconfig actually registered for
// Calico (head_catherine) and Poplin (head_foslerfer). Slots whose names
// don't resolve get compacted out so the random-pick logic never lands on
// a -1 sentinel.
void fojoPatchGuardHeads(void)
{
	static const struct { const char *name; s32 placeholderSlot; } slots[] = {
		{ "head_catherine",  4 }, // Calico
		{ "head_foslerfer",  5 }, // Poplin
	};

	for (s32 i = 0; i < (s32)(sizeof(slots) / sizeof(slots[0])); ++i) {
		s32 headnum = modLookupHeadnumByName(slots[i].name);
		if (headnum >= 0) {
			g_FemaleGuardHeads[slots[i].placeholderSlot] = headnum;
		}
	}

	// Compact: shift entries down so leading slots are valid and the array
	// terminates at the first -1 (matches bodiesInit's count loop).
	s32 dst = 0;
	for (s32 src = 0; g_FemaleGuardHeads[src] != -1; ++src) {
		if (g_FemaleGuardHeads[src] >= 0) {
			g_FemaleGuardHeads[dst++] = g_FemaleGuardHeads[src];
		}
	}
	g_FemaleGuardHeads[dst] = -1;
	g_NumFemaleGuardHeads = dst;
}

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

#ifndef PLATFORM_N64
// Character-model swap (pd.model_swap), from Kai (be46717). The overlay ROM
// and the file redirect live in port/src/romdata.c; this side decides which
// files are redirected, swaps the loaded modeldefs and rebuilds the live chrs.
//
// Only vanilla (untagged) body/head files are swapped: the overlay is a stock
// PD ROM layout, so a mod-owned character file has nothing to swap to.

// Private texture pool for swapped models: overlay textures load here (once,
// shared across all swapped models) so they don't alias the base game's cached
// textures in g_TexSharedPool. Referenced by modeldefLoad. Allocated from the
// port heap on the first swap-on (Kai used MEMPOOL_PERMANENT, which is too
// small for 6 MB here), so it survives stage changes and acts as a persistent
// overlay-texture cache.
struct texpool g_ModelSwapTexPool;
static bool g_ModelSwapTexPoolReady = false;
#define MODELSWAP_TEXPOOL_BYTES (6 * 1024 * 1024)

// # of live chrs whose overlay body/head produced no modeldef this rebuild
// (they keep the base model). Reported by the model-swap toggle log.
static s32 g_ModelSwapNullLoads = 0;

// Per-stage modeldef cache for the two model sources: [0] = base ROM,
// [1] = overlay ROM. g_HeadsAndBodies[].modeldef holds whichever source is
// live and the other one parks here, so a toggle SWAPS pointers instead of
// reloading every body/head. Every modeldef load comes out of MEMPOOL_STAGE,
// which has no free, so reloading on each toggle leaked a full set of
// body+head modeldefs until mempAlloc failed mid-stage. Now each source loads
// at most once per stage. Cleared by modelSwapResetDefCache() from
// bodiesReset: MEMPOOL_STAGE is wiped at stage load, so every cached pointer
// dangles across a stage change.
#define MODELSWAP_MAX_HEADSBODIES 2048
static struct modeldef *g_ModelSwapDefCache[2][MODELSWAP_MAX_HEADSBODIES];

static bool modelSwapFileIsSwappable(u32 filenum)
{
	return filenum != 0 && MOD_FILEID_MOD((s32)filenum) < 0
		&& filenum < ROMDATA_MODELSWAP_MAX_FILES;
}

void modelSwapResetDefCache(void)
{
	s32 i;

	for (i = 0; i < MODELSWAP_MAX_HEADSBODIES; i++) {
		g_ModelSwapDefCache[0][i] = NULL;
		g_ModelSwapDefCache[1][i] = NULL;
	}
}

// A chr's child props can have their model ATTACHED to the chr's body model:
// attachedtomodel points at chr->model and attachedtonode at a node inside
// that model's definition. When the body is swapped to a fresh model with a
// DIFFERENT definition, those two pointers dangle into the old (freed) model.
// Re-point every affected child at the new body model and re-resolve its
// attach node against the new definition (same bodynum, so the skeleton is
// identical). Called after the body re-link but before the old model is freed.
//
// Walk the chr's ACTUAL child list rather than weapons_held[]: props get
// attached to a body model from more places than the gun/hat slots (objEmbed
// hangs a stuck knife/dart off whichever body node was hit).
static void modelSwapReattachHeld(struct chrdata *chr, struct model *old)
{
	struct model *body = chr->model;
	struct prop *child;
	bool skedar;

	if (body == NULL || body->definition == NULL || chr->prop == NULL) {
		return;
	}

	skedar = (body->definition->skel == &g_SkelSkedar);

	for (child = chr->prop->child; child != NULL; child = child->next) {
		struct defaultobj *obj;
		struct modelnode *node = NULL;
		struct model *childmodel;

		// prop->obj is a union member: only read it for the types that
		// actually have one.
		if (child->type != PROPTYPE_OBJ && child->type != PROPTYPE_WEAPON
				&& child->type != PROPTYPE_DOOR) {
			continue;
		}

		obj = child->obj;

		if (obj == NULL || obj->model == NULL) {
			continue;
		}

		childmodel = obj->model;

		if (childmodel->attachedtomodel != old && childmodel->attachedtomodel != NULL) {
			continue; // hangs off something else entirely — leave it alone
		}

		if (child == chr->weapons_held[HAND_RIGHT]) {
			node = modelGetPart(body->definition,
					skedar ? MODELPART_SKEDAR_RIGHTHAND : MODELPART_CHR_RIGHTHAND);
		} else if (child == chr->weapons_held[HAND_LEFT]) {
			node = modelGetPart(body->definition,
					skedar ? MODELPART_SKEDAR_LEFTHAND : MODELPART_CHR_LEFTHAND);
		} else if (child == chr->weapons_held[2] && !skedar) {
			// Hat slot — skedar has no hats.
			node = modelGetPart(body->definition, MODELPART_CHR_0006);
		} else if (childmodel->attachedtonode) {
			// Anything else (embedded projectiles) hangs off an arbitrary body
			// node: both definitions are the same bodynum and share a
			// skeleton, so map the old attach node onto the new one by matrix
			// index.
			s32 mtxindex = modelFindNodeMtxIndex(childmodel->attachedtonode, 0);

			if (mtxindex >= 0) {
				node = modelFindNodeByMtxIndex(body, mtxindex);
			}
		}

		if (node) {
			childmodel->attachedtomodel = body;
			childmodel->attachedtonode = node;
		} else {
			// No equivalent node in the new definition: detach, so the item
			// stops being drawn on the body instead of walking the freed model.
			childmodel->attachedtomodel = NULL;
			childmodel->attachedtonode = NULL;
		}
	}
}

// Rebuild every live non-player chr's body+head model IN PLACE, so the swap
// takes effect immediately instead of only on respawn. chr0f020b14 SKIPS
// chrInit for an existing chr, so health/AI/inventory are preserved. Corpses
// and players are skipped. Called from the Lua tick (after tick, before
// render), which is a safe boundary.
static s32 modelSwapRebuildLiveChrs(void)
{
	s32 i;
	s32 rebuilt = 0;

	if (chrsGetNumSlots() <= 0) {
		return 0;
	}

	for (i = 0; i < chrsGetNumSlots(); i++) {
		struct chrdata *chr = chrslotGet(i);
		struct model *old;
		struct model *neu;
		struct coord pos;
		RoomNum rooms[8];
		f32 faceangle;

		if (chr->prop == NULL || chr->model == NULL) {
			continue; // no live model
		}
		if (chr->prop->type != PROPTYPE_CHR) {
			continue; // players / non-chr props handled elsewhere
		}
		if (chrIsDead(chr)) {
			continue; // leave corpses as they are
		}
		if (chr->bodynum < 0 || chr->bodynum >= g_NumHeadsAndBodies
				|| !modelSwapFileIsSwappable(g_HeadsAndBodies[chr->bodynum].filenum)) {
			continue; // mod-owned body: nothing to swap to
		}

		// chr0f020b14 re-grounds what it re-links, and cdFindGroundInfoAtCyl
		// reports "no floor" as a huge negative sentinel, which would drop the
		// chr far under the map. Skip anyone standing where no floor can be
		// found (airborne, on a lift); they get swapped on their next respawn.
		{
			struct coord testpos;
			f32 ground;

			testpos.x = chr->prop->pos.x;
			testpos.y = chr->prop->pos.y + 100.0f;
			testpos.z = chr->prop->pos.z;

			ground = cdFindGroundInfoAtCyl(&testpos, chr->radius, chr->prop->rooms,
					NULL, NULL, NULL, NULL, NULL, NULL);

			if (ground <= -100000.0f) {
				continue;
			}
		}

		old = chr->model;
		faceangle = chrGetInverseTheta(chr);
		pos.x = chr->prop->pos.x;
		pos.y = chr->prop->pos.y;
		pos.z = chr->prop->pos.z;
		roomsCopy(chr->prop->rooms, rooms);

		// bodyAllocateModel brackets the overlay-texture redirect itself (so
		// respawns get it too).
		neu = bodyAllocateModel(chr->bodynum, chr->headnum, 0);
		if (neu) {
			chr0f020b14(chr->prop, neu, &pos, rooms, faceangle, NULL);
			// chr0f020b14 set chr->model = neu; re-hang the attached children
			// on it before the old model is freed.
			modelSwapReattachHeld(chr, old);

			// chr0f020b14 is the spawn-time linker: it leaves the fresh model
			// with a zeroed anim (T-pose) and a default chrinfo rwdata. Both
			// models are the same bodynum, so the anim struct and the root
			// chrinfo rwdata are layout-identical: copy them across.
			modelCopyAnimData(old, neu);

			if ((old->definition->rootnode->type & 0xff) == MODELNODETYPE_CHRINFO
					&& (neu->definition->rootnode->type & 0xff) == MODELNODETYPE_CHRINFO) {
				union modelrwdata *oldrw = modelGetNodeRwData(old, old->definition->rootnode);
				union modelrwdata *newrw = modelGetNodeRwData(neu, neu->definition->rootnode);

				if (oldrw && newrw) {
					newrw->chrinfo = oldrw->chrinfo;
				}
			}

			modelmgrFreeModel(old);
			rebuilt++;
		} else {
			// The overlay file produced no usable modeldef; the chr keeps its
			// old model.
			g_ModelSwapNullLoads++;
		}
	}

	return rebuilt;
}

// Turn the character-model swap on/off. Flags every vanilla character
// body/head (and first-person hands) file for redirection to the overlay ROM,
// swaps the loaded modeldefs with the parked set for the other source, drops
// the file cache so any load that does happen re-reads, then rebuilds every
// live chr in place so the swap is visible immediately.
void modelSwapSetActive(bool on)
{
	s32 i;
	s32 count;
	bool changed = (on != 0) != (g_ModelSwapActive != 0);

	if (!g_ModelRomActive) {
		return; // no overlay loaded; nothing to swap
	}

	count = g_NumHeadsAndBodies;
	if (count > MODELSWAP_MAX_HEADSBODIES) {
		count = MODELSWAP_MAX_HEADSBODIES;
	}

	// Rebuild the redirect set from the live body/head table.
	for (i = 0; i < ROMDATA_MODELSWAP_MAX_FILES; i++) {
		g_ModelSwapFiles[i] = 0;
	}
	if (on) {
		for (i = 0; i < count && g_HeadsAndBodies[i].filenum; i++) {
			if (modelSwapFileIsSwappable(g_HeadsAndBodies[i].filenum)) {
				g_ModelSwapFiles[g_HeadsAndBodies[i].filenum] = 1;
			}
			if (modelSwapFileIsSwappable(g_HeadsAndBodies[i].handfilenum)) {
				g_ModelSwapFiles[g_HeadsAndBodies[i].handfilenum] = 1;
			}
		}
	}

	g_ModelSwapActive = on ? 1 : 0;

	if (changed) {
		s32 rebuilt;
		s32 probefile;
		s32 probecn;
		s32 leaving = on ? 0 : 1;   // model source being switched away from
		s32 entering = on ? 1 : 0;  // model source being switched to

		// Ensure the private overlay-texture pool exists. If it can't be had,
		// texturing stays base and only geometry swaps.
		if (on && g_ModelSwapTexList != NULL && !g_ModelSwapTexPoolReady) {
			u8 *poolmem = sysMemAlloc(ALIGN16(MODELSWAP_TEXPOOL_BYTES));
			if (poolmem) {
				texInitPool(&g_ModelSwapTexPool, poolmem, MODELSWAP_TEXPOOL_BYTES);
				g_ModelSwapTexPoolReady = true;
			}
		}

		// Park the modeldefs of the source being left and adopt the ones
		// already loaded for the source being entered (NULL the first time,
		// so they load on demand).
		for (i = 0; i < count && g_HeadsAndBodies[i].filenum; i++) {
			if (!modelSwapFileIsSwappable(g_HeadsAndBodies[i].filenum)) {
				continue;
			}
			g_ModelSwapDefCache[leaving][i] = g_HeadsAndBodies[i].modeldef;
			g_HeadsAndBodies[i].modeldef = g_ModelSwapDefCache[entering][i];
			g_FileInfo[g_HeadsAndBodies[i].filenum & 0xffff].loadedsize = 0;
			if (modelSwapFileIsSwappable(g_HeadsAndBodies[i].handfilenum)) {
				g_FileInfo[g_HeadsAndBodies[i].handfilenum & 0xffff].loadedsize = 0;
			}
		}

		// Diagnostics: zero the redirect counters so they reflect just this
		// toggle's rebuild loads, then probe whether the first body file
		// resolves to a same-named file in the overlay ROM.
		g_ModelSwapRedirects = 0;
		g_ModelSwapMisses = 0;
		g_ModelSwapNullLoads = 0;
		probefile = (s32)g_HeadsAndBodies[0].filenum;
		probecn = romdataModelRomFileGetNumForName(romdataFileGetName(probefile));

		rebuilt = modelSwapRebuildLiveChrs();

		sysLogPrintf(LOG_NOTE,
				"modelswap: %s chrs=%d rebuilt=%d nullloads=%d redirects=%d misses=%d probe(file=%d '%s' -> overlay=%d)",
				on ? "ON" : "OFF", chrsGetNumSlots(), rebuilt,
				g_ModelSwapNullLoads, g_ModelSwapRedirects, g_ModelSwapMisses,
				probefile, romdataFileGetName(probefile) ? romdataFileGetName(probefile) : "?", probecn);
	}
}

bool modelSwapRomLoaded(void)
{
	return g_ModelRomActive != 0;
}
#endif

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

#ifndef PLATFORM_N64
	// Model swap: this is the single choke point every character body/head
	// load passes through (spawn, respawn and the live rebuild), so bracket
	// the overlay-texture redirect here. Swapped models draw the overlay's
	// textures from the private pool. World/gun textures don't pass through
	// here, so they're unaffected.
	if (g_ModelSwapActive && g_ModelSwapTexPoolReady && g_ModelSwapTexList != NULL) {
		struct model *model;

		g_ModelSwapTexActive = 1;
		model = body0f02d338(bodynum, headnum, NULL, NULL, sunglasses, varyheight);
		g_ModelSwapTexActive = 0;
		return model;
	}
#endif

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

			if (aiBuddiesActive()) {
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
 * bodyHeadFitLatch and the functions after it (game/headfit.h) do all of
 * that; set these directly only with a reason.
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

// headnum 0 is not a head, and a body with its own head has no pair
static bool headFitIsPair(s32 headnum, s32 bodynum)
{
	return headnum > 0 && headnum < g_NumHeadsAndBodies
		&& bodynum >= 0 && bodynum < g_NumHeadsAndBodies
		&& !g_HeadsAndBodies[bodynum].unk00_01;
}

void bodyMonsterfyReset(void);

void bodyHeadBakesReset(void)
{
	g_NumHeadBakes = 0;
	bodyMonsterfyReset();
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
 *
 * The three factors are handed back as well, each 1 where it has nothing to
 * say, for bodyGetHeadFitBreakdown.
 */
static f32 headFitScale(s32 headnum, s32 bodynum, f32 *entryscale, f32 *pairscale, f32 *debugscale)
{
	f32 scale = 1.0f;

	*entryscale = 1.0f;
	*pairscale = 1.0f;
	*debugscale = 1.0f;

	if (headnum >= 0 && headnum < g_NumHeadsAndBodies) {
		f32 headscale = g_HeadsAndBodies[headnum].scale;

		if (headscale > 0.0f) {
			*entryscale = headscale;
			scale = headscale;
		}
	}

	if (headFitIsPair(headnum, bodynum)) {
		s32 headtype = g_HeadsAndBodies[headnum].type;
		s32 bodytype = g_HeadsAndBodies[bodynum].type;
		f32 familyscale = 1.0f;

		if (headFitIsGe(headtype) && headFitIsPd(bodytype)) {
			familyscale = g_HeadFitScaleGeOnPd;
		} else if (headFitIsPd(headtype) && headFitIsGe(bodytype)) {
			familyscale = g_HeadFitScalePdOnGe;
		}

		if (familyscale > 0.0f) {
			*pairscale = familyscale;
			scale *= familyscale;
		}
	}

	if (headFitDebugMatches(headnum, bodynum) && g_HeadFitDebugScale > 0.0f) {
		*debugscale = g_HeadFitDebugScale;
		scale *= g_HeadFitDebugScale;
	}

	return scale;
}

f32 bodyGetHeadScale(s32 headnum, s32 bodynum)
{
	f32 entryscale;
	f32 pairscale;
	f32 debugscale;

	return headFitScale(headnum, bodynum, &entryscale, &pairscale, &debugscale);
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
static s32 headFitOffset(s32 headnum, s32 bodynum, struct headfitbreakdown *fit)
{
	struct headorbody *head = &g_HeadsAndBodies[headnum];
	struct headorbody *body = &g_HeadsAndBodies[bodynum];
	s32 headtype = head->type;
	s32 bodytype = body->type;
	s32 rim = g_HeadFitRims[headtype];
	s32 collar = g_HeadFitCollars[bodytype];

	if (headFitIsGe(headtype) || headFitIsGe(bodytype)) {
		fit->base = collar - rim;
	} else if (headtype == bodytype) {
		fit->base = 0;
	} else {
		fit->base = headTypeOffset(headtype, bodytype, 0);
	}

	if (head->hasrimy && rim != HEADFIT_NONE) {
		fit->rimterm = rim - head->rimy;
	}

	if (body->hascollary && collar != HEADFIT_NONE) {
		fit->collarterm = body->collary - collar;
	}

	return fit->base + fit->rimterm + fit->collarterm + fit->jpn + fit->yoffset;
}

/**
 * The offset for a pair and what it is made of. Everything that decides a
 * head's offset is decided here; bodyGetHeadOffset returns fit->offset.
 *
 * Two vanilla types with no rimy / collary on either entry get exactly the
 * vanilla number. So does a GE type against a Maian, which has no constants:
 * the vanilla table treats 6 and 7 as it always did, as nothing in particular.
 *
 * Fills the offset half of fit and leaves the scales alone.
 */
static void headFitFill(s32 headnum, s32 bodynum, struct headfitbreakdown *fit)
{
	struct headorbody *head = &g_HeadsAndBodies[headnum];
	struct headorbody *body = &g_HeadsAndBodies[bodynum];
	s32 headtype = head->type;
	s32 bodytype = body->type;
	s32 rim = g_HeadFitRims[headtype];
	s32 collar = g_HeadFitCollars[bodytype];
	bool ge = headFitIsGe(headtype) || headFitIsGe(bodytype);
	bool maian = headtype == HEADBODYTYPE_MAIAN || bodytype == HEADBODYTYPE_MAIAN;
	bool fields = head->hasrimy || body->hascollary;

	fit->headtype = headtype;
	fit->bodytype = bodytype;
	fit->latched = headFitDebugMatches(headnum, bodynum);
	fit->base = 0;
	fit->rimterm = 0;
	fit->collarterm = 0;
	fit->jpn = headJpnOffset(headnum, bodynum);
	fit->yoffset = head->yoffset;
	fit->debugoffset = 0;

	if ((ge && !maian) || (!ge && fields)) {
		fit->path = ge ? HEADFITPATH_GE : HEADFITPATH_ENTRY;
		fit->offset = headFitOffset(headnum, bodynum, fit);
	} else {
		fit->path = ge ? HEADFITPATH_MAIAN : HEADFITPATH_VANILLA;
		fit->offset = headVanillaOffset(headnum, bodynum);

		// the table's own number is what is left once the named terms are out
		fit->base = fit->offset - fit->jpn - fit->yoffset;
	}

	if (fit->latched) {
		fit->debugoffset = g_HeadFitDebugOffset;
		fit->offset += g_HeadFitDebugOffset;
	}

	fit->hasrim = rim != HEADFIT_NONE;
	fit->rimisentry = fit->hasrim && head->hasrimy;
	fit->rim = fit->rimisentry ? head->rimy : (fit->hasrim ? rim : 0);

	fit->hascollar = collar != HEADFIT_NONE;
	fit->collarisentry = fit->hascollar && body->hascollary;
	fit->collar = fit->collarisentry ? body->collary : (fit->hascollar ? collar : 0);
}

/**
 * The y offset this head should carry on this body, in head model units.
 *
 * Reads the tables only; touches no model.
 */
s32 bodyGetHeadOffset(s32 headnum, s32 bodynum)
{
	struct headfitbreakdown fit;

	headFitFill(headnum, bodynum, &fit);

	return fit.offset;
}

/**
 * bodyGetHeadOffset and bodyGetHeadScale for a pair, with their parts: for a
 * panel or a console verb that shows where a number came from.
 */
s32 bodyGetHeadFitBreakdown(s32 headnum, s32 bodynum, struct headfitbreakdown *out)
{
	static const struct headfitbreakdown none = { 0 };

	*out = none;
	out->entryscale = 1.0f;
	out->pairscale = 1.0f;
	out->debugscale = 1.0f;
	out->scale = 1.0f;

	if (!headFitIsPair(headnum, bodynum)) {
		return 0;
	}

	headFitFill(headnum, bodynum, out);
	out->scale = headFitScale(headnum, bodynum, &out->entryscale, &out->pairscale, &out->debugscale);

	return 1;
}

/**
 * Move a head's vertices and bbox by delta.
 *
 * Vertices are s16. If any of them would leave that range nothing is moved
 * and false is returned, so the recorded offset stays true.
 */
/**
 * modelAttachHead points the head's root nodes at the body's headspot, and
 * modelIterateDisplayLists climbs parent links with no stop. Walked while the
 * head is attached, it leaves the head at its last node and goes on through
 * the body: every body display list after the headspot. A re-bake of an
 * attached head moved the body's vertices along with the head's, and the
 * body modeldef is shared, so every chr on that body crouched with it.
 *
 * headBakeDetach cuts the head's roots loose for the length of a walk and
 * headBakeReattach puts the link back, the way modelInitRwData stops at
 * rootnode->parent.
 */
static struct modelnode *headBakeDetach(struct modeldef *headmodeldef)
{
	struct modelnode *headspot = headmodeldef->rootnode ? headmodeldef->rootnode->parent : NULL;
	struct modelnode *node;

	if (headspot) {
		for (node = headmodeldef->rootnode; node; node = node->next) {
			node->parent = NULL;
		}
	}

	return headspot;
}

static void headBakeReattach(struct modeldef *headmodeldef, struct modelnode *headspot)
{
	struct modelnode *node;

	if (headspot) {
		for (node = headmodeldef->rootnode; node; node = node->next) {
			node->parent = headspot;
		}
	}
}

static bool headBakeApply(struct modeldef *headmodeldef, s32 delta)
{
	struct modelnode *node;
	struct modelnode *prev;
	struct modelnode *headspot;
	struct modelrodata_bbox *bbox;
	Gfx *gdl;
	s32 i;

	if (delta == 0) {
		return true;
	}

	headspot = headBakeDetach(headmodeldef);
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
					headBakeReattach(headmodeldef, headspot);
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

	// the bbox search climbs the same way: a head without one of its own
	// would find the body's
	bbox = modeldefFindBboxRodata(headmodeldef);

	headBakeReattach(headmodeldef, headspot);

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

/**
 * The head a chr is wearing, through its body model's headspot. NULL for a
 * chr with no model, or whose body carries its own head.
 */
static struct modeldef *headFitChrHead(struct chrdata *chr)
{
	struct model *model = chr->model;
	struct modelnode *node;
	union modelrwdata *rwdata;

	if (model == NULL || model->definition == NULL || model->definition->skel != &g_SkelChr) {
		return NULL;
	}

	node = modelGetPart(model->definition, MODELPART_CHR_HEADSPOT);

	if (node == NULL || node->type != MODELNODETYPE_HEADSPOT) {
		return NULL;
	}

	rwdata = modelGetNodeRwData(model, node);

	return rwdata ? rwdata->headspot.headmodeldef : NULL;
}

/**
 * A menu model that was dropped keeps its head pointer and its numbers. The
 * buffer, the params and the body are what say it is still there.
 */
s32 bodyHeadFitMenuPair(s32 menuindex, s32 *headnum, s32 *bodynum)
{
	struct menumodel *menumodel;

	if (menuindex < 0 || menuindex >= ARRAYCOUNT(g_Menus)) {
		return 0;
	}

	menumodel = &g_Menus[menuindex].menumodel;

	if (menumodel->allocstart == NULL
			|| menumodel->curparams == 0
			|| menumodel->bodymodeldef == NULL
			|| menumodel->headmodeldef == NULL
			|| !headFitIsPair(menumodel->headnum, menumodel->bodynum)) {
		return 0;
	}

	*headnum = menumodel->headnum;
	*bodynum = menumodel->bodynum;

	return 1;
}

/**
 * Bring every live copy of a pair's head to the offset the pair asks for now:
 * each chr wearing it, and each menu model showing it.
 *
 * The copies are found from their owners. The bake table is not walked: its
 * entries outlive the heads they describe.
 */
void bodyHeadFitRebakeLive(s32 headnum, s32 bodynum)
{
	s32 i;

	for (i = 0; i < chrsGetNumSlots(); i++) {
		struct chrdata *chr = chrslotGet(i);

		if (chr->chrnum < 0 || chr->model == NULL || !headFitIsPair(chr->headnum, chr->bodynum)) {
			continue;
		}

		if ((headnum >= 0 && chr->headnum != headnum) || (bodynum >= 0 && chr->bodynum != bodynum)) {
			continue;
		}

		bodyRebakeHead(headFitChrHead(chr), chr->headnum, chr->bodynum);
	}

	for (i = 0; i < ARRAYCOUNT(g_Menus); i++) {
		s32 menuhead;
		s32 menubody;

		if (!bodyHeadFitMenuPair(i, &menuhead, &menubody)) {
			continue;
		}

		if ((headnum >= 0 && menuhead != headnum) || (bodynum >= 0 && menubody != bodynum)) {
			continue;
		}

		bodyRebakeHead(g_Menus[i].menumodel.headmodeldef, menuhead, menubody);
	}
}

void bodyHeadFitRelease(void)
{
	s32 headnum = g_HeadFitDebugHeadnum;
	s32 bodynum = g_HeadFitDebugBodynum;

	g_HeadFitDebugHeadnum = -1;
	g_HeadFitDebugBodynum = -1;
	g_HeadFitDebugOffset = 0;
	g_HeadFitDebugScale = 1.0f;

	if (headnum >= 0) {
		bodyHeadFitRebakeLive(headnum, bodynum);
	}
}

s32 bodyHeadFitLatch(s32 headnum, s32 bodynum)
{
	if (!headFitIsPair(headnum, bodynum)) {
		return 0;
	}

	if (!headFitDebugMatches(headnum, bodynum)) {
		bodyHeadFitRelease();

		g_HeadFitDebugHeadnum = headnum;
		g_HeadFitDebugBodynum = bodynum;
	}

	return 1;
}

s32 bodyHeadFitSetOffset(s32 offset)
{
	if (g_HeadFitDebugHeadnum < 0) {
		return 0;
	}

	if (offset != g_HeadFitDebugOffset) {
		g_HeadFitDebugOffset = offset;
		bodyHeadFitRebakeLive(g_HeadFitDebugHeadnum, g_HeadFitDebugBodynum);
	}

	return 1;
}

s32 bodyHeadFitSetScale(f32 scale)
{
	if (g_HeadFitDebugHeadnum < 0 || !(scale > 0.0f)) {
		return 0;
	}

	g_HeadFitDebugScale = scale;

	return 1;
}

/**
 * Move the latched offset into the head's rimy or the body's collary.
 *
 * The number written is the one that leaves this pair's total where it is
 * with the adjustment back at 0. An entry that had no number gets one, which
 * takes a pair of vanilla types off the vanilla table and onto the neck
 * loops; the total is the same either way, since an entry sitting on its
 * type's constant adds nothing.
 *
 * Every other pair the entry is part of moves with it, so those are re-baked.
 *
 * Refused for a Maian on either side (no constant to read a number against)
 * and for a number modconfig would not take back.
 */
s32 bodyHeadFitApplyOffset(s32 side)
{
	s32 headnum = g_HeadFitDebugHeadnum;
	s32 bodynum = g_HeadFitDebugBodynum;
	struct headfitbreakdown fit;
	s32 value;

	if (!bodyGetHeadFitBreakdown(headnum, bodynum, &fit) || !fit.latched) {
		return 0;
	}

	if (!fit.hasrim || !fit.hascollar) {
		return 0;
	}

	if (side == HEADFITSIDE_HEAD) {
		value = fit.rim - fit.debugoffset;
	} else if (side == HEADFITSIDE_BODY) {
		value = fit.collar + fit.debugoffset;
	} else {
		return 0;
	}

	if (value < -1000 || value > 1000) {
		return 0;
	}

	if (side == HEADFITSIDE_HEAD) {
		g_HeadsAndBodies[headnum].rimy = value;
		g_HeadsAndBodies[headnum].hasrimy = 1;
	} else {
		g_HeadsAndBodies[bodynum].collary = value;
		g_HeadsAndBodies[bodynum].hascollary = 1;
	}

	g_HeadFitDebugOffset = 0;

	if (side == HEADFITSIDE_HEAD) {
		bodyHeadFitRebakeLive(headnum, -1);
	} else {
		bodyHeadFitRebakeLive(-1, bodynum);
	}

	return 1;
}

/**
 * Move the latched scale into the head entry's scale. That is the head on
 * every body, not this pair.
 */
s32 bodyHeadFitApplyScale(void)
{
	s32 headnum = g_HeadFitDebugHeadnum;
	struct headfitbreakdown fit;

	if (!bodyGetHeadFitBreakdown(headnum, g_HeadFitDebugBodynum, &fit) || !fit.latched) {
		return 0;
	}

	g_HeadsAndBodies[headnum].scale = fit.entryscale * fit.debugscale;
	g_HeadFitDebugScale = 1.0f;

	return 1;
}

/**
 * Monsterfy: every display list of a body, the head left out, moved along its
 * own joint's y. Each part's mesh slides away from the joint it hangs off, so
 * the limbs fold and the body crouches. This is what head fit's Offset did by
 * accident until its walk was kept inside the head (headBakeDetach); kept on
 * purpose here, as a mutator of its own.
 *
 * Like a head bake it writes the vertices of the model in memory, and a body
 * model is shared by every chr wearing it, so it is per body entry, not per
 * chr. Each live copy records what it was moved by and only the difference
 * is applied, so setting 0 puts it back. Session state: a stage load reloads
 * the models and forgets the table.
 */
#define MAX_MONSTERFY 64

struct monsterfy {
	struct modeldef *modeldef;
	s32 bodynum;
	s32 amount;
};

static struct monsterfy g_Monsterfy[MAX_MONSTERFY];
static s32 g_NumMonsterfy = 0;

void bodyMonsterfyReset(void)
{
	g_NumMonsterfy = 0;
}

static struct monsterfy *monsterfyFind(struct modeldef *bodydef, bool add)
{
	s32 i;

	for (i = 0; i < g_NumMonsterfy; i++) {
		if (g_Monsterfy[i].modeldef == bodydef) {
			return &g_Monsterfy[i];
		}
	}

	if (!add || g_NumMonsterfy >= MAX_MONSTERFY) {
		return NULL;
	}

	g_Monsterfy[g_NumMonsterfy].modeldef = bodydef;
	g_Monsterfy[g_NumMonsterfy].bodynum = -1;
	g_Monsterfy[g_NumMonsterfy].amount = 0;

	return &g_Monsterfy[g_NumMonsterfy++];
}

static bool monsterfyShift(struct modeldef *bodydef, s32 delta)
{
	struct modelnode *headspot = modelGetPart(bodydef, MODELPART_CHR_HEADSPOT);
	struct modelnode *head = NULL;
	struct modelnode *node;
	struct modelnode *prev;
	Gfx *gdl;
	bool ok = true;
	s32 pass;
	s32 i;

	if (headspot == NULL || headspot->type != MODELNODETYPE_HEADSPOT) {
		return false;
	}

	// the attached head is head fit's; the walk leaves it out
	head = headspot->child;
	headspot->child = NULL;

	for (pass = 0; pass < 2 && ok; pass++) {
		node = NULL;

		do {
			prev = node;

			modelIterateDisplayLists(bodydef, &node, &gdl);

			if (node && node != prev && node->type == MODELNODETYPE_DL) {
				struct modelrodata_dl *rodata = &node->rodata->dl;

				for (i = 0; i < rodata->numvertices; i++) {
					s32 y = rodata->vertices[i].y + delta;

					if (pass == 0 && (y < -32768 || y > 32767)) {
						ok = false;
						break;
					}

					if (pass == 1) {
						rodata->vertices[i].y = y;
					}
				}
			}
		} while (node && ok);
	}

	headspot->child = head;

	return ok;
}

static s32 monsterfyApply(struct modeldef *bodydef, s32 bodynum, s32 amount)
{
	struct monsterfy *entry;

	if (bodydef == NULL) {
		return 0;
	}

	entry = monsterfyFind(bodydef, amount != 0);

	if (entry == NULL) {
		return 0;
	}

	if (entry->amount != amount && monsterfyShift(bodydef, amount - entry->amount)) {
		entry->amount = amount;
	}

	entry->bodynum = bodynum;

	return entry->amount == amount;
}

s32 bodyMonsterfySet(s32 bodynum, s32 amount)
{
	s32 count = 0;
	s32 i;

	if (bodynum < 0 || bodynum >= g_NumHeadsAndBodies || g_HeadsAndBodies[bodynum].unk00_01) {
		return 0;
	}

	for (i = 0; i < chrsGetNumSlots(); i++) {
		struct chrdata *chr = chrslotGet(i);

		if (chr->chrnum < 0 || chr->model == NULL || chr->bodynum != bodynum
				|| chr->model->definition == NULL || chr->model->definition->skel != &g_SkelChr) {
			continue;
		}

		count += monsterfyApply(chr->model->definition, bodynum, amount);
	}

	for (i = 0; i < ARRAYCOUNT(g_Menus); i++) {
		s32 menuhead;
		s32 menubody;

		if (!bodyHeadFitMenuPair(i, &menuhead, &menubody) || menubody != bodynum) {
			continue;
		}

		count += monsterfyApply(g_Menus[i].menumodel.bodymodeldef, bodynum, amount);
	}

	return count;
}

s32 bodyMonsterfyGet(s32 bodynum)
{
	s32 i;

	for (i = 0; i < g_NumMonsterfy; i++) {
		if (g_Monsterfy[i].bodynum == bodynum && g_Monsterfy[i].amount != 0) {
			return g_Monsterfy[i].amount;
		}
	}

	return 0;
}

void bodyMonsterfyClearAll(void)
{
	s32 i;

	for (i = 0; i < g_NumMonsterfy; i++) {
		if (g_Monsterfy[i].amount != 0 && g_Monsterfy[i].bodynum >= 0) {
			bodyMonsterfySet(g_Monsterfy[i].bodynum, 0);
		}
	}
}

#ifndef PLATFORM_N64
// netplay (Kai be46717): bound a wire body/head index before anything
// dereferences g_HeadsAndBodies (a bad SVC_CHR_SPAWN index was an OOB read).
// The table's real length: counting up to the first row with no file stopped
// at 0x97, the hands row, so every mod head (appended after it) read as out
// of range and a buddy wearing one never spawned on a client.
s32 bodyGetHeadsAndBodiesCount(void)
{
	return g_NumHeadsAndBodies;
}
#endif
