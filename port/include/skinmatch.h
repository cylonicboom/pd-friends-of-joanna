#ifndef _IN_SKINMATCH_H
#define _IN_SKINMATCH_H

#include <PR/ultratypes.h>
#include "fs.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Skin match: a body texture borrows the tone of the head it is drawn under.
 *
 * Nothing is baked. A body texture carries a companion mask (<tex>.skin.png,
 * R = skin weight, G = sheer-garment layer id 1-4) and a head texture carries
 * tag points (<tex>.skin.json). At texture upload the engine measures both
 * against the real texel0 pixels: the body's bare-skin dark/light axis in
 * Oklab, one affine gain/offset per garment layer in linear RGB, and the
 * head's dark/light from its tag points. chrRender brackets a chr's body draws
 * with G_SKINMATCH_EXT naming the head; fast3d sets SHADER_OPT_SKINMATCH for
 * masked textures inside the bracket and the fragment shader does the rest.
 *
 * Eligibility is three layers: the Video.SkinMatch setting, then the hardcoded
 * denylist below (robots, Skedar, Maians - both body and head side), then the
 * presence of a sidecar. Mod-added bodies are eligible by default; a mod that
 * ships a non-human body simply ships no mask for it.
 *
 * Two ways of moving a masked texel, blended by `tone` (0-1):
 *
 *   range (tone 0): the texel's place between the body's dark and light picks
 *   the same place between the head's. The head's tags have to span as much
 *   shading as the body's skin does; where they do not the body flattens, and
 *   on a dark head what is left is one dark fill.
 *
 *   tone (tone 1): the body keeps its own shading and only its tone moves. A
 *   texel k times as light as the body's tone (mid) comes out k times as light
 *   as the head's, rolling off toward white above it; chroma is the head's.
 *
 * Tone is per head ("tone" in its tags file), else Video.SkinMatchTone, else
 * automatic from how dark the head is: at or above SKINMATCH_TONE_AUTO_PALE
 * (Oklab L of the head's tone) it is 0, so a pale head draws exactly as it did
 * before tone existed; at or below SKINMATCH_TONE_AUTO_DARK it is 1.
 *
 * tools/skinmatch/sim.py is a numpy port of the measuring and of the shader;
 * change them together.
 */

#define SKINMATCH_MAX_LAYERS 4
// Bare skin a body texture needs of its own to be measured, and to fit its
// garment layers. Below these it borrows the bare skin of its model's other
// masked textures (see skinmatchBodyRemeasure).
#define SKINMATCH_MIN_OWN_BARE 4
#define SKINMATCH_MIN_FIT_BARE 8
#define SKINMATCH_MAX_TAGS 16
// One body entry per masked body TEXTURE in use, one head entry per tagged
// head, one sidecar per .skin.* file found by the ext_tex scan. The shipped
// set is about 1100 masks (each with a settings file) and 200 tag files.
#define SKINMATCH_MAX_BODIES 512
#define SKINMATCH_MAX_HEADS 256
#define SKINMATCH_MAX_SIDECARS 4096

#define SKINMATCH_TONE_AUTO_DARK 0.56f
#define SKINMATCH_TONE_AUTO_PALE 0.70f

#define SKINMATCH_SIDECAR_MASK 0
#define SKINMATCH_SIDECAR_TAGS 1

struct skinmatchgarment {
	f32 gain[3];
	f32 off[3];
	f32 alpha;     // 1 - mean(gain) before nudge, the human-facing opacity
	f32 tint[3];   // off / alpha, linear RGB
	s32 ntexels;
	u8 valid;
	u8 flat;       // covered region had no shading range: multiplicative fallback
	u8 opaque;     // mean gain < 0.15: this is cloth, not a sheer layer
};

struct skinmatchbody {
	u8 used;
	u8 type;
	u16 id;
	s32 texnum;
	s8 ownerMod;
	u16 width;      // mask dimensions: texture dimensions * maskscale
	u16 height;
	u8 maskscale;   // 1, 2 or 4 mask texels per texture texel (subdivision)
	u8 *mask;       // 2 bytes per mask texel (R skin weight, G layer), rows in upload order
	u8 *rgba;       // copy of the last texel0 pixels the descriptors were measured on (texture dims)
	u32 maskgl;     // renderer texture id, 0 until uploaded
	u8 maskdirty;   // mask edited since the last upload
	u8 ready;       // descriptors measured against real pixels
	u8 pending;     // needs the next pixel upload to measure against
	u8 denied;      // sidecar exists but the body is on the denylist (logged once)
	f32 dark[3];
	f32 light[3];
	f32 mid[3];     // the body's tone: mean Oklab of the middle fifth of its bare skin by L
	s32 nbare;      // bare skin texels of this texture's own
	u8 borrowed;    // measured or fitted with bare skin lent by the model's other textures
	struct skinmatchgarment garment[SKINMATCH_MAX_LAYERS];
	f32 nudge[SKINMATCH_MAX_LAYERS]; // opacity delta, percent
	f32 strength;   // 0-1 how far masked texels move toward the head tone
	f32 detail;     // 0-1 how much of the texel's own deviation from the skin axis survives
	char path[FS_MAXPATH + 1];
};

struct skinmatchtag {
	s16 x;
	s16 y;   // texture row in upload order (same convention as the mask)
	u8 r;
};

struct skinmatchhead {
	u8 used;
	u16 id;
	s32 texnum;
	s8 ownerMod;
	struct skinmatchtag tags[SKINMATCH_MAX_TAGS];
	s32 ntags;
	f32 nudgedark;   // Oklab L offsets, in percent of L
	f32 nudgelight;
	f32 tone;        // 0-1 range remap vs tone transfer; negative = not set, see skinmatchHeadTone
	u8 ready;
	u8 pending;
	u16 width;
	u16 height;
	u8 *rgba;
	f32 dark[3];
	f32 light[3];
	f32 mid[3];      // the head's tone: mean Oklab over all tags, nudged with them
	char path[FS_MAXPATH + 1];
};

extern s32 g_SkinMatchEnabled;
extern s32 g_SkinMatchTone; // Video.SkinMatchTone: -1 automatic, 0-100 percent for every head that sets none

void skinmatchInit(void);
void skinmatchOnTextureCacheClear(void);

// ext_tex scan: a <hex>.skin.png / <hex>.skin.json found beside the overrides.
void skinmatchRegisterSidecar(u8 type, u16 id, s32 texnum, s8 ownerMod, const char *path, s32 kind);
s32 skinmatchNumSidecars(void);

// Eligibility switches. Vanilla non-humans by id; everything else is eligible.
bool skinmatchBodyEligible(s32 bodynum);
bool skinmatchHeadEligible(s32 headnum);

// Renderer side. Lookups create the entry from a registered sidecar on first
// use; the pixel hook measures the descriptors when the texture is decoded.
// Identity is (id, texnum) - the model's raw fileNum and the global texture
// number, which is how tex.c stamps every model texture (G_TEXTYPE_GENERAL);
// `type` is carried for the record and never compared.
struct skinmatchbody *skinmatchBodyFor(u8 type, s32 owner, u16 id, s32 texnum, bool create);
struct skinmatchhead *skinmatchHeadFor(u16 fileid, bool create);
struct skinmatchhead *skinmatchHeadForTex(u16 id, s32 texnum);
bool skinmatchWantsPixels(u8 type, u16 id, s32 texnum);
void skinmatchOnTexturePixels(u8 type, u16 id, s32 texnum, const u8 *rgba, u32 width, u32 height);
// Fills body/head/gain/off/params/mid (45 floats: 6 + 6 + 12 + 12 + 3 + 6;
// params is strength, detail, tone; mid is the body's tone then the head's).
// False when either side is not ready.
#define SKINMATCH_RESOLVE_FLOATS 45
// The tone this head draws with: its own, else the setting, else automatic.
f32 skinmatchHeadTone(const struct skinmatchhead *head);
bool skinmatchResolve(const struct skinmatchbody *body, const struct skinmatchhead *head, f32 *out);

// Editor side (imgui panel).
struct skinmatchbody *skinmatchBodyCreateBlank(u8 type, u16 id, s32 texnum, u16 width, u16 height, u8 maskscale);
// 3x3 blur of the skin weight, garment ids untouched: softens a mask edge.
void skinmatchBodyFeather(struct skinmatchbody *body);
// The texture texel under a mask texel.
u32 skinmatchBodyTexIndex(const struct skinmatchbody *body, u32 mx, u32 my);
struct skinmatchhead *skinmatchHeadCreateBlank(u16 id, s32 texnum);
void skinmatchBodyRemeasure(struct skinmatchbody *body);
void skinmatchHeadRemeasure(struct skinmatchhead *head);
s32 skinmatchBodySave(struct skinmatchbody *body, const char *dir);
s32 skinmatchHeadSave(struct skinmatchhead *head, const char *dir);
s32 skinmatchBodyIndex(const struct skinmatchbody *body);
struct skinmatchbody *skinmatchBodyAt(s32 index);
struct skinmatchhead *skinmatchHeadAt(s32 index);

// Colour math shared with the panel.
void skinmatchSrgbToOklab(u8 r, u8 g, u8 b, f32 out[3]);
void skinmatchOklabToSrgb(const f32 lab[3], u8 out[3]);

#ifdef __cplusplus
}
#endif

#endif
