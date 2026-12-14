#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <PR/ultratypes.h>
#include "platform.h"
#include "system.h"

extern s32 g_NetDedicatedMode; // 1 = the blind dedicated server
#include "fs.h"
#include "utils.h"
#include "romdata.h"
#include "mod.h"
#include "textrace.h"
#include "config.h"
#include "data.h"
#include "bss.h"
#include "game/body.h"
#include "game/training.h"
#include "game/stagetable.h"
#include "game/gamefile.h"
#include "game/env.h"
#include "game/lang.h"
#include "game/bodyshape.h"
#include "game/stagemusic.h"
#include "game/bondgun.h"
#include "game/fojorevive.h"

#define DEBUG_MODELS(fmt, ...) \
	do { if (g_DebugModels) sysLogPrintf(LOG_NOTE, fmt, ##__VA_ARGS__); } while (0)
#include "game/mplayer/mplayer.h"
#include "game/mplayer/setup.h"

#define MOD_TEXTURES_DIR "textures"
#define MOD_ANIMATIONS_DIR "animations"
#define MOD_SEQUENCES_DIR "sequences"


/*
 * Owning mod of a file id. See the encoding note in port/include/mod.h.
 *
 * The middle branch is the whole reason the encoding spends a bit. An id with
 * mod bits but no tag cannot be produced by MOD_FILEID_MAKE; it can only come
 * from somewhere that built the id by hand as (mod << 16), which is how this
 * convention was written at a dozen sites before the macros existed. Such an
 * id is answered as vanilla - the safe direction, a missing texture rather
 * than another mod's - and reported, because nothing else can see it: it
 * compiles, it warns about nothing, and the wrong texture it produces looks
 * like a mod authoring mistake.
 *
 * Capped rather than rate-limited by time: the interesting thing is which
 * call sites exist, and they are all hit within the first few loads.
 */
s32 modFileIdMod(s32 id)
{
	if (id < 0) {
		// -1 is "no file" (modeldefEditorWorkspaceUnload sets it). All-ones
		// has the tag bit and 0xff of mod bits, so it would otherwise decode
		// as a real id owned by a mod 255 that no array is sized for.
		return -1;
	}

	if ((id & MOD_FILEID_TAG) == 0) {
		if (id & (MOD_FILEID_MOD_MASK << MOD_FILEID_SHIFT)) {
			static u32 reported = 0;
			if (reported < 32) {
				reported++;
				sysLogPrintf(LOG_WARNING,
						"modFileIdMod: file id 0x%08x carries mod bits (%d) but no owner tag - "
						"built by hand instead of MOD_FILEID_MAKE; treating as vanilla",
						(u32)id, (id >> MOD_FILEID_SHIFT) & MOD_FILEID_MOD_MASK);
			}
		}
		return -1;
	}

	return (id >> MOD_FILEID_SHIFT) & MOD_FILEID_MOD_MASK;
}

extern struct stagemusic g_StageTracks[];
extern struct stageallocation g_StageAllocations8Mb[];
extern s32 g_MainIsBooting;
extern s32 g_MainChangeToStageNum;

extern struct headorbody *g_HeadsAndBodies;
extern struct headorbody g_HeadsAndBodiesOriginal[];
extern s32 g_NumHeadsAndBodies;
extern const u32 g_NumHeadsAndBodies_Original;

extern struct mphead *g_MpHeads;
extern struct mphead g_MpHeadsOriginal[];
extern s32 g_NumMpHeads;
extern const u32 g_NumMpHeads_Original;

extern struct mpbody *g_MpBodies;
extern struct mpbody g_MpBodiesOriginal[];
extern s32 g_NumMpBodies;
extern const u32 g_NumMpBodies_Original;

extern u32 g_NumModDirs;
extern char modDirs[64][FS_MAXPATH + 1];

extern struct modelstate g_ModelStates[NUM_MODELS];
extern s8 g_PropExplosionTypes[];

struct texturesurfaceconfig g_VanillaTextures[NUM_TEXTURES];
struct modelstate g_ModelStatesOriginal[NUM_MODELS];
s8 g_PropExplosionTypesOriginal[NUM_MODELS];

static struct { char *name; s32 id; } *g_ModHeadNames = NULL;
static void modBodyLabelsReset(void);
static s32 g_NumModHeadNames = 0;
static void modOperativesInvalidate(void);

static struct { char *name; u32 filenum; } *g_ModHandFileNames = NULL;
static s32 g_NumModHandFileNames = 0;

/*
 * Mp-slot tables: name <-> slot, rebuilt from the modconfigs every boot.
 *
 * A mod head that declares no slotnum is appended to g_MpHeads, and the index
 * it lands on is the index a saved profile stores: mpheadnum indexes
 * g_MpHeads (mpGetHeadId, mplayer.c:3161), not g_HeadsAndBodies. The index
 * therefore depends on roster order. What makes that safe is that nothing
 * durable keys on the index any more: a profile recovers its head and body by
 * NAME HASH through these tables (mplayer.c g_ExtendedProfileProperties
 * HeadNameHash / BodyNameHash, read back via modHeadSlotForHash) and a saved
 * setup records its bots by name; the stored index is only the fallback when
 * the name is gone.
 *
 * These tables used to be persisted too, one key per name under
 * [MpHeadSlots] / [MpBodySlots] in pd.ini, so that a name kept its index
 * across boots. That predates the name hash and it caused a bug: a
 * reservation outlived the mod that made it, the roster array was grown to
 * the highest reserved index and zeroed, and the zeroed row - headnum 0,
 * bodynum 0 (the dinner jacket), name 0 - was shown by the picker and crashed
 * when selected. So head and body tables are no longer written to pd.ini, and
 * on read any key still sitting in those two sections is forgotten so the next
 * configSave drops it (Catherine, 2026-10-10). [MpStageSlots] is unchanged:
 * a stagenum selects a row that exists already, and the table that hands rows
 * out still records its allocations there.
 *
 * Head names are unique across the shipped roster - 153 declarations in the
 * three character mods, 153 distinct names, no collision - so the head name
 * alone is the key and the mod name is not part of it. Two mods that do pick
 * the same name already replace each other's row; this does not change that.
 */
#define MOD_SLOT_MAX_NAME 64
#define MOD_MAX_SLOT_RESERVATIONS 512

// Highest index a save file can hold: mpheadnum and mpbodynum are written in
// 7 bits (mplayer.c:4171-4172 for the profile, :4701/:4716 for the bots).
#define MOD_MAX_PERSISTABLE_SLOT 127

// A reservation past this is a damaged ini, not an allocation.
#define MOD_MAX_SLOT_INDEX 1023

#define MOD_HEADSLOT_SECTION "MpHeadSlots"
#define MOD_BODYSLOT_SECTION "MpBodySlots"
#define MOD_STAGESLOT_SECTION "MpStageSlots"

struct modslotreservation {
	char name[MOD_SLOT_MAX_NAME];
	s32 slot;
};

struct modslottable {
	const char *section;
	s32 first;      // lowest index this table may hand out
	// Optional gate on which indices this table may hand out. NULL means every
	// index from `first` up is fair game, which is true of heads and bodies:
	// they append rows the mod itself supplies, so any index past the vanilla
	// count is a legal home. Stage rows are not like that - a stagenum selects
	// a row that already exists and carries data - so that table sets this.
	bool (*usable)(s32 slot);
	// Set when a name stored in pd.ini beside the 7-bit save field can restore
	// this table's slot after that field truncates it - the extended profile's
	// name hash for a player's head and body (mpProfileApplySlotHashes()), the
	// [MpSetup.<guid>] section's names for a setup's level and its bots
	// (mpsetupApplyExt() in mpsetups.c). Such a table has no effective
	// ceiling, so the warning in modSlotAdd() does not apply to it.
	bool hashrecovered;
	// Whether an explicit claim (`slotnum N`, `stage "STAGE_28"`) is written
	// to pd.ini as well as recorded in memory. A claim says nothing the
	// modconfig does not already say, so persisting it only leaves the key
	// behind when the block goes - the orphaned rows modsetcheck reports.
	// Heads and bodies still persist theirs: their claims are recorded at
	// parse time, and the persisted copy is what keeps an earlier-parsed
	// allocation off a later block's explicit slot on the first boot. Stages
	// prescan every explicit claim before the first allocation and do not
	// need that.
	bool persistclaims;
	// Whether this table is written to pd.ini at all. Heads and bodies are
	// not (see the note above); stages are.
	bool persistent;
	// When set, an ini key this returns false for is not an allocation - it is
	// a claim spelling (a row constant, a number) that an earlier build wrote -
	// and it is dropped on read so the next configSave prunes it. NULL keeps
	// every key.
	bool (*ownname)(const char *key);
	s32 count;
	u8 fullWarned;
	u8 ceilingWarned;
	struct modslotreservation entries[MOD_MAX_SLOT_RESERVATIONS];
};

static struct modslottable g_ModHeadSlots = { .section = MOD_HEADSLOT_SECTION, .hashrecovered = true, .persistclaims = true, .persistent = false };
static struct modslottable g_ModBodySlots = { .section = MOD_BODYSLOT_SECTION, .hashrecovered = true, .persistclaims = true, .persistent = false };
static bool modStageSlotUsable(s32 stagenum);
static bool modStageSlotOwnName(const char *key);
static void modStageSlotsPrescan(void);
static struct modslottable g_ModStageSlots = {
	.persistent = true,
	.section = MOD_STAGESLOT_SECTION,
	.first = 0,
	.usable = modStageSlotUsable,
	.ownname = modStageSlotOwnName,
	.hashrecovered = true,
};

/*
 * Which stagenums the allocator may hand out.
 *
 * The STAGE_EXTRA rows are the extension space and nothing else is: every
 * other row is a level the base game ships, and handing one out would silently
 * replace it. The names carry that intent already - upstream labels
 * STAGE_EXTRA20..23 Junkyard, Steel Mill, Mall and Tunnels, which are the four
 * Goldfinger 64 levels by name.
 *
 * The digit test is not decoration. STAGE_EXTRACTION shares the first eleven
 * characters and is a real solo mission; a prefix-only test hands it out.
 */
static bool modStageSlotUsable(s32 stagenum)
{
	const char *name = stageGetName(stagenum);

	if (!name || strncmp(name, "STAGE_EXTRA", 11) != 0) {
		return false;
	}

	if (name[11] < '0' || name[11] > '9') {
		return false;
	}

	// Claimed earlier this boot by an explicit block. Allocating over it would
	// hand two mods the same row and let roster order decide, which is the
	// thing this table exists to stop.
	if (stagenum >= 0 && stagenum < (s32)ARRAYCOUNT(g_ModStageNums)
			&& g_ModStageNums[stagenum] >= 0) {
		return false;
	}

	return true;
}

/*
 * The only [MpStageSlots] key that carries information is a level's own name:
 * the row the allocator gave it lives nowhere else. A key spelled as a number
 * or a STAGE_* row constant is a claim - modConfigParseStage re-derives it
 * from the modconfig every boot - and older builds wrote those too, which is
 * how a key like STAGE_MP_TEMPLE=37 outlives the block that made it.
 */
static bool modStageSlotOwnName(const char *key)
{
	if (key[0] >= '0' && key[0] <= '9') {
		return false;
	}

	return stageGetIndexByName(key) < 0;
}

static bool g_ModSlotsLoaded = false;

static struct modslotreservation *modSlotFind(struct modslottable *tbl, const char *name)
{
	for (s32 i = 0; i < tbl->count; ++i) {
		if (tbl->entries[i].name[0] && !strcmp(tbl->entries[i].name, name)) {
			return &tbl->entries[i];
		}
	}
	return NULL;
}

static bool modSlotTaken(struct modslottable *tbl, s32 slot)
{
	for (s32 i = 0; i < tbl->count; ++i) {
		if (tbl->entries[i].name[0] && tbl->entries[i].slot == slot) {
			return true;
		}
	}
	return false;
}

static struct modslotreservation *modSlotAdd(struct modslottable *tbl, const char *name, s32 slot, bool persist)
{
	char key[CONFIG_MAX_KEYNAME + 1];
	struct modslotreservation *r;

	if (tbl->count >= MOD_MAX_SLOT_RESERVATIONS) {
		if (!tbl->fullWarned) {
			tbl->fullWarned = 1;
			sysLogPrintf(LOG_WARNING,
					"modconfig: more than %d [%s] reservations; '%s' and later names fall back to roster order",
					MOD_MAX_SLOT_RESERVATIONS, tbl->section, name);
		}
		return NULL;
	}

	r = &tbl->entries[tbl->count++];
	snprintf(r->name, sizeof(r->name), "%s", name);
	r->slot = slot;

	// Registering is what puts the key in pd.ini: configSave writes back
	// whatever is registered. An unregistered entry still counts for
	// modSlotTaken, which is all a claim needs.
	if (persist && tbl->persistent) {
		// min == max, so configSet does not clamp it.
		snprintf(key, sizeof(key), "%s.%s", tbl->section, r->name);
		configRegisterInt(key, &r->slot, 0, 0);
	}

	if (slot > MOD_MAX_PERSISTABLE_SLOT && !tbl->hashrecovered && !tbl->ceilingWarned) {
		tbl->ceilingWarned = 1;
		sysLogPrintf(LOG_WARNING,
				"modconfig: [%s] '%s' got index %d; a save file holds 7 bits, so anything above %d cannot be stored",
				tbl->section, name, slot, MOD_MAX_PERSISTABLE_SLOT);
	}

	return r;
}

// A key this scan declines is forgotten outright. The config store now keeps
// an unbound key's value and writes it back (configSet/configSaveEntry), so
// "not registering it" no longer prunes it - dropping has to be said.
static void modSlotDrop(struct modslottable *tbl, const char *name)
{
	char key[CONFIG_MAX_SECNAME * 2 + 2];
	snprintf(key, sizeof(key), "%s.%s", tbl->section, name);
	configForgetKey(key);
}

static void modSlotForgetScanned(const char *name, const char *value, void *ctx)
{
	struct modslottable *tbl = ctx;
	static u32 reported = 0;

	if (!name || !name[0]) {
		return;
	}
	if (reported < 16) {
		reported++;
		sysLogPrintf(LOG_NOTE, "modconfig: [%s] '%s'=%s is from a build that persisted slots; dropped, slots are rebuilt from the modconfigs",
				tbl->section, name, value ? value : "");
	}
	modSlotDrop(tbl, name);
}

static void modSlotScanned(const char *name, const char *value, void *ctx)
{
	struct modslottable *tbl = ctx;
	s32 slot;

	if (!name || !name[0] || !value) {
		return;
	}

	slot = (s32)strtol(value, NULL, 0);

	if (slot < tbl->first || slot > MOD_MAX_SLOT_INDEX) {
		sysLogPrintf(LOG_WARNING, "modconfig: [%s] '%s' = %d is out of range; dropping the reservation",
				tbl->section, name, slot);
		modSlotDrop(tbl, name);
		return;
	}

	if (tbl->ownname && !tbl->ownname(name)) {
		sysLogPrintf(LOG_NOTE, "modconfig: [%s] '%s' = %d is a claim, not an allocation; dropping it "
				"(the modconfig that made it re-records it, or it is gone)",
				tbl->section, name, slot);
		modSlotDrop(tbl, name);
		return;
	}

	if (modSlotFind(tbl, name)) {
		return;
	}

	if (modSlotTaken(tbl, slot)) {
		sysLogPrintf(LOG_WARNING, "modconfig: [%s] '%s' wants index %d, already reserved; dropping the reservation",
				tbl->section, name, slot);
		modSlotDrop(tbl, name);
		return;
	}

	modSlotAdd(tbl, name, slot, true);
}

/*
 * Read the reservations back before any modconfig is parsed. Dropped keys are
 * forgotten (modSlotDrop), so the next configSave writes the file without
 * them and the name is reallocated on the run after that.
 */
void modSlotReservationsInit(void)
{
	if (g_ModSlotsLoaded) {
		return;
	}
	g_ModSlotsLoaded = true;

	g_ModHeadSlots.first = (s32)g_NumMpHeads_Original;
	g_ModBodySlots.first = (s32)g_NumMpBodies_Original;

	// A stagenum is not an append index: the floor is the bottom of the range
	// modConfigParseStage will accept, and modStageSlotUsable does the rest.
	g_ModStageSlots.first = 0x02;

	// Head and body slots are not persisted any more; a key an earlier build
	// left in those sections is forgotten so the next save drops it.
	configScanSection(CONFIG_PATH, MOD_HEADSLOT_SECTION, modSlotForgetScanned, &g_ModHeadSlots);
	configScanSection(CONFIG_PATH, MOD_BODYSLOT_SECTION, modSlotForgetScanned, &g_ModBodySlots);
	configScanSection(CONFIG_PATH, MOD_STAGESLOT_SECTION, modSlotScanned, &g_ModStageSlots);

	sysLogPrintf(LOG_NOTE,
			"modconfig: restored %d stage slot reservations from " CONFIG_FNAME "; head and body slots are rebuilt from the modconfigs",
			g_ModStageSlots.count);
}

static s32 modSlotReserve(struct modslottable *tbl, const char *name)
{
	struct modslotreservation *r;
	s32 slot;

	if (!name || !name[0]) {
		return -1;
	}

	modSlotReservationsInit();

	r = modSlotFind(tbl, name);
	if (r) {
		return r->slot;
	}

	slot = tbl->first;
	while (slot <= MOD_MAX_SLOT_INDEX
			&& (modSlotTaken(tbl, slot) || (tbl->usable && !tbl->usable(slot)))) {
		slot++;
	}

	// A gated table can genuinely run out, unlike heads and bodies which just
	// count upward. Say so instead of handing back MOD_MAX_SLOT_INDEX + 1.
	if (slot > MOD_MAX_SLOT_INDEX) {
		sysLogPrintf(LOG_ERROR, "modconfig: [%s] no free index left for '%s'", tbl->section, name);
		return -1;
	}

	r = modSlotAdd(tbl, name, slot, true);

	return r ? r->slot : -1;
}

/*
 * An explicit slotnum is the modconfig's own choice, so it is recorded rather
 * than allocated - otherwise a later auto-allocated name could be handed the
 * same index. Whether the record also reaches pd.ini is the table's call
 * (persistclaims); for stages it does not, so [MpStageSlots] holds allocations
 * only.
 */
static void modSlotClaim(struct modslottable *tbl, const char *name, s32 slot)
{
	struct modslotreservation *r;

	if (!name || !name[0]) {
		return;
	}

	modSlotReservationsInit();

	if (slot < tbl->first || slot > MOD_MAX_SLOT_INDEX) {
		return;
	}

	r = modSlotFind(tbl, name);
	if (r) {
		if (r->slot != slot) {
			sysLogPrintf(LOG_WARNING, "modconfig: [%s] '%s' is reserved at %d but the modconfig asks for %d; using %d",
					tbl->section, name, r->slot, slot, slot);
		}
		return;
	}

	if (modSlotTaken(tbl, slot)) {
		sysLogPrintf(LOG_WARNING, "modconfig: [%s] '%s' asks for index %d, already reserved by another name",
				tbl->section, name, slot);
		return;
	}

	modSlotAdd(tbl, name, slot, tbl->persistclaims);
}

/*
 * A stable 32-bit hash of a reservation name. FNV-1a, chosen because it is
 * four lines and deterministic across builds and platforms - this value is
 * written into a player's saved profile, so it must mean the same thing on
 * every machine and every future build. Do not "improve" it.
 */
u32 modSlotNameHash(const char *name)
{
	u32 h = 2166136261u;

	if (!name) {
		return 0;
	}

	while (*name) {
		h ^= (u8)*name++;
		h *= 16777619u;
	}

	// 0 means "no hash recorded", so never hand it out as a real one.
	return h ? h : 1u;
}

static const char *modSlotNameForIndex(struct modslottable *tbl, s32 slot)
{
	for (s32 i = 0; i < tbl->count; ++i) {
		if (tbl->entries[i].slot == slot) {
			return tbl->entries[i].name;
		}
	}

	return NULL;
}

static s32 modSlotIndexForHash(struct modslottable *tbl, u32 hash)
{
	if (!hash) {
		return -1;
	}

	for (s32 i = 0; i < tbl->count; ++i) {
		if (modSlotNameHash(tbl->entries[i].name) == hash) {
			return tbl->entries[i].slot;
		}
	}

	return -1;
}

const char *modHeadSlotName(s32 slot) { return modSlotNameForIndex(&g_ModHeadSlots, slot); }
const char *modBodySlotName(s32 slot) { return modSlotNameForIndex(&g_ModBodySlots, slot); }
s32 modHeadSlotForHash(u32 hash) { return modSlotIndexForHash(&g_ModHeadSlots, hash); }
s32 modBodySlotForHash(u32 hash) { return modSlotIndexForHash(&g_ModBodySlots, hash); }

// The reverse lookups a saved MP setup needs: a name back to the slot it
// holds THIS session, or -1 when no mounted mod reserved that name. Pure
// lookups - they never allocate, which is the difference from the Reserve
// functions and the reason a setup for an unmounted mod cannot be handed some
// other mod's row by accident.
static s32 modSlotIndexForName(struct modslottable *tbl, const char *name)
{
	if (!name || !name[0]) {
		return -1;
	}

	for (s32 i = 0; i < tbl->count; ++i) {
		if (!strcmp(tbl->entries[i].name, name)) {
			return tbl->entries[i].slot;
		}
	}

	return -1;
}

// A vanilla row has no reservation, so its name is NULL - "trust the number",
// which is right: vanilla stagenums never move.
const char *modStageSlotName(s32 stagenum) { return modSlotNameForIndex(&g_ModStageSlots, stagenum); }
s32 modStageSlotForName(const char *name) { return modSlotIndexForName(&g_ModStageSlots, name); }
s32 modHeadSlotForName(const char *name) { return modSlotIndexForName(&g_ModHeadSlots, name); }
s32 modBodySlotForName(const char *name) { return modSlotIndexForName(&g_ModBodySlots, name); }

s32 modHeadSlotReserve(const char *name) { return modSlotReserve(&g_ModHeadSlots, name); }
s32 modBodySlotReserve(const char *name) { return modSlotReserve(&g_ModBodySlots, name); }
void modHeadSlotClaim(const char *name, s32 slot) { modSlotClaim(&g_ModHeadSlots, name, slot); }
void modBodySlotClaim(const char *name, s32 slot) { modSlotClaim(&g_ModBodySlots, name, slot); }
s32 modStageSlotReserve(const char *name)
{
	// Explicit claims must ALL be known before the first allocation, and the
	// first modconfig parse of a boot happens before modCacheAllConfigs runs -
	// which is why wiring the prescan only into that function left the
	// allocator still taking rows aio declares by name. Guaranteeing it here
	// means no allocation can precede it, whoever parses first.
	modStageSlotsPrescan();

	return modSlotReserve(&g_ModStageSlots, name);
}
void modStageSlotClaim(const char *name, s32 slot) { modSlotClaim(&g_ModStageSlots, name, slot); }

// Per-mod cached config data (parsed once at boot, then just copied on modSwitch)
struct modelstate g_ModelStates_PerMod[64][NUM_MODELS];
s8 g_ExplosionTypes_PerMod[64][NUM_MODELS];
static bool g_ModConfigsCached = false;

s32 g_ModStageNums[NUM_STAGENUMS];

/*
 * A stage's terrainfile: the grid of heights a terrain stage is made from
 * (src/game/terrain.c), as a file id carrying its owning mod like the other
 * stage files. 0 for a stage that names none, which is every stage that has
 * a bg file and a tiles file to load. Kept beside the stage table and not in
 * it: stagetableentry mirrors the ROM's layout and has no room for a sixth.
 */
static s32 g_ModStageTerrainFileIds[NUM_STAGENUMS];

s32 modStageGetTerrainFileId(s32 stagenum)
{
	if (stagenum < 0 || stagenum >= NUM_STAGENUMS) {
		return 0;
	}

	return g_ModStageTerrainFileIds[stagenum];
}

/*
 * A stage's `combatcounts`: whether fojOS draws its allies, enemies and
 * killed readout over each player's view there (fojos_fojo.cpp). Off unless
 * the stage asks: the numbers mean something on a stage that makes
 * characters as it runs, and are clutter on one that does not.
 */
static u8 g_ModStageCombatCounts[NUM_STAGENUMS];

s32 modStageShowsCombatCounts(s32 stagenum)
{
	if (stagenum < 0 || stagenum >= NUM_STAGENUMS) {
		return false;
	}

	return g_ModStageCombatCounts[stagenum] != 0;
}

/*
 * A stage's `unleashfurniture`: furniture unleashed, from the experiment of
 * that name. On such a stage an object that can be pushed or grabbed
 * (OBJFLAG3_PUSHABLE, OBJFLAG3_GRABBABLE) is not leashed to its pad: vanilla
 * makes a pushable object harder to push the further it is from the pad it
 * started on. And an object being carried follows the height of whoever
 * carries it. Which objects can be grabbed is unchanged: only
 * OBJFLAG3_GRABBABLE ones.
 */
static u8 g_ModStageUnleashFurniture[NUM_STAGENUMS];

s32 modStageFurnitureUnleashed(s32 stagenum)
{
	if (stagenum < 0 || stagenum >= NUM_STAGENUMS) {
		return false;
	}

	return g_ModStageUnleashFurniture[stagenum] != 0;
}

/*
 * A stage's `maxlivechrs`: the most chrs that may be alive at once before
 * spawning stops (chrSpawnAtCoord, which every spawn goes through), or 0 for
 * no cap. Alive is chrsGetNumLiving's: players, hidden chrs and the dead are
 * not counted. Chrs the setup file places are not held to it, only counted;
 * nor is a spawn from the editor.
 */
static s16 g_ModStageMaxLiveChrs[NUM_STAGENUMS];

s32 modStageMaxLiveChrs(s32 stagenum)
{
	if (stagenum < 0 || stagenum >= NUM_STAGENUMS) {
		return 0;
	}

	return g_ModStageMaxLiveChrs[stagenum];
}

static bool g_DebugModStage = false;
#define MODSTAGE(...) if (g_DebugModStage) { sysLogPrintf(LOG_NOTE, "MODSTAGE " __VA_ARGS__); }

char g_ModNames[64][64];
char g_ModVersions[64][32];
char g_ModAuthors[64][64];

struct mparenagroup *g_MpArenaGroups = NULL;
s32 g_NumMpArenaGroups = 0;

#define MAX_IMPORTED_ASSETS 256
static char *g_ImportedAssets[MAX_IMPORTED_ASSETS];
static s32 g_NumImportedAssets = 0;

#define PARSE_STAGE_FLOAT(sec, name, v, min, max) \
	p = modConfigParseFloatValue(p, token, &v); \
	if (!p || v < (min) || v > (max)) { \
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: " sec " invalid " name " value: %s", stagenum, token); \
		return NULL; \
	}

#define PARSE_STAGE_INT(sec, name, v, min, max) \
	p = modConfigParseIntValue(p, token, &v); \
	if (!p || v < (min) || v > (max)) { \
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: " sec " invalid " name " value: %s", stagenum, token); \
		return NULL; \
	}

#define PARSE_STAGE_FILENAME(sec, name, v) \
	p = modConfigParseFileValue(p, token, &v, modnum); \
	if (!p) { \
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: " sec " invalid " name " value: %s", stagenum, token); \
		return NULL; \
	}

/*
 * Store a resolved file id into one of stagetableentry's five file fields.
 *
 * The fields are u32, so the store does not truncate and an owner tag survives
 * it; `modConfigParseFileValue` now stamps one on. Both halves are in place, so
 * the report below fires for every field a mod declares - one LOG_NOTE per
 * declared stage file per parse, which is the evidence that a stage's files
 * carry their declaring mod rather than resolving against g_ModNum.
 *
 * Per-field ownership needs no resolver: each of the five fields is stamped
 * with the modNum that parsed THAT line, so a stage whose bgfile comes from one
 * mod and whose setupfile comes from another resolves each against its own
 * owner at `romdataFileLoad`. g_Stages still holds one row per stage and the
 * last mod to parse a given field still wins that field - what changed is that
 * the winner's identity now travels with the value instead of being inferred
 * from whoever is active at load time.
 *
 * The test is >= 0, not != 0. It used to be != 0 because mod 0 read the same
 * as an untagged id and so could not be reported; now an untagged id reads as
 * -1 and every owner including mod 0 can be. LOG_NOTE rather than LOG_ERROR,
 * because an owner arriving here is what this is FOR, not a loss to shout
 * about. A vanilla field nobody declared keeps its raw ROM id, reads as -1, and
 * is not reported.
 */
#define SET_STAGE_FILEID(field, name, id) \
	do { \
		const s32 stageFileId = (s32)(id); \
		if (MOD_FILEID_MOD(stageFileId) >= 0) { \
			sysLogPrintf(LOG_NOTE, \
					"modconfig: stage 0x%02x: " name " id 0x%08x is owned by mod %d", \
					stagenum, stageFileId, MOD_FILEID_MOD(stageFileId)); \
		} \
		(field) = stageFileId; \
	} while (0)

/* The point of the widening: a stage field has to be able to hold a tagged id,
 * or romdataFileLoad falls back to g_ModNum and the stage loads whichever mod
 * is active. This cannot be observed from a headless run - videoInit()
 * (main.c:133) comes before modCacheAllConfigs() (pdmain.c:345) - so assert
 * the storage instead. */
_Static_assert(sizeof(((struct stagetableentry *)0)->setupfileid) >= sizeof(s32),
		"a stage file id field must be wide enough for MOD_FILEID_MAKE's owner bits");

#define PARSE_STAGE_STRING(sec, name, v) \
	p = strParseToken(p, token, NULL); \
	if (!p) { \
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: " sec " invalid " name " value: %s", stagenum, token); \
		return NULL; \
	} \
	v = strUnquote(token);

#define PARSE_INT(sec, name, v, min, max, ret) \
	p = modConfigParseIntValue(p, token, &v); \
	if (!p || v < (min) || v > (max)) { \
		sysLogPrintf(LOG_ERROR, "mod: %s: invalid " name " value: %s", sec, token); \
		return ret; \
	}

/*
 * Unknown keys, and why they are survivable.
 *
 * A modconfig is read by whatever build the player happens to be running, and
 * a key can be newer than the loader reading it. Every unknown key used to
 * return NULL all the way up to modConfigLoad, which broke out of its loop -
 * so one key nobody recognised threw away the entire file: heads, bodies,
 * stage claims, model states, the lot, and the mod loaded as though it had no
 * modconfig at all. Nothing reads modConfigLoad's return value, so the harm
 * was never the `success = false`; it was the `break` that came with it.
 *
 * That is the wrong trade. A config written for a newer loader should lose
 * the feature it asked for, not the mod. So an unknown key is now stepped
 * over and counted.
 *
 * Everything else stays fatal. A bad value for a key we DO know means the
 * file is not what it claims, and an unbalanced brace means every token after
 * it is misattributed; neither can be guessed past without corrupting what
 * has already been read.
 */

/*
 * True when nothing but whitespace, or a comment that owns the rest of its
 * line, stands between p and the next line.
 *
 * strParseToken treats '\n' as ordinary whitespace, so the token stream has
 * no line structure at all and the shape of an unknown key's value - a bare
 * word, a quoted string (one token, quotes included), three floats like
 * weather's constant_wind, a bracket list, a brace block - cannot be known
 * from the grammar. The files are line-oriented even though the grammar is
 * not: every key in every modconfig on disk and in PD_AIO_March_2026 is
 * written one per line. That convention is the only honest boundary there
 * is, so it is the one the skip uses.
 */
static bool modConfigAtLineEnd(const char *p)
{
	if (!p) {
		return true;
	}

	while (*p) {
		if (*p == '\n') {
			return true;
		}
		if ((u8)*p <= ' ') {
			++p;
			continue;
		}
		if (*p == ';' || *p == '#' || (p[0] == '/' && p[1] == '/')) {
			return true;
		}
		return false;
	}

	return true;
}

/*
 * Unknown keys are reported once per distinct name per config file, not once
 * per occurrence. A roster of seventeen stage blocks that all carry the same
 * key written for a newer loader is one fact about this build, not seventeen
 * about the config, and seventeen identical lines bury the warnings that are
 * about one place each. The tally printed at the end of modConfigLoad keeps
 * the counts the repeats would have carried.
 */
#define MODCONFIG_MAX_UNKNOWN_NAMES 8

static struct { char name[32]; s32 count; } g_UnknownKeys[MODCONFIG_MAX_UNKNOWN_NAMES];
static s32 g_NumUnknownKeyNames = 0;
static s32 g_NumUnknownKeyNamesDropped = 0;
static s32 g_NumUnknownKeysSkipped = 0;

static void modConfigUnknownKeysReset(void)
{
	memset(g_UnknownKeys, 0, sizeof(g_UnknownKeys));
	g_NumUnknownKeyNames = 0;
	g_NumUnknownKeyNamesDropped = 0;
	g_NumUnknownKeysSkipped = 0;
}

// Counts the sighting and answers whether this name has been seen before in
// this file. Past the table a new name is counted but not named; a config
// with more than MODCONFIG_MAX_UNKNOWN_NAMES distinct unknown keys is telling
// us one thing, not eight more.
static bool modConfigUnknownKeyFirstSighting(const char *key)
{
	++g_NumUnknownKeysSkipped;

	for (s32 i = 0; i < g_NumUnknownKeyNames; ++i) {
		if (!strcmp(g_UnknownKeys[i].name, key)) {
			++g_UnknownKeys[i].count;
			return false;
		}
	}

	if (g_NumUnknownKeyNames >= MODCONFIG_MAX_UNKNOWN_NAMES) {
		++g_NumUnknownKeyNamesDropped;
		return false;
	}

	strncpy(g_UnknownKeys[g_NumUnknownKeyNames].name, key, sizeof(g_UnknownKeys[0].name) - 1);
	g_UnknownKeys[g_NumUnknownKeyNames].name[sizeof(g_UnknownKeys[0].name) - 1] = '\0';
	g_UnknownKeys[g_NumUnknownKeyNames].count = 1;
	++g_NumUnknownKeyNames;

	return true;
}

static void modConfigUnknownKeysReport(const char *fname, const char *modname)
{
	if (!g_NumUnknownKeysSkipped) {
		return;
	}

	char list[256];
	s32 len = 0;

	list[0] = '\0';

	for (s32 i = 0; i < g_NumUnknownKeyNames; ++i) {
		const s32 n = snprintf(list + len, sizeof(list) - len, "%s%s x%d",
				len ? ", " : "", g_UnknownKeys[i].name, g_UnknownKeys[i].count);
		if (n < 0 || n >= (s32)(sizeof(list) - len)) {
			break;
		}
		len += n;
	}

	if (g_NumUnknownKeyNamesDropped) {
		snprintf(list + len, sizeof(list) - len, ", and %d more name(s)", g_NumUnknownKeyNamesDropped);
	}

	sysLogPrintf(LOG_WARNING,
			"modconfig: '%s' (mod '%s'): skipped %d key(s) this build does not know: %s. "
			"The rest of the config loaded; whatever those keys asked for did not happen.",
			fname, modname, g_NumUnknownKeysSkipped, list);
}

/*
 * Step over an unknown key and whatever was written as its value.
 *
 * Peek one token without consuming it. A brace opens a block, so step over
 * the whole balanced block - that is how a newer loader's new section
 * survives. Otherwise take every token still on the key's own line, which
 * covers a word, a quoted string, a multi-value key and a one-line bracket
 * list, and stop short of any brace, so a block written on one line keeps the
 * closing brace the loop above is waiting for. A key with no value at all,
 * like weather's cutscene_only, consumes nothing, because the next token is
 * already on the next line.
 *
 * What this cannot do is follow a braceless value that wraps across lines:
 * its tail lands in the next iteration, is reported as another unknown key,
 * and is skipped in turn. No config in the tree writes one. The line is the
 * honest boundary and that is what it costs.
 */
static char *modConfigSkipUnknownKey(char *p, const char *where, const char *key)
{
	if (modConfigUnknownKeyFirstSighting(key)) {
		sysLogPrintf(LOG_WARNING,
				"modconfig: %s: unknown key '%s' - skipped; the rest of the config still loads",
				where, key);
	}

	if (!p || modConfigAtLineEnd(p)) {
		return p;
	}

	char peek[UTIL_MAX_TOKEN + 1];
	peek[0] = '\0';

	char *after = strParseToken(p, peek, NULL);
	if (!after || !peek[0]) {
		return p;
	}

	if (peek[0] == '{' && peek[1] == '\0') {
		s32 depth = 1;
		p = after;
		while (p && depth > 0) {
			p = strParseToken(p, peek, NULL);
			if (!p || !peek[0]) {
				break;
			}
			if (peek[0] == '{' && peek[1] == '\0') {
				++depth;
			} else if (peek[0] == '}' && peek[1] == '\0') {
				--depth;
			}
		}
		return p;
	}

	// a closer belongs to whoever opened it
	if ((peek[0] == '}' || peek[0] == ']' || peek[0] == ')') && peek[1] == '\0') {
		return p;
	}

	p = after;
	while (!modConfigAtLineEnd(p)) {
		after = strParseToken(p, peek, NULL);
		if (!after || !peek[0]) {
			break;
		}
		if ((peek[0] == '{' || peek[0] == '}') && peek[1] == '\0') {
			break;
		}
		p = after;
	}

	return p;
}

static inline char *modConfigParseStringValue(char *p, char *token, char *value){
	p = strParseToken(p, token, NULL);
	if (!p) {
		return NULL;
	}
	char *t = strUnquote(token);
	strcpy(value, t);
	sysLogPrintf(LOG_NOTE, "modconfigParseStringValue %s", value);
	return p;
}
/*
 * Resolve a modconfig file value to a file id TAGGED with its declaring mod.
 *
 * The name lookup was already scoped to modNum and the owner was then thrown
 * away. Three of the four callers put it back by hand - heads (mod.c filenum),
 * hands (handfilenum) and ModelStates (File) each wrap the result in
 * MOD_FILEID_MAKE(modNum, ...) - and the five stage keys did not. So a stage
 * file id arrived at romdataFileLoad untagged, took its `modNum = g_ModNum`
 * fallback, and resolved against whichever mod happened to be ACTIVE rather
 * than the one that declared it.
 *
 * Stamping here makes the stage keys agree with the three that were already
 * right, and is a no-op for those three: MOD_FILEID_MAKE masks rawId to
 * 0xffff, so re-stamping an already-stamped id with the same modNum reproduces
 * it bit for bit. Both of those callers pass the same modNum they passed here,
 * so there is no mis-tag either.
 *
 * modNum is >= 0 at every live call site: modConfigLoad takes it from g_ModNum,
 * and all four callers of modConfigLoad set g_ModNum to a loop index over
 * [0, g_NumModDirs) or to 0 first (modCacheAllConfigs, pdmain.c:310/313) or
 * reach it only after modSwitch has repaired a negative g_ModNum. So the
 * negative-modNum hazard MOD_FILEID_MAKE warns about cannot arise here and is
 * not gated for, which keeps both branches below unconditionally tagged.
 *
 * The numeric branch used romdataFileGetName, which reads fileSlots[g_ModNum]
 * and ignores the modNum argument entirely - it validated a literal against the
 * ACTIVE mod's table. Harmless only because g_ModNum equals modNum at every
 * live site today; modCacheAllConfigs already parses one mod's config with
 * g_ModNum pointed at it, so the two would diverge the moment anything parsed
 * out of band. Fixed here rather than deferred, because tagging one branch and
 * not the other would leave the two halves of one function disagreeing about
 * whether their output carries an owner. romdataFileGetSlotName is the
 * mod-scoped spelling and bounds-checks modNum as well as fileNum. No config in
 * PD_AIO_March_2026 or in the working roster uses a numeric file value, so
 * nothing in either changes today.
 */
static inline char *modConfigParseFileValue(char *p, char *token, s32 *filenum, s32 modNum)
{
	p = strParseToken(p, token, NULL);
	if (!token[0]) {
		return NULL; // empty 
	}
	// check if it is a number already
	s32 num = strtol(token, NULL, 0);
	if (num > 0 && romdataFileGetSlotName(modNum, num)) {
		*filenum = MOD_FILEID_MAKE(modNum, num);
		return p;
	}
	// it's a filename
	char *unquoted = strUnquote(token);
	num = romdataFileGetNumForNameInMod(unquoted, modNum);
	if (num >= 0) {
		*filenum = MOD_FILEID_MAKE(modNum, num);
		return p;
	}
	/*
	 * Not ours. Until now that was the end of it: a modconfig could only name
	 * files its own mod shipped. That is the wrong shape for a pack whose
	 * ROSTER and whose ART live in different mods, which is how the AIO layout
	 * is built - and it is why mod_gex_characters' sixty handfilenum
	 * declarations for hands that live in mod_aio_characters all failed, and
	 * took eight bodies out of the character roster with them.
	 *
	 * romdataFileGetNumForNameAnyMod scans every mounted mod and WARNS when
	 * more than one claims the name, so a cross-mod hit is a reported
	 * resolution rather than a silent one - which matters, because names are
	 * the collision class this loader does not otherwise solve.
	 *
	 * Own-mod first is kept deliberately: a mod that ships a file always gets
	 * its own, and this only runs once that has missed. So no existing
	 * resolution changes - this can only turn a hard failure into a hit.
	 *
	 * NOTE THE ID: AnyMod returns a value that ALREADY carries its owner tag.
	 * Do not run MOD_FILEID_MAKE over it again. That tag is what keeps this
	 * honest - the file resolves across mods but still belongs to the mod that
	 * shipped it, and modeldef's texture remap follows it there.
	 */
	num = romdataFileGetNumForNameAnyMod(unquoted);
	if (num >= 0) {
		sysLogPrintf(LOG_NOTE,
				"modConfigParseFileValue: '%s' is not in mod %d; resolved to mod %d",
				unquoted, modNum, MOD_FILEID_MOD(num));
		*filenum = num;
		return p;
	}

	sysLogPrintf(LOG_ERROR, "modConfigParseFileValue: failed to find '%s' in mod %d or any mounted mod", unquoted, modNum);
	// the filename was invalid
	return NULL;
}

static inline char *modConfigParseIntValue(char *p, char *token, s32 *out)
{
	p = strParseToken(p, token, NULL);
	if (!token[0]) {
		return NULL; // empty 
	}
	char *endp = token;
	const s32 num = strtol(token, &endp, 0);
	if (num == 0 && (endp == token || *endp != '\0')) {
		return NULL;
	}
	*out = num;
	return p;
}

static inline char *modConfigParseFloatValue(char *p, char *token, f32 *out)
{
	p = strParseToken(p, token, NULL);
	if (!token[0]) {
		return NULL; // empty 
	}
	char *endp = token;
	const f32 num = strtof(token, &endp);
	if (num == 0.f && (endp == token || *endp != '\0')) {
		return NULL;
	}
	*out = num;
	return p;
}

static char *modConfigParseStageMusic(char *p, char *token, s32 stagenum)
{
	/*
	 * Used to find the stage's g_StageTracks row and write into it, refusing a
	 * stage without one - which was every STAGE_EXTRA row, so `music` could
	 * not be set on any level the loader placed. The tracks now go into a
	 * per-stagenum override that the getters consult first. A key the block
	 * omits keeps what the table row had, or -1 where there is no row
	 * (primary -1 = mpChooseTrack, as in the table).
	 */
	s32 primary = -1, ambient = -1, xtrack = -1;

	if (!stageGetModTracks(stagenum, &primary, &ambient, &xtrack)) {
		for (struct stagemusic *row = g_StageTracks; row->stagenum; ++row) {
			if (row->stagenum == stagenum) {
				primary = row->primarytrack;
				ambient = row->ambienttrack;
				xtrack = row->xtrack;
			break;
		}
	}
	}

	// eat opening bracket
	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	// parse keyvalues until } is reached
	s32 tmp = 0;
	p = strParseToken(p, token, NULL);
	while (p && token[0] && strcmp(token, "}") != 0) {
		if (!strcmp(token, "primarytrack")) {
			PARSE_STAGE_INT("music:", "primarytrack", tmp, -1, 128);
			primary = tmp;
		} else if (!strcmp(token, "ambienttrack")) {
			PARSE_STAGE_INT("music:", "ambienttrack", tmp, -1, 128);
			ambient = tmp;
		} else if (!strcmp(token, "xtrack")) {
			PARSE_STAGE_INT("music:", "xtrack", tmp, -1, 128);
			xtrack = tmp;
		} else {
			char where[40];
			snprintf(where, sizeof(where), "stage 0x%02x: music", stagenum);
			p = modConfigSkipUnknownKey(p, where, token);
		}
		p = strParseToken(p, token, NULL);
	}

	if (token[0] != '}') {
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: unterminated music block", stagenum);
		return NULL;
	}

	stageSetModTracks(stagenum, primary, ambient, xtrack);

	return p;
}

static char *modConfigParseStageWeatherRooms(char *p, char *token, s32 stagenum, struct weathercfg *wcfg)
{
	// determine where we can start adding rooms
	s32 idx;
	for (idx = 0; idx < WEATHERCFG_MAX_SKIPROOMS && wcfg->skiprooms[idx]; ++idx);

	// eat opening bracket
	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	// check if user wants to clear the whole list
	p = strParseToken(p, token, NULL);
	if (!strcmp(token, "clear")) {
		memset(wcfg->skiprooms, 0, sizeof(wcfg->skiprooms));
		idx = 0;
		p = strParseToken(p, token, NULL);
	}

	s32 tmp = 0;
	while (p && token[0] && strcmp(token, "}") != 0) {
		if (token[0] == ',' && !token[1]) {
			p = strParseToken(p, token, NULL);
			continue;
		}

		tmp = strtol(token, NULL, 0);
		if (tmp <= 0 || tmp > 32767) {
			sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: weather: rooms: invalid room %s", stagenum, token);
			return NULL;
		}

		if (idx < WEATHERCFG_MAX_SKIPROOMS) {
			wcfg->skiprooms[idx++] = tmp;
		}

		p = strParseToken(p, token, NULL);
	}

	if (token[0] != '}') {
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: weather: unterminated rooms block", stagenum);
		return NULL;
	}

	return p;
}

/*
 * env { KEYVALUES } - the stage's sky, fog, clouds and water: one row of
 * env.c's tables, carried by the level instead of by the row it sits on.
 * Every key is optional; absent keys take the values of the "Default" no-fog
 * row. `fog FOGMIN FOGMAX` present makes it a fog-table row, absent a no-fog
 * one.
 *   near N · far N · distfade OPA XLU REF · sky 0xRRGGBB · suns NAME
 *   clouds ENABLED SCALE TYPE 0xRRGGBB · water ENABLED SCALE TYPE 0xRRGGBB
 *   cloudsheight N · transparency 0|1
 */
static char *modConfigParseStageEnv(char *p, char *token, s32 stagenum)
{
	struct modstageenv env;
	s32 tmp = 0;
	s32 rgb = 0;
	char *name = NULL;

	envModStageEnvDefaults(&env);

	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: env: expected '{'", stagenum);
		return NULL;
	}

	p = strParseToken(p, token, NULL);
	while (p && token[0] && strcmp(token, "}") != 0) {
		if (!strcmp(token, "fog")) {
			PARSE_STAGE_INT("env:", "fog min", tmp, 0, 32767);
			env.fogmin = (s16)tmp;
			PARSE_STAGE_INT("env:", "fog max", tmp, 0, 32767);
			env.fogmax = (s16)tmp;
			env.fog = 1;
		} else if (!strcmp(token, "near")) {
			PARSE_STAGE_INT("env:", "near", tmp, 1, 32767);
			env.near = (s16)tmp;
		} else if (!strcmp(token, "far")) {
			PARSE_STAGE_INT("env:", "far", tmp, 1, 32767);
			env.far = (s16)tmp;
		} else if (!strcmp(token, "distfade")) {
			PARSE_STAGE_INT("env:", "distfade opaperc", tmp, 0, 32767);
			env.opaperc = (s16)tmp;
			PARSE_STAGE_INT("env:", "distfade xluperc", tmp, 0, 32767);
			env.xluperc = (s16)tmp;
			PARSE_STAGE_INT("env:", "distfade refdist", tmp, 0, 32767);
			env.refdist = (s16)tmp;
		} else if (!strcmp(token, "sky")) {
			PARSE_STAGE_INT("env:", "sky", rgb, 0, 0xffffff);
			env.sky_r = (rgb >> 16) & 0xff;
			env.sky_g = (rgb >> 8) & 0xff;
			env.sky_b = rgb & 0xff;
		} else if (!strcmp(token, "suns")) {
			PARSE_STAGE_STRING("env:", "suns", name);
			if (!envLookupSuns(name, &env.numsuns, &env.suns)) {
				sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: env: unknown suns '%s' "
						"(none default area51 villa ci skedar crashsite airbase)", stagenum, name);
				return NULL;
			}
		} else if (!strcmp(token, "clouds")) {
			PARSE_STAGE_INT("env:", "clouds enabled", tmp, 0, 1);
			env.clouds_enabled = (u8)tmp;
			PARSE_STAGE_INT("env:", "clouds scale", tmp, -32768, 32767);
			env.clouds_scale = (s16)tmp;
			PARSE_STAGE_INT("env:", "clouds type", tmp, 0, 255);
			env.clouds_type = (u8)tmp;
			PARSE_STAGE_INT("env:", "clouds rgb", rgb, 0, 0xffffff);
			env.clouds_r = (rgb >> 16) & 0xff;
			env.clouds_g = (rgb >> 8) & 0xff;
			env.clouds_b = rgb & 0xff;
		} else if (!strcmp(token, "water")) {
			PARSE_STAGE_INT("env:", "water enabled", tmp, 0, 1);
			env.water_enabled = (u8)tmp;
			PARSE_STAGE_INT("env:", "water scale", tmp, -32768, 32767);
			env.water_scale = (s16)tmp;
			PARSE_STAGE_INT("env:", "water type", tmp, 0, 255);
			env.water_type = (u8)tmp;
			PARSE_STAGE_INT("env:", "water rgb", rgb, 0, 0xffffff);
			env.water_r = (rgb >> 16) & 0xff;
			env.water_g = (rgb >> 8) & 0xff;
			env.water_b = rgb & 0xff;
		} else if (!strcmp(token, "cloudsheight")) {
			PARSE_STAGE_INT("env:", "cloudsheight", tmp, 0, 255);
			env.clouds_height = (u8)tmp;
		} else if (!strcmp(token, "transparency")) {
			PARSE_STAGE_INT("env:", "transparency", tmp, 0, 1);
			env.transparency = (u8)tmp;
		} else {
			char where[40];
			snprintf(where, sizeof(where), "stage 0x%02x: env", stagenum);
			p = modConfigSkipUnknownKey(p, where, token);
		}
		p = strParseToken(p, token, NULL);
	}

	if (token[0] != '}') {
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: unterminated env block", stagenum);
		return NULL;
	}

	envSetStageEnv(stagenum, &env);
	return p;
}

static char *modConfigParseStageWeather(char *p, char *token, s32 stagenum)
{
	s32 wi;
	struct weathercfg *wcfg = NULL;
	for (wi = 0; wi < ARRAYCOUNT(g_WeatherConfig) && g_WeatherConfig[wi].stagenum; ++wi) {
		if (g_WeatherConfig[wi].stagenum == stagenum) {
			break;
		}
	}

	if (wi >= WEATHERCFG_MAX_STAGES) {
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: no more space for weather config", stagenum);
		return NULL;
	}

	wcfg = &g_WeatherConfig[wi];

	if (!wcfg->stagenum) {
		// new weather config; initialize with defaults
		*wcfg = g_DefaultWeatherConfig;
		wcfg->stagenum = stagenum;
	} else {
		// flags have to be re-specified
		wcfg->flags = 0;
	}

	// eat opening bracket
	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	// parse keyvalues until } is reached
	s32 tmpi = 0;
	f32 tmpf = 0.f;
	p = strParseToken(p, token, NULL);
	while (p && token[0] && strcmp(token, "}") != 0) {
		if (!strcmp(token, "include_rooms") || !strcmp(token, "exclude_rooms")) {
			// include_rooms | exclude_rooms { ROOM_NUMBERS... }
			const s32 include = (token[0] == 'i');
			p = modConfigParseStageWeatherRooms(p, token, stagenum, wcfg);
			if (!p) {
				return NULL;
			}
			if (wcfg->skiprooms[0] && include) {
				wcfg->flags |= WEATHERFLAG_INCLUDE;
			}
		} else if (!strcmp(token, "cutscene_only")) {
			wcfg->flags |= WEATHERFLAG_CUTSCENE_ONLY;
		} else if (!strcmp(token, "constant_wind")) {
			PARSE_STAGE_FLOAT("weather:", "constant_wind (0)", wcfg->windanglerad, -M_TAU, M_TAU);
			PARSE_STAGE_FLOAT("weather:", "constant_wind (1)", wcfg->windspeedx, -1024.f, 1024.f);
			PARSE_STAGE_FLOAT("weather:", "constant_wind (2)", wcfg->windspeedz, -1024.f, 1024.f);
			wcfg->flags |= WEATHERFLAG_FORCE_WINDDIR;
		} else if (!strcmp(token, "windspeed")) {
			PARSE_STAGE_FLOAT("weather:", "windspeed", tmpf, -1024.f, 1024.f);
			wcfg->windspeed = tmpf;
		} else if (!strcmp(token, "ymin")) {
			PARSE_STAGE_FLOAT("weather:", "ymin", tmpf, -65536.f, 65536.f);
			wcfg->ymin = tmpf;
		} else if (!strcmp(token, "ymax")) {
			PARSE_STAGE_FLOAT("weather:", "ymax", tmpf, -65536.f, 65536.f);
			wcfg->ymax = tmpf;
		} else if (!strcmp(token, "zmax")) {
			PARSE_STAGE_FLOAT("weather:", "zmax", tmpf, -65536.f, 65536.f);
			wcfg->zmax = tmpf;
		} else {
			char where[40];
			snprintf(where, sizeof(where), "stage 0x%02x: weather", stagenum);
			p = modConfigSkipUnknownKey(p, where, token);
		}
		p = strParseToken(p, token, NULL);
	}

	if (token[0] != '}') {
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: unterminated weather block", stagenum);
		return NULL;
	}

	return p;
}

static char *modConfigParseTexture(char *p, char *token, s32 modnum) {
	s32 texid = 0;
	sysLogPrintf(LOG_ERROR, "modconfigParseTexture: parsing texture block: %s, p: %s", token, p);
	if (sscanf(p, "%x", &texid) == 1) {
		sysLogPrintf(LOG_ERROR, "modconfigParseTexture: found texture id: %d", texid);

		// texid is whatever hex the mod's modconfig.txt asked for, and mod
		// texture slots are now based at 4096, past the end of g_Textures[],
		// which is sized for the NUM_TEXTURES vanilla entries and nothing
		// else. Writing through an unchecked id is a heap write off the end
		// of that table. A non-vanilla texture has no vanilla surface config
		// to set, so the block is parsed to its closing brace as usual and
		// the assignments are simply skipped.
		bool isvanillatex = texid >= 0 && texid < NUM_TEXTURES;

		if (!isvanillatex) {
			sysLogPrintf(LOG_ERROR, "modconfig: texture 0x%x is outside the vanilla texture table; surface types ignored", texid);
		}

		while (1) {

			p = strParseToken(p, token, NULL);
			// p = modConfigNextToken(p, token);
			if (!p || strcmp(token, "}") == 0)
				break;

			if (strncmp(token, "surfacetype", 11) == 0) {
				s32 val = 0;
				sscanf(token + 11, "%d", &val);

				// Both fields are 4 bits wide, so any value fits, but
				// g_SurfaceTypes[] has only 15 entries and several of its
				// readers index it without a range test. 15 is storable and
				// out of range, and only a mod can put it there.
				if (isvanillatex && val >= 0 && val < ARRAYCOUNT(g_SurfaceTypes)) {
					g_Textures[texid].surfacetype = val;
				} else if (isvanillatex) {
					sysLogPrintf(LOG_ERROR, "modconfig: texture 0x%x: surfacetype %d out of range", texid, val);
				}
			} else if (strncmp(token, "soundsurfacetype", 16) == 0) {
				s32 val = 0;
				sscanf(token + 16, "%d", &val);

				if (isvanillatex && val >= 0 && val < ARRAYCOUNT(g_SurfaceTypes)) {
					g_Textures[texid].soundsurfacetype = val;
				} else if (isvanillatex) {
					sysLogPrintf(LOG_ERROR, "modconfig: texture 0x%x: soundsurfacetype %d out of range", texid, val);
				}
			}
		}
	}
	return p;
}

static char *modConfigSkipBlock(char *p, char *token)
{
	// eat opening bracket
	p = strParseToken(p, token, NULL);
	if (token[0] != '{') return NULL;

	// skip until }
	int depth = 1;
	while (p && token[0] && depth > 0) {
		p = strParseToken(p, token, NULL);
		if (!strcmp(token, "{")) depth++;
		else if (!strcmp(token, "}")) depth--;
	}
	return p;
}

void modResetMplayerArrays(void)
{
	if (g_HeadsAndBodies != g_HeadsAndBodiesOriginal) {
		free(g_HeadsAndBodies);
		g_HeadsAndBodies = g_HeadsAndBodiesOriginal;
		g_NumHeadsAndBodies = g_NumHeadsAndBodies_Original;
	}

	if (g_MpHeads != g_MpHeadsOriginal) {
		free(g_MpHeads);
		g_MpHeads = g_MpHeadsOriginal;
		g_NumMpHeads = g_NumMpHeads_Original;
	}

	if (g_MpBodies != g_MpBodiesOriginal) {
		free(g_MpBodies);
		g_MpBodies = g_MpBodiesOriginal;
		g_NumMpBodies = g_NumMpBodies_Original;
	}
	modBodyLabelsReset();

	// g_MpArenas points into g_MpArenas_AIO whenever a mod declared an arena,
	// so the pointer goes home before the array it names is released.
	// The rows no longer own their customname strings - mpArenasRebuild lends
	// them from the registry, which frees them in modStageRegReset below - so
	// freeing them here would be a double free.
	mpSetArenaMode(false);

	if (g_MpArenas_AIO) {
		free(g_MpArenas_AIO);
		g_MpArenas_AIO = NULL;
	}
	g_NumMpArenas_AIO = 0;

	if (g_MpArenaGroups) {
		free(g_MpArenaGroups);
		g_MpArenaGroups = NULL;
	}
	g_NumMpArenaGroups = 0;

	modStageRegReset();

	for (s32 i = 0; i < g_NumModHeadNames; ++i) {
		free(g_ModHeadNames[i].name);
	}
	free(g_ModHeadNames);
	g_ModHeadNames = NULL;
	g_NumModHeadNames = 0;
	modOperativesInvalidate();

	for (s32 i = 0; i < g_NumModHandFileNames; ++i) {
		free(g_ModHandFileNames[i].name);
	}
	free(g_ModHandFileNames);
	g_ModHandFileNames = NULL;
	g_NumModHandFileNames = 0;

	for (s32 i = 0; i < g_NumImportedAssets; ++i) {
		if (g_ImportedAssets[i]) {
			free(g_ImportedAssets[i]);
		}
	}
	g_NumImportedAssets = 0;
}

struct modconfigslotinfo {
	s32 slotNum;
	s32 bodySlotNum;
	s32 bodyName;
	s32 bodyHeadNum;
	u8 requireFeature;
	char handName[64];
	char bodyHeadName[64];
	char label[64];
};

/*
 * A body's display name as a literal, by mp body slot. g_MpBodies[].name is
 * a lang id, which is only useful for text the vanilla banks carry or a mod's
 * own bank adds; an imported roster (AIO's) names its bodies in banks that
 * overwrite live vanilla slots, so those ids cannot be used. `label "…"` on a
 * HeadsAndBodies block sets this instead, the way MpArena's label does for an
 * arena, and mpGetBodyName prefers it when set.
 */
static char **g_MpBodyLabels = NULL;
static s32 g_NumMpBodyLabels = 0;

static void modBodyLabelsReset(void)
{
	for (s32 i = 0; i < g_NumMpBodyLabels; ++i) {
		free(g_MpBodyLabels[i]);
	}
	free(g_MpBodyLabels);
	g_MpBodyLabels = NULL;
	g_NumMpBodyLabels = 0;
}

static void modBodyLabelSet(s32 slot, const char *label)
{
	if (slot < 0 || !label || !label[0]) {
		return;
	}
	if (slot >= g_NumMpBodyLabels) {
		char **grown = realloc(g_MpBodyLabels, (slot + 1) * sizeof(char *));
		if (!grown) {
			return;
		}
		memset(grown + g_NumMpBodyLabels, 0, (slot + 1 - g_NumMpBodyLabels) * sizeof(char *));
		g_MpBodyLabels = grown;
		g_NumMpBodyLabels = slot + 1;
	}
	free(g_MpBodyLabels[slot]);
	g_MpBodyLabels[slot] = malloc(strlen(label) + 1);
	if (g_MpBodyLabels[slot]) {
		strcpy(g_MpBodyLabels[slot], label);
	}
}

static void modBodyLabelMove(s32 from, s32 to)
{
	if (from < 0 || from >= g_NumMpBodyLabels) {
		return;
	}
	if (to >= g_NumMpBodyLabels) {
		return;
	}
	free(g_MpBodyLabels[to]);
	g_MpBodyLabels[to] = g_MpBodyLabels[from];
	g_MpBodyLabels[from] = NULL;
}

const char *modBodyLabel(s32 slot)
{
	if (slot < 0 || slot >= g_NumMpBodyLabels) {
		return NULL;
	}
	return g_MpBodyLabels[slot];
}

// A head or body whose model is named in its mod's file table but is not
// installed - a trimmed or partial copy of a pack - is skipped exactly like one
// whose `requiresrom` is not mounted: it never reaches g_HeadsAndBodies or the
// MP roster, so nothing can pick it and load NULL. The name resolving is not
// enough; romdataFileIsAvailable asks whether the bytes are actually there.
static bool modConfigHeadOrBodyFilePresent(s32 fileId, const char *key, const char *name)
{
	if (romdataFileIsAvailable(fileId)) {
		return true;
	}

	const s32 owner = MOD_FILEID_MOD(fileId);
	const char *fileName = owner >= 0 ? romdataFileGetSlotName(owner, MOD_FILEID_RAW(fileId)) : romdataFileGetName(fileId);

	sysLogPrintf(LOG_WARNING, "modconfig: HeadsAndBodies '%s': %s '%s' (mod %d) is declared but not installed, skipping entry",
	             name && name[0] ? name : "?", key, fileName ? fileName : "?", owner);
	return false;
}

// Returns updated p. Sets *skipEntry=1 if the entry should be discarded
// (e.g. file not found). On hard parse failure (a malformed value for a key
// we know), returns NULL with *skipEntry left as 0. An unknown key is not a
// hard failure; it is skipped and the rest of the entry is kept.
static char *modConfigParseHeadOrBodyEntry(char *p, char *token, struct headorbody *item, s32 modNum, char *nameOut, struct modconfigslotinfo *slotInfo, s32 *skipEntry)
{
	s32 tmp = 0;
	f32 tmpf = 0.0f;
	char tmps[64] = "";
	if (skipEntry) *skipEntry = 0;

	while (p && token[0] && strcmp(token, "}") != 0) {
		if (!strcmp(token, "ismale")) {
			PARSE_INT("HeadsAndBodies", "ismale", tmp, 0, 1, NULL);
			item->ismale = tmp;
		}	else if (!strcmp(token, "requiresrom")) {
			p = modConfigParseStringValue(p, token, tmps);
			if (p) {
				sysLogPrintf(LOG_NOTE, "requiresrom %s", tmps);
				if (!romsourceIsMounted(tmps)){
					if (skipEntry) *skipEntry = 1;
					return NULL;
				}
			}
		} else if (!strcmp(token, "slotnum")) {
			PARSE_INT("HeadsAndBodies", "slotnum", tmp, 0, 255, NULL);
			if (slotInfo) slotInfo->slotNum = tmp;
		} else if (!strcmp(token, "requirefeature")) {
			PARSE_INT("HeadsAndBodies", "requirefeature", tmp, 0, 255, NULL);
			if (slotInfo) slotInfo->requireFeature = tmp;
		} else if (!strcmp(token, "bodyslotnum")) {
			PARSE_INT("HeadsAndBodies", "bodyslotnum", tmp, 0, 255, NULL);
			if (slotInfo) slotInfo->bodySlotNum = tmp;
		} else if (!strcmp(token, "bodyname")) {
			PARSE_INT("HeadsAndBodies", "bodyname", tmp, 0, 0xFFFF, NULL);
			if (slotInfo) slotInfo->bodyName = tmp;
		} else if (!strcmp(token, "bodyheadnum")) {
			PARSE_INT("HeadsAndBodies", "bodyheadnum", tmp, 0, 0xFFFF, NULL);
			if (slotInfo) slotInfo->bodyHeadNum = tmp;
		} else if (!strcmp(token, "label") || !strcmp(token, "bodylabel")) {
			// the body's display name as a literal; see g_MpBodyLabels
			p = modConfigParseStringValue(p, token, tmps);
			if (p && slotInfo) {
				strncpy(slotInfo->label, tmps, 63);
				slotInfo->label[63] = '\0';
			}
		} else if (!strcmp(token, "bodyheadname")) {
			// bodyheadnum by name: the head this body pairs with in the
			// simulator, for a head a mod registered and so has no HEAD_
			// constant. The head's block must come earlier in the roster.
			p = modConfigParseStringValue(p, token, tmps);
			if (p && slotInfo) {
				strncpy(slotInfo->bodyHeadName, tmps, 63);
				slotInfo->bodyHeadName[63] = '\0';
			}
		} else if (!strcmp(token, "hasownhead") || !strcmp(token, "unk00_01")) {
			// `unk00_01` is the legacy field name kept for back-compat.
			PARSE_INT("HeadsAndBodies", "hasownhead", tmp, 0, 1, NULL);
			item->unk00_01 = tmp;
		} else if (!strcmp(token, "canvaryheight")) {
			PARSE_INT("HeadsAndBodies", "canvaryheight", tmp, 0, 1, NULL);
			item->canvaryheight = tmp;
		} else if (!strcmp(token, "type")) {
			PARSE_INT("HeadsAndBodies", "type", tmp, 0, 7, NULL);
			item->type = tmp;
		} else if (!strcmp(token, "height")) {
			PARSE_INT("HeadsAndBodies", "height", tmp, 0, 255, NULL);
			item->height = tmp;
		} else if (!strcmp(token, "filenum")) {
			p = modConfigParseFileValue(p, token, &tmp, modNum);
			if (!p) {
				sysLogPrintf(LOG_WARNING, "modconfig: HeadsAndBodies '%s': filenum unresolved, skipping entry",
				             nameOut && nameOut[0] ? nameOut : "?");
				if (skipEntry) *skipEntry = 1;
				return NULL;
			}
			item->filenum = MOD_FILEID_MAKE(modNum, tmp);
			if (!modConfigHeadOrBodyFilePresent(item->filenum, "filenum", nameOut)) {
				if (skipEntry) *skipEntry = 1;
				return NULL;
			}
		} else if (!strcmp(token, "scale")) {
			p = modConfigParseFloatValue(p, token, &tmpf);
			if (!p) return NULL;
			item->scale = tmpf;
		} else if (!strcmp(token, "animscale")) {
			p = modConfigParseFloatValue(p, token, &tmpf);
			if (!p) return NULL;
			item->animscale = tmpf;
		} else if (!strcmp(token, "handfilenum")) {
			p = modConfigParseFileValue(p, token, &tmp, modNum);
			if (!p) {
				sysLogPrintf(LOG_WARNING, "modconfig: HeadsAndBodies '%s': handfilenum unresolved, skipping entry",
				             nameOut && nameOut[0] ? nameOut : "?");
				if (skipEntry) *skipEntry = 1;
				return NULL;
			}
			item->handfilenum = MOD_FILEID_MAKE(modNum, tmp);
			if (!modConfigHeadOrBodyFilePresent(item->handfilenum, "handfilenum", nameOut)) {
				if (skipEntry) *skipEntry = 1;
				return NULL;
			}
			if (slotInfo) {
				strncpy(slotInfo->handName, strUnquote(token), 63);
				slotInfo->handName[63] = '\0';
			}
		} else if (!strcmp(token, "yoffset")) {
			PARSE_INT("HeadsAndBodies", "yoffset", tmp, -1000, 1000, NULL);
			item->yoffset = tmp;
		} else if (!strcmp(token, "rimy")) {
			// head: top of the neck loop. generated; 0 is a real value
			PARSE_INT("HeadsAndBodies", "rimy", tmp, -1000, 1000, NULL);
			item->rimy = tmp;
			item->hasrimy = 1;
		} else if (!strcmp(token, "collary")) {
			// body: top of the collar loop. generated; 0 is a real value
			PARSE_INT("HeadsAndBodies", "collary", tmp, -1000, 1000, NULL);
			item->collary = tmp;
			item->hascollary = 1;
		} else if (!strcmp(token, "name")) {
			p = strParseToken(p, token, NULL);
			if (nameOut) {
				strncpy(nameOut, strUnquote(token), 63);
				nameOut[63] = '\0';
			}
		} else {
			p = modConfigSkipUnknownKey(p, "HeadsAndBodies", token);
		}
		p = strParseToken(p, token, NULL);
	}
	return p;
}

static char *modConfigParseModelStates(char *p, char *token, s32 modNum)
{
	sysLogPrintf(LOG_NOTE, "modconfig: Parsing ModelStates block for mod %d", modNum);
	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		sysLogPrintf(LOG_ERROR, "modconfig: ModelStates: expected '{', got '%s'", token);
		return NULL;
	}

	s32 numParsed = 0;
	p = strParseToken(p, token, NULL);
	while (p && token[0] && strcmp(token, "}") != 0) {
		// Parse model ID (hex number)
		s32 modelId = strtol(token, NULL, 0);
		sysLogPrintf(LOG_NOTE, "  Parsing model ID: %s -> 0x%04x", token, modelId);
		if (modelId < 0 || modelId >= NUM_MODELS) {
			sysLogPrintf(LOG_ERROR, "modconfig: ModelStates: invalid model ID: %s", token);
			return NULL;
		}

		// Expect '{'
		p = strParseToken(p, token, NULL);
		if (token[0] != '{' || token[1] != '\0') {
			sysLogPrintf(LOG_ERROR, "modconfig: ModelStates: expected '{' after model ID, got '%s'", token);
			return NULL;
		}

		// Parse key-value pairs
		p = strParseToken(p, token, NULL);
		while (p && token[0] && strcmp(token, "}") != 0) {
			// Strip trailing colon from token if present
			s32 len = strlen(token);
			if (len > 0 && token[len - 1] == ':') {
				token[len - 1] = '\0';
			}

			if (!strcasecmp(token, "File")) {
				s32 fileNum = 0;
				p = modConfigParseFileValue(p, token, &fileNum, modNum);
				if (!p) return NULL;
				g_ModelStates[modelId].fileid = MOD_FILEID_MAKE(modNum, fileNum);
			} else if (!strcasecmp(token, "Scale")) {
				f32 scale = 0.0f;
				p = modConfigParseFloatValue(p, token, &scale);
				if (!p || scale <= 0.0f) {
					sysLogPrintf(LOG_ERROR, "modconfig: ModelStates: invalid scale value: %s", token);
					return NULL;
				}
				// Convert float scale to fixed-point (scale * 4096)
				u16 fixedScale = (u16)(scale * 4096.0f);
				g_ModelStates[modelId].scale = fixedScale;
				DEBUG_MODELS("  Model 0x%04x: scale %.4f -> 0x%04x (was 0x%04x)",
					modelId, scale, fixedScale, g_ModelStatesOriginal[modelId].scale);
				numParsed++;
			} else {
				char where[48];
				snprintf(where, sizeof(where), "ModelStates: model 0x%04x", modelId);
				p = modConfigSkipUnknownKey(p, where, token);
			}
			p = strParseToken(p, token, NULL);
		}

		if (token[0] != '}') {
			sysLogPrintf(LOG_ERROR, "modconfig: ModelStates: expected '}' after model properties");
			return NULL;
		}

		p = strParseToken(p, token, NULL);
	}

	if (token[0] != '}') {
		sysLogPrintf(LOG_ERROR, "modconfig: ModelStates: expected '}' at end of block");
		return NULL;
	}

	sysLogPrintf(LOG_NOTE, "modconfig: ModelStates: parsed %d model overrides", numParsed);
	return p;
}

static char *modConfigParseExplosionTypes(char *p, char *token, s32 modNum)
{
	sysLogPrintf(LOG_NOTE, "modconfig: Parsing ExplosionTypes block for mod %d", modNum);
	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		sysLogPrintf(LOG_ERROR, "modconfig: ExplosionTypes: expected '{', got '%s'", token);
		return NULL;
	}

	s32 numParsed = 0;
	p = strParseToken(p, token, NULL);
	while (p && token[0] && strcmp(token, "}") != 0) {
		// Parse model ID (hex number)
		s32 modelId = strtol(token, NULL, 0);
		if (modelId < 0 || modelId >= NUM_MODELS) {
			sysLogPrintf(LOG_ERROR, "modconfig: ExplosionTypes: invalid model ID: %s", token);
			return NULL;
		}

		// Expect '{'
		p = strParseToken(p, token, NULL);
		if (token[0] != '{' || token[1] != '\0') {
			sysLogPrintf(LOG_ERROR, "modconfig: ExplosionTypes: expected '{' after model ID, got '%s'", token);
			return NULL;
		}

		// Parse key-value pairs
		p = strParseToken(p, token, NULL);
		while (p && token[0] && strcmp(token, "}") != 0) {
			if (!strcasecmp(token, "Type")) {
				p = strParseToken(p, token, NULL);
				if (!p || token[0] != ':'  || token[1] != '\0') {
					sysLogPrintf(LOG_ERROR, "modconfig: ExplosionTypes: expected ':' after 'Type'");
					return NULL;
				}
				p = strParseToken(p, token, NULL);
				if (!p) return NULL;

				// Map explosion type name to value
				s8 expType = -1;
				if (!strcasecmp(token, "NONE")) expType = 0;
				else if (!strcasecmp(token, "BULLETHOLE")) expType = 1;
				else if (!strcasecmp(token, "EYESPY")) expType = 2;
				else if (!strcasecmp(token, "LAPTOP")) expType = 3;
				else if (!strcasecmp(token, "A51TABLE")) expType = 4;
				else if (!strcasecmp(token, "FRTARGET")) expType = 5;
				else if (!strcasecmp(token, "6")) expType = 6;
				else if (!strcasecmp(token, "7")) expType = 7;
				else if (!strcasecmp(token, "8")) expType = 8;
				else if (!strcasecmp(token, "9")) expType = 9;
				else if (!strcasecmp(token, "11")) expType = 11;
				else if (!strcasecmp(token, "12")) expType = 12;
				else if (!strcasecmp(token, "ROCKET")) expType = 13;
				else if (!strcasecmp(token, "GASBARREL")) expType = 14;
				else if (!strcasecmp(token, "16")) expType = 16;
				else if (!strcasecmp(token, "HUGE17")) expType = 17;
				else if (!strcasecmp(token, "BONDEXPLODE")) expType = 18;
				else if (!strcasecmp(token, "SDGRENADE")) expType = 21;
				else if (!strcasecmp(token, "PHOENIX")) expType = 22;
				else if (!strcasecmp(token, "DRAGONBOMBSPY")) expType = 23;
				else if (!strcasecmp(token, "24")) expType = 24;
				else if (!strcasecmp(token, "HUGE25")) expType = 25;
				else {
					sysLogPrintf(LOG_ERROR, "modconfig: ExplosionTypes: unknown explosion type: %s", token);
					return NULL;
				}

				g_PropExplosionTypes[modelId] = expType;
			} else {
				char where[48];
				snprintf(where, sizeof(where), "ExplosionTypes: model 0x%04x", modelId);
				p = modConfigSkipUnknownKey(p, where, token);
			}
			p = strParseToken(p, token, NULL);
		}

		if (token[0] != '}') {
			sysLogPrintf(LOG_ERROR, "modconfig: ExplosionTypes: expected '}' after model properties");
			return NULL;
		}

		p = strParseToken(p, token, NULL);
	}

	if (token[0] != '}') {
		sysLogPrintf(LOG_ERROR, "modconfig: ExplosionTypes: expected '}' at end of block");
		return NULL;
	}

	sysLogPrintf(LOG_NOTE, "modconfig: ExplosionTypes: parsed %d explosion type overrides", numParsed);
	return p;
}

static struct { char *name; s32 id; } g_VanillaHeadNames[] = {
	{ "head_dark_combat", HEAD_DARK_COMBAT },
	{ "head_elvis", HEAD_ELVIS },
	{ "head_ross", HEAD_ROSS },
	{ "head_carrington", HEAD_CARRINGTON },
	{ "head_mrblonde", HEAD_MRBLONDE },
	{ "head_trent", HEAD_TRENT },
	{ "head_ddshock", HEAD_DDSHOCK },
	{ "head_graham", HEAD_GRAHAM },
	{ "head_dark_frock", HEAD_DARK_FROCK },
	{ "head_secretary", HEAD_SECRETARY },
	{ "head_cassandra", HEAD_CASSANDRA },
	{ "head_theking", HEAD_THEKING },
	{ "head_fem_guard", HEAD_FEM_GUARD },
	{ "head_jon", HEAD_JON },
	{ "head_mark2", HEAD_MARK2 },
	{ "head_christ", HEAD_CHRIST },
	{ "head_russ", HEAD_RUSS },
	{ "head_grey", HEAD_GREY },
	{ "head_darling", HEAD_DARLING },
	{ "head_robert", HEAD_ROBERT },
	{ "head_beau1", HEAD_BEAU1 },
	{ "head_fem_guard2", HEAD_FEM_GUARD2 },
	{ "head_brian", HEAD_BRIAN },
	{ "head_jamie", HEAD_JAMIE },
	{ "head_duncan2", HEAD_DUNCAN2 },
	{ "head_biotech", HEAD_BIOTECH },
	{ "head_neil2", HEAD_NEIL2 },
	{ "head_edmcg", HEAD_EDMCG },
	{ "head_anka", HEAD_ANKA },
	{ "head_leslie_s", HEAD_LESLIE_S },
	{ "head_matt_c", HEAD_MATT_C },
	{ "head_peer_s", HEAD_PEER_S },
	{ "head_eileen_t", HEAD_EILEEN_T },
	{ "head_andy_r", HEAD_ANDY_R },
	{ "head_ben_r", HEAD_BEN_R },
	{ "head_steve_k", HEAD_STEVE_K },
	{ "head_jonathan", HEAD_JONATHAN },
	{ "head_maian_s", HEAD_MAIAN_S },
	{ "head_shaun", HEAD_SHAUN },
	{ "head_beau2", HEAD_BEAU2 },
	{ "head_eileen_h", HEAD_EILEEN_H },
	{ "head_scott_h", HEAD_SCOTT_H },
	{ "head_sanchez", HEAD_SANCHEZ },
	{ "head_darkaqua", HEAD_DARKAQUA },
	{ "head_ddsniper", HEAD_DDSNIPER },
	{ "head_beau3", HEAD_BEAU3 },
	{ "head_beau4", HEAD_BEAU4 },
	{ "head_beau5", HEAD_BEAU5 },
	{ "head_beau6", HEAD_BEAU6 },
	{ "head_griffey", HEAD_GRIFFEY },
	{ "head_moto", HEAD_MOTO },
	{ "head_keith", HEAD_KEITH },
	{ "head_winner", HEAD_WINNER },
	{ "head_a51faceplate", HEAD_A51FACEPLATE },
	{ "head_elvis_gogs", HEAD_ELVIS_GOGS },
	{ "head_stevem", HEAD_STEVEM },
	{ "head_dark_snow", HEAD_DARK_SNOW },
	{ "head_president", HEAD_PRESIDENT },
	{ "head_vd", HEAD_VD },
	{ "head_ken", HEAD_KEN },
	{ "head_joel", HEAD_JOEL },
	{ "head_tim", HEAD_TIM },
	{ "head_grant", HEAD_GRANT },
	{ "head_penny", HEAD_PENNY },
	{ "head_robin", HEAD_ROBIN },
	{ "head_alex", HEAD_ALEX },
	{ "head_julianne", HEAD_JULIANNE },
	{ "head_laura", HEAD_LAURA },
	{ "head_davec", HEAD_DAVEC },
	{ "head_cook", HEAD_COOK },
	{ "head_pryce", HEAD_PRYCE },
	{ "head_silke", HEAD_SILKE },
	{ "head_smith", HEAD_SMITH },
	{ "head_gareth", HEAD_GARETH },
	{ "head_murchie", HEAD_MURCHIE },
	{ "head_wong", HEAD_WONG },
	{ "head_carter", HEAD_CARTER },
	{ "head_tintin", HEAD_TINTIN },
	{ "head_munton", HEAD_MUNTON },
	{ "head_stamper", HEAD_STAMPER },
	{ "head_jones", HEAD_JONES },
	{ "head_phelps", HEAD_PHELPS },
	{ NULL, -1 }
};

static struct { char *name; s32 id; } g_VanillaBodyNames[] = {
	{ "body_dark_combat", BODY_DARK_COMBAT },
	{ "body_elvis1", BODY_ELVIS1 },
	{ "body_area51guard", BODY_AREA51GUARD },
	{ "body_overall", BODY_OVERALL },
	{ "body_carrington", BODY_CARRINGTON },
	{ "body_mrblonde", BODY_MRBLONDE },
	{ "body_skedar", BODY_SKEDAR },
	{ "body_trent", BODY_TRENT },
	{ "body_ddshock", BODY_DDSHOCK },
	{ "body_labtech", BODY_LABTECH },
	{ "body_stripes", BODY_STRIPES },
	{ "body_dark_frock", BODY_DARK_FROCK },
	{ "body_dark_trench", BODY_DARK_TRENCH },
	{ "body_officeworker", BODY_OFFICEWORKER },
	{ "body_officeworker2", BODY_OFFICEWORKER2 },
	{ "body_secretary", BODY_SECRETARY },
	{ "body_cassandra", BODY_CASSANDRA },
	{ "body_theking", BODY_THEKING },
	{ "body_fem_guard", BODY_FEM_GUARD },
	{ "body_dd_labtech", BODY_DD_LABTECH },
	{ "body_dd_secguard", BODY_DD_SECGUARD },
	{ "body_drcaroll", BODY_DRCAROLL },
	{ "body_eyespy", BODY_EYESPY },
	{ "body_dark_ripped", BODY_DARK_RIPPED },
	{ "body_dd_guard", BODY_DD_GUARD },
	{ "body_dd_shock_inf", BODY_DD_SHOCK_INF },
	{ "body_testchr", BODY_TESTCHR },
	{ "body_biotech", BODY_BIOTECH },
	{ "body_fbiguy", BODY_FBIGUY },
	{ "body_ciaguy", BODY_CIAGUY },
	{ "body_a51trooper", BODY_A51TROOPER },
	{ "body_a51airman", BODY_A51AIRMAN },
	{ "body_chicrob", BODY_CHICROB },
	{ "body_steward", BODY_STEWARD },
	{ "body_stewardess", BODY_STEWARDESS },
	{ "body_president", BODY_PRESIDENT },
	{ "body_stewardess_coat", BODY_STEWARDESS_COAT },
	{ "body_miniskedar", BODY_MINISKEDAR },
	{ "body_nsa_lackey", BODY_NSA_LACKEY },
	{ "body_pres_security", BODY_PRES_SECURITY },
	{ "body_negotiator", BODY_NEGOTIATOR },
	{ "body_g5_guard", BODY_G5_GUARD },
	{ "body_pelagic_guard", BODY_PELAGIC_GUARD },
	{ "body_g5_swat_guard", BODY_G5_SWAT_GUARD },
	{ "body_alaskan_guard", BODY_ALASKAN_GUARD },
	{ "body_maian_soldier", BODY_MAIAN_SOLDIER },
	{ "body_president_clone", BODY_PRESIDENT_CLONE },
	{ "body_president_clone2", BODY_PRESIDENT_CLONE2 },
	{ "body_dark_af1", BODY_DARK_AF1 },
	{ "body_darkwet", BODY_DARKWET },
	{ "body_darkaqualung", BODY_DARKAQUALUNG },
	{ "body_darksnow", BODY_DARKSNOW },
	{ "body_darklab", BODY_DARKLAB },
	{ "body_femlabtech", BODY_FEMLABTECH },
	{ "body_ddsniper", BODY_DDSNIPER },
	{ "body_pilotaf1", BODY_PILOTAF1 },
	{ "body_cilabtech", BODY_CILABTECH },
	{ "body_cifemtech", BODY_CIFEMTECH },
	{ "body_carreveningsuit", BODY_CARREVENINGSUIT },
	{ "body_jonathan", BODY_JONATHAN },
	{ "body_cisoldier", BODY_CISOLDIER },
	{ "body_skedarking", BODY_SKEDARKING },
	{ "body_elviswaistcoat", BODY_ELVISWAISTCOAT },
	{ "body_dark_leather", BODY_DARK_LEATHER },
	{ "body_dark_negotiator", BODY_DARK_NEGOTIATOR },
	{ NULL, -1 }
};

s32 modLookupHeadByName(const char *name)
{
	if (!name || !name[0]) return -1;

	// Check vanilla names
	for (s32 i = 0; g_VanillaHeadNames[i].name; ++i) {
		if (!strcmp(name, g_VanillaHeadNames[i].name)) {
			// Find which MpHead slot points to this HeadsAndBodies index
			for (s32 j = 0; j < g_NumMpHeads; ++j) {
				if (g_MpHeads[j].headnum == g_VanillaHeadNames[i].id) {
					return j;
				}
			}
			return -1;
		}
	}

	// Check dynamic mod names
	for (s32 i = 0; i < g_NumModHeadNames; ++i) {
		if (!strcmp(name, g_ModHeadNames[i].name)) {
			for (s32 j = 0; j < g_NumMpHeads; ++j) {
				if (g_MpHeads[j].headnum == g_ModHeadNames[i].id) {
					return j;
				}
			}
			return -1;
		}
	}

	return -1;
}

s32 modLookupHandFileByName(const char *name)
{
	if (!name || !name[0]) return -1;

	for (s32 i = 0; i < g_NumModHandFileNames; ++i) {
		if (!strcmp(name, g_ModHandFileNames[i].name)) {
			return (s32)g_ModHandFileNames[i].filenum;
		}
	}

	return -1;
}

s32 modHandNameCount(void)
{
	return g_NumModHandFileNames;
}

const char *modHandName(s32 index, u32 *filenum)
{
	if (index < 0 || index >= g_NumModHandFileNames) return NULL;
	if (filenum) *filenum = g_ModHandFileNames[index].filenum;
	return g_ModHandFileNames[index].name;
}

s32 modLookupHeadnumByName(const char *name)
{
	if (!name || !name[0]) return -1;

	for (s32 i = 0; g_VanillaHeadNames[i].name; ++i) {
		if (!strcmp(name, g_VanillaHeadNames[i].name)) {
			return g_VanillaHeadNames[i].id;
		}
	}

	for (s32 i = 0; i < g_NumModHeadNames; ++i) {
		if (!strcmp(name, g_ModHeadNames[i].name)) {
			return g_ModHeadNames[i].id;
		}
	}

	return -1;
}

// The HeadsAndBodies index for a body name, vanilla or mod-registered. The
// body twin of modLookupHeadnumByName: modLookupBodyByName answers with the
// MpBodies slot, which is the wrong currency for anything that sets a chr's
// bodynum directly.
s32 modLookupBodynumByName(const char *name)
{
	if (!name || !name[0]) return -1;

	for (s32 i = 0; g_VanillaBodyNames[i].name; ++i) {
		if (!strcmp(name, g_VanillaBodyNames[i].name)) {
			return g_VanillaBodyNames[i].id;
		}
	}

	for (s32 i = 0; i < g_NumModHeadNames; ++i) {
		if (!strcmp(name, g_ModHeadNames[i].name)) {
			return g_ModHeadNames[i].id;
		}
	}

	return -1;
}

s32 modLookupBodyByName(const char *name)
{
	if (!name || !name[0]) return -1;

	// Check vanilla names
	for (s32 i = 0; g_VanillaBodyNames[i].name; ++i) {
		if (!strcmp(name, g_VanillaBodyNames[i].name)) {
			for (s32 j = 0; j < g_NumMpBodies; ++j) {
				if (g_MpBodies[j].bodynum == g_VanillaBodyNames[i].id) {
					return j;
				}
			}
			return -1;
		}
	}

	// Check dynamic mod names
	for (s32 i = 0; i < g_NumModHeadNames; ++i) {
		if (!strcmp(name, g_ModHeadNames[i].name)) {
			for (s32 j = 0; j < g_NumMpBodies; ++j) {
				if (g_MpBodies[j].bodynum == g_ModHeadNames[i].id) {
					return j;
				}
			}
			return -1;
		}
	}

	return -1;
}

// Reverse lookup: given a HeadsAndBodies array index (the value stored in
// g_MpHeads[i].headnum or g_MpBodies[i].bodynum), return the matching
// name string from the vanilla or mod-registered name tables. Returns NULL
// if no name is registered for that slot.
const char *modGetNameForHeadBodyIndex(s32 headBodyIndex)
{
	if (headBodyIndex < 0) {
		return NULL;
	}
	for (s32 i = 0; g_VanillaHeadNames[i].name; ++i) {
		if (g_VanillaHeadNames[i].id == headBodyIndex) {
			return g_VanillaHeadNames[i].name;
		}
	}
	for (s32 i = 0; g_VanillaBodyNames[i].name; ++i) {
		if (g_VanillaBodyNames[i].id == headBodyIndex) {
			return g_VanillaBodyNames[i].name;
		}
	}
	for (s32 i = 0; i < g_NumModHeadNames; ++i) {
		if (g_ModHeadNames[i].id == headBodyIndex) {
			return g_ModHeadNames[i].name;
		}
	}
	return NULL;
}

static char *modConfigParseHeadsAndBodies(char *p, char *token, s32 modNum)
{
	struct headorbody tempItem;
	memset(&tempItem, 0, sizeof(tempItem));
	char name[64] = "";

	struct modconfigslotinfo slotInfo = { -1, -1, -1, -1, 0, "", "", "" };

	// Save the position right before the opening '{' so we can recover by
	// skipping the entire block if a non-fatal parse error occurs.
	char *blockStart = p;

	// eat opening bracket
	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	p = strParseToken(p, token, NULL);
	s32 skipEntry = 0;
	p = modConfigParseHeadOrBodyEntry(p, token, &tempItem, modNum, name, &slotInfo, &skipEntry);

	if (skipEntry) {
		// Soft failure: skip to end of block and continue parsing the modconfig.
		sysLogPrintf(LOG_WARNING, "modconfig: skipping HeadsAndBodies '%s' (mod %d): a file it needs is unresolved, not installed, or on an unmounted ROM",
		             name[0] ? name : "?", modNum);
		return modConfigSkipBlock(blockStart, token);
	}

	if (!p || token[0] != '}') {
		sysLogPrintf(LOG_ERROR, "modconfig: unterminated HeadsAndBodies block");
		return NULL;
	}

	// Ensure array is writable
	if (g_HeadsAndBodies == g_HeadsAndBodiesOriginal) {
		struct headorbody *new_array = malloc((g_NumHeadsAndBodies + 1) * sizeof(struct headorbody));
		if (!new_array) return NULL;
		memcpy(new_array, g_HeadsAndBodiesOriginal, g_NumHeadsAndBodies * sizeof(struct headorbody));
		g_HeadsAndBodies = new_array;
	}

	s32 replaceIndex = -1;
	if (name[0]) {
		// Check vanilla names first
		for (s32 i = 0; g_VanillaHeadNames[i].name; ++i) {
			if (!strcmp(name, g_VanillaHeadNames[i].name)) {
				replaceIndex = g_VanillaHeadNames[i].id;
				break;
			}
		}
		// Then check dynamic mod names
		if (replaceIndex < 0) {
			for (s32 i = 0; i < g_NumModHeadNames; ++i) {
				if (!strcmp(name, g_ModHeadNames[i].name)) {
					replaceIndex = g_ModHeadNames[i].id;
					break;
				}
			}
		}
	}

	if (replaceIndex >= 0) {
		// Overwrite existing head/body entry
		if (g_NumHeadsAndBodies > replaceIndex) {
			g_HeadsAndBodies[replaceIndex] = tempItem;
			sysLogPrintf(LOG_NOTE, "modconfig: replaced %s (index %d) with imported asset", name, replaceIndex);
		} else {
			sysLogPrintf(LOG_ERROR, "modconfig: cannot replace %s, array too small", name);
		}
	} else {
		// Append
		struct headorbody *new_array = realloc(g_HeadsAndBodies, (g_NumHeadsAndBodies + 1) * sizeof(struct headorbody));
		if (!new_array) {
			sysLogPrintf(LOG_ERROR, "modconfig: failed to allocate memory for HeadsAndBodies");
			return NULL;
		}
		g_HeadsAndBodies = new_array;
		g_HeadsAndBodies[g_NumHeadsAndBodies] = tempItem;
		g_NumHeadsAndBodies++;

		// Register name for future lookups (modLookupHeadByName etc.)
		if (name[0]) {
			void *tmp = realloc(g_ModHeadNames, (g_NumModHeadNames + 1) * sizeof(*g_ModHeadNames));
			if (tmp) {
				g_ModHeadNames = tmp;
				g_ModHeadNames[g_NumModHeadNames].name = strDuplicate(name);
				g_ModHeadNames[g_NumModHeadNames].id = g_NumHeadsAndBodies - 1;
				g_NumModHeadNames++;
				sysLogPrintf(LOG_NOTE, "modconfig: registered head name '%s' -> HeadsAndBodies[%d]",
				             name, g_NumHeadsAndBodies - 1);
			}
		}
	}

	// Register hand file name for future lookups (modLookupHandFileByName)
	if (slotInfo.handName[0]) {
		s32 replaced = 0;
		for (s32 i = 0; i < g_NumModHandFileNames; ++i) {
			if (!strcmp(slotInfo.handName, g_ModHandFileNames[i].name)) {
				g_ModHandFileNames[i].filenum = tempItem.handfilenum;
				replaced = 1;
				break;
			}
		}
		if (!replaced) {
			void *tmp = realloc(g_ModHandFileNames, (g_NumModHandFileNames + 1) * sizeof(*g_ModHandFileNames));
			if (tmp) {
				g_ModHandFileNames = tmp;
				g_ModHandFileNames[g_NumModHandFileNames].name = strDuplicate(slotInfo.handName);
				g_ModHandFileNames[g_NumModHandFileNames].filenum = tempItem.handfilenum;
				g_NumModHandFileNames++;
			}
		}
	}

	s32 headBodyIndex = (replaceIndex >= 0) ? replaceIndex : (g_NumHeadsAndBodies - 1);

	// Head-slot linking
	if (slotInfo.slotNum >= 0) {
		modHeadSlotClaim(name, slotInfo.slotNum);

		if (g_MpHeads == g_MpHeadsOriginal) {
			struct mphead *new_array = malloc(g_NumMpHeads * sizeof(struct mphead));
			if (new_array) {
				memcpy(new_array, g_MpHeadsOriginal, g_NumMpHeads * sizeof(struct mphead));
				g_MpHeads = new_array;
			}
		}

		if (g_MpHeads != g_MpHeadsOriginal) {
			if (slotInfo.slotNum >= g_NumMpHeads) {
				s32 oldNum = g_NumMpHeads;
				struct mphead *new_array = realloc(g_MpHeads, (slotInfo.slotNum + 1) * sizeof(struct mphead));
				if (new_array) {
					g_MpHeads = new_array;
					g_NumMpHeads = slotInfo.slotNum + 1;
					memset(&g_MpHeads[oldNum], 0, (g_NumMpHeads - oldNum) * sizeof(struct mphead));
				}
			}

			if (slotInfo.slotNum < g_NumMpHeads) {
				g_MpHeads[slotInfo.slotNum].headnum = headBodyIndex;
				g_MpHeads[slotInfo.slotNum].requirefeature = slotInfo.requireFeature;
			}
		}
	} else if (replaceIndex < 0 && slotInfo.bodySlotNum < 0) {
		// New entry with no explicit slot and no body slot: it goes to the
		// index this head name has been allocated, which does not move when
		// the roster does. A head with no name, or one past the end of the
		// reservation table, falls back to appending.
		s32 headSlot = modHeadSlotReserve(name);

		if (g_MpHeads == g_MpHeadsOriginal) {
			struct mphead *new_array = malloc(g_NumMpHeads * sizeof(struct mphead));
			if (new_array) {
				memcpy(new_array, g_MpHeadsOriginal, g_NumMpHeads * sizeof(struct mphead));
				g_MpHeads = new_array;
			}
		}

		if (headSlot < 0) {
			headSlot = g_NumMpHeads;
		}

		if (g_MpHeads != g_MpHeadsOriginal) {
			if (headSlot >= g_NumMpHeads) {
				s32 oldNum = g_NumMpHeads;
				struct mphead *new_array = realloc(g_MpHeads, (headSlot + 1) * sizeof(struct mphead));
				if (new_array) {
					g_MpHeads = new_array;
					g_NumMpHeads = headSlot + 1;
					memset(&g_MpHeads[oldNum], 0, (g_NumMpHeads - oldNum) * sizeof(struct mphead));
				}
			}

			if (headSlot < g_NumMpHeads) {
				g_MpHeads[headSlot].headnum = headBodyIndex;
				g_MpHeads[headSlot].requirefeature = slotInfo.requireFeature;
				sysLogPrintf(LOG_NOTE, "modconfig: head '%s' -> MpHeads[%d]", name, headSlot);
			}
		}
	}

	// Body-slot linking
	if (slotInfo.bodySlotNum >= 0) {
		// bodyslotnum 1 is a flag meaning "auto-assign next available slot"
		s32 bodySlot = slotInfo.bodySlotNum;
		if (bodySlot == 1) {
			bodySlot = modBodySlotReserve(name);

			if (bodySlot < 0) {
				// No name, or the reservation table is full. If a body slot
				// already references this headBodyIndex (e.g. the modconfig has
				// been re-parsed), update that slot in place instead of
				// allocating a duplicate.
				s32 existingSlot = -1;
				for (s32 i = 0; i < g_NumMpBodies; ++i) {
					if (g_MpBodies[i].bodynum == headBodyIndex) {
						existingSlot = i;
						break;
					}
				}
				bodySlot = (existingSlot >= 0) ? existingSlot : g_NumMpBodies;
			}
		} else {
			modBodySlotClaim(name, bodySlot);
		}

		if (g_MpBodies == g_MpBodiesOriginal) {
			struct mpbody *new_array = malloc(g_NumMpBodies * sizeof(struct mpbody));
			if (new_array) {
				memcpy(new_array, g_MpBodiesOriginal, g_NumMpBodies * sizeof(struct mpbody));
				g_MpBodies = new_array;
			}
		}

		if (g_MpBodies != g_MpBodiesOriginal) {
			if (bodySlot >= g_NumMpBodies) {
				s32 oldNum = g_NumMpBodies;
				struct mpbody *new_array = realloc(g_MpBodies, (bodySlot + 1) * sizeof(struct mpbody));
				if (new_array) {
					g_MpBodies = new_array;
					g_NumMpBodies = bodySlot + 1;
					memset(&g_MpBodies[oldNum], 0, (g_NumMpBodies - oldNum) * sizeof(struct mpbody));
				}
			}

			if (bodySlot < g_NumMpBodies) {
				g_MpBodies[bodySlot].bodynum = headBodyIndex;
				g_MpBodies[bodySlot].requirefeature = slotInfo.requireFeature;
				if (slotInfo.bodyName >= 0) {
					g_MpBodies[bodySlot].name = slotInfo.bodyName;
				}
				if (slotInfo.label[0]) {
					modBodyLabelSet(bodySlot, slotInfo.label);
				}
				if (slotInfo.bodyHeadNum >= 0) {
					g_MpBodies[bodySlot].headnum = slotInfo.bodyHeadNum;
				}
				if (slotInfo.bodyHeadName[0]) {
					s32 pairedHead = modLookupHeadnumByName(slotInfo.bodyHeadName);
					if (pairedHead >= 0) {
						g_MpBodies[bodySlot].headnum = pairedHead;
					} else {
						sysLogPrintf(LOG_WARNING, "modconfig: HeadsAndBodies '%s': bodyheadname '%s' is not a registered head, keeping bodyheadnum",
						             name, slotInfo.bodyHeadName);
					}
				}
			}
		}
	}

	return p;
}

/*
 * ChrBio { head "<head name>" name "..." race "..." age "..."
 *          text "..." section "<heading>" "<body>" ... }
 *
 * A character bio supplied by a mod. The head is named, never numbered: it
 * resolves through modLookupHeadByName at query time, so a bio follows its
 * head wherever the roster put it this boot, and naming a vanilla head
 * (head_dark_combat) replaces that character's built-in bio.
 *
 * The description is built the way the CI bio screen expects it: each
 * `section` becomes "|<heading> -\n\n<body>", a `text` is emitted as-is, parts
 * are joined by a blank line and the whole ends in "\n". Values take \n, \t,
 * \\ and \" escapes; a single quoted token is capped at UTIL_MAX_TOKEN, which
 * is why the body comes in parts rather than one string.
 *
 * modLoadAIO runs on every modSwitch, so a block seen again from the same mod
 * replaces its own entry. Two different mods giving one head a bio is a
 * collision: it is logged naming both, and the later one stands.
 */
#define MOD_CHRBIO_MAX 64

struct modchrbio {
	char head[64];
	s32 modnum;
	char *name;
	char *race;
	char *age;
	char *desc;
	struct chrbio bio;
};

static struct modchrbio g_ModChrBios[MOD_CHRBIO_MAX];
static s32 g_NumModChrBios;

static char *modChrBioUnescape(const char *in)
{
	size_t n = strlen(in);
	char *out = malloc(n + 1);
	if (!out) return NULL;
	char *o = out;
	for (const char *c = in; *c; ++c) {
		if (c[0] == '\\' && c[1]) {
			++c;
			switch (*c) {
			case 'n': *o++ = '\n'; break;
			case 't': *o++ = '\t'; break;
			default: *o++ = *c; break; // \\ and \" (the tokenizer already ate \")
			}
		} else {
			*o++ = *c;
		}
	}
	*o = '\0';
	return out;
}

static void modChrBioAppend(char **desc, size_t *len, const char *part)
{
	size_t add = strlen(part);
	size_t sep = *len ? 2 : 0;
	char *grown = realloc(*desc, *len + sep + add + 2);
	if (!grown) return;
	*desc = grown;
	if (sep) {
		memcpy(*desc + *len, "\n\n", 2);
	}
	memcpy(*desc + *len + sep, part, add);
	*len += sep + add;
	(*desc)[*len] = '\0';
}

static void modChrBioFree(struct modchrbio *b)
{
	free(b->name);
	free(b->race);
	free(b->age);
	free(b->desc);
	memset(b, 0, sizeof(*b));
}

/*
 * BodyShape { [operative "<head name>"] [bodies "<body>" "<body>" ...]
 *             <group> <length> <width> <depth> ... }
 *
 * Scales for the named parts of a body (game/bodyshape.h): head torso pelvis
 * upperarms forearms hands thighs shins feet. Length runs along the bone,
 * width across the body, depth front to back; a group not listed stays 1.
 *
 * `bodies` alone reshapes those bodies on everyone who wears them.
 * `operative` alone is her build, on whatever she wears. Both together is her
 * build in those bodies, and stands in for her general one there. A body
 * block and an operative block that both apply multiply. Names are
 * HeadsAndBodies names, vanilla or any mod's, looked up when a chr is drawn
 * rather than here, so the block can sit above the entry it names.
 */
static char *modConfigParseBodyShape(char *p, char *token, s32 modNum)
{
	struct bodyshaperule rule;
	char where[64];

	memset(&rule, 0, sizeof(rule));
	rule.modnum = modNum;
	snprintf(where, sizeof(where), "BodyShape (mod %d)", modNum);

	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	while (true) {
		s32 group;

		p = strParseToken(p, token, NULL);
		if (!p || !token[0]) {
			sysLogPrintf(LOG_ERROR, "modconfig: unterminated %s block", where);
			return NULL;
		}
		if (token[0] == '}' && token[1] == '\0') {
			break;
		}

		if (!strcmp(token, "operative")) {
			p = strParseToken(p, token, NULL);
			strncpy(rule.operative, strUnquote(token), sizeof(rule.operative) - 1);
		} else if (!strcmp(token, "bodies") || !strcmp(token, "body")) {
			// every quoted name that follows; the first token that is not one
			// is handed back to the loop
			while (true) {
				char *prev = p;

				p = strParseToken(p, token, NULL);
				if (!p || token[0] != '"') {
					p = prev;
					break;
				}

				if (rule.numbodies < BODYSHAPE_RULE_BODIES) {
					strncpy(rule.bodies[rule.numbodies], strUnquote(token), BODYSHAPE_NAME_LEN - 1);
					rule.numbodies++;
				} else {
					sysLogPrintf(LOG_WARNING, "modconfig: %s: more than %d bodies, '%s' dropped; use a second block",
							where, BODYSHAPE_RULE_BODIES, strUnquote(token));
				}
			}
		} else if (!strcmp(token, "ratio")) {
			struct bodyshaperatio ratio;
			char spec[96];

			p = strParseToken(p, token, NULL);
			if (!p || !token[0]) {
				sysLogPrintf(LOG_ERROR, "modconfig: unterminated %s block", where);
				return NULL;
			}
			snprintf(spec, sizeof(spec), "%s", strUnquote(token));

			p = strParseToken(p, token, NULL);
			if (!p || !token[0]) {
				sysLogPrintf(LOG_ERROR, "modconfig: unterminated %s block", where);
				return NULL;
			}
			ratio.value = strtof(token, NULL);

			if (!bodyShapeRatioParse(spec, &ratio) || !(ratio.value >= 0.05f && ratio.value <= 20.0f)) {
				sysLogPrintf(LOG_WARNING, "modconfig: %s: ratio '%s' wants <parts>.<len|width|depth>:<parts>.<axis> and a value from 0.05 to 20, ignored",
						where, spec);
			} else if (rule.numratios >= BODYSHAPE_RULE_RATIOS) {
				sysLogPrintf(LOG_WARNING, "modconfig: %s: more than %d ratios, '%s' dropped", where, BODYSHAPE_RULE_RATIOS, spec);
			} else {
				rule.ratios[rule.numratios++] = ratio;
			}
		} else if (!strcmp(token, "height")) {
			p = strParseToken(p, token, NULL);
			if (!p || !token[0]) {
				sysLogPrintf(LOG_ERROR, "modconfig: unterminated %s block", where);
				return NULL;
			}

			// over the cap is held at the cap when it is used, not here: the
			// rows the cap is read from may not be loaded yet
			if (!strcmp(token, "free")) {
				rule.height = 0.0f;
				rule.heightirl = 0.0f;
			} else if (strtof(token, NULL) >= 60.0f) {
				rule.height = strtof(token, NULL);
				rule.heightirl = 0.0f;
			} else {
				sysLogPrintf(LOG_WARNING, "modconfig: %s: height wants 60 or more, or free; ignored", where);
			}
		} else if (!strcmp(token, "heightirl")) {
			f32 cm;

			p = strParseToken(p, token, NULL);
			if (!p || !token[0]) {
				sysLogPrintf(LOG_ERROR, "modconfig: unterminated %s block", where);
				return NULL;
			}

			cm = bodyShapeIrlParse(strUnquote(token));

			if (cm >= 60.0f && cm <= 300.0f) {
				rule.heightirl = cm;
				rule.height = 0.0f;
			} else {
				sysLogPrintf(LOG_WARNING, "modconfig: %s: heightirl wants a real height (173cm, 5ft8, 1.73m), ignored", where);
			}
		} else if ((group = bodyShapeGroupByName(token)) >= 0) {
			f32 v[3] = { 1.0f, 1.0f, 1.0f };
			bool ok = true;

			for (s32 a = 0; a < 3; a++) {
				p = strParseToken(p, token, NULL);
				if (!p || !token[0]) {
					sysLogPrintf(LOG_ERROR, "modconfig: unterminated %s block", where);
					return NULL;
				}
				v[a] = strtof(token, NULL);
				if (!(v[a] >= 0.05f && v[a] <= 4.0f)) {
					ok = false;
				}
			}

			if (ok) {
				rule.g[group][0] = v[0];
				rule.g[group][1] = v[1];
				rule.g[group][2] = v[2];
				rule.setmask |= 1u << group;
			} else {
				sysLogPrintf(LOG_WARNING, "modconfig: %s: %s wants three scales from 0.05 to 4, ignored",
						where, bodyShapeGroupName(group));
			}
		} else {
			p = modConfigSkipUnknownKey(p, where, token);
			if (!p) {
				return NULL;
			}
		}
	}

	if (!rule.operative[0] && rule.numbodies == 0) {
		sysLogPrintf(LOG_WARNING, "modconfig: %s names no operative and no bodies, skipped", where);
		return p;
	}

	if (bodyShapeRuleAdd(&rule) < 0) {
		sysLogPrintf(LOG_WARNING, "modconfig: %s: no room for another body shape (%d), skipped",
				where, BODYSHAPE_MAX_RULES);
	}

	return p;
}

static char *modConfigParseChrBio(char *p, char *token, s32 modNum)
{
	struct modchrbio tmp;
	memset(&tmp, 0, sizeof(tmp));
	tmp.modnum = modNum;
	size_t desclen = 0;

	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	while (true) {
		p = strParseToken(p, token, NULL);
		if (!p || !token[0]) {
			sysLogPrintf(LOG_ERROR, "modconfig: unterminated ChrBio block (mod %d)", modNum);
			modChrBioFree(&tmp);
			return NULL;
		}
		if (token[0] == '}' && token[1] == '\0') {
			break;
		}

		if (!strcmp(token, "head")) {
			p = strParseToken(p, token, NULL);
			strncpy(tmp.head, strUnquote(token), sizeof(tmp.head) - 1);
		} else if (!strcmp(token, "name") || !strcmp(token, "race") || !strcmp(token, "age")) {
			char **dst = token[0] == 'n' ? &tmp.name : token[0] == 'r' ? &tmp.race : &tmp.age;
			p = strParseToken(p, token, NULL);
			free(*dst);
			*dst = modChrBioUnescape(strUnquote(token));
		} else if (!strcmp(token, "text")) {
			p = strParseToken(p, token, NULL);
			char *part = modChrBioUnescape(strUnquote(token));
			if (part) {
				modChrBioAppend(&tmp.desc, &desclen, part);
				free(part);
			}
		} else if (!strcmp(token, "section")) {
			p = strParseToken(p, token, NULL);
			char *heading = modChrBioUnescape(strUnquote(token));
			p = strParseToken(p, token, NULL);
			char *body = modChrBioUnescape(strUnquote(token));
			if (heading && body) {
				size_t n = strlen(heading) + strlen(body) + 8;
				char *part = malloc(n);
				if (part) {
					snprintf(part, n, "|%s -\n\n%s", heading, body);
					modChrBioAppend(&tmp.desc, &desclen, part);
					free(part);
				}
			}
			free(heading);
			free(body);
		} else {
			char where[64];
			snprintf(where, sizeof(where), "ChrBio (mod %d)", modNum);
			p = modConfigSkipUnknownKey(p, where, token);
			if (!p) {
				modChrBioFree(&tmp);
				return NULL;
			}
		}
	}

	if (!tmp.head[0]) {
		sysLogPrintf(LOG_WARNING, "modconfig: ChrBio with no head (mod %d), skipped", modNum);
		modChrBioFree(&tmp);
		return p;
	}

	modChrBioAppend(&tmp.desc, &desclen, "");
	// modChrBioAppend joins with a blank line; the bio ends in a single "\n"
	if (tmp.desc && desclen >= 2) {
		tmp.desc[desclen - 1] = '\0';
	}

	tmp.bio.name = (uintptr_t)(tmp.name ? tmp.name : "");
	tmp.bio.race = (uintptr_t)(tmp.race ? tmp.race : "");
	tmp.bio.age = (uintptr_t)(tmp.age ? tmp.age : "");
	tmp.bio.description = (uintptr_t)(tmp.desc ? tmp.desc : "");
	tmp.bio.flags = CHRBIO_FLAG_LITERAL;

	for (s32 i = 0; i < g_NumModChrBios; ++i) {
		if (!strcmp(g_ModChrBios[i].head, tmp.head)) {
			if (g_ModChrBios[i].modnum != modNum) {
				sysLogPrintf(LOG_WARNING, "modconfig: ChrBio for '%s' given by mod %d and mod %d; mod %d's stands",
						tmp.head, g_ModChrBios[i].modnum, modNum, modNum);
			}
			modChrBioFree(&g_ModChrBios[i]);
			g_ModChrBios[i] = tmp;
			return p;
		}
	}

	if (g_NumModChrBios >= MOD_CHRBIO_MAX) {
		sysLogPrintf(LOG_WARNING, "modconfig: more than %d ChrBio blocks, '%s' dropped", MOD_CHRBIO_MAX, tmp.head);
		modChrBioFree(&tmp);
		return p;
	}

	g_ModChrBios[g_NumModChrBios++] = tmp;
	return p;
}

struct chrbio *modChrBioForMpHead(s32 mpheadnum)
{
	if (mpheadnum < 0) return NULL;
	for (s32 i = 0; i < g_NumModChrBios; ++i) {
		if (modLookupHeadByName(g_ModChrBios[i].head) == mpheadnum) {
			return &g_ModChrBios[i].bio;
		}
	}
	return NULL;
}

/*
 * Items a mod names by their weapon number's name, the WEAPON_ constant
 * without its prefix ("AUTOSURGEON", "CMP150"), or by the number itself.
 */
#define MOD_ITEM(n) { #n, WEAPON_##n }

static const struct {
	const char *name;
	s32 weaponnum;
} g_ModItemNames[] = {
	MOD_ITEM(UNARMED), MOD_ITEM(FALCON2), MOD_ITEM(FALCON2_SILENCER), MOD_ITEM(FALCON2_SCOPE),
	MOD_ITEM(MAGSEC4), MOD_ITEM(MAULER), MOD_ITEM(PHOENIX), MOD_ITEM(DY357MAGNUM),
	MOD_ITEM(DY357LX), MOD_ITEM(CMP150), MOD_ITEM(CYCLONE), MOD_ITEM(CALLISTO),
	MOD_ITEM(RCP120), MOD_ITEM(LAPTOPGUN), MOD_ITEM(DRAGON), MOD_ITEM(K7AVENGER),
	MOD_ITEM(AR34), MOD_ITEM(SUPERDRAGON), MOD_ITEM(SHOTGUN), MOD_ITEM(REAPER),
	MOD_ITEM(SNIPERRIFLE), MOD_ITEM(FARSIGHT), MOD_ITEM(DEVASTATOR), MOD_ITEM(ROCKETLAUNCHER),
	MOD_ITEM(SLAYER), MOD_ITEM(COMBATKNIFE), MOD_ITEM(CROSSBOW), MOD_ITEM(TRANQUILIZER),
	MOD_ITEM(LASER), MOD_ITEM(GRENADE), MOD_ITEM(NBOMB), MOD_ITEM(TIMEDMINE),
	MOD_ITEM(PROXIMITYMINE), MOD_ITEM(REMOTEMINE), MOD_ITEM(COMBATBOOST), MOD_ITEM(PP9I),
	MOD_ITEM(CC13), MOD_ITEM(KL01313), MOD_ITEM(KF7SPECIAL), MOD_ITEM(ZZT),
	MOD_ITEM(DMC), MOD_ITEM(AR53), MOD_ITEM(RCP45), MOD_ITEM(PSYCHOSISGUN),
	MOD_ITEM(NIGHTVISION), MOD_ITEM(EYESPY), MOD_ITEM(XRAYSCANNER), MOD_ITEM(IRSCANNER),
	MOD_ITEM(CLOAKINGDEVICE), MOD_ITEM(HORIZONSCANNER), MOD_ITEM(TESTER), MOD_ITEM(ECMMINE),
	MOD_ITEM(DATAUPLINK), MOD_ITEM(RTRACKER), MOD_ITEM(PRESIDENTSCANNER), MOD_ITEM(DOORDECODER),
	MOD_ITEM(AUTOSURGEON), MOD_ITEM(EXPLOSIVES), MOD_ITEM(SKEDARBOMB), MOD_ITEM(COMMSRIDER),
	MOD_ITEM(TRACERBUG), MOD_ITEM(TARGETAMPLIFIER), MOD_ITEM(DISGUISE40), MOD_ITEM(DISGUISE41),
	MOD_ITEM(FLIGHTPLANS), MOD_ITEM(RESEARCHTAPE), MOD_ITEM(BACKUPDISK), MOD_ITEM(KEYCARD45),
	MOD_ITEM(SUITCASE), MOD_ITEM(BRIEFCASE), MOD_ITEM(SHIELDTECHITEM), MOD_ITEM(NECKLACE),
	MOD_ITEM(HAMMER), MOD_ITEM(SCREWDRIVER), MOD_ITEM(BRIEFCASE2), MOD_ITEM(SUICIDEPILL),
	{ NULL, WEAPON_NONE },
};

#undef MOD_ITEM

static s32 modItemByName(const char *name)
{
	char *end = NULL;
	long num;

	for (s32 i = 0; g_ModItemNames[i].name; ++i) {
		if (!strcasecmp(g_ModItemNames[i].name, name)) {
			return g_ModItemNames[i].weaponnum;
		}
	}

	num = strtol(name, &end, 0);

	if (end && end != name && *end == '\0' && num > WEAPON_NONE && num < WEAPON_MPLOCATION00) {
		return (s32)num;
	}

	return WEAPON_NONE;
}

/*
 * Revive { item "<item>" health <percent> time <seconds>
 *          charges <n> max <n> knockout_cost <n> dead_cost <n>
 *          kills_per_charge <n> objective_charges <n> death_charges <n>
 *          start "<line>" done "<line>" empty "<line>" }
 *
 * Makes <item> a revive item: every team mission player is handed it with
 * the loadout (stage start and each new life; not the anti, not the CI),
 * and held and used at a fallen buddy's body it brings the buddy back up
 * <seconds> later (default 30) with <percent> of full health (default 100).
 * No TeamItem block is needed for it.
 *
 * charges is what each player has at the start of a stage (0 or none: no
 * limit, and the other charge keys do nothing). A new life keeps them. max
 * caps them (0 or none: charges). Bringing up a knocked out buddy costs
 * knockout_cost, a dead one dead_cost (default 1 each). Every player gains
 * a charge each time the team kills kills_per_charge enemies, and gains
 * objective_charges when an objective is completed and death_charges when
 * a buddy or a player goes down (0 or none: never).
 *
 * start and done are the HUD lines at the start and the end, empty the line
 * for a player with too few charges; with none given, nothing is shown.
 * Parsed for every mounted mod by modLoadAIO; the last mod with a Revive
 * block stands.
 */
static s32 g_ModReviveMod = -1;

static char *modConfigParseRevive(char *p, char *token, s32 modNum)
{
	struct fojorevive tmp;
	char where[64];

	snprintf(where, sizeof(where), "Revive (mod %d)", modNum);

	fojoReviveDefaults(&tmp);

	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	while (true) {
		p = strParseToken(p, token, NULL);
		if (!p || !token[0]) {
			sysLogPrintf(LOG_ERROR, "modconfig: unterminated %s block", where);
			return NULL;
		}
		if (token[0] == '}' && token[1] == '\0') {
			break;
		}

		if (!strcmp(token, "item")) {
			p = strParseToken(p, token, NULL);
			tmp.weaponnum = modItemByName(strUnquote(token));
			if (tmp.weaponnum == WEAPON_NONE) {
				sysLogPrintf(LOG_WARNING, "modconfig: %s: no item named '%s'", where, token);
			}
		} else if (!strcmp(token, "health") || !strcmp(token, "time")) {
			char key = token[0];
			s32 value;

			p = strParseToken(p, token, NULL);
			value = strtol(strUnquote(token), NULL, 0);

			if (key == 'h') {
				tmp.healthpct = value < 1 ? 1 : value > 100 ? 100 : value;
			} else {
				tmp.time60 = (value < 0 ? 0 : value > 600 ? 600 : value) * 60;
			}
		} else if (!strcmp(token, "charges") || !strcmp(token, "max")
				|| !strcmp(token, "knockout_cost") || !strcmp(token, "dead_cost")
				|| !strcmp(token, "kills_per_charge") || !strcmp(token, "objective_charges")
				|| !strcmp(token, "death_charges")) {
			s32 *dst = !strcmp(token, "charges") ? &tmp.charges
				: !strcmp(token, "max") ? &tmp.maxcharges
				: !strcmp(token, "knockout_cost") ? &tmp.costko
				: !strcmp(token, "dead_cost") ? &tmp.costdead
				: !strcmp(token, "kills_per_charge") ? &tmp.killspercharge
				: !strcmp(token, "objective_charges") ? &tmp.objcharges
				: &tmp.deathcharges;
			s32 value;

			p = strParseToken(p, token, NULL);
			value = strtol(strUnquote(token), NULL, 0);
			*dst = value < 0 ? 0 : value > 99 ? 99 : value;
		} else if (!strcmp(token, "start") || !strcmp(token, "done") || !strcmp(token, "empty")) {
			char *dst = token[0] == 's' ? tmp.start : token[0] == 'd' ? tmp.done : tmp.empty;
			size_t size = token[0] == 's' ? sizeof(tmp.start)
				: token[0] == 'd' ? sizeof(tmp.done) : sizeof(tmp.empty);

			p = strParseToken(p, token, NULL);
			strncpy(dst, strUnquote(token), size - 1);
			dst[size - 1] = '\0';
		} else {
			p = modConfigSkipUnknownKey(p, where, token);
			if (!p) {
				return NULL;
			}
		}
	}

	if (tmp.weaponnum == WEAPON_NONE) {
		sysLogPrintf(LOG_WARNING, "modconfig: %s names no item, skipped", where);
		return p;
	}

	if (g_ModReviveMod >= 0 && g_ModReviveMod != modNum) {
		sysLogPrintf(LOG_WARNING, "modconfig: Revive given by mod %d and mod %d; mod %d's stands",
				g_ModReviveMod, modNum, modNum);
	}

	g_FojoRevive = tmp;
	g_ModReviveMod = modNum;

	return p;
}

/*
 * ItemName { item "<item>" name "<name>" short "<short name>" }
 *
 * Shows <item> under another name wherever the game names it (the HUD, the
 * inventory, the pickup line). short is the name where the game uses the
 * short one; with none given, name is used there too. Parsed for every
 * mounted mod by modLoadAIO; for one item, the last mod's name stands.
 */
#define MOD_ITEMNAME_MAX 16

struct moditemname {
	s32 weaponnum;
	s32 nameid;
	s32 shortid;
	s32 modnum;
	char name[64];
	char shortname[64];
};

static struct moditemname g_ModItemNamesSet[MOD_ITEMNAME_MAX];
static s32 g_NumModItemNames;

static char *modConfigParseItemName(char *p, char *token, s32 modNum)
{
	struct moditemname tmp;
	char where[64];

	memset(&tmp, 0, sizeof(tmp));
	tmp.modnum = modNum;
	snprintf(where, sizeof(where), "ItemName (mod %d)", modNum);

	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	while (true) {
		p = strParseToken(p, token, NULL);
		if (!p || !token[0]) {
			sysLogPrintf(LOG_ERROR, "modconfig: unterminated %s block", where);
			return NULL;
		}
		if (token[0] == '}' && token[1] == '\0') {
			break;
		}

		if (!strcmp(token, "item")) {
			p = strParseToken(p, token, NULL);
			tmp.weaponnum = modItemByName(strUnquote(token));
			if (tmp.weaponnum == WEAPON_NONE) {
				sysLogPrintf(LOG_WARNING, "modconfig: %s: no item named '%s'", where, token);
			}
		} else if (!strcmp(token, "name") || !strcmp(token, "short")) {
			char *dst = token[0] == 'n' ? tmp.name : tmp.shortname;

			p = strParseToken(p, token, NULL);
			strncpy(dst, strUnquote(token), sizeof(tmp.name) - 1);
		} else {
			p = modConfigSkipUnknownKey(p, where, token);
			if (!p) {
				return NULL;
			}
		}
	}

	if (tmp.weaponnum == WEAPON_NONE || !tmp.name[0]) {
		sysLogPrintf(LOG_WARNING, "modconfig: %s needs an item and a name, skipped", where);
		return p;
	}

	if (!tmp.shortname[0]) {
		strncpy(tmp.shortname, tmp.name, sizeof(tmp.shortname) - 1);
	}

	tmp.nameid = bgunGetNameId(tmp.weaponnum);
	tmp.shortid = bgunGetShortNameId(tmp.weaponnum);

	for (s32 i = 0; i < g_NumModItemNames; ++i) {
		if (g_ModItemNamesSet[i].weaponnum == tmp.weaponnum) {
			if (g_ModItemNamesSet[i].modnum != modNum) {
				sysLogPrintf(LOG_WARNING, "modconfig: ItemName for item %d given by mod %d and mod %d; mod %d's stands",
						tmp.weaponnum, g_ModItemNamesSet[i].modnum, modNum, modNum);
			}
			g_ModItemNamesSet[i] = tmp;
			return p;
		}
	}

	if (g_NumModItemNames >= MOD_ITEMNAME_MAX) {
		sysLogPrintf(LOG_WARNING, "modconfig: more than %d ItemName blocks, item %d dropped",
				MOD_ITEMNAME_MAX, tmp.weaponnum);
		return p;
	}

	g_ModItemNamesSet[g_NumModItemNames++] = tmp;

	return p;
}

/**
 * The name a mod gave the item this text id names, or NULL. langGet asks for
 * every string it hands out, so a game with no ItemName pays one compare.
 * The name and short name ids are matched as the weapon's table has them;
 * where both are one id (the autosurgeon outside PAL), the name wins.
 */
char *modItemNameForText(s32 textid)
{
	for (s32 i = 0; i < g_NumModItemNames; ++i) {
		if (g_ModItemNamesSet[i].nameid == textid) {
			return g_ModItemNamesSet[i].name;
		}
		if (g_ModItemNamesSet[i].shortid == textid) {
			return g_ModItemNamesSet[i].shortname;
		}
	}

	return NULL;
}

/*
 * TeamItem { item "<item>" }
 *
 * Every player in a team mission starts with <item>, and gets it again with
 * each new life if they no longer hold it. Not for the anti, and not in the
 * Carrington Institute. Several blocks give several items. Parsed for every
 * mounted mod by modLoadAIO.
 */
#define MOD_TEAMITEM_MAX 8

static s32 g_ModTeamItems[MOD_TEAMITEM_MAX];
static s32 g_NumModTeamItems;

static char *modConfigParseTeamItem(char *p, char *token, s32 modNum)
{
	s32 weaponnum = WEAPON_NONE;
	char where[64];

	snprintf(where, sizeof(where), "TeamItem (mod %d)", modNum);

	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	while (true) {
		p = strParseToken(p, token, NULL);
		if (!p || !token[0]) {
			sysLogPrintf(LOG_ERROR, "modconfig: unterminated %s block", where);
			return NULL;
		}
		if (token[0] == '}' && token[1] == '\0') {
			break;
		}

		if (!strcmp(token, "item")) {
			p = strParseToken(p, token, NULL);
			weaponnum = modItemByName(strUnquote(token));
			if (weaponnum == WEAPON_NONE) {
				sysLogPrintf(LOG_WARNING, "modconfig: %s: no item named '%s'", where, token);
			}
		} else {
			p = modConfigSkipUnknownKey(p, where, token);
			if (!p) {
				return NULL;
			}
		}
	}

	if (weaponnum == WEAPON_NONE) {
		sysLogPrintf(LOG_WARNING, "modconfig: %s names no item, skipped", where);
		return p;
	}

	for (s32 i = 0; i < g_NumModTeamItems; ++i) {
		if (g_ModTeamItems[i] == weaponnum) {
			return p;
		}
	}

	if (g_NumModTeamItems >= MOD_TEAMITEM_MAX) {
		sysLogPrintf(LOG_WARNING, "modconfig: more than %d TeamItem blocks, item %d dropped",
				MOD_TEAMITEM_MAX, weaponnum);
		return p;
	}

	g_ModTeamItems[g_NumModTeamItems++] = weaponnum;

	return p;
}

s32 modTeamItemCount(void)
{
	return g_NumModTeamItems;
}

s32 modTeamItemAt(s32 index)
{
	return index >= 0 && index < g_NumModTeamItems ? g_ModTeamItems[index] : WEAPON_NONE;
}

/**
 * modLoadAIO reads every mounted mod again on each switch, so what these
 * three keys set is cleared first.
 */
static void modItemKeysClear(void)
{
	fojoReviveDefaults(&g_FojoRevive);
	g_ModReviveMod = -1;
	g_NumModItemNames = 0;
	g_NumModTeamItems = 0;
}

/*
 * Operative { head "<head name>" name "..." shortname "..." colour 0xrrggbbaa
 *             wardrobe "<body prefix>" designation "..."
 *             weapon "<name>" offhand "<name>" rapidfire "<name>" ammo <rounds>
 *             death "<line, %s = shortname>"
 *             flag "<save flag>" flagweapon "<name>" flagoffhand "<name>"
 *             flagrapidfire "<name>" }
 *
 * A Team Missions operative. Joanna and Velvet are built in (vanilla Team
 * Missions plays them) with no colour; a block naming a head already on the
 * roster - built-in or from an earlier mod - updates that entry in place and
 * keeps its position, so a mod can colour Joanna without reordering anyone.
 * Any other block appends. The roster lists an entry only while its head is
 * registered (modLookupHeadByName), so the rom-gated and the absent drop out
 * by themselves. Parsed at boot from every mounted mod beside HeadsAndBodies;
 * modLoadAIO runs again on each modSwitch, so a block seen again replaces its
 * own fields and never appends twice.
 *
 * `flag` names a save flag (gamefileFlagByName: "crashsite_lx" is XBLA's
 * Crash Site LX, "attackship_done" a completed Attack Ship). While the host's save has it set, `flagweapon` and
 * `flagoffhand` arm her in place of `weapon` and `offhand` (each left out
 * keeps the unflagged one), and `flagrapidfire` is a rapidfire gun on top of
 * `rapidfire`. `ammo` still follows `weapon`: the rounds are dealt on every
 * machine from its own save, and the flag is the host's.
 */

struct modoperativedecl {
	struct modoperative op;
	s32 modnum;            // -1 = built in
};

static struct modoperativedecl g_ModOperativeDecls[MOD_OPERATIVES_MAX] = {
	{ { "head_dark_combat", "Joanna Dark", "Joanna", "", "", 0, -1 }, -1 },
	{ { "head_vd",          "Velvet Dark", "Velvet", "", "", 0, -1 }, -1 },
};
static s32 g_NumModOperativeDecls = 2;

static struct modoperative g_ModOperatives[MOD_OPERATIVES_MAX];
static s32 g_NumModOperatives = -1;   // -1: rebuild on next ask

static char *modConfigParseOperative(char *p, char *token, s32 modNum)
{
	struct modoperative op;
	bool has[15] = { false };  // name shortname wardrobe designation colour - weapon offhand rapidfire ammo death flag flagweapon flagoffhand flagrapidfire
	memset(&op, 0, sizeof(op));

	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	while (true) {
		p = strParseToken(p, token, NULL);
		if (!p || !token[0]) {
			sysLogPrintf(LOG_ERROR, "modconfig: unterminated Operative block (mod %d)", modNum);
			return NULL;
		}
		if (token[0] == '}' && token[1] == '\0') {
			break;
		}
#define OP_STR(key, field, idx) \
		if (!strcmp(token, key)) { \
			p = strParseToken(p, token, NULL); \
			strncpy(op.field, strUnquote(token), sizeof(op.field) - 1); \
			if (idx >= 0) has[idx] = true; \
			continue; \
		}
		OP_STR("head", head, -1)
		OP_STR("name", name, 0)
		OP_STR("shortname", shortname, 1)
		OP_STR("wardrobe", wardrobe, 2)
		OP_STR("designation", designation, 3)
		OP_STR("weapon", weapon, 6)
		OP_STR("offhand", offhand, 7)
		OP_STR("rapidfire", rapidfire, 8)
		OP_STR("death", death, 10)
		OP_STR("flag", flag, 11)
		OP_STR("flagweapon", flagweapon, 12)
		OP_STR("flagoffhand", flagoffhand, 13)
		OP_STR("flagrapidfire", flagrapidfire, 14)
#undef OP_STR
		if (!strcmp(token, "colour") || !strcmp(token, "color")) {
			p = strParseToken(p, token, NULL);
			op.colour = (u32)strtoul(strUnquote(token), NULL, 0);
			has[4] = true;
			continue;
		}
		if (!strcmp(token, "ammo")) {
			p = strParseToken(p, token, NULL);
			op.ammo = (s32)strtol(strUnquote(token), NULL, 0);
			has[9] = true;
			continue;
		}
		char where[64];
		snprintf(where, sizeof(where), "Operative (mod %d)", modNum);
		p = modConfigSkipUnknownKey(p, where, token);
		if (!p) {
			return NULL;
		}
	}

	if (!op.head[0]) {
		sysLogPrintf(LOG_WARNING, "modconfig: Operative with no head (mod %d), skipped", modNum);
		return p;
	}

	if (op.flag[0] && gamefileFlagByName(op.flag) < 0) {
		sysLogPrintf(LOG_WARNING, "modconfig: Operative '%s' names no save flag called '%s' (mod %d); her flag* keys never apply",
				op.head, op.flag, modNum);
	}

	for (s32 i = 0; i < g_NumModOperativeDecls; ++i) {
		struct modoperativedecl *d = &g_ModOperativeDecls[i];
		if (strcmp(d->op.head, op.head)) {
			continue;
		}
		if (d->modnum >= 0 && d->modnum != modNum) {
			sysLogPrintf(LOG_WARNING, "modconfig: Operative '%s' declared by mod %d and mod %d; mod %d's fields stand",
					op.head, d->modnum, modNum, modNum);
		}
		if (has[0]) memcpy(d->op.name, op.name, sizeof(op.name));
		if (has[1]) memcpy(d->op.shortname, op.shortname, sizeof(op.shortname));
		if (has[2]) memcpy(d->op.wardrobe, op.wardrobe, sizeof(op.wardrobe));
		if (has[3]) memcpy(d->op.designation, op.designation, sizeof(op.designation));
		if (has[4]) d->op.colour = op.colour;
		if (has[6]) memcpy(d->op.weapon, op.weapon, sizeof(op.weapon));
		if (has[7]) memcpy(d->op.offhand, op.offhand, sizeof(op.offhand));
		if (has[8]) memcpy(d->op.rapidfire, op.rapidfire, sizeof(op.rapidfire));
		if (has[9]) d->op.ammo = op.ammo;
		if (has[10]) memcpy(d->op.death, op.death, sizeof(op.death));
		if (has[11]) memcpy(d->op.flag, op.flag, sizeof(op.flag));
		if (has[12]) memcpy(d->op.flagweapon, op.flagweapon, sizeof(op.flagweapon));
		if (has[13]) memcpy(d->op.flagoffhand, op.flagoffhand, sizeof(op.flagoffhand));
		if (has[14]) memcpy(d->op.flagrapidfire, op.flagrapidfire, sizeof(op.flagrapidfire));
		if (d->modnum >= 0) {
			d->modnum = modNum;   // built-ins stay -1
		}
		g_NumModOperatives = -1;
		return p;
	}

	if (g_NumModOperativeDecls >= MOD_OPERATIVES_MAX) {
		sysLogPrintf(LOG_WARNING, "modconfig: more than %d operatives, '%s' dropped", MOD_OPERATIVES_MAX, op.head);
		return p;
	}

	if (!op.name[0]) {
		strncpy(op.name, op.head, sizeof(op.name) - 1);
	}
	struct modoperativedecl *d = &g_ModOperativeDecls[g_NumModOperativeDecls++];
	d->op = op;
	d->modnum = modNum;
	g_NumModOperatives = -1;
	return p;
}

static void modOperativesInvalidate(void)
{
	g_NumModOperatives = -1;
}

static void modOperativesBuild(void)
{
	g_NumModOperatives = 0;
	for (s32 i = 0; i < g_NumModOperativeDecls; ++i) {
		const struct modoperativedecl *d = &g_ModOperativeDecls[i];
		const s32 mphead = modLookupHeadByName(d->op.head);
		if (mphead < 0) {
			continue;
		}
		struct modoperative *op = &g_ModOperatives[g_NumModOperatives++];
		*op = d->op;
		op->mpheadnum = mphead;
		if (!op->shortname[0]) {
			strncpy(op->shortname, op->name, sizeof(op->shortname) - 1);
		}
	}
}

s32 modOperativeCount(void)
{
	if (g_NumModOperatives < 0) {
		modOperativesBuild();
	}
	return g_NumModOperatives;
}

const struct modoperative *modOperativeAt(s32 index)
{
	if (index < 0 || index >= modOperativeCount()) {
		return NULL;
	}
	return &g_ModOperatives[index];
}

s32 modOperativeIndexForMpHead(s32 mpheadnum)
{
	const s32 n = modOperativeCount();
	for (s32 i = 0; i < n; ++i) {
		if (g_ModOperatives[i].mpheadnum == mpheadnum) {
			return i;
		}
	}
	return -1;
}

u32 modOperativeHash(s32 index)
{
	const struct modoperative *op = modOperativeAt(index);
	return op ? modSlotNameHash(op->head) : 0;
}

s32 modOperativeIndexForHash(u32 hash)
{
	const s32 n = modOperativeCount();
	for (s32 i = 0; hash && i < n; ++i) {
		if (modSlotNameHash(g_ModOperatives[i].head) == hash) {
			return i;
		}
	}
	return -1;
}

static char *modConfigParseMpHeads(char *p, char *token)
{
	struct mphead *new_array;

	if (g_MpHeads == g_MpHeadsOriginal) {
		new_array = malloc((g_NumMpHeads + 1) * sizeof(struct mphead));
		if (!new_array) return NULL;
		memcpy(new_array, g_MpHeadsOriginal, g_NumMpHeads * sizeof(struct mphead));
	} else {
		new_array = realloc(g_MpHeads, (g_NumMpHeads + 1) * sizeof(struct mphead));
		if (!new_array) return NULL;
	}

	g_MpHeads = new_array;
	struct mphead *item = &g_MpHeads[g_NumMpHeads];
	memset(item, 0, sizeof(struct mphead));

	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') return NULL;

	s32 tmp = 0;
	p = strParseToken(p, token, NULL);
	while (p && token[0] && strcmp(token, "}") != 0) {
		if (!strcmp(token, "headnum")) {
			PARSE_INT("MpHeads", "headnum", tmp, 0, 0xFFFF, NULL);
			item->headnum = tmp;
		} else if (!strcmp(token, "requirefeature")) {
			PARSE_INT("MpHeads", "requirefeature", tmp, 0, 255, NULL);
			item->requirefeature = tmp;
		} else {
			p = modConfigSkipUnknownKey(p, "MpHeads", token);
		}
		p = strParseToken(p, token, NULL);
	}

	if (token[0] != '}') return NULL;

	g_NumMpHeads++;
	return p;
}

static char *modConfigParseMpBodies(char *p, char *token)
{
	struct mpbody *new_array;

	if (g_MpBodies == g_MpBodiesOriginal) {
		new_array = malloc((g_NumMpBodies + 1) * sizeof(struct mpbody));
		if (!new_array) return NULL;
		memcpy(new_array, g_MpBodiesOriginal, g_NumMpBodies * sizeof(struct mpbody));
	} else {
		new_array = realloc(g_MpBodies, (g_NumMpBodies + 1) * sizeof(struct mpbody));
		if (!new_array) return NULL;
	}

	g_MpBodies = new_array;
	struct mpbody *item = &g_MpBodies[g_NumMpBodies];
	memset(item, 0, sizeof(struct mpbody));

	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') return NULL;

	s32 tmp = 0;
	p = strParseToken(p, token, NULL);
	while (p && token[0] && strcmp(token, "}") != 0) {
		if (!strcmp(token, "bodynum")) {
			PARSE_INT("MpBodies", "bodynum", tmp, 0, 0xFFFF, NULL);
			item->bodynum = tmp;
		} else if (!strcmp(token, "name")) {
			PARSE_INT("MpBodies", "name", tmp, 0, 0xFFFF, NULL);
			item->name = tmp;
		} else if (!strcmp(token, "headnum")) {
			PARSE_INT("MpBodies", "headnum", tmp, 0, 0xFFFF, NULL);
			item->headnum = tmp;
		} else if (!strcmp(token, "requirefeature")) {
			PARSE_INT("MpBodies", "requirefeature", tmp, 0, 255, NULL);
			item->requirefeature = tmp;
		} else {
			p = modConfigSkipUnknownKey(p, "MpBodies", token);
		}
		p = strParseToken(p, token, NULL);
	}

	if (token[0] != '}') return NULL;

	g_NumMpBodies++;
	return p;
}

struct modStageRegEntry *g_ModStageReg = NULL;
s32 g_NumModStageReg = 0;

void modStageRegReset(void)
{
	for (s32 i = 0; i < g_NumModStageReg; i++) {
		free(g_ModStageReg[i].name);
		free(g_ModStageReg[i].author);
	}
	free(g_ModStageReg);
	g_ModStageReg = NULL;
	g_NumModStageReg = 0;
}

struct modStageRegEntry *modStageRegFind(s32 stagenum)
{
	for (s32 i = 0; i < g_NumModStageReg; i++) {
		if (g_ModStageReg[i].stagenum == stagenum) {
			return &g_ModStageReg[i];
		}
	}

	return NULL;
}

s32 modStageRegCount(s32 kindmask)
{
	s32 count = 0;

	for (s32 i = 0; i < g_NumModStageReg; i++) {
		if (g_ModStageReg[i].kind & kindmask) {
			count++;
		}
	}

	return count;
}

const char *modStageCredit(s32 stagenum, char *buf, size_t bufSize)
{
	const struct modStageRegEntry *e = modStageRegFind(stagenum);
	const char *modname;
	const char *author;
	char dirbuf[16];

	if (!buf || bufSize == 0) {
		return "";
	}

	buf[0] = '\0';

	if (!e) {
		return buf;
	}

	modname = (e->modnum >= 0 && e->modnum < 64 && g_ModNames[e->modnum][0])
			? g_ModNames[e->modnum]
			: modDirName(e->modnum, dirbuf, sizeof(dirbuf));

	author = (e->author && e->author[0]) ? e->author
			: (e->modnum >= 0 && e->modnum < 64 && g_ModAuthors[e->modnum][0]) ? g_ModAuthors[e->modnum]
			: NULL;

	if (author) {
		snprintf(buf, bufSize, "mod: %s author: %s", modname, author);
	} else {
		snprintf(buf, bufSize, "mod: %s", modname);
	}

	return buf;
}

/*
 * Record what a mod said about a stage.
 *
 * Keyed by stagenum and updated in place, because one modconfig is parsed
 * several times per boot: pdmain runs modConfigLoad once per mod dir and again
 * for mod 0, modCacheAllConfigs runs it once more per mod, and modSwitch falls
 * back to it when the cache is cold. Appending would put one arena row in the
 * Combat Simulator list per parse rather than per stage.
 *
 * A stagenum with no g_Stages row cannot be loaded at all - stageGetIndex is
 * what romdata and bg key off - so it is refused here rather than offered in a
 * menu that would fail on selection. modConfigParseStage already bails on that
 * case before reaching this, so the check bites only for a legacy MpArena
 * block, which names a stagenum with no stage block behind it.
 */
struct modStageRegEntry *modStageRegRecord(s32 stagenum, s32 modnum, s32 kind,
		const char *name, s32 langid, s32 requirefeature)
{
	struct modStageRegEntry *e;

	if (stageGetIndex(stagenum) < 0) {
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: no stage table row; not registered", stagenum);
		return NULL;
	}

	e = modStageRegFind(stagenum);

	if (!e) {
		struct modStageRegEntry *grown = realloc(g_ModStageReg,
				(g_NumModStageReg + 1) * sizeof(struct modStageRegEntry));

		if (!grown) {
			sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: out of memory registering stage", stagenum);
			return NULL;
		}

		g_ModStageReg = grown;
		e = &g_ModStageReg[g_NumModStageReg];
		memset(e, 0, sizeof(*e));
		e->stagenum = stagenum;
		g_NumModStageReg++;
	}

	// Last writer wins on the owning mod, matching g_ModStageNums above, which
	// the same block has already overwritten the same way. An author belongs to
	// the mod that wrote it: when ownership moves, the previous mod's credit
	// must not ride along under the new mod's name. A stage block sets the new
	// one straight after this returns.
	if (e->modnum != (s8)modnum) {
		free(e->author);
		e->author = NULL;
	}

	e->modnum = (s8)modnum;
	e->kind |= (u8)(kind & MODSTAGE_KIND_BOTH);

	if (requirefeature > 0) {
		e->requirefeature = (u8)requirefeature;
	}

	if (langid > 0) {
		e->langid = (u16)langid;
	}

	if (name && name[0]) {
		free(e->name);
		e->name = strDuplicate(name);
	}

	return e;
}

/*
 * Gated on PD_DEBUG_MODSTAGE=1 like modStageDumpOwnership, and filtered the
 * same way: grep '^MODSTAGE ' pd.log.
 */
void modStageRegReport(void)
{
	static const char *const kindnames[] = { "none", "solo", "mp", "both" };

	if (!g_DebugModStage) {
		return;
	}

	for (s32 i = 0; i < g_NumModStageReg; i++) {
		const struct modStageRegEntry *e = &g_ModStageReg[i];

		const char *stagename = stageGetName(e->stagenum);

		/* stage= is the identity a modconfig now declares; arena= is the
		 * display string an MP block set, which is a different thing. */
		MODSTAGE("reg stage=0x%02x/%s kind=%s mod=%d feature=%d arena='%s'",
				e->stagenum, stagename ? stagename : "?",
				kindnames[e->kind & MODSTAGE_KIND_BOTH], e->modnum,
				e->requirefeature, e->name ? e->name : "");
	}

	MODSTAGE("reg summary entries=%d solo=%d mp=%d", g_NumModStageReg,
			modStageRegCount(MODSTAGE_KIND_SOLO), modStageRegCount(MODSTAGE_KIND_MP));
}

/*
 * The legacy standalone arena declaration.
 *
 * It now feeds the registry instead of appending straight to g_MpArenas_AIO,
 * so there is one collector rather than two. Nothing in the tree or in
 * PD_AIO_March_2026 spells MpArena in a modconfig.txt - the string survives
 * only inside the prebuilt pd.exe - so keeping every key it ever accepted
 * costs nothing and stops an unseen config hard-failing on an unknown key.
 * Prefer `kind mp` inside the stage block: it cannot drift from the stage
 * declaration the way a repeated stagenum can.
 */
static char *modConfigParseMpArena(char *p, char *token)
{
	s32 stagenum = -1;
	s32 requirefeature = 0;
	s32 langid = 0;
	char name[64];

	name[0] = '\0';

	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') return NULL;

	s32 tmp = 0;
	p = strParseToken(p, token, NULL);
	while (p && token[0] && strcmp(token, "}") != 0) {
		if (!strcmp(token, "stagenum")) {
			PARSE_INT("MpArena", "stagenum", tmp, 0, 0xFFFF, NULL);
			stagenum = tmp;
		} else if (!strcmp(token, "requirefeature")) {
			PARSE_INT("MpArena", "requirefeature", tmp, 0, 255, NULL);
			requirefeature = tmp;
		} else if (!strcmp(token, "name")) {
			PARSE_INT("MpArena", "name", tmp, 0, 0xFFFF, NULL);
			langid = tmp;
		} else if (!strcmp(token, "label") || !strcmp(token, "literalname")) {
			p = strParseToken(p, token, NULL);
			if (!p) return NULL;
			strncpy(name, strUnquote(token), sizeof(name) - 1);
			name[sizeof(name) - 1] = '\0';
		} else {
			p = modConfigSkipUnknownKey(p, "MpArena", token);
		}
		p = strParseToken(p, token, NULL);
	}

	if (token[0] != '}') return NULL;

	if (stagenum < 0) {
		sysLogPrintf(LOG_ERROR, "modconfig: MpArena: block names no stagenum");
		return NULL;
	}

	modStageRegRecord(stagenum, g_ModNum, MODSTAGE_KIND_MP,
			name[0] ? name : NULL, langid, requirefeature);

	return p;
}

struct modStageBinding g_StageBindings[NUM_STAGENUMS];

/*
 * The stage number space is the multiplayer save's 7-bit field and nothing
 * else. Held here rather than in a comment, because the failure mode is
 * silent: savebufferOr has no bounds check and the layout is positional, so a
 * stagenum past the field truncates into whatever is written next.
 */
_Static_assert(NUM_STAGENUMS == (1 << 7),
		"g_MpSetup.stagenum is saved in 7 bits (mplayer.c:4692); the space is 0..127");
_Static_assert(STAGE_CREDITS < NUM_STAGENUMS && STAGE_4MBMENU < NUM_STAGENUMS
		&& STAGE_TITLE < NUM_STAGENUMS,
		"the menu pseudo-stages must stay inside the saved field");

_Static_assert(ARRAYCOUNT(g_StageBindings) == ARRAYCOUNT(g_ModStageNums),
		"the binding record and the stage->mod map must cover the same stage numbers");

static const char *const g_ModStageFieldNames[MODSTAGE_FIELD_COUNT] = {
	"bgfile", "tilesfile", "padsfile", "setupfile", "mpsetupfile",
	"allocation", "music", "weather", "langbank", "env"
};

const char *modStageFieldName(enum modStageField field)
{
	if (field < 0 || field >= MODSTAGE_FIELD_COUNT) {
		return "?";
	}

	return g_ModStageFieldNames[field];
}

void modStageBindingsReset(void)
{
	for (s32 i = 0; i < (s32)ARRAYCOUNT(g_StageBindings); ++i) {
		g_StageBindings[i].claimMask = 0;
		g_StageBindings[i].claimedBy = -1;
		g_StageBindings[i].priority = 0;
		g_StageBindings[i].claimCount = 0;

		for (s32 j = 0; j < MODSTAGE_FIELD_COUNT; ++j) {
			g_StageBindings[i].f[j].fileId = -1;
			g_StageBindings[i].f[j].owner = -1;
			g_StageBindings[i].f[j].rung = MODSTAGE_RUNG_DECLARED;
			g_StageBindings[i].f[j].declared = 0;
		}
	}
}

/**
 * A mod declared this stage.
 *
 * The count is the whole point: two mods declaring one stage both write
 * g_Stages today, in mod-dir order, with nothing said about it. Recording the
 * count makes that visible without changing who wins.
 *
 * Counted per MOD, not per call, because one mod's config is parsed three
 * times before the report runs: mainInit walks every mod dir (pdmain.c:308)
 * and then re-parses mod 0 (pdmain.c:314), and modCacheAllConfigs walks them
 * all again (mod.c:1807). A per-call counter would report all 17 of mod_fojo's
 * stages as contested by mod 0 with itself, which is the opposite of what this
 * record exists to say.
 */
/*
 * The mod directory's basename, for a log line a person has to act on.
 * "$B/mods/mod_fojo" reads as "mod_fojo"; an index with no directory reads as
 * its number, because that is still better than nothing.
 */
const char *modDirName(s32 modnum, char *buf, size_t bufSize)
{
	if (modnum >= 0 && (u32)modnum < g_NumModDirs && modDirs[modnum][0]) {
		const char *slash = strrchr(modDirs[modnum], '/');

		return slash ? slash + 1 : modDirs[modnum];
	}

	snprintf(buf, bufSize, "mod %d", modnum);

	return buf;
}

void modStageBindingClaim(s32 stagenum, s32 modnum)
{
	struct modStageBinding *b;
	u64 bit;

	if (stagenum < 0 || stagenum >= (s32)ARRAYCOUNT(g_StageBindings)) {
		return;
	}

	b = &g_StageBindings[stagenum];
	bit = (modnum >= 0 && modnum < 64) ? ((u64)1 << modnum) : 0;

	if (bit && !(b->claimMask & bit)) {
		b->claimMask |= bit;

		if (b->claimCount < 0xff) {
			++b->claimCount;
		}

		if (b->claimCount > 1) {
			/* Now that a declaration names the stage, this is the only way two
			 * mods can land on one row, so it says which stage by name and which
			 * mods by directory rather than leaving a reader to look up two
			 * integers. It is LOG_WARNING and ungated on purpose: with names,
			 * reaching here means two mods asked for the same thing. */
			char mine[16];
			char theirs[16];
			const char *stagename = stageGetName(stagenum);

			sysLogPrintf(LOG_WARNING,
					"modstage: %s and %s both declare stage %s (0x%02x); %u claims, "
					"and the later one's fields win by parse order",
					modDirName(b->claimedBy, theirs, sizeof(theirs)),
					modDirName(modnum, mine, sizeof(mine)),
					stagename ? stagename : "with no stage table row",
					stagenum, b->claimCount);
		}
	}

	/* Matches what the engine does today: the last mod to parse wins, because
	 * every claim writes straight into the one global g_Stages row. */
	b->claimedBy = (s8)modnum;
}

void modStageBindingRecord(s32 stagenum, s32 modnum, enum modStageField field, s32 fileId)
{
	struct modStageFieldBinding *fb;

	if (stagenum < 0 || stagenum >= (s32)ARRAYCOUNT(g_StageBindings)) {
		return;
	}

	if (field < 0 || field >= MODSTAGE_FIELD_COUNT) {
		return;
	}

	fb = &g_StageBindings[stagenum].f[field];

	if (fb->declared && fb->owner != (s8)modnum) {
		sysLogPrintf(LOG_WARNING,
				"modstage: stage 0x%02x %s: mod %d overwrites mod %d's binding",
				stagenum, modStageFieldName(field), modnum, fb->owner);
	}

	fb->fileId = fileId;
	fb->owner = (s8)modnum;
	fb->rung = MODSTAGE_RUNG_DECLARED;
	fb->declared = 1;
}

/**
 * The record, once every modconfig has been parsed.
 *
 * This is the artefact Phase 0 exists to produce: one line per claimed stage
 * naming the owner of every field, so it can be read against what the game
 * actually loads. A field nobody named prints as `vanilla`, which is what the
 * engine does with it too - g_Stages keeps its ROM value.
 */
void modStageBindingReport(void)
{
	s32 stagenum;
	s32 claimed = 0;
	s32 contested = 0;

	for (stagenum = 0; stagenum < (s32)ARRAYCOUNT(g_StageBindings); ++stagenum) {
		const struct modStageBinding *b = &g_StageBindings[stagenum];
		char line[256];
		s32 len = 0;
		s32 field;

		if (!b->claimCount) {
			continue;
		}

		++claimed;

		if (b->claimCount > 1) {
			++contested;
		}

		for (field = 0; field < MODSTAGE_FIELD_COUNT; ++field) {
			const struct modStageFieldBinding *fb = &b->f[field];
			s32 n;

			if (!fb->declared) {
				continue;
			}

			n = snprintf(line + len, sizeof(line) - (size_t)len, "%s%s=mod%d",
					len ? " " : "", modStageFieldName((enum modStageField)field), fb->owner);

			if (n < 0 || (size_t)n >= sizeof(line) - (size_t)len) {
				break;
			}

			len += n;
		}

		sysLogPrintf(LOG_NOTE, "modstage: 0x%02x claimed by mod %d (%u claim%s): %s",
				stagenum, b->claimedBy, b->claimCount, b->claimCount == 1 ? "" : "s",
				len ? line : "no fields declared");
	}

	sysLogPrintf(LOG_NOTE, "modstage: %d stage%s claimed, %d contested by more than one mod",
			claimed, claimed == 1 ? "" : "s", contested);
}

/*
 * stage STAGE_NAME { ... }, or the older stage NUMBER { ... }.
 *
 * Identity is the name, the way it is for a head or a body. A declaration that
 * names an existing stage REPLACES that row - which is all any shipped stage
 * mod is doing - and two mods then collide only when they name the same stage,
 * which is a real conflict and is reported, instead of colliding on an integer
 * they both happened to pick out of a comment table.
 *
 * A name also settles the ambiguity that made inferring the claim from a mod's
 * files unusable: one bg seg is several vanilla rows (bg_arec.seg is 0x03,
 * 0x3d, 0x4f and 0x53), so inference claims STAGE_EXTRA* duplicates, while a
 * declaration naming STAGE_TEST_MP8 touches exactly the row it names.
 *
 * A name this build has no row for is NOT appended yet, and the block is
 * skipped with that said out loud. That used to be forced: the menu ids sat at
 * 0x5c..0x5e directly above the last level and g_ModStageNums was sized off
 * one of them, so there was nowhere to put a new row. The menus have since
 * moved to the top of the 7-bit save field and the levels have 0x02..0x7b, so
 * appending is now a matter of adding rows.
 *
 * The number keeps working, unchanged and unwarned. Nine modconfigs in the tree
 * declare stages by number, and it is the same resolution with the answer
 * written out by hand - not a legacy path with different semantics.
 */
/*
 * True when the stage block at p (its opening brace next) names, at its top
 * level, a bg, tiles, pads, setup or mpsetup file that is not installed.
 * Reads the block with its own cursor and applies nothing; logs each miss.
 */
static bool modConfigStageFilesMissing(char *p, char *token, s32 stagenum, s32 modnum)
{
	static const char *const keys[] = { "bgfile", "tilesfile", "padsfile", "setupfile", "setupFile", "mpsetupfile", "terrainfile" };
	const char *own = modStageSlotName(stagenum);
	const char *label = own ? own : (stageGetName(stagenum) ? stageGetName(stagenum) : "?");
	bool missing = false;
	s32 depth = 0;

	p = strParseToken(p, token, NULL);
	if (!p || token[0] != '{' || token[1] != '\0') {
		return false; // malformed; the real parse reports it
	}
	depth = 1;

	while (depth > 0) {
		p = strParseToken(p, token, NULL);
		if (!p || !token[0]) {
			break;
		}
		if (!strcmp(token, "{")) {
			depth++;
			continue;
		}
		if (!strcmp(token, "}")) {
			depth--;
			continue;
		}
		if (depth != 1) {
			continue;
		}
		for (s32 k = 0; k < (s32)ARRAYCOUNT(keys); k++) {
			if (strcmp(token, keys[k])) {
				continue;
			}
			char key[16];
			s32 id = -1;
			strncpy(key, token, sizeof(key) - 1);
			key[sizeof(key) - 1] = '\0';
			p = modConfigParseFileValue(p, token, &id, modnum);
			if (!p) {
				return false; // a bad value; the real parse reports it
			}
			if (MOD_FILEID_MOD(id) >= 0 && !romdataFileIsAvailable(id)) {
				const char *fname = romdataFileGetSlotName(MOD_FILEID_MOD(id), MOD_FILEID_RAW(id));
				sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x (%s): %s '%s' (mod %d) is declared but not installed",
						stagenum, label, key, fname ? fname : "?", MOD_FILEID_MOD(id));
				missing = true;
			}
			break;
		}
	}

	if (missing) {
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x (%s): refused - mod %d does not ship every file it names; "
				"none of its block is applied and it is not listed", stagenum, label, modnum);
	}

	return missing;
}

static char *modConfigParseStage(char *p, char *token, s32 modnum)
{
	bool placeholderrow = false; // an own-name allocation or a claimed STAGE_EXTRA row
	// stage NUMBER, or stage NAME / stage "NAME"
	p = strParseToken(p, token, NULL);

	char *spec = token;

	if (spec[0] == '"') {
		spec = strUnquote(spec);
	}

	// A STAGE_* name never starts with a digit and a number never starts with
	// a letter, so the two spellings cannot be confused for each other.
	s32 stagenum = -1;

	if (spec[0] >= '0' && spec[0] <= '9') {
		stagenum = strtol(spec, NULL, 0);
		// Bounded by STAGE_TITLE, not by ARRAYCOUNT(g_ModStageNums). The array
		// is the whole 7-bit space now, and the menu ids live at the top of it,
		// so an ARRAYCOUNT bound would let a modconfig claim the title screen
		// and own every menu model - which the old 0x5d bound also allowed,
		// since it admitted 0x5c exactly.
		if (stagenum <= 0x01 || stagenum >= STAGE_TITLE) {
			sysLogPrintf(LOG_ERROR, "modconfig: invalid stage number: %x", stagenum);
			return NULL;
		}

		// A literal is the modconfig's own choice; record it so the allocator
		// cannot later hand the same row to a name.
		modStageSlotClaim(spec, stagenum);

		// Accepted, discouraged: a number says nothing the row name does not,
		// and a stage that means to be a new level should give its own name
		// and let the allocator place it. Two lines a boot for a block that
		// will be rewritten once, rather than a silent path nobody notices.
		{
			const char *rowname = stageGetName(stagenum);
			const bool extra = rowname && !strncmp(rowname, "STAGE_EXTRA", 11) && rowname[11] >= '0' && rowname[11] <= '9';
			placeholderrow = extra;

			sysLogPrintf(LOG_WARNING, "modconfig: stage %s names a row by number; spell it stage \"%s\"%s",
					spec, rowname ? rowname : "?",
					extra ? " - or, for a new level, give it the mod's own name and let the loader place it" : "");
		}
	} else {
		const s32 named = stageGetIndexByName(spec);

		if (named < 0) {
			// Not a STAGE_* row name, so treat it as the mod's own name for a
			// level and hand it a free STAGE_EXTRA row. The allocation is
			// recorded under that name in [MpStageSlots] in pd.ini, so the same
			// name gets the same row on every later boot even if the roster
			// changes - which is the whole point, and is how head and body
			// slots already behave.
			stagenum = modStageSlotReserve(spec);
			placeholderrow = true;

			if (stagenum < 0) {
				sysLogPrintf(LOG_ERROR,
						"modconfig: '%s' is not a stage table row name and no free "
						"STAGE_EXTRA row is left to give it; skipping the block",
						spec);
			} else {
				sysLogPrintf(LOG_NOTE, "modconfig: '%s' allocated stage 0x%02x (%s)",
						spec, stagenum, stageGetName(stagenum));
			}
		} else if (g_Stages[named].id <= 0x01
				|| g_Stages[named].id >= STAGE_TITLE) {
			// No row is outside that range today - all 87 ids sit in 0x01..0x5b
			// and g_ModStageNums covers 0x00..0x5c - but g_ModStageNums is the
			// smaller table, and growing g_Stages past it must fail here rather
			// than become a write past the end of it.
			sysLogPrintf(LOG_ERROR,
					"modconfig: stage '%s' is 0x%02x, past the end of g_ModStageNums; skipping the block",
					spec, g_Stages[named].id);
		} else {
			stagenum = g_Stages[named].id;
			// Recorded, not allocated - same reason modSlotClaim exists for
			// heads: a name allocated later must not be handed this row.
			modStageSlotClaim(spec, stagenum);

			// A STAGE_EXTRA row is placeholder content; claiming one by name
			// is a new level picking its own row, which the allocator would do
			// for it. Say so; the claim still stands.
			if (!strncasecmp(spec, "STAGE_EXTRA", 11) && spec[11] >= '0' && spec[11] <= '9') {
				sysLogPrintf(LOG_WARNING, "modconfig: stage \"%s\" claims a STAGE_EXTRA row outright; "
						"give the level the mod's own name and let the loader place it", spec);
			}
		}
	}

	/*
	 * A stage whose own files are not installed is refused before any of the
	 * block is applied, not loaded on someone else's bytes. File ids are
	 * mod-local, so a missing file would otherwise resolve to whatever the ROM
	 * keeps at the same raw id - a Submarine pick landing in Area 51, or a
	 * crash on a bg that does not match its pads. So the block's file keys are
	 * read first, without applying anything; if any names a file nobody ships,
	 * the whole block is skipped: no files, env, music, weather, langbank,
	 * allocation or listing, and the stage keeps its owner. A block on a
	 * vanilla row leaves that row wholly vanilla, under its own name.
	 */
	if (stagenum >= 0 && modConfigStageFilesMissing(p, token, stagenum, modnum)) {
		return modConfigSkipBlock(p, token);
	}

	if (stagenum >= 0) {
		const char *stagename = stageGetName(stagenum);

		g_ModStageNums[stagenum] = modnum;
		sysLogPrintf(LOG_NOTE, "modconfig: mapped stage 0x%02x (%s) to mod %d",
				stagenum, stagename ? stagename : "no stage table row", modnum);
		modStageBindingClaim(stagenum, modnum);
	}

	// modConfigSkipBlock eats the opening bracket itself, so the skip arms below
	// have to be handed the file position from before it, the way the
	// HeadsAndBodies skip is. Handing it the position after meant it took the
	// block's first key for the bracket and returned NULL, which is not a skip -
	// it aborts the whole modconfig.
	char *blockStart = p;

	// eat opening bracket
	p = strParseToken(p, token, NULL);
	if (token[0] != '{' || token[1] != '\0') {
		return NULL;
	}

	if (stagenum < 0) {
		// An unresolved name. Said so above; skip the block and keep reading
		// the rest of the modconfig.
		return modConfigSkipBlock(blockStart, token);
	}

	// find the stage table pointers this corresponds to
	struct stagetableentry *stab = NULL;
	const s32 sidx = stageGetIndex(stagenum);
	if (sidx >= 0) {
		stab = &g_Stages[sidx];
	} else {
		sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: unknown stage number", stagenum);
		// Skip this block instead of failing completely
		return modConfigSkipBlock(blockStart, token);
	}
	// parse keyvalues until } is reached
	s32 tmp = 0;
	f32 tmpf = 0;
	char *tmps = NULL;
	// Held in a fixed buffer rather than a strDuplicate because every failure
	// arm below returns straight out of the function; strUnquote points into
	// `token`, which the next strParseToken overwrites.
	s32 kind = MODSTAGE_KIND_NONE;
	bool gaveallocation = false;
	bool gavesetup = false;
	bool gavempsetup = false;
	char arenaname[64];
	arenaname[0] = '\0';
	char author[64];
	author[0] = '\0';

	p = strParseToken(p, token, NULL);
	while (p && token[0] && strcmp(token, "}") != 0) {
		if (!strcmp(token, "bgfile")) {
			// bg FILE_NAME_OR_NUM
			PARSE_STAGE_FILENAME("", "bgfile", tmp);
			SET_STAGE_FILEID(stab->bgfileid, "bgfile", tmp);
			modStageBindingRecord(stagenum, modnum, MODSTAGE_BG, tmp);
		} else if (!strcmp(token, "tilesfile")) {
			// tilesfile FILE_NAME_OR_NUM
			PARSE_STAGE_FILENAME("", "tilesfile", tmp);
			SET_STAGE_FILEID(stab->tilefileid, "tilesfile", tmp);
			modStageBindingRecord(stagenum, modnum, MODSTAGE_TILES, tmp);
		} else if (!strcmp(token, "padsfile")) {
			// padsfile FILE_NAME_OR_NUM
			PARSE_STAGE_FILENAME("", "padsfile", tmp);
			SET_STAGE_FILEID(stab->padsfileid, "padsfile", tmp);
			modStageBindingRecord(stagenum, modnum, MODSTAGE_PADS, tmp);
		} else if (!strcmp(token, "setupfile") || !strcmp(token, "setupFile")) {
			// setupfile FILE_NAME_OR_NUM
			PARSE_STAGE_FILENAME("", "setupfile", tmp);
			SET_STAGE_FILEID(stab->setupfileid, "setupfile", tmp);
			gavesetup = true;
			modStageBindingRecord(stagenum, modnum, MODSTAGE_SETUP, tmp);
		} else if (!strcmp(token, "mpsetupfile")) {
			// mpsetupfile FILE_NAME_OR_NUM
			PARSE_STAGE_FILENAME("", "mpsetupfile", tmp);
			SET_STAGE_FILEID(stab->mpsetupfileid, "mpsetupfile", tmp);
			gavempsetup = true;
			modStageBindingRecord(stagenum, modnum, MODSTAGE_MPSETUP, tmp);
		} else if (!strcmp(token, "terrainfile")) {
			// terrainfile FILE_NAME_OR_NUM
			// The stage is a terrain stage: its rooms, portals and tiles
			// are made from this grid, and its bgfile and tilesfile, if it
			// still names any, are not loaded.
			PARSE_STAGE_FILENAME("", "terrainfile", tmp);
			if (stagenum >= 0 && stagenum < NUM_STAGENUMS) {
				g_ModStageTerrainFileIds[stagenum] = tmp;
			}
			sysLogPrintf(LOG_NOTE, "modconfig: stage 0x%02x: terrainfile id 0x%08x", stagenum, (s32) tmp);
		} else if (!strcmp(token, "combatcounts")) {
			// combatcounts 0|1: see modStageShowsCombatCounts. Absolute, like
			// alarm: a modconfig is parsed more than once.
			PARSE_STAGE_INT("", "combatcounts", tmp, 0, 1);
			if (stagenum >= 0 && stagenum < NUM_STAGENUMS) {
				g_ModStageCombatCounts[stagenum] = tmp;
			}
		} else if (!strcmp(token, "unleashfurniture")) {
			// unleashfurniture 0|1: see modStageFurnitureUnleashed. Absolute,
			// like alarm: a modconfig is parsed more than once.
			PARSE_STAGE_INT("", "unleashfurniture", tmp, 0, 1);
			if (stagenum >= 0 && stagenum < NUM_STAGENUMS) {
				g_ModStageUnleashFurniture[stagenum] = tmp;
			}
		} else if (!strcmp(token, "maxlivechrs")) {
			// maxlivechrs N: see modStageMaxLiveChrs. 0 is no cap. Absolute,
			// like alarm: a modconfig is parsed more than once.
			PARSE_STAGE_INT("", "maxlivechrs", tmp, 0, 4096);
			if (stagenum >= 0 && stagenum < NUM_STAGENUMS) {
				g_ModStageMaxLiveChrs[stagenum] = tmp;
			}
		} else if (!strcmp(token, "alarm")) {
			PARSE_STAGE_INT("", "alarm", tmp, 1, 0xFFFF);
			stab->alarm = tmp;
		} else if (!strcmp(token, "extragunmem")) {
			PARSE_STAGE_INT("", "extragunmem", tmp, 0, 0xFFFF);
			stab->extragunmem = tmp;
		} else if (!strcmp(token, "gfxscale")) {
			// The row's world-to-graphics scale: g_Stages[].unk18. bg.c:1771
			// copies it into every player's scale_bg2gfx at stage load and
			// bgSetScaleBg2Gfx (bg.c:2150) re-derives from it on every zoom
			// step. mtx00016748 turns it into var8005ef10[0] = 65536 * scale,
			// the s15.16 factor mtxF2L applies to the whole world pass - rooms,
			// props and chrs - and playerAllocateMatrices (player.c:6008)
			// scales the camera by the same number, so the level's own
			// proportions do not change. What changes is the world's size
			// against everything drawn at a fixed scale, and how far the fixed
			// graphics-space frustum reaches in world units.
			//
			// Named gfxscale, not scale, because it is a rendering unit and
			// nothing in the simulation moves with it: collision, pads, AI and
			// weapon ranges are all world units. `scale` would read as "make
			// this level bigger", which this does not do - and the struct
			// region already holds two other per-stage floats that could be
			// called a scale (unk14, unk1c).
			//
			// A level is authored for one of these. Four vanilla rows carry
			// 0.5 - CRASHSITE, AIRBASE, VILLA, TEST_MP20 - and the other 83
			// carry 1, so a mod that moves one of those levels onto a free
			// STAGE_EXTRA* row silently inherits 1 and the world draws at
			// twice the graphics extent it was built for. The first-person
			// weapon, which bondgun.c:11710-11846 brackets with
			// mtx00016760/mtx00016784 to force scale 1, then reads half-size
			// against it, and the far plane and fog band reach half as far in
			// world terms because bg.c:6059 and env.c:231-232 divide by this
			// value to convert back. This key lets such a block state the
			// scale its level was authored for instead of taking the row's.
			//
			// Absolute, never accumulated: a modconfig is parsed several times
			// per boot and g_Stages is mutated in place with no vanilla
			// snapshot and no restore, so the write has to be idempotent. Same
			// shape as `alarm` above.
			//
			// Bounds. Those same three divisions are why zero is refused: it
			// is a float divide, so it yields inf/NaN for the far plane and
			// the fog band rather than trapping, and 0 in var8005ef10[0] also
			// collapses every converted matrix to zeros. A negative value
			// mirrors the world and inverts the far-plane test. The ceiling is
			// the fixed point itself - mtxF2L computes
			// (s32)(coord * 65536 * scale), so a coordinate is representable
			// only up to +-32768/scale; 4 leaves +-8192, and higher trades
			// away the headroom the 0.5 rows exist to buy. The floor is 50x
			// below the smallest value any vanilla row carries.
			//
			// A value outside the bounds is refused with a LOG_ERROR and
			// aborts this modconfig, exactly as `alarm` and `kind` do. It
			// never reaches the field.
			PARSE_STAGE_FLOAT("", "gfxscale", tmpf, 0.01f, 4.0f);
			stab->unk18 = tmpf;
		}  else if (!strcmp(token, "allocation")) {
			// allocation "ALLOCSTRING" - any row. Stored per stagenum in
			// pdmain.c and consulted before g_StageAllocations8Mb, which has
			// rows for STAGE_EXTRA1..26 only; a level past those used to be
			// refused here and ran on the terminator's string.
			PARSE_STAGE_STRING("", "allocation", tmps);
			stageSetModAllocation(stagenum, tmps);
			modStageBindingRecord(stagenum, modnum, MODSTAGE_ALLOC, -1);
			gaveallocation = true;
		} else if (!strcmp(token, "langbank")) {
			// langbank NAME - the text bank this level loads, by its LANGBANK_
			// suffix. Without it the level reads the bank of whatever stock
			// geometry its row was parked on.
			PARSE_STAGE_STRING("", "langbank", tmps);
			tmp = langGetBankByName(tmps);
			if (tmp < 0) {
				sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: unknown langbank '%s'", stagenum, tmps);
				return NULL;
			}
			langSetStageBank(stagenum, tmp);
			modStageBindingRecord(stagenum, modnum, MODSTAGE_LANGBANK, -1);
		} else if (!strcmp(token, "env")) {
			// env { KEYVALUES... } - see modConfigParseStageEnv
			p = modConfigParseStageEnv(p, token, stagenum);
			modStageBindingRecord(stagenum, modnum, MODSTAGE_ENV, -1);
			if (!p) {
				sysLogPrintf(LOG_NOTE, "modConfigParseStage: returning NULL (env parse failed for stage 0x%02x)", stagenum);
				return NULL;
			}
		}	else if (!strcmp(token, "music")) {
			// music { KEYVALUES... }
			p = modConfigParseStageMusic(p, token, stagenum);
			modStageBindingRecord(stagenum, modnum, MODSTAGE_MUSIC, -1);
			if (!p) {
				sysLogPrintf(LOG_NOTE, "modConfigParseStage: returning NULL (music parse failed for stage 0x%02x)", stagenum);
				return NULL;
			}
		} else if (!strcmp(token, "weather")) {
			// weather { KEYVALUES... }
			p = modConfigParseStageWeather(p, token, stagenum);
			modStageBindingRecord(stagenum, modnum, MODSTAGE_WEATHER, -1);
			if (!p) {
				sysLogPrintf(LOG_NOTE, "modConfigParseStage: returning NULL (weather parse failed for stage 0x%02x)", stagenum);
				return NULL;
			}
		} else if (!strcmp(token, "kind")) {
			// kind solo|mp|both|none - what the stage IS, not what this block
			// changes about it. Absent means none; see enum modStageKind.
			PARSE_STAGE_STRING("", "kind", tmps);
			if (!strcmp(tmps, "solo")) {
				kind = MODSTAGE_KIND_SOLO;
			} else if (!strcmp(tmps, "mp")) {
				kind = MODSTAGE_KIND_MP;
			} else if (!strcmp(tmps, "both")) {
				kind = MODSTAGE_KIND_BOTH;
			} else if (!strcmp(tmps, "none")) {
				kind = MODSTAGE_KIND_NONE;
		} else {
				sysLogPrintf(LOG_ERROR, "modconfig: stage 0x%02x: invalid kind: %s", stagenum, tmps);
			return NULL;
			}
		} else if (!strcmp(token, "arenaname")) {
			// Named for the field it reaches: struct mparena's customname,
			// which setup.c prefers over the langid at :367, :2831 and :2846,
			// so a mod names an arena with a plain string and ships no lang
			// files. It is not called stagename because nothing on the solo
			// side reads a display string - struct solostage has three langids
			// and no customname at all.
			PARSE_STAGE_STRING("", "arenaname", tmps);
			strncpy(arenaname, tmps, sizeof(arenaname) - 1);
			arenaname[sizeof(arenaname) - 1] = '\0';
		} else if (!strcmp(token, "author")) {
			// Who made this level, when it is not who made the mod: an AIO
			// pack credits each map to its own maker. Falls back to the mod's
			// `modauthor` - see modStageCredit.
			PARSE_STAGE_STRING("", "author", tmps);
			strncpy(author, tmps, sizeof(author) - 1);
			author[sizeof(author) - 1] = '\0';
		} else {
			char where[32];
			snprintf(where, sizeof(where), "stage 0x%02x", stagenum);
			p = modConfigSkipUnknownKey(p, where, token);
		}
		p = strParseToken(p, token, NULL);
	}

	if (token[0] != '}') {
		sysLogPrintf(LOG_ERROR, "modconfig: unterminated stage 0x%02x block", stagenum);
		return NULL;
	}


	// A solo-sized level on a row with no allocation entry and no key of its
	// own would run on the MP default (-ma400); every campaign row carries the
	// solo string, so give it that. MP levels take the table's default.
	if (!gaveallocation && !stageGetModAllocation(stagenum)
			&& (kind == MODSTAGE_KIND_SOLO || kind == MODSTAGE_KIND_BOTH)) {
		bool hasrow = false;
		for (struct stageallocation *row = g_StageAllocations8Mb; row->stagenum; ++row) {
			if (row->stagenum == stagenum) {
				hasrow = true;
				break;
			}
		}
		if (!hasrow) {
			stageSetModAllocation(stagenum, STAGE_ALLOCATION_SOLO_DEFAULT);
		}
	}

	// A kind that lists the stage promises a setup to run it with. On a
	// shipped row the block may lean on the row's own setup (a replacement
	// keeps what it does not override); on a placeholder row there is nothing
	// real underneath, and listing the stage would launch STAGE_EXTRA's
	// parked setup as if it were the level. Downgrade the kind and say so,
	// rather than list what cannot run or abandon the whole modconfig.
	if (placeholderrow) {
		// spec points into the token buffer, long since reused; name the row
		// by what the allocator recorded for it.
		const char *own = modStageSlotName(stagenum);
		const char *label = own ? own : (stageGetName(stagenum) ? stageGetName(stagenum) : "?");
		const s32 declared = kind;

		if ((declared & MODSTAGE_KIND_SOLO) && !gavesetup) {
			sysLogPrintf(LOG_WARNING, "modconfig: stage 0x%02x (%s): kind %s but no setupfile; "
					"not listing it as a mission", stagenum, label, declared == MODSTAGE_KIND_BOTH ? "both" : "solo");
			kind &= ~MODSTAGE_KIND_SOLO;
		}
		if ((declared & MODSTAGE_KIND_MP) && !gavempsetup) {
			sysLogPrintf(LOG_WARNING, "modconfig: stage 0x%02x (%s): kind %s but no mpsetupfile; "
					"not listing it as an arena", stagenum, label, declared == MODSTAGE_KIND_BOTH ? "both" : "mp");
			kind &= ~MODSTAGE_KIND_MP;
		}
	}

	// Recorded only once the block has parsed cleanly, so a malformed block
	// cannot put a half-read stage in a menu. sidx >= 0 was checked above, so
	// everything reaching here has a g_Stages row and can actually load.
	struct modStageRegEntry *reg = modStageRegRecord(stagenum, modnum, kind,
			arenaname[0] ? arenaname : NULL, 0, 0);

	// The block is the whole word on its own credit: a reparse that dropped
	// the key drops the credit, rather than keeping a stale one.
	if (reg) {
		free(reg->author);
		reg->author = author[0] ? strDuplicate(author) : NULL;
	}

	return p;
}

static s32 g_ModsScanned = 0;

/**
 * Report stage ownership as the engine currently sees it.
 *
 * Gated on PD_DEBUG_MODSTAGE=1; every record begins with MODSTAGE so it can be
 * filtered with grep '^MODSTAGE ' pd.log.
 *
 * This is the parity baseline for replacing the single-active-mod switch with
 * per-stage resolution: dump before the change, dump after, diff. It reads
 * state and emits records; it must not alter anything.
 */
void modStageDumpOwnership(const char *when)
{
	s32 stagenum;
	s32 stageindex;
	s32 claimed = 0;

	if (!g_DebugModStage) {
		return;
	}

	for (stagenum = 0; stagenum < (s32)ARRAYCOUNT(g_ModStageNums); stagenum++) {
		const s32 modnum = g_ModStageNums[stagenum];
		struct stagetableentry *entry;

		if (modnum < 0) {
			continue;
		}

		claimed++;
		stageindex = stageGetIndex(stagenum);
		entry = (stageindex >= 0) ? &g_Stages[stageindex] : NULL;

		MODSTAGE("claim when=%s stage=0x%02x mod=%d name='%s'",
				when, stagenum, modnum,
				(modnum >= 0 && modnum < 64) ? g_ModNames[modnum] : "?");

		if (entry) {
			// The five overloadable fields, as they stand in the stage table.
			// u32 since the widening, so print them wide enough to show an
			// owner if one ever gets applied - %04x hid exactly those bits.
			MODSTAGE("fields stage=0x%02x setup=0x%08x mpsetup=0x%08x bg=0x%08x tiles=0x%08x pads=0x%08x",
					stagenum, entry->setupfileid, entry->mpsetupfileid,
					entry->bgfileid, entry->tilefileid, entry->padsfileid);
		}
	}

	MODSTAGE("summary when=%s claimed=%d activemod=%d", when, claimed, g_ModNum);
}

void modScanAllMods(void)
{
	if (g_ModsScanned) return;

	for (s32 i = 0; i < g_NumModDirs; ++i) {
		char path[FS_MAXPATH];
		snprintf(path, sizeof(path), "%s/modconfig.txt", modDirs[i]);

		u32 len = 0;
		char *data = fsFileLoad(path, &len);
		if (!data) continue;

		char token[UTIL_MAX_TOKEN + 1];
		char *p = strParseToken(data, token, NULL);
		while (p && token[0]) {
			if (!strcmp(token, "modname")) {
				p = strParseToken(p, token, NULL);
				if (token[0]) {
					strncpy(g_ModNames[i], strUnquote(token), sizeof(g_ModNames[i]) - 1);
				}
			} else if (!strcmp(token, "modversion")) {
				p = strParseToken(p, token, NULL);
				if (token[0]) {
					strncpy(g_ModVersions[i], strUnquote(token), sizeof(g_ModVersions[i]) - 1);
				}
			} else if (!strcmp(token, "modauthor")) {
				p = strParseToken(p, token, NULL);
				if (token[0]) {
					strncpy(g_ModAuthors[i], strUnquote(token), sizeof(g_ModAuthors[i]) - 1);
				}
			}
			p = strParseToken(p, token, NULL);
		}
		sysMemFree(data);
	}
	g_ModsScanned = 1;
}


s32 modLoadAIO(void)
{
	s32 loaded = 0;
	modScanAllMods();
	bodyShapeRulesClearMods();
	modItemKeysClear();

	for (s32 i = 0; i < g_NumModDirs; ++i) {
		char path[FS_MAXPATH];
		snprintf(path, sizeof(path), "%s/modconfig.txt", modDirs[i]);

		u32 len = 0;
		char *data = fsFileLoad(path, &len);
		if (!data) continue;

		char token[UTIL_MAX_TOKEN + 1];
		char *p = strParseToken(data, token, NULL);

		while (p && token[0]) {
			if (!strcmp(token, "MpArena")) {
				// No longer skipped: it feeds the registry, which is keyed by
				// stagenum, so this second pass over the same file re-records
				// rather than duplicating.
				p = modConfigParseMpArena(p, token);
				if (!p) {
					sysLogPrintf(LOG_ERROR, "modLoadAIO: malformed MpArena block");
					break;
				}
				continue;
			} else if (!strcmp(token, "MpArenaGroup")) {
				// Removed as a key in 0.4.0. Still skipped as a block here
				// because this scan has no unknown-key fallback - it advances
				// one token at a time, so an unskipped block's contents would
				// be read as top-level keys.
				p = modConfigSkipBlock(p, token);
				continue;
			} else if (!strcmp(token, "MpHeads")) {
				p = modConfigParseMpHeads(p, token);
				continue;
			} else if (!strcmp(token, "MpBodies")) {
				p = modConfigParseMpBodies(p, token);
				continue;
			} else if (!strcmp(token, "HeadsAndBodies")) {
				p = modConfigParseHeadsAndBodies(p, token, i);
				continue;
			} else if (!strcmp(token, "Operative")) {
				char *prev = p;
				p = modConfigParseOperative(p, token, i);
				if (!p) {
					sysLogPrintf(LOG_ERROR, "modLoadAIO: malformed Operative block in %s", modDirs[i]);
					p = modConfigSkipBlock(prev, token);
				}
				continue;
			} else if (!strcmp(token, "BodyShape")) {
				char *prev = p;
				p = modConfigParseBodyShape(p, token, i);
				if (!p) {
					sysLogPrintf(LOG_ERROR, "modLoadAIO: malformed BodyShape block in %s", modDirs[i]);
					p = modConfigSkipBlock(prev, token);
				}
				continue;
			} else if (!strcmp(token, "ChrBio")) {
				char *prev = p;
				p = modConfigParseChrBio(p, token, i);
				if (!p) {
					sysLogPrintf(LOG_ERROR, "modLoadAIO: malformed ChrBio block in %s", modDirs[i]);
					p = modConfigSkipBlock(prev, token);
				}
				continue;
			} else if (!strcmp(token, "Revive")) {
				char *prev = p;
				p = modConfigParseRevive(p, token, i);
				if (!p) {
					sysLogPrintf(LOG_ERROR, "modLoadAIO: malformed Revive block in %s", modDirs[i]);
					p = modConfigSkipBlock(prev, token);
				}
				continue;
			} else if (!strcmp(token, "ItemName")) {
				char *prev = p;
				p = modConfigParseItemName(p, token, i);
				if (!p) {
					sysLogPrintf(LOG_ERROR, "modLoadAIO: malformed ItemName block in %s", modDirs[i]);
					p = modConfigSkipBlock(prev, token);
				}
				continue;
			} else if (!strcmp(token, "TeamItem")) {
				char *prev = p;
				p = modConfigParseTeamItem(p, token, i);
				if (!p) {
					sysLogPrintf(LOG_ERROR, "modLoadAIO: malformed TeamItem block in %s", modDirs[i]);
					p = modConfigSkipBlock(prev, token);
				}
				continue;
			} else if (!strcmp(token, "stage")) {
				// Skip stage number, then skip the block
				p = strParseToken(p, token, NULL); // skip stage number
				p = modConfigSkipBlock(p, token);
				continue;
			}
			else if (!strcmp(token, "texture")) {
				p = modConfigSkipBlock(p, token);
				continue;
			}

			p = strParseToken(p, token, NULL);
		}


		sysMemFree(data);
	}

	if (!loaded) {
		sysLogPrintf(LOG_ERROR, "modLoadAIO: failed to find AIO mod in any of %d dirs", g_NumModDirs);
	}

	return loaded;
}

void modInit(void)
{
	if (getenv("PD_DEBUG_MODSTAGE")) {
		g_DebugModStage = true;
	}

	// Before any modconfig is read, so the first HeadsAndBodies block already
	// sees what this pd.ini has allocated.
	modSlotReservationsInit();

	// Reset mod stage mapping
	for (s32 i = 0; i < STAGE_4MBMENU; i++) {
		g_ModStageNums[i] = -1;
	}

	modStageBindingsReset();
}

// Cache all mod configs at boot (parse once, then just copy on modSwitch)
/*
 * Register every EXPLICIT stage claim in every mounted modconfig, before any
 * name is allocated a row.
 *
 * Without this the allocator is roster-order dependent, which is the one thing
 * it exists to remove. Measured, and it is not theoretical: mod_gex_stages is
 * roster index 3 and mod_aio_stages is 4, so gex's named blocks were handed
 * STAGE_EXTRA1, 4, 5, 7, 8, 9, 10 and 13 before aio's own explicit blocks for
 * those exact rows had been read. Eight rows claimed twice and the boot
 * reported `modstage: 8 contested by more than one mod`.
 *
 * This is a token scan, not a parse. It reads each modconfig looking only for
 * `stage <spec>` at brace depth zero and records the row that names; every
 * other key is stepped over. The real parse runs afterwards, unchanged, and by
 * then modSlotTaken knows about every explicitly named row.
 *
 * A numeric spec is recorded under its literal spelling and a named one under
 * its name, which is what modConfigParseStage passes too, so the two agree.
 */
static void modStageSlotsPrescan(void)
{
	static bool done = false;

	if (done) {
		return;
	}

	done = true;
	modSlotReservationsInit();

	for (u32 i = 0; i < g_NumModDirs; i++) {
		char path[FS_MAXPATH];
		u32 dataLen = 0;
		char *data;
		char token[UTIL_MAX_TOKEN + 1] = { 0 };
		char *p;
		s32 depth = 0;

		if (!modDirs[i][0]) {
			continue;
		}

		snprintf(path, sizeof(path), "%s/%s", modDirs[i], MOD_CONFIG_FNAME);
		data = fsFileLoad(path, &dataLen);

		if (!data) {
			continue;
		}

		p = strParseToken(data, token, NULL);

		while (p && token[0]) {
			if (depth == 0 && !strcmp(token, "stage")) {
				char *spec;
				s32 stagenum = -1;

				p = strParseToken(p, token, NULL);

				if (!p || !token[0]) {
					break;
				}

				spec = (token[0] == '"') ? strUnquote(token) : token;

				if (spec[0] >= '0' && spec[0] <= '9') {
					stagenum = strtol(spec, NULL, 0);
				} else {
					const s32 named = stageGetIndexByName(spec);

					if (named >= 0) {
						stagenum = g_Stages[named].id;
					}
				}

				// A name with no row is the allocator's business, not ours.
				if (stagenum > 0x01 && stagenum < STAGE_TITLE) {
					modStageSlotClaim(spec, stagenum);
				}
			} else if (token[0] == '{' && token[1] == '\0') {
				depth++;
			} else if (token[0] == '}' && token[1] == '\0') {
				if (depth > 0) {
					depth--;
				}
			}

			p = strParseToken(p, token, NULL);
		}

		sysMemFree(data);
	}

	sysLogPrintf(LOG_NOTE, "modconfig: prescan recorded %d explicit stage claims",
			g_ModStageSlots.count);
}

void modCacheAllConfigs(void)
{
	if (g_ModConfigsCached) {
		return;
	}

	sysLogPrintf(LOG_NOTE, "modCacheAllConfigs: Caching configs for %d mods", g_NumModDirs);

	// Explicit claims first, or allocation order decides who gets a row.
	modStageSlotsPrescan();

	// First, backup the original vanilla states
	memcpy(g_ModelStatesOriginal, g_ModelStates, sizeof(g_ModelStates));
	memcpy(g_PropExplosionTypesOriginal, g_PropExplosionTypes, NUM_MODELS);
	sysLogPrintf(LOG_NOTE, "modCacheAllConfigs: Backed up vanilla states");

	// For each mod, load its config and cache the results
	for (u32 i = 0; i < g_NumModDirs; i++) {
		// Start with vanilla defaults for this mod
		memcpy(g_ModelStates_PerMod[i], g_ModelStatesOriginal, sizeof(g_ModelStates));
		memcpy(g_ExplosionTypes_PerMod[i], g_PropExplosionTypesOriginal, NUM_MODELS);

		// Temporarily set g_ModNum to this mod for config parsing
		s32 oldModNum = g_ModNum;
		g_ModNum = i;

		// Load the modconfig (which will modify g_ModelStates and g_PropExplosionTypes)
		modConfigLoad(MOD_CONFIG_FNAME);

		// Cache the modified states for this mod
		memcpy(g_ModelStates_PerMod[i], g_ModelStates, sizeof(g_ModelStates));
		memcpy(g_ExplosionTypes_PerMod[i], g_PropExplosionTypes, NUM_MODELS);

		sysLogPrintf(LOG_NOTE, "modCacheAllConfigs: Cached config for mod %d (%s)", i, g_ModNames[i][0] ? g_ModNames[i] : "unnamed");

		// Restore g_ModNum
		g_ModNum = oldModNum;
	}

	g_ModConfigsCached = true;
	sysLogPrintf(LOG_NOTE, "modCacheAllConfigs: All configs cached");

	// Every claim has been seen by now, so the record is complete. Reporting
	// rather than acting on it is the whole of phase 0.
	modStageBindingReport();
}


s32 modConfigLoad(const char *fname)
{
	u32 dataLen = 0;

	const char *activeModDir = (g_ModNum >= 0 && g_ModNum < (s32)g_NumModDirs) ? modDirs[g_ModNum] : "(none)";
	const char *activeModName = (g_ModNum >= 0 && g_ModNum < 64 && g_ModNames[g_ModNum][0]) ? g_ModNames[g_ModNum] : "(unnamed)";

	/*
	 * Build the path from the active mod's directory rather than handing the
	 * bare filename to fsFullPath, which is what modLoadAIO has always done
	 * and is the only route that works.
	 *
	 * fsFullPath's mod-dir probe cannot resolve this - or anything else. It
	 * calls fsModFullPath(pathBuf, relPath) with its OWN static pathBuf, the
	 * probe writes "<modDir>/<relPath>" into that buffer, and then asks
	 * fsFileSize whether it exists. fsFileSize calls fsFullPath again, on the
	 * very buffer fsFullPath is in the middle of filling. Every modDirs[]
	 * entry is stored in "$B/mods/<name>" placeholder form, so that re-entry
	 * takes the '$' branch and does
	 *
	 *     memcpy(pathBuf, baseDir, strlen(baseDir));
	 *     strncpy(pathBuf + len, relPath + 2, ...);   // relPath IS pathBuf
	 *
	 * - the memcpy overwrites the candidate before the strncpy reads the tail
	 * it was supposed to append, so the stat runs against baseDir with a slice
	 * of baseDir glued onto it. It never matches, so the probe reports "not in
	 * any mod dir" for every file, and fsFullPath falls back to
	 * "<baseDir>/modconfig.txt", which does not exist. That is the 13 fsFileLoad
	 * errors a boot log shows, one per modConfigLoad call.
	 *
	 * So this function has never parsed anything. modConfigLoad is the only
	 * caller of modConfigParseStage, and modLoadAIO - the route that does open
	 * these files - deliberately skips stage blocks, which is why heads and
	 * bodies work and no stage has ever been claimed.
	 *
	 * Fixed here rather than in fsModFullPathCheck. The aliasing is real and
	 * the helper is wrong, but it sits on every asset lookup in the game and
	 * has resolved nothing since it was written ("found in modDir" appears
	 * zero times in every log on disk), so repairing it turns on mod-dir
	 * resolution for textures, files/ and sequences/ all at once. That is a
	 * separate change with its own blast radius; it should not ride along with
	 * a stage-parsing fix.
	 *
	 * The filename stays a parameter because every caller passes
	 * MOD_CONFIG_FNAME and the log lines quote it, but the directory is not
	 * the caller's to choose: g_ModNum is what the rest of this function
	 * parses as (`modnum` below), so resolving the path against anything else
	 * would let the file and the mod it is attributed to disagree. All four
	 * callers set g_ModNum immediately before calling for exactly that reason.
	 */
	char path[FS_MAXPATH];
	if (g_ModNum >= 0 && g_ModNum < (s32)g_NumModDirs && modDirs[g_ModNum][0]) {
		snprintf(path, sizeof(path), "%s/%s", modDirs[g_ModNum], fname);
	} else {
		snprintf(path, sizeof(path), "%s", fname);
	}

	char *data = fsFileLoad(path, &dataLen);
	if (!data) {
		sysLogPrintf(LOG_NOTE,
				"modconfig: no config at '%s' (g_ModNum=%d '%s' modDir='%s')",
				path, g_ModNum, activeModName, activeModDir);
		return false;
	}

	sysLogPrintf(LOG_NOTE, "modconfig: loaded '%s' (%u bytes) for mod %d '%s' from '%s'",
			fname, dataLen, g_ModNum, activeModName, path);

	s32 modnum = g_ModNum;

	// Restore original model states before applying mod overrides
	if (!g_MainIsBooting) {
		sysLogPrintf(LOG_NOTE, "modconfig: Restoring original ModelStates and ExplosionTypes before loading mod %d", modnum);
		memcpy(g_ModelStates, g_ModelStatesOriginal, sizeof(g_ModelStates));
		memcpy(g_PropExplosionTypes, g_PropExplosionTypesOriginal, sizeof(g_PropExplosionTypesOriginal));
	}

	s32 success = true;
	modConfigUnknownKeysReset();
	char token[UTIL_MAX_TOKEN + 1] = { 0 };
	char *end = data + dataLen;
	char *p = strParseToken(data, token, NULL);
	while (p && token[0]) {
		if (!strcmp(token, "modname")) {
			p = strParseToken(p, token, NULL);
			if (token[0]) {
				char *name = strUnquote(token);
				if (modnum >= 0 && modnum < 64) {
					strncpy(g_ModNames[modnum], name, sizeof(g_ModNames[modnum]) - 1);
				}
			}
		} else if (!strcmp(token, "modversion")) {
			p = strParseToken(p, token, NULL);
			if (token[0]) {
				char *ver = strUnquote(token);
				if (modnum >= 0 && modnum < 64) {
					strncpy(g_ModVersions[modnum], ver, sizeof(g_ModVersions[modnum]) - 1);
				}
			}
		} else if (!strcmp(token, "modauthor")) {
			p = strParseToken(p, token, NULL);
			if (token[0]) {
				char *who = strUnquote(token);
				if (modnum >= 0 && modnum < 64) {
					strncpy(g_ModAuthors[modnum], who, sizeof(g_ModAuthors[modnum]) - 1);
				}
			}
		} else if (!strcmp(token, "stage")) {
			// stage NUMBER { KEYVALUES... }
			char *prev = p;
			p = modConfigParseStage(p, token, modnum);
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed stage block at offset %d", prev - data);
				sysLogPrintf(LOG_ERROR, "modconfig: stage block skipped: %s", token);
				success = false;
				break;
			}

		} else if (!strcmp(token, "texture")) {
			// process texture surcfacetype and soundsurfacetype

				sysLogPrintf(LOG_ERROR, "modconfig: processing texture block at offset %d", p - data);
				sysLogPrintf(LOG_ERROR, "modconfig: texture block: %s", token);
				char *prev = p;

				p = modConfigParseTexture(p, token, modnum);
				if (!p) {
					sysLogPrintf(LOG_ERROR, "modconfig: malformed texture block at offset %d", prev - data);
					sysLogPrintf(LOG_ERROR, "modconfig: texture block skipped: %s", token);
					success = false;
					break;
				}

		} else if (!strcmp(token, "HeadsAndBodies")) {
			if (!g_MainIsBooting) {
				p = modConfigParseHeadsAndBodies(p, token, modnum);
			} else {
				p = modConfigSkipBlock(p, token);
			}
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed HeadsAndBodies block");
				success = false;
				break;
			}
		} else if (!strcmp(token, "Operative")) {
			// Parsed for every mounted mod by modLoadAIO, not per active mod.
			p = modConfigSkipBlock(p, token);
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed Operative block");
				success = false;
				break;
			}
		} else if (!strcmp(token, "ChrBio")) {
			// Parsed for every mounted mod by modLoadAIO, not per active mod.
			p = modConfigSkipBlock(p, token);
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed ChrBio block");
				success = false;
				break;
			}
		} else if (!strcmp(token, "BodyShape")) {
			// Parsed for every mounted mod by modLoadAIO, not per active mod.
			p = modConfigSkipBlock(p, token);
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed BodyShape block");
				success = false;
				break;
			}
		} else if (!strcmp(token, "Revive") || !strcmp(token, "ItemName") || !strcmp(token, "TeamItem")) {
			// Parsed for every mounted mod by modLoadAIO, not per active mod.
			p = modConfigSkipBlock(p, token);
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed Revive, ItemName or TeamItem block");
				success = false;
				break;
			}
		} else if (!strcmp(token, "MpHeads")) {
			if (!g_MainIsBooting) {
				p = modConfigParseMpHeads(p, token);
			} else {
				p = modConfigSkipBlock(p, token);
			}
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed MpHeads block");
				success = false;
				break;
			}
		} else if (!strcmp(token, "MpBodies")) {
			if (!g_MainIsBooting) {
				p = modConfigParseMpBodies(p, token);
			} else {
				p = modConfigSkipBlock(p, token);
			}
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed MpBodies block");
				success = false;
				break;
			}
		} else if (!strcmp(token, "MpArena")) {
			// Parsed at boot too, unlike the blocks above it. Those edit the
			// mplayer arrays, which are not up yet while g_MainIsBooting;
			// this one only writes the registry, which is plain malloc, and
			// the arena list is not built until pdmain calls mpArenasRebuild
			// after every modconfig has been read.
			p = modConfigParseMpArena(p, token);
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed MpArena block");
				success = false;
				break;
			}
		} else if (!strcmp(token, "ModelStates")) {
			if (!g_MainIsBooting) {
				p = modConfigParseModelStates(p, token, modnum);
			} else {
				p = modConfigSkipBlock(p, token);
			}
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed ModelStates block");
				success = false;
				break;
			}
		} else if (!strcmp(token, "ExplosionTypes")) {
			if (!g_MainIsBooting) {
				p = modConfigParseExplosionTypes(p, token, modnum);
			} else {
				p = modConfigSkipBlock(p, token);
			}
			if (!p) {
				sysLogPrintf(LOG_ERROR, "modconfig: malformed ExplosionTypes block");
				success = false;
				break;
			}
		} else {
			// An unknown key at the top level, which is the same version-skew
			// story as one inside a block and can be a whole section a newer
			// loader writes - so the skip peeks for a brace before deciding.
			// It also catches actual garbage, which the grammar cannot tell
			// apart from a key it has not heard of; the loop advances a token
			// either way, so junk costs a warning rather than the file.
			char where[80];
			snprintf(where, sizeof(where), "%s: offset %d", fname, (s32)(p - data));
			p = modConfigSkipUnknownKey(p, where, token[0] ? token : "end of file");
		}
		p = strParseToken(p, token, NULL);
	}

	// Named again rather than reusing activeModName from the top: a mod's
	// own `modname` key is read by the loop above, so on the first pass the
	// name only exists once the file has been parsed.
	modConfigUnknownKeysReport(fname,
			(modnum >= 0 && modnum < 64 && g_ModNames[modnum][0]) ? g_ModNames[modnum] : activeModName);

	sysMemFree(data);
	return success;
}

// Derive a short texture-name prefix from the mod directory name.
// E.g. "$H/mods/mod_gex_characters" -> "gex". Returns NULL if not derivable.
static const char *modGetTexPrefix(s32 modNum, char *buf, size_t bufSize)
{
	if (modNum < 0 || (u32)modNum >= g_NumModDirs || !modDirs[modNum][0]) {
		return NULL;
	}
	const char *slash = strrchr(modDirs[modNum], '/');
	const char *base = slash ? slash + 1 : modDirs[modNum];
	if (strncmp(base, "mod_", 4) != 0) {
		return NULL;
	}
	base += 4;
	size_t i = 0;
	while (base[i] && base[i] != '_' && i + 1 < bufSize) {
		buf[i] = base[i];
		++i;
	}
	if (i == 0) {
		return NULL;
	}
	buf[i] = '\0';
	return buf;
}

static s32 modTextureResolveTry(s32 modNum, const char *candidate,
		struct modTextureResolveInfo *info)
{
	const s32 fileNum = romdataFileGetNumForNameInMod(candidate, modNum);
	if (info && info->attemptCount < MOD_TEXTURE_RESOLVE_MAX_ATTEMPTS) {
		struct modTextureResolveAttempt *attempt = &info->attempts[info->attemptCount++];
		snprintf(attempt->name, sizeof(attempt->name), "%s", candidate);
		attempt->fileNum = fileNum;
	}
	return fileNum;
}

s32 modTextureResolveFileDetailed(s32 modNum, s32 modelFileNum, u16 textureId,
		struct modTextureResolveInfo *info)
{
	char candidate[128];
	char prefixBuf[32];
	const char *prefix;
	u16 localId = textureId;
	s32 fileNum = 0;

	if (info) {
		memset(info, 0, sizeof(*info));
		info->modNum = modNum;
		info->modelFileNum = modelFileNum;
		info->requestedId = textureId;
		info->reverseLocalId = 0xffff;
		info->resolvedLocalId = textureId;
		info->matchedAttempt = -1;
	}
	if (modNum < 0 || (u32)modNum >= g_NumModDirs) return 0;

	// A texture id is the model's own number, in its mod's namespace:
	// '<model>/<id>.bin' first, then '<id>.bin', then the folder-prefix
	// spelling some packs use. There is no slot to translate back from.

	if (modelFileNum > 0) {
		const char *modelName = romdataFileGetSlotName(modNum, modelFileNum);
		if (modelName) {
			const char *nameStart = strstr(modelName, "::");
			nameStart = nameStart ? nameStart + 2 : modelName;
			if (strncmp(nameStart, "files/", 6) == 0) nameStart += 6;
			snprintf(candidate, sizeof(candidate), "%s/%04x.bin", nameStart, localId);
			fileNum = modTextureResolveTry(modNum, candidate, info);
		}
	}

	prefix = modGetTexPrefix(modNum, prefixBuf, sizeof(prefixBuf));
	if (fileNum <= 0) {
		localId = textureId;
		snprintf(candidate, sizeof(candidate), "%04x.bin", textureId);
		fileNum = modTextureResolveTry(modNum, candidate, info);
	}
	if (fileNum <= 0 && prefix) {
		snprintf(candidate, sizeof(candidate), "%s_%04x.bin", prefix, textureId);
		fileNum = modTextureResolveTry(modNum, candidate, info);
	}

	if (fileNum > 0) {
		if (info) {
			info->resolvedLocalId = localId;
			info->fileNum = fileNum;
			info->matchedAttempt = info->attemptCount - 1;
		}
	}
	return fileNum;
}

s32 modTextureResolveFile(s32 modNum, s32 modelFileNum, u16 textureId,
		u16 *resolvedLocalId, char *resolvedName, u32 resolvedNameSize)
{
	struct modTextureResolveInfo info;
	const s32 fileNum = modTextureResolveFileDetailed(modNum, modelFileNum, textureId, &info);
	if (resolvedLocalId) *resolvedLocalId = info.resolvedLocalId;
	if (resolvedName && resolvedNameSize > 0) {
		resolvedName[0] = '\0';
		if (info.matchedAttempt >= 0) {
			snprintf(resolvedName, resolvedNameSize, "%s", info.attempts[info.matchedAttempt].name);
		}
	}
	return fileNum;
}

s32 modTextureLoad(u16 num, void *dst, u32 dstSize)
{
	// the blind server never draws, so a mod's external textures are pure
	// waste there, and (kai's finding) a heavy set can exhaust a texture pool
	// during stage load before the server ever binds its port. -1 is the "no
	// mod texture" answer; the caller falls back to the ROM texture.
	if (g_NetDedicatedMode == 1) {
		return -1;
	}

	// Only attempt mod texture loading when we have an explicit model-level mod context
	// (g_TexModNum is set by modeldef during a mod-owned model's load/process). Without
	// this gate, vanilla model loads would probe mod filetables and accidentally pick up
	// mod overrides for unrelated texture IDs.
	if (g_TexModNum < 0) {
		// Before the owner tag this was unreachable for a vanilla model load:
		// MOD_FILEID_MOD of a plain id was 0, so vanilla arrived here claiming
		// to be mod 0 and pulled mod 0's overrides. Anything that was relying
		// on that now stops getting them, with nothing to see. Count the skips
		// and name the first few distinct texture numbers they happen to, so a
		// diagnostic boot can say how much content was leaning on the merge.
		{
			static u32 skips = 0;
			static u32 named = 0;
			static u8 seen[512]; // one bit per texture number below 4096
			skips++;
			if (num < 4096) {
				const u32 byte = num >> 3;
				const u8 bit = (u8)(1u << (num & 7));
				if ((seen[byte] & bit) == 0) {
					seen[byte] |= bit;
					if (named < 32) {
						named++;
						sysLogPrintf(LOG_NOTE,
								"modTextureLoad: no mod context, not probing mod filetables for "
								"tex 0x%04x (skip %u, distinct %u)", num, skips, named);
					}
				}
			}
		}
		TEXTRACE(TEXTRACE_MODTEX, num, -1, g_TexCurrentModelFileNum, 0, TEXTRACE_LANE_NOMODCTX);
		return 0;
	}

	s32 modNum = g_TexModNum;
	u16 lookup = num;
	const char *modelNameForLog = NULL;

	// If we know which model is loading (set by modeldef), try a per-model
	// dir first: `<ModelName>/<local-texid>.bin`. This mirrors how PNG
	// overrides live under `ext_tex/<ModelName>/<texid>.png` and prevents
	// two models in the same mod that reference the same source texid from
	// pulling each other's bytes.
	char name[128] = { 0 };
	if (g_TexCurrentModelFileNum > 0) {
		const char *modelName = romdataFileGetSlotName(modNum, g_TexCurrentModelFileNum);
		if (modelName) {
			// Strip any leading "mod:...::" prefix produced by merge-filetables.
			const char *nameStart = strstr(modelName, "::");
			nameStart = nameStart ? nameStart + 2 : modelName;
			// Also strip a leading files/ directory if present.
			if (strncmp(nameStart, "files/", 6) == 0) nameStart += 6;
			modelNameForLog = nameStart;
		}
	}
	s32 fileNum = modTextureResolveFile(modNum, g_TexCurrentModelFileNum, num,
		&lookup, name, sizeof(name));

	if (fileNum > 0) {
		DEBUG_MODELS("modTextureLoad: checking texture %04x (file %d) in mod %d", num, fileNum, modNum);
		u32 size = 0;
		s32 encodedFileNum = MOD_FILEID_MAKE(modNum, fileNum);
		u8 *data = romdataFileLoad(encodedFileNum, &size);


		if (data) {
			// If the data is pointing to the ROM, we can let the game's default DMA handler
			// take care of it (return 0). This avoids unnecessary memcpy and keeps vanilla behavior.
			if (data >= g_RomFile && data < g_RomFile + g_RomFileSize) {
				TEXTRACE(TEXTRACE_MODTEX, num, modNum, g_TexCurrentModelFileNum, fileNum, TEXTRACE_LANE_BASEROM);
				return 0;
	}

			// It's external (or alt-rom) data
			if (size <= dstSize) {
				memcpy(dst, data, size);
				romdataFileFree(encodedFileNum);
				TEXTRACE(TEXTRACE_MODTEX, num, modNum, g_TexCurrentModelFileNum, fileNum, TEXTRACE_LANE_BYTES);
				return size;
			} else {
				sysLogPrintf(LOG_ERROR, "mod: texture %04x (file %d) too large for buffer (%d > %d)", num, fileNum, size, dstSize);
				romdataFileFree(encodedFileNum);
				TEXTRACE(TEXTRACE_MODTEX, num, modNum, g_TexCurrentModelFileNum, fileNum, TEXTRACE_LANE_TOOLARGE);
				return 0;
			}
		} else {
			TEXTRACE(TEXTRACE_MODTEX, num, modNum, g_TexCurrentModelFileNum, fileNum, TEXTRACE_LANE_LOADNULL);
			return 0;
		}
	}

	// Fallback to a loose file on disk under the active mod's textures dir.
	// Scoped to g_TexModNum so we don't pull from unrelated mods.
	if ((u32)modNum < g_NumModDirs && modDirs[modNum][0]) {
	char path[FS_MAXPATH + 1];
		snprintf(path, sizeof(path), "%s/" MOD_TEXTURES_DIR "/%04x.bin", modDirs[modNum], num);
	const s32 ret = fsFileLoadTo(path, dst, dstSize);
	if (ret > 0) {
			sysLogPrintf(LOG_NOTE, "mod: loaded external texture %04x from mod %d", num, modNum);
			TEXTRACE(TEXTRACE_MODTEX, num, modNum, g_TexCurrentModelFileNum, fileNum, TEXTRACE_LANE_LOOSE);
			return ret;
		}
	}

	TEXTRACE(TEXTRACE_MODTEX, num, modNum, g_TexCurrentModelFileNum, fileNum, fileNum > 0 ? TEXTRACE_LANE_MISS : TEXTRACE_LANE_NOFILE);
	return 0;
}void *modSequenceLoad(u16 num, u32 *outSize)
{
	static s32 dirExists = -1;
	if (dirExists < 0) {
		dirExists = (fsFileSize(MOD_SEQUENCES_DIR) >= 0);
	}

	if (!dirExists) {
		return NULL;
	}

	char path[FS_MAXPATH + 1];
	snprintf(path, sizeof(path), MOD_SEQUENCES_DIR "/%04x.bin", num);
	if (fsFileSize(path) > 0) {
		void *ret = fsFileLoad(path, outSize);
		if (ret) {
			sysLogPrintf(LOG_NOTE, "mod: loaded external sequence %04x", num);
			return ret;
		}
	}

	return NULL;
}

void *modAnimationLoadData(u16 num)
{
	char path[FS_MAXPATH + 1];
	// load the animation data
	snprintf(path, sizeof(path), MOD_ANIMATIONS_DIR "/%04x.bin", num);
	void *data = fsFileLoad(path, NULL);
	if (!data) {
		sysFatalError("External animation %04x has no data file.\nEnsure that it is placed at %s or delete the descriptor.", num, path);
	}
	return data;
}

s32 modAnimationLoadDescriptor(u16 num, struct animtableentry *anim)
{
	static s32 dirExists = -1;
	if (dirExists < 0) {
		dirExists = (fsFileSize(MOD_ANIMATIONS_DIR) >= 0);
	}

	if (!dirExists) {
		return false;
	}

	char path[FS_MAXPATH + 1];

	// load the descriptor, if any
	snprintf(path, sizeof(path), MOD_ANIMATIONS_DIR "/%04x.txt", num);
	if (fsFileSize(path) <= 0) {
		return false;
	}

	char *desc = fsFileLoad(path, NULL);
	if (!desc) {
		return false;
	}

	// parse the descriptor
	char token[UTIL_MAX_TOKEN + 1] = { 0 };
	char *p = strParseToken(desc, token, NULL);
	s32 tmp = 0;
	while (p && token[0]) {
		if (!strcmp(token, "numframes")) {
			PARSE_INT(path, "numframes", tmp, 0, 0xFFFF, false);
			anim->numframes = tmp;
		} else if (!strcmp(token, "bytesperframe")) {
			PARSE_INT(path, "bytesperframe", tmp, 0, 0xFFFF, false);
			anim->bytesperframe = tmp;
		} else if (!strcmp(token, "headerlen")) {
			PARSE_INT(path, "headerlen", tmp, 0, 0xFFFF, false);
			anim->headerlen = tmp;
		} else if (!strcmp(token, "framelen")) {
			PARSE_INT(path, "framelen", tmp, 0, 0xFF, false);
			anim->framelen = tmp;
		} else if (!strcmp(token, "flags")) {
			PARSE_INT(path, "flags", tmp, 0, 0xFF, false);
			anim->flags = tmp;
		} else {
			sysLogPrintf(LOG_ERROR, "mod: %s: invalid key: %s", path, token);
			return false;
		}
		p = strParseToken(p, token, NULL);
	}

	sysMemFree(desc);

	sysLogPrintf(LOG_NOTE, "mod: loaded external animation %04x", num);

	return true;
}

// mplayer
void modUnloadTextureSurfaceType(void) {
	for (s32 i = 0; i < NUM_TEXTURES; i++) {
		g_Textures[i].surfacetype = g_VanillaTextures[i].surfacetype;
		g_Textures[i].soundsurfacetype = g_VanillaTextures[i].soundsurfacetype;
	}
}


s32 modNumFromStage(s32 stagenum) {
	s32 modnum = -1;
	// this needs to be initialized at boot
	// by attempting to load all mods
	// and discovering which stages are used
	if (stagenum >= 0 && stagenum < ARRAYCOUNT(g_ModStageNums)) {
		if (g_ModStageNums[stagenum] > -1) {
			modnum = g_ModStageNums[stagenum];
		}
	}

	sysLogPrintf(LOG_NOTE, "modNumFromStage: stage 0x%02x -> mod %d", stagenum, modnum);
	return modnum;
}


void modSwitch(s32 modnum, s32 stagenum) {
	sysLogPrintf(LOG_NOTE, "modSwitch(mod=%d, stage=0x%02x) called. Current g_ModNum=%d", modnum, stagenum, g_ModNum);

	// Fix for race condition where menu logic resets mod during stage transition
	if (stagenum == -1 && g_MainChangeToStageNum >= 0) {
		s32 pendingMod = modNumFromStage(g_MainChangeToStageNum);
		if (pendingMod > -1) {
			modnum = pendingMod;
			stagenum = g_MainChangeToStageNum;
			sysLogPrintf(LOG_NOTE, "modSwitch: overriding mod switch to %d for pending stage 0x%02x", modnum, stagenum);
		}
	}

	// this essentially reloads you back to the boot mod
	modUnloadTextureSurfaceType();
	// NOTE: Do NOT reset multiplayer arrays (heads/bodies) on modSwitch!
	// These are now global/exported across all mods and should only be reset at game startup.

	// Initialize backup of original model states on first run
	static bool modelStatesBackedUp = false;
	if (!modelStatesBackedUp) {
		DEBUG_MODELS("modSwitch: Creating backup of original ModelStates and ExplosionTypes");
		memcpy(g_ModelStatesOriginal, g_ModelStates, sizeof(g_ModelStates));
		memcpy(g_PropExplosionTypesOriginal, g_PropExplosionTypes, NUM_MODELS);
		modelStatesBackedUp = true;
		DEBUG_MODELS("modSwitch: Backup complete - sample model 0x0001 scale: 0x%04x, explosion type: %d",
			g_ModelStatesOriginal[0x0001].scale, g_PropExplosionTypesOriginal[0x0001]);
	}

	if (modNumFromStage(stagenum) > -1 && modnum < 0) {
		g_ModNum = modNumFromStage(stagenum);
		sysLogPrintf(LOG_NOTE, "modSwitch: switching to mod %d for stage 0x%02x", g_ModNum, stagenum);
	} else {
		if (modnum >= 0) {
			sysLogPrintf(LOG_NOTE, "modSwitch: manual switch to mod %d (stage 0x%02x)", modnum, stagenum);
		}
		g_ModNum = modnum;
	}

	// Safety check: if g_ModNum is invalid (e.g. -1), keep current mod or default to 0
	if (g_ModNum < 0) {
		// If we already have a valid mod loaded, keep it (don't switch away when loading menu stages)
		static s32 lastValidMod = 0;
		if (lastValidMod > 0) {
			sysLogPrintf(LOG_NOTE, "modSwitch: keeping current mod %d for stage 0x%02x (no mod assignment)", lastValidMod, stagenum);
			g_ModNum = lastValidMod;
		} else {
			sysLogPrintf(LOG_NOTE, "modSwitch: defaulting to mod 0 (boot) for stage 0x%02x", stagenum);
			g_ModNum = 0;
		}
	}

	// Track the last valid mod we switched to (for persistence)
	static s32 lastValidMod = 0;
	if (g_ModNum >= 0) {
		lastValidMod = g_ModNum;
	}

	romdataResetMod(g_ModNum);

	sysLogPrintf(LOG_NOTE, "g_ModNum: %d", g_ModNum);
	modStageDumpOwnership("switch");

	// Use cached config data instead of re-parsing (fast, atomic, no overwrites)
	if (g_ModConfigsCached && g_ModNum >= 0 && g_ModNum < (s32)g_NumModDirs) {
		sysLogPrintf(LOG_NOTE, "modSwitch: Loading cached config for mod %d", g_ModNum);
		memcpy(g_ModelStates, g_ModelStates_PerMod[g_ModNum], sizeof(g_ModelStates));
		memcpy(g_PropExplosionTypes, g_ExplosionTypes_PerMod[g_ModNum], NUM_MODELS);
	} else if (g_ModConfigsCached) {
		// No mod mounted at this index, so its cache row was never filled
		// (all zeros: every model's file id becomes 0). Run vanilla instead.
		sysLogPrintf(LOG_NOTE, "modSwitch: no mod %d mounted, using vanilla model states", g_ModNum);
		memcpy(g_ModelStates, g_ModelStatesOriginal, sizeof(g_ModelStates));
		memcpy(g_PropExplosionTypes, g_PropExplosionTypesOriginal, NUM_MODELS);
		DEBUG_MODELS("modSwitch: Applied cached config (model 0x0020 scale: 0x%04x)", g_ModelStates[0x0020].scale);
	} else {
		// Fallback: parse config on-the-fly (only during boot before cache is ready)
		modConfigLoad(MOD_CONFIG_FNAME);
	}

	// Only enable AIO arena mode if AIO is present AND we are in the boot mod (menus)
	// or if the current mod IS the AIO mod.

  bodiesInit();          // recount guard-head arrays now mods are loaded
  fojoPatchGuardHeads(); // splice FoJo Calico/Poplin into female guard pool
  fojoInitChrBioCharacters(); // resolve FoJo bio chr ids to runtime mpheadnums
	// Load AIO assets (heads, bodies, character models)
	modLoadAIO();

	// The fallback modConfigLoad above can register stages that were not in
	// the registry at boot, so the list is rebuilt rather than assumed. With
	// no mod-declared arena this repoints nothing - see mpArenasRebuild.
	mpArenasRebuild();
	modStageRegReport();
}
