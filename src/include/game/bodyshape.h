#ifndef _IN_GAME_BODYSHAPE_H
#define _IN_GAME_BODYSHAPE_H
#include <ultra64.h>
#include "data.h"
#include "types.h"

#ifndef PLATFORM_N64
/**
 * Body shape: a chr's joints, read off her model, paired left with right and
 * named after the part of the body each one carries -- and the scales that
 * apply to them, by who she is and what she is wearing.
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
 *
 * WHERE A SHAPE COMES FROM. A rule names an operative (by her head), some
 * bodies, or both, and gives length / width / depth for some groups. For a
 * chr, the last rule naming only her body corrects the rig, the last rule
 * naming her is her build, and the two multiply. A rule naming her AND her
 * body stands in for her general one while she wears it. The proportion
 * editor's latch (g_JointScaleOverride) multiplies on top of all of it, for
 * one chr, until it is baked into a rule or reset. Rules come from modconfig
 * BodyShape blocks and from the console.
 *
 * WHAT FOLLOWS A SHAPE. Longer legs would put the feet through the floor,
 * because the pelvis is placed by the animation. So the pass measures how far
 * the scales pushed each sole, and the next pass lifts the root by that much:
 * the feet stay where the animation had them and the rest of her rises. A
 * player's eye height and the top of her collision volume move by the same
 * standing figure (bodyShapeChrStature, through playerSetHeight). An AI chr's
 * flat 185 does not move, and nothing here widens anybody's collision.
 *
 * A shape may not stand anyone taller than the game's height cap, Mr
 * Blonde's crown. One that would is drawn smaller all over (bodyShapeFit):
 * the proportions are kept and the height is not. That goes for every
 * shaped body, player or not, and for the menu's preview.
 *
 * A rule can also hold her to a height (height <cm>): the same uniform scale,
 * up or down, to stand her crown there - measured off her rig and her model's
 * own scale, since a body's row and the body it draws disagree by inches and
 * a spawned chr is a few percent off her row besides - so a ratio that lengthens one part
 * makes the rest of her smaller and she stays in proportion. And it can state
 * ratios between sets of parts (struct bodyshaperatio), resolved per body
 * off its own rig.
 *
 * A step is as long as the leg that takes it. A chr that walks by root
 * motion has its animscale set from her leg length, so she covers the ground
 * her legs do; a player or simulant, whose speed is not the animation's, has
 * the walk played slower or faster to match (bodyShapeChrStride).
 *
 * A model that is not a chr -- the menu's character preview -- is shaped by
 * bracketing its matrix pass with bodyShapeBeginModel / bodyShapeEndModel.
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

#define BODYSHAPE_MAX_RULES   96
#define BODYSHAPE_RULE_BODIES 12
#define BODYSHAPE_NAME_LEN    64

// which rule a console edit or a bake lands on
#define BODYSHAPE_TARGET_BODY      0 // her body, whoever wears it
#define BODYSHAPE_TARGET_OPERATIVE 1 // her, whatever she wears
#define BODYSHAPE_TARGET_OUTFIT    2 // her, in this body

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
	f32 reach;    // how far this joint sits from its parent, along the
	              // parent's bone, in model units
	f32 tip;      // how far its own bbox runs along its own bone: for a foot,
	              // the ankle to the sole
};

// "the left side is `value` of the right side": two sets of groups and an
// axis each. Lengths are compared as real lengths off the rig, so 1 means as
// long as; width and depth have nothing to measure and are compared as
// scales. Resolving one moves the left side.
#define BODYSHAPE_RULE_RATIOS 8

struct bodyshaperatio {
	u32 a;      // groups on the left, a bit each
	s32 aaxis;  // 0 length, 1 width, 2 depth
	u32 b;
	s32 baxis;
	f32 value;
};

struct bodyshaperule {
	char operative[BODYSHAPE_NAME_LEN];                      // a head name, or "" for anyone
	char bodies[BODYSHAPE_RULE_BODIES][BODYSHAPE_NAME_LEN];  // body names
	s32 numbodies;                                           // 0 = whatever she wears
	u32 setmask;                                             // which groups it states
	f32 g[BODYGROUP_COUNT][3];                               // length, width, depth
	s32 modnum;                                              // -1: from the console
	struct bodyshaperatio ratios[BODYSHAPE_RULE_RATIOS];     // resolved in order, after the scales
	s32 numratios;
	f32 height;                                              // crown she is held to, 0 = free
	f32 heightirl;                                           // or that, as a real height in cm, read off the ruler
};

extern s32 g_BodyShapeIsolate;

// The ruler: engine centimetres per real (chart) centimetre. A height given
// as a real one (heightirl) is read off it when it is used, so moving the
// ruler moves everyone stated that way. The proportions panel's "chart
// shrink" is this.
extern f32 g_BodyShapeRuler;

// While this is set the ruler is not anyone's to pick: it is whatever stands
// the tallest real height any rule states exactly on the cap, or 1 if nobody
// is over it. So real heights scale to fit and keep their order, where a
// ruler of 1 would stand everyone over the cap at the cap. Setting a ruler by
// hand (`body ruler <v>`, the panel's chart shrink) clears it.
extern s32 g_BodyShapeRulerAuto;
f32 bodyShapeRulerUpdate(void);
f32 bodyShapeRulerTallest(void);

// the latch, for the proportion editor
s32 bodyShapeLatch(struct chrdata *chr);
void bodyShapeRelease(void);
void bodyShapeReset(void);
void bodyShapeStageReset(void);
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

// rules
void bodyShapeTouch(void);
void bodyShapeRulesClearMods(void);
s32 bodyShapeRuleAdd(const struct bodyshaperule *rule);
s32 bodyShapeNumRules(void);
const struct bodyshaperule *bodyShapeRuleAt(s32 i);
s32 bodyShapeRuleEdit(const char *operative, const char *body, s32 group, f32 len, f32 width, f32 depth);
s32 bodyShapeRuleClear(const char *operative, const char *body);
s32 bodyShapeRatioParse(const char *text, struct bodyshaperatio *out);
s32 bodyShapeRatioWrite(const struct bodyshaperatio *ratio, char *buf, s32 len);
s32 bodyShapeRuleRatio(const char *operative, const char *body, const struct bodyshaperatio *ratio);
s32 bodyShapeRuleRatioClear(const char *operative, const char *body);
s32 bodyShapeRuleHeight(const char *operative, const char *body, f32 height);
s32 bodyShapeRuleHeightIrl(const char *operative, const char *body, f32 cm);
f32 bodyShapeIrlParse(const char *text);
f32 bodyShapeHeightCap(void);
f32 bodyShapeHeightTarget(s32 bodynum, s32 headnum);
s32 bodyShapeChrGroups(struct chrdata *chr, f32 out[BODYGROUP_COUNT][3], f32 lens[BODYGROUP_COUNT]);
s32 bodyShapeRuleFind(const char *operative, const char *body);
s32 bodyShapeRuleWrite(const struct bodyshaperule *rule, char *buf, s32 len);
void bodyShapeResolve(s32 bodynum, s32 headnum, f32 out[BODYGROUP_COUNT][3]);
s32 bodyShapeBake(s32 target);
s32 bodyShapeChrWrite(struct chrdata *chr, char *buf, s32 len);
const char *bodyShapeName(s32 headBodyIndex);

// the renderer's side
s32 bodyShapeChrActive(struct chrdata *chr);
s32 bodyShapeModelActive(struct model *model);
s32 bodyShapeBeginModel(struct model *model, s32 bodynum, s32 headnum);
void bodyShapeEndModel(void);
void bodyShapeApplyJoint(struct model *model, s32 mtxindex, Mtxf *mtx);
void bodyShapeApplyRoot(struct model *model, Mtxf *mtx, Mtxf *parentmtx);
f32 bodyShapeChrStature(struct chrdata *chr);
f32 bodyShapeChrLift(struct chrdata *chr);
f32 bodyShapeFit(f32 eye, f32 stature, s32 bodynum, s32 headnum);
f32 bodyShapeChrFit(struct chrdata *chr);
s32 bodyShapeChrRig(struct chrdata *chr, f32 *stock, f32 *shaped);
f32 bodyShapeChrStride(struct chrdata *chr);
s32 bodyShapePlayerStale(s32 playernum);
void bodyShapeSnapshot(struct model *model);
const Mtxf *bodyShapeSnapshotMtx(s32 mtx);
#endif

#endif
