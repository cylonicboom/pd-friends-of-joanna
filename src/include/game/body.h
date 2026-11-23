#ifndef IN_GAME_BODY_H
#define IN_GAME_BODY_H
#include <ultra64.h>
#include "data.h"
#include "types.h"
#include "game/headfit.h"

void bodiesInit(void);

void bodiesReset(s32 stagenum);

void fojoPatchGuardHeads(void);

u32 bodyGetRace(s32 bodynum);
bool bodyLoad(s32 bodynum);
struct model *body0f02ce8c(s32 bodynum, s32 headnum, struct modeldef *bodymodeldef, struct modeldef *headmodeldef, bool sunglasses, struct model *model, bool isplayer, u8 varyheight);
struct model *body0f02d338(s32 bodynum, s32 headnum, struct modeldef *bodymodeldef, struct modeldef *headmodeldef, bool sunglasses, u8 varyheight);
struct model *bodyAllocateModel(s32 bodynum, s32 headnum, u32 spawnflags);
s32 body0f02d3f8(void);
s32 bodyChooseHead(s32 bodynum);
void bodyAllocateChr(s32 stagenum, struct packedchr *packed, s32 cmdindex);
struct prop *bodyAllocateEyespy(struct pad *pad, RoomNum room);
f32 bodyGetHeadScale(s32 headnum, s32 bodynum);
s32 bodyGetHeadOffset(s32 headnum, s32 bodynum);
void bodyCalculateHeadOffset(struct modeldef *headmodeldef, s32 headnum, s32 bodynum);
void bodyRebakeHead(struct modeldef *headmodeldef, s32 headnum, s32 bodynum);
void bodyHeadBakesReset(void);

extern s32 g_HeadFitDebugHeadnum;
extern s32 g_HeadFitDebugBodynum;
extern s32 g_HeadFitDebugOffset;
extern f32 g_HeadFitDebugScale;
extern f32 g_HeadFitScaleGeOnPd;
extern f32 g_HeadFitScalePdOnGe;

#ifndef PLATFORM_N64
void modelSwapSetActive(bool on);  // character-model swap from the overlay ROM (pd.model_swap)
bool modelSwapRomLoaded(void);     // an overlay ROM is available
void modelSwapResetDefCache(void); // drop the parked base/overlay modeldefs (stage load)
#endif

#endif
