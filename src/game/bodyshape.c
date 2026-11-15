#include <ultra64.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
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
};

#define BODYSHAPE_RESOLVE_CACHE 24

static struct bodyshaperesolved s_Resolved[BODYSHAPE_RESOLVE_CACHE];
static s32 s_NextResolved = 0;

/**
 * The chr being drawn right now: her map and the scale each of her matrices
 * ends up with. Filled by the root hook, which runs before any of her joints,
 * and good for that pass only.
 */
static struct {
	struct chrdata *chr;
	s32 frame;
	const struct bodyshapemap *map;
	f32 total[MAX_JOINT_OVERRIDES][3];
} s_Cur;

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

	s_Cur.chr = NULL;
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
 * Work out what every one of her matrices is scaled by: her resolved shape,
 * laid onto each joint's own axes, times the editor's override if she is the
 * one latched.
 */
static void bodyShapePrepare(struct chrdata *chr, struct model *model)
{
	const struct bodyshaperesolved *shape = NULL;
	const struct bodyshapemap *map;
	const f32 (*over)[3] = NULL;
	bool any = false;

	s_Cur.chr = NULL;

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
		return;
	}

	map = chr == s_MapChr && s_Latched.def == model->definition
		? &s_Latched
		: bodyShapeMapFor(model->definition);

	if (map == NULL) {
		return;
	}

	for (s32 m = 0; m < MAX_JOINT_OVERRIDES; m++) {
		f32 *t = s_Cur.total[m];

		t[0] = t[1] = t[2] = 1.0f;

		if (shape && map->bymtx[m] >= 0) {
			const struct bodyshapejoint *j = &map->joints[map->bymtx[m]];

			if (j->group >= 0) {
				t[j->lenaxis] = shape->g[j->group][0];
				t[j->lenaxis ^ 1] = shape->g[j->group][1];
				t[2] = shape->g[j->group][2];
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

	if (any) {
		s_Cur.chr = chr;
		s_Cur.frame = g_Vars.lvframenum;
		s_Cur.map = map;
	}
}

/**
 * Take the parent's stretch back out of a child.
 *
 * The child arrives as F * L: the parent's finished matrix, scale and all,
 * times the child's own. What is wanted is F * S^-1 * L in the three axes,
 * and the translation left where F * L put it -- so the child sits where the
 * scaled parent says and is the size it always was. The parent's own matrix
 * was corrected the same way before it was scaled, so S is only ever the
 * parent's own override and never the whole chain above it.
 */
static void bodyShapeUnstretch(Mtxf *parent, f32 *ps, Mtxf *mtx)
{
	Mtxf inv;
	f32 det;

	det = parent->m[0][0] * (parent->m[1][1] * parent->m[2][2] - parent->m[1][2] * parent->m[2][1])
		- parent->m[1][0] * (parent->m[0][1] * parent->m[2][2] - parent->m[0][2] * parent->m[2][1])
		+ parent->m[2][0] * (parent->m[0][1] * parent->m[1][2] - parent->m[0][2] * parent->m[1][1]);

	if (det > -0.0000001f && det < 0.0000001f) {
		return;
	}

	mtx000172f0(parent->m, inv.m);

	for (s32 c = 0; c < 3; c++) {
		f32 v[3];
		f32 n0 = mtx->m[c][0];
		f32 n1 = mtx->m[c][1];
		f32 n2 = mtx->m[c][2];

		// v = F^-1 * column, as a direction
		for (s32 r = 0; r < 3; r++) {
			v[r] = inv.m[0][r] * n0 + inv.m[1][r] * n1 + inv.m[2][r] * n2;
		}

		// S^-1, in the parent's own axes
		v[0] /= ps[0];
		v[1] /= ps[1];
		v[2] /= ps[2];

		for (s32 r = 0; r < 3; r++) {
			mtx->m[c][r] = parent->m[0][r] * v[0] + parent->m[1][r] * v[1] + parent->m[2][r] * v[2];
		}
	}
}

void bodyShapeApplyJoint(struct chrdata *chr, s32 mtxindex, Mtxf *mtx)
{
	const f32 *s3;

	if (chr != s_Cur.chr || s_Cur.frame != g_Vars.lvframenum
			|| mtxindex < 0 || mtxindex >= MAX_JOINT_OVERRIDES) {
		return;
	}

	if (g_BodyShapeIsolate && s_Cur.map->bymtx[mtxindex] >= 0 && chr->model) {
		s32 parent = s_Cur.map->joints[s_Cur.map->bymtx[mtxindex]].parent;

		if (parent >= 0 && parent < MAX_JOINT_OVERRIDES && parent != mtxindex
				&& !bodyShapeIsIdentity(s_Cur.total[parent])) {
			bodyShapeUnstretch(&chr->model->matrices[parent], s_Cur.total[parent], mtx);
		}
	}

	s3 = s_Cur.total[mtxindex];

	if (!bodyShapeIsIdentity(s3)) {
		mtxScale3(s3[0], s3[1], s3[2], mtx);
	}
}

/**
 * The root. This runs before any of her joints, so it is also where her
 * scales for this pass are worked out.
 */
void bodyShapeApplyRoot(struct model *model, Mtxf *mtx)
{
	const f32 *s3;
	s32 mtxindex = (s32)(mtx - model->matrices);

	bodyShapePrepare(model->chr, model);

	if (s_Cur.chr != model->chr || mtxindex < 0 || mtxindex >= MAX_JOINT_OVERRIDES) {
		return;
	}

	s3 = s_Cur.total[mtxindex];

	if (!bodyShapeIsIdentity(s3)) {
		mtxScale3(s3[0], s3[1], s3[2], mtx);
	}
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
