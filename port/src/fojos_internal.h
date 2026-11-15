#ifndef _IN_FOJOS_INTERNAL_H
#define _IN_FOJOS_INTERNAL_H

/**
 * What the debugger's files share with each other and with nobody else.
 *
 * The shell is imgui_overlay.cpp. Each fojos_<layer>.cpp holds the panels and
 * bar commands that belong to one layer of the stack and registers them through
 * fojos.h. Includes, engine declarations, types and constants live here once;
 * below them, the functions and state one file defines and another uses.
 */

#include <stdio.h>
#include <math.h>
#include <string.h>
#include <vector>
#include <map>
#include <string>
#include <zlib.h>

#include <SDL.h>
#include <PR/os_thread.h>

#include "../fast3d/glad/glad.h"
#include "../fast3d/gfx_pc.h"
#include "bss.h"
#include "data.h"
#undef bool
#undef true
#undef false
#include "ext_tex.h"
#include "fs.h"
#include "game/modeldef.h"
#include "imgui_overlay.h"
#include "fojos.h"
#include "imgui_flagnames.h"
#include "imgui_modelnames.h"
#include "imgui_ailistnames.h"
#include "imgui_skinmatch.h"
#include "imgui_extoptions.h"
#include "imgui_profiles.h"
#include "imgui_netplay.h"
#include "input.h"
#include "mod.h"
#include "texscope.h"
#include "romdata.h"
#include "asset.h"
#include "editspawn.h"
#include "sourcexhair.h"
#include "system.h"
#include "lib/profile.h"
#include "prof.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_sdl2.h"
#include "backends/imgui_impl_opengl3.h"

// A hitpart's joint, when the model's own tree gives the wrong answer.
// HITPART_ values run to 201, so the array is indexed by hitpart directly and
// -1 means "believe the model". Cleared on every latch, because it is a fact
// about one body rather than about the game.
#define kFojoMaxHitPart 210

extern s32 g_StageNum;
extern "C" s32 g_MainChangeToStageNum;
extern "C" s32 g_NetMode;
extern "C" void padUnpack(s32 padnum, u32 fields, struct pad *pad); // src/game/pad.c
extern "C" bool hotjoinAvailable(void);
extern "C" s32 hotjoinFreeSlot(void);
extern "C" s32 hotjoinLastSlot(void);
extern "C" s32 hotjoinProfileCount(void);
extern "C" void hotjoinInvalidateProfiles(void);
extern "C" bool hotjoinProfileInfo(s32 index, char *name, u32 namelen, struct fileguid *guid, s32 *boundslot);
extern "C" s32 hotjoinAddPlayer(const struct fileguid *guid);
extern "C" s32 hotjoinDropLastPlayer(void);
extern "C" const char *hotjoinLastMessage(void);
extern s32 g_ModNum;
extern u32 g_OsMemSize;
extern s32 g_StageIndex;
// Size deliberately unspecified: data.h is the one declaration that carries
// the row count, and a second copy of the number here went stale the first
// time the table grew.
extern struct stagetableentry g_Stages[];
extern "C" s32 g_BgRoomsLoaded;
extern "C" s32 g_BgRoomsRefused;

// Mirrors the g_Stages length in src/include/data.h. Kept in step by hand,
// like kFojoMaxJointOverrides. The literal here was 87 and went stale the day
// the table grew to 119, which silently hid the Setup line for every stage on
// a new row.
static const s32 kFojoStageTableLen = 119;
extern "C" u32 mempGetStageFree(void);
extern "C" bool bgTestHitInRoom(struct coord *frompos, struct coord *topos, s32 roomnum, struct hitthing *hitthing);
extern "C" struct prop *propFindAimingAt(s32 handnum, bool isshooting, u32 context);
extern "C" void portal00018148(struct coord *pos, struct coord *pos2, RoomNum *rooms, RoomNum *arg3, RoomNum *arg4, s32 arg5);
extern "C" void texInitPool(struct texpool *pool, u8 *start, s32 len);
extern "C" void texLoad(texnum_t *updateword, struct texpool *pool, bool unusedarg);
extern "C" struct tex *texFindInPool(s32 texturenum, struct texpool *pool);
extern "C" Gfx *texBuildDebugLoadGdl(Gfx *gdl, struct tex *tex);
extern "C" void cam0f0b4eb8(struct coord *arg0, f32 arg1[2], f32 zoom, f32 aspect);
extern "C" void mtx4TransformVecInPlace(Mtxf *mtx, struct coord *vec);
extern "C" s16 viGetWidth(void);
extern "C" s16 viGetHeight(void);
extern "C" s32 texGetSizeInBytes(struct tex *tex, s32 lod);

// fojo audio panel. every naudio reach lives behind snddebug* in src/lib/snd.c
// so this file does not have to include PR/n_libaudio.h.
extern "C" s32 snddebugNumSlots(void);
extern "C" bool snddebugGetSlot(s32 slot, s32 *tracktype, s32 *tracknum, s32 *volume, s32 *state);
extern "C" s32 snddebugGetUspt(s32 slot);
extern "C" void snddebugSetUspt(s32 slot, s32 uspt);
extern "C" u16 snddebugGetChanMask(s32 slot);
extern "C" void snddebugSetChanMask(s32 slot, u16 mask);
extern "C" void snddebugSetChanVolume(s32 slot, s32 chan, s32 volume, s32 rate);
extern "C" s32 snddebugGetChanVolume(s32 slot, s32 chan);
extern "C" f32 snddebugGetWetBias(s32 slot);
extern "C" void snddebugSetWetBias(s32 slot, f32 bias);
extern "C" f32 snddebugGetWetScale(s32 slot);
extern "C" void snddebugSetWetScale(s32 slot, f32 scale);
extern "C" bool snddebugSetFxParam(s32 bus, s32 section, s32 param, s32 value);
extern "C" void snddebugSetVoiceCap(s32 slot, s32 cap);
extern "C" s32 snddebugCountSfxVoices(s32 *numfree, s32 *numalloced);

// Pool sizes, as they came up at boot. Declared here rather than by including
// lib/snd.h, same as everything else this file reaches for -- the game headers
// carry no __cplusplus guard.
struct snddebugpools {
	s32 heapused;
	s32 heaptotal;
	s32 pvoices;
	s32 vvoices;
	s32 seqbuffer;
	s32 acmdlen;
};
extern "C" void snddebugGetPools(struct snddebugpools *out);

// The cue scheduler. Same hand-declared shape as everything else this file
// reaches for -- the game headers carry no __cplusplus guard.
struct sndcuestate {
	s32 nowtick;
	s32 tickspq;
	s32 pending;
	s32 attick;
	s32 action;
	s32 arg;
	s32 ducked;
	s32 holdleft;
	s32 lastsfx;
	s32 mask;
};
extern "C" void sndcueGetState(struct sndcuestate *out);
extern "C" void sndcueTrigger(void);
extern "C" s32 g_SndCueEnabled;
extern "C" s32 g_SndCueQuantise;
extern "C" s32 g_SndCueBeatsPerBar;
extern "C" s32 g_SndCueSlot;
extern "C" s32 g_SndCueTriggerSfx;
extern "C" s32 g_SndCueMaskFull;
extern "C" s32 g_SndCueMaskDucked;
extern "C" s32 g_SndCueHoldTicks;
extern "C" u16 snddebugGetSfxVolume(void);
extern "C" void sndSetSfxVolume(u16 volume);
extern "C" void musicSetVolume(u16 volume);
extern "C" u16 musicGetVolume(void);
extern "C" u16 musicGetMenuVolume(void);
extern "C" s32 g_MusicMenuVolumeDivisor;
extern "C" void modelSetScale(struct model *model, f32 scale);
extern "C" void playerSetHeight(s32 eyeheight, s32 headnum);

// The stance knobs, defined in src/game/stancetuning.c. Declared by hand for
// the same reason as everything above: the game headers are not extern "C"
// wrapped. stance-tuning.md says what each one does.
extern "C" s32 g_FojoMovement;
extern "C" f32 g_AimStanceSpeed;
extern "C" f32 g_FlinchSpeed;
extern "C" s32 g_FlinchBusy;
extern "C" s32 g_FlinchBusyMax;
extern "C" f32 g_MeleeBodyReach;
extern "C" f32 g_MeleeConeCos;
extern "C" f32 g_ThirdPersonCamDist;
extern "C" f32 g_ThirdPersonCamClearance;
extern "C" f32 g_ThirdPersonCamMinDist;
extern "C" f32 g_ThirdPersonCamSide;
extern "C" f32 g_ThirdPersonCamForward;
extern "C" f32 g_ThirdPersonCamHeight;
extern "C" s32 g_ThirdPersonCamTether;
extern "C" f32 g_TetherBodyTurnSpeed;
extern "C" f32 g_BodyFadeStart;
extern "C" f32 g_BodyFadeFloor;
extern "C" s32 g_AnimSplitLowerMask;
extern "C" f32 g_ReloadSpeed;
extern "C" s32 g_ReloadAnimEnabled;
extern "C" f32 g_ReloadAnimSpeed;
extern "C" f32 g_RollImpulse;
extern "C" s32 g_BlurDoseEnabled;
extern "C" f32 g_BlurDoseFullSecs;
extern "C" f32 g_BlurDoseK;
extern "C" struct menubgstars g_MenuBgSlowStars;
extern "C" const struct menubgstars g_MenuBgSlowStarsDefaults;
extern "C" void menugfxResetBgSuccessSlow(void);
extern "C" void saveQueueMarkConfig(void);
extern "C" struct menubgglowshare g_MenuBgGlowShare;
extern "C" s32 g_BuildSpeedEnabled;
extern "C" f32 g_BuildSpeedRef;
extern "C" f32 g_BuildCrouchMix;
extern "C" void stanceTuningReset(void);

// Hip sway and reticle wander, also in src/game/stancetuning.c; the curve
// itself is player.c's, so the plot below is the one the game runs.
extern "C" f32 g_HipSwaySide;
extern "C" f32 g_HipSwayRoll;
extern "C" f32 g_HipSwayShape;
extern "C" f32 g_HipSwayPhase;
extern "C" f32 g_HipSwaySpeedCurve;
extern "C" f32 g_WanderRest;
extern "C" f32 g_WanderMove;
extern "C" f32 g_WanderRate;
extern "C" f32 g_WanderSpeedCurve;
extern "C" f32 g_WanderStride;
extern "C" void swayTuningReset(void);
extern "C" f32 playerHipSwayShape(f32 stridephase);
extern "C" f32 g_GunFollowNear;
extern "C" f32 g_GunFollowFar;
extern "C" f32 g_GunFollowGap;
extern "C" f32 g_GunFollowCurve;
extern "C" f32 g_CodSlide;
extern "C" f32 g_CodLeanRoll;
extern "C" f32 gunFollowSpeed(f32 gap);

// Lua scripting. The switch is in src/game/luaai.c, the readout flags in
// src/game/chaosstate.c, the rest in src/game/luaai_api_menus.c. Declared by
// hand for the same reason as everything above.
extern "C" s32 g_LuaAiEnabled;
extern "C" s32 g_LuaShowFps;
extern "C" s32 g_LuaShowMem;
extern "C" struct lua_State *luaaiGetState(void);
extern "C" s32 luaMenuCount(void);
extern "C" void luaaiReload(void);
extern "C" s32 luaMenusRunString(const char *src, char *out, u32 outlen);

// Save and profile state, defined in src/game/mplayer/mplayer.c, src/game/pak.c
// and port/src/config.c. Declared by hand for the same reason as everything
// above: those headers are not extern "C"-wrapped.
extern "C" struct extplayerprofile g_ExtendedProfiles[];
extern "C" s32 saveQueueIsDirty(void);
extern "C" u32 saveQueueFramesPending(void);
extern "C" u32 saveQueueDeadlineFrames(void);
extern "C" u32 saveQueueFlushCount(void);
extern "C" void saveQueueFlush(void);
extern "C" u8 *ailistFindById(s32 ailistid);      // src/lib/ailist.c
extern "C" s32 objGetTagNum(struct defaultobj *obj); // src/game/objectives.c
extern "C" s32 chraiGetListIdByList(u8 *ailist, bool *is_global);
extern "C" void mainChangeToStage(s32 stagenum);   // port/src/pdmain.c
extern "C" bool modSpectateIsOn(void);           // src/game/modspectate.c (DabDavis's spectator)
extern "C" s32 playermgrGetPlayerNumByProp(struct prop *prop); // src/game/playermgr.c
extern "C" void modSpectateSetOn(bool on);
extern "C" void modSpectateTeleport(const struct coord *pos, bool eye);
extern "C" bool modSpectateTeleportNear(struct prop *target);
extern "C" void chraiSetPaused(s32 paused);   // src/game/chrai.c, port only
extern "C" s32 chraiIsPaused(void);
extern "C" void tilesRenderSetMode(s32 mode);   // src/game/tilesrender.c, port only
extern "C" s32 tilesRenderGetMode(void);
extern "C" s32 g_TilesRenderAllRooms;
extern "C" s32 g_BgRenderEnabled;          // src/game/bg.c, port only
extern "C" s32 mpProfileDebugPropCount(void);
extern "C" const char *mpProfileDebugPropName(s32 propindex);
extern "C" bool mpProfileDebugPropIsS32(s32 propindex);
extern "C" void mpProfileDebugSlug(s32 profileindex, char *out, s32 outlen);
extern "C" void mpProfileFlushSlotHashes(s32 playernum);
extern "C" s32 mpplayerfileSave(s32 playernum, s32 device, s32 fileid, u16 deviceserial);
extern "C" void iniProcessPendingProfiles(void);
extern "C" s8 pakFindBySerial(s32 deviceserial);
extern "C" s8 pakFindMountedBySerial(s32 deviceserial);

// Mirrors MOD_MAX_PERSISTABLE_SLOT, which is private to port/src/mod.c. Kept
// in step by hand, like kFojoMaxJointOverrides below.
static const s32 kFojoMaxPersistableSlot = 127;

// A synthetic guid: iniBindProfileProperties hands one of these to a player
// with no controller pak file, so its settings still get an ini section.
static const u16 kFojoLocalDeviceSerial = 0xFFFF;

// Proportion editor overrides, defined in src/game/chr.c. Declared by hand
// rather than included, for the same reason as everything above: the game
// headers are not extern "C"-wrapped.
// The engine's own node-to-matrix resolver. Declared by hand for the same
// reason as everything above: the game headers are not extern "C" wrapped.
extern "C" s32 modelFindNodeMtxIndex(struct modelnode *node, s32 arg1);

extern "C" struct chrdata *g_JointScaleChr;
extern "C" f32 g_JointScaleOverride[][3];

// Mirrors MAX_JOINT_OVERRIDES in src/include/game/chr.h. Kept in step by
// hand; the panel never indexes past it.
static const s32 kFojoMaxJointOverrides = 40;

// ---------------------------------------------------------------------------
// What the layers above hand the shell (fojos.h). The shell draws, saves and
// tells only what it was given; it does not know who is listening.
// ---------------------------------------------------------------------------

static const s32 kFojoMaxHooks = 32;

struct imguiOverlaySectionHook {
	const char *slot;
	void (*draw)(void);
};

struct imguiOverlaySettingsHook {
	void (*readLine)(const char *line);
	void (*writeAll)(struct ImGuiTextBuffer *out);
};

struct imguiOverlayChrActionHook {
	const char *label;
	void (*run)(struct chrdata *chr);
};

typedef void (*imguiOverlayVoidFn)(void);
typedef void (*imguiOverlayChrFn)(struct chrdata *chr);
typedef bool (*imguiOverlayDropFn)(const char *path);
typedef const char *(*imguiOverlayNamerFn)(s32 number);
typedef bool (*imguiOverlayQueryFn)(void);
typedef const char *(*imguiOverlayPadNamerFn)(s32 stagenum, s32 padnum);

typedef s32 (*imguiOverlayPadVisitFn)(const struct fojosRef *ref, const char *name, void *ctx);

struct imguiOverlayProfilerTopRow {
	const char *name;
	f32 latest;
	f32 avg;
	f32 max;
	f32 pct;
};

struct imguiPropPartRow {
	s32 hitpart;
	s32 joint;
	f32 ymin;
	f32 ymax;
	f32 xmin;
	f32 xmax;
};

// Every prop on screen this tick, as a screen-space pick shape: chrs are a
// feet-to-head segment, everything else a point at the prop position with a
// radius from a projected 30-unit offset. Nearest by distance over radius
// wins, so a small object next to a chr can still be picked.
struct imguiOverlayPickShape {
	struct prop *prop;
	ImVec2 a, b;   // segment (a == b for a point)
	float radius;
};

// ---------------------------------------------------------------------------
// Registers (c-registers). vim's model: one typed reference per slot, a-z
// named, "" the unnamed latch every click and enter writes, "0 the last
// explicit yank. A register holds what a bar hit carries - a prop, a pad, a
// room or a bare position - plus the stage it was taken in, and is
// validated on read: a prop pointer dies with its stage, so a stale
// register reads stale rather than emptying. Session state, never ini.

enum {
	kFojoRegNone,
	kFojoRegProp,
	kFojoRegPad,
	kFojoRegRoom,
	kFojoRegPos,
	kFojoRegTex,
};

struct imguiOverlayRegister {
	s32 kind;
	struct prop *prop;
	s32 chrnum;             // for a chr: re-found by number after a reload
	struct fojosRef ref;    // pad
	s32 room;
	s32 tex;                // texture: the number the probe wants (port id / texnum)
	struct coord pos;       // pos, and the cached anchor for the others
	bool eye;
	s32 stagenum;
	char label[80];
};

static const s32 kFojoRegCount = 28;
static const s32 kFojoRegUnnamed = 26;   // ""
static const s32 kFojoRegLastYank = 27;  // "0

// Pads of the running stage, projected. Filtered to rooms drawn this frame
// (ROOMFLAG_ONSCREEN) unless asked for all: dam has 549 and most of them
// are behind a wall you are looking at.
struct imguiOverlayPadMark {
	s32 padnum;
	ImVec2 p;       // pad centre in window space
	ImVec2 look;    // tip of the look arrow
	float radius;
};

// ---------------------------------------------------------------------------
// The window table.
//
// Every fojo window is one row: its ini key, its title, the flag that opens it,
// the body that draws it, where it lands the first time it is seen, and an
// optional gate -- "can this window be open at all right now". The settings
// handler, the change mask, the panel menu and the render loop below are all
// loops over this table, so adding a window means adding a row and nothing
// else. It used to mean touching five separate lists and a render block.
//
// The order number is menu order. Two orderings in it are load-bearing: Entities
// before Skin Match, because the Entities panel clears g_ImGuiOverlayFocusChr
// once it has scrolled to it and Skin Match reads it; and Textures before
// Skin Match, which share the debug texture probe.
// ---------------------------------------------------------------------------

// Which side of developer mode a row is on. A developer window is not drawn,
// not listed and not searchable while developer mode is off; its open flag and
// its geometry record are left alone, so turning developer mode back on puts
// every one of them back exactly as it was.
static const bool kFojoDev = true;
static const bool kFojoUser = false;

// The change mask below is one bit per row, so the table has a ceiling of 32
// (FOJOS_MAX_WINDOWS).

// ---------------------------------------------------------------------------
// Where a window lands when it comes back.
//
// Fojo owns placement now. ImGui still handles the live drag and resize -- that
// is what it is good at -- but the record of where a window BELONGS lives here,
// one row per row of the table above. Three things used to answer that question
// separately and one of them was wrong: the viewport defaults, ImGui's ini, and
// a partial std::map kept only for the minimise stack.
//
// The one mechanism is `live`: a window that was not submitted last frame is
// reappearing -- reopened from the menu, un-minimised, or (next) arriving from
// another workspace -- and gets its geometry reapplied exactly once. Every other
// frame applies nothing, so dragging still works.
//
// ImGui's own ini is deliberately NOT disabled. It costs a duplicate block and
// it buys migration for free: a window fojo has no record for yet keeps
// whatever ImGui remembered, and the read-back below adopts it on the first
// frame. Where both have an opinion, fojo's is the one applied.
// ---------------------------------------------------------------------------

struct imguiOverlayWindowRt {
	ImVec2 pos;
	ImVec2 size;          // SizeFull, never the collapsed title-bar rect
	bool haveGeometry;    // false until seen once or loaded from the ini
	bool collapsed;
	bool minimised;       // parked in the lower-left stack
	bool live;            // was submitted last frame
	s32 ws;               // which floor it lives on, 0..kFojoWorkspaces-1
	bool sticky;          // shows on every floor
};

// Four floors of the institute. A window lives on exactly one, unless it is
// sticky, in which case it shows on all of them. A window that is neither on
// the visible floor nor sticky is simply NOT SUBMITTED -- no Begin, no cost --
// and the `live` flag from the geometry record is what puts it back where it
// belongs when you switch to its floor. That is the whole of it.
static const s32 kFojoWorkspaces = 4;

// ---------------------------------------------------------------------------
// UI scale
//
// One number scales the whole overlay: imgui's spacing and padding through
// ScaleAllSizes, the font through style.FontScaleMain, and the window table's
// default sizes where they are applied.
//
// imgui 1.92 rasterises glyphs on demand -- IMGUI_HAS_TEXTURES, and the GL3
// backend sets ImGuiBackendFlags_RendererHasTextures
// (third_party/imgui/backends/imgui_impl_opengl3.cpp:366) -- so FontScaleMain
// *resizes* the font instead of stretching a fixed atlas, and no atlas rebuild
// is needed. That is the mechanism; it is not a promise about legibility. The
// overlay adds no font, so this is AddFontDefault: ProggyClean hinted for 13px
// with oversampling off, rasterised here at round(13 * scale). 1.44 lands on
// 19px, which is the regime where a pixel-grid face gets uneven stems. Judge it
// on screen before trusting the number.
//
// Known not-yet-scaled: the panel interiors still carry 1.0 pixel literals --
// WidthFixed table columns, BeginChild heights, SetNextItemWidth, and the
// awesome bar's minimum width -- so content has ~30% fewer rows of room at
// 1.44 than it was laid out for.
//
// ScaleAllSizes multiplies and ImTruncs as it goes, so applying it twice to the
// same style compounds and loses a pixel each time. Every application
// re-derives from a pristine copy taken once at init.
// ---------------------------------------------------------------------------
static const float kFojoUiScaleDefault = 1.44f;
static const float kFojoUiScaleMin = 0.80f;
static const float kFojoUiScaleMax = 3.00f;
static const float kFojoUiScaleStep = 0.10f;

// ---------------------------------------------------------------------------
// The awesome bar. Ctrl+P (Super+P too, where the WM lets it through).
//
// Type and it searches everything, ranked. A leading sigil forces one corpus:
//   @  entities -- props and chrs        >  commands
//   `  windows and panels                _  pads of the running stage (or the
//                                           coffee cup U+2615: Doak's coasters)
//   !  teleport: a pad, a chr, a prop or a room number; enter goes there
//   "  registers: " lists them, "a shows a, "a<query> yanks the top hit into
//      a. A verb with an argument (Teleport to) stops after enter and asks:
//      registers first, then every target, "a picks one outright, esc backs
//      out to the verb line.
// A bare sigil is a mode: ` on its own lists every window, which is the window
// switcher with no query. \ at position 0 escapes the next character, for the
// one corpus whose names are mod-supplied and so not guaranteed sigil-free.
//
// Sigils bind at position 0 ONLY. Measured against the ROM file table: across
// all 2013 names the set of leading characters is A L P b C U G o, so no name
// starts with a sigil -- but 181 of them CONTAIN '/', so a sigil must never be
// treated as a delimiter inside a query.
//
// Stages, file slots and textures are not here yet: those want an index built
// once on stage/mod change rather than a walk per keystroke, because the file
// slot corpus alone is 8192 romdataGetFileSlotInfo calls per mod.
// ---------------------------------------------------------------------------

// File slots come from the file: drive in asset.c, which owns the index the
// bar used to build here (8192 romdataGetFileSlotInfo calls per mod, built
// once and invalidated on stage load and roster change). The bar maps its #
// sigil to file: and is one consumer of that index, not its owner.

enum {
	kFojoBarWindow,
	kFojoBarEntity,
	kFojoBarCommand,
	kFojoBarCorpus,     // a registered corpus, index = which; the ref is its own
	kFojoBarPad,
	kFojoBarTeleport,   // ! sigil / argument stage: a pad, an entity or a room, activated = go there
	kFojoBarRegister,   // a register, index = slot
	kFojoBarYankHere,   // "a with nothing after it: copy "" into a
	kFojoBarPick,       // a spawn verb's catalog entry, index = catalog row
	kFojoBarCrosshair,  // a spawn verb's anchor stage: where the view ray lands
};

struct imguiOverlayBarHit {
	s32 kind;
	s32 index;              // window row, or command row
	struct prop *prop;      // entity
	struct fojosRef ref;    // file slot, stage, texture
	struct coord where;     // teleport target
	bool whereIsEye;        // teleport: pos is the eye (a prop) rather than the feet (a pad)
	s32 score;
	char label[80];
	char detail[32];
};

static const s32 kFojoBarMaxHits = 48;

// Commands. argKind says whether the bar stops to ask for something after
// the verb: kFojoArgNone runs at once, kFojoArgAnchor switches the bar into
// the argument stage (registers first, then every valid target) and runs
// runArg with what was picked. kFojoArgPick asks for a catalog entry of
// pickKind first, then the same anchor stage with the crosshair on top.
enum { kFojoArgNone = FOJOS_ARG_NONE, kFojoArgAnchor = FOJOS_ARG_ANCHOR, kFojoArgPick = FOJOS_ARG_PICK };

struct imguiOverlayBarAssetCtx {
	const char *q;
	s32 kind;
	s32 wanted;     // literal number from a "#3412" style query, else -1
};

struct fojosModloaderBarCtx {
	const char *q;
	s32 corpus;
	s32 wanted;     // literal number from a "#3412" style query, else -1
};

// imgui_overlay.cpp (the shell)
extern struct chrdata *g_ImGuiOverlayFocusChr;
extern s32 g_ImGuiOverlayTextureProbeId;
extern const u8 *g_ImGuiOverlayTextureProbeData;
extern bool g_ImGuiTeleportPending;
extern bool g_ImGuiTeleportEye;
extern struct coord g_ImGuiTeleportPos;
extern struct prop *g_ImGuiTeleportProp;
extern bool g_ImGuiSpawnPending;
extern s32 g_ImGuiSpawnKind;
extern s32 g_ImGuiSpawnIndex;
extern bool g_ImGuiSpawnCrosshair;
extern struct coord g_ImGuiSpawnPos;
extern struct prop *g_ImGuiSpawnProp;
extern struct imguiOverlaySettingsHook g_ImGuiOverlaySettingsHooks[kFojoMaxHooks];
extern s32 g_ImGuiOverlaySettingsHookCount;
extern imguiOverlayVoidFn g_ImGuiOverlayShutdownHooks[kFojoMaxHooks];
extern s32 g_ImGuiOverlayShutdownHookCount;
extern imguiOverlayChrFn g_ImGuiOverlayChrFocusHooks[kFojoMaxHooks];
extern s32 g_ImGuiOverlayChrFocusHookCount;
extern imguiOverlayDropFn g_ImGuiOverlayDropHooks[kFojoMaxHooks];
extern s32 g_ImGuiOverlayDropHookCount;
extern imguiOverlayNamerFn g_ImGuiOverlayHeadBodyNamer;
extern imguiOverlayNamerFn g_ImGuiOverlayFileNamer;
extern imguiOverlayQueryFn g_ImGuiOverlayFreeCamQuery;
bool imguiOverlayHookRoom(s32 count, const char *what);
extern struct fojosBarCorpus g_ImGuiOverlayBarCorpora[kFojoMaxHooks];
extern s32 g_ImGuiOverlayBarCorpusCount;
extern struct fojosPickCatalog g_ImGuiOverlayPickCatalog;
extern imguiOverlayPadNamerFn g_ImGuiOverlayPadNamer;
extern imguiOverlayPadNamerFn g_ImGuiOverlayPadSymboler;
bool imguiOverlayPropIsCurrent(struct prop *prop);
bool imguiOverlayChrIsCurrent(struct chrdata *chr);
void imguiOverlayFocusTextureId(s32 textureId);
bool imguiOverlayCanAimInspect(void);
void imguiOverlayBringFlagToCurrentWorkspace(bool *open);
void imguiOverlaySaveWindowState(void);
extern s32 g_ImGuiOverlayBarPick;
extern s32 g_ImGuiOverlayBarPickKind;
void imguiOverlayVerbTeleport(const struct coord *where, bool eye, const char *label);
void imguiOverlayQueueSpawn(s32 kind, s32 index, bool crosshair, const struct coord *where, const char *label);
bool imguiOverlayBarFuzzy(const char *cand, const char *query, s32 *outScore);
void imguiOverlayBarPush(s32 kind, s32 index, struct prop *prop, s32 score, const char *label, const char *detail, const struct fojosRef *ref = NULL);

// fojos_extini.cpp
void fojosExtIniRegister(void);

// fojos_modloader.cpp
void fojosModloaderRegister(void);

// fojos_port4p.cpp
void fojosPort4pRegister(void);

// fojos_kailua.cpp
void fojosKaiLuaRegister(void);

// fojos_net.cpp
void fojosNetRegister(void);

// fojos_fojo.cpp
void fojosFojoRegister(void);

#endif
