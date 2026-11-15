#ifndef _IN_GAME_BODYSHAPE_H
#define _IN_GAME_BODYSHAPE_H
#include <ultra64.h>
#include "data.h"
#include "types.h"

#ifndef PLATFORM_N64
/**
 * Body shape: the latched chr's joints, read off her model, paired left with
 * right and named after the part of the body each one carries.
 *
 * Three numberings meet on a chr model and they do not agree:
 *
 *   part      a POSITION node's animation part. This is what a skeleton's
 *             mirror table (skel->things) is indexed by.
 *   mtx       the node's matrix index. This is what the renderer hands to
 *             chrHandleJointPositioned, and so what g_JointScaleOverride is
 *             indexed by.
 *   hitpart   the BBOX hanging off the node. This is the only one with a name.
 *
 * On the PD human rig the pelvis is part 0 and matrix 4; the head is part 2
 * and matrix 0; the right upper arm is part 4 and matrix 3. Reading the mirror
 * table with a matrix index answers a question about a different joint. So
 * the map is built from the tree, per model, and everything goes through it.
 *
 * The pelvis is the CHRINFO root. Its matrix is built by modelUpdateChrNodeMtx
 * and never passes through the joint hook, so it has a hook of its own.
 *
 * A joint's matrix is its parent's times its own, so a scale on a joint is a
 * scale on everything hanging off it: widen the torso and the head and both
 * arms widen too. With g_BodyShapeIsolate set a child keeps where its parent's
 * scale put it and drops the stretch, so a group scales its own piece of the
 * body and moves the pieces attached to it without resizing them.
 */
#define BODYGROUP_HEAD      0
#define BODYGROUP_TORSO     1
#define BODYGROUP_PELVIS    2
#define BODYGROUP_UPPERARMS 3
#define BODYGROUP_FOREARMS  4
#define BODYGROUP_HANDS     5
#define BODYGROUP_THIGHS    6
#define BODYGROUP_SHINS     7
#define BODYGROUP_FEET      8
#define BODYGROUP_COUNT     9

#define BODYSIDE_NONE  0
#define BODYSIDE_LEFT  1
#define BODYSIDE_RIGHT 2

struct bodyshapejoint {
	s16 mtx;      // index into g_JointScaleOverride and model->matrices
	s16 part;     // animation part
	s16 parent;   // mtx of the joint this one hangs off, -1 for the root
	s16 mirror;   // mtx of the same joint on the other side; itself if unpaired
	s16 hitpart;  // HITPART_* of the bbox it carries, -1 if it carries none
	s8 group;     // BODYGROUP_*, -1 if the hitpart is not a body part we name
	u8 side;      // BODYSIDE_*
	u8 lenaxis;   // 0 = x, 1 = y: the local axis the bone runs along
	u8 root;      // the CHRINFO root, scaled by bodyShapeApplyRoot
};

extern s32 g_BodyShapeIsolate;

s32 bodyShapeLatch(struct chrdata *chr);
void bodyShapeRelease(void);
void bodyShapeReset(void);
s32 bodyShapeNumJoints(void);
const struct bodyshapejoint *bodyShapeJoint(s32 i);
const struct bodyshapejoint *bodyShapeJointByMtx(s32 mtx);
const char *bodyShapeGroupName(s32 group);
s32 bodyShapeGroupByName(const char *name);
s32 bodyShapeGroupJoints(s32 group, s32 *left, s32 *right);
s32 bodyShapeGroupSet(s32 group, f32 len, f32 width, f32 depth);
s32 bodyShapeGroupGet(s32 group, f32 *len, f32 *width, f32 *depth);
s32 bodyShapeMirrorOf(s32 mtx);
const char *bodyShapeJointLabel(s32 mtx);

void bodyShapeApplyJoint(struct chrdata *chr, s32 mtxindex, Mtxf *mtx);
void bodyShapeApplyRoot(struct model *model, Mtxf *mtx);
void bodyShapeSnapshot(struct model *model);
const Mtxf *bodyShapeSnapshotMtx(s32 mtx);
#endif

#endif
