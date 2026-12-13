#ifndef IN_GAME_HEADFIT_H
#define IN_GAME_HEADFIT_H
#include <PR/ultratypes.h>

/**
 * Head fit, as seen from outside body.c: what a pair's offset and scale are
 * made of, and the live adjustment a panel or a console verb drives.
 *
 * Everything in here is s32 / f32 so the C and C++ sides agree on the layout.
 * The functions are body.c's.
 */

#ifdef __cplusplus
extern "C" {
#endif

// which way bodyGetHeadOffset went for a pair
#define HEADFITPATH_VANILLA 0 // two vanilla types, no numbers: the vanilla table
#define HEADFITPATH_GE      1 // a GE type in the pair: the neck loops
#define HEADFITPATH_ENTRY   2 // vanilla types, an entry carries rimy / collary
#define HEADFITPATH_MAIAN   3 // GE against a Maian: no constants, vanilla table

#define HEADFITSIDE_HEAD 0
#define HEADFITSIDE_BODY 1

struct headfitbreakdown {
	s32 headtype;
	s32 bodytype;
	s32 path;        // HEADFITPATH_*
	s32 latched;     // this is the debug pair

	// offset = base + rimterm + collarterm + jpn + yoffset + debugoffset
	s32 base;        // the type x type number: the vanilla table's, or COL - RIM for a GE pair
	s32 rimterm;     // RIM[headtype] - rimy, 0 without a rimy
	s32 collarterm;  // collary - COL[bodytype], 0 without a collary
	s32 jpn;         // JPN's head/body number term
	s32 yoffset;     // the head entry's
	s32 debugoffset;
	s32 offset;      // what bodyGetHeadOffset returns

	// Where each neck loop is read: the entry's own number when it has one,
	// else its type's constant. has* is 0 for a Maian, which has neither.
	s32 rim;
	s32 collar;
	s32 hasrim;
	s32 hascollar;
	s32 rimisentry;    // rim is the head entry's rimy
	s32 collarisentry; // collar is the body entry's collary

	// scale = entryscale * pairscale * debugscale
	f32 entryscale;
	f32 pairscale;
	f32 debugscale;
	f32 scale;       // what bodyGetHeadScale returns
};

// 0 when headnum / bodynum do not make a pair (out of range, head 0, or a
// body that carries its own head); out is zeroed then, scales at 1
s32 bodyGetHeadFitBreakdown(s32 headnum, s32 bodynum, struct headfitbreakdown *out);

// The live adjustment. One pair at a time; latching another, or releasing,
// puts the old pair's heads back where the tables say. Each returns 0 when
// it had nothing to act on.
s32 bodyHeadFitLatch(s32 headnum, s32 bodynum);
void bodyHeadFitRelease(void);
s32 bodyHeadFitSetOffset(s32 offset);
s32 bodyHeadFitSetScale(f32 scale);

// Fold the adjustment into the table in memory and zero it, so the pair
// reads the same with nothing latched on top. The offset goes into the
// head's rimy or the body's collary; the scale into the head's scale.
// Nothing here writes a file.
s32 bodyHeadFitApplyOffset(s32 side);
s32 bodyHeadFitApplyScale(void);

// Re-bake every live head copy of a pair: chrs and menu models. -1 for
// either number takes any.
void bodyHeadFitRebakeLive(s32 headnum, s32 bodynum);

// The pair a player's menu model is showing. 0 when it shows none.
s32 bodyHeadFitMenuPair(s32 menuindex, s32 *headnum, s32 *bodynum);

// Monsterfy: every display list of a body except its head moved along its
// own joint's y by amount, model units. The body crouches. Per body entry,
// since the body model is shared; set 0 to put it back. Returns how many live
// copies (chrs' shared model, menu models) now sit at amount; 0 for a body
// that carries its own head. Session only: a stage load forgets it.
s32 bodyMonsterfySet(s32 bodynum, s32 amount);
s32 bodyMonsterfyGet(s32 bodynum);
void bodyMonsterfyClearAll(void);

#ifdef __cplusplus
}
#endif

#endif
