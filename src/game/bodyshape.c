#include <ultra64.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "constants.h"
#include "game/chr.h"
#include "game/bodyshape.h"
#include "bss.h"
#include "lib/model.h"
#include "lib/mtx.h"
#include "data.h"
#include "types.h"
#include "mod.h"

#ifndef PLATFORM_N64

s32 g_BodyShapeIsolate = 1;

/**
 * A model's joints. Built once per modeldef and kept until the stage goes,
 * because every chr on a shaped body asks for hers every frame.
 */
struct bodyshapemap {
	struct modeldef *def;
	s32 num;
	struct bodyshapejoint joints[MAX_JOINT_OVERRIDES];
	s16 bymtx[MAX_JOINT_OVERRIDES]; // mtx -> index into joints, -1
};

#define BODYSHAPE_MAP_CACHE 12

static struct bodyshapemap s_Maps[BODYSHAPE_MAP_CACHE];
static s32 s_NextMap = 0;

// the latched chr's own copy, so the editor never reads a recycled cache slot
static struct bodyshapemap s_Latched;

// the latched chr's joint matrices as last drawn, for `body measure`
static Mtxf s_Snapshot[MAX_JOINT_OVERRIDES];
static bool s_HaveSnapshot = false;

// who the latched map was read off. g_JointScaleChr can be pointed elsewhere
// without a latch, and somebody else's map is worse than no map.
static struct chrdata *s_MapChr = NULL;

static struct bodyshaperule s_Rules[BODYSHAPE_MAX_RULES];
static s32 s_NumRules = 0;

// bumped whenever the rules change, so nothing resolved against the old set
// is trusted
static u32 s_RuleGen = 1;

/**
 * A (body, head) pair's shape, worked out from the rules. Names are looked up
 * here and not when a rule is read, because a rule can name a body that a
 * later mod declares.
 */
struct bodyshaperesolved {
	s32 bodynum;
	s32 headnum;
	u32 gen;
	bool any;
	f32 g[BODYGROUP_COUNT][3];
	struct bodyshaperatio ratios[BODYSHAPE_RULE_RATIOS * 2]; // the body's, then hers
	s32 numratios;
	f32 height; // hers if she has one, else the body's; 0 = free
	f32 heightirl;
};

#define BODYSHAPE_RESOLVE_CACHE 24

f32 g_BodyShapeRuler = 1.0f;
s32 g_BodyShapeRulerAuto = true;

static struct bodyshaperesolved s_Resolved[BODYSHAPE_RESOLVE_CACHE];
static s32 s_NextResolved = 0;

/**
 * The chr being drawn right now: her map and the scale each of her matrices
 * ends up with. Filled by the root hook, which runs before any of her joints,
 * and good for that pass only.
 */
/**
 * How far to raise a model's root so its feet stay put. Measured on one pass
 * and used on the next, because the feet are the last joints to be placed and
 * the root is the first. Keyed by model; an entry nobody has drawn for a
 * while is reused.
 */
struct bodyshapelift {
	struct model *model;
	s32 frame;
	f32 lift;  // applied this pass
	f32 next;  // measured this pass
	bool have;
	f32 stride;   // her legs against the stock body's, fit included
	bool strided; // her animscale was set from it and wants putting back
};

#define BODYSHAPE_LIFT_CACHE 24

static struct bodyshapelift s_Lifts[BODYSHAPE_LIFT_CACHE];

// how many models have had their animscale set from a stride
static s32 s_NumStrided = 0;

static struct {
	struct model *model;
	s32 frame;
	bool manual; // set by bodyShapeBeginModel, for a model that is not a chr's
	const struct bodyshapemap *map;
	f32 total[MAX_JOINT_OVERRIDES][3];
	f32 moved[MAX_JOINT_OVERRIDES][3]; // how far the scales above it moved each joint, view space
	f32 up[3];                         // which way is up, view space, unit length
	f32 fit;                           // uniform scale that keeps her under the height cap
	struct bodyshapelift *lift;
} s_Cur;

// the rule generation each player's height was last worked out against
static u32 s_PlayerGen[MAX_PLAYERS];

static f32 bodyShapeStatureUnits(const struct bodyshapemap *map, f32 total[MAX_JOINT_OVERRIDES][3]);

static const char *s_GroupNames[BODYGROUP_COUNT] = {
	"head", "torso", "pelvis", "upperarms", "forearms", "hands", "thighs", "shins", "feet",
};

static void bodyShapeClassify(struct bodyshapejoint *j)
{
	j->group = -1;
	j->side = BODYSIDE_NONE;

	switch (j->hitpart) {
	case HITPART_HEAD:     j->group = BODYGROUP_HEAD; break;
	case HITPART_TORSO:    j->group = BODYGROUP_TORSO; break;
	case HITPART_PELVIS:   j->group = BODYGROUP_PELVIS; break;
	case HITPART_LBICEP:   j->group = BODYGROUP_UPPERARMS; j->side = BODYSIDE_LEFT; break;
	case HITPART_RBICEP:   j->group = BODYGROUP_UPPERARMS; j->side = BODYSIDE_RIGHT; break;
	case HITPART_LFOREARM: j->group = BODYGROUP_FOREARMS; j->side = BODYSIDE_LEFT; break;
	case HITPART_RFOREARM: j->group = BODYGROUP_FOREARMS; j->side = BODYSIDE_RIGHT; break;
	case HITPART_LHAND:    j->group = BODYGROUP_HANDS; j->side = BODYSIDE_LEFT; break;
	case HITPART_RHAND:    j->group = BODYGROUP_HANDS; j->side = BODYSIDE_RIGHT; break;
	case HITPART_LTHIGH:   j->group = BODYGROUP_THIGHS; j->side = BODYSIDE_LEFT; break;
	case HITPART_RTHIGH:   j->group = BODYGROUP_THIGHS; j->side = BODYSIDE_RIGHT; break;
	case HITPART_LSHIN:    j->group = BODYGROUP_SHINS; j->side = BODYSIDE_LEFT; break;
	case HITPART_RSHIN:    j->group = BODYGROUP_SHINS; j->side = BODYSIDE_RIGHT; break;
	case HITPART_LFOOT:    j->group = BODYGROUP_FEET; j->side = BODYSIDE_LEFT; break;
	case HITPART_RFOOT:    j->group = BODYGROUP_FEET; j->side = BODYSIDE_RIGHT; break;
	}
}

static struct modelnode *bodyShapeNextNode(struct modelnode *node)
{
	if (node->child) {
		return node->child;
	}

	while (node) {
		if (node->next) {
			return node->next;
		}

		node = node->parent;
	}

	return NULL;
}

static bool bodyShapeIsIdentity(const f32 *s3)
{
	return s3[0] == 1.0f && s3[1] == 1.0f && s3[2] == 1.0f;
}

// A zero axis is unset rather than a collapse, so an uninitialised table is
// inert.
static bool bodyShapeUsable(const f32 *s3)
{
	return s3[0] > 0.0f && s3[1] > 0.0f && s3[2] > 0.0f;
}

void bodyShapeReset(void)
{
	for (s32 i = 0; i < MAX_JOINT_OVERRIDES; i++) {
		g_JointScaleOverride[i][0] = 1.0f;
		g_JointScaleOverride[i][1] = 1.0f;
		g_JointScaleOverride[i][2] = 1.0f;
	}
}

void bodyShapeRelease(void)
{
	g_JointScaleChr = NULL;
	s_MapChr = NULL;
	s_Latched.num = 0;
	s_HaveSnapshot = false;
}

/**
 * Stage teardown: modeldefs are about to be freed and their addresses handed
 * to other models, so nothing keyed on one survives. The rules do -- they are
 * about names, not about anything loaded.
 */
void bodyShapeStageReset(void)
{
	bodyShapeRelease();

	for (s32 i = 0; i < BODYSHAPE_MAP_CACHE; i++) {
		s_Maps[i].def = NULL;
		s_Maps[i].num = 0;
	}

	for (s32 i = 0; i < BODYSHAPE_LIFT_CACHE; i++) {
		s_Lifts[i].model = NULL;
		s_Lifts[i].strided = false;
	}

	s_NumStrided = 0;

	s_Cur.model = NULL;
	s_Cur.manual = false;
}

/**
 * Read a model's joints off its node tree.
 */
static void bodyShapeBuildMap(struct modeldef *def, struct bodyshapemap *map)
{
	struct modelnode *node;
	struct skeleton *skel = def->skel;

	map->def = def;
	map->num = 0;

	for (s32 i = 0; i < MAX_JOINT_OVERRIDES; i++) {
		map->bymtx[i] = -1;
	}

	// pass 1: every node that owns a matrix
	for (node = def->rootnode; node; node = bodyShapeNextNode(node)) {
		s32 type = node->type & 0xff;
		struct bodyshapejoint *j;
		s32 mtx;

		if (node->rodata == NULL || (type != MODELNODETYPE_CHRINFO && type != MODELNODETYPE_POSITION)) {
			continue;
		}

		mtx = type == MODELNODETYPE_CHRINFO
			? node->rodata->chrinfo.mtxindex
			: node->rodata->position.mtxindex0;

		if (mtx < 0 || mtx >= MAX_JOINT_OVERRIDES || map->bymtx[mtx] >= 0 || map->num >= MAX_JOINT_OVERRIDES) {
			continue;
		}

		j = &map->joints[map->num];
		j->mtx = mtx;
		j->part = type == MODELNODETYPE_CHRINFO ? node->rodata->chrinfo.animpart : node->rodata->position.part;
		j->parent = node->parent ? modelFindNodeMtxIndex(node->parent, 0) : -1;
		j->mirror = mtx;
		j->hitpart = -1;
		j->group = -1;
		j->side = BODYSIDE_NONE;
		j->lenaxis = 2;
		j->root = type == MODELNODETYPE_CHRINFO;
		j->reach = 0.0f;
		j->tip = 0.0f;

		map->bymtx[mtx] = map->num;
		map->num++;
	}

	// pass 2: a bbox names the joint it hangs off
	for (node = def->rootnode; node; node = bodyShapeNextNode(node)) {
		if ((node->type & 0xff) == MODELNODETYPE_BBOX && node->rodata) {
			s32 mtx = modelFindNodeMtxIndex(node, 0);

			if (mtx >= 0 && mtx < MAX_JOINT_OVERRIDES && map->bymtx[mtx] >= 0) {
				struct bodyshapejoint *j = &map->joints[map->bymtx[mtx]];

				if (j->hitpart < 0) {
					j->hitpart = node->rodata->bbox.hitpart;
					bodyShapeClassify(j);
				}
			}
		}
	}

	// pass 3: mirrors. The skeleton's table is in parts, so go part -> part
	// -> mtx. A named pair wins over it when both exist and disagree, which
	// has not been seen but would mean the table and the model were not made
	// for each other.
	for (s32 i = 0; i < map->num; i++) {
		struct bodyshapejoint *j = &map->joints[i];

		if (skel && j->part < skel->numthings) {
			s32 mpart = skel->things[j->part][1];

			for (s32 k = 0; k < map->num; k++) {
				if (map->joints[k].part == mpart) {
					j->mirror = map->joints[k].mtx;
					break;
				}
			}
		}

		if (j->group >= 0 && j->side != BODYSIDE_NONE) {
			for (s32 k = 0; k < map->num; k++) {
				if (k != i && map->joints[k].group == j->group && map->joints[k].side != j->side) {
					j->mirror = map->joints[k].mtx;
					break;
				}
			}
		}
	}

	// The bone runs along whichever local axis the next joint down sits
	// furthest out on: x for a limb, y for the spine. Depth is z on every
	// joint of the human rigs, so only x and y trade places. A joint with
	// nothing below it -- head, hand, foot -- takes its parent's.
	for (node = def->rootnode; node; node = bodyShapeNextNode(node)) {
		if ((node->type & 0xff) == MODELNODETYPE_POSITION && node->rodata && node->parent) {
			s32 pmtx = modelFindNodeMtxIndex(node->parent, 0);
			s32 mtx = node->rodata->position.mtxindex0;

			if (pmtx >= 0 && pmtx < MAX_JOINT_OVERRIDES && map->bymtx[pmtx] >= 0
					&& mtx >= 0 && mtx < MAX_JOINT_OVERRIDES && map->bymtx[mtx] >= 0) {
				struct bodyshapejoint *pj = &map->joints[map->bymtx[pmtx]];
				f32 ax = node->rodata->position.pos.x;
				f32 ay = node->rodata->position.pos.y;

				if (ax < 0.0f) {
					ax = -ax;
				}

				if (ay < 0.0f) {
					ay = -ay;
				}

				// first child wins; lenaxis 2 marks "not set yet"
				if (pj->lenaxis == 2) {
					pj->lenaxis = ax > ay ? 0 : 1;
				}
			}
		}
	}

	// joints are in tree order, so a parent is always settled before its child
	for (s32 i = 0; i < map->num; i++) {
		struct bodyshapejoint *j = &map->joints[i];

		if (j->lenaxis == 2) {
			j->lenaxis = j->parent >= 0 && map->bymtx[j->parent] >= 0
				? map->joints[map->bymtx[j->parent]].lenaxis
				: 1;
		}
	}

	// Rest-pose lengths, for working out how much taller a shape makes her
	// and where a foot's sole is. reach: this joint's offset from its parent,
	// along the parent's bone. tip: the far end of its own bbox along its own
	// bone, signed.
	for (node = def->rootnode; node; node = bodyShapeNextNode(node)) {
		s32 type = node->type & 0xff;

		if (node->rodata == NULL) {
			continue;
		}

		if (type == MODELNODETYPE_POSITION && node->parent) {
			s32 pmtx = modelFindNodeMtxIndex(node->parent, 0);
			s32 mtx = node->rodata->position.mtxindex0;

			if (pmtx >= 0 && pmtx < MAX_JOINT_OVERRIDES && map->bymtx[pmtx] >= 0
					&& mtx >= 0 && mtx < MAX_JOINT_OVERRIDES && map->bymtx[mtx] >= 0) {
				f32 v = node->rodata->position.pos.f[map->joints[map->bymtx[pmtx]].lenaxis];

				map->joints[map->bymtx[mtx]].reach = v < 0.0f ? -v : v;
			}
		} else if (type == MODELNODETYPE_BBOX) {
			s32 mtx = modelFindNodeMtxIndex(node, 0);

			if (mtx >= 0 && mtx < MAX_JOINT_OVERRIDES && map->bymtx[mtx] >= 0) {
				struct bodyshapejoint *j = &map->joints[map->bymtx[mtx]];
				f32 lo = j->lenaxis == 0 ? node->rodata->bbox.xmin : node->rodata->bbox.ymin;
				f32 hi = j->lenaxis == 0 ? node->rodata->bbox.xmax : node->rodata->bbox.ymax;

				if (j->tip == 0.0f) {
					j->tip = (lo < 0.0f ? -lo : lo) > (hi < 0.0f ? -hi : hi) ? lo : hi;
				}
			}
		}
	}
}

static const struct bodyshapemap *bodyShapeMapFor(struct modeldef *def)
{
	struct bodyshapemap *map;

	if (def == NULL) {
		return NULL;
	}

	for (s32 i = 0; i < BODYSHAPE_MAP_CACHE; i++) {
		if (s_Maps[i].def == def) {
			return &s_Maps[i];
		}
	}

	map = &s_Maps[s_NextMap];
	s_NextMap = (s_NextMap + 1) % BODYSHAPE_MAP_CACHE;
	bodyShapeBuildMap(def, map);

	return map;
}

/**
 * Read the joint map off the chr's model, clear the editor's overrides, and
 * point the editor at her. Returns the number of joints found, 0 if she has
 * no model.
 */
s32 bodyShapeLatch(struct chrdata *chr)
{
	s_HaveSnapshot = false;
	s_MapChr = NULL;
	s_Latched.num = 0;

	bodyShapeReset();

	if (chr == NULL || chr->model == NULL || chr->model->definition == NULL) {
		g_JointScaleChr = NULL;
		return 0;
	}

	bodyShapeBuildMap(chr->model->definition, &s_Latched);

	g_JointScaleChr = chr;
	s_MapChr = chr;

	return s_Latched.num;
}

s32 bodyShapeNumJoints(void)
{
	return s_Latched.num;
}

const struct bodyshapejoint *bodyShapeJoint(s32 i)
{
	return i >= 0 && i < s_Latched.num ? &s_Latched.joints[i] : NULL;
}

const struct bodyshapejoint *bodyShapeJointByMtx(s32 mtx)
{
	if (mtx < 0 || mtx >= MAX_JOINT_OVERRIDES || s_Latched.num <= 0 || s_Latched.bymtx[mtx] < 0) {
		return NULL;
	}

	return &s_Latched.joints[s_Latched.bymtx[mtx]];
}

const char *bodyShapeGroupName(s32 group)
{
	return group >= 0 && group < BODYGROUP_COUNT ? s_GroupNames[group] : NULL;
}

s32 bodyShapeGroupByName(const char *name)
{
	for (s32 i = 0; i < BODYGROUP_COUNT; i++) {
		if (strcmp(name, s_GroupNames[i]) == 0) {
			return i;
		}
	}

	return -1;
}

/**
 * The matrices a group drives on the latched chr. An unpaired group (head,
 * torso, pelvis) comes back in *left with *right -1. Returns how many it
 * found.
 */
s32 bodyShapeGroupJoints(s32 group, s32 *left, s32 *right)
{
	s32 n = 0;

	*left = -1;
	*right = -1;

	for (s32 i = 0; i < s_Latched.num; i++) {
		if (s_Latched.joints[i].group != group) {
			continue;
		}

		if (s_Latched.joints[i].side == BODYSIDE_RIGHT) {
			*right = s_Latched.joints[i].mtx;
		} else {
			*left = s_Latched.joints[i].mtx;
		}

		n++;
	}

	return n;
}

/**
 * The editor's override for a group. Length runs along the bone, width
 * across the body, depth front to back. Both sides of a pair get the same
 * three numbers.
 */
s32 bodyShapeGroupSet(s32 group, f32 len, f32 width, f32 depth)
{
	s32 any = false;

	for (s32 i = 0; i < s_Latched.num; i++) {
		struct bodyshapejoint *j = &s_Latched.joints[i];

		if (j->group == group) {
			g_JointScaleOverride[j->mtx][j->lenaxis] = len;
			g_JointScaleOverride[j->mtx][j->lenaxis ^ 1] = width;
			g_JointScaleOverride[j->mtx][2] = depth;
			any = true;
		}
	}

	return any;
}

s32 bodyShapeGroupGet(s32 group, f32 *len, f32 *width, f32 *depth)
{
	for (s32 i = 0; i < s_Latched.num; i++) {
		struct bodyshapejoint *j = &s_Latched.joints[i];

		if (j->group == group) {
			*len = g_JointScaleOverride[j->mtx][j->lenaxis];
			*width = g_JointScaleOverride[j->mtx][j->lenaxis ^ 1];
			*depth = g_JointScaleOverride[j->mtx][2];
			return true;
		}
	}

	return false;
}

/**
 * The matrix of the same joint on the other side, or the joint itself when
 * it has no other side or nobody is latched.
 */
s32 bodyShapeMirrorOf(s32 mtx)
{
	const struct bodyshapejoint *j = bodyShapeJointByMtx(mtx);

	return j ? j->mirror : mtx;
}

/**
 * "thighs L", "torso", or NULL for a matrix that is not a named joint -- the
 * elbow and knee blend matrices, mostly, which follow their joint's parent
 * and cannot be scaled on their own.
 */
const char *bodyShapeJointLabel(s32 mtx)
{
	static char label[24];
	const struct bodyshapejoint *j = bodyShapeJointByMtx(mtx);
	const char *name = j ? bodyShapeGroupName(j->group) : NULL;

	if (name == NULL) {
		return NULL;
	}

	if (j->side == BODYSIDE_NONE) {
		return name;
	}

	sprintf(label, "%s %s", name, j->side == BODYSIDE_LEFT ? "L" : "R");

	return label;
}

// ---------------------------------------------------------------------------
// rules
// ---------------------------------------------------------------------------

/**
 * Something that feeds a shape changed outside the rules -- the editor's
 * override, set from the console. Players re-work their height on the next
 * tick, as they do when a rule changes.
 */
void bodyShapeTouch(void)
{
	s_RuleGen++;

	if (s_RuleGen == 0) {
		s_RuleGen = 1;
	}
}

static void bodyShapeRulesChanged(void)
{
	s_RuleGen++;

	if (s_RuleGen == 0) {
		s_RuleGen = 1;
	}
}

/**
 * Drop every rule a modconfig gave us, ahead of reading them again. Console
 * rules stay: they are somebody's work in progress.
 */
void bodyShapeRulesClearMods(void)
{
	s32 n = 0;

	for (s32 i = 0; i < s_NumRules; i++) {
		if (s_Rules[i].modnum < 0) {
			if (n != i) {
				s_Rules[n] = s_Rules[i];
			}

			n++;
		}
	}

	s_NumRules = n;
	bodyShapeRulesChanged();
}

/**
 * Append a rule. Later rules win over earlier ones that name the same thing.
 * Returns its index, or -1 if it names nobody and nothing, or the table is
 * full.
 */
s32 bodyShapeRuleAdd(const struct bodyshaperule *rule)
{
	if (s_NumRules >= BODYSHAPE_MAX_RULES || (!rule->operative[0] && rule->numbodies <= 0)) {
		return -1;
	}

	s_Rules[s_NumRules] = *rule;
	s_Rules[s_NumRules].operative[BODYSHAPE_NAME_LEN - 1] = '\0';

	for (s32 g = 0; g < BODYGROUP_COUNT; g++) {
		if (!(rule->setmask & (1u << g)) || !bodyShapeUsable(rule->g[g])) {
			s_Rules[s_NumRules].g[g][0] = 1.0f;
			s_Rules[s_NumRules].g[g][1] = 1.0f;
			s_Rules[s_NumRules].g[g][2] = 1.0f;
		}
	}

	bodyShapeRulesChanged();

	return s_NumRules++;
}

s32 bodyShapeNumRules(void)
{
	return s_NumRules;
}

const struct bodyshaperule *bodyShapeRuleAt(s32 i)
{
	return i >= 0 && i < s_NumRules ? &s_Rules[i] : NULL;
}

static bool bodyShapeRuleNamesBody(const struct bodyshaperule *rule, const char *body)
{
	for (s32 b = 0; b < rule->numbodies; b++) {
		if (strcmp(rule->bodies[b], body) == 0) {
			return true;
		}
	}

	return false;
}

/**
 * The last rule that speaks for exactly this pair: "" for operative means a
 * body-only rule, "" for body means her general one. -1 if there is none.
 * This is by name; bodyShapeResolve() does the same walk by number.
 */
s32 bodyShapeRuleFind(const char *operative, const char *body)
{
	if (operative == NULL) {
		operative = "";
	}

	if (body == NULL) {
		body = "";
	}

	for (s32 i = s_NumRules - 1; i >= 0; i--) {
		const struct bodyshaperule *rule = &s_Rules[i];

		if (strcmp(rule->operative, operative) != 0) {
			continue;
		}

		if (body[0] ? bodyShapeRuleNamesBody(rule, body) : rule->numbodies == 0) {
			return i;
		}
	}

	return -1;
}

/**
 * The console's rule for a pair, made if it is not there. A new one starts
 * from whatever is in force for that pair now, so editing one group of a body
 * a modconfig already shaped does not throw the rest of its numbers away --
 * and an outfit rule starts from her general one, since it stands in for it.
 */
static struct bodyshaperule *bodyShapeRuleForEdit(const char *operative, const char *body)
{
	struct bodyshaperule rule;
	s32 from;
	s32 i;

	if (operative == NULL) {
		operative = "";
	}

	if (body == NULL) {
		body = "";
	}

	if (!operative[0] && !body[0]) {
		return NULL;
	}

	for (i = s_NumRules - 1; i >= 0; i--) {
		struct bodyshaperule *r = &s_Rules[i];

		if (r->modnum < 0 && strcmp(r->operative, operative) == 0
				&& (body[0] ? (r->numbodies == 1 && strcmp(r->bodies[0], body) == 0) : r->numbodies == 0)) {
			// only if nothing later speaks over it
			if (bodyShapeRuleFind(operative, body) == i) {
				return r;
			}

			break;
		}
	}

	memset(&rule, 0, sizeof(rule));

	for (s32 g = 0; g < BODYGROUP_COUNT; g++) {
		rule.g[g][0] = rule.g[g][1] = rule.g[g][2] = 1.0f;
	}

	from = bodyShapeRuleFind(operative, body);

	if (from < 0 && operative[0] && body[0]) {
		from = bodyShapeRuleFind(operative, "");
	}

	if (from >= 0) {
		memcpy(rule.g, s_Rules[from].g, sizeof(rule.g));
		rule.setmask = s_Rules[from].setmask;
		memcpy(rule.ratios, s_Rules[from].ratios, sizeof(rule.ratios));
		rule.numratios = s_Rules[from].numratios;
		rule.height = s_Rules[from].height;
		rule.heightirl = s_Rules[from].heightirl;
	}

	strncpy(rule.operative, operative, BODYSHAPE_NAME_LEN - 1);

	if (body[0]) {
		strncpy(rule.bodies[0], body, BODYSHAPE_NAME_LEN - 1);
		rule.numbodies = 1;
	}

	rule.modnum = -1;

	i = bodyShapeRuleAdd(&rule);

	return i >= 0 ? &s_Rules[i] : NULL;
}

s32 bodyShapeRuleEdit(const char *operative, const char *body, s32 group, f32 len, f32 width, f32 depth)
{
	struct bodyshaperule *rule;

	if (group < 0 || group >= BODYGROUP_COUNT) {
		return false;
	}

	rule = bodyShapeRuleForEdit(operative, body);

	if (rule == NULL) {
		return false;
	}

	rule->g[group][0] = len;
	rule->g[group][1] = width;
	rule->g[group][2] = depth;
	rule->setmask |= 1u << group;
	bodyShapeRulesChanged();

	return true;
}

static s32 bodyShapeAxisByName(const char *name)
{
	if (strcmp(name, "len") == 0 || strcmp(name, "length") == 0) {
		return 0;
	}

	if (strcmp(name, "width") == 0) {
		return 1;
	}

	return strcmp(name, "depth") == 0 ? 2 : -1;
}

/**
 * A group by the name a person would type: the group's own, its singular,
 * or lowerarm(s) for the forearms.
 */
static s32 bodyShapeGroupByLooseName(const char *name)
{
	char tmp[32];
	s32 g = bodyShapeGroupByName(name);

	if (g >= 0) {
		return g;
	}

	if (strcmp(name, "lowerarm") == 0 || strcmp(name, "lowerarms") == 0 || strcmp(name, "forearm") == 0) {
		return BODYGROUP_FOREARMS;
	}

	if (strcmp(name, "foot") == 0) {
		return BODYGROUP_FEET;
	}

	snprintf(tmp, sizeof(tmp), "%ss", name);

	return bodyShapeGroupByName(tmp);
}

static bool bodyShapeRatioSide(const char *text, s32 len, u32 *mask, s32 *axis)
{
	char side[96];
	char *dot;
	char *p;

	if (len <= 0 || len >= (s32)sizeof(side)) {
		return false;
	}

	memcpy(side, text, len);
	side[len] = '\0';
	dot = strrchr(side, '.');

	if (dot == NULL) {
		return false;
	}

	*dot = '\0';
	*axis = bodyShapeAxisByName(dot + 1);
	*mask = 0;

	if (*axis < 0) {
		return false;
	}

	for (p = side; p && *p; ) {
		char *plus = strchr(p, '+');
		s32 g;

		if (plus) {
			*plus = '\0';
		}

		g = bodyShapeGroupByLooseName(p);

		if (g < 0) {
			return false;
		}

		*mask |= 1u << g;
		p = plus ? plus + 1 : NULL;
	}

	return *mask != 0;
}

/**
 * Read "thighs.len:torso.len" or "thighs+shins.len:torso.len". Lengths go
 * with lengths; width and depth go with each other. The value is not part
 * of it. Returns whether it read.
 */
s32 bodyShapeRatioParse(const char *text, struct bodyshaperatio *out)
{
	const char *colon = text ? strchr(text, ':') : NULL;

	if (colon == NULL
			|| !bodyShapeRatioSide(text, (s32)(colon - text), &out->a, &out->aaxis)
			|| !bodyShapeRatioSide(colon + 1, (s32)strlen(colon + 1), &out->b, &out->baxis)) {
		return false;
	}

	return (out->aaxis == 0) == (out->baxis == 0);
}

s32 bodyShapeRatioWrite(const struct bodyshaperatio *ratio, char *buf, s32 len)
{
	static const char *axes[3] = { "len", "width", "depth" };
	s32 off = 0;

	if (len <= 0) {
		return 0;
	}

	buf[0] = '\0';

	for (s32 side = 0; side < 2; side++) {
		u32 mask = side ? ratio->b : ratio->a;
		bool first = true;

		for (s32 g = 0; g < BODYGROUP_COUNT; g++) {
			if ((mask & (1u << g)) && off < len - 1) {
				off += snprintf(buf + off, len - off, "%s%s", first ? "" : "+", s_GroupNames[g]);
				first = false;
			}
		}

		if (off < len - 1) {
			off += snprintf(buf + off, len - off, ".%s%s", axes[side ? ratio->baxis : ratio->aaxis], side ? "" : ":");
		}
	}

	return off < len ? off : len - 1;
}

/**
 * State a ratio in the console's rule for a pair. One between the same two
 * sides replaces the value it had. Returns false if there is no room.
 */
s32 bodyShapeRuleRatio(const char *operative, const char *body, const struct bodyshaperatio *ratio)
{
	struct bodyshaperule *rule = bodyShapeRuleForEdit(operative, body);
	s32 i;

	if (rule == NULL) {
		return false;
	}

	for (i = 0; i < rule->numratios; i++) {
		const struct bodyshaperatio *r = &rule->ratios[i];

		if (r->a == ratio->a && r->aaxis == ratio->aaxis && r->b == ratio->b && r->baxis == ratio->baxis) {
			break;
		}
	}

	if (i >= BODYSHAPE_RULE_RATIOS) {
		return false;
	}

	rule->ratios[i] = *ratio;

	if (i == rule->numratios) {
		rule->numratios++;
	}

	bodyShapeRulesChanged();

	return true;
}

s32 bodyShapeRuleRatioClear(const char *operative, const char *body)
{
	struct bodyshaperule *rule = bodyShapeRuleForEdit(operative, body);
	s32 n;

	if (rule == NULL) {
		return 0;
	}

	n = rule->numratios;
	rule->numratios = 0;
	bodyShapeRulesChanged();

	return n;
}

/**
 * Hold a pair to a crown height, or let it go with 0.
 */
s32 bodyShapeRuleHeight(const char *operative, const char *body, f32 height)
{
	struct bodyshaperule *rule = bodyShapeRuleForEdit(operative, body);

	if (rule == NULL) {
		return false;
	}

	rule->height = height > 0.0f ? height : 0.0f;
	rule->heightirl = 0.0f;
	bodyShapeRulesChanged();

	return true;
}

/**
 * The same, stated as a real height in centimetres and read off the ruler.
 */
s32 bodyShapeRuleHeightIrl(const char *operative, const char *body, f32 cm)
{
	struct bodyshaperule *rule = bodyShapeRuleForEdit(operative, body);

	if (rule == NULL) {
		return false;
	}

	rule->height = 0.0f;
	rule->heightirl = cm > 0.0f ? cm : 0.0f;
	bodyShapeRulesChanged();

	return true;
}

/**
 * Take the console's rules for a pair away, leaving whatever a modconfig
 * said. Returns how many went.
 */
s32 bodyShapeRuleClear(const char *operative, const char *body)
{
	s32 n = 0;
	s32 gone = 0;

	if (operative == NULL) {
		operative = "";
	}

	if (body == NULL) {
		body = "";
	}

	for (s32 i = 0; i < s_NumRules; i++) {
		struct bodyshaperule *r = &s_Rules[i];

		if (r->modnum < 0 && strcmp(r->operative, operative) == 0
				&& (body[0] ? (r->numbodies == 1 && strcmp(r->bodies[0], body) == 0) : r->numbodies == 0)) {
			gone++;
			continue;
		}

		if (n != i) {
			s_Rules[n] = s_Rules[i];
		}

		n++;
	}

	s_NumRules = n;

	if (gone) {
		bodyShapeRulesChanged();
	}

	return gone;
}

/**
 * A rule as the modconfig block that would produce it. Returns the length
 * written, not counting the terminator.
 */
s32 bodyShapeRuleWrite(const struct bodyshaperule *rule, char *buf, s32 len)
{
	s32 off = 0;

#define BODYSHAPE_EMIT(...) \
	do { \
		if (off < len - 1) { \
			s32 w = snprintf(buf + off, len - off, __VA_ARGS__); \
			off += w < len - off ? w : len - off - 1; \
		} \
	} while (0)

	if (len <= 0) {
		return 0;
	}

	buf[0] = '\0';

	BODYSHAPE_EMIT("BodyShape {\n");

	if (rule->operative[0]) {
		BODYSHAPE_EMIT("\toperative \"%s\"\n", rule->operative);
	}

	if (rule->numbodies > 0) {
		BODYSHAPE_EMIT("\tbodies");

		for (s32 b = 0; b < rule->numbodies; b++) {
			BODYSHAPE_EMIT(" \"%s\"", rule->bodies[b]);
		}

		BODYSHAPE_EMIT("\n");
	}

	for (s32 g = 0; g < BODYGROUP_COUNT; g++) {
		if ((rule->setmask & (1u << g)) && !bodyShapeIsIdentity(rule->g[g])) {
			BODYSHAPE_EMIT("\t%-9s %.3f %.3f %.3f\n", s_GroupNames[g],
					rule->g[g][0], rule->g[g][1], rule->g[g][2]);
		}
	}

	for (s32 i = 0; i < rule->numratios; i++) {
		char spec[96];

		bodyShapeRatioWrite(&rule->ratios[i], spec, sizeof(spec));
		BODYSHAPE_EMIT("\tratio     %s %.3f\n", spec, rule->ratios[i].value);
	}

	if (rule->heightirl > 0.0f) {
		BODYSHAPE_EMIT("\theightirl %.1fcm\n", rule->heightirl);
	} else if (rule->height > 0.0f) {
		BODYSHAPE_EMIT("\theight    %.0f\n", rule->height);
	}

	BODYSHAPE_EMIT("}\n");

#undef BODYSHAPE_EMIT

	return off;
}

/**
 * Work out a (body, head) pair's shape. The last rule naming only the body,
 * times the last rule naming the head -- her rule for this body if she has
 * one, her general rule if not.
 */
static const struct bodyshaperesolved *bodyShapeResolved(s32 bodynum, s32 headnum)
{
	struct bodyshaperesolved *r;
	const struct bodyshaperule *bodyrule = NULL;
	const struct bodyshaperule *outfit = NULL;
	const struct bodyshaperule *general = NULL;
	const struct bodyshaperule *hers;

	for (s32 i = 0; i < BODYSHAPE_RESOLVE_CACHE; i++) {
		if (s_Resolved[i].gen == s_RuleGen && s_Resolved[i].bodynum == bodynum && s_Resolved[i].headnum == headnum) {
			return &s_Resolved[i];
		}
	}

	r = &s_Resolved[s_NextResolved];
	s_NextResolved = (s_NextResolved + 1) % BODYSHAPE_RESOLVE_CACHE;

	r->bodynum = bodynum;
	r->headnum = headnum;
	r->gen = s_RuleGen;
	r->any = false;

	for (s32 i = s_NumRules - 1; i >= 0; i--) {
		const struct bodyshaperule *rule = &s_Rules[i];
		bool bodymatch = false;
		bool headmatch = false;

		for (s32 b = 0; b < rule->numbodies && !bodymatch; b++) {
			bodymatch = bodynum >= 0 && modLookupBodynumByName(rule->bodies[b]) == bodynum;
		}

		if (rule->operative[0]) {
			headmatch = headnum >= 0 && modLookupHeadnumByName(rule->operative) == headnum;
		}

		if (!rule->operative[0]) {
			if (bodymatch && bodyrule == NULL) {
				bodyrule = rule;
			}
		} else if (headmatch) {
			if (rule->numbodies == 0) {
				if (general == NULL) {
					general = rule;
				}
			} else if (bodymatch && outfit == NULL) {
				outfit = rule;
			}
		}
	}

	hers = outfit ? outfit : general;

	r->numratios = 0;
	r->height = 0.0f;
	r->heightirl = 0.0f;

	if (bodyrule) {
		for (s32 i = 0; i < bodyrule->numratios; i++) {
			r->ratios[r->numratios++] = bodyrule->ratios[i];
		}

		r->height = bodyrule->height;
		r->heightirl = bodyrule->heightirl;
	}

	if (hers) {
		for (s32 i = 0; i < hers->numratios; i++) {
			r->ratios[r->numratios++] = hers->ratios[i];
		}

		if (hers->height > 0.0f || hers->heightirl > 0.0f) {
			r->height = hers->height;
			r->heightirl = hers->heightirl;
		}
	}

	if (r->numratios > 0 || r->height > 0.0f || r->heightirl > 0.0f) {
		r->any = true;
	}

	for (s32 g = 0; g < BODYGROUP_COUNT; g++) {
		for (s32 a = 0; a < 3; a++) {
			f32 v = 1.0f;

			if (bodyrule) {
				v *= bodyrule->g[g][a];
			}

			if (hers) {
				v *= hers->g[g][a];
			}

			r->g[g][a] = v;

			if (v != 1.0f) {
				r->any = true;
			}
		}
	}

	return r;
}

void bodyShapeResolve(s32 bodynum, s32 headnum, f32 out[BODYGROUP_COUNT][3])
{
	memcpy(out, bodyShapeResolved(bodynum, headnum)->g, sizeof(f32) * BODYGROUP_COUNT * 3);
}

/**
 * Fold the editor's override on the latched chr into a rule and clear it, so
 * what was being tried on one chr becomes what is true of her body, of her,
 * or of her in this body. Works in groups: a joint moved on its own in the
 * joints table, or one side moved without the other, does not survive it.
 * Returns false if nobody is latched or the name it needs is not registered.
 */
s32 bodyShapeBake(s32 target)
{
	struct chrdata *chr = g_JointScaleChr;
	const char *body;
	const char *head;
	struct bodyshaperule *rule;

	if (chr == NULL || chr != s_MapChr || s_Latched.num <= 0) {
		return false;
	}

	body = modGetNameForHeadBodyIndex(chr->bodynum);
	head = chr->headnum >= 0 ? modGetNameForHeadBodyIndex(chr->headnum) : NULL;

	if (target == BODYSHAPE_TARGET_BODY) {
		head = "";
	} else if (target == BODYSHAPE_TARGET_OPERATIVE) {
		body = "";
	}

	if (body == NULL || head == NULL) {
		return false;
	}

	rule = bodyShapeRuleForEdit(head, body);

	if (rule == NULL) {
		return false;
	}

	for (s32 g = 0; g < BODYGROUP_COUNT; g++) {
		f32 v[3];

		if (bodyShapeGroupGet(g, &v[0], &v[1], &v[2]) && bodyShapeUsable(v) && !bodyShapeIsIdentity(v)) {
			rule->g[g][0] *= v[0];
			rule->g[g][1] *= v[1];
			rule->g[g][2] *= v[2];
			rule->setmask |= 1u << g;
		}
	}

	bodyShapeRulesChanged();
	bodyShapeReset();

	return true;
}

/**
 * Every rule in force on a chr, as modconfig text: her body's, then hers.
 */
s32 bodyShapeChrWrite(struct chrdata *chr, char *buf, s32 len)
{
	const char *body;
	const char *head;
	s32 off = 0;
	s32 i;

	if (len > 0) {
		buf[0] = '\0';
	}

	if (chr == NULL || len <= 0) {
		return 0;
	}

	body = modGetNameForHeadBodyIndex(chr->bodynum);
	head = chr->headnum >= 0 ? modGetNameForHeadBodyIndex(chr->headnum) : NULL;

	if (body && (i = bodyShapeRuleFind("", body)) >= 0) {
		off += bodyShapeRuleWrite(&s_Rules[i], buf + off, len - off);
	}

	if (head) {
		i = body ? bodyShapeRuleFind(head, body) : -1;

		if (i < 0) {
			i = bodyShapeRuleFind(head, "");
		}

		if (i >= 0) {
			off += bodyShapeRuleWrite(&s_Rules[i], buf + off, len - off);
		}
	}

	return off;
}

/**
 * The name a rule would use for a body or head row, or NULL if it has none.
 * A wrapper so the overlay does not need the modloader's header.
 */
const char *bodyShapeName(s32 headBodyIndex)
{
	return headBodyIndex >= 0 ? modGetNameForHeadBodyIndex(headBodyIndex) : NULL;
}

// ---------------------------------------------------------------------------
// the renderer's side
// ---------------------------------------------------------------------------

/**
 * Whether this chr has any scale to apply. Asked once per chr per frame by
 * modelSetMatrices, which keeps her off the fast matrix builder if so: her
 * pelvis is the root, and the root is only scaled on the C path.
 */
s32 bodyShapeChrActive(struct chrdata *chr)
{
	if (chr == NULL) {
		return false;
	}

	if (chr == g_JointScaleChr) {
		return true;
	}

	if (s_NumRules <= 0) {
		return false;
	}

	return bodyShapeResolved(chr->bodynum, chr->headnum)->any;
}

/**
 * A chr's model has no shape now. If it had one, its animscale still carries
 * that shape's stride: put the body row's back.
 */
static void bodyShapeUnstride(struct model *model)
{
	if (s_NumStrided <= 0) {
		return;
	}

	for (s32 i = 0; i < BODYSHAPE_LIFT_CACHE; i++) {
		struct bodyshapelift *e = &s_Lifts[i];

		if (e->model == model && e->strided) {
			if (model->anim && model->chr->bodynum >= 0 && model->chr->bodynum < g_NumHeadsAndBodies) {
				model->anim->animscale = g_HeadsAndBodies[model->chr->bodynum].animscale;
			}

			e->strided = false;
			e->stride = 1.0f;
			s_NumStrided--;
			return;
		}
	}
}

/**
 * The same question for any model: a chr's, or one bodyShapeBeginModel was
 * just told about.
 */
s32 bodyShapeModelActive(struct model *model)
{
	if (s_Cur.manual && s_Cur.model == model) {
		return true;
	}

	if (model->unk01 != 1 || model->chr == NULL) {
		return false;
	}

	if (bodyShapeChrActive(model->chr)) {
		return true;
	}

	bodyShapeUnstride(model);

	return false;
}

/**
 * Lay a resolved shape onto each joint's own axes, times the editor's
 * override if there is one. Returns whether anything came out other than 1.
 */
/**
 * How long a group is on this rig, in model units: for each of its joints
 * (one side), the furthest any child sits along its bone, or its own tip if
 * it has no children.
 */
static f32 bodyShapeGroupLen(const struct bodyshapemap *map, s32 group)
{
	f32 len = 0.0f;

	for (s32 i = 0; i < map->num; i++) {
		const struct bodyshapejoint *j = &map->joints[i];
		f32 best = 0.0f;

		if (j->group != group || j->side == BODYSIDE_RIGHT) {
			continue;
		}

		for (s32 k = 0; k < map->num; k++) {
			const struct bodyshapejoint *ch = &map->joints[k];

			if (ch->parent == j->mtx && fabsf(ch->reach) > best) {
				best = fabsf(ch->reach);
			}
		}

		if (best == 0.0f) {
			best = fabsf(j->tip);
		}

		len += best;
	}

	return len;
}

/**
 * Resolve a shape's ratios on this rig, in order, into its group scales.
 * Each moves its left side: lengths so the real lengths stand in the ratio,
 * widths and depths so the scales do.
 */
static void bodyShapeApplyRatios(const struct bodyshapemap *map, const struct bodyshaperesolved *shape,
		f32 g[BODYGROUP_COUNT][3])
{
	f32 lens[BODYGROUP_COUNT];

	memcpy(g, shape->g, sizeof(f32) * BODYGROUP_COUNT * 3);

	if (shape->numratios <= 0) {
		return;
	}

	for (s32 i = 0; i < BODYGROUP_COUNT; i++) {
		lens[i] = bodyShapeGroupLen(map, i);
	}

	for (s32 i = 0; i < shape->numratios; i++) {
		const struct bodyshaperatio *r = &shape->ratios[i];
		f32 a = 0.0f;
		f32 b = 0.0f;
		s32 na = 0;
		s32 nb = 0;
		f32 k;

		for (s32 n = 0; n < BODYGROUP_COUNT; n++) {
			if (r->a & (1u << n)) {
				a += r->aaxis == 0 ? lens[n] * g[n][0] : g[n][r->aaxis];
				na++;
			}

			if (r->b & (1u << n)) {
				b += r->baxis == 0 ? lens[n] * g[n][0] : g[n][r->baxis];
				nb++;
			}
		}

		if (r->aaxis != 0 && na > 0 && nb > 0) {
			a /= (f32)na;
			b /= (f32)nb;
		}

		// a part this rig does not have, or has no length for
		if (a <= 0.0f || b <= 0.0f) {
			continue;
		}

		k = r->value * b / a;

		for (s32 n = 0; n < BODYGROUP_COUNT; n++) {
			if (r->a & (1u << n)) {
				f32 v = g[n][r->aaxis] * k;

				g[n][r->aaxis] = v < 0.05f ? 0.05f : (v > 4.0f ? 4.0f : v);
			}
		}
	}
}

static bool bodyShapeTotals(const struct bodyshapemap *map, const struct bodyshaperesolved *shape,
		const f32 (*over)[3], f32 total[MAX_JOINT_OVERRIDES][3])
{
	f32 g[BODYGROUP_COUNT][3];
	bool any = shape && (shape->height > 0.0f || shape->heightirl > 0.0f);

	if (shape) {
		bodyShapeApplyRatios(map, shape, g);
	}

	for (s32 m = 0; m < MAX_JOINT_OVERRIDES; m++) {
		f32 *t = total[m];

		t[0] = t[1] = t[2] = 1.0f;

		if (shape && map->bymtx[m] >= 0) {
			const struct bodyshapejoint *j = &map->joints[map->bymtx[m]];

			if (j->group >= 0) {
				t[j->lenaxis] = g[j->group][0];
				t[j->lenaxis ^ 1] = g[j->group][1];
				t[2] = g[j->group][2];
			}
		}

		if (over && bodyShapeUsable(over[m])) {
			t[0] *= over[m][0];
			t[1] *= over[m][1];
			t[2] *= over[m][2];
		}

		if (!bodyShapeIsIdentity(t)) {
			any = true;
		}
	}

	return any;
}

/**
 * How much taller a set of scales makes a body standing, in model units: the
 * soles to the neck, legs straight. Each joint's rest-pose reach along its
 * parent's bone, times what that bone's length scale adds, down one leg and
 * up the spine. The head's own scale is left out -- where the eyes sit inside
 * it is not something the model says.
 */
static f32 bodyShapeStatureUnits(const struct bodyshapemap *map, f32 total[MAX_JOINT_OVERRIDES][3])
{
	f32 units = 0.0f;

	for (s32 i = 0; i < map->num; i++) {
		const struct bodyshapejoint *j = &map->joints[i];
		s32 at;

		// one foot and the head are the two ends; walk each up to the root
		if (!(j->group == BODYGROUP_HEAD || (j->group == BODYGROUP_FEET && j->side != BODYSIDE_RIGHT))) {
			continue;
		}

		if (j->group == BODYGROUP_FEET) {
			units += (j->tip < 0.0f ? -j->tip : j->tip) * (total[j->mtx][j->lenaxis] - 1.0f);
		}

		at = i;

		for (s32 guard = 0; guard < MAX_JOINT_OVERRIDES; guard++) {
			const struct bodyshapejoint *c = &map->joints[at];
			const struct bodyshapejoint *p;

			if (c->parent < 0 || c->parent >= MAX_JOINT_OVERRIDES || map->bymtx[c->parent] < 0) {
				break;
			}

			p = &map->joints[map->bymtx[c->parent]];
			units += c->reach * (total[p->mtx][p->lenaxis] - 1.0f);
			at = map->bymtx[c->parent];
		}
	}

	return units;
}

/**
 * How tall a rig stands, in model units: the sole, up one leg to the root,
 * and from the root up the spine to the top of the head, each bone's rest
 * length times its length scale (1 each with no `total`). This is the body
 * as it is drawn, which the body row's height is only a claim about.
 */
static f32 bodyShapeRigUnits(const struct bodyshapemap *map, f32 total[MAX_JOINT_OVERRIDES][3])
{
	f32 units = 0.0f;

	for (s32 i = 0; i < map->num; i++) {
		const struct bodyshapejoint *j = &map->joints[i];
		s32 at = i;

		if (!(j->group == BODYGROUP_HEAD || (j->group == BODYGROUP_FEET && j->side != BODYSIDE_RIGHT))) {
			continue;
		}

		units += fabsf(j->tip) * (total ? total[j->mtx][j->lenaxis] : 1.0f);

		for (s32 guard = 0; guard < MAX_JOINT_OVERRIDES; guard++) {
			const struct bodyshapejoint *ch = &map->joints[at];
			const struct bodyshapejoint *p;

			if (ch->parent < 0 || ch->parent >= MAX_JOINT_OVERRIDES || map->bymtx[ch->parent] < 0) {
				break;
			}

			p = &map->joints[map->bymtx[ch->parent]];
			units += fabsf(ch->reach) * (total ? total[p->mtx][p->lenaxis] : 1.0f);
			at = map->bymtx[ch->parent];
		}
	}

	return units;
}

/**
 * How long a set of scales makes a leg against the stock one: hip to ankle,
 * the thigh's and the shin's rest-pose lengths each times its length scale.
 * A step covers ground in proportion to the leg that takes it, so this is
 * what her stride is of the stock body's.
 */
static f32 bodyShapeLegRatio(const struct bodyshapemap *map, f32 total[MAX_JOINT_OVERRIDES][3])
{
	f32 stock = 0.0f;
	f32 shaped = 0.0f;

	for (s32 i = 0; i < map->num; i++) {
		const struct bodyshapejoint *c = &map->joints[i];
		const struct bodyshapejoint *p;

		if (c->side == BODYSIDE_RIGHT || c->parent < 0 || c->parent >= MAX_JOINT_OVERRIDES
				|| map->bymtx[c->parent] < 0) {
			continue;
		}

		p = &map->joints[map->bymtx[c->parent]];

		if (p->group == BODYGROUP_THIGHS || p->group == BODYGROUP_SHINS) {
			stock += c->reach;
			shaped += c->reach * total[p->mtx][p->lenaxis];
		}
	}

	return stock > 0.0f ? shaped / stock : 1.0f;
}

/**
 * The uniform scale that keeps a shaped body under the game's height cap.
 *
 * The engine stops any player's collision top at Mr Blonde's crown, the
 * tallest body the levels were built around, and a shape is not allowed to
 * raise that. So a shape that would stand her taller is drawn smaller all
 * over by this much: she keeps the proportions she was given and tops out at
 * the cap. A body that is over the cap before any shape is left at its own
 * height, never shrunk below it. 1 when there is nothing to do.
 *
 * `eye` is the body's eye height before the shape, `stature` what the shape
 * adds, both in world units.
 */
f32 bodyShapeHeightCap(void)
{
	return (f32)(g_HeadsAndBodies[BODY_MRBLONDE].height + g_HeadsAndBodies[HEAD_MRBLONDE].height);
}

/**
 * The tallest real height any rule states, in centimetres. 0 if none does.
 */
f32 bodyShapeRulerTallest(void)
{
	f32 tallest = 0.0f;

	for (s32 i = 0; i < s_NumRules; i++) {
		if (s_Rules[i].heightirl > tallest) {
			tallest = s_Rules[i].heightirl;
		}
	}

	return tallest;
}

/**
 * Bring the ruler up to date and return it. On auto it is set from the
 * tallest real height stated; a ruler that has moved since it was last set
 * here was moved by hand (the panel drags it directly), and that takes it
 * off auto.
 */
f32 bodyShapeRulerUpdate(void)
{
	static f32 wrote = -1.0f;

	if (g_BodyShapeRulerAuto && wrote > 0.0f && g_BodyShapeRuler != wrote) {
		g_BodyShapeRulerAuto = false;
	}

	if (g_BodyShapeRulerAuto) {
		const f32 tallest = bodyShapeRulerTallest();
		const f32 cap = bodyShapeHeightCap();

		g_BodyShapeRuler = tallest > cap && tallest > 0.0f ? cap / tallest : 1.0f;
		wrote = g_BodyShapeRuler;
	} else {
		wrote = -1.0f;
	}

	return g_BodyShapeRuler > 0.0001f ? g_BodyShapeRuler : 1.0f;
}

/**
 * The crown a (body, head) pair is held to by its rules, or 0.
 */
f32 bodyShapeHeightTarget(s32 bodynum, s32 headnum)
{
	const struct bodyshaperesolved *r;
	f32 h;

	if (s_NumRules <= 0) {
		return 0.0f;
	}

	r = bodyShapeResolved(bodynum, headnum);
	h = r->heightirl > 0.0f ? r->heightirl * bodyShapeRulerUpdate() : r->height;

	if (h <= 0.0f) {
		return 0.0f;
	}

	// a height tops out at the cap, however it was asked for
	if (h > bodyShapeHeightCap()) {
		h = bodyShapeHeightCap();
	}

	return h < 60.0f ? 60.0f : h;
}

/**
 * A real height as a person writes one, in centimetres: 5'8", 5'8, 5ft8,
 * 173, 173cm, 1.73m. 0 if it does not read as one.
 */
f32 bodyShapeIrlParse(const char *text)
{
	char *end;
	f32 a;

	if (text == NULL) {
		return 0.0f;
	}

	a = strtof(text, &end);

	if (end == text || a <= 0.0f) {
		return 0.0f;
	}

	if (*end == '\'' || strncmp(end, "ft", 2) == 0) {
		f32 in = strtof(end + (*end == '\'' ? 1 : 2), NULL);

		return (a * 12.0f + (in > 0.0f ? in : 0.0f)) * 2.54f;
	}

	if (*end == 'm' || a < 3.0f) {
		return a * 100.0f;
	}

	return a;
}

f32 bodyShapeFit(f32 eye, f32 stature, s32 bodynum, s32 headnum)
{
	f32 headadd = headnum >= 0 && headnum < g_NumHeadsAndBodies ? (f32)g_HeadsAndBodies[headnum].height : 13.0f;
	f32 cap = bodyShapeHeightCap();
	f32 target = bodyShapeHeightTarget(bodynum, headnum);
	f32 stock = eye + headadd;
	f32 wanted = eye + stature;

	if (stock > cap) {
		cap = stock;
	}

	if (wanted <= 0.0f) {
		return 1.0f;
	}

	// The engine stands the head's own height on top of the eyes unscaled,
	// so it is the eyes that are brought to (crown - head).
	if (target > 0.0f) {
		if (target > cap) {
			target = cap;
		}

		return target > headadd ? (target - headadd) / wanted : 1.0f;
	}

	return stature > 0.0f && wanted + headadd > cap ? (cap - headadd) / wanted : 1.0f;
}

static struct bodyshapelift *bodyShapeLiftFor(struct model *model)
{
	struct bodyshapelift *oldest = &s_Lifts[0];

	for (s32 i = 0; i < BODYSHAPE_LIFT_CACHE; i++) {
		if (s_Lifts[i].model == model) {
			return &s_Lifts[i];
		}

		if (s_Lifts[i].model == NULL || s_Lifts[i].frame < oldest->frame) {
			oldest = &s_Lifts[i];
		}
	}

	// An entry that still owes a model its animscale back is being reused
	// for another. That model may be gone, so it is not touched; if it is
	// not, it keeps the stride until its body is rebuilt.
	if (oldest->model && oldest->strided && s_NumStrided > 0) {
		s_NumStrided--;
	}

	oldest->model = model;
	oldest->frame = -1;
	oldest->lift = 0.0f;
	oldest->next = 0.0f;
	oldest->have = false;
	oldest->stride = 1.0f;
	oldest->strided = false;

	return oldest;
}

/**
 * Make `model` the one being drawn, if this pair has a shape.
 */
static bool bodyShapePrepare(struct model *model, s32 bodynum, s32 headnum, const f32 (*over)[3],
		const struct bodyshapemap *map)
{
	const struct bodyshaperesolved *shape = NULL;

	s_Cur.model = NULL;

	if (model == NULL || model->definition == NULL) {
		return false;
	}

	if (s_NumRules > 0) {
		shape = bodyShapeResolved(bodynum, headnum);

		if (!shape->any) {
			shape = NULL;
		}
	}

	if (shape == NULL && over == NULL) {
		return false;
	}

	if (map == NULL) {
		map = bodyShapeMapFor(model->definition);
	}

	if (map == NULL || !bodyShapeTotals(map, shape, over, s_Cur.total)) {
		return false;
	}

	s_Cur.model = model;
	s_Cur.frame = g_Vars.lvframenum;
	s_Cur.map = map;
	s_Cur.lift = NULL;
	s_Cur.fit = 1.0f;

	if (bodynum >= 0 && bodynum < g_NumHeadsAndBodies) {
		const f32 target = bodyShapeHeightTarget(bodynum, headnum);

		if (target > 0.0f) {
			// Held to a height: by what her rig stands, not by what her
			// body's row says she does. Rows are a claim about where the
			// eyes are; two bodies with the same row are drawn inches
			// apart, and a chr is spawned a few percent off her row's
			// scale on top of that. A menu's model has a scale of its own
			// making, so that one is read at the row's.
			const f32 scale = s_Cur.manual || model->chr == NULL
				? g_HeadsAndBodies[bodynum].scale * 0.10000001f
				: model->scale;
			const f32 rig = bodyShapeRigUnits(map, s_Cur.total) * scale;

			if (rig > 0.0f) {
				s_Cur.fit = target / rig;
			}
		} else {
			s_Cur.fit = bodyShapeFit((f32)g_HeadsAndBodies[bodynum].height,
					bodyShapeStatureUnits(map, s_Cur.total) * model->scale, bodynum, headnum);
		}
	}
	memset(s_Cur.moved, 0, sizeof(s_Cur.moved));

	return true;
}

static bool bodyShapePrepareChr(struct chrdata *chr, struct model *model)
{
	return bodyShapePrepare(model, chr->bodynum, chr->headnum,
			chr == g_JointScaleChr ? (const f32 (*)[3])g_JointScaleOverride : NULL,
			chr == s_MapChr && s_Latched.def == model->definition ? &s_Latched : NULL);
}

/**
 * Shape a model that is not a chr's, for the matrix pass that follows. The
 * caller's joint hook hands each joint to bodyShapeApplyJoint and calls
 * bodyShapeEndModel when the pass is done. Returns whether there is anything
 * to do.
 */
s32 bodyShapeBeginModel(struct model *model, s32 bodynum, s32 headnum)
{
	s_Cur.manual = bodyShapePrepare(model, bodynum, headnum, NULL, NULL);

	return s_Cur.manual;
}

void bodyShapeEndModel(void)
{
	s_Cur.manual = false;
	s_Cur.model = NULL;
}

/**
 * F3 * S^-1 * F3^-1 * v: a direction as the parent would carry it without
 * its own stretch. `inv` is the parent's inverse.
 */
static void bodyShapeUnstretchVec(const Mtxf *parent, const Mtxf *inv, const f32 *ps, const f32 *v, f32 *out)
{
	f32 l[3];

	for (s32 r = 0; r < 3; r++) {
		l[r] = (inv->m[0][r] * v[0] + inv->m[1][r] * v[1] + inv->m[2][r] * v[2]) / ps[r];
	}

	for (s32 r = 0; r < 3; r++) {
		out[r] = parent->m[0][r] * l[0] + parent->m[1][r] * l[1] + parent->m[2][r] * l[2];
	}
}

/**
 * One joint, as the renderer places it.
 *
 * The child arrives as F * L: the parent's finished matrix, scale and all,
 * times the child's own. Two things come out of the parent's stretch S here.
 *
 * How far it moved this joint: the offset from the parent would have been
 * F3 * S^-1 * F3^-1 of what it is, so the difference, added to however far
 * the parent itself was moved, is how far the scales above have carried this
 * joint from where the animation put it. That is what the feet are measured
 * by.
 *
 * And, with isolate on, the stretch itself is taken back out of the child's
 * three axes, leaving its translation where F * L put it -- so it sits where
 * the scaled parent says and is the size it always was. The parent was
 * corrected the same way before it was scaled, so S is only ever the parent's
 * own scale and never the whole chain above it.
 */
void bodyShapeApplyJoint(struct model *model, s32 mtxindex, Mtxf *mtx)
{
	const struct bodyshapejoint *j;
	const f32 *s3;

	if (model == NULL || model != s_Cur.model || (!s_Cur.manual && s_Cur.frame != g_Vars.lvframenum)
			|| mtxindex < 0 || mtxindex >= MAX_JOINT_OVERRIDES || s_Cur.map->bymtx[mtxindex] < 0) {
		return;
	}

	j = &s_Cur.map->joints[s_Cur.map->bymtx[mtxindex]];
	s3 = s_Cur.total[mtxindex];

	if (j->parent >= 0 && j->parent < MAX_JOINT_OVERRIDES && j->parent != mtxindex) {
		const f32 *ps = s_Cur.total[j->parent];
		Mtxf *parent = &model->matrices[j->parent];
		f32 *moved = s_Cur.moved[mtxindex];

		moved[0] = s_Cur.moved[j->parent][0];
		moved[1] = s_Cur.moved[j->parent][1];
		moved[2] = s_Cur.moved[j->parent][2];

		{
			f32 d[3];
			f32 u[3];
			bool have = false;

			d[0] = mtx->m[3][0] - parent->m[3][0];
			d[1] = mtx->m[3][1] - parent->m[3][1];
			d[2] = mtx->m[3][2] - parent->m[3][2];

			u[0] = d[0];
			u[1] = d[1];
			u[2] = d[2];

			if (!bodyShapeIsIdentity(ps)) {
				f32 det = parent->m[0][0] * (parent->m[1][1] * parent->m[2][2] - parent->m[1][2] * parent->m[2][1])
					- parent->m[1][0] * (parent->m[0][1] * parent->m[2][2] - parent->m[0][2] * parent->m[2][1])
					+ parent->m[2][0] * (parent->m[0][1] * parent->m[1][2] - parent->m[0][2] * parent->m[1][1]);

				if (det < -0.0000001f || det > 0.0000001f) {
					Mtxf inv;

					mtx000172f0(parent->m, inv.m);
					bodyShapeUnstretchVec(parent, &inv, ps, d, u);
					have = true;

					if (g_BodyShapeIsolate) {
						for (s32 c = 0; c < 3; c++) {
							f32 col[3] = { mtx->m[c][0], mtx->m[c][1], mtx->m[c][2] };

							bodyShapeUnstretchVec(parent, &inv, ps, col, mtx->m[c]);
						}
					}
				}
			}

			// The fit is on every offset in the body, the parent's stretch
			// only on this one; what the animation meant is this offset
			// with both taken out.
			if (have || s_Cur.fit != 1.0f) {
				moved[0] += d[0] - u[0] / s_Cur.fit;
				moved[1] += d[1] - u[1] / s_Cur.fit;
				moved[2] += d[2] - u[2] / s_Cur.fit;
			}
		}
	}

	// A foot: where its sole has gone. The sole is the far end of the foot's
	// box along its bone, and the foot's own length scale moves it further.
	if (j->group == BODYGROUP_FEET && s_Cur.lift) {
		// the foot's axis already carries the fit; without it the sole
		// would be tip / fit along it
		f32 extra = (s3[j->lenaxis] - 1.0f / s_Cur.fit) * j->tip;
		f32 dy = 0.0f;

		for (s32 r = 0; r < 3; r++) {
			dy += (s_Cur.moved[mtxindex][r] + mtx->m[j->lenaxis][r] * extra) * s_Cur.up[r];
		}

		// the foot pushed furthest is the one she is standing on
		if (!s_Cur.lift->have || (dy < 0.0f ? -dy : dy) > (s_Cur.lift->next < 0.0f ? -s_Cur.lift->next : s_Cur.lift->next)) {
			s_Cur.lift->next = -dy;
			s_Cur.lift->have = true;
		}
	}

	if (!bodyShapeIsIdentity(s3)) {
		mtxScale3(s3[0], s3[1], s3[2], mtx);
	}
}

/**
 * The root. This runs before any of her joints, so it is where a chr's scales
 * for this pass are worked out, and where she is raised by what the last pass
 * found her feet had sunk. `parentmtx` is what the root was placed in -- the
 * camera for a chr, the menu's placement for a preview -- and its y axis is
 * taken for up.
 */
void bodyShapeApplyRoot(struct model *model, Mtxf *mtx, Mtxf *parentmtx)
{
	const f32 *s3;
	s32 mtxindex = (s32)(mtx - model->matrices);
	f32 len;

	if (!(s_Cur.manual && s_Cur.model == model)) {
		if (s_Cur.manual || model->unk01 != 1 || model->chr == NULL) {
			return;
		}

		// the latched chr comes this way with nothing to apply once her
		// shape and the editor's override are both back to 1
		if (!bodyShapePrepareChr(model->chr, model)) {
			bodyShapeUnstride(model);
			return;
		}
	}

	if (mtxindex < 0 || mtxindex >= MAX_JOINT_OVERRIDES) {
		s_Cur.model = NULL;
		return;
	}

	s_Cur.up[0] = 0.0f;
	s_Cur.up[1] = 1.0f;
	s_Cur.up[2] = 0.0f;

	if (parentmtx) {
		len = sqrtf(parentmtx->m[1][0] * parentmtx->m[1][0] + parentmtx->m[1][1] * parentmtx->m[1][1]
				+ parentmtx->m[1][2] * parentmtx->m[1][2]);

		if (len > 0.000001f) {
			s_Cur.up[0] = parentmtx->m[1][0] / len;
			s_Cur.up[1] = parentmtx->m[1][1] / len;
			s_Cur.up[2] = parentmtx->m[1][2] / len;
		}
	}

	s_Cur.lift = bodyShapeLiftFor(model);

	// not drawn for a few frames: what it measured then is about another pose
	if (s_Cur.lift->frame > g_Vars.lvframenum || g_Vars.lvframenum - s_Cur.lift->frame > 2) {
		s_Cur.lift->lift = 0.0f;
		s_Cur.lift->have = false;
	}

	if (s_Cur.lift->have) {
		s_Cur.lift->lift = s_Cur.lift->next;
	}

	s_Cur.lift->have = false;
	s_Cur.lift->frame = g_Vars.lvframenum;

	mtx->m[3][0] += s_Cur.up[0] * s_Cur.lift->lift;
	mtx->m[3][1] += s_Cur.up[1] * s_Cur.lift->lift;
	mtx->m[3][2] += s_Cur.up[2] * s_Cur.lift->lift;

	// Her stride. A chr that walks by its animation's root motion covers
	// ground through animscale, so that is set from it and her feet land
	// where her legs put them; a longer-legged guard therefore walks faster.
	// A player or a simulant is moved by its own physics and has its cadence
	// corrected instead (playerChooseThirdPersonAnimation).
	s_Cur.lift->stride = s_Cur.fit * bodyShapeLegRatio(s_Cur.map, s_Cur.total);

	if (!s_Cur.manual && model->anim && model->chr->bodynum >= 0 && model->chr->bodynum < g_NumHeadsAndBodies) {
		model->anim->animscale = g_HeadsAndBodies[model->chr->bodynum].animscale * s_Cur.lift->stride;

		if (!s_Cur.lift->strided) {
			s_Cur.lift->strided = true;
			s_NumStrided++;
		}
	}

	// The fit goes on the root and is never taken back out below it: the
	// joints only undo their parent's own stretch, so this reaches all of her.
	if (s_Cur.fit != 1.0f) {
		mtxScale3(s_Cur.fit, s_Cur.fit, s_Cur.fit, mtx);
	}

	s3 = s_Cur.total[mtxindex];

	if (!bodyShapeIsIdentity(s3)) {
		mtxScale3(s3[0], s3[1], s3[2], mtx);
	}
}

/**
 * How much taller her shape makes her standing, in world units: the soles to
 * the neck, legs straight. Each joint's rest-pose reach along its parent's
 * bone, times what that bone's length scale adds, down one leg and up the
 * spine. The head's own scale is left out -- where the eyes sit inside it is
 * not something the model says.
 */
f32 bodyShapeChrStature(struct chrdata *chr)
{
	static f32 total[MAX_JOINT_OVERRIDES][3];
	const struct bodyshaperesolved *shape = NULL;
	const struct bodyshapemap *map;
	const f32 (*over)[3] = NULL;
	f32 units = 0.0f;

	if (chr == NULL || chr->model == NULL || chr->model->definition == NULL) {
		return 0.0f;
	}

	if (s_NumRules > 0) {
		shape = bodyShapeResolved(chr->bodynum, chr->headnum);

		if (!shape->any) {
			shape = NULL;
		}
	}

	if (chr == g_JointScaleChr) {
		over = (const f32 (*)[3])g_JointScaleOverride;
	}

	if (shape == NULL && over == NULL) {
		return 0.0f;
	}

	map = chr == s_MapChr && s_Latched.def == chr->model->definition
		? &s_Latched
		: bodyShapeMapFor(chr->model->definition);

	if (map == NULL || !bodyShapeTotals(map, shape, over, total)) {
		return 0.0f;
	}

	units = bodyShapeStatureUnits(map, total);

	return units * chr->model->scale;
}

/**
 * A chr's group scales with her ratios resolved on her own rig, and how long
 * each group is on it at rest, in world units. Returns false if she has no
 * rig to read.
 */
s32 bodyShapeChrGroups(struct chrdata *chr, f32 out[BODYGROUP_COUNT][3], f32 lens[BODYGROUP_COUNT])
{
	const struct bodyshapemap *map;

	if (chr == NULL || chr->model == NULL || chr->model->definition == NULL) {
		return false;
	}

	map = chr == s_MapChr && s_Latched.def == chr->model->definition
		? &s_Latched
		: bodyShapeMapFor(chr->model->definition);

	if (map == NULL) {
		return false;
	}

	bodyShapeApplyRatios(map, bodyShapeResolved(chr->bodynum, chr->headnum), out);

	for (s32 g = 0; g < BODYGROUP_COUNT; g++) {
		lens[g] = bodyShapeGroupLen(map, g) * chr->model->scale;
	}

	return true;
}

/**
 * How tall a chr stands by her rig, in world units: as shipped, and in her
 * shape before any fit. Returns false if she has no rig to read.
 */
s32 bodyShapeChrRig(struct chrdata *chr, f32 *stock, f32 *shaped)
{
	static f32 total[MAX_JOINT_OVERRIDES][3];
	const struct bodyshaperesolved *shape = NULL;
	const struct bodyshapemap *map;
	const f32 (*over)[3] = NULL;

	if (chr == NULL || chr->model == NULL || chr->model->definition == NULL) {
		return false;
	}

	map = chr == s_MapChr && s_Latched.def == chr->model->definition
		? &s_Latched
		: bodyShapeMapFor(chr->model->definition);

	if (map == NULL) {
		return false;
	}

	if (s_NumRules > 0) {
		shape = bodyShapeResolved(chr->bodynum, chr->headnum);
	}

	if (chr == g_JointScaleChr) {
		over = (const f32 (*)[3])g_JointScaleOverride;
	}

	bodyShapeTotals(map, shape, over, total);
	*stock = bodyShapeRigUnits(map, NULL) * chr->model->scale;
	*shaped = bodyShapeRigUnits(map, total) * chr->model->scale;

	return true;
}

/**
 * The fit in force on a chr: 1, or what her shape or her rule's height
 * asks for.
 */
f32 bodyShapeChrFit(struct chrdata *chr)
{
	if (chr == NULL || chr->bodynum < 0 || chr->bodynum >= g_NumHeadsAndBodies) {
		return 1.0f;
	}

	if (bodyShapeHeightTarget(chr->bodynum, chr->headnum) > 0.0f) {
		f32 stock, shaped;

		if (bodyShapeChrRig(chr, &stock, &shaped) && shaped > 0.0f) {
			return bodyShapeHeightTarget(chr->bodynum, chr->headnum) / shaped;
		}
	}

	return bodyShapeFit((f32)g_HeadsAndBodies[chr->bodynum].height, bodyShapeChrStature(chr),
			chr->bodynum, chr->headnum);
}

/**
 * How far her root is being raised to keep her feet where they were, in
 * world units. 0 if she is not being shaped, or has not been drawn.
 */
f32 bodyShapeChrLift(struct chrdata *chr)
{
	if (chr && chr->model) {
		for (s32 i = 0; i < BODYSHAPE_LIFT_CACHE; i++) {
			if (s_Lifts[i].model == chr->model) {
				return g_Vars.lvframenum - s_Lifts[i].frame > 2 ? 0.0f : s_Lifts[i].lift;
			}
		}
	}

	return 0.0f;
}

/**
 * Her stride against the stock body's, as of the last time she was drawn.
 * 1 if she has no shape.
 */
f32 bodyShapeChrStride(struct chrdata *chr)
{
	if (chr && chr->model && bodyShapeChrActive(chr)) {
		for (s32 i = 0; i < BODYSHAPE_LIFT_CACHE; i++) {
			if (s_Lifts[i].model == chr->model && s_Lifts[i].stride > 0.0f) {
				return s_Lifts[i].stride;
			}
		}
	}

	return 1.0f;
}

/**
 * Whether the rules have changed since this player's height was last worked
 * out. Asking marks it done.
 */
s32 bodyShapePlayerStale(s32 playernum)
{
	static f32 ruler = 1.0f;

	// the panel drags the ruler directly, and on auto a new tallest moves
	// it; either way a height read off it has moved
	bodyShapeRulerUpdate();

	if (ruler != g_BodyShapeRuler) {
		ruler = g_BodyShapeRuler;
		bodyShapeTouch();
	}

	if (playernum < 0 || playernum >= MAX_PLAYERS || s_PlayerGen[playernum] == s_RuleGen) {
		return false;
	}

	s_PlayerGen[playernum] = s_RuleGen;

	return true;
}

/**
 * Copy the latched chr's joint matrices while they are still floats. They are
 * in view space; the model's matrix array is rewritten in place for the
 * display list after this, so nothing can read them back later.
 */
void bodyShapeSnapshot(struct model *model)
{
	if (model == NULL || model->matrices == NULL) {
		return;
	}

	for (s32 i = 0; i < s_Latched.num; i++) {
		s32 mtx = s_Latched.joints[i].mtx;

		s_Snapshot[mtx] = model->matrices[mtx];
	}

	s_HaveSnapshot = s_Latched.num > 0;
}

const Mtxf *bodyShapeSnapshotMtx(s32 mtx)
{
	if (!s_HaveSnapshot || mtx < 0 || mtx >= MAX_JOINT_OVERRIDES || s_Latched.bymtx[mtx] < 0) {
		return NULL;
	}

	return &s_Snapshot[mtx];
}

#endif
