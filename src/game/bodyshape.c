#include <ultra64.h>
#include <string.h>
#include <stdio.h>
#include "constants.h"
#include "game/chr.h"
#include "game/bodyshape.h"
#include "bss.h"
#include "lib/model.h"
#include "lib/mtx.h"
#include "data.h"
#include "types.h"

#ifndef PLATFORM_N64

s32 g_BodyShapeIsolate = 1;

static struct bodyshapejoint s_Joints[MAX_JOINT_OVERRIDES];
static s32 s_NumJoints = 0;
static s16 s_ByMtx[MAX_JOINT_OVERRIDES]; // mtx -> index into s_Joints, -1

// the latched chr's joint matrices as last drawn, for `body measure`
static Mtxf s_Snapshot[MAX_JOINT_OVERRIDES];
static bool s_HaveSnapshot = false;

// who the map was read off. g_JointScaleChr can be pointed elsewhere without
// a latch, and somebody else's map is worse than no map.
static struct chrdata *s_MapChr = NULL;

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
	s_NumJoints = 0;
	s_HaveSnapshot = false;
}

/**
 * Read the joint map off the chr's model, clear the overrides, and point the
 * hook at her. Returns the number of joints found, 0 if she has no model.
 */
s32 bodyShapeLatch(struct chrdata *chr)
{
	struct modelnode *node;
	struct skeleton *skel;

	s_NumJoints = 0;
	s_HaveSnapshot = false;

	for (s32 i = 0; i < MAX_JOINT_OVERRIDES; i++) {
		s_ByMtx[i] = -1;
	}

	bodyShapeReset();

	if (chr == NULL || chr->model == NULL || chr->model->definition == NULL) {
		g_JointScaleChr = NULL;
		s_MapChr = NULL;
		return 0;
	}

	skel = chr->model->definition->skel;

	// pass 1: every node that owns a matrix
	for (node = chr->model->definition->rootnode; node; node = bodyShapeNextNode(node)) {
		s32 type = node->type & 0xff;
		struct bodyshapejoint *j;
		s32 mtx;

		if (node->rodata == NULL || (type != MODELNODETYPE_CHRINFO && type != MODELNODETYPE_POSITION)) {
			continue;
		}

		mtx = type == MODELNODETYPE_CHRINFO
			? node->rodata->chrinfo.mtxindex
			: node->rodata->position.mtxindex0;

		if (mtx < 0 || mtx >= MAX_JOINT_OVERRIDES || s_ByMtx[mtx] >= 0 || s_NumJoints >= MAX_JOINT_OVERRIDES) {
			continue;
		}

		j = &s_Joints[s_NumJoints];
		j->mtx = mtx;
		j->part = type == MODELNODETYPE_CHRINFO ? node->rodata->chrinfo.animpart : node->rodata->position.part;
		j->parent = node->parent ? modelFindNodeMtxIndex(node->parent, 0) : -1;
		j->mirror = mtx;
		j->hitpart = -1;
		j->group = -1;
		j->side = BODYSIDE_NONE;
		j->lenaxis = 2;
		j->root = type == MODELNODETYPE_CHRINFO;

		s_ByMtx[mtx] = s_NumJoints;
		s_NumJoints++;
	}

	// pass 2: a bbox names the joint it hangs off
	for (node = chr->model->definition->rootnode; node; node = bodyShapeNextNode(node)) {
		if ((node->type & 0xff) == MODELNODETYPE_BBOX && node->rodata) {
			s32 mtx = modelFindNodeMtxIndex(node, 0);

			if (mtx >= 0 && mtx < MAX_JOINT_OVERRIDES && s_ByMtx[mtx] >= 0) {
				struct bodyshapejoint *j = &s_Joints[s_ByMtx[mtx]];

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
	for (s32 i = 0; i < s_NumJoints; i++) {
		struct bodyshapejoint *j = &s_Joints[i];

		if (skel && j->part < skel->numthings) {
			s32 mpart = skel->things[j->part][1];

			for (s32 k = 0; k < s_NumJoints; k++) {
				if (s_Joints[k].part == mpart) {
					j->mirror = s_Joints[k].mtx;
					break;
				}
			}
		}

		if (j->group >= 0 && j->side != BODYSIDE_NONE) {
			for (s32 k = 0; k < s_NumJoints; k++) {
				if (k != i && s_Joints[k].group == j->group && s_Joints[k].side != j->side) {
					j->mirror = s_Joints[k].mtx;
					break;
				}
			}
		}
	}

	// The bone runs along whichever local axis the next joint down sits
	// furthest out on: x for a limb, y for the spine. Depth is z on every
	// joint of the human rigs, so only x and y trade places. A joint with
	// nothing below it -- head, hand, foot -- takes its parent's.
	for (node = chr->model->definition->rootnode; node; node = bodyShapeNextNode(node)) {
		if ((node->type & 0xff) == MODELNODETYPE_POSITION && node->rodata && node->parent) {
			s32 pmtx = modelFindNodeMtxIndex(node->parent, 0);
			s32 mtx = node->rodata->position.mtxindex0;

			if (pmtx >= 0 && pmtx < MAX_JOINT_OVERRIDES && s_ByMtx[pmtx] >= 0
					&& mtx >= 0 && mtx < MAX_JOINT_OVERRIDES && s_ByMtx[mtx] >= 0) {
				struct bodyshapejoint *pj = &s_Joints[s_ByMtx[pmtx]];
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

	// s_Joints is in tree order, so a parent is always settled before its child
	for (s32 i = 0; i < s_NumJoints; i++) {
		struct bodyshapejoint *j = &s_Joints[i];

		if (j->lenaxis == 2) {
			j->lenaxis = j->parent >= 0 && s_ByMtx[j->parent] >= 0
				? s_Joints[s_ByMtx[j->parent]].lenaxis
				: 1;
		}
	}

	g_JointScaleChr = chr;
	s_MapChr = chr;

	return s_NumJoints;
}

s32 bodyShapeNumJoints(void)
{
	return s_NumJoints;
}

const struct bodyshapejoint *bodyShapeJoint(s32 i)
{
	return i >= 0 && i < s_NumJoints ? &s_Joints[i] : NULL;
}

const struct bodyshapejoint *bodyShapeJointByMtx(s32 mtx)
{
	if (mtx < 0 || mtx >= MAX_JOINT_OVERRIDES || s_NumJoints <= 0 || s_ByMtx[mtx] < 0) {
		return NULL;
	}

	return &s_Joints[s_ByMtx[mtx]];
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
 * The matrices a group drives. An unpaired group (head, torso, pelvis) comes
 * back in *left with *right -1. Returns how many it found.
 */
s32 bodyShapeGroupJoints(s32 group, s32 *left, s32 *right)
{
	s32 n = 0;

	*left = -1;
	*right = -1;

	for (s32 i = 0; i < s_NumJoints; i++) {
		if (s_Joints[i].group != group) {
			continue;
		}

		if (s_Joints[i].side == BODYSIDE_RIGHT) {
			*right = s_Joints[i].mtx;
		} else {
			*left = s_Joints[i].mtx;
		}

		n++;
	}

	return n;
}

/**
 * Length runs along the bone, width across the body, depth front to back.
 * Both sides of a pair get the same three numbers.
 */
s32 bodyShapeGroupSet(s32 group, f32 len, f32 width, f32 depth)
{
	s32 any = false;

	for (s32 i = 0; i < s_NumJoints; i++) {
		struct bodyshapejoint *j = &s_Joints[i];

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
	for (s32 i = 0; i < s_NumJoints; i++) {
		struct bodyshapejoint *j = &s_Joints[i];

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

static bool bodyShapeScaleOf(s32 mtx, f32 **out)
{
	f32 *s3;

	if (mtx < 0 || mtx >= MAX_JOINT_OVERRIDES) {
		return false;
	}

	s3 = g_JointScaleOverride[mtx];
	*out = s3;

	// A zero axis is unset rather than a collapse, so an uninitialised table
	// is inert.
	return s3[0] > 0.0f && s3[1] > 0.0f && s3[2] > 0.0f
		&& (s3[0] != 1.0f || s3[1] != 1.0f || s3[2] != 1.0f);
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
	f32 *s3;

	if (mtxindex < 0 || mtxindex >= MAX_JOINT_OVERRIDES) {
		return;
	}

	if (g_BodyShapeIsolate && chr == s_MapChr && s_NumJoints > 0 && s_ByMtx[mtxindex] >= 0 && chr->model) {
		s32 parent = s_Joints[s_ByMtx[mtxindex]].parent;
		f32 *ps;

		if (parent >= 0 && parent != mtxindex && bodyShapeScaleOf(parent, &ps)) {
			bodyShapeUnstretch(&chr->model->matrices[parent], ps, mtx);
		}
	}

	if (bodyShapeScaleOf(mtxindex, &s3)) {
		mtxScale3(s3[0], s3[1], s3[2], mtx);
	}
}

void bodyShapeApplyRoot(struct model *model, Mtxf *mtx)
{
	f32 *s3;
	s32 mtxindex = (s32)(mtx - model->matrices);

	if (bodyShapeScaleOf(mtxindex, &s3)) {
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

	for (s32 i = 0; i < s_NumJoints; i++) {
		s32 mtx = s_Joints[i].mtx;

		s_Snapshot[mtx] = model->matrices[mtx];
	}

	s_HaveSnapshot = s_NumJoints > 0;
}

const Mtxf *bodyShapeSnapshotMtx(s32 mtx)
{
	if (!s_HaveSnapshot || mtx < 0 || mtx >= MAX_JOINT_OVERRIDES || s_ByMtx[mtx] < 0) {
		return NULL;
	}

	return &s_Snapshot[mtx];
}

#endif
