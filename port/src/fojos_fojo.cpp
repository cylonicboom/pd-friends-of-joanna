// fojOS for fojo: Audio, Proportions, Stance, Sway, Pause Blur, Menu Bg, Crosshair, Profiles, tiles, editor spawns.
// Registered through fojos.h; the shell is imgui_overlay.cpp.

#include "fojos_internal.h"

// src/game/bodyshape.c: the latched chr's joints, named and paired off her
// model. Declared by hand, like the rest of the game's symbols in
// fojos_internal.h: the game headers are not extern "C" wrapped.
// BODYGROUP_COUNT there is 9.
static const s32 kFojoBodyGroupCount = 9;
extern "C" s32 g_BodyShapeIsolate;
extern "C" s32 bodyShapeLatch(struct chrdata *chr);
extern "C" void bodyShapeRelease(void);
extern "C" void bodyShapeReset(void);
extern "C" const char *bodyShapeGroupName(s32 group);
extern "C" s32 bodyShapeGroupJoints(s32 group, s32 *left, s32 *right);
extern "C" s32 bodyShapeGroupSet(s32 group, f32 len, f32 width, f32 depth);
extern "C" s32 bodyShapeGroupGet(s32 group, f32 *len, f32 *width, f32 *depth);
extern "C" s32 bodyShapeMirrorOf(s32 mtx);
extern "C" const char *bodyShapeJointLabel(s32 mtx);
// BODYSHAPE_TARGET_* there: body 0, operative 1, outfit 2.
extern "C" s32 bodyShapeBake(s32 target);
extern "C" s32 bodyShapeChrWrite(struct chrdata *chr, char *buf, s32 len);
extern "C" void bodyShapeResolve(s32 bodynum, s32 headnum, f32 out[][3]);
extern "C" f32 bodyShapeChrStature(struct chrdata *chr);
extern "C" f32 bodyShapeFit(f32 eye, f32 stature, s32 bodynum, s32 headnum);
extern "C" f32 bodyShapeChrFit(struct chrdata *chr);
extern "C" const char *bodyShapeName(s32 headBodyIndex);

static bool g_ImGuiOverlayShowProportions = false;
static bool g_ImGuiOverlayShowStance = false;
static bool g_ImGuiOverlayShowPauseBlur = false;
static bool g_ImGuiOverlayShowSway = false;
static bool g_ImGuiOverlayShowCrosshair = false;
static bool g_ImGuiOverlayShowMenuBg = false;
static bool g_ImGuiOverlayShowAudio = false;
static bool g_ImGuiOverlayShowProfiles = false;
static struct chrdata *g_ImGuiPropChr = NULL;
static s32 g_ImGuiPropChrnum = -1;
static bool g_ImGuiPropApply = true;
static bool g_ImGuiPropLinkScale = true;

// Concept art is drawn at its own scale, and it is never the engine's: a chart
// where the lead is 6'4" has to land somewhere in a game whose tallest body is
// 5'11.7". This is the ratio between the two -- engine centimetres per chart
// centimetre -- so a height can be read in the units it was designed in and
// typed in the units the engine wants. 1.0 means the chart is already engine
// scale. It persists, because it is a property of a project rather than a view.
// It lives with the body shapes (bodyshape.c), which read real heights off it.
extern "C" f32 g_BodyShapeRuler;
extern "C" s32 g_BodyShapeRulerAuto;
#define g_ImGuiPropLoreScale g_BodyShapeRuler
static bool g_ImGuiPropTypeValues = false;
static s16 g_ImGuiPropPartJoint[kFojoMaxHitPart];
static bool g_ImGuiPropMirror = true;
static bool g_ImGuiPropDrawBox = true;
static s32 g_ImGuiPropMarkJoint = -1;
static f32 g_ImGuiPropHeight = 0.0f;
static f32 g_ImGuiPropScale = 1.0f;
static s32 g_ImGuiPropBaseHeight = 0;
static f32 g_ImGuiPropBaseScale = 1.0f;
static void imguiPropLatch(struct chrdata *chr);

// ---------------------------------------------------------------------------
// Proportions panel
//
// Latch onto a spawned chr and mutate her height, model scale and joint scales
// live. Everything here writes per-chr overrides rather than the shared
// g_HeadsAndBodies row, because bodies are shared -- writing the row while
// latched onto a guard would resize every guard wearing it.
//
// The three knobs have three different latencies. Joint scales are read every
// frame in chrHandleJointPositioned, so they are live for free. Model scale is
// a one-line setter on the live model. Height was copied into vv_eyeheight when
// the chr body was built, so it has to be re-applied through playerSetHeight,
// and only means anything when the latched chr is the player -- AI use a flat
// chr->height and never consult the body row.
// ---------------------------------------------------------------------------

static void imguiPropRelease(void)
{
	g_ImGuiPropChr = NULL;
	g_ImGuiPropChrnum = -1;
	bodyShapeRelease();
}

/**
 * The latch survives the panel being closed -- only losing the chr should
 * end it. A slot pointer alone is not enough to say the chr is still the
 * same one: chrnum goes to -1 when a slot is freed and a fresh number is
 * assigned when it is reused, and the chr slots are reallocated per stage, so a
 * stale pointer can land in bounds on somebody else entirely. Pin the chrnum
 * at latch and compare it, or edits meant for one character silently follow
 * the slot to whoever spawns into it next.
 */
static bool imguiPropLatchIsLive(void)
{
	return g_ImGuiPropChr
		&& imguiOverlayChrIsCurrent(g_ImGuiPropChr)
		&& (s32)g_ImGuiPropChr->chrnum == g_ImGuiPropChrnum;
}

static bool imguiPropChrIsPlayer(struct chrdata *chr)
{
	return chr && g_Vars.currentplayer
		&& g_Vars.currentplayer->prop
		&& g_Vars.currentplayer->prop->chr == chr;
}

static s32 imguiPropCountSharingBody(s32 bodynum)
{
	s32 n = 0;

	if (chrsGetNumSlots() <= 0) {
		return 0;
	}

	for (s32 i = 0; i < chrsGetNumSlots(); i++) {
		if (chrslotGet(i)->chrnum >= 0 && chrslotGet(i)->bodynum == bodynum) {
			n++;
		}
	}

	return n;
}

static s32 imguiPropJointCount(struct chrdata *chr)
{
	if (!chr || !chr->model || !chr->model->definition || !chr->model->definition->skel) {
		return 0;
	}

	s32 n = (s32)chr->model->definition->skel->numthings;

	return n > kFojoMaxJointOverrides ? kFojoMaxJointOverrides : n;
}

/**
 * The same joint on the other side, as a matrix index.
 *
 * This used to read skel->things[joint][1] with the matrix index it was
 * handed. That table is indexed by animation part, and a part and a matrix
 * are different numbers for the same joint: the pelvis is part 0 and matrix
 * 4, and things[4] is the right upper arm's part, whose mirror is 3 -- which
 * as a matrix is the right upper arm. So the pelvis row, with mirror ticked,
 * wrote its numbers to an arm. bodyshape.c goes part -> part -> matrix.
 */
static s32 imguiPropJointMirror(struct chrdata *chr, s32 joint)
{
	(void)chr;

	return bodyShapeMirrorOf(joint);
}

static void imguiPropLatch(struct chrdata *chr)
{
	if (!imguiOverlayChrIsCurrent(chr)) {
		return;
	}

	g_ImGuiPropChr = chr;
	g_ImGuiPropChrnum = (s32)chr->chrnum;

	s32 bodynum = (s32)chr->bodynum;
	bool bodyok = bodynum >= 0 && bodynum < g_NumHeadsAndBodies;

	g_ImGuiPropBaseHeight = bodyok ? (s32)g_HeadsAndBodies[bodynum].height : 0;
	g_ImGuiPropBaseScale = bodyok ? g_HeadsAndBodies[bodynum].scale : 1.0f;
	for (s32 i = 0; i < kFojoMaxHitPart; i++) {
		g_ImGuiPropPartJoint[i] = -1;
	}

	g_ImGuiPropHeight = (f32)g_ImGuiPropBaseHeight;
	g_ImGuiPropScale = g_ImGuiPropBaseScale;
	g_ImGuiPropMarkJoint = -1;

	// Reads the joint map off her model and fills the override table with
	// identity, so the values the panel shows are the values the engine reads.
	bodyShapeLatch(chr);
}

static void imguiPropApplyLive(struct chrdata *chr)
{
	s32 bodynum = (s32)chr->bodynum;
	bool bodyok = bodynum >= 0 && bodynum < g_NumHeadsAndBodies;

	if (!g_ImGuiPropApply) {
		g_JointScaleChr = NULL;

		if (chr->model && bodyok) {
			modelSetScale(chr->model, g_ImGuiPropBaseScale * 0.10000001f);
		}

		if (imguiPropChrIsPlayer(chr)) {
			playerSetHeight(g_ImGuiPropBaseHeight, (s32)chr->headnum);
		}

		return;
	}

	g_JointScaleChr = chr;

	if (chr->model) {
		modelSetScale(chr->model, g_ImGuiPropScale * 0.10000001f);
	}

	if (imguiPropChrIsPlayer(chr)) {
		playerSetHeight((s32)(g_ImGuiPropHeight + 0.5f), (s32)chr->headnum);
	}
}

// ----------------------------------------------------------------------------
// Stance panel
//
// The numbers behind the stance system, live. Every one of them started as a
// guess that only play could settle, so the point of this panel is to settle
// them without a rebuild - move a slider, walk into a room, decide. What sticks
// goes into pd.ini under [Stance]; stance-tuning.md says what each one does and
// what it interacts with.
//
// Everything here is read every frame by the thing it governs, so a change
// takes effect on the next one. Nothing here is saved by the panel itself.
// ----------------------------------------------------------------------------

static void imguiOverlayStanceKnob(const char *label, f32 *value, f32 min, f32 max,
		const char *fmt, const char *help)
{
	ImGui::SliderFloat(label, value, min, max, fmt);

	if (help && ImGui::IsItemHovered()) {
		ImGui::SetTooltip("%s", help);
	}
}

static void imguiOverlayDrawStancePanel(void)
{
	f32 degrees;

	ImGui::TextDisabled("Defaults live in constants.h. pd.ini [Stance] sets where these start.");
	ImGui::Separator();

	{
		bool fojo = g_FojoMovement != 0;

		if (ImGui::Checkbox("Fojo movement", &fojo)) {
			g_FojoMovement = fojo ? 1 : 0;
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("The two-stance system, and only that: third person forced,\n"
					"the aim button as the door into the low ready, the low ready\n"
					"and reload speed penalties, and the stance lock.\n"
					"\n"
					"Off is the port's shape - third person is a view on its own\n"
					"bind and aiming is free. Jump, the roll, the flinch and the\n"
					"melee combos are not part of this and are always on.\n"
					"\n"
					"Off by default. Takes effect on the next frame; a body that\n"
					"exists already is taken down the way it was built.");
		}

		if (!fojo) {
			ImGui::TextDisabled("(stance knobs below do nothing while this is off)");
		}
	}

	ImGui::Separator();

	if (ImGui::CollapsingHeader("Stances", ImGuiTreeNodeFlags_DefaultOpen)) {
		imguiOverlayStanceKnob("Low ready speed", &g_AimStanceSpeed, 0.1f, 1.0f, "%.2f",
				"What fraction of her walk she keeps while aiming.\n"
				"Stacks with the crouch multipliers: 0.5 ducked, 0.35 squatting.");
	}

	if (ImGui::CollapsingHeader("Flinch", ImGuiTreeNodeFlags_DefaultOpen)) {
		imguiOverlayStanceKnob("Flinch speed", &g_FlinchSpeed, 0.1f, 1.0f, "%.2f",
				"What she is cut to at the moment a shot lands.\n"
				"Recovers linearly to full across the flinch.");

		ImGui::SliderInt("Flinch ticks", &g_FlinchBusy, 0, 240);

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("The window used when a flinch starts no animation -\n"
					"no body to play one, or a body already busy with a roll.\n"
					"When an animation does play, its own length is used instead.");
		}

		ImGui::SliderInt("Flinch ticks max", &g_FlinchBusyMax, 0, 600);

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("The ceiling no reel may exceed, whatever its animation says.\n"
					"This is what stops a frozen animation pinning her.");
		}
	}

	if (ImGui::CollapsingHeader("Melee", ImGuiTreeNodeFlags_DefaultOpen)) {
		imguiOverlayStanceKnob("Body reach", &g_MeleeBodyReach, 0.0f, 400.0f, "%.0f",
				"How far a swing reaches past the weapon's own melee range,\n"
				"measured from her rather than from the camera.\n"
				"60 plus a bare hand's own 60 is 120 - a human guard's punch.");

		degrees = acosf(g_MeleeConeCos) * 180.0f / 3.14159265f;

		if (ImGui::SliderFloat("Cone (deg either side)", &degrees, 5.0f, 90.0f, "%.0f")) {
			g_MeleeConeCos = cosf(degrees * 3.14159265f / 180.0f);
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("How far off the direction she is looking a target may stand.\n"
					"Horizontal only, so looking at the floor does not stop a punch.\n"
					"Stored as a cosine; the sweep compares against that directly.");
		}
	}

	if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
		imguiOverlayStanceKnob("Camera distance", &g_ThirdPersonCamDist, 0.0f, 1000.0f, "%.0f",
				"How far behind her the camera wants to be.");
		imguiOverlayStanceKnob("Wall clearance", &g_ThirdPersonCamClearance, 0.0f, 200.0f, "%.0f",
				"How far short of a wall the camera stops.");
		imguiOverlayStanceKnob("Give up under", &g_ThirdPersonCamMinDist, 0.0f, 500.0f, "%.0f",
				"Below this the camera sits on the eye instead.\n"
				"The body is still drawn, which is what the fade is for.");
		imguiOverlayStanceKnob("Shoulder (right +)", &g_ThirdPersonCamSide, -150.0f, 150.0f, "%.0f",
				"Units to her right of the eye; negative for the left shoulder.\n"
				"The crosshair stays honest, but the shot starts beside her,\n"
				"so a camera leaned past a corner shoots past it.");
		imguiOverlayStanceKnob("Forward (front -)", &g_ThirdPersonCamForward, -150.0f, 150.0f, "%.0f",
				"Units along her level facing, holding height whatever the pitch.\n"
				"Negative brings the camera round in front of her.");
		imguiOverlayStanceKnob("Height", &g_ThirdPersonCamHeight, -150.0f, 150.0f, "%.0f",
				"Units straight up in the world, not along the camera's up.");

		{
			static const char *tethers[] = { "Off", "Loose", "Normal", "Tight" };
			int tether = g_ThirdPersonCamTether;

			if (tether < 0 || tether > 3) {
				tether = 0;
			}

			if (ImGui::Combo("Camera tether", &tether, tethers, 4)) {
				g_ThirdPersonCamTether = tether;
			}

			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("The camera on a pole that pivots about her.\n"
						"Right stick orbits the camera; she turns to face where\n"
						"the left stick takes her, and faces the camera while firing.\n"
						"Loose swings to 60 degrees, Normal 45, Tight 30.\n"
						"Off is the rigid camera, body facing the aim.");
			}
		}

		imguiOverlayStanceKnob("Body turn (deg/tick)", &g_TetherBodyTurnSpeed, 5.0f, 90.0f, "%.0f",
				"With the tether on: how fast she turns to face her travel.\n"
				"30 is an about-turn in a tenth of a second; 90 is instant.");
	}

	if (ImGui::CollapsingHeader("Body fade", ImGuiTreeNodeFlags_DefaultOpen)) {
		imguiOverlayStanceKnob("Fade starts at", &g_BodyFadeStart, 0.0f, 1000.0f, "%.0f",
				"The camera distance the body starts going translucent at.\n"
				"Fully faded by the give-up distance above.");
		imguiOverlayStanceKnob("Fade depth", &g_BodyFadeFloor, 0.0f, 1.0f, "%.2f",
				"How much of her alpha the fade takes at its deepest.\n"
				"1.0 would remove her outright, which reads as a bug.");
	}

	if (ImGui::CollapsingHeader("Body split", ImGuiTreeNodeFlags_DefaultOpen)) {
		s32 i;

		ImGui::TextWrapped("Parts ticked here keep walking while a punch, reload, flinch "
				"or throw plays on everything above them. A roll and a death are whole "
				"body moves and ignore this.");
		ImGui::TextDisabled("The chr skeleton is 15 joints and they have no names in this "
				"tree yet, so the default is a guess: tick until the legs stop following "
				"the punch. If the ARMS freeze instead, the guess was inverted.");

		for (i = 0; i < 15; i++) {
			char label[32];
			bool on = (g_AnimSplitLowerMask & (1 << i)) != 0;

			snprintf(label, sizeof(label), "joint %d", i);

			if (ImGui::Checkbox(label, &on)) {
				if (on) {
					g_AnimSplitLowerMask |= 1 << i;
				} else {
					g_AnimSplitLowerMask &= ~(1 << i);
				}
			}

			if (i % 3 != 2 && i != 14) {
				ImGui::SameLine();
			}
		}

		ImGui::Text("mask 0x%04x", (unsigned)g_AnimSplitLowerMask);

		ImGui::Separator();
		ImGui::TextDisabled("Live");

		// A split that is not working looks the same from the outside whichever
		// way it broke - the legs stop. These four numbers say which: a mask
		// with no slot two behind it, a mask still set after the one shot ended,
		// or a blend that never reached the end of its crossfade.
		if (imguiOverlayCanAimInspect() && g_Vars.currentplayer->prop
				&& g_Vars.currentplayer->prop->chr
				&& g_Vars.currentplayer->prop->chr->model
				&& g_Vars.currentplayer->prop->chr->model->anim) {
			struct chrdata *bond = g_Vars.currentplayer->prop->chr;
			struct anim *anim = bond->model->anim;

			ImGui::Text("anim %d  slot2 %d  fracmerge %.2f",
					(s32)anim->animnum, (s32)anim->animnum2, anim->fracmerge);
			ImGui::Text("live mask 0x%04x  oneshot %d",
					(unsigned)anim->splitmask, (s32)bond->oneshotanim);

			if (anim->splitmask && !anim->animnum2) {
				ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
						"split with no second slot - legs have nothing to play");
			} else if (anim->splitmask && !bond->oneshotanim) {
				ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
						"split outlived its one shot - legs are stuck on slot two");
			}
		} else {
			ImGui::TextDisabled("(no live player)");
		}
	}

	if (ImGui::CollapsingHeader("Reload", ImGuiTreeNodeFlags_DefaultOpen)) {
		imguiOverlayStanceKnob("Reload speed", &g_ReloadSpeed, 0.01f, 1.0f, "%.2f",
				"What is left of her walk while she is reloading.\n"
				"The heaviest of the four multipliers on purpose - a reload\n"
				"already costs the stance and the trigger, and this is what\n"
				"makes choosing when to do one a decision. Stacks with the rest.");

		bool reloadAnim = g_ReloadAnimEnabled != 0;

		if (ImGui::Checkbox("Play the reload animation", &reloadAnim)) {
			g_ReloadAnimEnabled = reloadAnim ? 1 : 0;
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Off by default. The animation is stock and already in\n"
					"the ROM; what is new is a player body to play it on, and\n"
					"it is off until it has been looked at against each gun.\n"
					"Turning it off mid-reload is safe - the reload is the\n"
					"gun's, and the body was never being waited on.");
		}

		imguiOverlayStanceKnob("Reload anim speed", &g_ReloadAnimSpeed, 0.1f, 4.0f, "%.2f",
				"How fast the body plays its reload animation.\n"
				"The reload's own length is the weapon's, and the two do not\n"
				"agree - the body gives up as soon as the gun is loaded, so this\n"
				"is about making the reach look like it belongs to that gun.");
	}

	if (ImGui::CollapsingHeader("Roll", ImGuiTreeNodeFlags_DefaultOpen)) {
		imguiOverlayStanceKnob("Roll impulse", &g_RollImpulse, 0.0f, 200.0f, "%.1f",
				"The push a combat roll gets, for players and simulants alike.");
	}

	if (ImGui::CollapsingHeader("Build", ImGuiTreeNodeFlags_DefaultOpen)) {
		bool enabled = g_BuildSpeedEnabled != 0;

		if (ImGui::Checkbox("Build affects movement", &enabled)) {
			g_BuildSpeedEnabled = enabled ? 1 : 0;
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Off is vanilla: everyone walks the same, and the\n"
					"simulant path keeps the multiply that flattens the\n"
					"whole body table to within a rounding error of 1.");
		}

		imguiOverlayStanceKnob("Reference height", &g_BuildSpeedRef, 60.0f, 300.0f, "%.0f",
				"The body height that walks at exactly 1. Everything else is a\n"
				"delta from it, so a stock roster is untouched while this sits\n"
				"at 159. Move it if the roster is normalised to something else.");

		imguiOverlayStanceKnob("Crouch discount", &g_BuildCrouchMix, 0.0f, 1.0f, "%.2f",
				"How much of the crouch price scales with build. 0 keeps the\n"
				"flat multipliers; 1 charges each body for the fraction of\n"
				"herself she folds away, which the crouch already computes.\n"
				"A short character is slower standing and faster crouched.");
	}

	ImGui::Separator();

	if (ImGui::Button("Reset to defaults")) {
		stanceTuningReset();
	}
}

// One game unit is about one centimetre -- docs/heights.md -- which is the only
// reason a feet-and-inches readout means anything. Nothing in the engine works
// in these units. This is here so a number can be recognised as a person: 159
// is a value, 5'2.6" is somebody.
// The sixteen body parts the engine already has names for. They come off the
// bbox nodes, which is where damage location is decided, so these are not
// labels invented for this panel -- they are what the game itself calls the
// pieces of a body when it works out where a bullet landed.
static const char *imguiPropHitPartName(s32 hitpart)
{
	switch (hitpart) {
	case HITPART_LFOOT:       return "foot L";
	case HITPART_LSHIN:       return "shin L";
	case HITPART_LTHIGH:      return "thigh L";
	case HITPART_RFOOT:       return "foot R";
	case HITPART_RSHIN:       return "shin R";
	case HITPART_RTHIGH:      return "thigh R";
	case HITPART_PELVIS:      return "pelvis";
	case HITPART_HEAD:        return "head";
	case HITPART_LHAND:       return "hand L";
	case HITPART_LFOREARM:    return "forearm L";
	case HITPART_LBICEP:      return "bicep L";
	case HITPART_RHAND:       return "hand R";
	case HITPART_RFOREARM:    return "forearm R";
	case HITPART_RBICEP:      return "bicep R";
	case HITPART_TORSO:       return "torso";
	case HITPART_TAIL:        return "tail";
	case HITPART_GUN:         return "gun";
	case HITPART_HAT:         return "hat";
	case HITPART_GENERAL:     return "general";
	case HITPART_GENERALHALF: return "general half";
	}

	return NULL;
}

/**
 * Pair every named body part with the joint that carries it.
 *
 * A bbox node knows what part of a body it is -- that is how damage location
 * works -- and a chrinfo node knows which matrix a subtree follows. Neither
 * knows the other, but the tree does: a bbox's nearest chrinfo ANCESTOR names
 * the joint that part rides on. Walking that relation is the whole bridge from
 * a part with a name to a matrix the scale hook can reach, and it is read off
 * the model rather than guessed, so it is right for whatever body is latched
 * instead of right for the one that was measured.
 */
static s32 imguiPropCollectParts(struct chrdata *chr, struct imguiPropPartRow *out, s32 max)
{
	struct modelnode *node;
	s32 count = 0;

	if (chr == NULL || chr->model == NULL || chr->model->definition == NULL) {
		return 0;
	}

	node = chr->model->definition->rootnode;

	while (node && count < max) {
		if ((node->type & 0xff) == MODELNODETYPE_BBOX && node->rodata) {
			// modelFindNodeMtxIndex rather than a walk of our own. The first
			// version here looked only for CHRINFO, and on a chr model CHRINFO
			// is the ROOT node -- so every part in the body resolved to the same
			// joint and editing any of them moved one limb. The engine's own
			// resolver also accepts POSITION and POSITIONHELD, and POSITION is
			// what actually carries the per-part matrix. Calling it means this
			// cannot drift from what the renderer believes.
			s32 joint = modelFindNodeMtxIndex(node, 0);

			{
				s32 hp = node->rodata->bbox.hitpart;

				if (hp >= 0 && hp < kFojoMaxHitPart && g_ImGuiPropPartJoint[hp] >= 0) {
					joint = g_ImGuiPropPartJoint[hp];
				}
			}

			if (joint >= 0 && joint < kFojoMaxJointOverrides) {
				// The box itself, kept so a row can be checked against what it
				// claims to be. A pelvis and an arm do not occupy the same
				// space, so if two rows resolve to one joint the extents say
				// whether that is the model or a mistake in here.
				out[count].hitpart = node->rodata->bbox.hitpart;
				out[count].joint = joint;
				out[count].ymin = node->rodata->bbox.ymin;
				out[count].ymax = node->rodata->bbox.ymax;
				out[count].xmin = node->rodata->bbox.xmin;
				out[count].xmax = node->rodata->bbox.xmax;
				count++;
			}
		}

		if (node->child) {
			node = node->child;
		} else {
			while (node) {
				if (node->next) {
					node = node->next;
					break;
				}

				node = node->parent;
			}
		}
	}

	return count;
}

static void imguiOverlayFormatUsHeight(f32 units, char *buf, size_t len)
{
	f32 inches = units / 2.54f;
	s32 feet = (s32)(inches / 12.0f);
	f32 rem = inches - (f32)feet * 12.0f;

	// Otherwise 11.96 inches prints as 5'12.0".
	if (rem >= 11.95f) {
		feet += 1;
		rem = 0.0f;
	}

	snprintf(buf, len, "%d'%.1f\"", feet, rem);
}

static void imguiOverlayDrawProportionsPanel(void)
{
	// Switching stages, or anything else that takes the chr out of memory, is
	// the only thing that ends a latch -- closing this window does not. The
	// engine drops its own pointer in the chr free path and in lvReset; this
	// catches the case where the panel was closed while that happened.
	if (g_ImGuiPropChr && !imguiPropLatchIsLive()) {
		imguiPropRelease();
	}

	struct prop *aimed = imguiOverlayCanAimInspect()
		? propFindAimingAt(HAND_RIGHT, false, FINDPROPCONTEXT_QUERY)
		: NULL;
	struct chrdata *aimedchr = NULL;

	if (aimed && imguiOverlayPropIsCurrent(aimed)
			&& (aimed->type == PROPTYPE_CHR || aimed->type == PROPTYPE_PLAYER)
			&& imguiOverlayChrIsCurrent(aimed->chr)) {
		aimedchr = aimed->chr;
	}

	struct chrdata *self = (g_Vars.currentplayer && g_Vars.currentplayer->prop)
		? g_Vars.currentplayer->prop->chr
		: NULL;

	// TODO(catherine): strings throughout this panel are placeholders.
	if (ImGui::Button("Latch")) {
		imguiPropLatch(aimedchr ? aimedchr : self);
	}

	ImGui::SameLine();

	if (aimedchr) {
		ImGui::Text("aiming at chr 0x%04x", (u32)(u16)aimedchr->chrnum);
	} else if (self) {
		ImGui::TextDisabled("latches you");
	} else {
		ImGui::TextDisabled("no live player");
	}

	// The aim path reads the player's gun direction, which is frozen while
	// the overlay has the mouse -- so it only finds whoever you were already
	// pointing at. Right-clicking a row in Entities is the reliable way in.
	// A picker, because both other ways in have failed in play. The aim path
	// reads a gun direction that is frozen while the overlay holds the mouse,
	// and the Entities context menu depends on finding the right row in another
	// window. This one needs neither: every chr in the level, in one list, with
	// the button next to it.
	if (ImGui::CollapsingHeader("Pick a character", ImGuiTreeNodeFlags_DefaultOpen)) {
		if (chrsGetNumSlots() <= 0) {
			ImGui::TextDisabled("no chr slots");
		} else if (ImGui::BeginTable("fojoproplatchlist", 4,
				ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
				ImVec2(0.0f, 170.0f))) {
			ImGui::TableSetupColumn("chr");
			ImGui::TableSetupColumn("body");
			ImGui::TableSetupColumn("who");
			ImGui::TableSetupColumn("");
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();

			for (s32 i = 0; i < chrsGetNumSlots(); i++) {
				struct chrdata *c = chrslotGet(i);

				if (!imguiOverlayChrIsCurrent(c) || c->prop == NULL || c->model == NULL) {
					continue;
				}

				bool isself = imguiPropChrIsPlayer(c);
				bool islatched = g_ImGuiPropChr == c;

				ImGui::TableNextRow();
				ImGui::PushID(20000 + i);

				ImGui::TableNextColumn();

				if (islatched) {
					imguiOverlayTextMonoColored(ImVec4(0.55f, 0.85f, 0.55f, 1.0f), "%04x", (u32)(u16)c->chrnum);
				} else {
					imguiOverlayTextMono("%04x", (u32)(u16)c->chrnum);
				}

				ImGui::TableNextColumn();
				imguiOverlayTextMono("%d", (s32)c->bodynum);

				ImGui::TableNextColumn();

				if (isself) {
					ImGui::TextDisabled("you");
				} else if (c->aibot) {
					ImGui::TextDisabled("simulant");
				} else {
					ImGui::TextDisabled("ai");
				}

				ImGui::TableNextColumn();

				if (ImGui::SmallButton("latch")) {
					imguiPropLatch(c);
				}

				ImGui::PopID();
			}

			ImGui::EndTable();
		}
	}

	ImGui::TextDisabled("or right-click a character in Entities");

	if (!g_ImGuiPropChr) {
		ImGui::Separator();
		ImGui::TextDisabled("Nothing latched.");
		return;
	}

	struct chrdata *chr = g_ImGuiPropChr;
	s32 bodynum = (s32)chr->bodynum;
	bool bodyok = bodynum >= 0 && bodynum < g_NumHeadsAndBodies;
	bool isplayer = imguiPropChrIsPlayer(chr);

	ImGui::Text("latched chr 0x%04x%s", (u32)(u16)chr->chrnum, isplayer ? " (you)" : "");
	ImGui::SameLine();

	if (ImGui::Button("Release")) {
		imguiPropRelease();
		return;
	}

	ImGui::SameLine();
	ImGui::Checkbox("apply", &g_ImGuiPropApply);

	ImGui::Separator();

	s32 sharing = imguiPropCountSharingBody(bodynum);

	ImGui::Text("body 0x%02x", (u32)bodynum);
	ImGui::SameLine();

	if (sharing > 1) {
		ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.30f, 1.0f), "%d live chrs share this row", sharing);
	} else {
		ImGui::TextDisabled("only chr on this row");
	}

	s32 jointcount = imguiPropJointCount(chr);

	ImGui::Text("skeleton: %d joints", jointcount);

	// The head row's own height stacks on the body's to make the crown, which is
	// the number a person recognises as a height -- the body row alone is eye
	// level. Vanilla uses 13 for every human head and 27 for every Maian one.
	s32 propheadnum = (s32)chr->headnum;
	s32 headadd = (propheadnum >= 0 && propheadnum < g_NumHeadsAndBodies)
		? (s32)g_HeadsAndBodies[propheadnum].height
		: 13;

	// --- height ----------------------------------------------------------
	ImGui::SeparatorText("Height");

	ImGui::Checkbox("link model scale to height", &g_ImGuiPropLinkScale);

	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Height moves the camera and the collision volume; model scale\n"
				"moves what is drawn. They are independent fields, and setting\n"
				"one alone is how a character ends up with her eyes in one\n"
				"place and her body drawn at another size.\n\n"
				"Linked, either one drives the other off the shipped row, so\n"
				"the body you see and the body the game collides with stay the\n"
				"same person.");
	}

	if (!bodyok) {
		ImGui::TextDisabled("body row out of range");
	} else {
		f32 h = g_ImGuiPropHeight;
		s32 basecrown = g_ImGuiPropBaseHeight + headadd;
		s32 cap = (s32)g_HeadsAndBodies[BODY_MRBLONDE].height + (s32)g_HeadsAndBodies[HEAD_MRBLONDE].height;
		s32 crown;
		bool changed = false;

		if (!isplayer) {
			// An AI's camera does not exist and its collision volume comes from
			// a flat chr->height, so the body row's height is inert for one.
			// The controls still earn their place: model scale is the only
			// lever an AI has on how big it looks, and these drive it.
			ImGui::TextDisabled("AI ignore the body row, so this drives model scale only.");
			ImGui::TextDisabled("Latch yourself to move a camera and a collision volume.");
		}

		// Three ways in to one field. The slider is what the engine stores, and
		// the other two are what a person thinks in -- centimetres because a
		// unit is one, feet and inches because that is how the heights arrive.
		// All of them write g_ImGuiPropHeight, and all of them are read back
		// from it every frame, so they cannot drift apart.
		if (ImGui::DragFloat("eye (units)", &h, 0.25f, 40.0f, 255.0f, "%.0f")) {
			g_ImGuiPropHeight = h;
			changed = true;
		}

		{
			// The body row is EYE LEVEL. The head row's own height comes off
			// the top before a stature is stored, and goes back on before one
			// is shown; forgetting it makes everybody a head too tall.
			f32 cm = g_ImGuiPropHeight + (f32)headadd;
			f32 totalinches = cm / 2.54f;
			s32 feet = (s32)(totalinches / 12.0f);
			s32 inches = (s32)(totalinches - (f32)feet * 12.0f + 0.5f);
			bool fromfi = false;

			if (inches >= 12) {
				feet += 1;
				inches = 0;
			}

			if (ImGui::DragFloat("stands (cm)", &cm, 0.25f, 60.0f, 280.0f, "%.0f")) {
				g_ImGuiPropHeight = cm - (f32)headadd;
				changed = true;
			}

			ImGui::PushItemWidth(ImGui::GetFontSize() * 3.5f);

			if (ImGui::DragInt("##propfeet", &feet, 0.03f, 2, 9, "%d'")) {
				fromfi = true;
			}

			ImGui::SameLine(0.0f, 4.0f);

			if (ImGui::DragInt("stands", &inches, 0.08f, 0, 11, "%d\"")) {
				fromfi = true;
			}

			ImGui::PopItemWidth();

			if (fromfi) {
				g_ImGuiPropHeight = (f32)(feet * 12 + inches) * 2.54f - (f32)headadd;
				changed = true;
			}
		}

		if (changed) {
			if (g_ImGuiPropHeight < 40.0f) {
				g_ImGuiPropHeight = 40.0f;
			}

			if (g_ImGuiPropHeight > 255.0f) {
				g_ImGuiPropHeight = 255.0f;
			}

			// Off the SHIPPED row rather than off the last value, so dragging
			// back and forth lands exactly where it started instead of walking
			// away on accumulated rounding.
			//
			// Forced for an AI: unlinked, these controls would move a field
			// nothing reads and appear to do nothing at all.
			if ((g_ImGuiPropLinkScale || !isplayer) && basecrown > 0) {
				g_ImGuiPropScale = g_ImGuiPropBaseScale
					* ((g_ImGuiPropHeight + (f32)headadd) / (f32)basecrown);
			}
		}

		crown = (s32)(g_ImGuiPropHeight + 0.5f) + headadd;

		ImGui::Text("shipped %d  ->  %d   %+d",
				g_ImGuiPropBaseHeight,
				(s32)(g_ImGuiPropHeight + 0.5f),
				(s32)(g_ImGuiPropHeight + 0.5f) - g_ImGuiPropBaseHeight);

		// The cap is a clamp on the PLAYER's vv_headheight. An AI never goes
		// through playerSetHeight, so saying it clamps would be a lie.
		if (isplayer && crown > cap) {
			ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f),
					"crown %d clamps to %d (collision top)", crown, cap);
		} else if (isplayer) {
			ImGui::TextDisabled("crown %d, cap %d", crown, cap);
		} else {
			ImGui::TextDisabled("crown %d. The cap of %d is a player clamp.", crown, cap);
		}

		{
			char eyeus[24];
			char crownus[24];
			char baseus[24];

			imguiOverlayFormatUsHeight(g_ImGuiPropHeight, eyeus, sizeof(eyeus));
			imguiOverlayFormatUsHeight((f32)crown, crownus, sizeof(crownus));
			imguiOverlayFormatUsHeight((f32)(g_ImGuiPropBaseHeight + headadd), baseus, sizeof(baseus));

			ImGui::Text("stands %d cm / %s   (eye %d cm / %s)",
					crown, crownus, (s32)(g_ImGuiPropHeight + 0.5f), eyeus);
			ImGui::TextDisabled("shipped %d cm / %s. 1 unit is about 1 cm.",
					g_ImGuiPropBaseHeight + headadd, baseus);
		}

		// What her shape does to all of the above. The fields are the body
		// row; a shape's leg and spine lengths stand her taller or shorter
		// than it, and the fit brings her back under the cap.
		{
			f32 stature = bodyShapeChrStature(chr);
			f32 fit = bodyShapeFit(g_ImGuiPropHeight, stature, (s32)chr->bodynum, propheadnum);

			if (stature != 0.0f || fit != 1.0f) {
				f32 seye = (g_ImGuiPropHeight + stature) * fit;
				s32 scrown = (s32)(seye + 0.5f) + headadd;

				// the head is not fitted with the body, and a player's crown
				// is clamped where the fit leaves it a unit over
				if (isplayer && fit != 1.0f && scrown > cap) {
					scrown = cap;
				}
				char seyeus[24];
				char scrownus[24];

				imguiOverlayFormatUsHeight(seye, seyeus, sizeof(seyeus));
				imguiOverlayFormatUsHeight((f32)scrown, scrownus, sizeof(scrownus));

				ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.60f, 1.0f),
						"in her shape: stands %d cm / %s   (eye %d cm / %s)",
						scrown, scrownus, (s32)(seye + 0.5f), seyeus);

				if (fit != 1.0f) {
					// the eyes follow her row; the body is fitted by her rig
					ImGui::TextDisabled("legs and spine %+.1f, then drawn at %.3f to stand there.",
							stature, bodyShapeChrFit(chr));
				} else {
					ImGui::TextDisabled("legs and spine %+.1f on the row's %d.",
							stature, (s32)(g_ImGuiPropHeight + 0.5f) + headadd);
				}
			}
		}

		if (isplayer) {
			ImGui::TextDisabled("also changes movement speed, weapon sway and crouch depth.");
		}
	}

	// --- lore scale ------------------------------------------------------
	//
	// Two spaces, one ratio. Concept art is drawn to whatever scale the drawing
	// wanted; the engine has a hard ceiling at the tallest body plus the tallest
	// head. Nothing reconciles them automatically, and doing it by hand once per
	// character is how a roster ends up inconsistent. Set the ratio once from a
	// character whose height in both spaces is known, and every other reading
	// here follows.
	ImGui::SeparatorText("Lore scale");

	if (bodyok) {
		s32 refcap2 = (s32)g_HeadsAndBodies[BODY_MRBLONDE].height + (s32)g_HeadsAndBodies[HEAD_MRBLONDE].height;
		f32 crowncm = g_ImGuiPropHeight + (f32)headadd;
		f32 lorecm = g_ImGuiPropLoreScale > 0.0001f ? crowncm / g_ImGuiPropLoreScale : crowncm;
		f32 capcm = g_ImGuiPropLoreScale > 0.0001f ? (f32)refcap2 / g_ImGuiPropLoreScale : (f32)refcap2;
		char loreus[24];
		char capus[24];
		f32 ratio = g_ImGuiPropLoreScale;

		imguiOverlayFormatUsHeight(lorecm, loreus, sizeof(loreus));
		imguiOverlayFormatUsHeight(capcm, capus, sizeof(capus));

		ImGui::Text("lore %s / %d cm", loreus, (s32)(lorecm + 0.5f));

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("What this character stands in chart space, at the ratio below.");
		}

		ImGui::TextDisabled("the cap of %d is lore %s -- nothing above that fits.",
				refcap2, capus);

		if (ImGui::DragFloat("chart shrink", &ratio, 0.0005f, 0.2f, 3.0f, "%.4f")) {
			if (ratio > 0.0001f) {
				g_ImGuiPropLoreScale = ratio;
			}
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("How much the whole chart shrinks to fit the engine: engine\n"
					"centimetres per chart centimetre. Below 1 means the chart is\n"
					"drawn bigger than the game can hold, which it usually is.\n\n"
					"Set it ONCE, from whoever is tallest in the chart: pick the\n"
					"value that puts them on the cap above. Everyone else then\n"
					"reads off the same ruler.");
		}

		// A lore height behaves like the stature fields above: type what the
		// character is in the chart and she becomes that, through the ratio.
		// This is the daily operation. The ratio itself is set once.
		{
			f32 lorecmedit = lorecm;
			f32 loretotalinches = lorecmedit / 2.54f;
			s32 lorefeet = (s32)(loretotalinches / 12.0f);
			s32 loreinches = (s32)(loretotalinches - (f32)lorefeet * 12.0f + 0.5f);
			bool lorechanged = false;

			if (loreinches >= 12) {
				lorefeet += 1;
				loreinches = 0;
			}

			if (ImGui::DragFloat("lore (cm)", &lorecmedit, 0.25f, 60.0f, 280.0f, "%.0f")) {
				lorechanged = true;
			}

			ImGui::PushItemWidth(ImGui::GetFontSize() * 3.5f);

			if (ImGui::DragInt("##lorefeet", &lorefeet, 0.03f, 2, 9, "%d'")) {
				lorecmedit = (f32)(lorefeet * 12 + loreinches) * 2.54f;
				lorechanged = true;
			}

			ImGui::SameLine(0.0f, 4.0f);

			if (ImGui::DragInt("lore", &loreinches, 0.08f, 0, 11, "%d\"")) {
				lorecmedit = (f32)(lorefeet * 12 + loreinches) * 2.54f;
				lorechanged = true;
			}

			ImGui::PopItemWidth();

			if (lorechanged) {
				f32 wanted = lorecmedit * g_ImGuiPropLoreScale - (f32)headadd;

				if (wanted < 40.0f) {
					wanted = 40.0f;
				}

				if (wanted > 255.0f) {
					wanted = 255.0f;
				}

				g_ImGuiPropHeight = wanted;

				if (g_ImGuiPropLinkScale || !isplayer) {
					s32 bc = g_ImGuiPropBaseHeight + headadd;

					if (bc > 0) {
						g_ImGuiPropScale = g_ImGuiPropBaseScale
							* ((g_ImGuiPropHeight + (f32)headadd) / (f32)bc);
					}
				}
			}
		}

		if (ImGui::Button("chart is engine scale (1.0)")) {
			g_ImGuiPropLoreScale = 1.0f;
		}
	} else {
		ImGui::TextDisabled("body row out of range");
	}

	// --- scale reference -------------------------------------------------
	//
	// Indexed by LORE height, because that is the number she arrives with. The
	// first version of this table was indexed by in-game stature, which meant
	// reading it backwards: find the answer, then check it was the question.
	//
	// Built from the LATCHED character's own head row rather than from a
	// constant, so the body row column is the number to type for THIS
	// character -- a Maian head adds 27 where a human one adds 13, and a fixed
	// table would be wrong by half a foot on half the roster.
	if (ImGui::CollapsingHeader("Scale reference")) {
		s32 refcap = (s32)g_HeadsAndBodies[BODY_MRBLONDE].height + (s32)g_HeadsAndBodies[HEAD_MRBLONDE].height;
		s32 nowcrown = bodyok ? (s32)(g_ImGuiPropHeight + 0.5f) + headadd : -1;
		f32 shrink = g_ImGuiPropLoreScale > 0.0001f ? g_ImGuiPropLoreScale : 1.0f;
		s32 loreinches;

		ImGui::TextDisabled("Left is what she is in the chart. Right is what to type.");

		if (ImGui::BeginTable("pd stature reference", 3, ImGuiTableFlags_SizingFixedFit
				| ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders)) {
			ImGui::TableSetupColumn("in the chart");
			ImGui::TableSetupColumn("in the game");
			ImGui::TableSetupColumn("body row");
			ImGui::TableHeadersRow();

			for (loreinches = 58; loreinches <= 80; loreinches += 2) {
				f32 lorecmrow = (f32)loreinches * 2.54f;
				s32 crownunits = (s32)(lorecmrow * shrink + 0.5f);
				s32 bodyunits = crownunits - headadd;
				bool over = crownunits > refcap;
				bool here = nowcrown >= 0 && nowcrown >= crownunits - 1 && nowcrown <= crownunits + 1;
				char ingame[24];

				imguiOverlayFormatUsHeight((f32)crownunits, ingame, sizeof(ingame));

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);

				if (here) {
					ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.55f, 1.0f), "%d\'%d\"",
							loreinches / 12, loreinches % 12);
				} else if (over) {
					ImGui::TextDisabled("%d\'%d\"", loreinches / 12, loreinches % 12);
				} else {
					ImGui::Text("%d\'%d\"", loreinches / 12, loreinches % 12);
				}

				ImGui::TableSetColumnIndex(1);

				if (over) {
					ImGui::TextDisabled("%s", ingame);
				} else {
					ImGui::Text("%s", ingame);
				}

				ImGui::TableSetColumnIndex(2);

				if (over) {
					ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "%d too tall", bodyunits);
				} else {
					imguiOverlayTextMono("%d", bodyunits);
				}
			}

			ImGui::EndTable();
		}

		ImGui::TextDisabled("Green is where she is now. Red will not fit: the game stops");
		ImGui::TextDisabled("growing anyone past %d units, or %d\'%d\", and draws the rest",
				refcap, (s32)(refcap / 2.54f) / 12, (s32)(refcap / 2.54f) % 12);
		ImGui::TextDisabled("of the body somewhere the camera is not.");
	}

	// --- model scale -----------------------------------------------------
	ImGui::SeparatorText("Model scale");

	if (!bodyok) {
		ImGui::TextDisabled("body row out of range");
	} else {
		f32 s = g_ImGuiPropScale;

		if (ImGui::DragFloat("scale", &s, 0.0005f, 0.05f, 4.0f, "%.5f")) {
			g_ImGuiPropScale = s;

			// The same relation as the height section uses, run backwards, so
			// the link reads the same whichever end of it is dragged. Only the
			// player has a height field worth moving -- an AI ignores the body
			// row and carries a flat chr->height instead.
			if (g_ImGuiPropLinkScale && isplayer && g_ImGuiPropBaseScale != 0.0f) {
				f32 basecrown = (f32)(g_ImGuiPropBaseHeight + headadd);
				f32 wanted = basecrown * (g_ImGuiPropScale / g_ImGuiPropBaseScale)
					- (f32)headadd;

				if (wanted < 40.0f) {
					wanted = 40.0f;
				}

				if (wanted > 255.0f) {
					wanted = 255.0f;
				}

				g_ImGuiPropHeight = wanted;
			}
		}

		f32 ratio = g_ImGuiPropBaseScale != 0.0f ? g_ImGuiPropScale / g_ImGuiPropBaseScale : 1.0f;
		f32 drawn = (f32)(g_ImGuiPropBaseHeight + headadd) * ratio;
		char drawnus[24];

		ImGui::Text("shipped %.5f  ->  %.5f   x%.4f",
				g_ImGuiPropBaseScale, g_ImGuiPropScale, ratio);

		imguiOverlayFormatUsHeight(drawn, drawnus, sizeof(drawnus));

		// The height field is what the camera and the collision volume believe;
		// this is what the eye is shown. They are independent fields and moving
		// one without the other is the classic way to end up with a character
		// whose eyes are in one place and whose body is drawn at another size.
		ImGui::Text("drawn body reads as %s", drawnus);

		if (isplayer) {
			f32 crownf = (f32)((s32)(g_ImGuiPropHeight + 0.5f) + headadd);

			if (fabsf(drawn - crownf) > 3.0f) {
				ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.35f, 1.0f),
						"body and camera disagree by %.0f cm", fabsf(drawn - crownf));
			}
		}
	}

	// --- groups ----------------------------------------------------------
	//
	// The body by name, left and right together. Length runs along the bone,
	// width across the body, depth front to back -- bodyshape.c works out
	// which of a joint's own axes each of those is, so a row means the same
	// thing on a limb as on the spine. Writes the same overrides as the two
	// tables below.
	ImGui::SeparatorText("Groups");

	{
		bool isolate = g_BodyShapeIsolate != 0;

		if (ImGui::Checkbox("isolate", &isolate)) {
			g_BodyShapeIsolate = isolate ? 1 : 0;
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("On: a group scales its own piece of the body and moves what\n"
					"hangs off it without resizing it. Off: the scale runs down the\n"
					"limb, so a wider torso is also a wider head and wider arms.");
		}

		if (ImGui::BeginTable("fojoproportiongroups", 5,
				ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
			ImGui::TableSetupColumn("group");
			ImGui::TableSetupColumn("joints");
			ImGui::TableSetupColumn("length");
			ImGui::TableSetupColumn("width");
			ImGui::TableSetupColumn("depth");
			ImGui::TableHeadersRow();

			for (s32 g = 0; g < kFojoBodyGroupCount; g++) {
				s32 left = -1;
				s32 right = -1;
				f32 v[3] = { 1.0f, 1.0f, 1.0f };

				if (bodyShapeGroupJoints(g, &left, &right) <= 0
						|| !bodyShapeGroupGet(g, &v[0], &v[1], &v[2])) {
					continue;
				}

				ImGui::TableNextRow();
				ImGui::PushID(2000 + g);

				ImGui::TableNextColumn();
				ImGui::Text("%s", bodyShapeGroupName(g));

				ImGui::TableNextColumn();

				if (left >= 0 && right >= 0) {
					imguiOverlayTextMonoDisabled("%d / %d", left, right);
				} else {
					imguiOverlayTextMonoDisabled("%d", left >= 0 ? left : right);
				}

				bool edited = false;

				for (s32 axis = 0; axis < 3; axis++) {
					ImGui::TableNextColumn();
					ImGui::PushID(axis);
					ImGui::SetNextItemWidth(72.0f);

					if (g_ImGuiPropTypeValues) {
						edited |= ImGui::InputFloat("##gv", &v[axis], 0.0f, 0.0f, "%.3f");
					} else {
						edited |= ImGui::DragFloat("##gv", &v[axis], 0.002f, 0.05f, 4.0f, "%.3f");
					}

					if (v[axis] < 0.05f) {
						v[axis] = 0.05f;
					}

					if (v[axis] > 4.0f) {
						v[axis] = 4.0f;
					}

					ImGui::PopID();
				}

				if (edited) {
					bodyShapeGroupSet(g, v[0], v[1], v[2]);
				}

				ImGui::PopID();
			}

			ImGui::EndTable();
		}
	}

	// --- rules -----------------------------------------------------------
	//
	// The groups table above is a trial on this one chr. These make it true
	// of something: her body on everyone, her on every body, or her in this
	// body. The override is multiplied into that rule and cleared, so the
	// drags go back to 1 and she looks the same. A body rule and an operative
	// rule multiply; an outfit rule stands in for her general one.
	{
		const char *bodyname = bodyShapeName((s32)chr->bodynum);
		const char *headname = chr->headnum >= 0 ? bodyShapeName((s32)chr->headnum) : NULL;
		f32 shape[9][3];
		bool ruled = false;

		bodyShapeResolve((s32)chr->bodynum, (s32)chr->headnum, shape);

		for (s32 g = 0; g < kFojoBodyGroupCount && !ruled; g++) {
			ruled = shape[g][0] != 1.0f || shape[g][1] != 1.0f || shape[g][2] != 1.0f;
		}

		ImGui::Text("%s  /  %s", bodyname ? bodyname : "(body has no name)",
				headname ? headname : "(no head name)");

		if (ruled) {
			ImGui::TextDisabled("rules already shape this pair; the table above is on top of them");
		}

		ImGui::BeginDisabled(bodyname == NULL);

		if (ImGui::Button("apply to this body")) {
			bodyShapeBake(0);
		}

		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("Everyone who wears this body.");
		}

		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(headname == NULL);

		if (ImGui::Button("apply to her")) {
			bodyShapeBake(1);
		}

		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("This head, on whatever body it is put on.");
		}

		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(headname == NULL || bodyname == NULL);

		if (ImGui::Button("apply to her in this body")) {
			bodyShapeBake(2);
		}

		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("This head on this body only. Stands in for her general rule here.");
		}

		ImGui::EndDisabled();

		if (ImGui::Button("copy as modconfig")) {
			char buf[2048];

			if (bodyShapeChrWrite(chr, buf, sizeof(buf)) > 0) {
				ImGui::SetClipboardText(buf);
			}
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("The BodyShape blocks in force on her, as text. Apply first:\n"
					"what is still only in the table above is not in a rule yet.");
		}
	}

	// --- parts -----------------------------------------------------------
	//
	// The joints table addresses a body by matrix index, which is honest and
	// unreadable. This one addresses it by the names the engine already uses
	// for the pieces of a body when it decides where a shot landed, and both
	// write the same overrides -- a part IS a joint, seen from the other end.
	ImGui::SeparatorText("Parts");

	{
		struct imguiPropPartRow parts[48];
		s32 partcount = imguiPropCollectParts(chr, parts, 48);

		if (partcount <= 0) {
			ImGui::TextDisabled("no named parts on this model");
		} else if (ImGui::BeginTable("fojoproportionparts", 8,
				ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
				ImVec2(0.0f, 240.0f))) {
			ImGui::TableSetupColumn("part");
			ImGui::TableSetupColumn("joint");
			ImGui::TableSetupColumn("box y");
			ImGui::TableSetupColumn("box x");
			ImGui::TableSetupColumn("mark");
			ImGui::TableSetupColumn("x");
			ImGui::TableSetupColumn("y");
			ImGui::TableSetupColumn("z");
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();

			for (s32 p = 0; p < partcount; p++) {
				s32 joint = parts[p].joint;
				const char *name = imguiPropHitPartName(parts[p].hitpart);
				s32 mirror = imguiPropJointMirror(chr, joint);

				ImGui::TableNextRow();
				ImGui::PushID(1000 + p);

				ImGui::TableNextColumn();

				if (name) {
					ImGui::Text("%s", name);
				} else {
					// An unnamed hitpart is still worth listing -- it is a real
					// piece of the body, just one vanilla never had to name.
					ImGui::TextDisabled("part %d", parts[p].hitpart);
				}

				// A joint claimed by more than one part is the thing to look at
				// first when a row moves the wrong limb.
				bool shared = false;

				for (s32 q = 0; q < partcount; q++) {
					if (q != p && parts[q].joint == joint) {
						shared = true;
						break;
					}
				}

				// Editable, because the model's own tree has proved an
				// unreliable narrator about which joint a part rides on. Mark a
				// joint, watch where the dot lands, type the number that is
				// actually right. Calibration beats inference when the
				// inference keeps being wrong.
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(52.0f);

				{
					s32 jedit = joint;
					s32 hp = parts[p].hitpart;

					if (shared) {
						ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.75f, 0.35f, 1.0f));
					}

					if (ImGui::InputInt("##pj", &jedit, 0, 0)) {
						if (jedit >= 0 && jedit < kFojoMaxJointOverrides
								&& hp >= 0 && hp < kFojoMaxHitPart) {
							g_ImGuiPropPartJoint[hp] = (s16)jedit;
						}
					}

					if (shared) {
						ImGui::PopStyleColor();
					}
				}

				ImGui::TableNextColumn();
				imguiOverlayTextMonoDisabled("%.0f..%.0f", parts[p].ymin, parts[p].ymax);

				ImGui::TableNextColumn();
				imguiOverlayTextMonoDisabled("%.0f..%.0f", parts[p].xmin, parts[p].xmax);

				ImGui::TableNextColumn();

				{
					bool partmarked = g_ImGuiPropMarkJoint == joint;

					if (ImGui::RadioButton("##pmark", partmarked)) {
						g_ImGuiPropMarkJoint = partmarked ? -1 : joint;
					}
				}

				for (s32 axis = 0; axis < 3; axis++) {
					ImGui::TableNextColumn();
					ImGui::PushID(axis);
					ImGui::SetNextItemWidth(72.0f);

					f32 v = g_JointScaleOverride[joint][axis];
					bool edited;

					if (g_ImGuiPropTypeValues) {
						edited = ImGui::InputFloat("##pv", &v, 0.0f, 0.0f, "%.3f");
					} else {
						edited = ImGui::DragFloat("##pv", &v, 0.002f, 0.05f, 4.0f, "%.3f");
					}

					if (edited) {
						if (v < 0.05f) {
							v = 0.05f;
						}

						if (v > 4.0f) {
							v = 4.0f;
						}

						g_JointScaleOverride[joint][axis] = v;

						if (g_ImGuiPropMirror && mirror != joint
								&& mirror >= 0 && mirror < kFojoMaxJointOverrides) {
							g_JointScaleOverride[mirror][axis] = v;
						}
					}

					ImGui::PopID();
				}

				ImGui::PopID();
			}

			ImGui::EndTable();
		}

		if (partcount > 0) {
			if (ImGui::Button("copy mapping")) {
				char buf[1600];
				s32 off = 0;

				off += snprintf(buf + off, sizeof(buf) - off, "# part = joint (box y, box x)\n");

				for (s32 p = 0; p < partcount && off < (s32)sizeof(buf) - 96; p++) {
					const char *nm = imguiPropHitPartName(parts[p].hitpart);

					off += snprintf(buf + off, sizeof(buf) - off,
							"%-12s = %2d   (%.0f..%.0f, %.0f..%.0f)\n",
							nm ? nm : "?", parts[p].joint,
							parts[p].ymin, parts[p].ymax, parts[p].xmin, parts[p].xmax);
				}

				ImGui::SetClipboardText(buf);
			}

			ImGui::SameLine();

			if (ImGui::Button("forget corrections")) {
				for (s32 i = 0; i < kFojoMaxHitPart; i++) {
					g_ImGuiPropPartJoint[i] = -1;
				}
			}
		}

		ImGui::TextDisabled("The joint column is EDITABLE. Where the model's tree gets a part");
		ImGui::TextDisabled("wrong, mark a joint, watch the dot, and type the right number in.");
		ImGui::TextDisabled("Amber means two parts claim one joint. Corrections last until relatch.");
	}

	// --- joints ----------------------------------------------------------
	ImGui::SeparatorText("Joints");
	ImGui::Checkbox("mirror", &g_ImGuiPropMirror);
	ImGui::SameLine();
	ImGui::Checkbox("draw marker", &g_ImGuiPropDrawBox);
	ImGui::SameLine();
	ImGui::Checkbox("type values", &g_ImGuiPropTypeValues);

	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Swaps the drags for fields you type into, here and in Parts.\n"
				"A drag is for finding a number; a field is for repeating one\n"
				"you already found, which is what baking a row needs.");
	}

	if (jointcount <= 0) {
		ImGui::TextDisabled("no skeleton");
	} else if (ImGui::BeginTable("fojoproportionjoints", 7,
			ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
			ImVec2(0.0f, 260.0f))) {
		ImGui::TableSetupColumn("#");
		ImGui::TableSetupColumn("what");
		ImGui::TableSetupColumn("mir");
		ImGui::TableSetupColumn("x");
		ImGui::TableSetupColumn("y");
		ImGui::TableSetupColumn("z");
		ImGui::TableSetupColumn("mark");
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableHeadersRow();

		for (s32 j = 0; j < jointcount; j++) {
			s32 mirror = imguiPropJointMirror(chr, j);

			ImGui::TableNextRow();
			ImGui::PushID(j);

			ImGui::TableNextColumn();
			imguiOverlayTextMono("%d", j);

			// A matrix with no name is an elbow or knee blend, or past the
			// end of the model: it follows its neighbours and has no hook.
			ImGui::TableNextColumn();

			{
				const char *what = bodyShapeJointLabel(j);

				if (what) {
					ImGui::Text("%s", what);
				} else {
					ImGui::TextDisabled("--");
				}
			}

			ImGui::TableNextColumn();

			if (mirror == j) {
				ImGui::TextDisabled("--");
			} else {
				imguiOverlayTextMono("%d", mirror);
			}

			for (s32 axis = 0; axis < 3; axis++) {
				ImGui::TableNextColumn();
				ImGui::PushID(axis);
				ImGui::SetNextItemWidth(72.0f);

				f32 v = g_JointScaleOverride[j][axis];
				bool edited;

				if (g_ImGuiPropTypeValues) {
					edited = ImGui::InputFloat("##v", &v, 0.0f, 0.0f, "%.3f");
				} else {
					edited = ImGui::DragFloat("##v", &v, 0.002f, 0.05f, 4.0f, "%.3f");
				}

				if (edited) {
					if (v < 0.05f) {
						v = 0.05f;
					}

					if (v > 4.0f) {
						v = 4.0f;
					}

					g_JointScaleOverride[j][axis] = v;

					if (g_ImGuiPropMirror && mirror != j
							&& mirror >= 0 && mirror < kFojoMaxJointOverrides) {
						g_JointScaleOverride[mirror][axis] = v;
					}
				}

				ImGui::PopID();
			}

			ImGui::TableNextColumn();

			bool marked = g_ImGuiPropMarkJoint == j;

			if (ImGui::RadioButton("##mark", marked)) {
				g_ImGuiPropMarkJoint = marked ? -1 : j;
			}

			ImGui::PopID();
		}

		ImGui::EndTable();
	}

	if (ImGui::Button("Reset joints")) {
		for (s32 i = 0; i < kFojoMaxJointOverrides; i++) {
			g_JointScaleOverride[i][0] = 1.0f;
			g_JointScaleOverride[i][1] = 1.0f;
			g_JointScaleOverride[i][2] = 1.0f;
		}
	}

	ImGui::SameLine();

	if (ImGui::Button("Reset all")) {
		imguiPropLatch(chr);
	}

	imguiPropApplyLive(chr);
}

static const char *imguiOverlayTrackTypeName(s32 tracktype)
{
	switch (tracktype) {
	case 0:  return "none";
	case 1:  return "primary";
	case 2:  return "nrg";
	case 3:  return "menu";
	case 4:  return "death";
	case 5:  return "ambient";
	default: return "?";
	}
}

static void imguiOverlayDrawAudioPanel(void)
{
	static int fxbus = 0;
	static int fxsection = 0;
	static int fxparam = 2;
	static int fxvalue = 0;
	static int chanrate = 255;
	static int sfxvol = -1;
	static int voicecap[4] = { 0, 0, 0, 0 };
	static bool fxsent = false;
	static bool fxok = false;

	static const char *fxparamnames[8] = {
		"input (ms)", "output (ms)", "fbcoef", "ffcoef",
		"gain", "chorusrate", "chorusdepth (dead)", "lpfilt",
	};

	if (ImGui::CollapsingHeader("Master", ImGuiTreeNodeFlags_DefaultOpen)) {
		bool muted = g_SndDisabled;

		if (ImGui::Checkbox("Mute everything", &muted)) {
			g_SndDisabled = muted;
		}

		ImGui::SameLine();
		ImGui::TextDisabled("g_SndDisabled");

		int musicvol = (int)musicGetVolume();

		if (ImGui::SliderInt("Music", &musicvol, 0, 0x5000)) {
			musicSetVolume((u16)musicvol);
		}

		if (sfxvol < 0) {
			sfxvol = (int)snddebugGetSfxVolume();
		}

		if (ImGui::SliderInt("SFX", &sfxvol, 0, 0x5000)) {
			sndSetSfxVolume((u16)sfxvol);
		}

		int divisor = (int)g_MusicMenuVolumeDivisor;

		if (ImGui::SliderInt("Menu music divisor", &divisor, 1, 32)) {
			g_MusicMenuVolumeDivisor = (s32)divisor;
		}

		ImGui::SameLine();
		ImGui::TextDisabled("-> %d", (int)musicGetMenuVolume());

		s32 numfree = 0;
		s32 numalloced = 0;
		s32 total = snddebugCountSfxVoices(&numfree, &numalloced);
		ImGui::Text("sfx voices: %d alloced, %d free, %d total",
				(int)numalloced, (int)numfree, (int)total);
	}

	if (ImGui::CollapsingHeader("Pools")) {
		struct snddebugpools pools;
		snddebugGetPools(&pools);

		ImGui::TextWrapped("What the pools came up as at boot. The sizes are "
				"config knobs (Audio.*) but sndInit reads them once, so editing "
				"one and not restarting shows up as these not matching what you "
				"set.");

		const float frac = pools.heaptotal > 0
			? (float)pools.heapused / (float)pools.heaptotal
			: 0.0f;
		char overlay[64];
		snprintf(overlay, sizeof(overlay), "%d / %d KB",
				(int)(pools.heapused / 1024), (int)(pools.heaptotal / 1024));
		ImGui::ProgressBar(frac, ImVec2(-FLT_MIN, 0), overlay);
		ImGui::SameLine();
		ImGui::Text("sound heap");

		if (frac >= 1.0f) {
			ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.3f, 1.0f),
					"heap is full -- alHeapAlloc does not fail, it hands back "
					"memory it does not own. Raise Audio.HeapSize.");
		}

		ImGui::Text("voices: %d physical, %d virtual",
				(int)pools.pvoices, (int)pools.vvoices);
		ImGui::TextDisabled("virtual over physical means the synth demotes by "
				"priority rather than hard-cutting");
		ImGui::Text("seq buffer: %d bytes each, x%d slots",
				(int)pools.seqbuffer, (int)snddebugNumSlots());
		ImGui::Text("acmd list: %d commands", (int)pools.acmdlen);
	}

	// Open by default: this is the thing that is meant to be played with, and a
	// collapsed header between two expanded ones is easy to scroll straight past.
	if (ImGui::CollapsingHeader("Cue", ImGuiTreeNodeFlags_DefaultOpen)) {
		struct sndcuestate cue;
		sndcueGetState(&cue);

		ImGui::TextWrapped("A sound comes in, a channel-mask change goes out -- "
				"but not until the music reaches a position where the change "
				"will not sound like a mistake. Everything here is a guess "
				"until you have heard it in a firefight.");

		bool enabled = g_SndCueEnabled != 0;
		if (ImGui::Checkbox("enabled", &enabled)) {
			g_SndCueEnabled = enabled ? 1 : 0;
		}
		ImGui::SameLine();
		ImGui::TextDisabled("checked first in sndStart");

		const char *quant[] = { "now", "next beat", "next bar" };
		int q = (int)g_SndCueQuantise;
		if (ImGui::Combo("quantise", &q, quant, 3)) {
			g_SndCueQuantise = q;
		}

		if (g_SndCueQuantise == 0) {
			ImGui::TextDisabled("the control condition -- without hearing this "
					"you cannot tell the waiting is doing anything");
		} else if (g_SndCueQuantise == 2) {
			int bpb = (int)g_SndCueBeatsPerBar;
			if (ImGui::SliderInt("beats/bar", &bpb, 1, 16)) {
				g_SndCueBeatsPerBar = bpb;
			}
			ImGui::TextDisabled("a guess. if it is wrong the jumps land off the "
					"beat, which sounds like a broken mechanism rather than a "
					"wrong number -- next beat needs no meter at all");
		}

		int slot = (int)g_SndCueSlot;
		if (ImGui::SliderInt("slot", &slot, 0, 2)) {
			g_SndCueSlot = slot;
		}

		int trig = (int)g_SndCueTriggerSfx;
		if (ImGui::InputInt("trigger sfx", &trig)) {
			g_SndCueTriggerSfx = trig < -1 ? -1 : trig;
		}
		ImGui::SameLine();
		ImGui::TextDisabled("-1 = any");
		ImGui::Text("last sound seen: %d", (int)cue.lastsfx);

		int full = (int)g_SndCueMaskFull;
		int duck = (int)g_SndCueMaskDucked;
		if (ImGui::InputInt("mask full", &full, 1, 16,
				ImGuiInputTextFlags_CharsHexadecimal)) {
			g_SndCueMaskFull = full & 0xffff;
		}
		if (ImGui::InputInt("mask ducked", &duck, 1, 16,
				ImGuiInputTextFlags_CharsHexadecimal)) {
			g_SndCueMaskDucked = duck & 0xffff;
		}

		int hold = (int)g_SndCueHoldTicks;
		if (ImGui::InputInt("hold ticks", &hold)) {
			g_SndCueHoldTicks = hold < 0 ? 0 : hold;
		}
		ImGui::SameLine();
		ImGui::TextDisabled("0 = stay ducked");

		if (ImGui::Button("Fire now")) {
			sndcueTrigger();
		}
		ImGui::SameLine();
		ImGui::TextDisabled("test it without a gun");

		ImGui::Separator();
		ImGui::Text("tick %d  ppq %d  mask %04x",
				(int)cue.nowtick, (int)cue.tickspq, (unsigned)cue.mask);

		if (cue.tickspq <= 0) {
			ImGui::TextDisabled("no sequence on this slot, so no grid to land on "
					"-- cues fire immediately");
		}

		if (cue.pending) {
			ImGui::Text("pending: mask %04x at tick %d (in %d)",
					(unsigned)cue.arg, (int)cue.attick,
					(int)(cue.attick - cue.nowtick));
		} else {
			ImGui::TextDisabled("nothing pending");
		}

		ImGui::Text("state: %s", cue.ducked ? "ducked" : "full");
		if (cue.ducked && g_SndCueHoldTicks > 0) {
			ImGui::SameLine();
			ImGui::TextDisabled("(%d ticks left)", (int)cue.holdleft);
		}
	}

	if (ImGui::CollapsingHeader("Music tracks", ImGuiTreeNodeFlags_DefaultOpen)) {
		int numslots = (int)snddebugNumSlots();

		for (int slot = 0; slot < numslots; slot++) {
			s32 tracktype = 0;
			s32 tracknum = 0;
			s32 volume = 0;
			s32 state = 0;

			ImGui::PushID(slot);

			if (!snddebugGetSlot((s32)slot, &tracktype, &tracknum, &volume, &state)) {
				ImGui::TextDisabled("slot %d - empty", slot);
				ImGui::PopID();
				continue;
			}

			ImGui::Separator();
			ImGui::Text("slot %d - %s, track %d, vol %d, state %d",
					slot, imguiOverlayTrackTypeName(tracktype),
					(int)tracknum, (int)volume, (int)state);

			// uspt is microseconds per tick, so speed is its reciprocal. show
			// the multiplier and store the raw value. 488 is the init value.
			int uspt = (int)snddebugGetUspt((s32)slot);

			if (uspt > 0) {
				float speed = 488.0f / (float)uspt;

				if (ImGui::SliderFloat("speed", &speed, 0.25f, 4.0f, "%.2fx")) {
					if (speed > 0.01f) {
						snddebugSetUspt((s32)slot, (s32)(488.0f / speed));
					}
				}

				ImGui::SameLine();
				ImGui::TextDisabled("uspt %d", uspt);
			}

			float bias = snddebugGetWetBias((s32)slot);

			if (ImGui::SliderFloat("reverb bias", &bias, 0.0f, 1.0f)) {
				snddebugSetWetBias((s32)slot, bias);
			}

			float scale = snddebugGetWetScale((s32)slot);

			if (ImGui::SliderFloat("reverb scale", &scale, 0.0f, 2.0f)) {
				snddebugSetWetScale((s32)slot, scale);
			}

			if (slot < 4) {
				if (ImGui::SliderInt("voice cap", &voicecap[slot], 0, 32)) {
					snddebugSetVoiceCap((s32)slot, (s32)voicecap[slot]);
				}
			}

			if (ImGui::TreeNode("MIDI channels")) {
				u16 mask = snddebugGetChanMask((s32)slot);
				u16 newmask = mask;

				for (int chan = 0; chan < 16; chan++) {
					bool on = (mask & (1 << chan)) != 0;
					char label[8];
					snprintf(label, sizeof(label), "%d", chan);

					ImGui::PushID(chan);

					if (ImGui::Checkbox(label, &on)) {
						if (on) {
							newmask = (u16)(newmask | (1 << chan));
						} else {
							newmask = (u16)(newmask & ~(1 << chan));
						}
					}

					if ((chan % 8) != 7) {
						ImGui::SameLine();
					}

					ImGui::PopID();
				}

				if (newmask != mask) {
					snddebugSetChanMask((s32)slot, newmask);
				}

				ImGui::SliderInt("ramp rate", &chanrate, 1, 255);

				for (int chan = 0; chan < 16; chan++) {
					int vol = (int)snddebugGetChanVolume((s32)slot, (s32)chan);
					char label[24];
					snprintf(label, sizeof(label), "ch %d vol", chan);

					ImGui::PushID(256 + chan);

					if (ImGui::SliderInt(label, &vol, 0, 255)) {
						snddebugSetChanVolume((s32)slot, (s32)chan, (s32)vol, (s32)chanrate);
					}

					ImGui::PopID();
				}

				ImGui::TreePop();
			}

			ImGui::PopID();
		}
	}

	if (ImGui::CollapsingHeader("Reverb")) {
		ImGui::TextWrapped(
				"Aux bus 0 is the eight-section reverb, bus 1 has one section. "
				"naudio keeps no getter, so this is send-on-press rather than a "
				"readback, and the values do not reflect what is currently set.");

		ImGui::SliderInt("bus", &fxbus, 0, 1);

		int maxsection = (fxbus == 0) ? 7 : 0;

		// bus 1 has one section. n_alFxParamHdl refuses s >= section_count
		// silently, so clamp here rather than let Send look like it worked.
		if (fxsection > maxsection) {
			fxsection = maxsection;
		}

		ImGui::SliderInt("section", &fxsection, 0, maxsection);
		ImGui::Combo("param", &fxparam, fxparamnames, 8);
		ImGui::InputInt("value", &fxvalue);

		if (ImGui::Button("Send")) {
			fxok = snddebugSetFxParam((s32)fxbus, (s32)fxsection, (s32)fxparam, (s32)fxvalue);
			fxsent = true;
		}

		if (fxsent) {
			ImGui::SameLine();

			if (fxok) {
				ImGui::TextDisabled("sent");
			} else {
				ImGui::TextDisabled("no fx on that bus");
			}
		}

		if (fxparam == 6) {
			ImGui::TextDisabled("chorusdepth writes a discarded local in n_reverb.c - no effect");
		}
	}
}

static void imguiOverlayDrawPauseBlurPanel(void)
{
	ImGui::TextDisabled("Menu time is a dose. pd.ini [Blur] sets where these start.");
	ImGui::Separator();

	{
		bool on = g_BlurDoseEnabled != 0;

		if (ImGui::Checkbox("Charge menu time", &on)) {
			g_BlurDoseEnabled = on ? 1 : 0;
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
					"Blur.DoseEnabled. Off means the pause menu is free and the\n"
					"drug blur only comes from drugs. Nothing else changes - a\n"
					"blur already standing keeps decaying, and every gameplay\n"
					"threshold keeps its timing.");
		}
	}

	ImGui::BeginDisabled(!g_BlurDoseEnabled);

	imguiOverlayStanceKnob("Seconds to the cap", &g_BlurDoseFullSecs, 1.0f, 120.0f, "%.0f s",
			"How long in the pause menu takes the blur to its ceiling.\n"
			"The world keeps running behind the menu, so menu time is a\n"
			"resource you spend - this is the exchange rate.");

	imguiOverlayStanceKnob("Curve", &g_BlurDoseK, 0.5f, 8.0f, "%.2f",
			"The k of (e^kd - 1)/(e^k - 1). Higher makes the early\n"
			"seconds cheaper and the late ones dearer; at 0.5 it is\n"
			"nearly a straight line. At 3 the knee lands near the\n"
			"head-sway threshold, which is what it was picked for.");

	// What those two are actually worth, at this moment, rather than in
	// the abstract: the curve is only tunable by feel and feel needs the
	// number the shot is costing you.
	{
		f32 k = g_BlurDoseK;
		f32 denom = expf(k) - 1.0f;
		s32 cap = TICKS(5000);
		s32 sway = TICKS(1000);
		f32 knee = -1.0f;

		if (denom > 0.0001f) {
			// the dose at which the floor reaches the head-sway threshold,
			// inverted straight out of the curve rather than searched for
			f32 d = logf(((f32)sway / (f32)cap) * denom + 1.0f) / k;

			if (d > 0.0f && d <= 1.0f) {
				knee = d * g_BlurDoseFullSecs;
			}
		}

		if (knee >= 0.0f) {
			ImGui::Text("head sway at %.1f s in the menu", knee);
		} else {
			ImGui::TextDisabled("head sway is unreachable on this curve");
		}
	}

	ImGui::EndDisabled();

	if (imguiOverlayCanAimInspect() && g_Vars.currentplayer->prop
			&& g_Vars.currentplayer->prop->chr) {
		struct chrdata *bond = g_Vars.currentplayer->prop->chr;
		f32 dose = g_Vars.currentplayer->blurdose;
		s32 amt = bond->blurdrugamount;

		ImGui::Text("dose %.2f of 1   blur %d   %.1f s to clear",
				dose, (s32)amt,
				amt > 0 ? (f32)amt / (60.0f * (f32)(bond->blurnumtimesdied + 1)) : 0.0f);

		if (ImGui::Button("Clear the dose")) {
			g_Vars.currentplayer->blurdose = 0.0f;
		}

		ImGui::SameLine();

		if (ImGui::Button("Clear the blur")) {
			bond->blurdrugamount = 0;
		}
	} else {
		ImGui::TextDisabled("(no live player)");
	}

	ImGui::Separator();

	if (ImGui::Button("Reset to defaults")) {
		stanceTuningReset();
	}
}

// 0xrrggbbaa <-> ImGui's float colour
static void imguiOverlayRgbaToFloat(u32 rgba, float out[4])
{
	out[0] = ((rgba >> 24) & 0xff) / 255.0f;
	out[1] = ((rgba >> 16) & 0xff) / 255.0f;
	out[2] = ((rgba >> 8) & 0xff) / 255.0f;
	out[3] = (rgba & 0xff) / 255.0f;
}

static u32 imguiOverlayFloatToRgba(const float in[4])
{
	u32 c[4];

	for (s32 i = 0; i < 4; i++) {
		f32 v = in[i] < 0.0f ? 0.0f : (in[i] > 1.0f ? 1.0f : in[i]);
		c[i] = (u32)(v * 255.0f + 0.5f);
	}

	return c[0] << 24 | c[1] << 16 | c[2] << 8 | c[3];
}

static void imguiOverlayMenuBgColour(const char *label, u32 *rgba, bool alpha, const char *help)
{
	float f[4];

	imguiOverlayRgbaToFloat(*rgba, f);

	bool changed = alpha
		? ImGui::ColorEdit4(label, f, ImGuiColorEditFlags_AlphaBar)
		: ImGui::ColorEdit3(label, f);

	if (changed) {
		// the star colours keep their alpha byte clear; the renderer owns it
		if (!alpha) {
			f[3] = 0.0f;
		}

		*rgba = imguiOverlayFloatToRgba(f);
	}

	if (help && ImGui::IsItemHovered()) {
		ImGui::SetTooltip("%s", help);
	}
}

// one haze plane: swatch, a slider per channel, and how far it's pulled in
static void imguiOverlayMenuBgHaze(const char *label, u32 *rgba, s32 *inset, const char *insethelp)
{
	static const char *names[4] = { "R", "G", "B", "A" };
	// in as far as the middle, out as far as a whole screen. the plane recedes
	// towards the centre, so pushed off the edge its far side still shows
	s32 maxinset = viGetHeight() / 2 + 10;
	s32 mininset = -viGetHeight();

	ImGui::PushID(label);
	ImGui::SeparatorText(label);

	// the sliders below are the inputs; the swatch is just a picker
	{
		float f[4];

		imguiOverlayRgbaToFloat(*rgba, f);

		if (ImGui::ColorEdit4("##swatch", f, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar)) {
			*rgba = imguiOverlayFloatToRgba(f);
		}
	}

	for (s32 i = 0; i < 4; i++) {
		s32 shift = 24 - i * 8;
		int v = (*rgba >> shift) & 0xff;

		if (ImGui::SliderInt(names[i], &v, 0, 255)) {
			*rgba = (*rgba & ~(0xffu << shift)) | ((u32)v << shift);
		}
	}

	{
		int v = *inset;

		if (ImGui::SliderInt("Inset", &v, mininset, maxinset, "%d px")) {
			*inset = v;
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("%s", insethelp);
		}
	}

	ImGui::PopID();
}

static void imguiOverlayDrawMenuBgPanel(void)
{
	struct menubgstars *cfg = &g_MenuBgSlowStars;

	ImGui::TextDisabled("MENUBG_SUCCESS_SLOW. pd.ini [MenuBg] sets where these start.");

	if (g_MenuData.bg == MENUBG_SUCCESS_SLOW || g_MenuData.nextbg == MENUBG_SUCCESS_SLOW) {
		ImGui::Text("showing (bg %d, next %d)", g_MenuData.bg, g_MenuData.nextbg);
	} else {
		ImGui::TextDisabled("not showing (bg %d, next %d)", g_MenuData.bg, g_MenuData.nextbg);
	}

	ImGui::Separator();

	imguiOverlayStanceKnob("Speed", &cfg->speed, 0.0f, 10.0f, "%.2f",
			"How fast the stars come at you.\n"
			"Vanilla success is 5, Defense is 2.");

	imguiOverlayMenuBgHaze("Haze top", &cfg->hazetop, &cfg->hazetopinset,
			"Pulls the top plane down from the screen edge.\n"
			"0 is vanilla, negative pushes it off the screen.\n"
			"At the max it meets the middle.\n"
			"Colour vanilla 0x0000947f.");
	imguiOverlayMenuBgHaze("Haze bottom", &cfg->hazebottom, &cfg->hazebottominset,
			"Pulls the bottom plane up from the screen edge.\n"
			"0 is vanilla, negative pushes it off the screen.\n"
			"At the max it meets the middle.\n"
			"Colour vanilla 0x6200947f.");

	ImGui::SeparatorText("Stars");
	imguiOverlayMenuBgColour("Core", &cfg->starcore, false, "Star centre. Alpha is the depth falloff, not yours.");
	imguiOverlayMenuBgColour("Glow A", &cfg->starglow1, false, "Rim on even stars.");
	imguiOverlayMenuBgColour("Glow B", &cfg->starglow2, false, "Rim on odd stars.");

	ImGui::SeparatorText("Glow share");
	{
		struct menubgglowshare *share = &g_MenuBgGlowShare;
		u32 total = 0;

		for (s32 k = 0; k < share->count && k < MENUBG_MAX_GLOWS; k++) {
			total += share->weight[k];
		}

		if (share->count == 0) {
			ImGui::TextDisabled("no share - glows A and B");
		} else {
			if (total == 0) {
				ImGui::TextDisabled("every weight is 0 - glows A and B");
			}

			for (s32 k = 0; k < share->count && k < MENUBG_MAX_GLOWS; k++) {
				ImGui::PushID(k);

				if (share->colour[k]) {
					float f[4];
					u32 *c = share->colour[k];

					imguiOverlayRgbaToFloat(*c, f);

					// rgb only: the source's alpha may mean something elsewhere
					if (ImGui::ColorEdit3("##glow", f, ImGuiColorEditFlags_NoInputs)) {
						f[3] = (*c & 0xff) / 255.0f;
						*c = imguiOverlayFloatToRgba(f);
					}

					ImGui::SameLine();
				}

				ImGui::Text("%-8s %6u  %5.1f%%", share->label[k] ? share->label[k] : "?",
						share->weight[k], total ? 100.0f * share->weight[k] / total : 0.0f);
				ImGui::PopID();
			}
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Refreshed every frame the stars draw.");
		}
	}

	ImGui::SeparatorText("Drug blur");
	{
		int blur = cfg->blur;

		if (ImGui::SliderInt("Amount", &blur, 0, 230)) {
			cfg->blur = blur;
		}

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
					"bviewDrawMotionBlur over the stars, last frame fed back\n"
					"at this alpha. 230 is the engine's cap. The feedback\n"
					"starts clean whenever the bg starts over.");
		}
	}

	ImGui::Separator();

	if (ImGui::Button("Start over")) {
		menugfxResetBgSuccessSlow();
	}

	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Fresh particles and a clean blur, same knobs.");
	}

	ImGui::SameLine();

	if (ImGui::Button("Reset to defaults")) {
		*cfg = g_MenuBgSlowStarsDefaults;
		menugfxResetBgSuccessSlow();
	}

	ImGui::SameLine();

	// every configSave writes these anyway; this just asks for one now
	if (ImGui::Button("Save to pd.ini")) {
		saveQueueMarkConfig();
	}
}

// The bar queues what to spawn and where; the editor spawns it.
static void imguiOverlayRunSpawnRequest(void)
{
	if (g_ImGuiSpawnPending) {
		g_ImGuiSpawnPending = false;

		if (g_MainChangeToStageNum < 0 && g_Vars.currentplayer && g_Vars.currentplayer->prop) {
			struct editspawnaim aim;
			struct prop *anchor = (g_ImGuiSpawnProp && imguiOverlayPropIsCurrent(g_ImGuiSpawnProp))
				? g_ImGuiSpawnProp : NULL;
			const bool aimed = g_ImGuiSpawnCrosshair
				? editspawnAimCrosshair(&aim)
				: editspawnAimAt(&aim, &g_ImGuiSpawnPos, anchor);

			if (aimed) {
				editspawnSpawn(g_ImGuiSpawnKind, g_ImGuiSpawnIndex, &aim);
			}
		}
		g_ImGuiSpawnProp = NULL;
	}
}

// ----------------------------------------------------------------------------
// Sway panel
//
// Hip sway (the eye riding the hips, once per stride, on the step bob's phase)
// and hip-fire reticle wander (Weighty Aim's reticle drifting on slow noise,
// part of it rocking with the same stride). The curves are [Sway] in pd.ini
// and constants.h has the defaults; how much of each a player gets is their
// HipSway / ReticleWander Game option, which follows their save file and is
// saved through the queue like any other. The curve knobs are not saved by
// the panel, as with the Stance panel.
// ----------------------------------------------------------------------------

static void imguiOverlayDrawSwayPanel(void)
{
	ImGui::TextDisabled("Defaults live in constants.h. pd.ini [Sway] sets where these start.");
	ImGui::Separator();

	if (ImGui::CollapsingHeader("How much, per player", ImGuiTreeNodeFlags_DefaultOpen)) {
		for (s32 i = 0; i < MAX_PLAYERS; i++) {
			bool changed = false;

			ImGui::PushID(i);
			ImGui::Text("Player %d", i + 1);
			changed |= ImGui::SliderFloat("Hip sway", &g_PlayerExtCfg[i].hipsway, 0.0f, 4.0f, "%.2f");
			changed |= ImGui::SliderFloat("Reticle wander", &g_PlayerExtCfg[i].reticlewander, 0.0f, 4.0f, "%.2f");

			if (changed) {
				saveQueueMarkConfig();
			}

			ImGui::PopID();
		}

		ImGui::TextDisabled("Game options on each player's save file. 0 is off.");
		ImGui::TextDisabled("Reticle wander rides Weighty Aim's reticle: the Classic preset has none.");
	}

	if (ImGui::CollapsingHeader("Hip sway curve", ImGuiTreeNodeFlags_DefaultOpen)) {
		float stride[96];
		float speed[48];

		imguiOverlayStanceKnob("Side (units)", &g_HipSwaySide, 0.0f, 20.0f, "%.1f",
				"How far the eye shifts over each foot at a full run, at a\n"
				"gain of 1. Out along the camera's right.");
		imguiOverlayStanceKnob("Roll (deg)", &g_HipSwayRoll, 0.0f, 5.0f, "%.2f",
				"How far the picture rolls toward the planted foot at a full\n"
				"run, at a gain of 1. Adds to Camera Tilt's lean.");
		imguiOverlayStanceKnob("Shape", &g_HipSwayShape, 0.0f, 1.0f, "%.2f",
				"0 is a sine. Toward 1 the hips linger over each foot and\n"
				"cross quickly between them.");
		imguiOverlayStanceKnob("Phase (deg)", &g_HipSwayPhase, -180.0f, 180.0f, "%.0f",
				"How far into the stride after a foot lands the sway peaks.\n"
				"0 puts the eye furthest over a foot as it strikes, which is\n"
				"the low point of Camera Bob's lift.");
		imguiOverlayStanceKnob("Speed curve", &g_HipSwaySpeedCurve, 0.25f, 4.0f, "%.2f",
				"Exponent on ground speed (0 to 1). Above 1 a walk barely\n"
				"sways and a run does; below 1 even a walk sways most of\n"
				"the way.");

		for (s32 k = 0; k < 96; k++) {
			stride[k] = playerHipSwayShape((f32)k / 96.0f * 2.0f * (f32)M_PI);
		}

		for (s32 k = 0; k < 48; k++) {
			speed[k] = powf((f32)k / 47.0f, g_HipSwaySpeedCurve);
		}

		ImGui::PlotLines("##stride", stride, 96, 0, "one stride: right foot, left foot", -1.1f, 1.1f, ImVec2(0, 64));
		ImGui::PlotLines("##hipspeed", speed, 48, 0, "share of it vs ground speed", 0.0f, 1.0f, ImVec2(0, 48));
	}

	if (ImGui::CollapsingHeader("Reticle wander curve", ImGuiTreeNodeFlags_DefaultOpen)) {
		float amount[48];
		float trace[160];
		f32 top = g_WanderRest + g_WanderMove;

		imguiOverlayStanceKnob("At rest (deg)", &g_WanderRest, 0.0f, 5.0f, "%.2f",
				"How far the reticle drifts standing still, at a gain of 1.");
		imguiOverlayStanceKnob("Moving (deg)", &g_WanderMove, 0.0f, 10.0f, "%.2f",
				"How much more at a full run, at a gain of 1.");
		imguiOverlayStanceKnob("Noise speed (Hz)", &g_WanderRate, 0.05f, 3.0f, "%.2f",
				"How quickly the drift moves. Low is a slow sway, high\n"
				"is a tremor.");
		imguiOverlayStanceKnob("Speed curve", &g_WanderSpeedCurve, 0.25f, 4.0f, "%.2f",
				"Exponent on ground speed (0 to 1) before it scales the\n"
				"moving share.");
		imguiOverlayStanceKnob("Stride coupling", &g_WanderStride, 0.0f, 1.0f, "%.2f",
				"Share of the moving wander that rocks with the hips and\n"
				"dips as each foot lands, instead of drifting on the noise.");

		for (s32 k = 0; k < 48; k++) {
			amount[k] = g_WanderRest + powf((f32)k / 47.0f, g_WanderSpeedCurve) * g_WanderMove;
		}

		// ten seconds of the sideways drift standing still, the same sum of
		// sines the game runs (port/src/weightyaim.c, step 3c)
		for (s32 k = 0; k < 160; k++) {
			f32 t = (f32)k / 16.0f * 2.0f * (f32)M_PI * g_WanderRate;

			trace[k] = g_WanderRest * (0.6f * sinf(t) + 0.4f * sinf(t * 1.37f + 0.9f));
		}

		ImGui::PlotLines("##wanderamount", amount, 48, 0, "degrees vs ground speed", 0.0f, top > 0.01f ? top : 0.01f, ImVec2(0, 48));
		ImGui::PlotLines("##wandertrace", trace, 160, 0, "10 s at rest, sideways", -(g_WanderRest + 0.01f), g_WanderRest + 0.01f, ImVec2(0, 48));
	}

	if (ImGui::CollapsingHeader("Gun follow curve", ImGuiTreeNodeFlags_DefaultOpen)) {
		float speed[64];
		float ours[120];
		float stock[120];

		imguiOverlayStanceKnob("Near (x stock)", &g_GunFollowNear, 0.1f, 8.0f, "%.2f",
				"How fast the view gun closes on the reticle when it is\n"
				"nearly there, against stock's speed. Low is a heavy gun\n"
				"that settles slowly; high snaps the last bit.");
		imguiOverlayStanceKnob("Far (x stock)", &g_GunFollowFar, 0.1f, 8.0f, "%.2f",
				"How fast it closes when it is far off - a flick, or the\n"
				"reticle at the edge of the zone. High keeps up with fast\n"
				"turns; low lets it trail them.");
		imguiOverlayStanceKnob("Far starts at", &g_GunFollowGap, 0.05f, 2.0f, "%.2f",
				"The gap, in half-screens, at which Far applies. Gaps\n"
				"beyond it stay at Far.");
		imguiOverlayStanceKnob("Curve", &g_GunFollowCurve, 0.25f, 4.0f, "%.2f",
				"Exponent on the gap between Near and Far. Above 1 stays\n"
				"near Near until the gap is big; below 1 reaches Far early.");

		for (s32 k = 0; k < 64; k++) {
			speed[k] = gunFollowSpeed((f32)k / 63.0f * 2.0f);
		}

		// half a second at 240Hz after the reticle jumps Far-starts-at
		// half-screens away: ours, and stock (both at 1 is the same line)
		{
			const f32 d = 0.9269697f;
			f32 p = 0.0f;
			f32 q = 0.0f;
			f32 target = g_GunFollowGap;

			for (s32 k = 0; k < 120; k++) {
				f32 kk = (1.0f - d) * gunFollowSpeed(target - p);

				if (kk > 1.0f) {
					kk = 1.0f;
				}

				p += (target - p) * kk;
				q += (target - q) * (1.0f - d);
				ours[k] = p / (target > 0.0001f ? target : 1.0f);
				stock[k] = q / (target > 0.0001f ? target : 1.0f);
			}
		}

		ImGui::PlotLines("##followspeed", speed, 64, 0, "speed (x stock) vs gap, 0 to 2", 0.0f, 8.0f, ImVec2(0, 48));
		ImGui::PlotLines("##followours", ours, 120, 0, "0.5 s onto a jump: this", 0.0f, 1.05f, ImVec2(0, 40));
		ImGui::PlotLines("##followstock", stock, 120, 0, "0.5 s onto a jump: stock", 0.0f, 1.05f, ImVec2(0, 40));
		ImGui::TextDisabled("Both at 1 is stock. Applies with or without Weighty Aim.");
	}

	if (ImGui::CollapsingHeader("COD aiming, Aim Lock off", ImGuiTreeNodeFlags_DefaultOpen)) {
		imguiOverlayStanceKnob("Gun slide", &g_CodSlide, 0.0f, 1.0f, "%.2f",
				"How much of the way the gun slides across to sit under a\n"
				"roaming crosshair. 1 keeps the sights on it; 0 leaves the\n"
				"gun in the middle, still turned to point at it.");
		imguiOverlayStanceKnob("Lean roll (deg)", &g_CodLeanRoll, 0.0f, 15.0f, "%.1f",
				"How far the view rolls toward the crosshair's side with it\n"
				"at the edge of the screen, scaled by how far up the gun is.\n"
				"Chased like Camera Tilt's lean.");
		ImGui::TextDisabled("Per player: COD Style Aiming on, Aim Lock off.");
	}

	ImGui::Separator();

	if (ImGui::Button("Reset curves to defaults")) {
		swayTuningReset();
	}

	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("The curve knobs only. Each player's gains are theirs.");
	}
}

// ----------------------------------------------------------------------------
// Crosshair panel
//
// Perfect Dark Source crosshairs (sight.c): where the cross hands over from the
// flat one to the one drawn on the surface, and how gently. Every change is
// [SourceCrosshairs] in pd.ini, saved through the queue.
// ----------------------------------------------------------------------------

static bool imguiOverlayCrosshairKnob(const char *label, f32 *v, f32 lo, f32 hi, const char *fmt, const char *tip)
{
	const bool changed = ImGui::SliderFloat(label, v, lo, hi, fmt);

	if (tip && ImGui::IsItemHovered()) {
		ImGui::SetTooltip("%s", tip);
	}

	return changed;
}

static void imguiOverlayDrawCrosshairPanel(void)
{
	struct sourcexhairtuning *t = &g_SourceXhair;
	const struct sourcexhairlive *live = sourceXhairLive();
	bool on = g_EditSpawnSourceCrosshair != 0;
	bool trace = t->trace != 0;
	bool changed = false;

	if (ImGui::Checkbox("Perfect Dark Source Crosshairs", &on)) {
		editspawnSetSourceCrosshair(on ? 1 : 0);
	}

	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Also in Fojo Options > Game. Moves editor crosshair spawns off walls too.");
	}

	ImGui::Separator();
	ImGui::TextDisabled("Distances are world units from your eye to what you aim at.");

	changed |= imguiOverlayCrosshairKnob("Normal crosshair beyond", &t->normaldist, t->neardist + 1.0f, 6000.0f, "%.0f",
			"Farther than this, the flat crosshair, exactly as stock.\n"
			"Nearer, it starts moving onto the surface.");
	changed |= imguiOverlayCrosshairKnob("Stops growing inside", &t->neardist, 1.0f, t->normaldist - 1.0f, "%.0f",
			"Closer than this it keeps the size it had here.");
	changed |= imguiOverlayCrosshairKnob("Blend", &t->blend, 0.0f, 1.0f, "%.2f",
			"How gently it hands over. 0 snaps onto the surface at the\n"
			"normal distance; 1 eases in across the whole range, so the\n"
			"growth and the skew only reach full strength up close.");
	changed |= imguiOverlayCrosshairKnob("Grow", &t->grow, 0.0f, 1.0f, "%.2f",
			"How much bigger it gets as you close in.\n"
			"0 keeps the flat cross's size on screen; 1 is full perspective.");
	changed |= imguiOverlayCrosshairKnob("Skew", &t->skew, 0.0f, 1.0f, "%.2f",
			"How far it turns to lie on the surface.\n"
			"0 always faces you; 1 lies flat on the wall.");
	changed |= imguiOverlayCrosshairKnob("Size", &t->size, 0.25f, 4.0f, "%.2fx",
			"On-screen size at the normal distance, times the flat cross.\n"
			"Above 1 it jumps at the hand-over; Crosshair Size still applies.");
	changed |= imguiOverlayCrosshairKnob("Closer", &t->pull, 0.0f, 1.0f, "%.2f",
			"Slides it back toward your eye along the line of sight, so it\n"
			"floats in front of the wall instead of lying on it. Not bigger:\n"
			"its size on screen is Grow's. 1 brings it all the way to Closest.");
	changed |= imguiOverlayCrosshairKnob("Closest", &t->closest, 1.0f, 300.0f, "%.0f",
			"Nearest to your eye Closer can bring it. Low values put it\n"
			"in front of the gun.");
	changed |= imguiOverlayCrosshairKnob("Opacity boost", &t->alphamul, 0.0f, 6.0f, "%.1fx",
			"Times the crosshair colour's own alpha.");

	if (ImGui::Checkbox("Log to pd.log (sourcexhair:)", &trace)) {
		t->trace = trace ? 1 : 0;
		changed = true;
	}

	if (changed) {
		sourceXhairChanged();
	}

	ImGui::Separator();

	{
		static const s32 N = 64;
		float scale[N];
		float weight[N];
		float drawn[N];
		const f32 maxd = t->normaldist * 1.25f;

		for (s32 i = 0; i < N; i++) {
			const f32 d = maxd * (i + 0.5f) / N;
			scale[i] = sourceXhairScreenScale(d);
			weight[i] = sourceXhairWeight(d);
			drawn[i] = sourceXhairDrawDist(d) / d;
		}

		ImGui::PlotLines("Size", scale, N, 0, NULL, 0.0f, 3.4e38f, ImVec2(0, 60));
		ImGui::PlotLines("On surface", weight, N, 0, NULL, 0.0f, 1.0f, ImVec2(0, 40));
		ImGui::PlotLines("Depth", drawn, N, 0, NULL, 0.0f, 1.0f, ImVec2(0, 40));

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Where it is drawn, as a share of the way to the wall: 1 is on it.");
		}
		ImGui::TextDisabled("Near on the left, %.0f on the right.", maxd);
	}

	ImGui::Separator();
	ImGui::Text("Now: %s", live->why && *live->why ? live->why : "-");

	if (live->dist > 0.0f) {
		ImGui::Text("distance %.0f   drawn at %.0f", live->dist, live->drawdist);
		ImGui::Text("on surface %.2f   size %.2fx", live->weight, live->scale);
	}

	if (ImGui::Button("Reset to defaults")) {
		sourceXhairReset();
	}
}

static const struct fojosWindow g_FojosFojoWindows[] = {
	{ 100, "Audio",       "Fojo Audio",       &g_ImGuiOverlayShowAudio,       imguiOverlayDrawAudioPanel,       440.0f, 560.0f, 0.5f, 0.50f, NULL, kFojoDev  },
	{ 110, "Proportions", "Fojo Proportions", &g_ImGuiOverlayShowProportions, imguiOverlayDrawProportionsPanel, 460.0f, 620.0f, 0.0f, 0.50f, NULL, kFojoDev  },
	{ 120, "Stance",      "Fojo Stance",      &g_ImGuiOverlayShowStance,      imguiOverlayDrawStancePanel,      420.0f, 560.0f, 0.5f, 0.50f, NULL, kFojoDev  },
	{ 130, "Sway",        "Fojo Sway",        &g_ImGuiOverlayShowSway,        imguiOverlayDrawSwayPanel,        420.0f, 640.0f, 0.5f, 0.50f, NULL, kFojoDev  },
	{ 140, "PauseBlur",   "Fojo Pause Blur",  &g_ImGuiOverlayShowPauseBlur,   imguiOverlayDrawPauseBlurPanel,   400.0f, 300.0f, 0.5f, 0.50f, NULL, kFojoDev  },
	{ 150, "MenuBg",      "Fojo Menu Bg",     &g_ImGuiOverlayShowMenuBg,      imguiOverlayDrawMenuBgPanel,      380.0f, 600.0f, 0.5f, 0.50f, NULL, kFojoDev  },
	{ 200, "Profiles",    "Fojo Profiles",    &g_ImGuiOverlayShowProfiles,    imguiProfilesDrawPanel,           520.0f, 520.0f, 0.5f, 0.45f, NULL, kFojoUser },
	{ 230, "Crosshair",   "Fojo Crosshair",   &g_ImGuiOverlayShowCrosshair,   imguiOverlayDrawCrosshairPanel,   420.0f, 520.0f, 0.5f, 0.50f, NULL, kFojoDev  },
};

// Tiles as geometry: off -> shaded -> solid -> off. Stage panel has radios.
static void imguiOverlayCmdShowTiles(void)   { tilesRenderSetMode((tilesRenderGetMode() + 1) % 3); imguiOverlaySaveWindowState(); }
static void imguiOverlayCmdShowTilesAll(void) { g_TilesRenderAllRooms = !g_TilesRenderAllRooms; imguiOverlaySaveWindowState(); }
static void imguiOverlayVerbSpawn(const struct coord *where, bool eye, const char *label)
{
	(void)eye;
	if (g_ImGuiOverlayBarPick < 0) return;
	imguiOverlayQueueSpawn(g_ImGuiOverlayBarPickKind, g_ImGuiOverlayBarPick, false, where, label);
}
static void imguiOverlayCmdSpawn(void)       { /* argument stages do the work */ }
static void imguiOverlayCmdUndoSpawn(void)   { editspawnUndo(); }
static void imguiOverlayCmdClearSpawns(void) { editspawnClear(); }
static void imguiOverlayCmdSourceCrosshair(void)
{
	editspawnSetSourceCrosshair(!g_EditSpawnSourceCrosshair);
	sysLogPrintf(LOG_NOTE, "IMGUI: perfect dark source crosshairs %s", g_EditSpawnSourceCrosshair ? "on" : "off");
}

static const struct fojosCommand g_FojosFojoCommands[] = {
	{  70, "Show tiles",               imguiOverlayCmdShowTiles },
	{  80, "Show tiles: every room",   imguiOverlayCmdShowTilesAll },
	{ 300, "Spawn chr",                imguiOverlayCmdSpawn, kFojoArgPick, imguiOverlayVerbSpawn, EDITSPAWN_CHR },
	{ 310, "Spawn ally",               imguiOverlayCmdSpawn, kFojoArgPick, imguiOverlayVerbSpawn, EDITSPAWN_ALLY },
	{ 320, "Spawn prop",               imguiOverlayCmdSpawn, kFojoArgPick, imguiOverlayVerbSpawn, EDITSPAWN_PROP },
	{ 330, "Spawn glass",              imguiOverlayCmdSpawn, kFojoArgPick, imguiOverlayVerbSpawn, EDITSPAWN_GLASS },
	{ 340, "Spawn weapon",             imguiOverlayCmdSpawn, kFojoArgPick, imguiOverlayVerbSpawn, EDITSPAWN_WEAPON },
	{ 350, "Spawn gadget",             imguiOverlayCmdSpawn, kFojoArgPick, imguiOverlayVerbSpawn, EDITSPAWN_GADGET },
	{ 360, "Spawn ammo",               imguiOverlayCmdSpawn, kFojoArgPick, imguiOverlayVerbSpawn, EDITSPAWN_AMMO },
	{ 362, "Spawn vehicle",            imguiOverlayCmdSpawn, kFojoArgPick, imguiOverlayVerbSpawn, EDITSPAWN_VEHICLE },
	// who gets it is the anchor: the crosshair is you, jo is that player
	{ 364, "Give weapon",              imguiOverlayCmdSpawn, kFojoArgPick, imguiOverlayVerbSpawn, EDITSPAWN_GIVE_WEAPON },
	{ 366, "Give gadget",              imguiOverlayCmdSpawn, kFojoArgPick, imguiOverlayVerbSpawn, EDITSPAWN_GIVE_GADGET },
	{ 370, "Undo spawn",               imguiOverlayCmdUndoSpawn },
	{ 380, "Clear spawns",             imguiOverlayCmdClearSpawns },
	{ 390, "Perfect Dark Source crosshairs", imguiOverlayCmdSourceCrosshair },
};

// ---- combat counts -----------------------------------------------------
// Allies up, enemies up and enemies killed, in the top left of each player's
// view. Drawn with ImGui's font so the size is ours to set; the size is in
// pixels for a view as tall as the window, and a split view's shrinks with it.
extern "C" void chrsGetCombatCounts(s32 *allies, s32 *enemies, s32 *killed);

static bool g_FojosFojoCombatCounts = true;
static float g_FojosFojoCombatCountsSize = 22.0f;

static void fojosFojoDrawCombatCounts(void)
{
	// only on a stage whose modconfig block asks for it (`combatcounts 1`)
	if (!g_FojosFojoCombatCounts || g_Vars.stagenum >= STAGE_TITLE || g_Vars.normmplayerisrunning
			|| !modStageShowsCombatCounts(g_Vars.stagenum)
			|| !g_Vars.currentplayer || PLAYERCOUNT() < 1) {
		return;
	}

	s32 allies = 0;
	s32 enemies = 0;
	s32 killed = 0;
	chrsGetCombatCounts(&allies, &enemies, &killed);

	const f32 sw = viGetWidth() > 0 ? (f32)viGetWidth() : 1.0f;
	const f32 sh = viGetHeight() > 0 ? (f32)viGetHeight() : 1.0f;
	const ImVec2 disp = ImGui::GetIO().DisplaySize;
	ImDrawList *fg = ImGui::GetForegroundDrawList();
	ImFont *font = ImGui::GetFont();

	for (s32 i = 0; i < PLAYERCOUNT(); i++) {
		const struct player *player = g_Vars.players[i];

		if (!player || player->viewwidth <= 0 || player->viewheight <= 0) {
			continue;
		}

		// the view in window pixels, the way imguiOverlayProjectToWindow scales
		const float x0 = player->viewleft * disp.x / sw;
		const float y0 = player->viewtop * disp.y / sh;
		const float vh = player->viewheight * disp.y / sh;
		const float size = g_FojosFojoCombatCountsSize * (vh / disp.y < 0.25f ? 0.25f : vh / disp.y);
		const float pad = size * 0.6f;
		const struct { const char *label; s32 value; ImU32 col; } rows[] = {
			{ "Allies",  allies,  IM_COL32(126, 224, 230, 255) },
			{ "Enemies", enemies, IM_COL32(255, 150, 130, 255) },
			{ "Killed",  killed,  IM_COL32(255, 255, 255, 255) },
		};

		for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); ++r) {
			char text[32];
			const ImVec2 pos(x0 + pad, y0 + pad + r * size * 1.15f);

			snprintf(text, sizeof(text), "%s %d", rows[r].label, rows[r].value);
			// a dark copy underneath, so it reads against sky and ground alike
			fg->AddText(font, size, ImVec2(pos.x + 1.5f, pos.y + 1.5f), IM_COL32(0, 0, 0, 200), text);
			fg->AddText(font, size, pos, rows[r].col, text);
		}
	}
}

static void fojosFojoRuntimeEditor(void)
{
	if (ImGui::Checkbox("Combat counts", &g_FojosFojoCombatCounts)) {
		ImGui::MarkIniSettingsDirty();
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Allies up, enemies up and enemies killed, in the top left of each\n"
				"player's view. Only on a stage whose modconfig says combatcounts 1.");
	}
	ImGui::SameLine();
	ImGui::SetNextItemWidth(120.0f);
	if (ImGui::SliderFloat("size##combatcounts", &g_FojosFojoCombatCountsSize, 10.0f, 64.0f, "%.0f px")) {
		ImGui::MarkIniSettingsDirty();
	}

	bool source = g_EditSpawnSourceCrosshair != 0;
	if (ImGui::Checkbox("Perfect Dark Source crosshairs", &source)) {
		editspawnSetSourceCrosshair(source ? 1 : 0);
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Off: a crosshair spawn backs 30 off whatever the view ray hit.\n"
				"On: it backs off by its own size, is pushed out of walls at the height\n"
				"it will stand, and steps back from an overhang too low for it.\n"
				"Saved (Editor.SourceCrosshairs); also in Fojo Options > Game.");
	}
	if (g_NetMode != NETMODE_NONE) {
		ImGui::TextDisabled("Spawns: off in netplay");
	} else {
		ImGui::Text("Spawns: %d / %d (live only)", editspawnCount(), EDITSPAWN_RESERVE);
	}
	if (editspawnLastMessage()[0]) {
		ImGui::TextDisabled("%s", editspawnLastMessage());
	}
}

// Tiles as geometry (tilesrender.c): the collision mesh, one hue per
// room, lit by each tile's normal. What a blocked-out level looks like
// before it has a bg.
static void fojosFojoStageGeometry(void)
{
	int mode = tilesRenderGetMode();
	ImGui::TextUnformatted("Tiles:");
	ImGui::SameLine();
	if (ImGui::RadioButton("off##tiles", &mode, 0)) tilesRenderSetMode(mode);
	ImGui::SameLine();
	if (ImGui::RadioButton("shaded##tiles", &mode, 1)) tilesRenderSetMode(mode);
	ImGui::SameLine();
	if (ImGui::RadioButton("solid##tiles", &mode, 2)) tilesRenderSetMode(mode);
	ImGui::SameLine();
	bool all = g_TilesRenderAllRooms != 0;
	if (ImGui::Checkbox("every room##tiles", &all)) g_TilesRenderAllRooms = all ? 1 : 0;
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Off: only rooms the portal walk put on screen this frame.\n"
				"A level with no bg has no walk, so it draws every room either way.");
	}
}

static void fojosFojoSettingsReadLine(const char *line)
{
	int mode;
	float fvalue;

	if (sscanf(line, "ShowTiles=%d", &mode) == 1) tilesRenderSetMode(mode);
	if (sscanf(line, "ShowTilesAllRooms=%d", &mode) == 1) g_TilesRenderAllRooms = mode != 0;
	if (sscanf(line, "LoreScale=%f", &fvalue) == 1 && fvalue > 0.05f && fvalue < 20.0f) {
		g_ImGuiPropLoreScale = fvalue;

		// an ini from before the ruler could set itself: a shrink someone
		// chose stays chosen. RulerAuto, written after this, has the last word.
		if (fvalue != 1.0f) {
			g_BodyShapeRulerAuto = false;
		}
	}
	if (sscanf(line, "RulerAuto=%d", &mode) == 1) g_BodyShapeRulerAuto = mode != 0;
	if (sscanf(line, "CombatCounts=%d", &mode) == 1) g_FojosFojoCombatCounts = mode != 0;
	if (sscanf(line, "CombatCountsSize=%f", &fvalue) == 1 && fvalue >= 10.0f && fvalue <= 64.0f) {
		g_FojosFojoCombatCountsSize = fvalue;
	}
}

static void fojosFojoSettingsWriteAll(struct ImGuiTextBuffer *out)
{
	out->appendf("ShowTiles=%d\n", tilesRenderGetMode());
	out->appendf("ShowTilesAllRooms=%d\n", g_TilesRenderAllRooms);
	out->appendf("LoreScale=%.5f\n", g_ImGuiPropLoreScale);
	out->appendf("RulerAuto=%d\n", g_BodyShapeRulerAuto ? 1 : 0);
	out->appendf("CombatCounts=%d\n", g_FojosFojoCombatCounts ? 1 : 0);
	out->appendf("CombatCountsSize=%.0f\n", g_FojosFojoCombatCountsSize);
}

// TODO(catherine): label is a placeholder.
static void fojosFojoLatchProportions(struct chrdata *chr)
{
	imguiPropLatch(chr);
	g_ImGuiOverlayShowProportions = true;
}

static s32 fojosFojoSpawnCount(s32 kind)
{
	return editspawnCatalogCount(kind);
}

static const char *fojosFojoSpawnName(s32 kind, s32 index)
{
	return editspawnCatalogName(kind, index);
}

// Props and glass carry their model number so two crates can be told apart.
static void fojosFojoSpawnDetail(s32 kind, s32 index, char *out, u32 len)
{
	switch (kind) {
	case EDITSPAWN_PROP:
	case EDITSPAWN_GLASS:
		snprintf(out, len, "model 0x%03x", editspawnCatalogModel(kind, index));
		break;
	case EDITSPAWN_GIVE_WEAPON:
	case EDITSPAWN_GIVE_GADGET:
		snprintf(out, len, "give");
		break;
	default:
		snprintf(out, len, "spawn");
		break;
	}
}

static const char *fojosFojoSpawnHereDetail(void)
{
	return g_EditSpawnSourceCrosshair ? "where you look  source" : "where you look";
}

static const struct fojosPickCatalog g_FojosFojoSpawnCatalog = {
	fojosFojoSpawnCount, fojosFojoSpawnName, fojosFojoSpawnDetail, fojosFojoSpawnHereDetail,
};

// what the debugger shows for fojo
void fojosFojoRegister(void)
{
	fojosSetPickCatalog(&g_FojosFojoSpawnCatalog);
	fojosRegisterSection("Runtime/editor", fojosFojoRuntimeEditor);
	fojosRegisterSection("Stage/geometry", fojosFojoStageGeometry);
	fojosRegisterSettings(fojosFojoSettingsReadLine, fojosFojoSettingsWriteAll);
	fojosRegisterChrAction("Latch in proportions", fojosFojoLatchProportions);
	for (size_t i = 0; i < sizeof(g_FojosFojoWindows) / sizeof(g_FojosFojoWindows[0]); ++i) {
		fojosRegisterWindow(&g_FojosFojoWindows[i]);
	}
	for (size_t i = 0; i < sizeof(g_FojosFojoCommands) / sizeof(g_FojosFojoCommands[0]); ++i) {
		fojosRegisterCommand(&g_FojosFojoCommands[i]);
	}
	fojosRegisterOverlayDraw(fojosFojoDrawCombatCounts);
	fojosRegisterAfterRender(imguiOverlayRunSpawnRequest);
	fojosRegisterAfterRender(imguiProfilesRunRequests);
}
