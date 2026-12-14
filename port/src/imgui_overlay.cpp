#include "fojos_internal.h"

// SDL 2.28 named this hint; Debian bookworm's headers (2.26, the server
// image's) do not have it. An older SDL takes the string and ignores it.
#ifndef SDL_HINT_ENABLE_SCREEN_KEYBOARD
#define SDL_HINT_ENABLE_SCREEN_KEYBOARD "SDL_ENABLE_SCREEN_KEYBOARD"
#endif

static bool g_ImGuiOverlayInitialized = false;
static bool g_ImGuiOverlayVisible = false;
static bool g_ImGuiOverlayRestoreMouseLock = false;
// The pad that holds the overlay (see "The pad", further down). Owner is the
// pad whose chord opened it, -1 when a key did. Drain is the pad that just
// closed it and still has a button down: it stays out of the game until it
// lets go, so the B or start that closed the overlay is not also a press in
// the mission.
static s32 g_ImGuiOverlayPadOwner = -1;
// Letting go. What was held down when the overlay closed stays the overlay's
// until it comes up, so the press that closed it, or anything else in the
// middle of being pressed, is not also a press in the game: a bit per pad, and
// one each for the keyboard and the mouse.
static u32 g_ImGuiOverlayPadDrain = 0;
static bool g_ImGuiOverlayKeyDrain = false;
static bool g_ImGuiOverlayMouseDrain = false;
static bool g_ImGuiOverlayPadActive = false;
static bool g_ImGuiOverlayShowRuntime = false;
static bool g_ImGuiOverlayShowStage = false;
static bool g_ImGuiOverlayShowEntities = false;
static bool g_ImGuiOverlayShowMemory = false;
static bool g_ImGuiOverlayShowLookingAt = false;
static bool g_ImGuiOverlayShowExtOptions = false;
static bool g_ImGuiOverlayShowActivePropsOnly = true;
static bool g_ImGuiOverlayExpandLatch = false;
static bool g_ImGuiOverlayExpandValue = false;
static struct prop *g_ImGuiOverlayFocusProp = NULL;
struct chrdata *g_ImGuiOverlayFocusChr = NULL;
static s32 g_ImGuiOverlayPropFilter = 0;
static s32 g_ImGuiOverlayObjFilter = 0;
s32 g_ImGuiOverlayTextureProbeId = 0;
const u8 *g_ImGuiOverlayTextureProbeData = NULL;
static ImGuiTextFilter g_ImGuiOverlayPropTextFilter;
static ImGuiTextFilter g_ImGuiOverlayChrTextFilter;
// Stage panel pads table (pad: drive). Sel is a pad number in the running
// stage, -1 for none; OpenPads pops the tree node once when the bar lands.
static ImGuiTextFilter g_ImGuiOverlayPadFilter;
// World markers, toggled rather than held (her call, c-overlay-toggles):
// props are the pick shapes ctrl used to show; pads come off the pad: drive.
// Both ride the fojo ini and draw whether or not the panels are up.
static bool g_ImGuiOverlayShowPropMarkers = false;
static bool g_ImGuiOverlayShowPadMarkers = false;
static bool g_ImGuiOverlayPadMarkersAllRooms = false;
static s32 g_ImGuiOverlayPadSel = -1;
static bool g_ImGuiOverlayOpenPads = false;
static char g_ImGuiOverlayIniPath[FS_MAXPATH + 1];
bool g_ImGuiTeleportPending = false;
bool g_ImGuiTeleportEye = false;
struct coord g_ImGuiTeleportPos;
struct prop *g_ImGuiTeleportProp = NULL;  // set: land beside it, not on it
// Editor spawns (editspawn.c), deferred like teleport. Crosshair spawns aim
// when they run, not when the bar closed - the camera has not moved between.
bool g_ImGuiSpawnPending = false;
s32 g_ImGuiSpawnKind = 0;
s32 g_ImGuiSpawnIndex = -1;
bool g_ImGuiSpawnCrosshair = false;
struct coord g_ImGuiSpawnPos;
struct prop *g_ImGuiSpawnProp = NULL;     // set: spawn beside it, not in it

static struct imguiOverlaySectionHook g_ImGuiOverlaySections[kFojoMaxHooks];
static s32 g_ImGuiOverlaySectionCount = 0;
static struct imguiOverlaySettingsHook g_ImGuiOverlaySettingsHooks[kFojoMaxHooks];
static s32 g_ImGuiOverlaySettingsHookCount = 0;
static imguiOverlayVoidFn g_ImGuiOverlayShutdownHooks[kFojoMaxHooks];
static s32 g_ImGuiOverlayShutdownHookCount = 0;
static struct imguiOverlayChrActionHook g_ImGuiOverlayChrActions[kFojoMaxHooks];
static s32 g_ImGuiOverlayChrActionCount = 0;
static imguiOverlayChrFn g_ImGuiOverlayChrFocusHooks[kFojoMaxHooks];
static s32 g_ImGuiOverlayChrFocusHookCount = 0;
static imguiOverlayDropFn g_ImGuiOverlayDropHooks[kFojoMaxHooks];
static s32 g_ImGuiOverlayDropHookCount = 0;
static imguiOverlayNamerFn g_ImGuiOverlayHeadBodyNamer = NULL;
static imguiOverlayNamerFn g_ImGuiOverlayFileNamer = NULL;
static imguiOverlayQueryFn g_ImGuiOverlayFreeCamQuery = NULL;

static bool imguiOverlayHookRoom(s32 count, const char *what)
{
	if (count < kFojoMaxHooks) {
		return true;
	}
	sysLogPrintf(LOG_ERROR, "IMGUI: no room for another %s (%d registered)", what, count);
	return false;
}

void fojosRegisterSection(const char *slot, void (*draw)(void))
{
	if (slot && draw && imguiOverlayHookRoom(g_ImGuiOverlaySectionCount, "section")) {
		g_ImGuiOverlaySections[g_ImGuiOverlaySectionCount].slot = slot;
		g_ImGuiOverlaySections[g_ImGuiOverlaySectionCount].draw = draw;
		++g_ImGuiOverlaySectionCount;
	}
}

void fojosRegisterSettings(void (*readLine)(const char *line), void (*writeAll)(struct ImGuiTextBuffer *out))
{
	if (readLine && writeAll && imguiOverlayHookRoom(g_ImGuiOverlaySettingsHookCount, "settings reader")) {
		g_ImGuiOverlaySettingsHooks[g_ImGuiOverlaySettingsHookCount].readLine = readLine;
		g_ImGuiOverlaySettingsHooks[g_ImGuiOverlaySettingsHookCount].writeAll = writeAll;
		++g_ImGuiOverlaySettingsHookCount;
	}
}

void fojosRegisterShutdown(void (*run)(void))
{
	if (run && imguiOverlayHookRoom(g_ImGuiOverlayShutdownHookCount, "shutdown job")) {
		g_ImGuiOverlayShutdownHooks[g_ImGuiOverlayShutdownHookCount++] = run;
	}
}

void fojosRegisterChrAction(const char *label, void (*run)(struct chrdata *chr))
{
	if (label && run && imguiOverlayHookRoom(g_ImGuiOverlayChrActionCount, "chr action")) {
		g_ImGuiOverlayChrActions[g_ImGuiOverlayChrActionCount].label = label;
		g_ImGuiOverlayChrActions[g_ImGuiOverlayChrActionCount].run = run;
		++g_ImGuiOverlayChrActionCount;
	}
}

void fojosRegisterChrFocus(void (*focused)(struct chrdata *chr))
{
	if (focused && imguiOverlayHookRoom(g_ImGuiOverlayChrFocusHookCount, "chr focus listener")) {
		g_ImGuiOverlayChrFocusHooks[g_ImGuiOverlayChrFocusHookCount++] = focused;
	}
}

void fojosRegisterDropHandler(bool (*take)(const char *path))
{
	if (take && imguiOverlayHookRoom(g_ImGuiOverlayDropHookCount, "drop handler")) {
		g_ImGuiOverlayDropHooks[g_ImGuiOverlayDropHookCount++] = take;
	}
}

void fojosSetHeadBodyNamer(const char *(*name)(s32 headbodyindex))
{
	g_ImGuiOverlayHeadBodyNamer = name;
}

void fojosSetFileNamer(const char *(*name)(s32 fileid))
{
	g_ImGuiOverlayFileNamer = name;
}

void fojosSetFreeCamQuery(bool (*isOn)(void))
{
	g_ImGuiOverlayFreeCamQuery = isOn;
}

// draw whatever was registered for this place in a panel, in registration order
static void imguiOverlaySection(const char *slot)
{
	for (s32 i = 0; i < g_ImGuiOverlaySectionCount; ++i) {
		if (strcmp(g_ImGuiOverlaySections[i].slot, slot) == 0) {
			g_ImGuiOverlaySections[i].draw();
		}
	}
}

static void imguiOverlayNotifyChrFocus(struct chrdata *chr)
{
	for (s32 i = 0; i < g_ImGuiOverlayChrFocusHookCount; ++i) {
		g_ImGuiOverlayChrFocusHooks[i](chr);
	}
}

// NULL when the slot has no name, or nobody names slots
static const char *imguiOverlayHeadBodyNameOrNull(s32 index)
{
	return g_ImGuiOverlayHeadBodyNamer ? g_ImGuiOverlayHeadBodyNamer(index) : NULL;
}

// a file id as a stage row carries it, owner tag and all
static const char *imguiOverlayFileName(s32 fileid)
{
	return g_ImGuiOverlayFileNamer ? g_ImGuiOverlayFileNamer(fileid) : NULL;
}

// the player is flying free of her body (a spectator camera)
static bool imguiOverlayFreeCam(void)
{
	return g_ImGuiOverlayFreeCamQuery && g_ImGuiOverlayFreeCamQuery();
}

static void imguiOverlayBringKeyToCurrentWorkspace(const char *key);

static struct fojosBarCorpus g_ImGuiOverlayBarCorpora[kFojoMaxHooks];
static s32 g_ImGuiOverlayBarCorpusCount = 0;
static struct fojosPickCatalog g_ImGuiOverlayPickCatalog;
static imguiOverlayPadNamerFn g_ImGuiOverlayPadNamer = NULL;
static imguiOverlayPadNamerFn g_ImGuiOverlayPadSymboler = NULL;

s32 fojosRegisterBarCorpus(const struct fojosBarCorpus *corpus)
{
	if (!corpus || !corpus->sigil || !corpus->search || !corpus->activate
			|| !imguiOverlayHookRoom(g_ImGuiOverlayBarCorpusCount, "bar corpus")) {
		return -1;
	}
	g_ImGuiOverlayBarCorpora[g_ImGuiOverlayBarCorpusCount] = *corpus;
	return g_ImGuiOverlayBarCorpusCount++;
}

void fojosSetPickCatalog(const struct fojosPickCatalog *catalog)
{
	if (catalog) {
		g_ImGuiOverlayPickCatalog = *catalog;
	}
}

void fojosSetPadNamer(const char *(*name)(s32 stagenum, s32 padnum), const char *(*symbol)(s32 stagenum, s32 padnum))
{
	g_ImGuiOverlayPadNamer = name;
	g_ImGuiOverlayPadSymboler = symbol;
}

static s32 imguiOverlayBarCorpusForSigil(char sigil)
{
	for (s32 i = 0; sigil && i < g_ImGuiOverlayBarCorpusCount; ++i) {
		if (g_ImGuiOverlayBarCorpora[i].sigil == sigil) {
			return i;
		}
	}

	return -1;
}

static s32 imguiOverlayPickCount(s32 kind)
{
	return g_ImGuiOverlayPickCatalog.count ? g_ImGuiOverlayPickCatalog.count(kind) : 0;
}

static const char *imguiOverlayPickName(s32 kind, s32 index)
{
	const char *name = g_ImGuiOverlayPickCatalog.name ? g_ImGuiOverlayPickCatalog.name(kind, index) : NULL;
	return name ? name : "";
}

// Pads are the running stage's, read from the loaded pad file through
// padUnpack. -1 when there is no pad file to read.
static s32 imguiOverlayPadCount(void)
{
	return (g_StageSetup.padfiledata != NULL && g_PadsFile != NULL) ? g_PadsFile->numpads : -1;
}

static void imguiOverlayPadRef(struct fojosRef *ref, s32 padnum)
{
	memset(ref, 0, sizeof(*ref));
	ref->drive = FOJOS_REF_PAD;
	ref->owner = -1;
	ref->id = g_Vars.stagenum;
	ref->sub = padnum;
	ref->via = -1;
}

static bool imguiOverlayPadUnpack(const struct fojosRef *ref, struct pad *out)
{
	if (!ref || !out || ref->drive != FOJOS_REF_PAD || ref->sub < 0 || ref->id != g_Vars.stagenum
			|| ref->sub >= imguiOverlayPadCount()) {
		return false;
	}

	padUnpack(ref->sub, PADFIELD_POS | PADFIELD_LOOK | PADFIELD_UP | PADFIELD_NORMAL
			| PADFIELD_BBOX | PADFIELD_ROOM | PADFIELD_FLAGS | PADFIELD_LIFT, out);
	return true;
}

// what to call a pad: the namer's answer, else its number
static const char *imguiOverlayPadName(const struct fojosRef *ref)
{
	static char buf[24];
	const char *name;

	if (!ref || ref->drive != FOJOS_REF_PAD || ref->sub < 0) {
		return NULL;
	}

	name = g_ImGuiOverlayPadNamer ? g_ImGuiOverlayPadNamer(ref->id, ref->sub) : NULL;
	if (name) {
		return name;
	}

	snprintf(buf, sizeof(buf), "pad 0x%04x", ref->sub);
	return buf;
}

static const char *imguiOverlayPadSymbol(const struct fojosRef *ref)
{
	static char buf[24];
	const char *name;

	if (!ref || ref->drive != FOJOS_REF_PAD || ref->sub < 0) {
		return NULL;
	}

	name = g_ImGuiOverlayPadSymboler ? g_ImGuiOverlayPadSymboler(ref->id, ref->sub) : NULL;
	if (name) {
		return name;
	}

	snprintf(buf, sizeof(buf), "pad 0x%04x", ref->sub);
	return buf;
}

// every pad of the running stage, until the visitor returns 0
static void imguiOverlayForEachPad(imguiOverlayPadVisitFn fn, void *ctx)
{
	const s32 numPads = imguiOverlayPadCount();

	for (s32 i = 0; i < numPads; ++i) {
		struct fojosRef ref;
		imguiOverlayPadRef(&ref, i);
		if (!fn(&ref, imguiOverlayPadName(&ref), ctx)) {
			break;
		}
	}
}
static void imguiOverlayFocusChr(struct chrdata *chr);
static void imguiOverlayFocusProp(struct prop *prop);

#define CASE_NAME(x) case x: return #x;

static const char *imguiOverlayActionName(s8 action)
{
	switch (action) {
	CASE_NAME(ACT_INIT)
	CASE_NAME(ACT_STAND)
	CASE_NAME(ACT_KNEEL)
	CASE_NAME(ACT_ANIM)
	CASE_NAME(ACT_DIE)
	CASE_NAME(ACT_DEAD)
	CASE_NAME(ACT_ARGH)
	CASE_NAME(ACT_PREARGH)
	CASE_NAME(ACT_ATTACK)
	CASE_NAME(ACT_ATTACKWALK)
	CASE_NAME(ACT_ATTACKROLL)
	CASE_NAME(ACT_SIDESTEP)
	CASE_NAME(ACT_JUMPOUT)
	CASE_NAME(ACT_RUNPOS)
	CASE_NAME(ACT_PATROL)
	CASE_NAME(ACT_GOPOS)
	CASE_NAME(ACT_SURRENDER)
	CASE_NAME(ACT_LOOKATTARGET)
	CASE_NAME(ACT_SURPRISED)
	CASE_NAME(ACT_STARTALARM)
	CASE_NAME(ACT_THROWGRENADE)
	CASE_NAME(ACT_TURNDIR)
	CASE_NAME(ACT_TEST)
	CASE_NAME(ACT_BONDINTRO)
	CASE_NAME(ACT_BONDDIE)
	CASE_NAME(ACT_BONDMULTI)
	CASE_NAME(ACT_NULL)
	CASE_NAME(ACT_BOT_ATTACKSTAND)
	CASE_NAME(ACT_BOT_ATTACKKNEEL)
	CASE_NAME(ACT_BOT_ATTACKSTRAFE)
	CASE_NAME(ACT_DRUGGEDDROP)
	CASE_NAME(ACT_DRUGGEDKO)
	CASE_NAME(ACT_DRUGGEDCOMINGUP)
	CASE_NAME(ACT_ATTACKAMOUNT)
	CASE_NAME(ACT_ROBOTATTACK)
	CASE_NAME(ACT_SKJUMP)
	CASE_NAME(ACT_PUNCH)
	CASE_NAME(ACT_CUTFIRE)
	default: return "ACT";
	}
}

static const char *imguiOverlayPropTypeName(u8 type)
{
	switch (type) {
	CASE_NAME(PROPTYPE_OBJ)
	CASE_NAME(PROPTYPE_DOOR)
	CASE_NAME(PROPTYPE_CHR)
	CASE_NAME(PROPTYPE_WEAPON)
	CASE_NAME(PROPTYPE_EYESPY)
	CASE_NAME(PROPTYPE_PLAYER)
	CASE_NAME(PROPTYPE_EXPLOSION)
	CASE_NAME(PROPTYPE_SMOKE)
	default: return "Prop";
	}
}

static const char *imguiOverlayObjTypeName(u8 type)
{
	switch (type) {
	CASE_NAME(OBJTYPE_DOOR)
	CASE_NAME(OBJTYPE_DOORSCALE)
	CASE_NAME(OBJTYPE_BASIC)
	CASE_NAME(OBJTYPE_KEY)
	CASE_NAME(OBJTYPE_ALARM)
	CASE_NAME(OBJTYPE_CCTV)
	CASE_NAME(OBJTYPE_AMMOCRATE)
	CASE_NAME(OBJTYPE_WEAPON)
	CASE_NAME(OBJTYPE_CHR)
	CASE_NAME(OBJTYPE_SINGLEMONITOR)
	CASE_NAME(OBJTYPE_MULTIMONITOR)
	CASE_NAME(OBJTYPE_HANGINGMONITORS)
	CASE_NAME(OBJTYPE_AUTOGUN)
	CASE_NAME(OBJTYPE_LINKGUNS)
	CASE_NAME(OBJTYPE_DEBRIS)
	CASE_NAME(OBJTYPE_10)
	CASE_NAME(OBJTYPE_HAT)
	CASE_NAME(OBJTYPE_GRENADEPROB)
	CASE_NAME(OBJTYPE_LINKLIFTDOOR)
	CASE_NAME(OBJTYPE_MULTIAMMOCRATE)
	CASE_NAME(OBJTYPE_SHIELD)
	CASE_NAME(OBJTYPE_TAG)
	CASE_NAME(OBJTYPE_BEGINOBJECTIVE)
	CASE_NAME(OBJTYPE_ENDOBJECTIVE)
	CASE_NAME(OBJECTIVETYPE_DESTROYOBJ)
	CASE_NAME(OBJECTIVETYPE_COMPFLAGS)
	CASE_NAME(OBJECTIVETYPE_FAILFLAGS)
	CASE_NAME(OBJECTIVETYPE_COLLECTOBJ)
	CASE_NAME(OBJECTIVETYPE_THROWOBJ)
	CASE_NAME(OBJECTIVETYPE_HOLOGRAPH)
	CASE_NAME(OBJECTIVETYPE_1F)
	CASE_NAME(OBJECTIVETYPE_ENTERROOM)
	CASE_NAME(OBJECTIVETYPE_THROWINROOM)
	CASE_NAME(OBJTYPE_22)
	CASE_NAME(OBJTYPE_BRIEFING)
	CASE_NAME(OBJTYPE_GASBOTTLE)
	CASE_NAME(OBJTYPE_RENAMEOBJ)
	CASE_NAME(OBJTYPE_PADLOCKEDDOOR)
	CASE_NAME(OBJTYPE_TRUCK)
	CASE_NAME(OBJTYPE_HELI)
	CASE_NAME(OBJTYPE_29)
	CASE_NAME(OBJTYPE_GLASS)
	CASE_NAME(OBJTYPE_SAFE)
	CASE_NAME(OBJTYPE_SAFEITEM)
	CASE_NAME(OBJTYPE_TANK)
	CASE_NAME(OBJTYPE_CAMERAPOS)
	CASE_NAME(OBJTYPE_TINTEDGLASS)
	CASE_NAME(OBJTYPE_LIFT)
	CASE_NAME(OBJTYPE_CONDITIONALSCENERY)
	CASE_NAME(OBJTYPE_BLOCKEDPATH)
	CASE_NAME(OBJTYPE_HOVERBIKE)
	CASE_NAME(OBJTYPE_END)
	CASE_NAME(OBJTYPE_HOVERPROP)
	CASE_NAME(OBJTYPE_FAN)
	CASE_NAME(OBJTYPE_HOVERCAR)
	CASE_NAME(OBJTYPE_PADEFFECT)
	CASE_NAME(OBJTYPE_CHOPPER)
	CASE_NAME(OBJTYPE_MINE)
	CASE_NAME(OBJTYPE_ESCASTEP)
	default: return "Obj";
	}
}

#undef CASE_NAME

static const char *imguiOverlayCoordString(const struct coord *coord)
{
	static char buffers[4][64];
	static u32 index = 0;
	char *buffer = buffers[index++ % 4];
	snprintf(buffer, 64, "(%.2f, %.2f, %.2f)", coord->x, coord->y, coord->z);
	return buffer;
}

static const char *imguiOverlayRoomListString(RoomNum *rooms, s32 maxRooms)
{
	static char buffer[96];
	s32 offset = 0;
	buffer[0] = '\0';

	for (s32 i = 0; i < maxRooms && rooms[i] >= 0 && offset < (s32)sizeof(buffer); ++i) {
		offset += snprintf(buffer + offset, sizeof(buffer) - offset, "%03x ", rooms[i]);
	}

	return buffer[0] ? buffer : "none";
}

static void imguiOverlayDescribeProp(struct prop *prop);

static const char *imguiOverlayHeadBodyName(s32 index);
// What to call a prop wherever it is listed - markers, the bar, registers,
// the Entities tree. A chr is its number and body. An object is its MODEL
// (the thing you see) and then whichever of a tag (the OBJ_* number an
// ailist addresses it by) or its pad tells it apart from the twenty other
// doors. PROPTYPE_* alone, which this replaced, told you nothing.
static const char *imguiOverlayEntityLabel(struct prop *prop, char *buf, size_t len)
{
	if (!prop) {
		snprintf(buf, len, "?");
		return buf;
	}

	// a free slot keeps whatever type and pointer it last had, and the Props
	// tree walks every slot once "Active props only" is off (focusing a prop
	// turns it off), so only an active prop's chr/obj is worth following
	if (!prop->active) {
		snprintf(buf, len, "%s (free)", imguiOverlayPropTypeName(prop->type));
		return buf;
	}

	if ((prop->type == PROPTYPE_CHR || prop->type == PROPTYPE_PLAYER || prop->type == PROPTYPE_EYESPY)
			&& imguiOverlayChrIsCurrent(prop->chr)) {
		// body, then the head when its slot has a name: two chrs in the same
		// suit are told apart by who is wearing it
		const char *head = imguiOverlayHeadBodyNameOrNull(prop->chr->headnum);
		char who[16];

		// a player chr is jo, whoever is wearing the suit: "jo" in the bar
		// finds her, and in co-op each player is her own jo
		if (prop->type == PROPTYPE_PLAYER) snprintf(who, sizeof(who), "jo P%d", playermgrGetPlayerNumByProp(prop) + 1);
		else snprintf(who, sizeof(who), "chr");

		if (head) snprintf(buf, len, "%s 0x%04x %s / %s", who, (u16)prop->chr->chrnum, imguiOverlayHeadBodyName(prop->chr->bodynum), head);
		else snprintf(buf, len, "%s 0x%04x %s", who, (u16)prop->chr->chrnum, imguiOverlayHeadBodyName(prop->chr->bodynum));
		return buf;
	}

	if ((prop->type == PROPTYPE_OBJ || prop->type == PROPTYPE_DOOR || prop->type == PROPTYPE_WEAPON) && prop->obj) {
		struct defaultobj *obj = prop->obj;
		const char *model = imguiModelName((u16)obj->modelnum);
		const s32 tag = objGetTagNum(obj);
		char who[40];

		if (model) snprintf(who, sizeof(who), "%s", model);
		else snprintf(who, sizeof(who), "model 0x%04x", (u16)obj->modelnum);

		if (tag >= 0) snprintf(buf, len, "%s tag 0x%02x", who, tag);
		else if (obj->pad >= 0) snprintf(buf, len, "%s pad 0x%04x", who, (u16)obj->pad);
		else snprintf(buf, len, "%s", who);
		return buf;
	}

	snprintf(buf, len, "%s", imguiOverlayPropTypeName(prop->type));
	return buf;
}

static const char *imguiOverlayHeadBodyName(s32 index)
{
	const char *name = imguiOverlayHeadBodyNameOrNull(index);
	return name ? name : "unknown";
}

bool imguiOverlayPropIsCurrent(struct prop *prop)
{
	return prop && g_Vars.props && g_Vars.maxprops > 0
		&& prop >= g_Vars.props && prop < g_Vars.props + g_Vars.maxprops;
}

bool imguiOverlayChrIsCurrent(struct chrdata *chr)
{
	return chr && chrslotIndexOf(chr) >= 0 && chr->chrnum >= 0;
}

static void imguiOverlayFocusProp(struct prop *prop)
{
	if (!imguiOverlayPropIsCurrent(prop)) {
		return;
	}

	g_ImGuiOverlayFocusProp = prop;
	g_ImGuiOverlayShowActivePropsOnly = false;
	g_ImGuiOverlayPropFilter = 0;
	g_ImGuiOverlayObjFilter = 0;
	g_ImGuiOverlayPropTextFilter.Clear();
}

static void imguiOverlayFocusChr(struct chrdata *chr)
{
	if (!imguiOverlayChrIsCurrent(chr)) {
		return;
	}

	g_ImGuiOverlayFocusChr = chr;
	g_ImGuiOverlayChrTextFilter.Clear();
}

void imguiOverlayFocusTextureId(s32 textureId)
{
	if (textureId < 0 || textureId > 0xffff) {
		return;
	}

	g_ImGuiOverlayTextureProbeId = textureId;
	fojosOpenWindow("Textures", false);
}

static void imguiOverlayPropJumpLine(const char *label, struct prop *prop)
{
	char text[96];
	if (!imguiOverlayPropIsCurrent(prop)) {
		return;
	}

	snprintf(text, sizeof(text), "%s: %p", label, prop);
	if (ImGui::Selectable(text, false, ImGuiSelectableFlags_AllowDoubleClick)
			&& ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
		imguiOverlayFocusProp(prop);
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Double-click to show this prop in Props");
	}
}

static void imguiOverlayChrJumpLine(const char *label, struct chrdata *chr)
{
	char text[96];
	if (!imguiOverlayChrIsCurrent(chr)) {
		return;
	}

	snprintf(text, sizeof(text), "%s: %p", label, chr);
	if (ImGui::Selectable(text, false, ImGuiSelectableFlags_AllowDoubleClick)
			&& ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
		imguiOverlayFocusChr(chr);
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Double-click to show this character in Characters");
	}
}

static void imguiOverlayDescribeProjectile(struct projectile *projectile)
{
	ImGui::Text("Drop type: 0x%04x", (u16)projectile->droptype);
	ImGui::Text("Flags: 0x%08x", projectile->flags);
	ImGui::Text("Velocity: %s", imguiOverlayCoordString(&projectile->speed));
	ImGui::Text("Flight time: %d", projectile->flighttime240);
}

// ---------------------------------------------------------------------------
// Inspector pieces (c-entity-inspector). Flag words as named bits with a
// checkbox each - read first, edit second; a bit with no name in
// imgui_flagnames.h still shows as hex. Ailist assignment from the loaded
// setup's list table and the global one, by id. Nearest pad off the pad:
// drive, since a chr does not remember the pad it spawned on.

static void imguiOverlayFlagWord(const char *label, u32 *word, const struct imguiFlagName *names, s32 count, bool editable)
{
	char title[64];
	snprintf(title, sizeof(title), "%s: 0x%08x", label, *word);

	if (!ImGui::TreeNode(label, "%s", title)) {
		return;
	}

	u32 named = 0;
	for (s32 i = 0; i < count; ++i) {
		bool on = (*word & names[i].bit) != 0;
		named |= names[i].bit;
		char id[80];
		snprintf(id, sizeof(id), "%s##%s%08x", names[i].name, label, names[i].bit);
		const bool dim = !on;
		if (dim) ImGui::PushStyleColor(ImGuiCol_Text, imguiOverlayColourDim());
		if (ImGui::Checkbox(id, &on) && editable) {
			if (on) *word |= names[i].bit; else *word &= ~names[i].bit;
		}
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("0x%08x", names[i].bit);
		if (dim) ImGui::PopStyleColor();
	}

	const u32 unnamed = *word & ~named;
	if (unnamed) {
		ImGui::TextDisabled("unnamed bits: 0x%08x", unnamed);
	}

	ImGui::TreePop();
}

static void imguiOverlayFlagWord16(const char *label, u16 *word, const struct imguiFlagName *names, s32 count, bool editable)
{
	u32 w = *word;
	imguiOverlayFlagWord(label, &w, names, count, editable);
	*word = (u16)w;
}

static void imguiOverlayFlagWord8(const char *label, u8 *word, const struct imguiFlagName *names, s32 count, bool editable)
{
	u32 w = *word;
	imguiOverlayFlagWord(label, &w, names, count, editable);
	*word = (u8)w;
}

// combo over every ailist id the stage can run: the setup's table first,
// then the globals. Returns the picked id or -1.
// The current stage's setup source basename ("setupame", "mp_setupame"),
// the key the generated ailist names are filed under: the stage's setup
// file is "UsetupameZ", so strip the U and the Z. Empty for a setup the
// tree does not know, in which case its lists show as hex, as before.
static const char *imguiOverlayStageSetupKey(void)
{
	static char key[48];
	static s32 keyStage = -1;

	if (keyStage == g_StageIndex) {
		return key;
	}

	keyStage = g_StageIndex;
	key[0] = '\0';

	if (g_StageIndex >= 0 && g_StageIndex < kFojoStageTableLen) {
		const s32 setupId = (s32)g_Stages[g_StageIndex].setupfileid;
		const char *name = imguiOverlayFileName(setupId);
		if (name && name[0] == 'U') {
			size_t n = strlen(name + 1);
			if (n > 0 && name[n] == 'Z') n--;
			if (n >= sizeof(key)) n = sizeof(key) - 1;
			memcpy(key, name + 1, n);
			key[n] = '\0';
		}
	}

	return key;
}

// "0x0404 INIT_HOVERCAR" for a list with a name, "0x0404" without. A stage
// list is looked up under the stage's setup, a global one under "".
static void imguiOverlayAilistLabel(s32 id, bool global, char *buf, size_t len)
{
	const char *name = id >= 0 ? imguiAilistName(global ? "" : imguiOverlayStageSetupKey(), (unsigned int)id) : NULL;
	if (name) snprintf(buf, len, "0x%04x %s", id, name);
	else if (id >= 0) snprintf(buf, len, "0x%04x", id);
	else snprintf(buf, len, "none");
}

static s32 imguiOverlayAilistPicker(const char *label, s32 currentId)
{
	char current[96];
	s32 picked = -1;

	// stage ids live at 0x0400 and up, globals below; a list the setup
	// does not have is looked up as a global
	bool currentGlobal = true;
	if (g_StageSetup.ailists) {
		for (s32 i = 0; g_StageSetup.ailists[i].list != NULL; ++i) {
			if (g_StageSetup.ailists[i].id == currentId) { currentGlobal = false; break; }
		}
	}
	imguiOverlayAilistLabel(currentId, currentGlobal, current, sizeof(current));

	if (!ImGui::BeginCombo(label, current)) {
		return -1;
	}

	if (g_StageSetup.ailists) {
		for (s32 i = 0; g_StageSetup.ailists[i].list != NULL; ++i) {
			char item[96];
			imguiOverlayAilistLabel(g_StageSetup.ailists[i].id, false, item, sizeof(item));
			if (ImGui::Selectable(item, g_StageSetup.ailists[i].id == currentId)) picked = g_StageSetup.ailists[i].id;
		}
		ImGui::Separator();
	}

	for (s32 i = 0; g_GlobalAilists[i].list != NULL; ++i) {
		char item[96];
		imguiOverlayAilistLabel(g_GlobalAilists[i].id, true, item, sizeof(item));
		if (ImGui::Selectable(item, g_GlobalAilists[i].id == currentId)) picked = g_GlobalAilists[i].id;
	}

	ImGui::EndCombo();
	return picked;
}

static void imguiOverlayNearestPadLine(const struct coord *pos)
{
	const s32 numPads = imguiOverlayPadCount();
	if (numPads <= 0 || !pos) return;

	struct fojosRef ref;
	memset(&ref, 0, sizeof(ref));
	ref.drive = FOJOS_REF_PAD;
	ref.owner = -1;
	ref.id = g_Vars.stagenum;
	ref.via = -1;

	s32 best = -1;
	f32 bestd = 1e30f;
	for (s32 i = 0; i < numPads; ++i) {
		struct pad pad;
		ref.sub = i;
		if (!imguiOverlayPadUnpack(&ref, &pad)) continue;
		const f32 dx = pad.pos.x - pos->x, dy = pad.pos.y - pos->y, dz = pad.pos.z - pos->z;
		const f32 d = dx * dx + dy * dy + dz * dz;
		if (d < bestd) { bestd = d; best = i; }
	}

	if (best < 0) return;
	ref.sub = best;
	const char *name = imguiOverlayPadName(&ref);
	ImGui::Text("Nearest pad: %s (%.0f)", name ? name : "?", sqrtf(bestd));
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Double-click: select it in the Stage panel");
	if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
		g_ImGuiOverlayPadSel = best;
		g_ImGuiOverlayPadFilter.Clear();
		g_ImGuiOverlayOpenPads = true;
		g_ImGuiOverlayShowStage = true;
		imguiOverlayBringFlagToCurrentWorkspace(&g_ImGuiOverlayShowStage);
	}
}

static void imguiOverlayDescribeObj(struct defaultobj *obj)
{
	ImGui::Text("Type: %s (0x%02x)", imguiOverlayObjTypeName(obj->type), obj->type);
	ImGui::Text("Model: 0x%04x", (u16)obj->modelnum);
	ImGui::Text("Pad: 0x%04x", (u16)obj->pad);
	if (obj->prop) imguiOverlayNearestPadLine(&obj->prop->pos);
	imguiOverlayFlagWord("Flags", &obj->flags, g_ImGuiObjFlagNames, (s32)(sizeof(g_ImGuiObjFlagNames) / sizeof(g_ImGuiObjFlagNames[0])), true);
	imguiOverlayFlagWord("Flags 2", &obj->flags2, g_ImGuiObjFlag2Names, (s32)(sizeof(g_ImGuiObjFlag2Names) / sizeof(g_ImGuiObjFlag2Names[0])), true);
	imguiOverlayFlagWord("Flags 3", &obj->flags3, g_ImGuiObjFlag3Names, (s32)(sizeof(g_ImGuiObjFlag3Names) / sizeof(g_ImGuiObjFlag3Names[0])), true);
	imguiOverlayFlagWord("Hidden", &obj->hidden, g_ImGuiObjHFlagNames, (s32)(sizeof(g_ImGuiObjHFlagNames) / sizeof(g_ImGuiObjHFlagNames[0])), true);
	ImGui::Text("Hidden 2: 0x%02x", obj->hidden2);
	ImGui::Text("Damage: %d/%d", obj->damage, obj->maxdamage);

	// a plain object has no ailist; the ones that do (chopper, truck,
	// hovercar) carry it on their own struct and hold with the global
	// pause only (Runtime > Ailists paused)

	if ((obj->hidden & OBJHFLAG_PROJECTILE) && obj->projectile) {
		if (ImGui::TreeNode(obj->projectile, "Projectile (%p)", obj->projectile)) {
			imguiOverlayDescribeProjectile(obj->projectile);
			ImGui::TreePop();
		}
	}
}

static void imguiOverlayDescribeWeapon(struct weaponobj *weapon)
{
	ImGui::Text("Gun num: 0x%02x", weapon->weaponnum);
	ImGui::Text("Gun func: 0x%02x", weapon->gunfunc);
	ImGui::Text("Fade out timer: %d", weapon->fadeouttimer60);
	ImGui::Text("Timer: %d", weapon->timer240);
}

static void imguiOverlayDescribeHand(struct hand *hand)
{
	ImGui::Text("Gun num: 0x%02x", hand->gset.weaponnum);
	ImGui::Text("Gun func: 0x%02x", hand->gset.weaponfunc);
	ImGui::Text("Mode: 0x%02x -> 0x%02x", hand->mode, hand->modenext);
	ImGui::Text("In use: %s", hand->inuse ? "yes" : "no");
	ImGui::Text("Firing: %s", hand->firing ? "yes" : "no");
	ImGui::Text("Aim pos: %s", imguiOverlayCoordString(&hand->aimpos));
	ImGui::Text("Hit pos: %s", imguiOverlayCoordString(&hand->hitpos));
}

static bool imguiOverlayPlayerIsCurrent(struct player *player)
{
	if (!player) {
		return false;
	}

	for (s32 i = 0; i < MAX_PLAYERS; ++i) {
		if (g_Vars.players[i] == player) {
			return true;
		}
	}

	return false;
}

bool imguiOverlayCanAimInspect(void)
{
	return g_Vars.currentplayer
		&& g_Vars.tickmode == TICKMODE_NORMAL
		&& imguiOverlayPlayerIsCurrent(g_Vars.currentplayer)
		&& imguiOverlayPropIsCurrent(g_Vars.currentplayer->prop)
		&& g_Rooms
		&& g_Vars.roomcount > 0
		&& g_Vars.currentplayer->cam_room >= 0
		&& g_Vars.currentplayer->cam_room < g_Vars.roomcount
		// propFindAimingAt() transforms through this, and on the first
		// frames of a stage nothing has set it yet
		&& camGetProjectionMtxF() != NULL;
}

static void imguiOverlayDescribePlayer(struct player *player)
{
	if (!imguiOverlayPlayerIsCurrent(player)) {
		ImGui::TextUnformatted("Player is no longer available");
		return;
	}

	ImGui::Text("Camera pos: %s", imguiOverlayCoordString(&player->cam_pos));
	ImGui::Text("Camera look: %s", imguiOverlayCoordString(&player->cam_look));
	ImGui::Text("Camera room: 0x%03x", (u32)player->cam_room);
	ImGui::Text("Health: %.3f", player->bondhealth);
	ImGui::Text("Shield: %.3f", player->apparentarmour);
	ImGui::Text("Dead: %s", player->isdead ? "yes" : "no");

	if (imguiOverlayPropIsCurrent(player->prop)) {
		ImGui::Separator();
		imguiOverlayPropJumpLine("Prop", player->prop);
		if (ImGui::TreeNode(player->prop, "Prop details (%p)", player->prop)) {
			imguiOverlayDescribeProp(player->prop);
			ImGui::TreePop();
		}
	}

	ImGui::Separator();
	if (ImGui::TreeNode("Right hand")) {
		imguiOverlayDescribeHand(&player->hands[HAND_RIGHT]);
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("Left hand")) {
		imguiOverlayDescribeHand(&player->hands[HAND_LEFT]);
		ImGui::TreePop();
	}
}

static void imguiOverlayDescribeChr(struct chrdata *chr)
{
	if (!imguiOverlayChrIsCurrent(chr)) {
		ImGui::TextUnformatted("Character is no longer available");
		return;
	}

	ImGui::Text("Number: 0x%04x", (u16)chr->chrnum);
	ImGui::Text("Body: 0x%04x %s", (u16)chr->bodynum, imguiOverlayHeadBodyName(chr->bodynum));
	ImGui::Text("Head: 0x%04x %s", (u16)chr->headnum, imguiOverlayHeadBodyName(chr->headnum));
	ImGui::Text("Team: 0x%02x", chr->team);
	ImGui::Text("Tude: 0x%02x", chr->tude);
	ImGui::Text("Action: %s (0x%02x)", imguiOverlayActionName(chr->actiontype), (u8)chr->actiontype);
	ImGui::Text("Damage: %.3f", chr->damage);
	ImGui::Text("Shield: %.3f", chr->cshield);
	if (chr->prop) imguiOverlayNearestPadLine(&chr->prop->pos);
	imguiOverlayFlagWord("Flags", &chr->flags, g_ImGuiChrFlag0Names, (s32)(sizeof(g_ImGuiChrFlag0Names) / sizeof(g_ImGuiChrFlag0Names[0])), true);
	imguiOverlayFlagWord("Flags 2", &chr->flags2, g_ImGuiChrFlag1Names, (s32)(sizeof(g_ImGuiChrFlag1Names) / sizeof(g_ImGuiChrFlag1Names[0])), true);
	imguiOverlayFlagWord("Hidden", &chr->hidden, g_ImGuiChrHFlagNames, (s32)(sizeof(g_ImGuiChrHFlagNames) / sizeof(g_ImGuiChrHFlagNames[0])), true);
	imguiOverlayFlagWord16("Hidden 2", &chr->hidden2, g_ImGuiChrH2FlagNames, (s32)(sizeof(g_ImGuiChrH2FlagNames) / sizeof(g_ImGuiChrH2FlagNames[0])), true);
	imguiOverlayFlagWord("Chr flags", &chr->chrflags, g_ImGuiChrCFlagNames, (s32)(sizeof(g_ImGuiChrCFlagNames) / sizeof(g_ImGuiChrCFlagNames[0])), true);

	{
		bool isGlobal = false;
		const s32 id = chr->ailist ? chraiGetListIdByList(chr->ailist, &isGlobal) : -1;
		const s32 picked = imguiOverlayAilistPicker("Ailist##chr", id);
		if (picked >= 0) {
			u8 *list = ailistFindById(picked);
			if (list) { chr->ailist = list; chr->aioffset = 0; }
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Restart##chrai")) chr->aioffset = 0;
		ImGui::SameLine();
		ImGui::TextDisabled("at 0x%04x", chr->aioffset);

		const s32 shot = imguiOverlayAilistPicker("Shot list##chr", chr->aishotlist);
		if (shot >= 0) chr->aishotlist = (s16)shot;
		ImGui::SameLine();
		if (ImGui::SmallButton("none##shot")) chr->aishotlist = -1;

		bool held = chr->aipaused != 0;
		if (ImGui::Checkbox("Hold this chr's list", &held)) chr->aipaused = held ? 1 : 0;
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("chrTick skips chraiExecute for this chr while set.\n"
					"Its current action still finishes; only new orders stop.");
		}
	}

	for (s32 handIndex = 0; handIndex < 3; ++handIndex) {
		if (imguiOverlayPropIsCurrent(chr->weapons_held[handIndex])) {
			const char *label = handIndex == HAND_RIGHT ? "Right hand prop"
				: handIndex == HAND_LEFT ? "Left hand prop" : "Hat prop";
			if (g_ImGuiOverlayExpandLatch) {
				ImGui::SetNextItemOpen(g_ImGuiOverlayExpandValue);
			}
			const bool open = ImGui::TreeNode(chr->weapons_held[handIndex], "%s (%p)", label,
						chr->weapons_held[handIndex]);
			if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
				imguiOverlayFocusProp(chr->weapons_held[handIndex]);
			}
			if (open) {
				imguiOverlayDescribeProp(chr->weapons_held[handIndex]);
				ImGui::TreePop();
			}
		}
	}
}

static void imguiOverlayDescribeProp(struct prop *prop)
{
	if (!imguiOverlayPropIsCurrent(prop)) {
		ImGui::TextUnformatted("Prop is no longer available");
		return;
	}

	ImGui::TextUnformatted(prop->active ? "Active" : "Inactive");
	ImGui::Text("Type: %s (0x%02x)", imguiOverlayPropTypeName(prop->type), prop->type);
	ImGui::Text("Flags: 0x%02x", prop->flags);
	ImGui::Text("Position: %s", imguiOverlayCoordString(&prop->pos));
	ImGui::Text("Rooms: %s", imguiOverlayRoomListString(prop->rooms, 8));

	if (!prop->active) {
		return;
	}

	if ((prop->type == PROPTYPE_OBJ || prop->type == PROPTYPE_DOOR || prop->type == PROPTYPE_WEAPON) && prop->obj) {
		if (g_ImGuiOverlayExpandLatch) {
			ImGui::SetNextItemOpen(g_ImGuiOverlayExpandValue);
		}
		if (ImGui::TreeNode(prop->obj, "%s (%p)", imguiOverlayObjTypeName(prop->obj->type), prop->obj)) {
			imguiOverlayDescribeObj(prop->obj);
			ImGui::TreePop();
		}
	}

	if ((prop->type == PROPTYPE_CHR || prop->type == PROPTYPE_PLAYER || prop->type == PROPTYPE_EYESPY)
			&& imguiOverlayChrIsCurrent(prop->chr)) {
		if (g_ImGuiOverlayExpandLatch) {
			ImGui::SetNextItemOpen(g_ImGuiOverlayExpandValue);
		}
		imguiOverlayChrJumpLine("Chr", prop->chr);
		if (ImGui::TreeNode(prop->chr, "Chr (%p)", prop->chr)) {
			imguiOverlayDescribeChr(prop->chr);
			ImGui::TreePop();
		}
	} else if (prop->type == PROPTYPE_WEAPON && prop->weapon) {
		if (g_ImGuiOverlayExpandLatch) {
			ImGui::SetNextItemOpen(g_ImGuiOverlayExpandValue);
		}
		if (ImGui::TreeNode(prop->weapon, "Weapon (%p)", prop->weapon)) {
			imguiOverlayDescribeWeapon(prop->weapon);
			ImGui::TreePop();
		}
	}
}

static bool imguiOverlayPropPassesFilters(struct prop *prop)
{
	return imguiOverlayPropIsCurrent(prop)
		&& (!g_ImGuiOverlayPropFilter || prop->type == g_ImGuiOverlayPropFilter)
		&& (!g_ImGuiOverlayObjFilter || (prop->active && (prop->type == PROPTYPE_OBJ || prop->type == PROPTYPE_DOOR
				|| prop->type == PROPTYPE_WEAPON) && prop->obj && prop->obj->type == g_ImGuiOverlayObjFilter));
}

static bool imguiOverlayPropPassesTextFilter(struct prop *prop, s32 index)
{
	char text[256];
	const char *objTypeName = "";
	s32 objType = 0;
	s32 chrNum = -1;

	if (prop->active && (prop->type == PROPTYPE_OBJ || prop->type == PROPTYPE_DOOR || prop->type == PROPTYPE_WEAPON) && prop->obj) {
		objTypeName = imguiOverlayObjTypeName(prop->obj->type);
		objType = prop->obj->type;
	}

	if (prop->active && (prop->type == PROPTYPE_CHR || prop->type == PROPTYPE_PLAYER || prop->type == PROPTYPE_EYESPY)
			&& imguiOverlayChrIsCurrent(prop->chr)) {
		chrNum = prop->chr->chrnum;
	}

	snprintf(text, sizeof(text), "%s %d %p type:%02x flags:%02x obj:%s objtype:%02x chr:%04x pos:%.2f %.2f %.2f rooms:%s",
			imguiOverlayPropTypeName(prop->type), index, prop, prop->type, prop->flags,
			objTypeName, objType, (u16)chrNum, prop->pos.x, prop->pos.y, prop->pos.z,
			imguiOverlayRoomListString(prop->rooms, 8));

	return g_ImGuiOverlayPropTextFilter.PassFilter(text);
}

static bool imguiOverlayChrPassesTextFilter(struct chrdata *chr, s32 index)
{
	char text[256];
	if (!imguiOverlayChrIsCurrent(chr)) {
		return false;
	}

	snprintf(text, sizeof(text), "slot:%d chr:%04x %p body:%04x %s head:%04x %s team:%02x tude:%02x action:%s actionid:%02x damage:%.3f shield:%.3f",
			index, (u16)chr->chrnum, chr, (u16)chr->bodynum, imguiOverlayHeadBodyName(chr->bodynum),
			(u16)chr->headnum, imguiOverlayHeadBodyName(chr->headnum),
			chr->team, chr->tude, imguiOverlayActionName(chr->actiontype),
			(u8)chr->actiontype, chr->damage, chr->cshield);

	return g_ImGuiOverlayChrTextFilter.PassFilter(text);
}

/**
 * Right-click menu shared by the Props and Characters lists.
 *
 * Attaches to whatever item was drawn last, so call it immediately after the
 * TreeNode and before its children. Either argument may be NULL; a prop that
 * carries a chr gets the character entries too.
 */
static void imguiOverlayDrawEntityContextMenu(struct prop *prop, struct chrdata *chr)
{
	char buf[64];

	if (!chr && prop && (prop->type == PROPTYPE_CHR || prop->type == PROPTYPE_PLAYER)
			&& imguiOverlayChrIsCurrent(prop->chr)) {
		chr = prop->chr;
	}

	if (!ImGui::BeginPopupContextItem()) {
		return;
	}

	if (chr && imguiOverlayChrIsCurrent(chr)) {
		ImGui::SeparatorText("Character");

		for (s32 i = 0; i < g_ImGuiOverlayChrActionCount; ++i) {
			if (ImGui::MenuItem(g_ImGuiOverlayChrActions[i].label)) {
				g_ImGuiOverlayChrActions[i].run(chr);
			}
		}

		if (ImGui::MenuItem("Show in Characters")) {
			imguiOverlayFocusChr(chr);
		}

		if (chr->prop && imguiOverlayPropIsCurrent(chr->prop)
				&& ImGui::MenuItem("Show its prop")) {
			imguiOverlayFocusProp(chr->prop);
		}

		if (ImGui::MenuItem("Copy chrnum")) {
			snprintf(buf, sizeof(buf), "0x%04x", (u32)(u16)chr->chrnum);
			ImGui::SetClipboardText(buf);
		}

		if (ImGui::MenuItem("Copy chr pointer")) {
			snprintf(buf, sizeof(buf), "%p", (void *)chr);
			ImGui::SetClipboardText(buf);
		}
	}

	if (prop && imguiOverlayPropIsCurrent(prop)) {
		ImGui::SeparatorText("Prop");

		if (ImGui::MenuItem("Show in Props")) {
			imguiOverlayFocusProp(prop);
		}

		if (ImGui::MenuItem("Copy prop pointer")) {
			snprintf(buf, sizeof(buf), "%p", (void *)prop);
			ImGui::SetClipboardText(buf);
		}
	}

	ImGui::EndPopup();
}

static void imguiOverlayDrawPropNode(struct prop *prop, s32 index)
{
	if (!imguiOverlayPropPassesFilters(prop) || !imguiOverlayPropPassesTextFilter(prop, index)) {
		return;
	}

	const bool focus = prop == g_ImGuiOverlayFocusProp;
	if (g_ImGuiOverlayExpandLatch || focus) {
		ImGui::SetNextItemOpen(focus ? true : g_ImGuiOverlayExpandValue);
	}

	char nodeLabel[80];
	imguiOverlayEntityLabel(prop, nodeLabel, sizeof(nodeLabel));
	const bool open = ImGui::TreeNode(prop, "%s  #%d (%p)", nodeLabel, index, prop);

	imguiOverlayDrawEntityContextMenu(prop, NULL);

	if (open) {
		if (focus) {
			ImGui::SetScrollHereY(0.25f);
			g_ImGuiOverlayFocusProp = NULL;
		}
		imguiOverlayDescribeProp(prop);
		ImGui::TreePop();
	}
	if (focus && g_ImGuiOverlayFocusProp) {
		ImGui::SetScrollHereY(0.25f);
		g_ImGuiOverlayFocusProp = NULL;
	}
}

static void imguiOverlayDrawRuntimePanel(void)
{
	ImGui::Text("Stage: 0x%02x", (unsigned int)g_StageNum);
	imguiOverlaySection("Runtime/stage");
	ImGui::Text("Window: %ux%u", gfx_current_window_dimensions.width,
			gfx_current_window_dimensions.height);
	imguiOverlaySection("Runtime/view");
	ImGui::Text("Framebuffers: %s", gfx_framebuffers_enabled ? "enabled" : "disabled");
	{
		bool paused = chraiIsPaused() != 0;
		if (paused) {
			ImGui::PushStyleColor(ImGuiCol_Text, imguiOverlayColourWarn());
		}
		if (ImGui::Checkbox("Ailists paused", &paused)) {
			chraiSetPaused(paused ? 1 : 0);
		}
		if (chraiIsPaused()) {
			ImGui::PopStyleColor();
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("No chr or object advances its ailist while set (chraiExecute).\n"
					"Everything else ticks. A chr mid-action finishes the action.");
		}
	}
	imguiOverlaySection("Runtime/editor");
	ImGui::SeparatorText("Time");
	ImGui::Text("Level frame: %d", g_Vars.lvframenum);
	ImGui::Text("Level tick: %d (60 Hz), %d (240 Hz)",
			g_Vars.lvframe60, g_Vars.lvframe240);
	ImGui::Text("Frame time: %.2f (60 Hz), %.2f (240 Hz)",
			g_Vars.diffframe60f, g_Vars.diffframe240f);
	ImGui::Text("Lost time: %d (60 Hz), %d (240 Hz)",
			g_Vars.lostframetime60t, g_Vars.lostframetime240t);
}

static void imguiOverlayDrawMemoryPanel(void)
{
	ImGui::Text("Emulated heap: %u MiB", g_OsMemSize / (1024 * 1024));
	ImGui::Text("Stage pool free: %u KiB", mempGetStageFree() / 1024);
}

static void imguiOverlayDrawStagePanel(void)
{
	ImGui::Text("Stage: 0x%02x, table index: 0x%02x",
			(unsigned int)g_Vars.stagenum, (unsigned int)g_StageIndex);
	if (g_StageIndex >= 0 && g_StageIndex < kFojoStageTableLen) {
		const s32 setupId = (s32)g_Stages[g_StageIndex].setupfileid;
		const char *setupName = imguiOverlayFileName(setupId);
		ImGui::Text("Setup: %s", setupName ? setupName : "unregistered");
	}
	ImGui::Text("Rooms: %d", g_Vars.roomcount);

	imguiOverlaySection("Stage/geometry");

	// The bg itself (bg.c): off skips the rooms' display lists and nothing
	// else - props, chrs and the portal walk carry on. With tiles on, the
	// level is its collision mesh, for prototyping one.
	{
		bool bg = g_BgRenderEnabled != 0;
		if (ImGui::Checkbox("render bg", &bg)) g_BgRenderEnabled = bg ? 1 : 0;
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Off: the room geometry is not drawn. Props, chrs and the sky still are,\n"
					"and rooms still load and walk, so tiles keep culling to what is on screen.");
		}
	}

	// What actually made it into memory, and where the player is standing. A
	// level that draws as a void is one of these three numbers being wrong,
	// and they are not otherwise visible from inside the game.
	if (g_BgRoomsRefused > 0) {
		ImGui::PushStyleColor(ImGuiCol_Text, imguiOverlayColourBad());
		ImGui::Text("Loaded: %d   refused: %d", g_BgRoomsLoaded, g_BgRoomsRefused);
		ImGui::PopStyleColor();

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("bgLoadRoom turned rooms away. The log says which and why.");
		}
	} else {
		ImGui::Text("Loaded: %d   refused: 0", g_BgRoomsLoaded);
	}

	{
		struct prop *pprop = g_Vars.currentplayer ? g_Vars.currentplayer->prop : NULL;
		s32 room = pprop ? pprop->rooms[0] : -1;

		if (room > 0 && room < g_Vars.roomcount) {
			ImGui::Text("Player room: %d", room);
		} else {
			ImGui::PushStyleColor(ImGuiCol_Text, imguiOverlayColourWarn());
			ImGui::Text("Player room: %d", room);
			ImGui::PopStyleColor();

			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Room 0 is outside the geometry, and -1 is no player.\n"
						"Nothing draws from there, however well the rooms loaded.");
			}
		}
	}

	// A terrain stage (game/terrain.c): what it is holding, and how close it
	// sits to the sizes the engine was built around. Every one of these has
	// been a crash or a torn picture at 2 km, so they are on screen.
	{
		struct terrainreport tr;
		terrainGetReport(&tr);

		if (tr.rooms > 0 && ImGui::CollapsingHeader("Terrain", ImGuiTreeNodeFlags_DefaultOpen)) {
			const ImVec4 warn(1.0f, 0.8f, 0.35f, 1.0f);
			struct player *pl = g_Vars.currentplayer;
			struct prop *pprop = pl ? pl->prop : NULL;

			ImGui::Text("Map: %d m across, %d m cells, %d m chunks",
					tr.width / 100, tr.cell / 100, tr.chunk / 100);
			ImGui::Text("Rooms: %d   portals: %d", tr.rooms, tr.portals);

			if (pprop) {
				const float fromx = fabsf(pprop->pos.x);
				const float fromz = fabsf(pprop->pos.z);
				const bool past = fromx > 32767.0f || fromz > 32767.0f;

				ImGui::Text("Player: %.0f %.0f %.0f", pprop->pos.x, pprop->pos.y, pprop->pos.z);
				ImGui::Text("Home room: %d   ground: %.0f",
						terrainFindRoom(pprop->pos.x, pprop->pos.z), pl->vv_manground);

				if (pl->vv_manground <= -30000.0f) {
					ImGui::SameLine();
					ImGui::TextColored(warn, "no ground");
				}

				ImGui::Text("From centre: x %.0f  z %.0f", fromx, fromz);

				if (past) {
					ImGui::SameLine();
					ImGui::TextColored(warn, "past 32767");

					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Out here a 16-bit position no longer holds where things are.\n"
								"Anything drawn or stored in whole world units wraps round.");
					}
				}

				if (tr.clouds) {
					const float above = tr.cloudsy - pl->cam_pos.y;

					if (above > 0.0f) {
						ImGui::Text("Clouds: %.0f, %.0f above the camera", tr.cloudsy, above);
					} else {
						ImGui::TextColored(warn, "Clouds: %.0f, %.0f below the camera", tr.cloudsy, -above);
					}
				}
			}

			ImGui::Text("On screen: %d rooms", tr.roomsonscreen);

			if (tr.drawslots >= tr.drawslotlimit) {
				ImGui::TextColored(warn, "Draw slots: %d of %d", tr.drawslots, tr.drawslotlimit);
			} else {
				ImGui::Text("Draw slots: %d of %d", tr.drawslots, tr.drawslotlimit);
			}

			if (tr.queuehigh >= tr.queuelimit - 1) {
				ImGui::TextColored(warn, "Portal queue: most %d of %d", tr.queuehigh, tr.queuelimit);
			} else {
				ImGui::Text("Portal queue: most %d of %d", tr.queuehigh, tr.queuelimit);
			}

			ImGui::Text("Tiles made: %d rooms, %.1f MB", tr.roomswithtiles, tr.tilebytes / 1048576.0f);

			if (tr.bakedabove > 0) {
				ImGui::TextColored(warn, "Baked boxes: %d, %d taller than the rooms", tr.baked, tr.bakedabove);
			} else if (tr.baked > 0) {
				ImGui::Text("Baked boxes: %d", tr.baked);
			}

			if (tr.bakedshapes > 0) {
				ImGui::Text("Fused: %d boxes in %d shapes, biggest %d", tr.bakedfused, tr.bakedshapes, tr.bakedbiggest);
			}
			ImGui::Text("Tile view meshes: %d rooms, %.1f MB", tr.meshes, tr.meshbytes / 1048576.0f);
		}
	}

	// Pads, off the pad: drive. Live only: the drive reads the running stage's
	// pad file through padUnpack, and there are no names in the rom - the
	// PAD_<STAGE>_<HEX> the drive shows is the symbol src/setups compiles
	// against, synthesized the way mkpads does.
	{
		const s32 numPads = imguiOverlayPadCount();

		if (g_ImGuiOverlayOpenPads) {
			ImGui::SetNextItemOpen(true);
			g_ImGuiOverlayOpenPads = false;
		}

		if (numPads >= 0 && ImGui::TreeNode("Pads", "Pads (%d)", numPads)) {
			g_ImGuiOverlayPadFilter.Draw("Filter##pads", 180.0f);
			ImGui::SameLine();
			if (ImGui::SmallButton("Clear##pads")) {
				g_ImGuiOverlayPadFilter.Clear();
				g_ImGuiOverlayPadSel = -1;
			}

			if (ImGui::BeginChild("Stage pads", ImVec2(0.0f, 320.0f), ImGuiChildFlags_Borders)) {
				if (ImGui::BeginTable("Stage pad table", 7,
						ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY)) {
					ImGui::TableSetupColumn("Pad", ImGuiTableColumnFlags_WidthFixed, 130.0f);
					ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, 120.0f);
					ImGui::TableSetupColumn("Room", ImGuiTableColumnFlags_WidthFixed, 52.0f);
					ImGui::TableSetupColumn("Lift", ImGuiTableColumnFlags_WidthFixed, 36.0f);
					ImGui::TableSetupColumn("Flags", ImGuiTableColumnFlags_WidthFixed, 64.0f);
					ImGui::TableSetupColumn("Pos", ImGuiTableColumnFlags_WidthStretch);
					ImGui::TableSetupColumn("Look", ImGuiTableColumnFlags_WidthStretch);
					ImGui::TableHeadersRow();

					struct fojosRef ref;
					memset(&ref, 0, sizeof(ref));
					ref.drive = FOJOS_REF_PAD;
					ref.owner = -1;
					ref.id = g_Vars.stagenum;
					ref.via = -1;

					for (s32 padnum = 0; padnum < numPads; ++padnum) {
						struct pad pad;
						char label[48];
						char named[64];
						const char *symbol;
						const char *name;

						ref.sub = padnum;
						symbol = imguiOverlayPadSymbol(&ref);
						snprintf(label, sizeof(label), "%s", symbol ? symbol : "?");
						// the name is the sidecar name when there is one, else the symbol
						name = imguiOverlayPadName(&ref);
						named[0] = '\0';
						if (name && symbol && strcmp(name, symbol) != 0) {
							snprintf(named, sizeof(named), "%s", name);
						}

						if (!g_ImGuiOverlayPadFilter.PassFilter(label)
								&& !(named[0] && g_ImGuiOverlayPadFilter.PassFilter(named))) {
							char num[16];
							snprintf(num, sizeof(num), "%d", padnum);
							if (!g_ImGuiOverlayPadFilter.PassFilter(num)) {
								continue;
							}
						}

						if (!imguiOverlayPadUnpack(&ref, &pad)) {
							continue;
						}

						ImGui::TableNextRow();
						ImGui::TableSetColumnIndex(0);
						{
							const bool selected = g_ImGuiOverlayPadSel == padnum;
							if (ImGui::Selectable(label, selected, ImGuiSelectableFlags_SpanAllColumns)) {
								g_ImGuiOverlayPadSel = selected ? -1 : padnum;
							}
							if (selected) {
								ImGui::SetItemDefaultFocus();
							}
						}
						ImGui::TableSetColumnIndex(1);
						if (named[0]) {
							ImGui::TextUnformatted(named);
						} else {
							ImGui::TextDisabled("-");
						}
						ImGui::TableSetColumnIndex(2);
						imguiOverlayTextMono("%d", pad.room);
						ImGui::TableSetColumnIndex(3);
						if (pad.liftnum) {
							imguiOverlayTextMono("%d", pad.liftnum);
						} else {
							ImGui::TextDisabled("-");
						}
						ImGui::TableSetColumnIndex(4);
						imguiOverlayTextMono("0x%04x", pad.flags);
						ImGui::TableSetColumnIndex(5);
						ImGui::TextUnformatted(imguiOverlayCoordString(&pad.pos));
						ImGui::TableSetColumnIndex(6);
						imguiOverlayTextMono("%.2f %.2f %.2f", pad.look.x, pad.look.y, pad.look.z);
					}
					ImGui::EndTable();
				}
			}
			ImGui::EndChild();
			ImGui::TreePop();
		}
	}

	if (g_Rooms && ImGui::TreeNode("Rooms")) {
		if (ImGui::BeginChild("Stage rooms", ImVec2(0.0f, 320.0f), ImGuiChildFlags_Borders)) {
			if (ImGui::BeginTable("Stage room table", 5,
					ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY)) {
				ImGui::TableSetupColumn("Room", ImGuiTableColumnFlags_WidthFixed, 58.0f);
				ImGui::TableSetupColumn("Loaded", ImGuiTableColumnFlags_WidthFixed, 64.0f);
				ImGui::TableSetupColumn("Portals", ImGuiTableColumnFlags_WidthFixed, 64.0f);
				ImGui::TableSetupColumn("Flags", ImGuiTableColumnFlags_WidthFixed, 72.0f);
				ImGui::TableSetupColumn("Centre", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableHeadersRow();
				for (s32 roomNum = 1; roomNum < g_Vars.roomcount; ++roomNum) {
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					imguiOverlayTextMono("0x%03x", roomNum);
					ImGui::TableSetColumnIndex(1);
					imguiOverlayTextMono("%d", g_Rooms[roomNum].loaded240);
					ImGui::TableSetColumnIndex(2);
					imguiOverlayTextMono("%d", g_Rooms[roomNum].numportals);
					ImGui::TableSetColumnIndex(3);
					imguiOverlayTextMono("0x%04x", g_Rooms[roomNum].flags);
					ImGui::TableSetColumnIndex(4);
					ImGui::TextUnformatted(imguiOverlayCoordString(&g_Rooms[roomNum].centre));
				}
				ImGui::EndTable();
			}
		}
		ImGui::EndChild();
		ImGui::TreePop();
	}
}

static void imguiOverlayDrawEntitiesPanel(void)
{
	if (ImGui::Button("Expand all")) {
		g_ImGuiOverlayExpandLatch = true;
		g_ImGuiOverlayExpandValue = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("Close all")) {
		g_ImGuiOverlayExpandLatch = true;
		g_ImGuiOverlayExpandValue = false;
	}
	ImGui::Separator();

	if (ImGui::CollapsingHeader("Players", ImGuiTreeNodeFlags_DefaultOpen)) {
		for (s32 i = 0; i < MAX_PLAYERS; ++i) {
			struct player *player = g_Vars.players[i];
			if (!player) {
				continue;
			}

			if (ImGui::TreeNode(player, "Player %d (%p)", i + 1, player)) {
				imguiOverlayDescribePlayer(player);
				ImGui::TreePop();
			}
		}
	}

	if (g_ImGuiOverlayFocusProp) {
		ImGui::SetNextItemOpen(true);
	}
	if (ImGui::CollapsingHeader("Props", ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::Text("Visible: %d", g_Vars.numonscreenprops);
		ImGui::Text("Allocated slots: %d", g_Vars.maxprops);
		g_ImGuiOverlayPropTextFilter.Draw("Search props", 180.0f);
		ImGui::Checkbox("Active props only", &g_ImGuiOverlayShowActivePropsOnly);

		if (ImGui::BeginCombo("Filter prop", g_ImGuiOverlayPropFilter
				? imguiOverlayPropTypeName((u8)g_ImGuiOverlayPropFilter) : "Any prop")) {
			for (s32 type = 0; type <= PROPTYPE_SMOKE; ++type) {
				const bool selected = g_ImGuiOverlayPropFilter == type;
				if (ImGui::Selectable(type ? imguiOverlayPropTypeName((u8)type) : "Any prop", selected)) {
					g_ImGuiOverlayPropFilter = type;
				}
				if (selected) {
					ImGui::SetItemDefaultFocus();
				}
			}
			ImGui::EndCombo();
		}

		if (ImGui::BeginCombo("Filter obj", g_ImGuiOverlayObjFilter
				? imguiOverlayObjTypeName((u8)g_ImGuiOverlayObjFilter) : "Any obj")) {
			for (s32 type = 0; type <= OBJTYPE_ESCASTEP; ++type) {
				const bool selected = g_ImGuiOverlayObjFilter == type;
				if (ImGui::Selectable(type ? imguiOverlayObjTypeName((u8)type) : "Any obj", selected)) {
					g_ImGuiOverlayObjFilter = type;
				}
				if (selected) {
					ImGui::SetItemDefaultFocus();
				}
			}
			ImGui::EndCombo();
		}

		if (ImGui::Button("Expand all")) {
			g_ImGuiOverlayExpandLatch = true;
			g_ImGuiOverlayExpandValue = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Close all")) {
			g_ImGuiOverlayExpandLatch = true;
			g_ImGuiOverlayExpandValue = false;
		}

		if (ImGui::BeginChild("Prop list", ImVec2(0.0f, 300.0f), ImGuiChildFlags_Borders)) {
			if (g_ImGuiOverlayShowActivePropsOnly) {
				struct prop *prop = g_Vars.activeprops;
				for (s32 index = 0; prop && prop != g_Vars.pausedprops && index <= g_Vars.maxprops; ++index) {
					if (!imguiOverlayPropIsCurrent(prop)) {
						break;
					}
					struct prop *next = prop->next;
					imguiOverlayDrawPropNode(prop, index);
					prop = next;
				}
			} else if (g_Vars.props) {
				for (s32 index = 0; index < g_Vars.maxprops; ++index) {
					imguiOverlayDrawPropNode(&g_Vars.props[index], index);
				}
			}
		}
		ImGui::EndChild();
	}

	if (g_ImGuiOverlayFocusChr) {
		ImGui::SetNextItemOpen(true);
	}
	if (chrsGetNumSlots() > 0 && ImGui::CollapsingHeader("Characters", ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::Text("Count: %d/%d", g_NumChrs, chrsGetNumSlots());
		g_ImGuiOverlayChrTextFilter.Draw("Search characters", 180.0f);
		if (ImGui::BeginChild("Character list", ImVec2(0.0f, 280.0f), ImGuiChildFlags_Borders)) {
			for (s32 index = 0; index < chrsGetNumSlots(); ++index) {
				struct chrdata *chr = chrslotGet(index);
				if (chr->chrnum < 0 || !imguiOverlayChrPassesTextFilter(chr, index)) {
					continue;
				}
				const bool focus = chr == g_ImGuiOverlayFocusChr;
				if (g_ImGuiOverlayExpandLatch || focus) {
					ImGui::SetNextItemOpen(focus ? true : g_ImGuiOverlayExpandValue);
				}
				const bool open = ImGui::TreeNode(chr, "Slot %d: 0x%04x (%p)",
						index, (u16)chr->chrnum, chr);

				imguiOverlayDrawEntityContextMenu(chr->prop, chr);

				if (open) {
					if (focus) {
						ImGui::SetScrollHereY(0.25f);
						g_ImGuiOverlayFocusChr = NULL;
					}
					imguiOverlayDescribeChr(chr);
					if (chr->prop) {
						imguiOverlayPropJumpLine("Prop", chr->prop);
					}
					ImGui::TreePop();
				}
				if (focus && g_ImGuiOverlayFocusChr) {
					ImGui::SetScrollHereY(0.25f);
					g_ImGuiOverlayFocusChr = NULL;
				}
			}
		}
		ImGui::EndChild();
	}
}

static bool imguiOverlayGetSurfaceInfo(struct hitthing *hit)
{
	if (!hit || !imguiOverlayCanAimInspect()) {
		return false;
	}

	struct coord endpos;
	endpos.x = g_Vars.currentplayer->cam_pos.x + g_Vars.currentplayer->cam_look.x * 10000.0f;
	endpos.y = g_Vars.currentplayer->cam_pos.y + g_Vars.currentplayer->cam_look.y * 10000.0f;
	endpos.z = g_Vars.currentplayer->cam_pos.z + g_Vars.currentplayer->cam_look.z * 10000.0f;

	RoomNum outrooms[17];
	RoomNum tmprooms[8];
	RoomNum srcrooms[2];
	srcrooms[0] = g_Vars.currentplayer->cam_room;
	srcrooms[1] = -1;
	outrooms[16] = -1;
	portal00018148(&g_Vars.currentplayer->cam_pos, &endpos, srcrooms, tmprooms, outrooms, 16);

	for (s32 i = 0; outrooms[i] != -1; ++i) {
		if (bgTestHitInRoom(&g_Vars.currentplayer->cam_pos, &endpos, outrooms[i], hit)) {
			return true;
		}
	}

	return false;
}

static void imguiOverlayDrawLookingAtPanel(void)
{
	if (!imguiOverlayCanAimInspect()) {
		ImGui::TextUnformatted("Aim inspection unavailable");
		ImGui::TextDisabled("Requires normal gameplay with live player, room, and camera state.");
		return;
	}

	ImGui::Text("Camera: %s", imguiOverlayCoordString(&g_Vars.currentplayer->cam_pos));
	ImGui::Text("Look: %s", imguiOverlayCoordString(&g_Vars.currentplayer->cam_look));
	ImGui::Text("Room: 0x%03x", (u32)g_Vars.currentplayer->cam_room);
	ImGui::Separator();

	struct prop *prop = propFindAimingAt(HAND_RIGHT, false, FINDPROPCONTEXT_QUERY);
	if (imguiOverlayPropIsCurrent(prop)) {
		ImGui::TextUnformatted("Looking at prop");
		imguiOverlayPropJumpLine("Prop", prop);
		if ((prop->type == PROPTYPE_CHR || prop->type == PROPTYPE_PLAYER || prop->type == PROPTYPE_EYESPY)
				&& imguiOverlayChrIsCurrent(prop->chr)) {
			imguiOverlayChrJumpLine("Chr", prop->chr);
		}
		if (ImGui::TreeNode(prop, "Details (%p)", prop)) {
			imguiOverlayDescribeProp(prop);
			ImGui::TreePop();
		}
		return;
	}

	struct hitthing hit = {};
	if (imguiOverlayGetSurfaceInfo(&hit)) {
		ImGui::TextUnformatted("Looking at background surface");
		ImGui::Text("Hit pos: %s", imguiOverlayCoordString(&hit.pos));
		ImGui::Text("Texture: 0x%04x", (u16)hit.texturenum);
		if (hit.texturenum >= 0 && ImGui::Button("Probe texture")) {
			imguiOverlayFocusTextureId(hit.texturenum);
		}
		return;
	}

	ImGui::TextUnformatted("Looking at nothing");
}

static void imguiOverlaySetVisible(bool visible)
{
	if (g_ImGuiOverlayVisible == visible) {
		return;
	}

	g_ImGuiOverlayVisible = visible;
	ImGuiIO &io = ImGui::GetIO();
	io.MouseDrawCursor = visible;

	if (visible) {
		g_ImGuiOverlayRestoreMouseLock = inputMouseIsLocked() != 0;
		inputLockMouse(0);
		inputMouseShowCursor(1);
	} else {
		g_ImGuiOverlayPadDrain = ~0U;
		g_ImGuiOverlayKeyDrain = true;
		g_ImGuiOverlayMouseDrain = true;
		g_ImGuiOverlayPadOwner = -1;
		g_ImGuiOverlayPadActive = false;
		ImGui::SaveIniSettingsToDisk(g_ImGuiOverlayIniPath);
		if (g_ImGuiOverlayRestoreMouseLock) {
			inputLockMouse(1);
			g_ImGuiOverlayRestoreMouseLock = false;
		}
	}
}

static void imguiOverlaySetNextWindowDefaults(const ImVec2 &size, float xAnchor, float yAnchor)
{
	const ImGuiViewport *viewport = ImGui::GetMainViewport();
	const float availableX = viewport->WorkSize.x > size.x ? viewport->WorkSize.x - size.x : 0.0f;
	const float availableY = viewport->WorkSize.y > size.y ? viewport->WorkSize.y - size.y : 0.0f;
	ImGui::SetNextWindowPos(ImVec2(
		viewport->WorkPos.x + availableX * xAnchor,
		viewport->WorkPos.y + availableY * yAnchor), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);
}

/**
 * Ctrl+click on a chr in the world: latch it everywhere at once - Characters
 * scrolls to it, Skin Match takes it, Textures probes its body's first
 * texture. Picking is by projection, the same recipe chraction.c uses for the
 * debug name labels: prop pos through worldtoscreenmtx and cam0f0b4eb8 into
 * the game's screen space, then scaled from viGetWidth/Height to the window.
 * Each chr is a vertical segment from the ground to the top of the head; the
 * nearest segment within a radius scaled by distance wins. Ctrl is there so
 * a plain click still fires the gun.
 */
static bool imguiOverlayProjectToWindow(const struct coord *world, ImVec2 *out)
{
	struct player *player = g_Vars.currentplayer;
	struct coord p = *world;

	if (!player || !player->worldtoscreenmtx) {
		return false;
	}

	mtx4TransformVecInPlace(player->worldtoscreenmtx, &p);

	if (p.z > -1.0f) {
		return false; // behind the camera
	}

	f32 screen[2];
	cam0f0b4eb8(&p, screen, player->c_perspfovy, player->c_perspaspect);

	const f32 sw = viGetWidth() > 0 ? (f32)viGetWidth() : 1.0f;
	const f32 sh = viGetHeight() > 0 ? (f32)viGetHeight() : 1.0f;
	const ImVec2 disp = ImGui::GetIO().DisplaySize;
	out->x = screen[0] * disp.x / sw;
	out->y = screen[1] * disp.y / sh;
	return true;
}

static s32 imguiOverlayCollectPickShapes(imguiOverlayPickShape *out, s32 max)
{
	s32 n = 0;

	if (!imguiOverlayCanAimInspect()) {
		return 0;
	}

	struct prop *prop = g_Vars.activeprops;
	for (s32 index = 0; prop && prop != g_Vars.pausedprops && index <= g_Vars.maxprops && n < max; ++index) {
		if (!imguiOverlayPropIsCurrent(prop)) {
			break;
		}
		struct prop *next = prop->next;

		// the renderer's on-screen flag decides for everything but a player:
		// her body is never drawn, so it never earns the flag, and in
		// noclip the body you left behind is exactly the thing you want a
		// marker on. your own body in first person is the camera and stays
		// out; projection handles the rest
		const bool isplayer = prop->type == PROPTYPE_PLAYER;
		const bool ownbody = isplayer && !imguiOverlayFreeCam()
			&& playermgrGetPlayerNumByProp(prop) == g_Vars.currentplayernum;

		if (!ownbody && ((prop->flags & PROPFLAG_ONTHISSCREENTHISTICK) || isplayer)
				&& (prop->type == PROPTYPE_CHR || isplayer
					|| prop->type == PROPTYPE_OBJ || prop->type == PROPTYPE_DOOR || prop->type == PROPTYPE_WEAPON)) {
			imguiOverlayPickShape sh;
			sh.prop = prop;
			struct coord side = prop->pos;
			side.x += 30.0f;
			ImVec2 c;
			bool ok;

			if ((prop->type == PROPTYPE_CHR || prop->type == PROPTYPE_PLAYER) && imguiOverlayChrIsCurrent(prop->chr)) {
				struct coord feet = prop->pos, head = prop->pos;
				feet.y = prop->chr->ground;
				head.y = prop->chr->ground + prop->chr->height;
				ok = imguiOverlayProjectToWindow(&feet, &sh.a) && imguiOverlayProjectToWindow(&head, &sh.b)
					&& imguiOverlayProjectToWindow(&side, &c);
				if (ok) sh.radius = fabsf(c.x - sh.a.x) * 1.5f;
			} else {
				ok = imguiOverlayProjectToWindow(&prop->pos, &sh.a) && imguiOverlayProjectToWindow(&side, &c);
				sh.b = sh.a;
				if (ok) sh.radius = fabsf(c.x - sh.a.x) * 1.2f;
			}

			if (ok) {
				if (sh.radius < 20.0f) sh.radius = 20.0f;
				out[n++] = sh;
			}
		}

		prop = next;
	}

	return n;
}
static imguiOverlayRegister g_ImGuiRegs[kFojoRegCount];

static const char *imguiOverlayRegName(s32 idx)
{
	static char buf[4];
	if (idx == kFojoRegUnnamed) return "\"\"";
	if (idx == kFojoRegLastYank) return "\"0";
	buf[0] = '"'; buf[1] = (char)('a' + idx); buf[2] = '\0';
	return buf;
}

static s32 imguiOverlayRegIndex(char c)
{
	if (c >= 'a' && c <= 'z') return c - 'a';
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c == '"') return kFojoRegUnnamed;
	if (c == '0') return kFojoRegLastYank;
	return -1;
}

static bool imguiOverlayRegIsLive(const imguiOverlayRegister *r)
{
	if (r->kind == kFojoRegNone || r->stagenum != g_Vars.stagenum) return false;
	switch (r->kind) {
	case kFojoRegProp:
		if (!r->prop || !imguiOverlayPropIsCurrent(r->prop)) return false;
		if (r->chrnum >= 0) return r->prop->chr && r->prop->chr->chrnum == r->chrnum;
		return true;
	case kFojoRegPad:
		return r->ref.sub >= 0 && r->ref.sub < imguiOverlayPadCount();
	case kFojoRegRoom:
		return r->room > 0 && r->room < g_Vars.roomcount;
	case kFojoRegPos:
		return true;
	case kFojoRegTex:
		return r->tex >= 0;
	default:
		return false;
	}
}

static void imguiOverlayRegSetTex(s32 idx, s32 texnum, s32 modelFile)
{
	imguiOverlayRegister &r = g_ImGuiRegs[idx];
	memset(&r, 0, sizeof(r));
	r.kind = kFojoRegTex;
	r.chrnum = -1;
	r.tex = texnum;
	r.stagenum = g_Vars.stagenum;
	r.ref.owner = -1; r.ref.id = -1; r.ref.sub = -1; r.ref.via = -1;
	if (modelFile) snprintf(r.label, sizeof(r.label), "tex 0x%04x m:0x%03x", texnum, modelFile);
	else snprintf(r.label, sizeof(r.label), "tex 0x%04x", texnum);
}

// where the register points right now, for a verb that takes an anchor
static bool imguiOverlayRegAnchor(const imguiOverlayRegister *r, struct coord *where, bool *eye)
{
	if (!imguiOverlayRegIsLive(r)) return false;
	switch (r->kind) {
	case kFojoRegProp:
		*where = r->prop->pos; *eye = true; return true;
	case kFojoRegPad: {
		struct pad pad;
		if (!imguiOverlayPadUnpack(&r->ref, &pad)) return false;
		*where = pad.pos; *eye = false; return true;
	}
	case kFojoRegRoom:
		*where = g_Rooms[r->room].centre; *eye = true; return true;
	case kFojoRegPos:
		*where = r->pos; *eye = r->eye; return true;
	default:
		return false;
	}
}

static void imguiOverlayRegSetProp(s32 idx, struct prop *prop)
{
	imguiOverlayRegister &r = g_ImGuiRegs[idx];
	memset(&r, 0, sizeof(r));
	r.kind = kFojoRegProp;
	r.prop = prop;
	r.chrnum = (prop->type == PROPTYPE_CHR || prop->type == PROPTYPE_PLAYER) && prop->chr ? prop->chr->chrnum : -1;
	r.stagenum = g_Vars.stagenum;
	r.ref.owner = -1; r.ref.id = -1; r.ref.sub = -1; r.ref.via = -1;
	imguiOverlayEntityLabel(prop, r.label, sizeof(r.label));
}

static void imguiOverlayRegSetPad(s32 idx, s32 padnum)
{
	imguiOverlayRegister &r = g_ImGuiRegs[idx];
	memset(&r, 0, sizeof(r));
	r.kind = kFojoRegPad;
	r.chrnum = -1;
	r.ref.drive = FOJOS_REF_PAD; r.ref.owner = -1; r.ref.id = g_Vars.stagenum; r.ref.sub = padnum; r.ref.via = -1;
	r.stagenum = g_Vars.stagenum;
	const char *name = imguiOverlayPadName(&r.ref);
	snprintf(r.label, sizeof(r.label), "%s", name ? name : "pad");
}

static void imguiOverlayRegSetRoom(s32 idx, s32 room)
{
	imguiOverlayRegister &r = g_ImGuiRegs[idx];
	memset(&r, 0, sizeof(r));
	r.kind = kFojoRegRoom;
	r.chrnum = -1;
	r.room = room;
	r.stagenum = g_Vars.stagenum;
	r.ref.owner = -1; r.ref.id = -1; r.ref.sub = -1; r.ref.via = -1;
	snprintf(r.label, sizeof(r.label), "room 0x%03x", room);
}

static void imguiOverlayRegSetPos(s32 idx, const struct coord *pos, bool eye, const char *label)
{
	imguiOverlayRegister &r = g_ImGuiRegs[idx];
	memset(&r, 0, sizeof(r));
	r.kind = kFojoRegPos;
	r.chrnum = -1;
	r.pos = *pos;
	r.eye = eye;
	r.stagenum = g_Vars.stagenum;
	r.ref.owner = -1; r.ref.id = -1; r.ref.sub = -1; r.ref.via = -1;
	snprintf(r.label, sizeof(r.label), "%s", label);
}

// a yank: the named slot and "0 both take it
static void imguiOverlayRegYank(s32 idx, const imguiOverlayRegister *src)
{
	g_ImGuiRegs[idx] = *src;
	if (idx != kFojoRegLastYank) g_ImGuiRegs[kFojoRegLastYank] = *src;
	sysLogPrintf(LOG_NOTE, "IMGUI: yank %s <- %s", imguiOverlayRegName(idx), src->label);
}

// the letter a pad or prop sits in, for the marker badges; 0 for none
static char imguiOverlayRegLetterForPad(s32 padnum)
{
	for (s32 i = 0; i < 26; ++i) {
		const imguiOverlayRegister &r = g_ImGuiRegs[i];
		if (r.kind == kFojoRegPad && r.ref.sub == padnum && imguiOverlayRegIsLive(&r)) return (char)('a' + i);
	}
	return 0;
}

static char imguiOverlayRegLetterForProp(struct prop *prop)
{
	for (s32 i = 0; i < 26; ++i) {
		const imguiOverlayRegister &r = g_ImGuiRegs[i];
		if (r.kind == kFojoRegProp && r.prop == prop && imguiOverlayRegIsLive(&r)) return (char)('a' + i);
	}
	return 0;
}

static s32 imguiOverlayCollectPadMarks(imguiOverlayPadMark *out, s32 max)
{
	const s32 numPads = imguiOverlayPadCount();
	s32 n = 0;

	if (numPads <= 0 || !imguiOverlayCanAimInspect()) {
		return 0;
	}

	struct fojosRef ref;
	memset(&ref, 0, sizeof(ref));
	ref.drive = FOJOS_REF_PAD;
	ref.owner = -1;
	ref.id = g_Vars.stagenum;
	ref.via = -1;

	for (s32 padnum = 0; padnum < numPads && n < max; ++padnum) {
		struct pad pad;

		ref.sub = padnum;

		if (!imguiOverlayPadUnpack(&ref, &pad)) {
			continue;
		}

		if (!g_ImGuiOverlayPadMarkersAllRooms) {
			if (pad.room <= 0 || pad.room >= g_Vars.roomcount || !g_Rooms
					|| !(g_Rooms[pad.room].flags & ROOMFLAG_ONSCREEN)) {
				continue;
			}
		}

		imguiOverlayPadMark m;
		struct coord tip = pad.pos;
		struct coord side = pad.pos;
		ImVec2 c;

		tip.x += pad.look.x * 40.0f;
		tip.y += pad.look.y * 40.0f;
		tip.z += pad.look.z * 40.0f;
		side.x += 30.0f;

		if (!imguiOverlayProjectToWindow(&pad.pos, &m.p) || !imguiOverlayProjectToWindow(&side, &c)) {
			continue;
		}

		if (!imguiOverlayProjectToWindow(&tip, &m.look)) {
			m.look = m.p;
		}

		m.padnum = padnum;
		m.radius = fabsf(c.x - m.p.x);
		if (m.radius < 5.0f) m.radius = 5.0f;
		if (m.radius > 40.0f) m.radius = 40.0f;
		out[n++] = m;
	}

	return n;
}

static s32 imguiOverlayPickPadAtMouse(const ImVec2 &mouse, f32 *outScore)
{
	if (outScore) *outScore = 2.0f;

	if (!g_ImGuiOverlayShowPadMarkers) {
		return -1;
	}

	imguiOverlayPadMark marks[512];
	const s32 n = imguiOverlayCollectPadMarks(marks, 512);
	s32 best = -1;
	float bestscore = 1.0f;

	for (s32 i = 0; i < n; i++) {
		const float dx = mouse.x - marks[i].p.x;
		const float dy = mouse.y - marks[i].p.y;
		const float d = sqrtf(dx * dx + dy * dy);
		const float reach = marks[i].radius < 12.0f ? 12.0f : marks[i].radius;
		const float score = d / reach;

		if (score <= bestscore) {
			bestscore = score;
			best = marks[i].padnum;
		}
	}

	if (best >= 0 && outScore) *outScore = bestscore;
	return best;
}

// The toggled world markers. Same foreground list and projection the
// texture labels use, so they draw whether or not the panels are up.
static void imguiOverlayDrawWorldMarkers(void)
{
	ImDrawList *fg = ImGui::GetForegroundDrawList();

	if (g_ImGuiOverlayShowPropMarkers) {
		imguiOverlayPickShape shapes[256];
		const s32 n = imguiOverlayCollectPickShapes(shapes, 256);
		for (s32 i = 0; i < n; i++) {
			const imguiOverlayPickShape &sh = shapes[i];
			const bool ischr = sh.prop->type == PROPTYPE_CHR || sh.prop->type == PROPTYPE_PLAYER;
			const ImU32 col = ischr ? IM_COL32(79, 216, 255, 220) : IM_COL32(255, 210, 79, 200);
			if (ischr) {
				fg->AddLine(sh.a, sh.b, col, 2.0f);
				fg->AddCircle(sh.b, 6.0f, col);
			} else {
				fg->AddCircle(sh.a, sh.radius, col, 0, 1.0f);
			}
			char label[80];
			imguiOverlayEntityLabel(sh.prop, label, sizeof(label));
			fg->AddText(ImVec2(sh.b.x + 8.0f, sh.b.y - 8.0f), IM_COL32(255, 255, 255, 255), label);
			{
				const char letter = imguiOverlayRegLetterForProp(sh.prop);
				if (letter) {
					char badge[4] = { '"', letter, '\0', '\0' };
					fg->AddText(ImVec2(sh.b.x - 22.0f, sh.b.y - 8.0f), IM_COL32(120, 220, 255, 255), badge);
				}
			}
		}
	}

	if (g_ImGuiOverlayShowPadMarkers) {
		imguiOverlayPadMark marks[512];
		const s32 n = imguiOverlayCollectPadMarks(marks, 512);
		struct fojosRef ref;
		memset(&ref, 0, sizeof(ref));
		ref.drive = FOJOS_REF_PAD;
		ref.owner = -1;
		ref.id = g_Vars.stagenum;
		ref.via = -1;

		for (s32 i = 0; i < n; i++) {
			const imguiOverlayPadMark &m = marks[i];
			const bool sel = m.padnum == g_ImGuiOverlayPadSel;
			// pads are the coaster colour; the selected one is solid
			const ImU32 col = sel ? IM_COL32(255, 140, 60, 255) : IM_COL32(230, 160, 90, 200);
			ref.sub = m.padnum;
			const char *name = imguiOverlayPadName(&ref);

			fg->AddCircle(m.p, m.radius, col, 0, sel ? 2.5f : 1.0f);
			fg->AddLine(m.p, m.look, col, sel ? 2.5f : 1.0f);
			fg->AddCircleFilled(m.look, 2.5f, col);
			fg->AddText(ImVec2(m.p.x + m.radius + 4.0f, m.p.y - 7.0f),
					sel ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 235, 210, 230),
					name ? name : "?");
			{
				const char letter = imguiOverlayRegLetterForPad(m.padnum);
				if (letter) {
					char badge[4] = { '"', letter, '\0', '\0' };
					fg->AddText(ImVec2(m.p.x - m.radius - 18.0f, m.p.y - 7.0f), IM_COL32(120, 220, 255, 255), badge);
				}
			}
		}
	}
}

// Picking is gated on the marker being SHOWN (her rule): ctrl-click latches
// only kinds whose markers are on, so what you can grab is what you can see.
// Each picker reports a normalised distance (0 = dead centre, 1 = edge of
// its reach) so the kinds can be compared against each other.
static struct prop *imguiOverlayPickPropAtMouse(const ImVec2 &mouse, f32 *outScore)
{
	imguiOverlayPickShape shapes[256];
	struct prop *best = NULL;
	f32 bestscore = 1.0f; // distance / radius, must be inside

	if (outScore) *outScore = 2.0f;

	if (!g_ImGuiOverlayShowPropMarkers) {
		return NULL;
	}

	const s32 n = imguiOverlayCollectPickShapes(shapes, 256);

	for (s32 i = 0; i < n; i++) {
		const imguiOverlayPickShape &sh = shapes[i];
		const f32 vx = sh.b.x - sh.a.x, vy = sh.b.y - sh.a.y;
		const f32 len2 = vx * vx + vy * vy;
		f32 t = len2 > 0.0f ? ((mouse.x - sh.a.x) * vx + (mouse.y - sh.a.y) * vy) / len2 : 0.0f;
		t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
		const f32 dx = mouse.x - (sh.a.x + vx * t), dy = mouse.y - (sh.a.y + vy * t);
		const f32 score = sqrtf(dx * dx + dy * dy) / sh.radius;

		if (score <= bestscore) {
			bestscore = score;
			best = sh.prop;
		}
	}

	if (best && outScore) *outScore = bestscore;
	return best;
}

// texture tags (Lua pd.texlabels / the Lua panel slider): pick the nearest
// tag within a few pixels. Returns the texnum the probe wants, or -1.
static s32 imguiOverlayPickTexLabelAtMouse(const ImVec2 &mouse, f32 *outScore, s32 *outModelFile)
{
	if (outScore) *outScore = 2.0f;
	if (gfx_texlabels_max <= 0) return -1;

	struct GfxTexLabel labels[64];
	const s32 n = gfx_texlabels_collect(labels, gfx_texlabels_max > 64 ? 64 : gfx_texlabels_max);
	const ImVec2 disp = ImGui::GetIO().DisplaySize;
	const f32 reach = 14.0f;
	s32 best = -1;
	f32 bestd = reach;

	for (s32 i = 0; i < n; i++) {
		const ImVec2 p(labels[i].x * disp.x, labels[i].y * disp.y);
		const f32 dx = mouse.x - p.x, dy = mouse.y - p.y;
		const f32 d = sqrtf(dx * dx + dy * dy);
		if (d <= bestd) {
			bestd = d;
			best = (s32)labels[i].texnum;
			if (outModelFile) *outModelFile = labels[i].id;
		}
	}

	if (best >= 0 && outScore) *outScore = bestd / reach;
	return best;
}

static void imguiOverlayProbeModelFileTexture(u16 fileNum)
{
	const u32 count = gfx_get_debug_texture_count();
	for (u32 i = 0; i < count; i++) {
		GfxTextureDebugInfo info;
		if (gfx_get_debug_texture(i, &info) && info.type != G_TEXTYPE_NONE && info.id == fileNum) {
			imguiOverlayFocusTextureId((s32)info.texnum);
			return;
		}
	}
}

// Latch a picked prop everywhere it can go: the prop in Entities, and for a
// chr also Characters, Skin Match and the body's first texture; for an object
// its model's first texture.
static void imguiOverlayLatchPropEverywhere(struct prop *prop)
{
	imguiOverlayRegSetProp(kFojoRegUnnamed, prop);
	g_ImGuiOverlayFocusProp = prop;
	g_ImGuiOverlayShowEntities = true;
	imguiOverlayBringFlagToCurrentWorkspace(&g_ImGuiOverlayShowEntities);

	if ((prop->type == PROPTYPE_CHR || prop->type == PROPTYPE_PLAYER) && imguiOverlayChrIsCurrent(prop->chr)) {
		struct chrdata *chr = prop->chr;
		imguiOverlayNotifyChrFocus(chr);
		imguiOverlayFocusChr(chr);
		return;
	}

	// Her rule (2026-09-27): latching a prop opens Entities and nothing
	// else. Textures follows a click on a texture tag; Skin Match follows
	// the latch only while it is already open.
}

// The rows the shell was given. Filled by fojosRegisterWindow before the first
// frame; nothing is added after that.
static struct fojosWindow g_ImGuiOverlayWindowDefs[FOJOS_MAX_WINDOWS];
static s32 g_ImGuiOverlayWindowCount = 0;

s32 fojosRegisterWindow(const struct fojosWindow *window)
{
	if (!window || !window->key || !window->title || !window->open || !window->draw) {
		return -1;
	}
	if (g_ImGuiOverlayWindowCount >= FOJOS_MAX_WINDOWS) {
		sysLogPrintf(LOG_ERROR, "IMGUI: no room for window %s (%d registered)", window->key, g_ImGuiOverlayWindowCount);
		return -1;
	}
	s32 at = g_ImGuiOverlayWindowCount;
	while (at > 0 && g_ImGuiOverlayWindowDefs[at - 1].order > window->order) {
		g_ImGuiOverlayWindowDefs[at] = g_ImGuiOverlayWindowDefs[at - 1];
		--at;
	}
	g_ImGuiOverlayWindowDefs[at] = *window;
	++g_ImGuiOverlayWindowCount;
	return 0;
}

static const struct fojosWindow g_ImGuiOverlayBuiltinWindows[] = {
	{  10, "Runtime",     "Fojo Runtime",     &g_ImGuiOverlayShowRuntime,     imguiOverlayDrawRuntimePanel,     360.0f, 300.0f, 0.0f, 0.00f, NULL, kFojoDev  },
	{  20, "Stage",       "Fojo Stage",       &g_ImGuiOverlayShowStage,       imguiOverlayDrawStagePanel,       480.0f, 560.0f, 1.0f, 0.00f, NULL, kFojoDev  },
	{  30, "Entities",    "Fojo Entities",    &g_ImGuiOverlayShowEntities,    imguiOverlayDrawEntitiesPanel,    520.0f, 620.0f, 1.0f, 0.00f, NULL, kFojoDev  },
	{  70, "Memory",      "Fojo Memory",      &g_ImGuiOverlayShowMemory,      imguiOverlayDrawMemoryPanel,      360.0f, 300.0f, 0.0f, 1.00f, NULL, kFojoDev  },
	{  90, "LookingAt",   "Fojo Looking At",  &g_ImGuiOverlayShowLookingAt,   imguiOverlayDrawLookingAtPanel,   430.0f, 340.0f, 1.0f, 0.00f, imguiOverlayCanAimInspect, kFojoDev  },
	{ 190, "ExtOptions",  "Fojo Options", &g_ImGuiOverlayShowExtOptions, imguiExtOptionsDrawPanel,  560.0f, 620.0f, 0.5f, 0.40f, NULL, kFojoUser },
};
static s32 g_ImGuiOverlayWorkspace = 0;
static s32 g_ImGuiOverlayCtxWindow = -1;
static bool g_ImGuiOverlayCtxOpen = false;

static struct imguiOverlayWindowRt g_ImGuiOverlayWindowRt[FOJOS_MAX_WINDOWS];
static s32 g_ImGuiOverlayMinimisedOrder[FOJOS_MAX_WINDOWS];
static s32 g_ImGuiOverlayMinimisedCount = 0;

// Developer mode. Off by default, so a player opening fojOS sees the user apps
// only. The menu toggle is persisted in the ini; --dev turns it on for this
// session without touching what the ini says.
static bool g_ImGuiOverlayDevMode = false;
static bool g_ImGuiOverlayDevModeCli = false;
// Set once developer mode has been on at any point this session (ini, --dev
// or the menu). Unticking it then puts you in the panel, but F11 still brings
// you back -- it is only a player who never had it that F11 ignores.
static bool g_ImGuiOverlayDevModeSession = false;

// Set once the first-open defaults (every app open, parked in the pile) have
// been applied to this ini. Persisted, so they happen exactly once.
static bool g_ImGuiOverlayWindowDefaultsDone = false;

static bool imguiOverlayDevModeOn(void)
{
	return g_ImGuiOverlayDevMode || g_ImGuiOverlayDevModeCli;
}

static bool imguiOverlayF11Live(void)
{
	return imguiOverlayDevModeOn() || g_ImGuiOverlayDevModeSession;
}

// ---------------------------------------------------------------------------
// The two faces.
//
// Windows is the debugger as it has always been: a window per app, the pile,
// the floors, the bar. Panel is what a player gets: one centred panel with the
// player-facing apps down the left and the selected one drawn beside them.
// Nothing in a panel knows which it is in; the panel calls the same draw
// function the window would.
//
// Without developer mode the face is always the panel. With it, the face is
// whichever was last chosen (F11, or the window menu), windows by default.
// ---------------------------------------------------------------------------
enum { kFojoFaceWindows, kFojoFacePanel };

// which keyboard a pad or a finger types on; see "The keyboard"
enum { kFojoKbdBuiltin, kFojoKbdSteam };
static s32 g_ImGuiOverlayKeyboardMode = kFojoKbdBuiltin;

static s32 g_ImGuiOverlayFaceWanted = kFojoFaceWindows;
// F11 seen at the SDL event, applied by the next frame; see imguiOverlayProcessEvent
static bool g_ImGuiOverlayFaceFlipPending = false;
static char g_ImGuiOverlayPanelKey[32] = "";
static float g_ImGuiOverlayPanelFade = 0.0f;
// pad plumbing for the panel: put focus on the list next frame; whether focus
// was inside the content last frame; the content child, for the tab stepper
static bool g_ImGuiOverlayPanelFocusList = false;
static bool g_ImGuiOverlayPanelFocusContent = false;
static bool g_ImGuiOverlayPanelInContent = false;
static ImGuiWindow *g_ImGuiOverlayPanelContent = NULL;
static s32 g_ImGuiOverlayPanelLastFrame = -2;

static const float kFojoPanelFadeSeconds = 0.12f;
static const float kFojoPanelBodyAlpha = 0.95f;
static const float kFojoPanelScreenShare = 0.84f;

static bool imguiOverlayPanelFace(void)
{
	return !imguiOverlayDevModeOn() || g_ImGuiOverlayFaceWanted == kFojoFacePanel;
}

static bool imguiOverlayWindowAvailable(s32 index)
{
	return !g_ImGuiOverlayWindowDefs[index].dev || imguiOverlayDevModeOn();
}

static float g_ImGuiOverlayUiScale = kFojoUiScaleDefault;
static float g_ImGuiOverlayUiScaleApplied = 0.0f;
static ImGuiStyle g_ImGuiOverlayBaseStyle;
static bool g_ImGuiOverlayHaveBaseStyle = false;

// ---------------------------------------------------------------------------
// The panel's own size.
//
// The windows are zoomed by hand (Ctrl +/-) for a desk. The panel is for a
// Deck in the hands or a television across the room, so it sizes itself to
// the screen: a fixed share of the screen's height, the way a console menu is.
//
// The share is the one the windows open at, 1.44, taken at a Deck's 1280x800.
// Chakra Petch loads at ImGui's 20px and its x-height is 0.383 of that, so
// the smallest lowercase letter is 20 * 1.44 * 0.383 = 11px there. Valve's
// compatibility review wants 9, which is 1.18; the rest is for thumbs. At
// 720p it comes to 1.30 and 9.9px.
//
// Without the faces in basedir/fonts the fallback is ProggyClean at 13px and
// none of this holds: it is under 9px until PanelZoom is about 1.3.
//
// Ctrl +/- in the panel moves a multiplier on top of that, kept as PanelZoom=.
// ---------------------------------------------------------------------------
static const float kFojoPanelScaleAt800 = 1.44f;
static const float kFojoPanelScaleMax = 4.0f;
static const float kFojoPanelZoomMin = 0.6f;
static const float kFojoPanelZoomMax = 1.6f;
static float g_ImGuiOverlayPanelZoom = 1.0f;

static float imguiOverlayPanelScale(void)
{
	const float height = ImGui::GetMainViewport()->Size.y;
	float scale = kFojoPanelScaleAt800 * (height > 0.0f ? height / 800.0f : 1.0f) * g_ImGuiOverlayPanelZoom;

	// to the hundredth, so a window being dragged to size does not restyle
	// on every pixel
	scale = floorf(scale * 100.0f + 0.5f) / 100.0f;
	return scale < kFojoUiScaleMin ? kFojoUiScaleMin : scale > kFojoPanelScaleMax ? kFojoPanelScaleMax : scale;
}

// the scale the style is at: the panel's in the panel face, the hand-set one
// in the windows. Window geometry only ever follows the hand-set one.
static float imguiOverlayStyleScale(void)
{
	return imguiOverlayPanelFace() ? imguiOverlayPanelScale() : g_ImGuiOverlayUiScale;
}

static void imguiOverlayApplyUiScale(void)
{
	if (!g_ImGuiOverlayHaveBaseStyle) {
		return;
	}

	const float scale = imguiOverlayStyleScale();
	ImGuiStyle scaled = g_ImGuiOverlayBaseStyle;
	scaled.ScaleAllSizes(scale);
	scaled.FontScaleMain = scale;
	ImGui::GetStyle() = scaled;
	g_ImGuiOverlayUiScaleApplied = scale;
}

/**
 * Carry every remembered window across a scale change so a layout keeps its
 * shape instead of its pixels.
 *
 * Dropping `live` is the whole of the work: a window that was not submitted
 * last frame has its geometry reapplied exactly once with ImGuiCond_Always, so
 * the existing reappear path does the applying. It is also what beats imgui's
 * own ini, whose duplicate [Window][Fojo X] blocks still hold the old pixels.
 */
static void imguiOverlayRescaleWindowGeometry(float ratio)
{
	const ImGuiViewport *viewport = ImGui::GetMainViewport();
	const float minX = viewport->WorkPos.x;
	const float minY = viewport->WorkPos.y;
	const float maxX = viewport->WorkPos.x + viewport->WorkSize.x - 64.0f;
	const float maxY = viewport->WorkPos.y + viewport->WorkSize.y - 32.0f;

	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[i];

		if (!rt.haveGeometry) {
			continue;
		}

		rt.pos.x = minX + (rt.pos.x - minX) * ratio;
		rt.pos.y = minY + (rt.pos.y - minY) * ratio;
		rt.size.x *= ratio;
		rt.size.y *= ratio;

		// scaling up near the right or bottom edge walks a window off it
		if (rt.pos.x > maxX) rt.pos.x = maxX;
		if (rt.pos.y > maxY) rt.pos.y = maxY;
		if (rt.pos.x < minX) rt.pos.x = minX;
		if (rt.pos.y < minY) rt.pos.y = minY;

		rt.live = false;
	}
}

static float imguiOverlayUiScaleClamp(float v)
{
	if (v < kFojoUiScaleMin) v = kFojoUiScaleMin;
	if (v > kFojoUiScaleMax) v = kFojoUiScaleMax;
	// two decimals, so stepping off 1.44 does not accumulate float dust
	return floorf(v * 100.0f + 0.5f) / 100.0f;
}

static void imguiOverlaySetUiScale(float next)
{
	next = imguiOverlayUiScaleClamp(next);

	if (next == g_ImGuiOverlayUiScale) {
		return;
	}

	const float ratio = next / g_ImGuiOverlayUiScale;
	g_ImGuiOverlayUiScale = next;
	imguiOverlayApplyUiScale();
	imguiOverlayRescaleWindowGeometry(ratio);
	// Zoom is rare and deliberate, so it does not wait on the 5s ini rate.
	// Note this writes imgui's own [Window][Fojo X] blocks from window->Pos and
	// SizeFull, which this frame still hold the PRE-zoom pixels -- the windows
	// are re-Begin-ed later in the render loop. So the two halves of the file
	// disagree on disk until the next save. Harmless: the Cond_Always reappear
	// path above applies fojo's record on the first Begin after a restart, and
	// it is fojo's that is correct.
	ImGui::SaveIniSettingsToDisk(g_ImGuiOverlayIniPath);
}

/**
 * Step onto the 0.1 grid rather than by 0.1, so the first Ctrl+- off the 1.44
 * default lands on 1.4 and not 1.34.
 *
 * Integer hundredths, deliberately. The float form -- floorf(scale/step + 1)
 * -- stranded the scale at 1.30, 2.10 and 2.60, where the quotient lands a
 * hair under the integer (1.30/0.10 is 12.9999990f) so stepping up returned
 * the value it started from and Ctrl+= became a dead key until Ctrl+0.
 */
static void imguiOverlayStepUiScale(s32 dir)
{
	const s32 hundredths = (s32)floorf(g_ImGuiOverlayUiScale * 100.0f + 0.5f);
	const s32 grid = (s32)floorf(kFojoUiScaleStep * 100.0f + 0.5f);
	// strictly past the current value, so an off-grid start lands on the grid
	const s32 next = (dir > 0)
			? (hundredths / grid + 1) * grid
			: ((hundredths + grid - 1) / grid - 1) * grid;
	imguiOverlaySetUiScale((float)next / 100.0f);
}

static bool imguiOverlayWindowOnThisFloor(s32 index)
{
	const struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[index];

	if (!imguiOverlayWindowAvailable(index)) {
		return false;
	}

	return rt.sticky || rt.ws == g_ImGuiOverlayWorkspace;
}

/**
 * Opening a window brings it to the floor you are on; focusing an already-open
 * one takes you to its floor instead. Without the first half, force-opens like
 * imguiOverlayLatchPropEverywhere would open windows you cannot see.
 */
static void imguiOverlayBringToCurrentWorkspace(s32 index)
{
	struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[index];

	if (!rt.sticky) {
		rt.ws = g_ImGuiOverlayWorkspace;
	}
}

static s32 imguiOverlayWindowByKey(const char *key)
{
	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		if (strcmp(g_ImGuiOverlayWindowDefs[i].key, key) == 0) {
			return i;
		}
	}

	return -1;
}

static void imguiOverlayBringKeyToCurrentWorkspace(const char *key)
{
	const s32 index = key ? imguiOverlayWindowByKey(key) : -1;

	if (index >= 0) {
		imguiOverlayBringToCurrentWorkspace(index);
	}
}

bool fojosOpenWindow(const char *key, bool bringHere)
{
	const s32 index = key ? imguiOverlayWindowByKey(key) : -1;

	if (index < 0) {
		return false;
	}

	*g_ImGuiOverlayWindowDefs[index].open = true;
	if (bringHere) {
		imguiOverlayBringToCurrentWorkspace(index);
	}

	return true;
}

void imguiOverlayBringFlagToCurrentWorkspace(bool *open)
{
	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		if (g_ImGuiOverlayWindowDefs[i].open == open) {
			imguiOverlayBringToCurrentWorkspace(i);
			return;
		}
	}
}

// ---------------------------------------------------------------------------
// The native look.
//
// The style is derived from the game's own dialog palette, read live from
// g_MenuColours, so whatever changes that table changes the debugger with it.
// The row is the blue MENUDIALOGTYPE_DEFAULT dialog. What the menus draw and
// this does not: the gradient and shimmer on the title bar, the two-colour
// border, and white text on the focused item -- imgui has no slot for those.
//
// The game's body fill is half transparent (0x7f). Dense tables over a live
// scene want more than that, so the body alpha is a knob here, not the
// palette's.
// ---------------------------------------------------------------------------
extern "C" const struct menucolourpalette g_MenuColours[];

static const float kFojoThemeBodyAlpha = 0.95f;

static ImVec4 imguiOverlayPdColour(u32 rgba, float alpha)
{
	return ImVec4(((rgba >> 24) & 0xff) / 255.0f, ((rgba >> 16) & 0xff) / 255.0f,
			((rgba >> 8) & 0xff) / 255.0f, alpha);
}

static ImVec4 imguiOverlayMixColour(const ImVec4 &a, const ImVec4 &b, float t, float alpha)
{
	return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, alpha);
}

ImVec4 imguiOverlayColourWarn(void)
{
	return imguiOverlayPdColour(g_MenuColours[MENUDIALOGTYPE_DANGER].dialog_titlefg, 1.0f);
}

ImVec4 imguiOverlayColourBad(void)
{
	return imguiOverlayPdColour(g_MenuColours[MENUDIALOGTYPE_DANGER].item_unfocused, 1.0f);
}

ImVec4 imguiOverlayColourGood(void)
{
	return imguiOverlayPdColour(g_MenuColours[MENUDIALOGTYPE_SUCCESS].item_unfocused, 1.0f);
}

void imguiOverlayTextMarquee(const char *text)
{
	const float avail = ImGui::GetContentRegionAvail().x;
	const float width = ImGui::CalcTextSize(text).x;

	if (width <= avail || avail <= 0.0f) {
		ImGui::TextUnformatted(text);
		return;
	}

	ImGuiWindow *window = ImGui::GetCurrentWindow();
	const float line = ImGui::GetTextLineHeight();
	const ImVec2 pos(window->DC.CursorPos.x, window->DC.CursorPos.y + window->DC.CurrLineTextBaseOffset);

	// a line height and a half a second, with a breath at each end
	const float over = width - avail;
	const float speed = line * 1.5f;
	const float hold = 1.5f;
	const float run = over / speed;
	const float t = fmodf((float)ImGui::GetTime(), hold + run + hold);
	const float off = t < hold ? 0.0f : t < hold + run ? (t - hold) * speed : over;

	ImGui::Dummy(ImVec2(avail, line));
	window->DrawList->PushClipRect(pos, ImVec2(pos.x + avail, pos.y + line), true);
	window->DrawList->AddText(ImVec2(floorf(pos.x - off), pos.y), ImGui::GetColorU32(ImGuiCol_Text), text);
	window->DrawList->PopClipRect();
}

ImVec4 imguiOverlayColourDim(void)
{
	return imguiOverlayPdColour(g_MenuColours[MENUDIALOGTYPE_DEFAULT].item_disabled, 1.0f);
}

static void imguiOverlayApplyNativeTheme(ImGuiStyle &style)
{
	const struct menucolourpalette &pal = g_MenuColours[MENUDIALOGTYPE_DEFAULT];
	const ImVec4 body = imguiOverlayPdColour(pal.dialog_bodybg, kFojoThemeBodyAlpha);
	const ImVec4 edge = imguiOverlayPdColour(pal.dialog_border1, 1.0f);
	const ImVec4 bright = imguiOverlayPdColour(pal.dialog_border2, 1.0f);
	const ImVec4 titlebg = imguiOverlayPdColour(pal.dialog_titlebg, 0.95f);
	const ImVec4 item = imguiOverlayPdColour(pal.item_unfocused, 1.0f);
	const ImVec4 focus = imguiOverlayPdColour(pal.item_focused_outer, 1.0f);
	const ImVec4 well = imguiOverlayPdColour(pal.listgroup_headerbg, 0.90f);
	ImVec4 *c = style.Colors;

	c[ImGuiCol_Text] = item;
	c[ImGuiCol_TextDisabled] = imguiOverlayPdColour(pal.item_disabled, 1.0f);
	c[ImGuiCol_WindowBg] = body;
	c[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
	c[ImGuiCol_PopupBg] = imguiOverlayPdColour(pal.dialog_bodybg, 0.96f);
	c[ImGuiCol_Border] = imguiOverlayPdColour(pal.dialog_border1, 0.90f);
	c[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
	c[ImGuiCol_FrameBg] = well;
	c[ImGuiCol_FrameBgHovered] = imguiOverlayMixColour(well, edge, 0.35f, 0.90f);
	c[ImGuiCol_FrameBgActive] = imguiOverlayMixColour(well, edge, 0.60f, 0.95f);
	c[ImGuiCol_TitleBg] = titlebg;
	c[ImGuiCol_TitleBgActive] = edge;
	c[ImGuiCol_TitleBgCollapsed] = imguiOverlayPdColour(pal.dialog_titlebg, 0.80f);
	c[ImGuiCol_MenuBarBg] = well;
	c[ImGuiCol_ScrollbarBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.25f);
	c[ImGuiCol_ScrollbarGrab] = imguiOverlayPdColour(pal.dialog_border1, 0.70f);
	c[ImGuiCol_ScrollbarGrabHovered] = edge;
	c[ImGuiCol_ScrollbarGrabActive] = bright;
	c[ImGuiCol_CheckMark] = imguiOverlayPdColour(pal.checkbox_checked_unfocused, 1.0f);
	c[ImGuiCol_SliderGrab] = edge;
	c[ImGuiCol_SliderGrabActive] = bright;
	c[ImGuiCol_Button] = imguiOverlayMixColour(focus, edge, 0.25f, 1.0f);
	c[ImGuiCol_ButtonHovered] = imguiOverlayMixColour(focus, edge, 0.60f, 1.0f);
	c[ImGuiCol_ButtonActive] = edge;
	c[ImGuiCol_Header] = imguiOverlayMixColour(focus, edge, 0.30f, 1.0f);
	c[ImGuiCol_HeaderHovered] = imguiOverlayMixColour(focus, edge, 0.55f, 1.0f);
	c[ImGuiCol_HeaderActive] = edge;
	c[ImGuiCol_Separator] = imguiOverlayPdColour(pal.dialog_border1, 0.60f);
	c[ImGuiCol_SeparatorHovered] = bright;
	c[ImGuiCol_SeparatorActive] = bright;
	c[ImGuiCol_ResizeGrip] = imguiOverlayPdColour(pal.dialog_border1, 0.40f);
	c[ImGuiCol_ResizeGripHovered] = imguiOverlayPdColour(pal.dialog_border1, 0.80f);
	c[ImGuiCol_ResizeGripActive] = bright;
	c[ImGuiCol_InputTextCursor] = imguiOverlayPdColour(pal.item_focused_inner, 1.0f);
	c[ImGuiCol_Tab] = titlebg;
	c[ImGuiCol_TabHovered] = edge;
	c[ImGuiCol_TabSelected] = imguiOverlayMixColour(titlebg, edge, 0.70f, 1.0f);
	c[ImGuiCol_TabSelectedOverline] = bright;
	c[ImGuiCol_TabDimmed] = imguiOverlayPdColour(pal.dialog_titlebg, 0.70f);
	c[ImGuiCol_TabDimmedSelected] = imguiOverlayMixColour(titlebg, edge, 0.40f, 1.0f);
	c[ImGuiCol_TabDimmedSelectedOverline] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
	c[ImGuiCol_PlotLines] = item;
	c[ImGuiCol_PlotLinesHovered] = imguiOverlayPdColour(pal.item_focused_inner, 1.0f);
	c[ImGuiCol_PlotHistogram] = bright;
	c[ImGuiCol_PlotHistogramHovered] = imguiOverlayPdColour(pal.item_focused_inner, 1.0f);
	c[ImGuiCol_TableHeaderBg] = imguiOverlayPdColour(pal.listgroup_headerbg, 1.0f);
	c[ImGuiCol_TableBorderStrong] = imguiOverlayPdColour(pal.dialog_border1, 0.70f);
	c[ImGuiCol_TableBorderLight] = imguiOverlayPdColour(pal.dialog_border1, 0.30f);
	c[ImGuiCol_TableRowBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
	c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.03f);
	c[ImGuiCol_TextLink] = bright;
	c[ImGuiCol_TextSelectedBg] = imguiOverlayPdColour(pal.dialog_border1, 0.50f);
	c[ImGuiCol_TreeLines] = imguiOverlayPdColour(pal.dialog_border1, 0.50f);
	c[ImGuiCol_DragDropTarget] = bright;
	c[ImGuiCol_NavCursor] = bright;
	c[ImGuiCol_NavWindowingHighlight] = bright;
	c[ImGuiCol_NavWindowingDimBg] = ImVec4(0.0f, 0.0f, 0.1f, 0.35f);
	c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.0f, 0.1f, 0.50f);

	// the game's dialogs are square, with a one-pixel line round the body
	style.WindowRounding = 0.0f;
	style.ChildRounding = 0.0f;
	style.FrameRounding = 0.0f;
	style.PopupRounding = 0.0f;
	style.ScrollbarRounding = 0.0f;
	style.GrabRounding = 0.0f;
	style.TabRounding = 0.0f;
	style.WindowBorderSize = 1.0f;
	style.PopupBorderSize = 1.0f;
	// a frame's fill is all but the body's colour, so without a line an
	// unticked checkbox or an empty field is not there to see. the game's
	// checkbox is drawn as an outline too
	style.FrameBorderSize = 1.0f;
	style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
}

static float imguiOverlayCollapsedTitleWidth(const char *name)
{
	const ImGuiStyle &style = ImGui::GetStyle();
	// title text, the collapse arrow and the close button, each a frame high
	// measured in the face the title bar is drawn in
	ImGui::PushFont(imguiOverlayFontBold(), 0.0f);
	const float textw = ImGui::CalcTextSize(name).x;
	ImGui::PopFont();
	return textw + style.FramePadding.x * 2.0f + ImGui::GetFrameHeight() * 2.0f + style.ItemInnerSpacing.x * 2.0f;
}

/**
 * One column of the minimised pile is as wide as the widest title that could
 * be in it. With developer mode on the pile can hold twenty windows: about
 * 630px at the 1.44 default, which fits 720p, but about 840px at 2.0, which
 * does not -- so the pile wraps into columns. (Arithmetic from the font and
 * frame padding, not measured on screen.)
 */
static float imguiOverlayMinimisedColumnWidth(void)
{
	float widest = 0.0f;

	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		if (imguiOverlayWindowAvailable(i)) {
			const float w = imguiOverlayCollapsedTitleWidth(g_ImGuiOverlayWindowDefs[i].title);
			widest = w > widest ? w : widest;
		}
	}

	return widest;
}

static ImVec2 imguiOverlayMinimisedSlotPos(s32 slot)
{
	const ImGuiViewport *viewport = ImGui::GetMainViewport();
	const float titleH = ImGui::GetFrameHeight();
	const float gap = 4.0f;
	s32 perColumn = (s32)((viewport->WorkSize.y - 16.0f + gap) / (titleH + gap));

	if (perColumn < 1) {
		perColumn = 1;
	}

	const s32 column = slot / perColumn;
	const s32 row = slot % perColumn;

	return ImVec2(viewport->WorkPos.x + 8.0f + column * (imguiOverlayMinimisedColumnWidth() + gap),
		viewport->WorkPos.y + viewport->WorkSize.y - 8.0f - (row + 1) * (titleH + gap) + gap);
}

/**
 * Where a window goes the first time it is opened, or when its position is
 * reset: its table size at the current scale, shrunk to fit the screen, placed
 * by its anchors inside the area to the right of the minimised pile so it never
 * lands on top of the pile. Rows sharing an anchor would sit exactly on top of
 * one another, so each later one steps in from that corner by a title bar.
 */
static void imguiOverlayFirstOpenGeometry(s32 index, ImVec2 *pos, ImVec2 *size)
{
	const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[index];
	const ImGuiViewport *viewport = ImGui::GetMainViewport();
	const float margin = 8.0f * g_ImGuiOverlayUiScale;
	const float step = ImGui::GetFrameHeight();
	const float pileW = imguiOverlayMinimisedColumnWidth() + margin * 2.0f;
	const float minW = 200.0f * g_ImGuiOverlayUiScale;
	const float minH = 150.0f * g_ImGuiOverlayUiScale;
	float availW = viewport->WorkSize.x - pileW - margin;
	float availH = viewport->WorkSize.y - margin * 2.0f;
	float left = viewport->WorkPos.x + pileW;
	s32 cascade = 0;

	// a screen too narrow for the pile and a window both gives up the pile
	if (availW < minW) {
		availW = viewport->WorkSize.x - margin * 2.0f;
		left = viewport->WorkPos.x + margin;
	}

	if (availH < minH) {
		availH = minH;
	}

	size->x = def->defaultW * g_ImGuiOverlayUiScale;
	size->y = def->defaultH * g_ImGuiOverlayUiScale;
	size->x = size->x > availW ? availW : size->x;
	size->y = size->y > availH ? availH : size->y;

	for (s32 j = 0; j < index; ++j) {
		if (g_ImGuiOverlayWindowDefs[j].xAnchor == def->xAnchor
				&& g_ImGuiOverlayWindowDefs[j].yAnchor == def->yAnchor) {
			cascade++;
		}
	}

	pos->x = left + (availW - size->x) * def->xAnchor
		+ cascade * step * (def->xAnchor > 0.5f ? -1.0f : 1.0f);
	pos->y = viewport->WorkPos.y + margin + (availH - size->y) * def->yAnchor
		+ cascade * step * (def->yAnchor > 0.5f ? -1.0f : 1.0f);

	// whatever the cascade did, the whole window stays on screen
	const float maxX = viewport->WorkPos.x + viewport->WorkSize.x - size->x;
	const float maxY = viewport->WorkPos.y + viewport->WorkSize.y - size->y;
	pos->x = pos->x > maxX ? maxX : pos->x;
	pos->y = pos->y > maxY ? maxY : pos->y;
	pos->x = pos->x < viewport->WorkPos.x ? viewport->WorkPos.x : pos->x;
	pos->y = pos->y < viewport->WorkPos.y ? viewport->WorkPos.y : pos->y;
}

static s32 imguiOverlayMinimisedSlot(s32 index)
{
	for (s32 i = 0; i < g_ImGuiOverlayMinimisedCount; ++i) {
		if (g_ImGuiOverlayMinimisedOrder[i] == index) {
			return i;
		}
	}

	return -1;
}

/**
 * Where a parked window sits in the pile you can actually see. Counts only the
 * windows minimised on the visible floor, so floor 3's stack does not leave
 * holes for floor 1's windows.
 */
static s32 imguiOverlayMinimisedVisibleSlot(s32 index)
{
	s32 slot = 0;

	for (s32 i = 0; i < g_ImGuiOverlayMinimisedCount; ++i) {
		const s32 other = g_ImGuiOverlayMinimisedOrder[i];

		if (!imguiOverlayWindowOnThisFloor(other)) {
			continue;
		}

		if (other == index) {
			return slot;
		}

		slot++;
	}

	return -1;
}

static void imguiOverlayMinimisedPush(s32 index)
{
	if (imguiOverlayMinimisedSlot(index) < 0 && g_ImGuiOverlayMinimisedCount < g_ImGuiOverlayWindowCount) {
		g_ImGuiOverlayMinimisedOrder[g_ImGuiOverlayMinimisedCount++] = index;
	}
}

static void imguiOverlayMinimisedErase(s32 index)
{
	const s32 slot = imguiOverlayMinimisedSlot(index);

	if (slot < 0) {
		return;
	}

	for (s32 i = slot; i + 1 < g_ImGuiOverlayMinimisedCount; ++i) {
		g_ImGuiOverlayMinimisedOrder[i] = g_ImGuiOverlayMinimisedOrder[i + 1];
	}

	g_ImGuiOverlayMinimisedCount--;
}

/**
 * Begin a Fojo window by table index. Returns what ImGui::Begin returned; the
 * caller still owns the matching ImGui::End.
 *
 * Collapsing a window (the title-bar arrow, or a double-click on the title) is
 * the minimise: it shrinks to its title and stacks in the lower-left corner in
 * the order it was collapsed. Expanding puts it back where it was, at the size
 * it had -- which is now true across a restart as well, because the record
 * below is persisted.
 */
static bool imguiOverlayBeginWindow(s32 index)
{
	const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[index];
	struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[index];
	// the table's sizes are written at 1.0; a scaled overlay wants scaled boxes
	const ImVec2 defaultSize(def->defaultW * g_ImGuiOverlayUiScale,
			def->defaultH * g_ImGuiOverlayUiScale);

	imguiOverlaySetNextWindowDefaults(defaultSize, def->xAnchor, def->yAnchor);

	// reappearing: put it back, once
	if (!rt.live && rt.haveGeometry) {
		ImGui::SetNextWindowPos(rt.pos, ImGuiCond_Always);
		ImGui::SetNextWindowSize(rt.size, ImGuiCond_Always);
		ImGui::SetNextWindowCollapsed(rt.collapsed, ImGuiCond_Always);
	}

	if (rt.minimised) {
		const s32 slot = imguiOverlayMinimisedVisibleSlot(index);
		ImGui::SetNextWindowPos(imguiOverlayMinimisedSlotPos(slot < 0 ? 0 : slot), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(imguiOverlayCollapsedTitleWidth(def->title), rt.size.y), ImGuiCond_Always);
	}

	const bool wasMinimised = rt.minimised;
	// the title is drawn inside Begin, so the bold face and the palette's title
	// colour are on for exactly that
	ImGui::PushFont(imguiOverlayFontBold(), 0.0f);
	ImGui::PushStyleColor(ImGuiCol_Text, imguiOverlayPdColour(g_MenuColours[MENUDIALOGTYPE_DEFAULT].dialog_titlefg, 1.0f));
	const bool visible = ImGui::Begin(def->title, def->open);
	ImGui::PopStyleColor();
	ImGui::PopFont();
	const ImGuiWindow *w = ImGui::GetCurrentWindow();
	const bool collapsed = ImGui::IsWindowCollapsed();

	// Read back BEFORE the transition below, and only while the window is not
	// parked: a parked window has just had its pos and width forced to the stack
	// slot, so reading them here would overwrite its real home with the slot.
	// SizeFull, never w->Size -- for a collapsed window Size is the title bar.
	if (!wasMinimised) {
		rt.pos = w->Pos;
		rt.size = w->SizeFull;
		if (rt.size.y < 40.0f * g_ImGuiOverlayUiScale) {
			rt.size.y = defaultSize.y;
		}
		rt.haveGeometry = true;
	}

	rt.collapsed = collapsed;
	rt.live = true;

	// Right-click the TITLE BAR specifically. BeginPopupContextWindow would fire
	// anywhere in the window and collide with imguiOverlayDrawEntityContextMenu
	// on every tree node in Entities. A collapsed window still runs Begin, so a
	// parked window can be sent away too. The popup itself is opened at top
	// level in imguiOverlayRender -- a window-scoped popup never opens while
	// SkipItems is set, which is exactly the collapsed case.
	{
		ImGuiContext &g = *ImGui::GetCurrentContext();
		const ImRect title = w->TitleBarRect();

		if (g.HoveredWindow == w && ImGui::IsMouseClicked(ImGuiMouseButton_Right)
				&& ImGui::IsMouseHoveringRect(title.Min, title.Max, false)) {
			g_ImGuiOverlayCtxWindow = index;
			g_ImGuiOverlayCtxOpen = true;
		}
	}

	if (collapsed && !rt.minimised) {
		rt.minimised = true;
		imguiOverlayMinimisedPush(index);
	} else if (!collapsed && rt.minimised) {
		rt.minimised = false;
		imguiOverlayMinimisedErase(index);
		ImGui::SetWindowPos(rt.pos, ImGuiCond_Always);
		ImGui::SetWindowSize(rt.size, ImGuiCond_Always);
	}

	return visible;
}

// Menu label. Every title is "Fojo <label>"; fall back to the whole title if a
// row ever breaks that rule rather than chopping five characters off blindly.
static const char *imguiOverlayWindowLabel(const struct fojosWindow *def)
{
	return strncmp(def->title, "Fojo ", 5) == 0 ? def->title + 5 : def->title;
}

// Close any window whose gate has stopped holding. Runs before the menu draws
// so a gated-shut window does not show a stale tick for a frame.
static void imguiOverlayApplyWindowGates(void)
{
	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[i];
		if (def->gate && !def->gate()) {
			*def->open = false;
		}
	}
}

static void *imguiOverlaySettingsReadOpen(ImGuiContext *, ImGuiSettingsHandler *handler, const char *name)
{
	return strcmp(name, "Windows") == 0 ? handler : NULL;
}

static void imguiOverlaySettingsReadLine(ImGuiContext *, ImGuiSettingsHandler *, void *, const char *line)
{
	int value;

	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[i];
		const size_t keyLen = strlen(def->key);
		if (strncmp(line, def->key, keyLen) != 0 || line[keyLen] != '=') {
			continue;
		}

		const char *rest = line + keyLen + 1;
		if (sscanf(rest, "%d", &value) == 1) {
			*def->open = value != 0;
		}

		// Geometry is optional on the line, so a fojo-imgui.ini written before
		// this existed still loads -- it just has no record yet, and the first
		// frame adopts whatever ImGui remembered instead.
		struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[i];
		const char *tok;
		float px, py, sx, sy;
		int flag;
		bool havePos = false;
		bool haveSize = false;

		if ((tok = strstr(rest, "pos=")) != NULL && sscanf(tok, "pos=%f,%f", &px, &py) == 2) {
			rt.pos = ImVec2(px, py);
			havePos = true;
		}

		if ((tok = strstr(rest, "size=")) != NULL && sscanf(tok, "size=%f,%f", &sx, &sy) == 2
				&& sx > 0.0f && sy > 0.0f) {
			rt.size = ImVec2(sx, sy);
			haveSize = true;
		}

		rt.haveGeometry = havePos && haveSize;

		if ((tok = strstr(rest, "ws=")) != NULL && sscanf(tok, "ws=%d", &flag) == 1
				&& flag >= 0 && flag < kFojoWorkspaces) {
			rt.ws = flag;
		}

		if ((tok = strstr(rest, "sticky=")) != NULL && sscanf(tok, "sticky=%d", &flag) == 1) {
			rt.sticky = flag != 0;
		}

		if ((tok = strstr(rest, "collapsed=")) != NULL && sscanf(tok, "collapsed=%d", &flag) == 1) {
			rt.collapsed = flag != 0;
			// a window saved collapsed rejoins the stack in load order, so the
			// lower-left pile is the same one you left
			if (rt.collapsed && rt.haveGeometry) {
				rt.minimised = true;
				imguiOverlayMinimisedPush(i);
			}
		}

		return;
	}

	{
		int mode;

		if (sscanf(line, "RenderBg=%d", &mode) == 1) g_BgRenderEnabled = mode != 0;
	}

	for (s32 i = 0; i < g_ImGuiOverlaySettingsHookCount; ++i) {
		g_ImGuiOverlaySettingsHooks[i].readLine(line);
	}

	{
		int ws;

		if (sscanf(line, "Workspace=%d", &ws) == 1 && ws >= 0 && ws < kFojoWorkspaces) {
			g_ImGuiOverlayWorkspace = ws;
		}
	}

	{
		float fvalue;

		// Set the value only. The geometry on the other lines was written at
		// this same scale, so it must NOT be rescaled; the render loop notices
		// applied != current and applies the style alone.
		// Range-checked before assignment, as LoreScale is above: NaN compares
		// false against both clamp bounds, so a hand-edited "UiScale=nan" would
		// otherwise reach the style and trip imgui's own WindowMinSize assert.
		if (sscanf(line, "UiScale=%f", &fvalue) == 1
				&& fvalue >= kFojoUiScaleMin && fvalue <= kFojoUiScaleMax) {
			g_ImGuiOverlayUiScale = imguiOverlayUiScaleClamp(fvalue);
		}
	}

	{
		int flag;

		if (sscanf(line, "DevMode=%d", &flag) == 1) {
			g_ImGuiOverlayDevMode = flag != 0;
			g_ImGuiOverlayDevModeSession = g_ImGuiOverlayDevModeSession || g_ImGuiOverlayDevMode;
		}
		{
			float zoom;
			if (sscanf(line, "PanelZoom=%f", &zoom) == 1 && zoom >= kFojoPanelZoomMin && zoom <= kFojoPanelZoomMax) {
				g_ImGuiOverlayPanelZoom = zoom;
			}
		}
		if (sscanf(line, "Keyboard=%d", &flag) == 1) g_ImGuiOverlayKeyboardMode = flag == kFojoKbdSteam ? kFojoKbdSteam : kFojoKbdBuiltin;
		if (sscanf(line, "Face=%d", &flag) == 1) g_ImGuiOverlayFaceWanted = flag == kFojoFacePanel ? kFojoFacePanel : kFojoFaceWindows;
		if (strncmp(line, "PanelSection=", 13) == 0) snprintf(g_ImGuiOverlayPanelKey, sizeof(g_ImGuiOverlayPanelKey), "%s", line + 13);
		if (sscanf(line, "WindowDefaults=%d", &flag) == 1) g_ImGuiOverlayWindowDefaultsDone = flag != 0;
		if (sscanf(line, "ShowProps=%d", &flag) == 1) g_ImGuiOverlayShowPropMarkers = flag != 0;
		if (sscanf(line, "ShowPads=%d", &flag) == 1) g_ImGuiOverlayShowPadMarkers = flag != 0;
		if (sscanf(line, "ShowPadsAllRooms=%d", &flag) == 1) g_ImGuiOverlayPadMarkersAllRooms = flag != 0;
	}
}

static void imguiOverlaySettingsWriteAll(ImGuiContext *, ImGuiSettingsHandler *handler, ImGuiTextBuffer *buffer)
{
	buffer->appendf("[%s][Windows]\n", handler->TypeName);

	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[i];
		const struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[i];

		if (!rt.haveGeometry) {
			buffer->appendf("%s=%d ws=%d sticky=%d\n", def->key, *def->open, rt.ws, rt.sticky);
			continue;
		}

		buffer->appendf("%s=%d pos=%.0f,%.0f size=%.0f,%.0f collapsed=%d ws=%d sticky=%d\n",
				def->key, *def->open, rt.pos.x, rt.pos.y, rt.size.x, rt.size.y,
				rt.collapsed, rt.ws, rt.sticky);
	}

	buffer->appendf("RenderBg=%d\n", g_BgRenderEnabled);
	buffer->appendf("Workspace=%d\n", g_ImGuiOverlayWorkspace);
	buffer->appendf("UiScale=%.5f\n", g_ImGuiOverlayUiScale);
	buffer->appendf("DevMode=%d\n", g_ImGuiOverlayDevMode);
	buffer->appendf("Face=%d\n", g_ImGuiOverlayFaceWanted);
	buffer->appendf("Keyboard=%d\n", g_ImGuiOverlayKeyboardMode);
	buffer->appendf("PanelZoom=%.2f\n", g_ImGuiOverlayPanelZoom);
	if (g_ImGuiOverlayPanelKey[0]) {
		buffer->appendf("PanelSection=%s\n", g_ImGuiOverlayPanelKey);
	}
	buffer->appendf("WindowDefaults=%d\n", g_ImGuiOverlayWindowDefaultsDone);
	buffer->appendf("ShowProps=%d\n", g_ImGuiOverlayShowPropMarkers);
	buffer->appendf("ShowPads=%d\n", g_ImGuiOverlayShowPadMarkers);
	buffer->appendf("ShowPadsAllRooms=%d\n", g_ImGuiOverlayPadMarkersAllRooms);

	for (s32 i = 0; i < g_ImGuiOverlaySettingsHookCount; ++i) {
		g_ImGuiOverlaySettingsHooks[i].writeAll(buffer);
	}

	buffer->appendf("\n");
}

/**
 * A bit per open window, compared against itself frame to frame to notice a
 * window opening or closing. Never persisted, so the bit assignment is free to
 * follow the table.
 */
static u32 imguiOverlayGetWindowState(void)
{
	u32 state = 0;

	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		if (*g_ImGuiOverlayWindowDefs[i].open) {
			state |= 1u << i;
		}
	}

	return state;
}

/**
 * A cheap hash of every window's geometry, compared against itself frame to
 * frame to notice a drag or a resize. Never persisted; it only decides whether
 * the ini is worth marking dirty.
 */
static u32 imguiOverlayGeometryFingerprint(void)
{
	u32 h = 2166136261u;

	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		const struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[i];
		const s32 v[5] = {
			(s32)rt.pos.x, (s32)rt.pos.y, (s32)rt.size.x, (s32)rt.size.y,
			(rt.collapsed ? 1 : 0) | (rt.minimised ? 2 : 0)
				| (rt.sticky ? 4 : 0) | (rt.ws << 3),
		};

		for (s32 k = 0; k < 5; ++k) {
			h = (h ^ (u32)v[k]) * 16777619u;
		}
	}

	return h;
}

void imguiOverlaySaveWindowState(void)
{
	ImGui::MarkIniSettingsDirty();
	ImGui::SaveIniSettingsToDisk(g_ImGuiOverlayIniPath);
}

/**
 * The menu a right-click on a window's title bar opens: which floor it lives
 * on, whether it follows you everywhere, and the two housekeeping items.
 */
static void imguiOverlayDrawWindowContextMenu(void)
{
	if (g_ImGuiOverlayCtxOpen) {
		ImGui::OpenPopup("FojoWindowCtx");
		g_ImGuiOverlayCtxOpen = false;
	}

	if (!ImGui::BeginPopup("FojoWindowCtx")) {
		return;
	}

	if (g_ImGuiOverlayCtxWindow < 0 || g_ImGuiOverlayCtxWindow >= g_ImGuiOverlayWindowCount) {
		ImGui::EndPopup();
		return;
	}

	const s32 index = g_ImGuiOverlayCtxWindow;
	const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[index];
	struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[index];

	ImGui::SeparatorText(imguiOverlayWindowLabel(def));

	for (s32 ws = 0; ws < kFojoWorkspaces; ++ws) {
		char label[32];
		snprintf(label, sizeof(label), "Send to floor %d", ws + 1);

		if (ImGui::MenuItem(label, NULL, !rt.sticky && rt.ws == ws, !rt.sticky)) {
			rt.ws = ws;
		}
	}

	ImGui::Separator();

	if (ImGui::MenuItem("Sticky (all floors)", NULL, rt.sticky)) {
		rt.sticky = !rt.sticky;
		if (!rt.sticky) {
			// landing it where you are beats landing it on whichever floor it
			// happened to be on before it went sticky
			rt.ws = g_ImGuiOverlayWorkspace;
		}
	}

	if (ImGui::MenuItem("Reset position")) {
		// haveGeometry = false used to fall through to FirstUseEver, which
		// ImGui ignores for a window it has already seen, so reset did nothing
		// visible. Put it on its first-open spot instead.
		imguiOverlayFirstOpenGeometry(index, &rt.pos, &rt.size);
		rt.haveGeometry = true;
		rt.collapsed = false;
		rt.minimised = false;
		imguiOverlayMinimisedErase(index);
		rt.live = false;
	}

	ImGui::Separator();

	if (ImGui::MenuItem("Close")) {
		*def->open = false;
	}

	ImGui::EndPopup();
}
static bool g_ImGuiOverlayBarOpen = false;
static bool g_ImGuiOverlayBarJustOpened = false;
static char g_ImGuiOverlayBarQuery[128];
static s32 g_ImGuiOverlayBarSel = 0;
static struct imguiOverlayBarHit g_ImGuiOverlayBarHits[kFojoBarMaxHits];
static s32 g_ImGuiOverlayBarHitCount = 0;
static s32 g_ImGuiOverlayBarVerb = -1;      // command row waiting for its argument, or -1
static s32 g_ImGuiOverlayBarYankInto = -1;  // "a prefix: the top hit is yanked here instead of acted on
s32 g_ImGuiOverlayBarPick = -1;      // spawn verb: catalog row picked, now asking where; -1 = asking what
s32 g_ImGuiOverlayBarPickKind = 0;   // spawn verb: which catalog, copied from the verb's pickKind

static void imguiOverlayCmdFloor1(void) { g_ImGuiOverlayWorkspace = 0; }
static void imguiOverlayCmdFloor2(void) { g_ImGuiOverlayWorkspace = 1; }
static void imguiOverlayCmdFloor3(void) { g_ImGuiOverlayWorkspace = 2; }
static void imguiOverlayCmdFloor4(void) { g_ImGuiOverlayWorkspace = 3; }

static void imguiOverlayCmdCloseAll(void)
{
	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		*g_ImGuiOverlayWindowDefs[i].open = false;
	}
}

static void imguiOverlayCmdResetPositions(void)
{
	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[i];
		rt.haveGeometry = false;
		rt.minimised = false;
		rt.live = false;
	}

	g_ImGuiOverlayMinimisedCount = 0;
}
static void imguiOverlayCmdRenderBg(void)     { g_BgRenderEnabled = !g_BgRenderEnabled; imguiOverlaySaveWindowState(); }
static void imguiOverlayCmdHide(void)        { imguiOverlaySetVisible(false); }
// The prop behind the anchor a verb is about to receive, when there is one.
// Set beside where/eye in both activation paths and cleared after the verb
// runs, so a verb that wants the thing rather than the point can have it.
static struct prop *g_ImGuiOverlayAnchorProp = NULL;

// Teleport takes an anchor: a register or any pad / chr / prop / room
void imguiOverlayVerbTeleport(const struct coord *where, bool eye, const char *label)
{
	g_ImGuiTeleportPos = *where;
	g_ImGuiTeleportEye = eye;
	g_ImGuiTeleportProp = g_ImGuiOverlayAnchorProp;
	g_ImGuiTeleportPending = true;
	sysLogPrintf(LOG_NOTE, "IMGUI: teleport -> %s (%.1f %.1f %.1f)", label, where->x, where->y, where->z);
}

// Spawn verbs: what, then where. Live only - a spawn never mints a pad
// (pad minting is explicit, #307), so nothing here reaches the journal.
void imguiOverlayQueueSpawn(s32 kind, s32 index, bool crosshair, const struct coord *where, const char *label)
{
	g_ImGuiSpawnKind = kind;
	g_ImGuiSpawnIndex = index;
	g_ImGuiSpawnCrosshair = crosshair;
	if (where) g_ImGuiSpawnPos = *where;
	g_ImGuiSpawnProp = crosshair ? NULL : g_ImGuiOverlayAnchorProp;
	g_ImGuiSpawnPending = true;
	sysLogPrintf(LOG_NOTE, "IMGUI: spawn %s -> %s", imguiOverlayPickName(kind, index), label);
}

// "" takes where jo stands; "a then enter on it copies it up
static void imguiOverlayCmdYankPos(void)
{
	if (g_Vars.currentplayer && g_Vars.currentplayer->prop) {
		char label[48];
		const struct coord *p = &g_Vars.currentplayer->prop->pos;
		snprintf(label, sizeof(label), "pos %.0f %.0f %.0f", p->x, p->y, p->z);
		imguiOverlayRegSetPos(kFojoRegUnnamed, p, true, label);
	}
}
static void imguiOverlayCmdShowProps(void)   { g_ImGuiOverlayShowPropMarkers = !g_ImGuiOverlayShowPropMarkers; imguiOverlaySaveWindowState(); }
static void imguiOverlayCmdShowPads(void)    { g_ImGuiOverlayShowPadMarkers = !g_ImGuiOverlayShowPadMarkers; imguiOverlaySaveWindowState(); }
static void imguiOverlayCmdShowPadsAll(void) { g_ImGuiOverlayPadMarkersAllRooms = !g_ImGuiOverlayPadMarkersAllRooms; imguiOverlaySaveWindowState(); }

static void imguiOverlayCmdPauseAi(void)     { chraiSetPaused(1); }
static void imguiOverlayCmdResumeAi(void)    { chraiSetPaused(0); }

static struct fojosCommand g_ImGuiOverlayCommandDefs[FOJOS_MAX_COMMANDS];
static s32 g_ImGuiOverlayCommandCount = 0;

s32 fojosRegisterCommand(const struct fojosCommand *command)
{
	if (!command || !command->name || !command->run) {
		return -1;
	}
	if (g_ImGuiOverlayCommandCount >= FOJOS_MAX_COMMANDS) {
		sysLogPrintf(LOG_ERROR, "IMGUI: no room for command %s (%d registered)", command->name, g_ImGuiOverlayCommandCount);
		return -1;
	}
	s32 at = g_ImGuiOverlayCommandCount;
	while (at > 0 && g_ImGuiOverlayCommandDefs[at - 1].order > command->order) {
		g_ImGuiOverlayCommandDefs[at] = g_ImGuiOverlayCommandDefs[at - 1];
		--at;
	}
	g_ImGuiOverlayCommandDefs[at] = *command;
	++g_ImGuiOverlayCommandCount;
	return 0;
}

static const struct fojosCommand g_ImGuiOverlayBuiltinCommands[] = {
	{  10, "Go to floor 1",            imguiOverlayCmdFloor1 },
	{  20, "Go to floor 2",            imguiOverlayCmdFloor2 },
	{  30, "Go to floor 3",            imguiOverlayCmdFloor3 },
	{  40, "Go to floor 4",            imguiOverlayCmdFloor4 },
	{  50, "Close all windows",        imguiOverlayCmdCloseAll },
	{  60, "Reset window positions",   imguiOverlayCmdResetPositions },
	{  90, "Toggle render bg",         imguiOverlayCmdRenderBg },
	{ 120, "Hide the debugger",        imguiOverlayCmdHide },
	{ 130, "Show props",               imguiOverlayCmdShowProps },
	{ 140, "Show pads",                imguiOverlayCmdShowPads },
	{ 150, "Show pads: every room",    imguiOverlayCmdShowPadsAll },
	{ 200, "Yank position",            imguiOverlayCmdYankPos },
	{ 280, "Pause ailists",            imguiOverlayCmdPauseAi },
	{ 290, "Resume ailists",           imguiOverlayCmdResumeAi },
};

static char imguiOverlayBarLower(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/**
 * Subsequence match with a score. Every query character must appear in the
 * candidate, in order, but not adjacently -- "sknm" finds "Skin Match".
 *
 * ImGuiTextFilter, which the panels use, is substring-only and carries no
 * score, so it cannot rank. Ranking is the whole difference between a filter
 * box and a bar you can type three letters into and hit enter.
 */
// A query that is a number - decimal, or 0x-prefixed hex - names a thing by
// its number: a chrnum, an object's tag or pad, a prop index. The fuzzy
// matcher sees the label's hex spelling, so `0x42` already finds `chr 0x0042`;
// this is what lets `66` find it too, and makes an exact number a top hit
// instead of a subsequence somewhere in the label.
static bool imguiOverlayBarQueryNumber(const char *query, s32 *out)
{
	char *end = NULL;
	long v;

	if (!query[0]) return false;
	v = strtol(query, &end, 0);
	if (end == query || *end != '\0') return false;
	*out = (s32)v;
	return true;
}

// the number match for a chr: chrnum; for an object: tag, then pad
static bool imguiOverlayBarNumberHitsProp(struct prop *prop, s32 n)
{
	if (!prop) return false;
	if ((prop->type == PROPTYPE_CHR || prop->type == PROPTYPE_PLAYER) && prop->chr) {
		return (u16)prop->chr->chrnum == (u16)n;
	}
	if ((prop->type == PROPTYPE_OBJ || prop->type == PROPTYPE_DOOR || prop->type == PROPTYPE_WEAPON) && prop->obj) {
		const s32 tag = objGetTagNum(prop->obj);
		if (tag >= 0 && tag == n) return true;
		if (prop->obj->pad >= 0 && (u16)prop->obj->pad == (u16)n) return true;
	}
	return false;
}

static bool imguiOverlayBarFuzzy(const char *cand, const char *query, s32 *outScore)
{
	s32 score = 0;
	s32 run = 0;
	s32 ci = 0;
	s32 firstHit = -1;

	if (!query[0]) {
		*outScore = 0;
		return true;
	}

	for (s32 qi = 0; query[qi]; ++qi) {
		const char q = imguiOverlayBarLower(query[qi]);
		bool found = false;

		if (q == ' ') {
			continue;
		}

		while (cand[ci]) {
			const char c = imguiOverlayBarLower(cand[ci]);
			const bool wordStart = ci == 0
				|| (cand[ci - 1] == ' ' || cand[ci - 1] == '_' || cand[ci - 1] == '-'
					|| cand[ci - 1] == '/' || cand[ci - 1] == '.');

			if (c == q) {
				if (firstHit < 0) {
					firstHit = ci;
				}

				score += 1 + run * 5 + (wordStart ? 8 : 0);
				run++;
				ci++;
				found = true;
				break;
			}

			run = 0;
			ci++;
		}

		if (!found) {
			return false;
		}
	}

	// a hit near the front, in a short name, beats the same hit buried in a
	// long one -- "Stage" should outrank "Skin Match" for "sta"
	score -= firstHit;
	score += 40 - (s32)strlen(cand);
	*outScore = score;
	return true;
}

static void imguiOverlayBarPush(s32 kind, s32 index, struct prop *prop, s32 score,
		const char *label, const char *detail, const struct fojosRef *ref = NULL)
{
	s32 slot;

	if (g_ImGuiOverlayBarHitCount < kFojoBarMaxHits) {
		slot = g_ImGuiOverlayBarHitCount++;
	} else {
		// full: replace the current worst IN PLACE, keeping the count. an
		// earlier version set the count to `worst` and appended, which quietly
		// threw away every result after it.
		s32 worst = 0;

		for (s32 i = 1; i < g_ImGuiOverlayBarHitCount; ++i) {
			if (g_ImGuiOverlayBarHits[i].score < g_ImGuiOverlayBarHits[worst].score) {
				worst = i;
			}
		}

		if (g_ImGuiOverlayBarHits[worst].score >= score) {
			return;
		}

		slot = worst;
	}

	struct imguiOverlayBarHit &hit = g_ImGuiOverlayBarHits[slot];
	hit.kind = kind;
	hit.index = index;
	hit.prop = prop;
	hit.score = score;
	if (ref) {
		hit.ref = *ref;
	} else {
		memset(&hit.ref, 0, sizeof(hit.ref));
		hit.ref.owner = -1;
		hit.ref.id = -1;
		hit.ref.sub = -1;
		hit.ref.via = -1;
	}
	hit.where.x = hit.where.y = hit.where.z = 0.0f;
	hit.whereIsEye = false;
	snprintf(hit.label, sizeof(hit.label), "%s", label);
	snprintf(hit.detail, sizeof(hit.detail), "%s", detail ? detail : "");
}

// _ : the running stage's pads, by name or by number
static s32 imguiOverlayBarPadVisit(const struct fojosRef *ref, const char *name, void *vctx)
{
	const struct imguiOverlayBarAssetCtx *ctx = (const struct imguiOverlayBarAssetCtx *)vctx;
	char detail[32];
	struct pad pad;
	s32 score;

	if (ctx->wanted >= 0) {
		if (ref->sub != ctx->wanted) {
			return 1;
		}

		score = 1000;
	} else if (!imguiOverlayBarFuzzy(name, ctx->q, &score)) {
		return 1;
	}

	if (imguiOverlayPadUnpack(ref, &pad)) {
		snprintf(detail, sizeof(detail), "pad 0x%04x  room %d", ref->sub, pad.room);
	} else {
		snprintf(detail, sizeof(detail), "pad 0x%04x", ref->sub);
	}

	imguiOverlayBarPush(kFojoBarPad, -1, NULL, score, name, detail, ref);
	return 1;
}

// "_3412" means that number, not a name containing it
static s32 imguiOverlayBarWantedNumber(const char *q)
{
	if (q[0] == '\0') {
		return -1;
	}

	for (const char *c = q; *c; ++c) {
		if (*c < '0' || *c > '9') {
			return -1;
		}
	}

	return atoi(q);
}

static void imguiOverlayBarSearchPads(const char *q)
{
	struct imguiOverlayBarAssetCtx ctx;
	ctx.q = q;
	ctx.kind = kFojoBarPad;
	ctx.wanted = imguiOverlayBarWantedNumber(q);
	imguiOverlayForEachPad(imguiOverlayBarPadVisit, &ctx);
}

void fojosBarEmit(s32 corpus, s32 score, const char *label, const char *detail, const struct fojosRef *ref)
{
	if (corpus >= 0 && corpus < g_ImGuiOverlayBarCorpusCount && label) {
		imguiOverlayBarPush(kFojoBarCorpus, corpus, NULL, score, label, detail, ref);
	}
}

bool fojosBarFuzzy(const char *candidate, const char *query, s32 *score)
{
	return imguiOverlayBarFuzzy(candidate, query, score);
}

// ! : one corpus for going places. Pads by name or number (live stage),
// chrs and props by their entity label, rooms by number. Every hit carries
// its world position, and activating one hands it to modSpectateTeleport
// after the frame. Turn noclip on first if there are walls in the way.
static s32 imguiOverlayBarTeleportPadVisit(const struct fojosRef *ref, const char *name, void *vctx)
{
	const struct imguiOverlayBarAssetCtx *ctx = (const struct imguiOverlayBarAssetCtx *)vctx;
	struct pad pad;
	s32 score;

	if (ctx->wanted >= 0) {
		if (ref->sub != ctx->wanted) return 1;
		score = 1000;
	} else if (!imguiOverlayBarFuzzy(name, ctx->q, &score)) {
		return 1;
	}

	if (!imguiOverlayPadUnpack(ref, &pad)) {
		return 1;
	}

	char detail[32];
	snprintf(detail, sizeof(detail), "go: pad 0x%04x  room %d", ref->sub, pad.room);
	imguiOverlayBarPush(kFojoBarTeleport, -1, NULL, score, name, detail, ref);

	// the push copies the ref; the position rides on the newest hit for it
	for (s32 i = 0; i < g_ImGuiOverlayBarHitCount; ++i) {
		struct imguiOverlayBarHit &hit = g_ImGuiOverlayBarHits[i];
		if (hit.kind == kFojoBarTeleport && hit.ref.drive == FOJOS_REF_PAD && hit.ref.sub == ref->sub && hit.ref.id == ref->id) {
			hit.where = pad.pos;
			hit.whereIsEye = false;
		}
	}

	return 1;
}

static void imguiOverlayBarSearchTeleport(const char *q)
{
	bool numeric = q[0] != '\0';
	s32 score;

	for (const char *c = q; *c; ++c) {
		if (*c < '0' || *c > '9') { numeric = false; break; }
	}

	// pads
	{
		struct imguiOverlayBarAssetCtx ctx;
		ctx.q = q;
		ctx.kind = kFojoBarTeleport;
		ctx.wanted = numeric ? atoi(q) : -1;
		imguiOverlayForEachPad(imguiOverlayBarTeleportPadVisit, &ctx);
	}

	// rooms, by number only
	if (numeric && g_Rooms) {
		const s32 room = atoi(q);
		if (room > 0 && room < g_Vars.roomcount) {
			char label[32];
			snprintf(label, sizeof(label), "room 0x%03x", room);
			imguiOverlayBarPush(kFojoBarTeleport, room, NULL, 900, label, "go: room centre");
			for (s32 i = 0; i < g_ImGuiOverlayBarHitCount; ++i) {
				struct imguiOverlayBarHit &hit = g_ImGuiOverlayBarHits[i];
				if (hit.kind == kFojoBarTeleport && hit.prop == NULL && hit.index == room && hit.ref.drive != FOJOS_REF_PAD) {
					hit.where = g_Rooms[room].centre;
					hit.whereIsEye = true;
				}
			}
		}
	}

	// entities, the same walk the @ corpus does
	if (q[0]) {
		char label[80];
		s32 qn = 0;
		const bool qnum = imguiOverlayBarQueryNumber(q, &qn);

		if (chrsGetNumSlots() > 0) {
			for (s32 i = 0; i < chrsGetNumSlots(); ++i) {
				struct chrdata *chr = chrslotGet(i);
				if (chr->chrnum < 0 || !chr->prop) continue;
				imguiOverlayEntityLabel(chr->prop, label, sizeof(label));
				if ((qnum && imguiOverlayBarNumberHitsProp(chr->prop, qn) && (score = 3000))
						|| imguiOverlayBarFuzzy(label, q, &score)) {
					char detail[32];
					snprintf(detail, sizeof(detail), "go: chr 0x%04x", (u16)chr->chrnum);
					imguiOverlayBarPush(kFojoBarTeleport, i, chr->prop, score, label, detail);
					for (s32 h = 0; h < g_ImGuiOverlayBarHitCount; ++h) {
						struct imguiOverlayBarHit &hit = g_ImGuiOverlayBarHits[h];
						if (hit.kind == kFojoBarTeleport && hit.prop == chr->prop) {
							hit.where = chr->prop->pos;
							hit.whereIsEye = true;
						}
					}
				}
			}
		}

		struct prop *prop = g_Vars.activeprops;
		for (s32 i = 0; prop && prop != g_Vars.pausedprops && i <= g_Vars.maxprops; ++i) {
			struct prop *next = prop->next;
			if (!imguiOverlayPropIsCurrent(prop)) break;
			if (prop->type != PROPTYPE_CHR && prop->type != PROPTYPE_PLAYER) {
				imguiOverlayEntityLabel(prop, label, sizeof(label));
				if ((qnum && imguiOverlayBarNumberHitsProp(prop, qn) && (score = 2996))
						|| imguiOverlayBarFuzzy(label, q, &score)) {
					imguiOverlayBarPush(kFojoBarTeleport, i, prop, score - 6, label, "go: prop");
					for (s32 h = 0; h < g_ImGuiOverlayBarHitCount; ++h) {
						struct imguiOverlayBarHit &hit = g_ImGuiOverlayBarHits[h];
						if (hit.kind == kFojoBarTeleport && hit.prop == prop) {
							hit.where = prop->pos;
							hit.whereIsEye = true;
						}
					}
				}
			}
			prop = next;
		}
	}
}

// the argument stage: registers that can anchor, then every target
static void imguiOverlayBarSearchAnchor(const char *q)
{
	s32 score;

	for (s32 i = 0; i < kFojoRegCount; ++i) {
		const imguiOverlayRegister &r = g_ImGuiRegs[i];
		struct coord where;
		bool eye;
		char label[96];

		if (r.kind == kFojoRegNone) continue;
		snprintf(label, sizeof(label), "%s  %s", imguiOverlayRegName(i), r.label);

		// "a typed in the stage picks a outright; anything else fuzzes the label
		if (q[0] == '"' && q[1]) {
			if (imguiOverlayRegIndex(q[1]) != i) continue;
			score = 9000;
		} else if (!imguiOverlayBarFuzzy(label, q, &score)) {
			continue;
		}

		if (!imguiOverlayRegAnchor(&r, &where, &eye)) {
			imguiOverlayBarPush(kFojoBarRegister, i, NULL, score + 4000, label, "register  stale");
			continue;
		}

		imguiOverlayBarPush(kFojoBarRegister, i, NULL, score + 5000, label, "register");
		for (s32 h = 0; h < g_ImGuiOverlayBarHitCount; ++h) {
			struct imguiOverlayBarHit &hit = g_ImGuiOverlayBarHits[h];
			if (hit.kind == kFojoBarRegister && hit.index == i) { hit.where = where; hit.whereIsEye = eye; }
		}
	}

	if (!(q[0] == '"' && q[1])) {
		imguiOverlayBarSearchTeleport(q);
	}
}

// a pick verb's first stage: its catalog, fuzzed
static void imguiOverlayBarSearchPick(const char *q)
{
	const s32 kind = g_ImGuiOverlayBarPickKind;
	const s32 n = imguiOverlayPickCount(kind);
	s32 score;

	for (s32 i = 0; i < n; ++i) {
		char label[80];
		char detail[32];

		snprintf(label, sizeof(label), "%s", imguiOverlayPickName(kind, i));

		if (q[0]) {
			if (!imguiOverlayBarFuzzy(label, q, &score)) continue;
		} else {
			score = 1000 - i; // catalog order
		}

		detail[0] = '\0';
		if (g_ImGuiOverlayPickCatalog.detail) {
			g_ImGuiOverlayPickCatalog.detail(kind, i, detail, sizeof(detail));
		}

		imguiOverlayBarPush(kFojoBarPick, i, NULL, score, label, detail);
	}
}

// " sigil: registers. `"` lists them, `"a` shows a and offers to copy ""
// into it, `"a<query>` runs the ordinary search and yanks the top hit.
static bool imguiOverlayBarSearchRegisters(const char *q)
{
	const s32 idx = imguiOverlayRegIndex(q[0]);

	g_ImGuiOverlayBarYankInto = -1;

	if (q[0] == '\0') {
		for (s32 i = 0; i < kFojoRegCount; ++i) {
			const imguiOverlayRegister &r = g_ImGuiRegs[i];
			if (r.kind == kFojoRegNone) continue;
			char label[96];
			snprintf(label, sizeof(label), "%s  %s", imguiOverlayRegName(i), r.label);
			imguiOverlayBarPush(kFojoBarRegister, i, NULL, 100 - i, label,
					imguiOverlayRegIsLive(&r) ? "register" : "register  stale");
		}
		return true;
	}

	if (idx < 0) {
		return true; // not a register letter: nothing
	}

	if (q[1] == '\0') {
		const imguiOverlayRegister &r = g_ImGuiRegs[idx];
		if (r.kind != kFojoRegNone) {
			char label[96];
			snprintf(label, sizeof(label), "%s  %s", imguiOverlayRegName(idx), r.label);
			imguiOverlayBarPush(kFojoBarRegister, idx, NULL, 200, label,
					imguiOverlayRegIsLive(&r) ? "register" : "register  stale");
		}
		if (idx != kFojoRegUnnamed && g_ImGuiRegs[kFojoRegUnnamed].kind != kFojoRegNone) {
			char label[96];
			snprintf(label, sizeof(label), "yank \"\" into %s  (%s)", imguiOverlayRegName(idx), g_ImGuiRegs[kFojoRegUnnamed].label);
			imguiOverlayBarPush(kFojoBarYankHere, idx, NULL, 150, label, "yank");
		}
		return true;
	}

	// "a<query>: fall through to the ordinary search on the rest, yank on enter
	g_ImGuiOverlayBarYankInto = idx;
	return false;
}

static void imguiOverlayBarSearch(void)
{
	const char *q = g_ImGuiOverlayBarQuery;
	bool wantWindows = true;
	bool wantEntities = true;
	bool wantCommands = true;
	s32 wantCorpus = -1;      // opt-in: thousands of rows would swamp a bare query
	bool wantPads = false;
	bool wantTeleport = false;
	s32 score;

	g_ImGuiOverlayBarHitCount = 0;

	// a verb is waiting for its argument: registers first, then targets
	if (g_ImGuiOverlayBarVerb >= 0) {
		if (g_ImGuiOverlayCommandDefs[g_ImGuiOverlayBarVerb].argKind == kFojoArgPick) {
			if (g_ImGuiOverlayBarPick < 0) {
				imguiOverlayBarSearchPick(q);
				goto sort;
			}
			// enter on an empty query spawns at the crosshair
			if (!q[0] || imguiOverlayBarFuzzy("crosshair", q, &score)) {
				imguiOverlayBarPush(kFojoBarCrosshair, -1, NULL, 20000, "crosshair",
						g_ImGuiOverlayPickCatalog.hereDetail ? g_ImGuiOverlayPickCatalog.hereDetail() : "where you look");
			}
		}
		imguiOverlayBarSearchAnchor(q);
		goto sort;
	}

	// " : registers. May fall through with a yank target armed.
	if (q[0] == '"') {
		if (imguiOverlayBarSearchRegisters(q + 1)) {
			goto sort;
		}
		q += 2;
		while (*q == ' ') q++;
	} else {
		g_ImGuiOverlayBarYankInto = -1;
	}

	// sigils bind at position 0 only
	if (q[0] == '`')      { wantEntities = wantCommands = false; q++; }
	else if (q[0] == '@') { wantWindows = wantCommands = false;  q++; }
	else if (q[0] == '>') { wantWindows = wantEntities = false;  q++; }
	else if (q[0] == '_') { wantWindows = wantEntities = wantCommands = false; wantPads = true; q++; }
	else if (q[0] == '!') { wantWindows = wantEntities = wantCommands = false; wantTeleport = true; q++; }
	// a registered corpus: # files, / stages, % textures when the modloader is there
	else if ((wantCorpus = imguiOverlayBarCorpusForSigil(q[0])) >= 0) { wantWindows = wantEntities = wantCommands = false; q++; }
	else if (!strncmp(q, "\xE2\x98\x95", 3)) {
		// the coffee cup, U+2615, alias for pad: - Doak's coasters. Some
		// keyboards append the emoji variation selector U+FE0F; eat it too.
		wantWindows = wantEntities = wantCommands = false; wantPads = true; q += 3;
		if (!strncmp(q, "\xEF\xB8\x8F", 3)) { q += 3; }
	}
	else if (q[0] == '\\') { q++; }

	while (*q == ' ') {
		q++;
	}

	if (wantWindows) {
		for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
			const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[i];
			const struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[i];
			const char *label = imguiOverlayWindowLabel(def);
			char detail[32];

			if ((def->gate && !def->gate()) || !imguiOverlayWindowAvailable(i)) {
				continue;
			}

			if (!imguiOverlayBarFuzzy(label, q, &score)) {
				continue;
			}

			if (rt.sticky) {
				snprintf(detail, sizeof(detail), "window  all floors");
			} else {
				snprintf(detail, sizeof(detail), "window  floor %d", rt.ws + 1);
			}

			imguiOverlayBarPush(kFojoBarWindow, i, NULL, score + (*def->open ? 2 : 0),
					label, detail);
		}
	}

	if (wantCommands) {
		for (s32 i = 0; i < g_ImGuiOverlayCommandCount; ++i) {
			if (imguiOverlayBarFuzzy(g_ImGuiOverlayCommandDefs[i].name, q, &score)) {
				imguiOverlayBarPush(kFojoBarCommand, i, NULL, score,
						g_ImGuiOverlayCommandDefs[i].name, "command");
			}
		}
	}

	// Entities are walked live, not indexed: props come and go. Only while the
	// bar is open, and only the active list, which the Entities panel already
	// walks once a frame.
	if (wantEntities && q[0]) {
		char label[80];
		s32 qn = 0;
		const bool qnum = imguiOverlayBarQueryNumber(q, &qn);

		if (chrsGetNumSlots() > 0) {
			for (s32 i = 0; i < chrsGetNumSlots(); ++i) {
				struct chrdata *chr = chrslotGet(i);

				if (chr->chrnum < 0 || !chr->prop) {
					continue;
				}

				imguiOverlayEntityLabel(chr->prop, label, sizeof(label));

				if (qnum && imguiOverlayBarNumberHitsProp(chr->prop, qn)) {
					imguiOverlayBarPush(kFojoBarEntity, i, chr->prop, 3000, label, "chr by number");
				} else if (imguiOverlayBarFuzzy(label, q, &score)) {
					char detail[32];
					snprintf(detail, sizeof(detail), "chr 0x%04x", (u16)chr->chrnum);
					imguiOverlayBarPush(kFojoBarEntity, i, chr->prop, score, label, detail);
				}
			}
		}

		struct prop *prop = g_Vars.activeprops;

		for (s32 i = 0; prop && prop != g_Vars.pausedprops && i <= g_Vars.maxprops; ++i) {
			struct prop *next = prop->next;

			if (!imguiOverlayPropIsCurrent(prop)) {
				break;
			}

			if (prop->type != PROPTYPE_CHR && prop->type != PROPTYPE_PLAYER) {
				imguiOverlayEntityLabel(prop, label, sizeof(label));

				if (qnum && imguiOverlayBarNumberHitsProp(prop, qn)) {
					imguiOverlayBarPush(kFojoBarEntity, i, prop, 2990, label, "prop by number");
				} else if (imguiOverlayBarFuzzy(label, q, &score)) {
					imguiOverlayBarPush(kFojoBarEntity, i, prop, score - 6, label, imguiOverlayPropTypeName(prop->type));
				}
			}

			prop = next;
		}
	}

	if (wantCorpus >= 0) {
		g_ImGuiOverlayBarCorpora[wantCorpus].search(q, wantCorpus);
	}

	if (wantPads) {
		// live only: the running stage's pad file
		imguiOverlayBarSearchPads(q);
	}

	if (wantTeleport) {
		// ! is a shortcut into the teleport argument stage
		imguiOverlayBarSearchAnchor(q);
	}

sort:
	// insertion sort: at most kFojoBarMaxHits, and almost always far fewer
	for (s32 i = 1; i < g_ImGuiOverlayBarHitCount; ++i) {
		const struct imguiOverlayBarHit key = g_ImGuiOverlayBarHits[i];
		s32 j = i - 1;

		while (j >= 0 && g_ImGuiOverlayBarHits[j].score < key.score) {
			g_ImGuiOverlayBarHits[j + 1] = g_ImGuiOverlayBarHits[j];
			j--;
		}

		g_ImGuiOverlayBarHits[j + 1] = key;
	}

	if (g_ImGuiOverlayBarSel >= g_ImGuiOverlayBarHitCount) {
		g_ImGuiOverlayBarSel = g_ImGuiOverlayBarHitCount ? g_ImGuiOverlayBarHitCount - 1 : 0;
	}
}

// what a hit is, as a register value; false for hits that are not things
static bool imguiOverlayRegFromHit(const struct imguiOverlayBarHit *hit, imguiOverlayRegister *out)
{
	memset(out, 0, sizeof(*out));
	out->chrnum = -1;
	out->ref.owner = -1; out->ref.id = -1; out->ref.sub = -1; out->ref.via = -1;

	switch (hit->kind) {
	case kFojoBarEntity:
	case kFojoBarTeleport:
		if (hit->prop && imguiOverlayPropIsCurrent(hit->prop)) {
			imguiOverlayRegSetProp(kFojoRegLastYank, hit->prop);
			*out = g_ImGuiRegs[kFojoRegLastYank];
			return true;
		}
		if (hit->ref.drive == FOJOS_REF_PAD) {
			imguiOverlayRegSetPad(kFojoRegLastYank, hit->ref.sub);
			*out = g_ImGuiRegs[kFojoRegLastYank];
			return true;
		}
		if (hit->kind == kFojoBarTeleport && hit->index > 0 && hit->index < g_Vars.roomcount) {
			imguiOverlayRegSetRoom(kFojoRegLastYank, hit->index);
			*out = g_ImGuiRegs[kFojoRegLastYank];
			return true;
		}
		return false;
	case kFojoBarPad:
		if (hit->ref.drive == FOJOS_REF_PAD) {
			imguiOverlayRegSetPad(kFojoRegLastYank, hit->ref.sub);
			*out = g_ImGuiRegs[kFojoRegLastYank];
			return true;
		}
		return false;
	case kFojoBarRegister:
		*out = g_ImGuiRegs[hit->index];
		return out->kind != kFojoRegNone;
	default:
		return false;
	}
}

static void imguiOverlayBarActivate(const struct imguiOverlayBarHit *hit)
{
	// "a<query> + enter: yank the hit, do not act on it
	if (g_ImGuiOverlayBarYankInto >= 0) {
		imguiOverlayRegister r;
		if (imguiOverlayRegFromHit(hit, &r)) {
			imguiOverlayRegYank(g_ImGuiOverlayBarYankInto, &r);
		} else {
			sysLogPrintf(LOG_NOTE, "IMGUI: %s: nothing to yank from that hit", imguiOverlayRegName(g_ImGuiOverlayBarYankInto));
		}
		g_ImGuiOverlayBarYankInto = -1;
		g_ImGuiOverlayBarOpen = false;
		return;
	}

	// the argument stage: hand the anchor to the waiting verb
	if (g_ImGuiOverlayBarVerb >= 0) {
		const struct fojosCommand *def = &g_ImGuiOverlayCommandDefs[g_ImGuiOverlayBarVerb];
		struct coord where = hit->where;
		bool eye = hit->whereIsEye;
		bool ok = hit->kind == kFojoBarTeleport;

		// a spawn verb's first stage: the pick, then stay open and ask where
		if (def->argKind == kFojoArgPick && g_ImGuiOverlayBarPick < 0) {
			if (hit->kind == kFojoBarPick) {
				g_ImGuiOverlayBarPick = hit->index;
				g_ImGuiOverlayBarQuery[0] = '\0';
				g_ImGuiOverlayBarSel = 0;
				g_ImGuiOverlayBarJustOpened = true;
			}
			return;
		}

		if (hit->kind == kFojoBarCrosshair) {
			imguiOverlayQueueSpawn(g_ImGuiOverlayBarPickKind, g_ImGuiOverlayBarPick, true, NULL, "crosshair");
			g_ImGuiOverlayBarPick = -1;
			g_ImGuiOverlayBarVerb = -1;
			g_ImGuiOverlayBarOpen = false;
			return;
		}

		g_ImGuiOverlayAnchorProp = hit->prop;

		if (hit->kind == kFojoBarRegister) {
			const imguiOverlayRegister &r = g_ImGuiRegs[hit->index];
			ok = imguiOverlayRegAnchor(&r, &where, &eye);
			g_ImGuiOverlayAnchorProp = (ok && r.kind == kFojoRegProp) ? r.prop : NULL;
		}

		if (ok && def->runArg) {
			def->runArg(&where, eye, hit->label);
			if (hit->ref.drive == FOJOS_REF_PAD) g_ImGuiOverlayPadSel = hit->ref.sub;
		} else {
			sysLogPrintf(LOG_NOTE, "IMGUI: %s: that is not somewhere to go", def->name);
		}

		g_ImGuiOverlayAnchorProp = NULL;

		g_ImGuiOverlayBarPick = -1;
		g_ImGuiOverlayBarVerb = -1;
		g_ImGuiOverlayBarOpen = false;
		return;
	}

	switch (hit->kind) {
	case kFojoBarRegister: {
		// put "": the register becomes the latch
		const imguiOverlayRegister &r = g_ImGuiRegs[hit->index];
		if (!imguiOverlayRegIsLive(&r)) {
			sysLogPrintf(LOG_NOTE, "IMGUI: %s is stale (%s)", imguiOverlayRegName(hit->index), r.label);
			break;
		}
		if (hit->index != kFojoRegUnnamed) g_ImGuiRegs[kFojoRegUnnamed] = r;
		switch (r.kind) {
		case kFojoRegProp:
			imguiOverlayLatchPropEverywhere(r.prop);
			break;
		case kFojoRegPad:
			g_ImGuiOverlayPadSel = r.ref.sub;
			g_ImGuiOverlayPadFilter.Clear();
			g_ImGuiOverlayOpenPads = true;
			g_ImGuiOverlayShowStage = true;
			imguiOverlayBringFlagToCurrentWorkspace(&g_ImGuiOverlayShowStage);
			break;
		case kFojoRegRoom:
			g_ImGuiOverlayShowStage = true;
			imguiOverlayBringFlagToCurrentWorkspace(&g_ImGuiOverlayShowStage);
			break;
		case kFojoRegTex:
			imguiOverlayFocusTextureId(r.tex);
			imguiOverlayBringKeyToCurrentWorkspace("Textures");
			break;
		default:
			break;
		}
		break;
	}
	case kFojoBarYankHere:
		imguiOverlayRegYank(hit->index, &g_ImGuiRegs[kFojoRegUnnamed]);
		break;
	case kFojoBarWindow:
		if (*g_ImGuiOverlayWindowDefs[hit->index].open) {
			// focusing an open window takes you to its floor; opening one
			// brings it to yours
			const struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[hit->index];
			if (!rt.sticky) {
				g_ImGuiOverlayWorkspace = rt.ws;
			}
			ImGui::SetWindowFocus(g_ImGuiOverlayWindowDefs[hit->index].title);
		} else {
			*g_ImGuiOverlayWindowDefs[hit->index].open = true;
			imguiOverlayBringToCurrentWorkspace(hit->index);
		}
		break;
	case kFojoBarEntity:
		// this one was already written: latch means "focus it in every panel"
		if (hit->prop && imguiOverlayPropIsCurrent(hit->prop)) {
			imguiOverlayLatchPropEverywhere(hit->prop);
		}
		break;
	case kFojoBarCommand:
		if (g_ImGuiOverlayCommandDefs[hit->index].argKind != kFojoArgNone) {
			// stay open, ask for the argument
			g_ImGuiOverlayBarVerb = hit->index;
			g_ImGuiOverlayBarPick = -1;
			g_ImGuiOverlayBarPickKind = g_ImGuiOverlayCommandDefs[hit->index].pickKind;
			g_ImGuiOverlayBarQuery[0] = '\0';
			g_ImGuiOverlayBarSel = 0;
			g_ImGuiOverlayBarJustOpened = true;
			return;
		}
		g_ImGuiOverlayCommandDefs[hit->index].run();
		break;
	case kFojoBarCorpus:
		if (hit->index >= 0 && hit->index < g_ImGuiOverlayBarCorpusCount) {
			g_ImGuiOverlayBarCorpora[hit->index].activate(&hit->ref, hit->label);
		}
		break;
	case kFojoBarTeleport:
		// the ! shortcut lands here with no verb pending
		g_ImGuiOverlayAnchorProp = hit->prop;
		imguiOverlayVerbTeleport(&hit->where, hit->whereIsEye, hit->label);
		g_ImGuiOverlayAnchorProp = NULL;
		if (hit->ref.drive == FOJOS_REF_PAD) {
			g_ImGuiOverlayPadSel = hit->ref.sub;
		}
		break;
	case kFojoBarPad:
		// Stage panel, Pads node open, the table filtered to the symbol and
		// the row selected. The overlay marker for it is c-overlay-toggles.
		if (hit->ref.drive == FOJOS_REF_PAD) {
			imguiOverlayRegSetPad(kFojoRegUnnamed, hit->ref.sub);
			// the row is found by number, the filter just narrows the table to it
			snprintf(g_ImGuiOverlayPadFilter.InputBuf,
					sizeof(g_ImGuiOverlayPadFilter.InputBuf), "%s", hit->label);
			g_ImGuiOverlayPadFilter.Build();
			g_ImGuiOverlayPadSel = hit->ref.sub;
			g_ImGuiOverlayOpenPads = true;
			g_ImGuiOverlayShowStage = true;
			imguiOverlayBringFlagToCurrentWorkspace(&g_ImGuiOverlayShowStage);
		}
		break;
	}

	g_ImGuiOverlayBarOpen = false;
}

static void imguiOverlayDrawAwesomeBar(void)
{
	if (!g_ImGuiOverlayBarOpen) {
		return;
	}

	const ImGuiViewport *vp = ImGui::GetMainViewport();
	const float width = vp->WorkSize.x * 0.5f < 420.0f ? 420.0f : vp->WorkSize.x * 0.5f;

	ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + (vp->WorkSize.x - width) * 0.5f,
			vp->WorkPos.y + vp->WorkSize.y * 0.18f), ImGuiCond_Always);
	ImGui::SetNextWindowSize(ImVec2(width, 0.0f), ImGuiCond_Always);
	ImGui::SetNextWindowFocus();

	// a long list fades out instead of running off the screen: past the
	// fold the window's own background thins to nothing and the rows go
	// with it, so the list reads as continuing rather than ending. the
	// hit count is last frame's, which is what the size is anyway
	const s32 fadeFrom = 12;
	const bool fading = g_ImGuiOverlayBarHitCount > fadeFrom;
	const ImVec4 bgcol = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);

	if (fading) {
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
	}

	const bool begun = ImGui::Begin("Fojo Find", &g_ImGuiOverlayBarOpen,
			ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
			| ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
			| ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);

	if (fading) {
		ImGui::PopStyleColor(2);
	}

	if (!begun) {
		ImGui::End();
		return;
	}

	if (fading) {
		const ImVec2 p0 = ImGui::GetWindowPos();
		const ImVec2 p1 = ImVec2(p0.x + ImGui::GetWindowSize().x, p0.y + ImGui::GetWindowSize().y);
		const ImU32 top = ImGui::GetColorU32(bgcol);
		const ImU32 mid = ImGui::GetColorU32(ImVec4(bgcol.x, bgcol.y, bgcol.z, bgcol.w * 0.85f));
		const ImU32 bottom = ImGui::GetColorU32(ImVec4(bgcol.x, bgcol.y, bgcol.z, 0.0f));
		// solid through the query and the first rows, then out
		const float fold = p0.y + (p1.y - p0.y) * 0.35f;
		ImDrawList *dl = ImGui::GetWindowDrawList();
		dl->AddRectFilled(p0, ImVec2(p1.x, fold), top, ImGui::GetStyle().WindowRounding, ImDrawFlags_RoundCornersTop);
		dl->AddRectFilledMultiColor(ImVec2(p0.x, fold), p1, mid, mid, bottom, bottom);
	}

	if (g_ImGuiOverlayBarJustOpened) {
		ImGui::SetKeyboardFocusHere();
		g_ImGuiOverlayBarJustOpened = false;
	}

	const bool pickVerb = g_ImGuiOverlayBarVerb >= 0
		&& g_ImGuiOverlayCommandDefs[g_ImGuiOverlayBarVerb].argKind == kFojoArgPick;

	if (pickVerb && g_ImGuiOverlayBarPick >= 0) {
		ImGui::TextDisabled("%s %s \u2026 where", g_ImGuiOverlayCommandDefs[g_ImGuiOverlayBarVerb].name,
				imguiOverlayPickName(g_ImGuiOverlayBarPickKind, g_ImGuiOverlayBarPick));
	} else if (g_ImGuiOverlayBarVerb >= 0) {
		ImGui::TextDisabled("%s \u2026", g_ImGuiOverlayCommandDefs[g_ImGuiOverlayBarVerb].name);
	}

	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputTextWithHint("##fojofind",
			pickVerb && g_ImGuiOverlayBarPick < 0 ? "what to spawn"
			: pickVerb ? "enter for the crosshair, or a register (\"a), a pad, chr, prop or room"
			: g_ImGuiOverlayBarVerb >= 0 ? "a register (\"a), or a pad, chr, prop or room number"
			: "find a window, an entity, a command, #a file slot, _a pad, !go somewhere, \"registers",
			g_ImGuiOverlayBarQuery, sizeof(g_ImGuiOverlayBarQuery));

	imguiOverlayBarSearch();

	if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true) && g_ImGuiOverlayBarHitCount) {
		g_ImGuiOverlayBarSel = (g_ImGuiOverlayBarSel + 1) % g_ImGuiOverlayBarHitCount;
	}

	if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true) && g_ImGuiOverlayBarHitCount) {
		g_ImGuiOverlayBarSel = (g_ImGuiOverlayBarSel + g_ImGuiOverlayBarHitCount - 1)
			% g_ImGuiOverlayBarHitCount;
	}

	if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
		if (pickVerb && g_ImGuiOverlayBarPick >= 0) {
			// asking where: back to asking what
			g_ImGuiOverlayBarPick = -1;
			g_ImGuiOverlayBarQuery[0] = '\0';
			g_ImGuiOverlayBarSel = 0;
		} else if (g_ImGuiOverlayBarVerb >= 0) {
			// back to the verb line, not out of the bar
			g_ImGuiOverlayBarVerb = -1;
			g_ImGuiOverlayBarQuery[0] = '\0';
			g_ImGuiOverlayBarSel = 0;
		} else {
			g_ImGuiOverlayBarOpen = false;
		}
	}

	const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false)
		|| ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);

	ImGui::Separator();

	if (!g_ImGuiOverlayBarHitCount) {
		ImGui::TextDisabled("no match");
	}

	for (s32 i = 0; i < g_ImGuiOverlayBarHitCount; ++i) {
		const struct imguiOverlayBarHit *hit = &g_ImGuiOverlayBarHits[i];
		char row[128];

		snprintf(row, sizeof(row), "%s##fojohit%d", hit->label, i);

		// rows past the fold thin out with the background; the one you are
		// on stays readable so arrowing down through them still works
		float alpha = 1.0f;
		if (fading && i >= fadeFrom) {
			alpha = 1.0f - 0.85f * (float)(i - fadeFrom + 1) / (float)(g_ImGuiOverlayBarHitCount - fadeFrom);
			if (i == g_ImGuiOverlayBarSel && alpha < 0.9f) alpha = 0.9f;
		}
		ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);

		const bool picked = ImGui::Selectable(row, i == g_ImGuiOverlayBarSel);

		if (!picked && hit->detail[0]) {
			ImGui::SameLine();
			ImGui::TextDisabled("  %s", hit->detail);
		}

		ImGui::PopStyleVar();

		if (picked) {
			imguiOverlayBarActivate(hit);
			break;
		}

		if (i == g_ImGuiOverlayBarSel && (ImGui::IsKeyPressed(ImGuiKey_DownArrow, false)
				|| ImGui::IsKeyPressed(ImGuiKey_UpArrow, false))) {
			ImGui::SetScrollHereY(0.5f);
		}
	}

	if (enter && g_ImGuiOverlayBarHitCount
			&& g_ImGuiOverlayBarSel < g_ImGuiOverlayBarHitCount) {
		imguiOverlayBarActivate(&g_ImGuiOverlayBarHits[g_ImGuiOverlayBarSel]);
	}

	ImGui::End();
}

static void imguiOverlayOpenAwesomeBar(void)
{
	g_ImGuiOverlayBarVerb = -1;
	g_ImGuiOverlayBarPick = -1;
	g_ImGuiOverlayBarYankInto = -1;
	g_ImGuiOverlayBarOpen = true;
	g_ImGuiOverlayBarJustOpened = true;
	g_ImGuiOverlayBarSel = 0;
	g_ImGuiOverlayBarQuery[0] = '\0';
}

static void imguiOverlayDrawWindowMenu(void)
{
	if (!ImGui::BeginPopupContextVoid("FojoWindowMenu", ImGuiPopupFlags_MouseButtonRight)) {
		return;
	}

	ImGui::SeparatorText("Floor");

	for (s32 ws = 0; ws < kFojoWorkspaces; ++ws) {
		char label[24];
		snprintf(label, sizeof(label), "%d", ws + 1);

		if (ws) {
			ImGui::SameLine();
		}

		if (ImGui::RadioButton(label, g_ImGuiOverlayWorkspace == ws)) {
			g_ImGuiOverlayWorkspace = ws;
		}
	}

	if (imguiOverlayDevModeOn()) {
		ImGui::SeparatorText("Markers");

		if (ImGui::MenuItem("Show props", NULL, &g_ImGuiOverlayShowPropMarkers)) imguiOverlaySaveWindowState();
		if (ImGui::MenuItem("Show pads", NULL, &g_ImGuiOverlayShowPadMarkers)) imguiOverlaySaveWindowState();
		if (ImGui::MenuItem("  every room", NULL, &g_ImGuiOverlayPadMarkersAllRooms, g_ImGuiOverlayShowPadMarkers)) imguiOverlaySaveWindowState();
	}

	ImGui::SeparatorText("Fojo Windows");

	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[i];
		const struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[i];
		const bool wasOpen = *def->open;
		char label[64];

		if (!imguiOverlayWindowAvailable(i)) {
			continue;
		}

		// say where it is, so a window that is open but on another floor does
		// not read as broken
		if (rt.sticky) {
			snprintf(label, sizeof(label), "%s\t*", imguiOverlayWindowLabel(def));
		} else {
			snprintf(label, sizeof(label), "%s\t%d", imguiOverlayWindowLabel(def), rt.ws + 1);
		}

		ImGui::MenuItem(label, NULL, def->open, def->gate == NULL || def->gate());

		if (!wasOpen && *def->open) {
			imguiOverlayBringToCurrentWorkspace(i);
		}
	}

	ImGui::Separator();

	if (imguiOverlayDevModeOn() && ImGui::MenuItem("Player panel", "Ctrl+F12")) {
		g_ImGuiOverlayFaceWanted = kFojoFacePanel;
		imguiOverlaySaveWindowState();
	}

	// --dev wins for the session; the menu shows it on and cannot turn it off
	if (g_ImGuiOverlayDevModeCli) {
		ImGui::MenuItem("Developer mode (--dev)", NULL, true, false);
	} else if (ImGui::MenuItem("Developer mode", NULL, &g_ImGuiOverlayDevMode)) {
		imguiOverlaySaveWindowState();
	}

	ImGui::EndPopup();
}

static void (*g_ImGuiOverlayAfterRender[FOJOS_MAX_AFTER_RENDER])(void);
static s32 g_ImGuiOverlayAfterRenderCount = 0;

void fojosRegisterAfterRender(void (*run)(void))
{
	if (!run) {
		return;
	}
	if (g_ImGuiOverlayAfterRenderCount >= FOJOS_MAX_AFTER_RENDER) {
		sysLogPrintf(LOG_ERROR, "IMGUI: no room for another after-render job (%d registered)", g_ImGuiOverlayAfterRenderCount);
		return;
	}
	g_ImGuiOverlayAfterRender[g_ImGuiOverlayAfterRenderCount++] = run;
}

static void (*g_ImGuiOverlayDraws[FOJOS_MAX_AFTER_RENDER])(void);
static s32 g_ImGuiOverlayDrawCount = 0;

void fojosRegisterOverlayDraw(void (*draw)(void))
{
	if (!draw) {
		return;
	}
	if (g_ImGuiOverlayDrawCount >= FOJOS_MAX_AFTER_RENDER) {
		sysLogPrintf(LOG_ERROR, "IMGUI: no room for another overlay draw (%d registered)", g_ImGuiOverlayDrawCount);
		return;
	}
	g_ImGuiOverlayDraws[g_ImGuiOverlayDrawCount++] = draw;
}

// The shell's own rows, then everyone else's. Rows sort by their order field,
// so the sequence here is only for reading.
static void imguiOverlayRegisterBuiltins(void)
{
	static bool done = false;

	if (done) {
		return;
	}
	done = true;

	for (size_t i = 0; i < sizeof(g_ImGuiOverlayBuiltinWindows) / sizeof(g_ImGuiOverlayBuiltinWindows[0]); ++i) {
		fojosRegisterWindow(&g_ImGuiOverlayBuiltinWindows[i]);
	}
	for (size_t i = 0; i < sizeof(g_ImGuiOverlayBuiltinCommands) / sizeof(g_ImGuiOverlayBuiltinCommands[0]); ++i) {
		fojosRegisterCommand(&g_ImGuiOverlayBuiltinCommands[i]);
	}

	fojosExtIniRegister();
	fojosModloaderRegister();
	fojosPort4pRegister();
	fojosKaiLuaRegister();
	fojosNetRegister();
	fojosFojoRegister();
}

// --fojos-list: what was registered, one line each, for diffing two builds
static void imguiOverlayLogRegistry(void)
{
	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[i];
		sysLogPrintf(LOG_NOTE, "IMGUI: window %02d %s \"%s\" %s%s", i, def->key, def->title,
				def->dev ? "dev" : "user", def->gate ? " gated" : "");
	}
	for (s32 i = 0; i < g_ImGuiOverlayCommandCount; ++i) {
		const struct fojosCommand *def = &g_ImGuiOverlayCommandDefs[i];
		sysLogPrintf(LOG_NOTE, "IMGUI: command %02d \"%s\" arg=%d pick=%d", i, def->name, def->argKind, def->pickKind);
	}
	sysLogPrintf(LOG_NOTE, "IMGUI: %d after-render jobs", g_ImGuiOverlayAfterRenderCount);
}

// ---------------------------------------------------------------------------
// The native faces.
//
// The menus are Handel Gothic, which is not ours to ship. These stand in for
// it and are loose files under $B/fonts, so a face can be swapped without a
// rebuild. A missing file is not an error: the UI face falls back to imgui's
// built-in ProggyClean, and the other two fall back to whatever is current.
//
// The first face added is the default. imgui 1.92 sizes a face when it draws,
// so no size is given here and the zoom needs no reload.
// ---------------------------------------------------------------------------
static const char *const kFojoFontUi = "ChakraPetch-Medium.ttf";
static const char *const kFojoFontBold = "ChakraPetch-Bold.ttf";
static const char *const kFojoFontMono = "ShareTechMono-Regular.ttf";

static ImFont *g_ImGuiOverlayFontBold = NULL;
static ImFont *g_ImGuiOverlayFontMono = NULL;

static ImFont *imguiOverlayLoadFace(const char *file)
{
	char rel[FS_MAXPATH + 1];
	snprintf(rel, sizeof(rel), "$B/fonts/%s", file);

	if (fsFileSize(rel) <= 0) {
		sysLogPrintf(LOG_NOTE, "IMGUI: no face at %s", fsFullPath(rel));
		return NULL;
	}

	ImFont *font = ImGui::GetIO().Fonts->AddFontFromFileTTF(fsFullPath(rel));
	sysLogPrintf(LOG_NOTE, "IMGUI: face %s %s", file, font ? "loaded" : "FAILED to load");
	return font;
}

static void imguiOverlayLoadNativeFaces(void)
{
	if (!imguiOverlayLoadFace(kFojoFontUi)) {
		ImGui::GetIO().Fonts->AddFontDefault();
	}

	g_ImGuiOverlayFontBold = imguiOverlayLoadFace(kFojoFontBold);
	g_ImGuiOverlayFontMono = imguiOverlayLoadFace(kFojoFontMono);
}

// NULL when the file was not there. PushFont(NULL, 0.0f) keeps the current
// face, so a caller pushes and pops without checking.
ImFont *imguiOverlayFontBold(void)
{
	return g_ImGuiOverlayFontBold;
}

ImFont *imguiOverlayFontMono(void)
{
	return g_ImGuiOverlayFontMono;
}

// Share Tech Mono's digits are taller than Chakra Petch's at one size (0.621
// of the line against 0.538, from the two files), so the mono face is drawn
// at the ratio. A swapped face may want another number.
static const float kFojoMonoScale = 0.866f;

enum imguiOverlayMonoKind { kFojoMonoPlain, kFojoMonoDisabled, kFojoMonoColored };

static void imguiOverlayTextMonoV(s32 kind, const ImVec4 *col, const char *fmt, va_list args)
{
	ImGuiWindow *window = g_ImGuiOverlayFontMono ? ImGui::GetCurrentWindow() : NULL;
	float saved = 0.0f;

	if (window) {
		const float uiAscent = ImGui::GetFontBaked()->Ascent;
		ImGui::PushFont(g_ImGuiOverlayFontMono, ImGui::GetStyle().FontSizeBase * kFojoMonoScale);
		// the smaller face has the shorter ascent: drop it onto the UI baseline
		const float drop = uiAscent - ImGui::GetFontBaked()->Ascent;
		saved = window->DC.CurrLineTextBaseOffset;
		if (drop > 0.0f) {
			window->DC.CurrLineTextBaseOffset = saved + floorf(drop + 0.5f);
		}
	}

	if (kind == kFojoMonoDisabled) {
		ImGui::TextDisabledV(fmt, args);
	} else if (kind == kFojoMonoColored) {
		ImGui::TextColoredV(*col, fmt, args);
	} else {
		ImGui::TextV(fmt, args);
	}

	if (window) {
		// the drop is this item's alone: what follows on the line, and the
		// table row's baseline, go by the offset that was there before
		window->DC.PrevLineTextBaseOffset = saved;
		ImGui::PopFont();
	}
}

void imguiOverlayTextMono(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	imguiOverlayTextMonoV(kFojoMonoPlain, NULL, fmt, args);
	va_end(args);
}

void imguiOverlayTextMonoDisabled(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	imguiOverlayTextMonoV(kFojoMonoDisabled, NULL, fmt, args);
	va_end(args);
}

void imguiOverlayTextMonoColored(const ImVec4 &col, const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	imguiOverlayTextMonoV(kFojoMonoColored, &col, fmt, args);
	va_end(args);
}

void imguiOverlayInit(void *window)
{
	if (g_ImGuiOverlayInitialized || !window) {
		return;
	}

	imguiOverlayRegisterBuiltins();
	if (sysArgCheck("--fojos-list")) {
		imguiOverlayLogRegistry();
	}

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuiIO &io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
	// navigation by pad, fed by imguiOverlayPadUpdate: the backend is told it
	// has no pads of its own, or it would read pad 0 behind the game's back
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
	snprintf(g_ImGuiOverlayIniPath, sizeof(g_ImGuiOverlayIniPath), "%s/fojo-imgui.ini", fsGetSaveDir());
	io.IniFilename = g_ImGuiOverlayIniPath;
	ImGuiSettingsHandler settingsHandler;
	settingsHandler.TypeName = "Fojo";
	settingsHandler.TypeHash = ImHashStr(settingsHandler.TypeName);
	settingsHandler.ReadOpenFn = imguiOverlaySettingsReadOpen;
	settingsHandler.ReadLineFn = imguiOverlaySettingsReadLine;
	settingsHandler.WriteAllFn = imguiOverlaySettingsWriteAll;
	ImGui::AddSettingsHandler(&settingsHandler);
	g_ImGuiOverlayDevModeCli = sysArgCheck("--dev") != 0;

	// dark first, so any slot the native theme does not name has a sane value
	ImGui::StyleColorsDark();
	imguiOverlayApplyNativeTheme(ImGui::GetStyle());
	imguiOverlayLoadNativeFaces();

	// pristine, colours included: every scale application re-derives from this
	g_ImGuiOverlayBaseStyle = ImGui::GetStyle();
	g_ImGuiOverlayHaveBaseStyle = true;
	imguiOverlayApplyUiScale();

	ImGui_ImplSDL2_InitForOpenGL((SDL_Window *)window, SDL_GL_GetCurrentContext());
	ImGui_ImplOpenGL3_Init("#version 150");
	ImGui_ImplSDL2_SetGamepadMode(ImGui_ImplSDL2_GamepadMode_Manual, NULL, 0);
	g_ImGuiOverlayInitialized = true;
	sysLogPrintf(LOG_NOTE, "IMGUI: single-window overlay initialized; layout=%s", g_ImGuiOverlayIniPath);
}

void imguiOverlayShutdown(void)
{
	if (!g_ImGuiOverlayInitialized) {
		return;
	}

	gfx_submit_debug_texture_gdl(NULL);
	if (g_ImGuiOverlayTextureProbeData) {
		gfx_forget_debug_texture_data(g_ImGuiOverlayTextureProbeData);
		g_ImGuiOverlayTextureProbeData = NULL;
	}
	for (s32 i = 0; i < g_ImGuiOverlayShutdownHookCount; ++i) {
		g_ImGuiOverlayShutdownHooks[i]();
	}
	ImGui::SaveIniSettingsToDisk(g_ImGuiOverlayIniPath);
	ImGui_ImplOpenGL3_Shutdown();
	ImGui_ImplSDL2_Shutdown();
	ImGui::DestroyContext();
	g_ImGuiOverlayInitialized = false;
}

static bool imguiOverlayOskEvent(const SDL_Event *event);

void imguiOverlayProcessEvent(const SDL_Event *event)
{
	if (!g_ImGuiOverlayInitialized || !event) {
		return;
	}

	// DIAG f11: every F-key press, and the state that decides whether F11 flips
	if ((event->type == SDL_KEYDOWN || event->type == SDL_KEYUP)
			&& event->key.keysym.scancode >= SDL_SCANCODE_F1
			&& event->key.keysym.scancode <= SDL_SCANCODE_F12) {
		sysLogPrintf(LOG_NOTE, "DIAG f11: %s sym=0x%x scancode=%d mod=0x%x repeat=%d visible=%d dev=%d devcli=%d capturing=%d face=%d",
				event->type == SDL_KEYDOWN ? "down" : "up",
				(unsigned)event->key.keysym.sym, (int)event->key.keysym.scancode,
				(unsigned)event->key.keysym.mod, (int)event->key.repeat,
				(int)g_ImGuiOverlayVisible, (int)g_ImGuiOverlayDevMode,
				(int)g_ImGuiOverlayDevModeCli, (int)imguiExtOptionsIsCapturing(),
				(int)g_ImGuiOverlayFaceWanted);
	}

	// a pending bind in Extended Options owns the next press (input.c records
	// it); ImGui must not also treat it as a click or a keystroke
	if (imguiExtOptionsIsCapturing()
			&& (event->type == SDL_KEYDOWN || event->type == SDL_KEYUP
				|| event->type == SDL_MOUSEBUTTONDOWN || event->type == SDL_MOUSEBUTTONUP
				|| event->type == SDL_MOUSEWHEEL)) {
		return;
	}

	if (imguiOverlayOskEvent(event)) {
		return;
	}

	ImGui_ImplSDL2_ProcessEvent(event);
	// plain F12 only: Ctrl+F12 is the face flip below
	if (event->type == SDL_KEYDOWN && event->key.keysym.sym == SDLK_F12
			&& event->key.repeat == 0 && !(event->key.keysym.mod & KMOD_CTRL)) {
		imguiOverlaySetVisible(!g_ImGuiOverlayVisible);
	}

	// F11 or Ctrl+F12 flips the face, for whoever has had developer mode this
	// session. Ctrl+F12 because macOS takes F11 (Show Desktop) before SDL
	// sees it. Caught here at the event, like F12 and Ctrl+P.
	if (event->type == SDL_KEYDOWN && event->key.repeat == 0
			&& (event->key.keysym.sym == SDLK_F11
				|| (event->key.keysym.sym == SDLK_F12 && (event->key.keysym.mod & KMOD_CTRL)))
			&& g_ImGuiOverlayVisible
			&& imguiOverlayF11Live()) {
		g_ImGuiOverlayFaceFlipPending = true;
	}

	// a file dropped on the game window goes to whoever takes it
	if (event->type == SDL_DROPFILE && event->drop.file) {
		for (s32 i = 0; i < g_ImGuiOverlayDropHookCount; ++i) {
			if (g_ImGuiOverlayDropHooks[i](event->drop.file)) {
				imguiOverlaySetVisible(true);
				break;
			}
		}
		SDL_free(event->drop.file);
	}

	// Ctrl+P has to be caught HERE as well as in the frame, or it only works
	// once the overlay is already up: imguiOverlayCapturesKeyboard returns false
	// while hidden, so input.c hands the keyboard to the game and ImGui's own
	// Shortcut() never sees it. One keystroke from gameplay should enter
	// debugger mode AND focus the bar. Super is bound too and will usually be
	// eaten by the window manager on Linux before SDL ever sees it.
	if (event->type == SDL_KEYDOWN && event->key.keysym.sym == SDLK_p
			&& event->key.repeat == 0
			&& (event->key.keysym.mod & (KMOD_CTRL | KMOD_GUI))
			&& !imguiOverlayPanelFace()) {
		if (!g_ImGuiOverlayVisible) {
			imguiOverlaySetVisible(true);
		}

		imguiOverlayOpenAwesomeBar();
	}
}

static void imguiOverlayPadUpdate(void);

void imguiOverlayStartFrame(void)
{
	if (!g_ImGuiOverlayInitialized) {
		return;
	}

	// The port stops SDL text input at startup (inputInit, for a Wayland
	// problem) and only starts it for its own text entry, and this ImGui
	// backend no longer starts it itself. So a field here would get key
	// presses and no characters. Ask for text while one of ours wants it,
	// and hand it back unless the game is in the middle of its own.
	{
		static bool ours = false;
		const bool want = g_ImGuiOverlayVisible && ImGui::GetIO().WantTextInput;

		// checked against SDL and not against `ours`: the game ending an
		// entry of its own stops it under us
		if (want && (!ours || !SDL_IsTextInputActive())) {
			// On a Deck SDL raises Steam's keyboard when text input starts.
			// That is wanted in Steam mode and is in the way in built-in
			// mode, where the overlay draws its own. Said per start, and
			// only for the overlay's own fields.
			SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, g_ImGuiOverlayKeyboardMode == kFojoKbdSteam ? "1" : "0");
			SDL_StartTextInput();
			ours = true;
		} else if (!want && ours) {
			if (!inputIsTextInputActive()) {
				SDL_StopTextInput();
			}

			ours = false;
		}
	}

	ImGui_ImplOpenGL3_NewFrame();
	ImGui_ImplSDL2_NewFrame();
	// after the backend, which clears the gamepad flag this sets
	imguiOverlayPadUpdate();
	ImGui::NewFrame();
}

/**
 * Every app starts open and parked in the minimised pile, so the first look at
 * fojOS is a list of what there is rather than an empty screen or twenty
 * windows on top of each other. Each one gets a first-open placement to come
 * back to when it is un-minimised.
 *
 * Runs once per ini: WindowDefaults=1 is written after it. On an ini from
 * before this existed it opens, parked, only the windows that were closed;
 * windows already open are left exactly where they are.
 *
 * Called from the render, not from init, because imgui reads the ini lazily
 * in the first NewFrame -- before that the open flags are still the defaults.
 */
static void imguiOverlayApplyFirstOpenDefaults(void)
{
	if (g_ImGuiOverlayWindowDefaultsDone) {
		return;
	}

	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[i];
		struct imguiOverlayWindowRt &rt = g_ImGuiOverlayWindowRt[i];

		if (*def->open) {
			continue;
		}

		*def->open = true;

		if (!rt.haveGeometry) {
			imguiOverlayFirstOpenGeometry(i, &rt.pos, &rt.size);
			rt.haveGeometry = true;
		}

		rt.collapsed = true;
		rt.minimised = true;
		rt.live = false;
		imguiOverlayMinimisedPush(i);
	}

	g_ImGuiOverlayWindowDefaultsDone = true;
	ImGui::MarkIniSettingsDirty();
}

/**
 * A finger dragged up or down the panel scrolls it. ImGui only scrolls from a
 * wheel or a scrollbar, and a touch screen has neither to hand.
 *
 * A drag that is mostly vertical is a scroll even when it began on a button or
 * a row: whatever the finger landed on is let go of, so it does not fire when
 * the finger lifts. A mostly sideways drag is left alone, which is what keeps
 * sliders working. Only for a touch screen; a mouse has a wheel.
 */
static void imguiOverlayPanelTouchScroll(void)
{
	ImGuiContext &g = *GImGui;
	const ImGuiIO &io = g.IO;

	if (io.MouseSource != ImGuiMouseSource_TouchScreen || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
		return;
	}

	const ImVec2 drag = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
	if (fabsf(drag.y) < io.MouseDragThreshold || fabsf(drag.y) < fabsf(drag.x) * 2.0f) {
		return;
	}

	// the nearest thing under the finger that can scroll, up to the content
	ImGuiWindow *window = g.HoveredWindow;
	while (window && window != g_ImGuiOverlayPanelContent && window->ScrollMax.y <= 0.0f) {
		window = window->ParentWindow;
	}

	if (!window || window->ScrollMax.y <= 0.0f) {
		return;
	}

	if (g.ActiveId != 0) {
		ImGui::ClearActiveID();
	}

	ImGui::SetScrollY(window, window->Scroll.y - io.MouseDelta.y);
}

// ---------------------------------------------------------------------------
// The keyboard.
//
// A text field needs letters, and a pad or a finger has none. Two answers, and
// the player picks:
//   built-in  a keyboard drawn by the overlay along the bottom of the screen.
//             A finger taps it; a pad walks it with the d-pad and types with A.
//   Steam     the Deck's own, which SDL raises when text input starts
//             (steam://open/keyboard, on a Deck only).
// The built-in one has a key that hands over to Steam's, and while Steam's is
// in charge a small button along the top hands back. The choice is kept.
//
// Neither shows for a real keyboard: the built-in one comes up only when the
// last thing used was a pad or a touch screen.
//
// The field stays the active item the whole time. The keyboard is not made of
// ImGui items, because pressing one would take the field's place as the
// active item and end the edit. It is drawn on the foreground list, and its
// taps are picked out of the event stream before ImGui is given them.
// ---------------------------------------------------------------------------
enum { kFojoOskBack = -1, kFojoOskShift = -2, kFojoOskEnter = -3, kFojoOskClose = -4, kFojoOskSteam = -5 };

struct imguiOverlayOskKey {
	const char *lo;
	const char *hi;
	s32 code;       // a character, or one of kFojoOsk*
	s32 codeHi;
	float weight;
};

#define FOJO_OSK_CH(lo, hi) { #lo, #hi, (#lo)[0], (#hi)[0], 1.0f }

static const struct imguiOverlayOskKey kFojoOskRow0[] = {
	{ "1", "!", '1', '!', 1.0f }, { "2", "@", '2', '@', 1.0f }, { "3", "#", '3', '#', 1.0f },
	{ "4", "$", '4', '$', 1.0f }, { "5", "%", '5', '%', 1.0f }, { "6", "^", '6', '^', 1.0f },
	{ "7", "&", '7', '&', 1.0f }, { "8", "*", '8', '*', 1.0f }, { "9", "(", '9', '(', 1.0f },
	{ "0", ")", '0', ')', 1.0f }, { "Back", "Back", kFojoOskBack, kFojoOskBack, 1.8f },
};
static const struct imguiOverlayOskKey kFojoOskRow1[] = {
	FOJO_OSK_CH(q, Q), FOJO_OSK_CH(w, W), FOJO_OSK_CH(e, E), FOJO_OSK_CH(r, R), FOJO_OSK_CH(t, T),
	FOJO_OSK_CH(y, Y), FOJO_OSK_CH(u, U), FOJO_OSK_CH(i, I), FOJO_OSK_CH(o, O), FOJO_OSK_CH(p, P),
};
static const struct imguiOverlayOskKey kFojoOskRow2[] = {
	FOJO_OSK_CH(a, A), FOJO_OSK_CH(s, S), FOJO_OSK_CH(d, D), FOJO_OSK_CH(f, F), FOJO_OSK_CH(g, G),
	FOJO_OSK_CH(h, H), FOJO_OSK_CH(j, J), FOJO_OSK_CH(k, K), FOJO_OSK_CH(l, L),
	{ ":", ";", ':', ';', 1.0f },
};
static const struct imguiOverlayOskKey kFojoOskRow3[] = {
	{ "Shift", "Shift", kFojoOskShift, kFojoOskShift, 1.8f },
	FOJO_OSK_CH(z, Z), FOJO_OSK_CH(x, X), FOJO_OSK_CH(c, C), FOJO_OSK_CH(v, V), FOJO_OSK_CH(b, B),
	FOJO_OSK_CH(n, N), FOJO_OSK_CH(m, M),
	{ ".", ",", '.', ',', 1.0f }, { "-", "+", '-', '+', 1.0f }, { "_", "=", '_', '=', 1.0f },
};
static const struct imguiOverlayOskKey kFojoOskRow4[] = {
	{ "Steam keyboard", "Steam keyboard", kFojoOskSteam, kFojoOskSteam, 3.2f },
	{ "Space", "Space", ' ', ' ', 4.4f },
	{ "Enter", "Enter", kFojoOskEnter, kFojoOskEnter, 2.0f },
	{ "Close", "Close", kFojoOskClose, kFojoOskClose, 2.0f },
};

#define FOJO_OSK_ROW(r) { r, (s32)(sizeof(r) / sizeof(r[0])) }
static const struct { const struct imguiOverlayOskKey *keys; s32 count; } kFojoOskRows[] = {
	FOJO_OSK_ROW(kFojoOskRow0), FOJO_OSK_ROW(kFojoOskRow1), FOJO_OSK_ROW(kFojoOskRow2),
	FOJO_OSK_ROW(kFojoOskRow3), FOJO_OSK_ROW(kFojoOskRow4),
};
static const s32 kFojoOskNumRows = (s32)(sizeof(kFojoOskRows) / sizeof(kFojoOskRows[0]));

static bool g_ImGuiOverlayOskOn = false;       // decided before the frame, from the frame before
static bool g_ImGuiOverlayOskSteamOn = false;  // likewise: the hand-back button is up
static bool g_ImGuiOverlayOskShift = false;
static s32 g_ImGuiOverlayOskRow = 1;
static s32 g_ImGuiOverlayOskCol = 0;
static ImGuiKey g_ImGuiOverlayOskRelease = ImGuiKey_None;

static bool imguiOverlayLastPointerWasTouch(void)
{
	return ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen;
}

// a key that ImGui has to see go down and come up; the up goes out with the
// next frame's input
static void imguiOverlayOskTap(ImGuiKey key)
{
	ImGuiIO &io = ImGui::GetIO();

	if (g_ImGuiOverlayOskRelease != ImGuiKey_None) {
		io.AddKeyEvent(g_ImGuiOverlayOskRelease, false);
	}

	io.AddKeyEvent(key, true);
	g_ImGuiOverlayOskRelease = key;
}

static void imguiOverlaySetKeyboardMode(s32 mode)
{
	g_ImGuiOverlayKeyboardMode = mode == kFojoKbdSteam ? kFojoKbdSteam : kFojoKbdBuiltin;
	// stop, so the next frame's start is made under the new mode: that is
	// what raises Steam's keyboard or sends it away
	if (SDL_IsTextInputActive() && !inputIsTextInputActive()) {
		SDL_StopTextInput();
	}
	imguiOverlaySaveWindowState();
}

static void imguiOverlayOskPress(const struct imguiOverlayOskKey *key)
{
	const s32 code = g_ImGuiOverlayOskShift ? key->codeHi : key->code;

	switch (code) {
	case kFojoOskBack:
		imguiOverlayOskTap(ImGuiKey_Backspace);
		break;
	case kFojoOskEnter:
		imguiOverlayOskTap(ImGuiKey_Enter);
		break;
	case kFojoOskShift:
		g_ImGuiOverlayOskShift = !g_ImGuiOverlayOskShift;
		break;
	case kFojoOskClose:
		ImGui::ClearActiveID();
		break;
	case kFojoOskSteam:
		imguiOverlaySetKeyboardMode(kFojoKbdSteam);
		break;
	default:
		ImGui::GetIO().AddInputCharacter((unsigned int)code);
		// shift is for one letter, the way a phone's is
		g_ImGuiOverlayOskShift = false;
		break;
	}
}

// The height of a key, from the style and not from ImGui::GetFontSize(): taps
// are measured between frames, where the current font size is whatever the
// last thing drawn left behind, and the keys have to be where they were drawn.
static float imguiOverlayOskKeyHeight(void)
{
	const ImGuiStyle &style = ImGui::GetStyle();
	return style.FontSizeBase * style.FontScaleMain * 2.3f;
}

// Where the keyboard is this frame. Along the bottom, unless the field being
// typed into is down there, in which case along the top.
static ImRect imguiOverlayOskRect(float *keyh)
{
	const ImGuiContext &g = *GImGui;
	const ImGuiViewport *viewport = ImGui::GetMainViewport();
	const float kh = imguiOverlayOskKeyHeight();
	const float w = viewport->Size.x * 0.92f;
	const float h = kh * (kFojoOskNumRows + 1) + kh * 0.3f;
	const float x = viewport->Pos.x + (viewport->Size.x - w) * 0.5f;
	float y = viewport->Pos.y + viewport->Size.y - h - kh * 0.2f;

	if (g.ActiveId && g.NavId == g.ActiveId && g.NavWindow) {
		const ImRect field = ImGui::WindowRectRelToAbs(g.NavWindow, g.NavWindow->NavRectRel[g.NavLayer]);
		if (field.Max.y > y) {
			y = viewport->Pos.y + kh * 0.2f;
		}
	}

	*keyh = kh;
	return ImRect(x, y, x + w, y + h);
}

static ImRect imguiOverlayOskKeyRect(const ImRect &box, float kh, s32 row, s32 col)
{
	const float gap = kh * 0.08f;
	float total = 0.0f;
	float before = 0.0f;

	for (s32 i = 0; i < kFojoOskRows[row].count; ++i) {
		if (i < col) before += kFojoOskRows[row].keys[i].weight;
		total += kFojoOskRows[row].keys[i].weight;
	}

	const float inner = box.GetWidth() - kh * 0.3f;
	const float x0 = box.Min.x + kh * 0.15f + inner * before / total;
	const float x1 = box.Min.x + kh * 0.15f + inner * (before + kFojoOskRows[row].keys[col].weight) / total;
	const float y0 = box.Min.y + kh * (row + 1) + kh * 0.15f;
	return ImRect(x0 + gap, y0 + gap, x1 - gap, y0 + kh - gap);
}

// the pad's place on the keyboard, moved a key at a time; up and down land on
// the key above or below where it stood
static void imguiOverlayOskMove(s32 dx, s32 dy)
{
	const float kh = 1.0f;
	const ImRect unit(0.0f, 0.0f, 100.0f, 10.0f);

	if (dx) {
		const s32 n = kFojoOskRows[g_ImGuiOverlayOskRow].count;
		g_ImGuiOverlayOskCol = (g_ImGuiOverlayOskCol + dx + n) % n;
	}

	if (dy) {
		const float cx = imguiOverlayOskKeyRect(unit, kh, g_ImGuiOverlayOskRow, g_ImGuiOverlayOskCol).GetCenter().x;
		g_ImGuiOverlayOskRow = (g_ImGuiOverlayOskRow + dy + kFojoOskNumRows) % kFojoOskNumRows;
		g_ImGuiOverlayOskCol = kFojoOskRows[g_ImGuiOverlayOskRow].count - 1;

		for (s32 i = 0; i < kFojoOskRows[g_ImGuiOverlayOskRow].count; ++i) {
			if (cx <= imguiOverlayOskKeyRect(unit, kh, g_ImGuiOverlayOskRow, i).Max.x + 0.5f) {
				g_ImGuiOverlayOskCol = i;
				break;
			}
		}
	}
}

static ImRect imguiOverlayOskSteamButtonRect(void)
{
	const float kh = imguiOverlayOskKeyHeight();
	const ImGuiViewport *viewport = ImGui::GetMainViewport();
	const float w = kh * 6.0f;

	return ImRect(viewport->GetCenter().x - w * 0.5f, viewport->Pos.y + kh * 0.2f,
			viewport->GetCenter().x + w * 0.5f, viewport->Pos.y + kh * 1.2f);
}

/**
 * Taps and clicks on the keyboard, taken before ImGui is shown them. Returns
 * true for an event that was the keyboard's.
 *
 * ImGui must not see these at all. A press outside the field ends the edit,
 * and a press that arrives with the pointer having moved, which is every tap
 * of a finger, is read by the field as a drag and selects its text.
 */
static bool imguiOverlayOskEvent(const SDL_Event *event)
{
	static bool held = false;

	if (event->type == SDL_MOUSEBUTTONUP && event->button.button == SDL_BUTTON_LEFT && held) {
		held = false;
		return true;
	}

	if (event->type != SDL_MOUSEBUTTONDOWN || event->button.button != SDL_BUTTON_LEFT
			|| !g_ImGuiOverlayVisible || !(g_ImGuiOverlayOskOn || g_ImGuiOverlayOskSteamOn)) {
		return false;
	}

	const ImVec2 at((float)event->button.x, (float)event->button.y);

	if (g_ImGuiOverlayOskSteamOn) {
		if (!imguiOverlayOskSteamButtonRect().Contains(at)) {
			return false;
		}

		imguiOverlaySetKeyboardMode(kFojoKbdBuiltin);
		held = true;
		return true;
	}

	float kh;
	const ImRect box = imguiOverlayOskRect(&kh);

	if (!box.Contains(at)) {
		return false;
	}

	held = true;

	for (s32 row = 0; row < kFojoOskNumRows; ++row) {
		for (s32 col = 0; col < kFojoOskRows[row].count; ++col) {
			if (imguiOverlayOskKeyRect(box, kh, row, col).Contains(at)) {
				g_ImGuiOverlayOskRow = row;
				g_ImGuiOverlayOskCol = col;
				imguiOverlayOskPress(&kFojoOskRows[row].keys[col]);
				return true;
			}
		}
	}

	return true;
}

static void imguiOverlayOskDraw(void)
{
	ImGuiContext &g = *GImGui;

	if (!g_ImGuiOverlayOskOn && !g_ImGuiOverlayOskSteamOn) {
		return;
	}

	const struct menucolourpalette &pal = g_MenuColours[MENUDIALOGTYPE_DEFAULT];
	const ImU32 edge = ImGui::GetColorU32(imguiOverlayPdColour(pal.dialog_border1, 1.0f));
	const ImU32 text = ImGui::GetColorU32(imguiOverlayPdColour(pal.item_unfocused, 1.0f));
	const ImU32 white = ImGui::GetColorU32(imguiOverlayPdColour(pal.item_focused_inner, 1.0f));
	const ImU32 well = ImGui::GetColorU32(imguiOverlayPdColour(pal.listgroup_headerbg, 1.0f));
	ImDrawList *dl = ImGui::GetForegroundDrawList();

	if (g_ImGuiOverlayOskSteamOn) {
		const char *label = "Built-in keyboard";
		const ImVec2 ts = ImGui::CalcTextSize(label);
		const ImRect button = imguiOverlayOskSteamButtonRect();

		dl->AddRectFilled(button.Min, button.Max, well);
		dl->AddRect(button.Min, button.Max, edge);
		dl->AddText(ImVec2(button.GetCenter().x - ts.x * 0.5f, button.GetCenter().y - ts.y * 0.5f), text, label);
		return;
	}

	float kh;
	const ImRect box = imguiOverlayOskRect(&kh);

	dl->AddRectFilled(box.Min, box.Max, ImGui::GetColorU32(imguiOverlayPdColour(pal.dialog_bodybg, 0.97f)));
	dl->AddRect(box.Min, box.Max, edge);

	// what is in the field, since the keyboard may be sitting on it
	{
		char echo[160];
		const ImGuiInputTextState *state = ImGui::GetInputTextState(g.ActiveId);
		s32 len = 0;

		if (state && state->TextA.Data) {
			const bool secret = (state->Flags & ImGuiInputTextFlags_Password) != 0;
			for (s32 i = 0; i < state->TextLen && len < (s32)sizeof(echo) - 2; ++i) {
				echo[len++] = secret ? '*' : state->TextA.Data[i];
			}
		}
		echo[len++] = '_';
		echo[len] = '\0';

		const ImVec2 at(box.Min.x + kh * 0.4f, box.Min.y + (kh * 1.15f - ImGui::GetFontSize()) * 0.5f);
		dl->PushClipRect(box.Min, ImVec2(box.Max.x - kh * 0.4f, box.Min.y + kh * 1.15f), true);
		dl->AddText(at, white, echo);
		dl->PopClipRect();
	}

	for (s32 row = 0; row < kFojoOskNumRows; ++row) {
		for (s32 col = 0; col < kFojoOskRows[row].count; ++col) {
			const struct imguiOverlayOskKey *key = &kFojoOskRows[row].keys[col];
			const ImRect r = imguiOverlayOskKeyRect(box, kh, row, col);
			// the pad's place is drawn only for a pad: a finger has its own
			const bool here = g_ImGuiOverlayPadActive && row == g_ImGuiOverlayOskRow && col == g_ImGuiOverlayOskCol;
			const bool lit = here || (key->code == kFojoOskShift && g_ImGuiOverlayOskShift);
			const char *label = g_ImGuiOverlayOskShift ? key->hi : key->lo;
			const ImVec2 ts = ImGui::CalcTextSize(label);

			dl->AddRectFilled(r.Min, r.Max, lit ? edge : well);
			dl->AddRect(r.Min, r.Max, here ? white : edge);
			dl->AddText(ImVec2(r.GetCenter().x - ts.x * 0.5f, r.GetCenter().y - ts.y * 0.5f), lit ? white : text, label);
		}
	}
}

// ---------------------------------------------------------------------------
// The pad.
//
// Hold select, then press start: the overlay opens, and the pad that did it
// owns the overlay until it closes. That pad says nothing to the game
// meanwhile (imguiOverlayCapturesPad, read by input.c); the other seats keep
// playing. The same chord closes it.
//
// What the owner's buttons do:
//   d-pad, left stick   move focus
//   A                   press what is focused; from the panel's list, go in
//   B                   back out: a popup, then an edited field, then, in the
//                       panel, from the content to the list and from the list
//                       out of the overlay; in the windows, park the window
//   LB, RB              previous and next tab
//   right stick         scroll
//   X                   right-click what is focused
//   L3                  cursor mode, below
// and in the windows face only:
//   LT, RT              previous and next floor
//   Y                   the bar
//   start               the window menu
//
// Cursor mode is the left stick as a mouse, for what only a mouse can do:
// dragging a window, a splitter, ctrl-click picking. A is the left button, X
// the right, the right stick the wheel, RT held is ctrl, the d-pad nudges by a
// pixel. B or L3 leaves it.
//
// While the built-in keyboard is up the pad belongs to it: d-pad moves, A
// types, X is backspace, Y is space, start is enter, B puts it away.
//
// The pad is read raw (inputRawPad), not through the player's binds: these are
// the buttons under the thumb, whatever the game has been told they mean.
// ImGui's own gamepad reading is switched off, since it would take pad 0 for
// itself; its navigation is fed from here instead.
// ---------------------------------------------------------------------------
static u32 g_ImGuiOverlayPadPrev[INPUT_MAX_CONTROLLERS];
static bool g_ImGuiOverlayPadBackHeld = false;
static s32 g_ImGuiOverlayPadTabStep = 0;
static bool g_ImGuiOverlayPadCursor = false;
static ImVec2 g_ImGuiOverlayPadCursorPos;
static bool g_ImGuiOverlayPadOpenMenu = false;
static s32 g_ImGuiOverlayPadRightClick = 0;   // 2: press this frame, 1: let go
static bool g_ImGuiOverlayPadTrigPrev[2];
// A on a text field: see imguiOverlayPadUpdate
static ImGuiID g_ImGuiOverlayPadPressedOn = 0;
static s32 g_ImGuiOverlayPadPressedPopups = 0;
static s32 g_ImGuiOverlayPadTextTap = 0;      // 2: press this frame, 1: let go
static float g_ImGuiOverlayPadRepeat[4];       // seconds each direction has been held

static const float kFojoPadCursorSpeed = 1100.0f; // pixels a second at full stick
static const float kFojoPadRepeatDelay = 0.35f;
static const float kFojoPadRepeatRate = 0.09f;

// a direction as presses: once when it goes down, then again and again while
// it is held
static bool imguiOverlayPadDirPulse(s32 dir, bool down, float dt)
{
	float &held = g_ImGuiOverlayPadRepeat[dir];

	if (!down) {
		held = 0.0f;
		return false;
	}

	const float before = held;
	held += dt > 0.0f ? dt : 0.0001f;

	if (before == 0.0f) {
		return true;
	}

	if (held < kFojoPadRepeatDelay) {
		return false;
	}

	return (s32)((held - kFojoPadRepeatDelay) / kFojoPadRepeatRate)
			!= (s32)((before - kFojoPadRepeatDelay) / kFojoPadRepeatRate) || before < kFojoPadRepeatDelay;
}

static s32 (*g_ImGuiOverlayPadRead)(s32 idx, struct inputrawpad *out) = inputRawPad;

#define FOJO_PADBTN(b) (1U << SDL_CONTROLLER_BUTTON_##b)

static const float kFojoPadStickMove = 0.55f;
// past the pad's deadzone, how far counts as the scroll stick being held
static const float kFojoPadStickScroll = 0.05f;

bool imguiOverlayCapturesPad(s32 idx)
{
	if (!g_ImGuiOverlayInitialized || idx < 0) {
		return false;
	}

	// Every pad, not only the one driving the overlay: while it is up the
	// game hears nothing from anybody.
	return g_ImGuiOverlayVisible || (idx < 32 && (g_ImGuiOverlayPadDrain & (1U << idx)));
}

// The pads in slots a and b traded places (a seat was claimed). The overlay
// stays with the hand that opened it, a pad still letting go after the
// overlay closed keeps letting go, and nothing either pad is holding reads as
// a fresh press in its new slot.
void imguiOverlayPadSlotsSwapped(s32 a, s32 b)
{
	if (a < 0 || b < 0 || a >= INPUT_MAX_CONTROLLERS || b >= INPUT_MAX_CONTROLLERS || a == b) {
		return;
	}

	if (g_ImGuiOverlayPadOwner == a) {
		g_ImGuiOverlayPadOwner = b;
	} else if (g_ImGuiOverlayPadOwner == b) {
		g_ImGuiOverlayPadOwner = a;
	}

	const u32 da = (g_ImGuiOverlayPadDrain >> a) & 1U;
	const u32 db = (g_ImGuiOverlayPadDrain >> b) & 1U;
	g_ImGuiOverlayPadDrain &= ~((1U << a) | (1U << b));
	g_ImGuiOverlayPadDrain |= (da << b) | (db << a);

	g_ImGuiOverlayPadPrev[a] = ~0U;
	g_ImGuiOverlayPadPrev[b] = ~0U;
}

// B with nothing of ImGui's left to cancel. Decided on the press, from where
// focus stood at the end of the last frame.
static bool imguiOverlayPadBackIsOurs(void)
{
	const ImGuiContext &g = *GImGui;

	if (g.OpenPopupStack.Size > 0 || g.ActiveId != 0) {
		return false;
	}

	if (imguiOverlayPanelFace()) {
		return true;
	}

	// in a child of a window, B is ImGui's: it steps out to the window
	return !g.NavWindow || g.NavWindow == g.NavWindow->RootWindow;
}

static void imguiOverlayPadBack(void)
{
	if (imguiOverlayPanelFace()) {
		if (g_ImGuiOverlayPanelInContent) {
			g_ImGuiOverlayPanelFocusList = true;
		} else {
			imguiOverlaySetVisible(false);
		}
		return;
	}

	// the windows face: B parks the window it is in, which is what collapsing
	// one does
	const ImGuiContext &g = *GImGui;
	if (!g.NavWindow) {
		return;
	}

	for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
		if (strcmp(g_ImGuiOverlayWindowDefs[i].title, g.NavWindow->RootWindow->Name) == 0) {
			ImGui::SetWindowCollapsed(g_ImGuiOverlayWindowDefs[i].title, true, ImGuiCond_Always);
			return;
		}
	}
}

/**
 * Tabs under a pad: the ring and the selected tab are one thing, as the
 * highlight in one of the game's own menus is.
 *
 * ImGui keeps them apart. Its navigation moves the ring along a row of tabs
 * without opening any, and a tab opened from outside (LB / RB here) leaves the
 * ring wherever it was, so after a little of each two tabs looked chosen. So:
 * the ring arriving on a tab opens it, and LB / RB take the ring to the tab
 * they open.
 *
 * LB / RB move the bar in reach by one tab. In the panel that is the topmost
 * bar in the content; in the windows, the topmost in the focused window.
 *
 * Run after the frame's panels have been drawn, so the bars it finds are this
 * frame's.
 */
static ImGuiID g_ImGuiOverlayPadTabRing = 0;

static void imguiOverlayPadRingToTab(ImGuiTabBar *bar, ImGuiTabItem *tab)
{
	ImGuiWindow *window = bar->Window;

	if (!window) {
		return;
	}

	const float x = bar->BarRect.Min.x + tab->Offset - bar->ScrollingAnim;
	const ImRect rect(x, bar->BarRect.Min.y, x + tab->Width, bar->BarRect.Max.y);

	ImGui::SetFocusID(tab->ID, window);
	window->NavRectRel[ImGuiNavLayer_Main] = ImGui::WindowRectAbsToRel(window, rect);
	ImGui::SetNavCursorVisible(true);
	g_ImGuiOverlayPadTabRing = tab->ID;
}

static void imguiOverlayPadStepTabs(void)
{
	const s32 step = g_ImGuiOverlayPadTabStep;
	g_ImGuiOverlayPadTabStep = 0;

	ImGuiContext &g = *GImGui;
	const ImGuiWindow *scope = imguiOverlayPanelFace() ? g_ImGuiOverlayPanelContent
			: (g.NavWindow ? g.NavWindow->RootWindow : NULL);
	ImGuiTabBar *pick = NULL;
	const bool moved = g.NavId != g_ImGuiOverlayPadTabRing;

	g_ImGuiOverlayPadTabRing = g.NavId;

	for (int n = 0; n < g.TabBars.GetMapSize(); n++) {
		ImGuiTabBar *bar = g.TabBars.TryGetMapData(n);

		if (!bar || bar->CurrFrameVisible != g.FrameCount) {
			continue;
		}

		// the ring has just come to rest on one of this bar's tabs
		if (moved && g.NavId && g.NavCursorVisible && g.NavId != bar->SelectedTabId
				&& g.NavId != bar->NextSelectedTabId) {
			for (int i = 0; i < bar->Tabs.Size; i++) {
				if (bar->Tabs[i].ID == g.NavId) {
					ImGui::TabBarQueueFocus(bar, &bar->Tabs[i]);
					break;
				}
			}
		}

		if (!scope || bar->Tabs.Size < 2 || !scope->Rect().Contains(bar->BarRect.GetCenter())) {
			continue;
		}

		if (!pick || bar->BarRect.Min.y < pick->BarRect.Min.y) {
			pick = bar;
		}
	}

	if (step == 0 || !pick) {
		return;
	}

	for (int i = 0; i < pick->Tabs.Size; i++) {
		if (pick->Tabs[i].ID == pick->SelectedTabId) {
			ImGuiTabItem *next = &pick->Tabs[(i + step + pick->Tabs.Size) % pick->Tabs.Size];

			ImGui::TabBarQueueFocus(pick, next);

			// the ring goes with it, unless it is somewhere that is not
			// this bar's to take it from: the panel's list
			if (g.NavWindow && pick->Window && ImGui::IsWindowChildOf(g.NavWindow, pick->Window, false)) {
				imguiOverlayPadRingToTab(pick, next);
			}
			return;
		}
	}
}

/**
 * Once a frame, before ImGui starts its own: the chord, the hand-over, and the
 * owner's buttons turned into ImGui navigation.
 */
static void imguiOverlayPadUpdate(void)
{
	ImGuiIO &io = ImGui::GetIO();
	struct inputrawpad st[INPUT_MAX_CONTROLLERS];
	bool have[INPUT_MAX_CONTROLLERS];

	for (s32 i = 0; i < INPUT_MAX_CONTROLLERS; ++i) {
		have[i] = g_ImGuiOverlayPadRead(i, &st[i]) == 0;
		if (!have[i]) {
			memset(&st[i], 0, sizeof(st[i]));
			continue;
		}

		// the sticks as the game takes them: each pad's own deadzones from
		// pd.ini. A stick that rests a little off its middle is nothing
		// here, as it is nothing in the game; without this the right stick
		// scrolled every page by itself.
		st[i].lx = inputPadAxisDeadzoned(i, 0, st[i].lx);
		st[i].ly = inputPadAxisDeadzoned(i, 1, st[i].ly);
		st[i].rx = inputPadAxisDeadzoned(i, 2, st[i].rx);
		st[i].ry = inputPadAxisDeadzoned(i, 3, st[i].ry);
	}

	// once the overlay has closed, a pad is the game's again when it has
	// let go of everything, and so are the keyboard and the mouse
	for (s32 i = 0; i < INPUT_MAX_CONTROLLERS && g_ImGuiOverlayPadDrain; ++i) {
		if (!st[i].buttons && st[i].lt < 0.3f && st[i].rt < 0.3f) {
			g_ImGuiOverlayPadDrain &= ~(1U << i);
		}
	}
	if (!g_ImGuiOverlayVisible) {
		g_ImGuiOverlayPadDrain &= (1U << INPUT_MAX_CONTROLLERS) - 1;

		if (g_ImGuiOverlayKeyDrain) {
			int count = 0;
			const Uint8 *keys = SDL_GetKeyboardState(&count);
			bool held = false;

			for (int k = 0; k < count && !held; ++k) {
				held = keys[k] != 0;
			}
			g_ImGuiOverlayKeyDrain = held;
		}
		if (g_ImGuiOverlayMouseDrain) {
			g_ImGuiOverlayMouseDrain = SDL_GetMouseState(NULL, NULL) != 0;
		}
	}

	// start going down on a pad whose select was already down
	for (s32 i = 0; i < INPUT_MAX_CONTROLLERS; ++i) {
		const u32 pressed = st[i].buttons & ~g_ImGuiOverlayPadPrev[i];

		if (!(pressed & FOJO_PADBTN(START)) || !(g_ImGuiOverlayPadPrev[i] & FOJO_PADBTN(BACK))
				|| imguiExtOptionsIsCapturing()) {
			continue;
		}

		if (!g_ImGuiOverlayVisible) {
			g_ImGuiOverlayPadOwner = i;
			g_ImGuiOverlayPadActive = true;
			imguiOverlaySetVisible(true);
		} else if (g_ImGuiOverlayPadOwner < 0) {
			// a key opened it; this pad takes it over
			g_ImGuiOverlayPadOwner = i;
			g_ImGuiOverlayPadActive = true;
			g_ImGuiOverlayPanelFocusList = true;
		} else if (g_ImGuiOverlayPadOwner == i) {
			imguiOverlaySetVisible(false);
		}
	}

	const s32 owner = g_ImGuiOverlayVisible ? g_ImGuiOverlayPadOwner : -1;
	const bool feed = owner >= 0 && have[owner] && !imguiExtOptionsIsCapturing();
	const struct inputrawpad none = {};
	const struct inputrawpad &o = feed ? st[owner] : none;
	const u32 pressed = feed ? (o.buttons & ~g_ImGuiOverlayPadPrev[owner]) : 0;
	const bool trig[2] = { o.lt > 0.5f, o.rt > 0.5f };
	const bool panel = imguiOverlayPanelFace();

	// the up half of a key the keyboard tapped last frame
	if (g_ImGuiOverlayOskRelease != ImGuiKey_None) {
		io.AddKeyEvent(g_ImGuiOverlayOskRelease, false);
		g_ImGuiOverlayOskRelease = ImGuiKey_None;
	}

	if (!feed) {
		g_ImGuiOverlayPadCursor = false;
	}

	// a mouse or a finger takes the hints and the list's follow-focus away;
	// the pad takes them back. In cursor mode the mouse that moved is the pad.
	if (!g_ImGuiOverlayPadCursor && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f || io.MouseDown[0])) {
		g_ImGuiOverlayPadActive = false;
	}
	if (feed && (o.buttons || fabsf(o.lx) > kFojoPadStickMove || fabsf(o.ly) > kFojoPadStickMove)) {
		g_ImGuiOverlayPadActive = true;
	}

	// the built-in keyboard is up while a field is being typed into and the
	// last thing used was a pad or a finger
	const bool typing = g_ImGuiOverlayVisible && io.WantTextInput && GImGui->ActiveId != 0;
	const bool osk = typing && g_ImGuiOverlayKeyboardMode == kFojoKbdBuiltin
			&& (g_ImGuiOverlayPadActive || imguiOverlayLastPointerWasTouch());

	if (osk && !g_ImGuiOverlayOskOn) {
		// a field entered from the pad comes up with everything selected,
		// and the first letter would replace the lot
		imguiOverlayOskTap(ImGuiKey_End);
		g_ImGuiOverlayOskShift = false;
	}
	g_ImGuiOverlayOskOn = osk;
	g_ImGuiOverlayOskSteamOn = typing && g_ImGuiOverlayKeyboardMode == kFojoKbdSteam
			&& (g_ImGuiOverlayPadActive || imguiOverlayLastPointerWasTouch());

	const bool up = feed && ((o.buttons & FOJO_PADBTN(DPAD_UP)) || o.ly < -kFojoPadStickMove);
	const bool down = feed && ((o.buttons & FOJO_PADBTN(DPAD_DOWN)) || o.ly > kFojoPadStickMove);
	const bool left = feed && ((o.buttons & FOJO_PADBTN(DPAD_LEFT)) || o.lx < -kFojoPadStickMove);
	const bool right = feed && ((o.buttons & FOJO_PADBTN(DPAD_RIGHT)) || o.lx > kFojoPadStickMove);
	static bool wasRight = false;

	bool navUp = false, navDown = false, navLeft = false, navRight = false, navA = false, navB = false;
	float scrollX = 0.0f, scrollY = 0.0f;

	if (feed && osk) {
		// ---- the pad is the keyboard's
		const bool pu = imguiOverlayPadDirPulse(0, up, io.DeltaTime);
		const bool pd = imguiOverlayPadDirPulse(1, down, io.DeltaTime);
		const bool pl = imguiOverlayPadDirPulse(2, left, io.DeltaTime);
		const bool pr = imguiOverlayPadDirPulse(3, right, io.DeltaTime);

		if (pu) imguiOverlayOskMove(0, -1);
		if (pd) imguiOverlayOskMove(0, 1);
		if (pl) imguiOverlayOskMove(-1, 0);
		if (pr) imguiOverlayOskMove(1, 0);

		if (pressed & FOJO_PADBTN(A)) {
			imguiOverlayOskPress(&kFojoOskRows[g_ImGuiOverlayOskRow].keys[g_ImGuiOverlayOskCol]);
		}
		if (pressed & FOJO_PADBTN(X)) imguiOverlayOskTap(ImGuiKey_Backspace);
		if (pressed & FOJO_PADBTN(Y)) io.AddInputCharacter(' ');
		if ((pressed & FOJO_PADBTN(START)) && !(o.buttons & FOJO_PADBTN(BACK))) imguiOverlayOskTap(ImGuiKey_Enter);
		if (pressed & FOJO_PADBTN(B)) {
			ImGui::ClearActiveID();
			// this press is spent: it must not also back out of the panel
			g_ImGuiOverlayPadBackHeld = true;
		}
	} else if (feed && g_ImGuiOverlayPadCursor) {
		// ---- the pad is a mouse
		const float dt = io.DeltaTime > 0.0f ? io.DeltaTime : 1.0f / 60.0f;
		const ImVec2 size = io.DisplaySize;
		const float mag = sqrtf(o.lx * o.lx + o.ly * o.ly);

		if (mag > 0.0f) {
			// slow near the middle for small targets, fast at the rim
			const float speed = kFojoPadCursorSpeed * mag * mag * g_ImGuiOverlayUiScale;
			g_ImGuiOverlayPadCursorPos.x += o.lx / mag * speed * dt;
			g_ImGuiOverlayPadCursorPos.y += o.ly / mag * speed * dt;
		}

		if (pressed & FOJO_PADBTN(DPAD_LEFT)) g_ImGuiOverlayPadCursorPos.x -= 1.0f;
		if (pressed & FOJO_PADBTN(DPAD_RIGHT)) g_ImGuiOverlayPadCursorPos.x += 1.0f;
		if (pressed & FOJO_PADBTN(DPAD_UP)) g_ImGuiOverlayPadCursorPos.y -= 1.0f;
		if (pressed & FOJO_PADBTN(DPAD_DOWN)) g_ImGuiOverlayPadCursorPos.y += 1.0f;

		g_ImGuiOverlayPadCursorPos.x = ImClamp(g_ImGuiOverlayPadCursorPos.x, 0.0f, size.x - 1.0f);
		g_ImGuiOverlayPadCursorPos.y = ImClamp(g_ImGuiOverlayPadCursorPos.y, 0.0f, size.y - 1.0f);

		io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
		io.AddMousePosEvent(g_ImGuiOverlayPadCursorPos.x, g_ImGuiOverlayPadCursorPos.y);
		io.AddMouseButtonEvent(ImGuiMouseButton_Left, (o.buttons & FOJO_PADBTN(A)) != 0);
		io.AddMouseButtonEvent(ImGuiMouseButton_Right, (o.buttons & FOJO_PADBTN(X)) != 0);
		io.AddKeyEvent(ImGuiMod_Ctrl, trig[1]);

		if (o.ry != 0.0f) {
			io.AddMouseWheelEvent(0.0f, -o.ry * 12.0f * dt);
		}

		if (pressed & (FOJO_PADBTN(B) | FOJO_PADBTN(LEFTSTICK))) {
			g_ImGuiOverlayPadCursor = false;
			io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
			io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
			io.AddKeyEvent(ImGuiMod_Ctrl, false);
			g_ImGuiOverlayPadBackHeld = true;
		}
	} else if (feed) {
		// ---- the pad moves focus
		navUp = up;
		navDown = down;
		navLeft = left;
		navRight = right;
		navA = (o.buttons & FOJO_PADBTN(A)) != 0;

		// A is "press" to ImGui, and a text field does not answer to press: it
		// wants the button ImGui calls "input". Anything that does answer is
		// the active item by the next frame, or has opened a popup. So when A
		// went down on something and a frame later nothing has come of it,
		// the thing is a field, and it gets the other button.
		if (g_ImGuiOverlayPadPressedOn) {
			const ImGuiContext &g = *GImGui;
			if (g.ActiveId == 0 && g.NavId == g_ImGuiOverlayPadPressedOn
					&& g.OpenPopupStack.Size == g_ImGuiOverlayPadPressedPopups) {
				g_ImGuiOverlayPadTextTap = 2;
			}
			g_ImGuiOverlayPadPressedOn = 0;
		}
		if ((pressed & FOJO_PADBTN(A)) && GImGui->NavId && GImGui->ActiveId == 0) {
			g_ImGuiOverlayPadPressedOn = GImGui->NavId;
			g_ImGuiOverlayPadPressedPopups = GImGui->OpenPopupStack.Size;
		}

		scrollX = o.rx;
		scrollY = o.ry;

		// B: ImGui's while it has something to cancel, ours when it does not.
		// One press is one or the other from down to up.
		if (o.buttons & FOJO_PADBTN(B)) {
			if (pressed & FOJO_PADBTN(B)) {
				g_ImGuiOverlayPadBackHeld = imguiOverlayPadBackIsOurs();
				if (g_ImGuiOverlayPadBackHeld) {
					imguiOverlayPadBack();
				}
			}
			navB = !g_ImGuiOverlayPadBackHeld;
		}

		// From the list, right or A goes into the content. ImGui will not make
		// that step itself: its scoring does not reach across two sibling
		// children, flattened or not.
		if (panel && !g_ImGuiOverlayPanelInContent
				&& ((right && !wasRight) || (pressed & FOJO_PADBTN(A)))
				&& GImGui->OpenPopupStack.Size == 0 && GImGui->ActiveId == 0) {
			g_ImGuiOverlayPanelFocusContent = true;
		}

		if (pressed & FOJO_PADBTN(LEFTSHOULDER)) g_ImGuiOverlayPadTabStep = -1;
		if (pressed & FOJO_PADBTN(RIGHTSHOULDER)) g_ImGuiOverlayPadTabStep = 1;

		// X: a right-click on whatever holds focus, which is how every context
		// menu in here opens
		if ((pressed & FOJO_PADBTN(X)) && GImGui->NavWindow) {
			const ImGuiContext &g = *GImGui;
			const ImRect at = g.NavId ? ImGui::WindowRectRelToAbs(g.NavWindow, g.NavWindow->NavRectRel[g.NavLayer])
					: g.NavWindow->Rect();
			io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
			io.AddMousePosEvent(at.GetCenter().x, at.GetCenter().y);
			g_ImGuiOverlayPadRightClick = 2;
		}

		if (pressed & FOJO_PADBTN(LEFTSTICK)) {
			g_ImGuiOverlayPadCursor = true;
			g_ImGuiOverlayPadCursorPos = ImGui::IsMousePosValid(&io.MousePos) ? io.MousePos
					: ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
		}

		if (!panel) {
			if (trig[0] && !g_ImGuiOverlayPadTrigPrev[0]) {
				g_ImGuiOverlayWorkspace = (g_ImGuiOverlayWorkspace + kFojoWorkspaces - 1) % kFojoWorkspaces;
			}
			if (trig[1] && !g_ImGuiOverlayPadTrigPrev[1]) {
				g_ImGuiOverlayWorkspace = (g_ImGuiOverlayWorkspace + 1) % kFojoWorkspaces;
			}
			if (pressed & FOJO_PADBTN(Y)) {
				imguiOverlayOpenAwesomeBar();
			}
			if ((pressed & FOJO_PADBTN(START)) && !(o.buttons & FOJO_PADBTN(BACK))) {
				g_ImGuiOverlayPadOpenMenu = true;
			}
		}
	}

	if (!(o.buttons & FOJO_PADBTN(B))) {
		g_ImGuiOverlayPadBackHeld = false;
	}
	wasRight = right;
	g_ImGuiOverlayPadTrigPrev[0] = trig[0];
	g_ImGuiOverlayPadTrigPrev[1] = trig[1];

	if (g_ImGuiOverlayPadRightClick) {
		io.AddMouseButtonEvent(ImGuiMouseButton_Right, g_ImGuiOverlayPadRightClick == 2);
		g_ImGuiOverlayPadRightClick--;
	}

	// the backend drops this flag every frame it has no pad of its own, and
	// navigation by pad is off without it
	if (feed) {
		io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
	}

	io.AddKeyEvent(ImGuiKey_GamepadDpadUp, navUp);
	io.AddKeyEvent(ImGuiKey_GamepadDpadDown, navDown);
	io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, navLeft);
	io.AddKeyEvent(ImGuiKey_GamepadDpadRight, navRight);
	io.AddKeyEvent(ImGuiKey_GamepadFaceDown, navA);
	io.AddKeyEvent(ImGuiKey_GamepadFaceRight, navB);
	io.AddKeyEvent(ImGuiKey_GamepadFaceUp, g_ImGuiOverlayPadTextTap == 2);
	if (g_ImGuiOverlayPadTextTap) {
		g_ImGuiOverlayPadTextTap--;
	}
	// ImGui scrolls from its "left stick"; ours is busy moving focus, so the
	// right one stands in
	io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickUp, scrollY < -kFojoPadStickScroll, scrollY < 0.0f ? -scrollY : 0.0f);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, scrollY > kFojoPadStickScroll, scrollY > 0.0f ? scrollY : 0.0f);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickLeft, scrollX < -kFojoPadStickScroll, scrollX < 0.0f ? -scrollX : 0.0f);
	io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickRight, scrollX > kFojoPadStickScroll, scrollX > 0.0f ? scrollX : 0.0f);

	for (s32 i = 0; i < INPUT_MAX_CONTROLLERS; ++i) {
		g_ImGuiOverlayPadPrev[i] = st[i].buttons;
	}
}

/**
 * The panel face: the game dimmed, one panel in the middle of it, the
 * player-facing apps listed down the left, the picked one on the right.
 *
 * It fades in over kFojoPanelFadeSeconds when the overlay comes up and not when
 * the section changes. It cannot be moved, sized or collapsed, and it saves no
 * geometry: where it sits is a share of the screen, recomputed every frame.
 */
static void imguiOverlayDrawPanelFace(void)
{
	s32 rows[FOJOS_MAX_WINDOWS];
	s32 numrows = 0;
	s32 sel = 0;

	// her order for the list; a player-facing app this does not name follows
	// in table order
	static const char *const first[] = { "ExtOptions", "Netplay", "Profiles", "Players" };
	const s32 numfirst = (s32)(sizeof(first) / sizeof(first[0]));

	for (s32 pass = 0; pass <= numfirst; ++pass) {
		for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
			const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[i];
			bool named = false;

			if (def->dev || (def->gate && !def->gate())) {
				continue;
			}

			for (s32 k = 0; k < numfirst; ++k) {
				named = named || strcmp(def->key, first[k]) == 0;
			}

			if (pass < numfirst ? strcmp(def->key, first[pass]) != 0 : named) {
				continue;
			}

			if (strcmp(def->key, g_ImGuiOverlayPanelKey) == 0) {
				sel = numrows;
			}

			rows[numrows++] = i;
		}
	}

	if (numrows == 0) {
		return;
	}

	// a frame missed means the overlay was down, or the other face was up
	const s32 frame = ImGui::GetFrameCount();
	if (frame != g_ImGuiOverlayPanelLastFrame + 1) {
		g_ImGuiOverlayPanelFade = 0.0f;
		g_ImGuiOverlayPanelFocusList = g_ImGuiOverlayPadActive;
		g_ImGuiOverlayPanelFocusContent = false;
		g_ImGuiOverlayPanelInContent = false;
	}
	g_ImGuiOverlayPanelLastFrame = frame;
	g_ImGuiOverlayPanelFade += ImGui::GetIO().DeltaTime / kFojoPanelFadeSeconds;
	if (g_ImGuiOverlayPanelFade > 1.0f) {
		g_ImGuiOverlayPanelFade = 1.0f;
	}

	const float fade = g_ImGuiOverlayPanelFade;
	const ImGuiViewport *viewport = ImGui::GetMainViewport();
	const ImVec2 vmin = viewport->Pos;
	const ImVec2 vmax(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y);
	const struct menucolourpalette &pal = g_MenuColours[MENUDIALOGTYPE_DEFAULT];

	// the game goes dim behind it, so the panel does not have to be see-through
	ImGui::GetBackgroundDrawList()->AddRectFilled(vmin, vmax, IM_COL32(0, 0, 8, (int)(150.0f * fade)));

	ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(viewport->Size.x * kFojoPanelScreenShare,
			viewport->Size.y * kFojoPanelScreenShare), ImGuiCond_Always);

	// The panel is for a thumb on a pad or a finger on the Deck's screen, not
	// for a mouse: everything in it is taller and further apart than in the
	// windows, and the scrollbar is wide enough to grab.
	const ImGuiStyle &base = ImGui::GetStyle();
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(base.FramePadding.x * 1.5f, base.FramePadding.y * 2.2f));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(base.ItemSpacing.x * 1.25f, base.ItemSpacing.y * 1.75f));
	ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(base.CellPadding.x * 1.5f, base.CellPadding.y * 2.5f));
	ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, base.ScrollbarSize * 1.6f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(base.WindowPadding.x * 1.5f, base.WindowPadding.y * 1.5f));
	ImGui::PushStyleVar(ImGuiStyleVar_Alpha, fade);
	ImGui::PushStyleColor(ImGuiCol_WindowBg, imguiOverlayPdColour(pal.dialog_bodybg, kFojoPanelBodyAlpha));
	ImGui::PushFont(imguiOverlayFontBold(), 0.0f);
	ImGui::PushStyleColor(ImGuiCol_Text, imguiOverlayPdColour(pal.dialog_titlefg, 1.0f));
	const bool visible = ImGui::Begin("fojOS###FojoPanel", NULL,
			ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove
			| ImGuiWindowFlags_NoSavedSettings);
	ImGui::PopStyleColor();
	ImGui::PopFont();

	if (visible) {
		const ImGuiStyle &style = ImGui::GetStyle();
		const float rowh = ImGui::GetFrameHeight() * 1.2f;
		ImGuiID listId = 0;
		ImGuiWindow *listWindow = NULL;
		ImRect listRect;
		const bool hints = g_ImGuiOverlayPadActive;
		const float footh = (hints || imguiOverlayF11Live()) ? ImGui::GetTextLineHeightWithSpacing() : 0.0f;
		float navw = 0.0f;

		// the window titles carry the shell's name; a list under that name
		// does not need it on every row
		const char *labels[FOJOS_MAX_WINDOWS];
		for (s32 k = 0; k < numrows; ++k) {
			const char *title = g_ImGuiOverlayWindowDefs[rows[k]].title;
			labels[k] = strncmp(title, "Fojo ", 5) == 0 ? title + 5 : title;
			const float w = ImGui::CalcTextSize(labels[k]).x;
			navw = w > navw ? w : navw;
		}
		navw += style.FramePadding.x * 6.0f;

		// both halves are one focus scope, so a d-pad walks from the list
		// into the content and back without an "enter" and a "leave"
		ImGui::BeginChild("##FojoPanelNav", ImVec2(navw, -footh), ImGuiChildFlags_NavFlattened);
		ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
		for (s32 k = 0; k < numrows; ++k) {
			const bool on = k == sel;
			// the game's focused item is white on the dark bar
			if (on) {
				ImGui::PushStyleColor(ImGuiCol_Text, imguiOverlayPdColour(pal.item_focused_inner, 1.0f));
			}
			ImGui::PushID(k);
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + style.FramePadding.x);
			bool pick = ImGui::Selectable(labels[k], on, 0, ImVec2(navw - style.FramePadding.x * 2.0f, rowh));
			if (on) {
				listId = ImGui::GetItemID();
				listWindow = ImGui::GetCurrentWindow();
				listRect = ImGui::WindowRectAbsToRel(listWindow, GImGui->LastItemData.NavRect);
			}
			// on a pad the list is live: landing on a row shows it, the way
			// the game's own menus do
			pick = pick || (g_ImGuiOverlayPadActive && !on && ImGui::IsItemFocused());
			if (pick) {
				sel = k;
				snprintf(g_ImGuiOverlayPanelKey, sizeof(g_ImGuiOverlayPanelKey), "%s",
						g_ImGuiOverlayWindowDefs[rows[k]].key);
				ImGui::MarkIniSettingsDirty();
			}
			ImGui::PopID();
			if (on) {
				ImGui::PopStyleColor();
			}
		}
		ImGui::PopStyleVar();
		ImGui::EndChild();

		ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);

		ImGui::BeginChild("##FojoPanelContent", ImVec2(0.0f, -footh),
				ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened);
		g_ImGuiOverlayPanelContent = ImGui::GetCurrentWindow();
		if (g_ImGuiOverlayPanelFocusContent) {
			// lands on what was focused here last, or the first thing in it
			ImGui::SetWindowFocus();
			if (GImGui->NavId == 0) {
				ImGui::NavInitWindow(ImGui::GetCurrentWindow(), false);
			}
			ImGui::SetNavCursorVisible(true);
			g_ImGuiOverlayPanelFocusContent = false;
		}
		g_ImGuiOverlayWindowDefs[rows[sel]].draw();
		g_ImGuiOverlayPanelInContent = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
		imguiOverlayPanelTouchScroll();
		ImGui::EndChild();

		// Focus goes to the list here, after the content has been drawn, and
		// not where the row is: an item in the content that holds focus takes
		// it straight back while it draws, and a request made before that is
		// dropped.
		if (g_ImGuiOverlayPanelFocusList && listId) {
			ImGui::SetFocusID(listId, listWindow);
			listWindow->NavRectRel[ImGuiNavLayer_Main] = listRect;
			ImGui::SetNavCursorVisible(true);
			g_ImGuiOverlayPanelFocusList = false;
		}

		if (footh > 0.0f) {
			// the hints name the buttons of the thing in the hand, and say
			// nothing about keys while a pad is driving
			if (hints) {
				if (g_ImGuiOverlayOskOn) {
					ImGui::TextDisabled("A type    X backspace    Y space    Start enter    B done");
				} else if (g_ImGuiOverlayPadCursor) {
					ImGui::TextDisabled("A click    X right-click    RT ctrl    B or L3 back to focus");
				} else {
					ImGui::TextDisabled("A select    B back    LB / RB tab    L3 cursor    Select + Start close");
				}
			} else {
				ImGui::TextDisabled("Ctrl+F12: windows");
			}
		}
	}

	ImGui::End();
	ImGui::PopStyleColor();
	ImGui::PopStyleVar(6);
}

static void imguiOverlayStepPanelZoom(s32 dir)
{
	float zoom = g_ImGuiOverlayPanelZoom + 0.1f * dir;

	zoom = floorf(zoom * 10.0f + 0.5f) / 10.0f;
	g_ImGuiOverlayPanelZoom = zoom < kFojoPanelZoomMin ? kFojoPanelZoomMin
			: zoom > kFojoPanelZoomMax ? kFojoPanelZoomMax : zoom;
	imguiOverlaySaveWindowState();
}

void imguiOverlayRender(void)
{
	if (!g_ImGuiOverlayInitialized) {
		return;
	}

	imguiOverlayApplyFirstOpenDefaults();

	if (g_ImGuiOverlayVisible) {
		// The game re-locks the mouse behind the overlay: inputAutoLockMouse(true)
		// runs whenever a game menu closes (menu.c, menustop.c) and hot join's
		// per-slot menu reset reaches it too. A locked mouse is relative-only,
		// so ImGui stops seeing the cursor and the panel "will not latch".
		// Undo it every frame we are up, and remember to put it back on hide.
		if (inputMouseIsLocked()) {
			g_ImGuiOverlayRestoreMouseLock = true;
			inputLockMouse(0);
			inputMouseShowCursor(1);
		}

		const u32 previousWindowState = imguiOverlayGetWindowState();
		const u32 previousGeometry = imguiOverlayGeometryFingerprint();
		g_ImGuiOverlayExpandLatch = false;
		if (!imguiOverlayPropIsCurrent(g_ImGuiOverlayFocusProp)) {
			g_ImGuiOverlayFocusProp = NULL;
		}
		imguiOverlayApplyWindowGates();

		// F11 flips the face, for whoever has developer mode. A player never
		// lands in the windows by leaning on a key. The key itself is caught in
		// imguiOverlayProcessEvent.
		g_ImGuiOverlayDevModeSession = g_ImGuiOverlayDevModeSession || imguiOverlayDevModeOn();
		const bool faceFlip = g_ImGuiOverlayFaceFlipPending;
		g_ImGuiOverlayFaceFlipPending = false;
		if (faceFlip) {
			sysLogPrintf(LOG_NOTE, "DIAG f11: frame consumed flip, dev=%d session=%d face=%d",
					(int)imguiOverlayDevModeOn(), (int)g_ImGuiOverlayDevModeSession, (int)g_ImGuiOverlayFaceWanted);
		}
		if (faceFlip && imguiOverlayF11Live()) {
			if (!imguiOverlayDevModeOn()) {
				// back from user mode: developer mode on again, windows up
				g_ImGuiOverlayDevMode = true;
				g_ImGuiOverlayFaceWanted = kFojoFaceWindows;
			} else {
				g_ImGuiOverlayFaceWanted = g_ImGuiOverlayFaceWanted == kFojoFacePanel
						? kFojoFaceWindows : kFojoFacePanel;
			}
			imguiOverlaySaveWindowState();
		}

		const bool panel = imguiOverlayPanelFace();

		// Ctrl+1..4 switches floor. RouteGlobal so it works wherever focus is,
		// including inside a panel.
		for (s32 ws = 0; ws < kFojoWorkspaces; ++ws) {
			if (ImGui::Shortcut(ImGuiMod_Ctrl | (ImGuiKey)(ImGuiKey_1 + ws),
					ImGuiInputFlags_RouteGlobal)) {
				g_ImGuiOverlayWorkspace = ws;
			}
		}

		if (!panel && (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_P, ImGuiInputFlags_RouteGlobal)
				|| ImGui::Shortcut(ImGuiMod_Super | ImGuiKey_P, ImGuiInputFlags_RouteGlobal))) {
			imguiOverlayOpenAwesomeBar();
		}

		// A scale that arrived from the ini, or from anywhere that set the
		// global directly, reaches the style here. Geometry is already in that
		// scale, so this path deliberately does not rescale it.
		// It is also where the style follows the face, and the panel follows
		// the screen.
		if (g_ImGuiOverlayUiScaleApplied != imguiOverlayStyleScale()) {
			imguiOverlayApplyUiScale();
		}

		// Ctrl +/- zooms, Ctrl+0 back to the default. Ctrl is spoken for three
		// ways already -- 1..4 for floors, P for the bar, and click for the prop
		// picker -- and none of them is -, = or 0. Shift is accepted on = so
		// Ctrl+Shift+= (ie. Ctrl++ on a US layout) zooms in rather than doing
		// nothing.
		// Repeat, so holding the chord keeps stepping instead of one tap per 0.1.
		const ImGuiInputFlags zoomRoute = ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_Repeat;

		if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Equal, zoomRoute)
				|| ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Equal, zoomRoute)
				|| ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_KeypadAdd, zoomRoute)) {
			if (panel) {
				imguiOverlayStepPanelZoom(1);
			} else {
				imguiOverlayStepUiScale(1);
			}
		}

		if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Minus, zoomRoute)
				|| ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_KeypadSubtract, zoomRoute)) {
			if (panel) {
				imguiOverlayStepPanelZoom(-1);
			} else {
				imguiOverlayStepUiScale(-1);
			}
		}

		if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_0, ImGuiInputFlags_RouteGlobal)
				|| ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Keypad0, ImGuiInputFlags_RouteGlobal)) {
			if (panel) {
				g_ImGuiOverlayPanelZoom = 1.0f;
				imguiOverlaySaveWindowState();
			} else {
				imguiOverlaySetUiScale(kFojoUiScaleDefault);
			}
		}

		// the panel face has no window menu, no picking, no windows and no bar
		if (!panel) {
			if (g_ImGuiOverlayPadOpenMenu) {
				ImGui::OpenPopup("FojoWindowMenu");
			}
			imguiOverlayDrawWindowMenu();
			imguiOverlayDrawWindowContextMenu();
		}

		{
			const ImGuiIO &io = ImGui::GetIO();
			// ctrl-click still latches; the marker draw itself is a toggle now
			// (imguiOverlayDrawWorldMarkers, below the panels)
			if (!panel && !io.WantCaptureMouse && io.KeyCtrl && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
				// ctrl-click latches to "" whichever shown marker is nearest:
				// props when Show props, pads when Show pads, texture tags
				// when the Lua panel has them on. Hidden kinds are not pickable.
				f32 propScore, padScore, texScore;
				s32 texModel = 0;
				struct prop *picked = imguiOverlayPickPropAtMouse(io.MousePos, &propScore);
				const s32 padnum = imguiOverlayPickPadAtMouse(io.MousePos, &padScore);
				const s32 texnum = imguiOverlayPickTexLabelAtMouse(io.MousePos, &texScore, &texModel);

				if (picked && propScore <= padScore && propScore <= texScore) {
					imguiOverlayLatchPropEverywhere(picked);
				} else if (padnum >= 0 && padScore <= texScore) {
					imguiOverlayRegSetPad(kFojoRegUnnamed, padnum);
					g_ImGuiOverlayPadSel = padnum;
					g_ImGuiOverlayPadFilter.Clear();
					g_ImGuiOverlayOpenPads = true;
					g_ImGuiOverlayShowStage = true;
					imguiOverlayBringFlagToCurrentWorkspace(&g_ImGuiOverlayShowStage);
				} else if (texnum >= 0) {
					imguiOverlayRegSetTex(kFojoRegUnnamed, texnum, texModel);
					imguiOverlayFocusTextureId(texnum);
					imguiOverlayBringKeyToCurrentWorkspace("Textures");
				}
			}
		}

		// a latched prop always pulls Entities up, whatever the menu says
		if (!panel && g_ImGuiOverlayFocusProp) {
			g_ImGuiOverlayShowEntities = true;
		}

		for (s32 i = 0; i < g_ImGuiOverlayWindowCount; ++i) {
			const struct fojosWindow *def = &g_ImGuiOverlayWindowDefs[i];
			if (panel || !*def->open || !imguiOverlayWindowOnThisFloor(i)) {
				// closed, or living on a floor you are not standing on, or the
				// panel face is up. either
				// way it is not submitted this frame, so the next time it is,
				// it is reappearing and gets its geometry put back
				g_ImGuiOverlayWindowRt[i].live = false;
				continue;
			}

			if (imguiOverlayBeginWindow(i)) {
				def->draw();
			}

			ImGui::End();
		}

		if (panel) {
			imguiOverlayDrawPanelFace();
		} else {
			imguiOverlayDrawAwesomeBar();
		}

		g_ImGuiOverlayPadOpenMenu = false;
		imguiOverlayPadStepTabs();
		imguiOverlayOskDraw();

		if (imguiOverlayGetWindowState() != previousWindowState) {
			// opening or closing a window is worth writing out now
			imguiOverlaySaveWindowState();
		} else if (imguiOverlayGeometryFingerprint() != previousGeometry) {
			// dragging one is not: just mark it dirty and let ImGui's own
			// IniSavingRate (5s) coalesce the write, or this would hit the
			// disk on every frame of a drag
			ImGui::MarkIniSettingsDirty();
		}
	}

	// pd.texlabels: name tags on the textures nearest the screen centre,
	imguiOverlayDrawWorldMarkers();

	// drawn whether or not the overlay is up. Same recipe as the prop
	// markers above: a thin circle and small white text beside it, in
	// window space (the collector's fractions times DisplaySize, which is how
	// imguiOverlayProjectToWindow scales the prop positions).
	if (gfx_texlabels_max > 0) {
		struct GfxTexLabel labels[64];
		const s32 n = gfx_texlabels_collect(labels, gfx_texlabels_max > 64 ? 64 : gfx_texlabels_max);
		const ImVec2 disp = ImGui::GetIO().DisplaySize;
		ImDrawList *fg = ImGui::GetForegroundDrawList();
		for (s32 i = 0; i < n; i++) {
			const struct GfxTexLabel &l = labels[i];
			const ImVec2 p(l.x * disp.x, l.y * disp.y);
			const ImU32 col = l.id == 0 ? IM_COL32(79, 216, 255, 220) : IM_COL32(255, 210, 79, 200);
			char label[48];
			if (l.id == 0) snprintf(label, sizeof(label), "0x%04x", l.texnum);
			else snprintf(label, sizeof(label), "0x%04x m:0x%03x", l.texnum, l.id);
			fg->AddCircle(p, 4.0f, col, 0, 1.0f);
			// the nearest one sits on the crosshair: keep its text clear of it
			const float off = i == 0 ? 14.0f : 8.0f;
			fg->AddText(ImVec2(p.x + off, p.y - off), IM_COL32(255, 255, 255, 255), label);
		}
	}

	for (s32 i = 0; i < g_ImGuiOverlayDrawCount; ++i) {
		g_ImGuiOverlayDraws[i]();
	}

	ImGui::Render();
	ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

	for (s32 i = 0; i < g_ImGuiOverlayAfterRenderCount; ++i) {
		g_ImGuiOverlayAfterRender[i]();
	}
}

bool imguiOverlayCapturesKeyboard(void)
{
	return g_ImGuiOverlayInitialized && (g_ImGuiOverlayVisible || g_ImGuiOverlayKeyDrain);
}

bool imguiOverlayCapturesMouse(void)
{
	return g_ImGuiOverlayInitialized && (g_ImGuiOverlayVisible || g_ImGuiOverlayMouseDrain);
}
