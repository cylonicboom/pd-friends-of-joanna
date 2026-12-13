// fojOS for the modloader: Assets, Textures, Skin Match, Head Fit, Monsterfy, Import.
// Registered through fojos.h; the shell is imgui_overlay.cpp.

#include "fojos_internal.h"
#include "game/headfit.h"

// The head fit latch and the family scales, defined in src/game/body.c.
// Declared by hand like the rest: game/body.h is not extern "C" wrapped.
extern "C" s32 g_HeadFitDebugHeadnum;
extern "C" s32 g_HeadFitDebugBodynum;
extern "C" s32 g_HeadFitDebugOffset;
extern "C" f32 g_HeadFitDebugScale;
extern "C" f32 g_HeadFitScaleGeOnPd;
extern "C" f32 g_HeadFitScalePdOnGe;

static bool g_ImGuiOverlayShowAssets = false;
static bool g_ImGuiOverlayShowTextures = false;
static bool g_ImGuiOverlayShowSkinMatch = false;
// The chr the skin match panel edits. Separate from g_ImGuiOverlayFocusChr,
// which is a one-shot scroll target the Characters list clears as soon as it
// has scrolled to it - a panel reading it saw NULL on the very next frame.
static struct chrdata *g_ImGuiOverlaySkinChr = NULL;
static bool g_ImGuiOverlayShowImport = false;
static bool g_ImGuiOverlayShowHeadFit = false;
static bool g_ImGuiOverlayShowMonsterfy = false;
static s32 g_ImGuiMonsterfySource = 0;      // 0 Head Fit's chr (or you), 1 typed body
static s32 g_ImGuiMonsterfyTypedBody = 0;
// Head Fit's own chr, for the same reason Skin Match has one. Session state.
static struct chrdata *g_ImGuiHeadFitChr = NULL;
static s32 g_ImGuiHeadFitChrnum = -1;
static s32 g_ImGuiHeadFitSource = 0;       // 0 menu model, 1 chr, 2 typed numbers
static s32 g_ImGuiHeadFitTypedHead = 1;
static s32 g_ImGuiHeadFitTypedBody = 0;
static s32 g_ImGuiHeadFitSide = HEADFITSIDE_HEAD;
static char g_ImGuiHeadFitStatus[96] = "";
// entry index -> what Apply wrote there: 1 rimy, 2 scale, 4 collary
static std::map<s32, s32> g_ImGuiHeadFitTouched;
// the family scales as the engine came up with them, for the reset buttons
static f32 g_ImGuiHeadFitSeedGeOnPd = 1.0f;
static f32 g_ImGuiHeadFitSeedPdOnGe = 1.0f;
static s32 g_ImGuiOverlaySlotMod = -1;
static s32 g_ImGuiOverlayTextureModelMod = -1;
static s32 g_ImGuiOverlayTextureModelFileNum = -1;
static GLuint g_ImGuiOverlayTexturePreview = 0;
static const u8 *g_ImGuiOverlayTexturePreviewPixels = NULL;
static std::vector<u8> g_ImGuiOverlayTexturePreviewPixelStorage;
static s32 g_ImGuiOverlayTexturePreviewModelFileNum = -1;
static s32 g_ImGuiOverlayTexturePreviewTexId = -1;
static u32 g_ImGuiOverlayTexturePreviewWidth = 0;
static u32 g_ImGuiOverlayTexturePreviewHeight = 0;
static s32 g_ImGuiOverlayTexturePreviewZoom = 4;
static s32 g_ImGuiOverlayRenderedTextureZoom = 4;
static bool g_ImGuiOverlayRenderedTextureFlipY = true;
static std::vector<u8> g_ImGuiOverlayRenderedTexturePixels;
static s32 g_ImGuiOverlayRenderedPixelsModelFileNum = -1;
static s32 g_ImGuiOverlayRenderedPixelsTexId = -1;
static u32 g_ImGuiOverlayRenderedPixelsWidth = 0;
static u32 g_ImGuiOverlayRenderedPixelsHeight = 0;
static std::vector<u8> g_ImGuiOverlayReferenceTexturePixels;
static u32 g_ImGuiOverlayReferencePixelsWidth = 0;
static u32 g_ImGuiOverlayReferencePixelsHeight = 0;
static s32 g_ImGuiOverlayReferenceModelFileNum = -1;
static s32 g_ImGuiOverlayReferenceTexId = -1;
static char g_ImGuiOverlayReferenceModelName[128];
static u64 g_ImGuiOverlayNativeCompareDifferentPixels = 0;
static u64 g_ImGuiOverlayNativeCompareChannelDelta = 0;
static u32 g_ImGuiOverlayNativeCompareMaxDelta = 0;
static bool g_ImGuiOverlayNativeCompareValid = false;
static char g_ImGuiOverlayTextureExportStatus[FS_MAXPATH + 64];
static u64 g_ImGuiOverlayTextureCompareDifferentPixels = 0;
static u64 g_ImGuiOverlayTextureCompareChannelDelta = 0;
static u32 g_ImGuiOverlayTextureCompareMaxDelta = 0;
static bool g_ImGuiOverlayTextureCompareValid = false;
alignas(16) static u8 g_ImGuiOverlayTextureProbePoolData[64 * 1024];
static struct texpool g_ImGuiOverlayTextureProbePool;
static Gfx g_ImGuiOverlayTextureProbeGdl[64];
static s32 g_ImGuiOverlayEngineProbeModelFileNum = -1;
static s32 g_ImGuiOverlayEngineProbeTexId = -1;
static bool g_ImGuiOverlayEngineProbeAttempted = false;
static bool g_ImGuiOverlayEngineProbeDecoded = false;
static bool g_ImGuiOverlayEngineProbeMetadataValid = false;
static u32 g_ImGuiOverlayEngineProbeCompressedSize = 0;
static u32 g_ImGuiOverlayEngineProbeDecodedSize = 0;
static u8 g_ImGuiOverlayEngineProbeHeader = 0;
static u8 g_ImGuiOverlayEngineProbeNativeFormat = 0xff;
static bool g_ImGuiOverlayEngineProbeHeaderAvailable = false;
static u8 g_ImGuiOverlayEngineProbeWidth = 0;
static u8 g_ImGuiOverlayEngineProbeHeight = 0;
static u8 g_ImGuiOverlayEngineProbeFormat = 0;
static u8 g_ImGuiOverlayEngineProbeDepth = 0;
static u8 g_ImGuiOverlayEngineProbeLutMode = 0;
static u16 g_ImGuiOverlayEngineProbePaletteCount = 0;
static u8 g_ImGuiOverlayEngineProbeLodCount = 0;
static bool g_ImGuiOverlayEngineProbeHasLodData = false;
static struct modeldefTextureUsage g_ImGuiOverlayTextureUsage[64];
static s32 g_ImGuiOverlayTextureUsageCount = 0;
static s32 g_ImGuiOverlayTextureUsageTotal = 0;
static struct modeldefTextureTriangle g_ImGuiOverlayTextureTriangles[512];
static s32 g_ImGuiOverlayTextureTriangleCount = 0;
static s32 g_ImGuiOverlayTextureTriangleTotal = 0;
static s32 g_ImGuiOverlayTextureUsageModelFileNum = -1;
static s32 g_ImGuiOverlayTextureUsageLocalId = -1;
static s32 g_ImGuiOverlayTextureUsagePortId = -1;
static bool g_ImGuiOverlayShowTextureUvOverlay = true;
static bool g_ImGuiOverlayWrapTextureUvs = true;
static u16 g_ImGuiOverlayModelTextureIds[512];
static s32 g_ImGuiOverlayModelTextureIdCount = 0;
static s32 g_ImGuiOverlayModelTextureIdTotal = 0;
static s32 g_ImGuiOverlayScannedTextureModelMod = -1;
static s32 g_ImGuiOverlayScannedTextureModelFileNum = -1;
static ImGuiTextFilter g_ImGuiOverlaySlotFilter;
static ImGuiTextFilter g_ImGuiOverlayModelFilter;
// Teleport, applied after the overlay renders like the player requests:
// the bar runs at draw time, the move belongs after it.
// Stage geometry import + reload (c-geometry-import). The reload is a stage
// restart: free the four slots so the next load re-resolves loose files,
// then mainChangeToStage on the same stage. Hot swap was ruled out.
static char g_ImGuiImportPath[FS_MAXPATH] = "";
static s32 g_ImGuiImportKind = 0;       // 0 auto, then the four stage fields
static char g_ImGuiImportResult[256] = "";
static bool g_ImGuiImportResultOk = true;
static bool g_ImGuiReloadStagePending = false;

static bool imguiOverlayHasRomTexture(u16 textureId);

static const char *imguiOverlayFileSourceName(s32 source)
{
	switch (source) {
	case 0: return "unloaded";
	case 1: return "rom";
	case 2: return "external";
	case 3: return "alt rom";
	default: return "unknown";
	}
}

// ---------------------------------------------------------------------------
// Import. A bg, tiles, pads or setup file for the running stage, dropped on
// the window or typed as a path, copied into the owning mod's files/ under
// the name the stage row already resolves to - so it shadows what loads
// today through romdataFileLoad's own loose-file walk, and no filetable or
// modconfig edit is needed. A stage with no row is c-stage-additions, not
// this. Then Reload restarts the stage.

static const char *const g_ImGuiImportKindNames[] = { "auto", "bg", "tiles", "pads", "setup", "mpsetup" };

static s32 imguiOverlayImportGuessKind(const char *path)
{
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	const char *bs = strrchr(base, '\\');
	base = bs ? bs + 1 : base;

	if (strstr(base, "pads")) return ASSET_STAGE_PADS + 1;
	if (strstr(base, "tiles")) return ASSET_STAGE_TILES + 1;
	if (strstr(base, "mpsetup") || strstr(base, "Ump")) return ASSET_STAGE_MPSETUP + 1;
	if (strstr(base, "setup") || strstr(base, "Usetup")) return ASSET_STAGE_SETUP + 1;
	if (strstr(base, "bg")) return ASSET_STAGE_BG + 1;
	return 0;
}

static u32 imguiOverlayImportFieldId(s32 field)
{
	if (g_StageIndex < 0 || g_StageIndex >= kFojoStageTableLen) return 0;
	const struct stagetableentry *e = &g_Stages[g_StageIndex];
	switch (field) {
	case ASSET_STAGE_BG:      return e->bgfileid;
	case ASSET_STAGE_TILES:   return e->tilefileid;
	case ASSET_STAGE_PADS:    return e->padsfileid;
	case ASSET_STAGE_SETUP:   return e->setupfileid;
	case ASSET_STAGE_MPSETUP: return e->mpsetupfileid;
	default:                  return 0;
	}
}

// where the field's bytes would be read from as a loose file: the owner's
// mod dir (or the active mod for a vanilla id) + files/<slot name>
static bool imguiOverlayImportDest(s32 field, char *dest, size_t len, s32 *outOwner, const char **outName)
{
	const s32 id = (s32)imguiOverlayImportFieldId(field);
	if (id == 0) return false;

	const s32 tagged = MOD_FILEID_MOD(id);
	const s32 owner = tagged >= 0 ? tagged : g_ModNum;
	const char *name = romdataFileGetSlotName(owner, MOD_FILEID_RAW(id));
	if (!name || !name[0] || owner < 0 || owner >= (s32)g_NumModDirs || !modDirs[owner][0]) return false;

	const char *sep = strstr(name, "::");
	if (sep) name = sep + 2;

	if (!strncmp(name, "files/", 6)) {
		snprintf(dest, len, "%s/%s", modDirs[owner], name);
	} else {
		snprintf(dest, len, "%s/files/%s", modDirs[owner], name);
	}

	if (outOwner) *outOwner = owner;
	if (outName) *outName = name;
	return true;
}

static void imguiOverlayImportMkdirs(const char *dest)
{
	char dir[FS_MAXPATH];
	snprintf(dir, sizeof(dir), "%s", dest);
	for (char *c = dir + 1; *c; ++c) {
		if (*c == '/') {
			*c = '\0';
			fsCreateDir(dir);
			*c = '/';
		}
	}
}

static void imguiOverlayImportRun(void)
{
	s32 kind = g_ImGuiImportKind ? g_ImGuiImportKind : imguiOverlayImportGuessKind(g_ImGuiImportPath);
	char dest[FS_MAXPATH];
	s32 owner = -1;
	const char *name = NULL;

	g_ImGuiImportResultOk = false;

	if (!g_ImGuiImportPath[0]) {
		snprintf(g_ImGuiImportResult, sizeof(g_ImGuiImportResult), "no file: drop one on the window or type a path");
		return;
	}
	if (kind == 0) {
		snprintf(g_ImGuiImportResult, sizeof(g_ImGuiImportResult), "cannot tell what %s is: pick bg / tiles / pads / setup", g_ImGuiImportPath);
		return;
	}
	if (g_Vars.stagenum <= 0 || g_MainChangeToStageNum >= 0) {
		snprintf(g_ImGuiImportResult, sizeof(g_ImGuiImportResult), "no stage running");
		return;
	}
	if (!imguiOverlayImportDest(kind - 1, dest, sizeof(dest), &owner, &name)) {
		snprintf(g_ImGuiImportResult, sizeof(g_ImGuiImportResult), "stage 0x%02x has no %s slot to shadow", g_Vars.stagenum, g_ImGuiImportKindNames[kind]);
		return;
	}

	FILE *in = fopen(g_ImGuiImportPath, "rb");
	if (!in) {
		snprintf(g_ImGuiImportResult, sizeof(g_ImGuiImportResult), "cannot open %s", g_ImGuiImportPath);
		return;
	}

	// keep what was there: <dest>.bak, overwritten each time - one step of undo
	{
		FILE *old = fopen(dest, "rb");
		if (old) {
			char bak[FS_MAXPATH + 8];
			snprintf(bak, sizeof(bak), "%s.bak", dest);
			FILE *out = fopen(bak, "wb");
			if (out) {
				char buf[65536];
				size_t n;
				while ((n = fread(buf, 1, sizeof(buf), old)) > 0) fwrite(buf, 1, n, out);
				fclose(out);
			}
			fclose(old);
		}
	}

	imguiOverlayImportMkdirs(dest);
	FILE *out = fopen(dest, "wb");
	if (!out) {
		fclose(in);
		snprintf(g_ImGuiImportResult, sizeof(g_ImGuiImportResult), "cannot write %s", dest);
		return;
	}

	size_t total = 0;
	{
		char buf[65536];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), in)) > 0) { fwrite(buf, 1, n, out); total += n; }
	}
	fclose(out);
	fclose(in);

	// drop the cached slot so the next load re-resolves through the walk
	romdataFileFree((s32)imguiOverlayImportFieldId(kind - 1));

	g_ImGuiImportResultOk = true;
	snprintf(g_ImGuiImportResult, sizeof(g_ImGuiImportResult), "%s -> %s (%zu bytes). Reload to see it.", g_ImGuiImportKindNames[kind], dest, total);
	sysLogPrintf(LOG_NOTE, "IMGUI: import %s: %s -> %s (%zu bytes, mod %d)", g_ImGuiImportKindNames[kind], g_ImGuiImportPath, dest, total, owner);
}

static void imguiOverlayDrawImportPanel(void)
{
	ImGui::TextWrapped("Drop a bg / tiles / pads / setup file on the game window, or type a path. "
			"It is copied into the owning mod's files/ under the name stage 0x%02x already loads, "
			"then Reload restarts the stage.", (unsigned int)g_Vars.stagenum);
	ImGui::InputText("File", g_ImGuiImportPath, sizeof(g_ImGuiImportPath));
	ImGui::Combo("Kind", &g_ImGuiImportKind, g_ImGuiImportKindNames, (int)(sizeof(g_ImGuiImportKindNames) / sizeof(g_ImGuiImportKindNames[0])));

	{
		s32 kind = g_ImGuiImportKind ? g_ImGuiImportKind : imguiOverlayImportGuessKind(g_ImGuiImportPath);
		char dest[FS_MAXPATH];
		if (kind && imguiOverlayImportDest(kind - 1, dest, sizeof(dest), NULL, NULL)) {
			ImGui::TextDisabled("as %s ->", g_ImGuiImportKindNames[kind]);
			ImGui::TextWrapped("%s", dest);
		} else if (g_ImGuiImportPath[0]) {
			ImGui::TextDisabled("(no destination yet)");
		}
	}

	if (ImGui::Button("Import")) {
		imguiOverlayImportRun();
	}
	ImGui::SameLine();
	if (ImGui::Button("Reload stage geometry")) {
		g_ImGuiReloadStagePending = true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Frees the bg/tiles/pads/setup slots and restarts stage 0x%02x.", (unsigned int)g_Vars.stagenum);
	}

	if (g_ImGuiImportResult[0]) {
		ImGui::PushStyleColor(ImGuiCol_Text, g_ImGuiImportResultOk ? imguiOverlayColourGood() : imguiOverlayColourBad());
		ImGui::TextWrapped("%s", g_ImGuiImportResult);
		ImGui::PopStyleColor();
	}
}

static void imguiOverlayReloadStage(void)
{
	if (g_Vars.stagenum <= 0 || g_MainChangeToStageNum >= 0) {
		sysLogPrintf(LOG_NOTE, "IMGUI: reload stage: no stage running");
		return;
	}

	for (s32 f = 0; f < ASSET_STAGE_FIELD_COUNT; ++f) {
		const s32 id = (s32)imguiOverlayImportFieldId(f);
		if (id) romdataFileFree(id);
	}

	sysLogPrintf(LOG_NOTE, "IMGUI: reload stage 0x%02x", (unsigned int)g_Vars.stagenum);
	g_Vars.restartlevel = true;
	mainChangeToStage(g_Vars.stagenum);
}

static void imguiOverlayDrawAssetsPanel(void)
{
	if (ImGui::CollapsingHeader("Mods", ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::Text("Loaded directories: %u", g_NumModDirs);
		for (u32 modIndex = 0; modIndex < g_NumModDirs; ++modIndex) {
			ImGui::BulletText("%u: %s", modIndex, modDirs[modIndex]);
		}
	}

	if (ImGui::CollapsingHeader("Filesystem")) {
		ImGui::TextWrapped("Base: %s", fsGetBaseDir());
		ImGui::TextWrapped("Save: %s", fsGetSaveDir());
	}

	if (ImGui::CollapsingHeader("ROM Data", ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::Text("ROM: %u MiB", g_RomFileSize / (1024 * 1024));
		if (g_ImGuiOverlaySlotMod < 0 || g_ImGuiOverlaySlotMod >= (s32)g_NumModDirs) {
			g_ImGuiOverlaySlotMod = g_ModNum;
		}

		if (ImGui::BeginCombo("Slot mod", g_ImGuiOverlaySlotMod >= 0
				&& g_ImGuiOverlaySlotMod < (s32)g_NumModDirs
				? modDirs[g_ImGuiOverlaySlotMod] : "none")) {
			for (u32 modIndex = 0; modIndex < g_NumModDirs; ++modIndex) {
				const bool selected = g_ImGuiOverlaySlotMod == (s32)modIndex;
				if (ImGui::Selectable(modDirs[modIndex], selected)) {
					g_ImGuiOverlaySlotMod = (s32)modIndex;
				}
				if (selected) {
					ImGui::SetItemDefaultFocus();
				}
			}
			ImGui::EndCombo();
		}

		const s32 slotCount = romdataGetFileSlotCount(g_ImGuiOverlaySlotMod);
		ImGui::SameLine();
		ImGui::Text("%d registered slots", slotCount);
		g_ImGuiOverlaySlotFilter.Draw("Filter", 180.0f);

		if (ImGui::BeginChild("File slots", ImVec2(0.0f, 360.0f), ImGuiChildFlags_Borders)) {
			if (ImGui::BeginTable("File slot table", 4,
					ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY)) {
				ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 62.0f);
				ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed, 76.0f);
				ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 76.0f);
				ImGui::TableHeadersRow();

				for (s32 fileNum = 1; fileNum < 8192; ++fileNum) {
					struct romdatafileslotinfo slotInfo;
					if (!romdataGetFileSlotInfo(g_ImGuiOverlaySlotMod, fileNum, &slotInfo)
							|| !g_ImGuiOverlaySlotFilter.PassFilter(slotInfo.name)) {
						continue;
					}
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					imguiOverlayTextMono("0x%04x", fileNum);
					ImGui::TableSetColumnIndex(1);
					ImGui::TextUnformatted(slotInfo.name);
					ImGui::TableSetColumnIndex(2);
					const s32 displayedSource = slotInfo.source == 0
						? slotInfo.configuredSource : slotInfo.source;
					ImGui::TextUnformatted(imguiOverlayFileSourceName(displayedSource));
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Configured: %s\nLoaded: %s",
							imguiOverlayFileSourceName(slotInfo.configuredSource),
							imguiOverlayFileSourceName(slotInfo.source));
					}
					ImGui::TableSetColumnIndex(3);
					imguiOverlayTextMono("%u", slotInfo.size);
				}

				ImGui::EndTable();
			}
		}
		ImGui::EndChild();
	}
}

static bool imguiOverlayIsModelSlotName(const char *name)
{
	if (!name || !name[0]) {
		return false;
	}

	const char *base = strrchr(name, '/');
	base = base ? base + 1 : name;
	return base[0] == 'C' || base[0] == 'P' || base[0] == 'G';
}

static const char *imguiOverlayModelTextureDirName(const char *modelName)
{
	if (!modelName) {
		return NULL;
	}

	const char *nameStart = strstr(modelName, "::");
	nameStart = nameStart ? nameStart + 2 : modelName;
	if (strncmp(nameStart, "files/", 6) == 0) {
		nameStart += 6;
	}
	return nameStart;
}

static s32 imguiOverlayCountModelTextureFiles(s32 modNum, const char *modelName)
{
	const char *textureDirName = imguiOverlayModelTextureDirName(modelName);
	s32 count = 0;
	char prefix[96];
	s32 prefixLen;

	if (!textureDirName || modNum < 0 || modNum >= (s32)g_NumModDirs) {
		return 0;
	}

	snprintf(prefix, sizeof(prefix), "%s/", textureDirName);
	prefixLen = strlen(prefix);

	for (s32 fileNum = 1; fileNum < 8192; ++fileNum) {
		struct romdatafileslotinfo slotInfo;
		if (romdataGetFileSlotInfo(modNum, fileNum, &slotInfo)
				&& slotInfo.name
				&& strncmp(slotInfo.name, prefix, prefixLen) == 0
				&& strstr(slotInfo.name + prefixLen, ".bin")) {
			count++;
		}
	}

	return count;
}

static void imguiOverlayAddModelTextureId(u16 textureId)
{
	for (s32 idIndex = 0; idIndex < g_ImGuiOverlayModelTextureIdCount; ++idIndex) {
		if (g_ImGuiOverlayModelTextureIds[idIndex] == textureId) return;
	}
	if (g_ImGuiOverlayModelTextureIdCount < ARRAYCOUNT(g_ImGuiOverlayModelTextureIds)) {
		g_ImGuiOverlayModelTextureIds[g_ImGuiOverlayModelTextureIdCount++] = textureId;
	}
}

static void imguiOverlayMergeWorkspaceTextureIds(s32 textureMod)
{
	struct modeldefEditorWorkspaceInfo workspaceInfo;
	if (!modeldefEditorWorkspaceGetInfo(&workspaceInfo)) return;
	for (s32 index = 0; index < workspaceInfo.texturecount; ++index) {
		struct modeldefEditorTextureInfo textureInfo;
		if (!modeldefEditorWorkspaceGetTextureInfo(index, &textureInfo)) continue;
		const u16 localId = modTexMapReverseLookup(textureMod, textureInfo.textureid);
		imguiOverlayAddModelTextureId(localId != 0xffff ? localId : textureInfo.textureid);
	}
}

static bool imguiOverlayGetWorkspaceTextureInfo(u16 textureId, struct modeldefEditorTextureInfo *result)
{
	struct modeldefEditorWorkspaceInfo workspaceInfo;
	if (!result || !modeldefEditorWorkspaceGetInfo(&workspaceInfo)) return false;
	for (s32 index = 0; index < workspaceInfo.texturecount; ++index) {
		if (modeldefEditorWorkspaceGetTextureInfo(index, result) && result->textureid == textureId) return true;
	}
	return false;
}

/*
 * Build a file id for the overlay's (mod, file) selection.
 *
 * This was six copies of `modelFileNum | (textureMod << 16)`, which is the
 * encoding MOD_FILEID_MAKE owns. Hand-rolled, they now produce an id with mod
 * bits and no owner tag - which modFileIdMod answers as vanilla and reports.
 * A negative textureMod is the overlay's "no mod context" selection, and an
 * untagged id is exactly how that is spelled.
 */
static inline s32 imguiOverlayEncodeFileId(s32 textureMod, s32 fileNum)
{
	return textureMod >= 0 ? MOD_FILEID_MAKE(textureMod, fileNum) : MOD_FILEID_RAW(fileNum);
}

static void imguiOverlayScanModelTextureIds(s32 textureMod, s32 modelFileNum)
{
	struct modeldefTextureUsage usages[512];
	s32 total = 0;
	const s32 encodedFileNum = imguiOverlayEncodeFileId(textureMod, modelFileNum);
	const s32 usageCount = modeldefInspectTextureUsage(encodedFileNum, 0xffff, 0xffff,
		usages, ARRAYCOUNT(usages), &total, NULL, 0, NULL, NULL);

	g_ImGuiOverlayModelTextureIdCount = 0;
	g_ImGuiOverlayModelTextureIdTotal = total;
	g_ImGuiOverlayScannedTextureModelMod = textureMod;
	g_ImGuiOverlayScannedTextureModelFileNum = modelFileNum;
	for (s32 usageIndex = 0; usageIndex < usageCount; ++usageIndex) {
		imguiOverlayAddModelTextureId(usages[usageIndex].textureid);
	}
}

static void imguiOverlayDrawModelTextureFiles(s32 textureMod, s32 modelFileNum, const char *textureDirName)
{
	if (textureMod < 0 || textureMod >= (s32)g_NumModDirs || modelFileNum <= 0 || !textureDirName) {
		return;
	}

	ImGui::SeparatorText("Model Textures");
	if (ImGui::BeginChild("Model texture files", ImVec2(0.0f, 220.0f), ImGuiChildFlags_Borders)) {
		if (ImGui::BeginTable("Model texture file table", 8,
				ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY)) {
			ImGui::TableSetupColumn("modelTexId", ImGuiTableColumnFlags_WidthFixed, 78.0f);
			ImGui::TableSetupColumn("resolvedTexId", ImGuiTableColumnFlags_WidthFixed, 86.0f);
			ImGui::TableSetupColumn("fileSlot", ImGuiTableColumnFlags_WidthFixed, 62.0f);
			ImGui::TableSetupColumn("source", ImGuiTableColumnFlags_WidthFixed, 70.0f);
			ImGui::TableSetupColumn("size", ImGuiTableColumnFlags_WidthFixed, 62.0f);
			ImGui::TableSetupColumn("png", ImGuiTableColumnFlags_WidthFixed, 42.0f);
			ImGui::TableSetupColumn("dims", ImGuiTableColumnFlags_WidthFixed, 70.0f);
			ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthFixed, 62.0f);
			ImGui::TableHeadersRow();

			for (s32 idIndex = 0; idIndex < g_ImGuiOverlayModelTextureIdCount; ++idIndex) {
				const u16 localTexId = g_ImGuiOverlayModelTextureIds[idIndex];
				const u16 portTexId = modTexMapLookup(textureMod, localTexId);
				const bool mapped = portTexId != localTexId;
				u16 resolvedLocalId = portTexId;
				char resolvedName[128] = {0};
				const s32 fileNum = modTextureResolveFile(textureMod, modelFileNum,
					mapped ? portTexId : localTexId, &resolvedLocalId, resolvedName, sizeof(resolvedName));
				struct romdatafileslotinfo slotInfo = {0};
				const bool hasFile = fileNum > 0 && romdataGetFileSlotInfo(textureMod, fileNum, &slotInfo);
				const u16 engineTexId = mapped ? portTexId : localTexId;
				const bool hasRomTexture = imguiOverlayHasRomTexture(engineTexId);
				struct modeldefEditorTextureInfo workspaceTextureInfo;
				const bool inWorkspace = imguiOverlayGetWorkspaceTextureInfo(engineTexId, &workspaceTextureInfo);
				const bool hasExtTex = extTexModelHasEntryForTexid((s16)modelFileNum, localTexId);
				const s8 owner = extTexGetOwnerMod(1, (u16)modelFileNum, localTexId);
				u16 width = 0;
				u16 height = 0;
				const u8 hasDimensions = extTexGetDimensions(1, (u16)modelFileNum, localTexId, &width, &height);

				ImGui::PushID(idIndex);
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				imguiOverlayTextMono("%04x", localTexId);
				ImGui::TableSetColumnIndex(1);
				if (mapped) {
					imguiOverlayTextMono("%04x", portTexId);
				} else {
					ImGui::TextDisabled("same");
				}
				ImGui::TableSetColumnIndex(2);
				if (hasFile) {
					imguiOverlayTextMono("%04x", fileNum);
					if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", resolvedName);
				} else {
					ImGui::TextDisabled("-");
				}
				ImGui::TableSetColumnIndex(3);
				if (hasFile) {
					const s32 displayedSource = slotInfo.source == 0 ? slotInfo.configuredSource : slotInfo.source;
					ImGui::TextUnformatted(imguiOverlayFileSourceName(displayedSource));
				} else if (hasRomTexture) {
					ImGui::TextUnformatted("ROM bank");
				} else {
					ImGui::TextDisabled("missing");
				}
				ImGui::TableSetColumnIndex(4);
				if (hasFile) {
					imguiOverlayTextMono("%u", slotInfo.size);
				} else if (hasRomTexture) {
					imguiOverlayTextMono("%u", g_Textures[engineTexId + 1].dataoffset - g_Textures[engineTexId].dataoffset);
				} else {
					ImGui::TextDisabled("-");
				}
				ImGui::TableSetColumnIndex(5);
				if (hasExtTex) {
					imguiOverlayTextMono("%d", owner);
				} else {
					ImGui::TextDisabled("no");
				}
				ImGui::TableSetColumnIndex(6);
				if (inWorkspace) {
					imguiOverlayTextMono("%ux%u", workspaceTextureInfo.width, workspaceTextureInfo.height);
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("private workspace\nformat %u, depth %u\npalette %u, LODs %u\ndecoded %u bytes",
							workspaceTextureInfo.gbiformat, workspaceTextureInfo.depth,
							workspaceTextureInfo.palettecount, workspaceTextureInfo.lodcount,
							workspaceTextureInfo.decodedsize);
					}
				} else if (hasDimensions) {
					imguiOverlayTextMono("%ux%u", width, height);
				} else {
					ImGui::TextDisabled("-");
				}
				ImGui::TableSetColumnIndex(7);
				if (ImGui::SmallButton("Probe")) {
					g_ImGuiOverlayTextureProbeId = localTexId;
				}
				ImGui::PopID();
			}

			const s32 extTexCount = extTexModelGetTextureCount((s16)modelFileNum);
			for (s32 index = 0; index < extTexCount; ++index) {
				s32 texNum = 0;
				s8 owner = -1;
				u16 width = 0;
				u16 height = 0;
				char textureFileName[128];

				if (!extTexModelGetTextureInfo((s16)modelFileNum, index, &texNum, &owner, &width, &height)) {
					continue;
				}

				snprintf(textureFileName, sizeof(textureFileName), "%s/%04x.bin", textureDirName, (u16)texNum);
				if (romdataFileGetNumForNameInMod(textureFileName, textureMod) > 0) {
					continue;
				}

				const u16 portTexId = modTexMapLookup(textureMod, (u16)texNum);
				const bool mapped = portTexId != (u16)texNum;
				ImGui::PushID(0x10000 + index);
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				imguiOverlayTextMono("%04x", (u16)texNum);
				ImGui::TableSetColumnIndex(1);
				if (mapped) {
					imguiOverlayTextMono("%04x", portTexId);
				} else {
					ImGui::TextDisabled("same");
				}
				ImGui::TableSetColumnIndex(2);
				ImGui::TextDisabled("-");
				ImGui::TableSetColumnIndex(3);
				ImGui::TextUnformatted("png");
				ImGui::TableSetColumnIndex(4);
				ImGui::TextDisabled("-");
				ImGui::TableSetColumnIndex(5);
				imguiOverlayTextMono("%d", owner);
				ImGui::TableSetColumnIndex(6);
				if (width > 0 && height > 0) {
					imguiOverlayTextMono("%ux%u", width, height);
				} else {
					ImGui::TextDisabled("-");
				}
				ImGui::TableSetColumnIndex(7);
				if (ImGui::SmallButton("Probe")) {
					g_ImGuiOverlayTextureProbeId = texNum;
				}
				ImGui::PopID();
			}

			ImGui::EndTable();
		}
	}
	ImGui::EndChild();
	ImGui::TextDisabled("Inspectable textures: %d; pre-expansion GDL references: %d",
		g_ImGuiOverlayModelTextureIdCount, g_ImGuiOverlayModelTextureIdTotal);
	ImGui::TextDisabled("modelTexId = model GDL texture ID; resolvedTexId = texMap rewrite target; fileSlot = filetable slot for <ModelName>/<modelTexId>.bin");
	ImGui::TextDisabled("png/ext_tex rows are metadata only for now; PNG texture preview/loading is not implemented in this panel yet.");
}

static void imguiOverlayDrawTextureModelSearch(s32 currentModelMod, s32 currentModelFileNum)
{
	if (g_ImGuiOverlayTextureModelMod < 0 || g_ImGuiOverlayTextureModelMod >= (s32)g_NumModDirs) {
		g_ImGuiOverlayTextureModelMod = currentModelMod >= 0 ? currentModelMod : g_ModNum;
	}

	ImGui::SeparatorText("Model Search");
	if (ImGui::BeginCombo("Model mod", g_ImGuiOverlayTextureModelMod >= 0
			&& g_ImGuiOverlayTextureModelMod < (s32)g_NumModDirs
			? modDirs[g_ImGuiOverlayTextureModelMod] : "none")) {
		for (u32 modIndex = 0; modIndex < g_NumModDirs; ++modIndex) {
			const bool selected = g_ImGuiOverlayTextureModelMod == (s32)modIndex;
			if (ImGui::Selectable(modDirs[modIndex], selected)) {
				g_ImGuiOverlayTextureModelMod = (s32)modIndex;
				g_ImGuiOverlayTextureModelFileNum = -1;
			}
			if (selected) {
				ImGui::SetItemDefaultFocus();
			}
		}
		ImGui::EndCombo();
	}
	g_ImGuiOverlayModelFilter.Draw("Search models", 180.0f);
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Name or file id: 067, 0x067, 0x0067 all find the same slot.\n"
				"The id is the m:0x... in a pd.texlabels tag.");
	}
	ImGui::SameLine();
	if (ImGui::Button("Use current") && currentModelMod >= 0 && currentModelFileNum > 0) {
		g_ImGuiOverlayTextureModelMod = currentModelMod;
		g_ImGuiOverlayTextureModelFileNum = currentModelFileNum;
	}
	ImGui::SameLine();
	if (ImGui::Button("Clear")) {
		g_ImGuiOverlayTextureModelFileNum = -1;
	}

	if (ImGui::BeginChild("Model slots", ImVec2(0.0f, 220.0f), ImGuiChildFlags_Borders)) {
		if (ImGui::BeginTable("Model slot table", 6,
				ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY)) {
			ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 62.0f);
			ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("scoped files", ImGuiTableColumnFlags_WidthFixed, 82.0f);
			ImGui::TableSetupColumn("ext_tex", ImGuiTableColumnFlags_WidthFixed, 60.0f);
			ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 72.0f);
			ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 70.0f);
			ImGui::TableHeadersRow();

			for (s32 fileNum = 1; fileNum < 8192; ++fileNum) {
				struct romdatafileslotinfo slotInfo;
				if (!romdataGetFileSlotInfo(g_ImGuiOverlayTextureModelMod, fileNum, &slotInfo)
						|| !imguiOverlayIsModelSlotName(slotInfo.name)) {
					continue;
				}

				// Match the id as well as the name, in the spellings the tags and
				// tables use: "067", "0x067", "0x0067".
				char idText[32];
				snprintf(idText, sizeof(idText), "%s 0x%03x 0x%04x", slotInfo.name, fileNum, fileNum);
				if (!g_ImGuiOverlayModelFilter.PassFilter(idText)) {
					continue;
				}

				const bool selected = g_ImGuiOverlayTextureModelFileNum == fileNum;
				const bool current = g_ImGuiOverlayTextureModelMod == currentModelMod && fileNum == currentModelFileNum;
				const s32 textureFileCount = imguiOverlayCountModelTextureFiles(g_ImGuiOverlayTextureModelMod, slotInfo.name);
				const s32 extTexCount = extTexModelGetTextureCount((s16)fileNum);
				ImGui::PushID(fileNum);
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				imguiOverlayTextMono("0x%04x", fileNum);
				ImGui::TableSetColumnIndex(1);
				if (ImGui::Selectable(slotInfo.name, selected, ImGuiSelectableFlags_SpanAllColumns)) {
					g_ImGuiOverlayTextureModelFileNum = fileNum;
				}
				ImGui::TableSetColumnIndex(2);
				imguiOverlayTextMono("%d", textureFileCount);
				ImGui::TableSetColumnIndex(3);
				imguiOverlayTextMono("%d", extTexCount);
				ImGui::TableSetColumnIndex(4);
				ImGui::TextUnformatted(current ? "current" : selected ? "selected" : "");
				ImGui::TableSetColumnIndex(5);
				if (ImGui::SmallButton("Select")) {
					g_ImGuiOverlayTextureModelFileNum = fileNum;
				}
				ImGui::PopID();
			}

			ImGui::EndTable();
		}
	}
	ImGui::EndChild();
}

static void imguiOverlayClearTexturePreview(void)
{
	if (g_ImGuiOverlayTexturePreview) {
		glDeleteTextures(1, &g_ImGuiOverlayTexturePreview);
		g_ImGuiOverlayTexturePreview = 0;
	}

	g_ImGuiOverlayTexturePreviewPixels = NULL;
	g_ImGuiOverlayTexturePreviewPixelStorage.clear();
	g_ImGuiOverlayTexturePreviewModelFileNum = -1;
	g_ImGuiOverlayTexturePreviewTexId = -1;
	g_ImGuiOverlayTexturePreviewWidth = 0;
	g_ImGuiOverlayTexturePreviewHeight = 0;
	g_ImGuiOverlayTextureCompareValid = false;
}

static bool imguiOverlayLoadTexturePreview(s32 modelFileNum, u16 localTexId)
{
	u32 width = 0;
	u32 height = 0;
	const u8 *pixels = extTexModelLoadPixels((s16)modelFileNum, localTexId, &width, &height);
	if (!pixels || width == 0 || height == 0) {
		return false;
	}

	imguiOverlayClearTexturePreview();
	GLint previousBinding = 0;
	GLint previousUnpackAlignment = 0;
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousBinding);
	glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousUnpackAlignment);
	glGenTextures(1, &g_ImGuiOverlayTexturePreview);
	glBindTexture(GL_TEXTURE_2D, g_ImGuiOverlayTexturePreview);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	glPixelStorei(GL_UNPACK_ALIGNMENT, previousUnpackAlignment);
	glBindTexture(GL_TEXTURE_2D, previousBinding);

	g_ImGuiOverlayTexturePreviewPixelStorage.assign(pixels, pixels + (size_t)width * height * 4);
	g_ImGuiOverlayTexturePreviewPixels = g_ImGuiOverlayTexturePreviewPixelStorage.data();
	g_ImGuiOverlayTexturePreviewModelFileNum = modelFileNum;
	g_ImGuiOverlayTexturePreviewTexId = localTexId;
	g_ImGuiOverlayTexturePreviewWidth = width;
	g_ImGuiOverlayTexturePreviewHeight = height;
	return true;
}

static void imguiOverlayDrawTexturePreview(s32 modelFileNum, u16 localTexId, bool hasModelExtTex)
{
	if (g_ImGuiOverlayTexturePreview
			&& (g_ImGuiOverlayTexturePreviewModelFileNum != modelFileNum
				|| g_ImGuiOverlayTexturePreviewTexId != localTexId)) {
		imguiOverlayClearTexturePreview();
	}

	ImGui::SeparatorText("PNG Preview");
	if (!hasModelExtTex) {
		ImGui::TextDisabled("No model-scoped ext_tex image for this texture ID.");
		return;
	}

	if (ImGui::Button(g_ImGuiOverlayTexturePreview ? "Reload PNG preview" : "Load PNG preview")) {
		imguiOverlayLoadTexturePreview(modelFileNum, localTexId);
	}

	if (!g_ImGuiOverlayTexturePreview || !g_ImGuiOverlayTexturePreviewPixels) {
		return;
	}

	ImGui::SameLine();
	ImGui::SetNextItemWidth(140.0f);
	ImGui::SliderInt("Zoom", &g_ImGuiOverlayTexturePreviewZoom, 1, 16, "%dx");
	ImGui::Text("%ux%u RGBA8", g_ImGuiOverlayTexturePreviewWidth, g_ImGuiOverlayTexturePreviewHeight);

	const ImVec2 imageSize(
		(float)g_ImGuiOverlayTexturePreviewWidth * g_ImGuiOverlayTexturePreviewZoom,
		(float)g_ImGuiOverlayTexturePreviewHeight * g_ImGuiOverlayTexturePreviewZoom);
	if (ImGui::BeginChild("Texture preview", ImVec2(0.0f, ImMin(imageSize.y + 12.0f, 520.0f)),
			ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
		ImGui::Image(ImTextureRef((ImTextureID)g_ImGuiOverlayTexturePreview), imageSize,
			ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
		if (ImGui::IsItemHovered()) {
			const ImVec2 imageMin = ImGui::GetItemRectMin();
			const ImVec2 mousePos = ImGui::GetIO().MousePos;
			const u32 x = ImMin((u32)((mousePos.x - imageMin.x) * g_ImGuiOverlayTexturePreviewWidth / imageSize.x),
				g_ImGuiOverlayTexturePreviewWidth - 1);
			const u32 y = ImMin((u32)((mousePos.y - imageMin.y) * g_ImGuiOverlayTexturePreviewHeight / imageSize.y),
				g_ImGuiOverlayTexturePreviewHeight - 1);
			const u32 storedY = g_ImGuiOverlayTexturePreviewHeight - 1 - y;
			const u8 *pixel = &g_ImGuiOverlayTexturePreviewPixels[(storedY * g_ImGuiOverlayTexturePreviewWidth + x) * 4];
			ImGui::SetTooltip("(%u, %u)\nRGBA %u, %u, %u, %u\n#%02X%02X%02X%02X",
				x, y, pixel[0], pixel[1], pixel[2], pixel[3], pixel[0], pixel[1], pixel[2], pixel[3]);
		}
	}
	ImGui::EndChild();
}

static bool imguiOverlayFindRenderedTexture(s32 modelFileNum, u16 localTexId, u16 portTexId,
		struct GfxTextureDebugInfo *result)
{
	s32 bestScore = -1;
	const u32 count = gfx_get_debug_texture_count();

	for (u32 index = 0; index < count; ++index) {
		struct GfxTextureDebugInfo info;
		if (!gfx_get_debug_texture(index, &info)
				|| (info.texnum != localTexId && info.texnum != portTexId)) {
			continue;
		}

		s32 score = info.texnum == localTexId ? 2 : 1;
		if (info.id == modelFileNum) {
			score += 4;
		} else if (info.id != 0) {
			continue;
		}

		if (score > bestScore) {
			bestScore = score;
			*result = info;
		}
	}

	return bestScore >= 0;
}

static const char *imguiOverlayTextureFormatName(u8 nativeFormat)
{
	switch (nativeFormat) {
	case TEXFORMAT_RGBA32: return "RGBA32";
	case TEXFORMAT_RGBA16: return "RGBA16";
	case TEXFORMAT_RGB24: return "RGB24";
	case TEXFORMAT_RGB15: return "RGB15";
	case TEXFORMAT_IA16: return "IA16";
	case TEXFORMAT_IA8: return "IA8";
	case TEXFORMAT_IA4: return "IA4";
	case TEXFORMAT_I8: return "I8";
	case TEXFORMAT_I4: return "I4";
	case TEXFORMAT_RGBA16_CI8: return "RGBA16 CI8";
	case TEXFORMAT_RGBA16_CI4: return "RGBA16 CI4";
	case TEXFORMAT_IA16_CI8: return "IA16 CI8";
	case TEXFORMAT_IA16_CI4: return "IA16 CI4";
	default: return "unknown";
	}
}

static bool imguiOverlayHasRomTexture(u16 textureId)
{
	return textureId < NUM_TEXTURES && g_Textures
		&& g_Textures[textureId].dataoffset != g_Textures[textureId + 1].dataoffset;
}

static void imguiOverlayClearRenderedPixels(void)
{
	g_ImGuiOverlayRenderedTexturePixels.clear();
	g_ImGuiOverlayRenderedPixelsModelFileNum = -1;
	g_ImGuiOverlayRenderedPixelsTexId = -1;
	g_ImGuiOverlayRenderedPixelsWidth = 0;
	g_ImGuiOverlayRenderedPixelsHeight = 0;
	g_ImGuiOverlayTextureCompareValid = false;
	g_ImGuiOverlayNativeCompareValid = false;
}

static bool imguiOverlayCaptureRenderedPixels(const struct GfxTextureDebugInfo *info, s32 width, s32 height)
{
	if (!info || width <= 0 || height <= 0) {
		return false;
	}

	GLint previousBinding = 0;
	GLint previousPackAlignment = 0;
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousBinding);
	glGetIntegerv(GL_PACK_ALIGNMENT, &previousPackAlignment);
	g_ImGuiOverlayRenderedTexturePixels.resize((size_t)width * height * 4);
	glBindTexture(GL_TEXTURE_2D, info->texture_id);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE,
		g_ImGuiOverlayRenderedTexturePixels.data());
	glPixelStorei(GL_PACK_ALIGNMENT, previousPackAlignment);
	glBindTexture(GL_TEXTURE_2D, previousBinding);

	g_ImGuiOverlayRenderedPixelsModelFileNum = info->id;
	g_ImGuiOverlayRenderedPixelsTexId = info->texnum;
	g_ImGuiOverlayRenderedPixelsWidth = width;
	g_ImGuiOverlayRenderedPixelsHeight = height;
	g_ImGuiOverlayTextureCompareValid = false;
	g_ImGuiOverlayNativeCompareValid = false;
	return true;
}

static void imguiOverlayPinRenderedReference(const struct GfxTextureDebugInfo *info,
		s32 modelFileNum, u16 textureId, const char *modelName, s32 width, s32 height)
{
	if (!imguiOverlayCaptureRenderedPixels(info, width, height)) return;
	g_ImGuiOverlayReferenceTexturePixels = g_ImGuiOverlayRenderedTexturePixels;
	g_ImGuiOverlayReferencePixelsWidth = width;
	g_ImGuiOverlayReferencePixelsHeight = height;
	g_ImGuiOverlayReferenceModelFileNum = modelFileNum;
	g_ImGuiOverlayReferenceTexId = textureId;
	snprintf(g_ImGuiOverlayReferenceModelName, sizeof(g_ImGuiOverlayReferenceModelName), "%s",
		modelName ? modelName : "unknown model");
	g_ImGuiOverlayNativeCompareValid = false;
}

static void imguiOverlayCompareNativeTextures(void)
{
	g_ImGuiOverlayNativeCompareDifferentPixels = 0;
	g_ImGuiOverlayNativeCompareChannelDelta = 0;
	g_ImGuiOverlayNativeCompareMaxDelta = 0;
	g_ImGuiOverlayNativeCompareValid = false;
	if (g_ImGuiOverlayReferenceTexturePixels.empty() || g_ImGuiOverlayRenderedTexturePixels.empty()
			|| g_ImGuiOverlayReferencePixelsWidth != g_ImGuiOverlayRenderedPixelsWidth
			|| g_ImGuiOverlayReferencePixelsHeight != g_ImGuiOverlayRenderedPixelsHeight) return;

	const size_t pixelCount = (size_t)g_ImGuiOverlayRenderedPixelsWidth * g_ImGuiOverlayRenderedPixelsHeight;
	for (size_t pixelIndex = 0; pixelIndex < pixelCount; ++pixelIndex) {
		bool different = false;
		for (size_t channel = 0; channel < 4; ++channel) {
			const size_t offset = pixelIndex * 4 + channel;
			const u8 reference = g_ImGuiOverlayReferenceTexturePixels[offset];
			const u8 current = g_ImGuiOverlayRenderedTexturePixels[offset];
			const u32 delta = reference > current ? reference - current : current - reference;
			g_ImGuiOverlayNativeCompareChannelDelta += delta;
			g_ImGuiOverlayNativeCompareMaxDelta = ImMax(g_ImGuiOverlayNativeCompareMaxDelta, delta);
			different |= delta != 0;
		}
		g_ImGuiOverlayNativeCompareDifferentPixels += different ? 1 : 0;
	}
	g_ImGuiOverlayNativeCompareValid = true;
}

static bool imguiOverlayWritePngChunk(FILE *file, const char type[4], const u8 *data, u32 size)
{
	u8 encodedSize[4] = {
		(u8)(size >> 24), (u8)(size >> 16), (u8)(size >> 8), (u8)size,
	};
	uLong crc = crc32(0L, Z_NULL, 0);
	crc = crc32(crc, (const Bytef *)type, 4);
	if (data && size > 0) crc = crc32(crc, data, size);
	u8 encodedCrc[4] = {
		(u8)(crc >> 24), (u8)(crc >> 16), (u8)(crc >> 8), (u8)crc,
	};
	return fwrite(encodedSize, 1, sizeof(encodedSize), file) == sizeof(encodedSize)
		&& fwrite(type, 1, 4, file) == 4
		&& (!data || size == 0 || fwrite(data, 1, size, file) == size)
		&& fwrite(encodedCrc, 1, sizeof(encodedCrc), file) == sizeof(encodedCrc);
}

static bool imguiOverlayWriteRgbaPng(const char *path, const u8 *pixels, u32 width, u32 height)
{
	if (!path || !pixels || width == 0 || height == 0) return false;
	const size_t rowSize = (size_t)width * 4;
	std::vector<u8> scanlines((rowSize + 1) * height);
	for (u32 y = 0; y < height; ++y) {
		u8 *row = &scanlines[(rowSize + 1) * y];
		row[0] = 0;
		memcpy(row + 1, pixels + rowSize * (height - 1 - y), rowSize);
	}

	uLongf compressedSize = compressBound(scanlines.size());
	std::vector<u8> compressed(compressedSize);
	if (compress2(compressed.data(), &compressedSize, scanlines.data(), scanlines.size(), Z_BEST_COMPRESSION) != Z_OK) {
		return false;
	}
	compressed.resize(compressedSize);

	FILE *file = fopen(path, "wb");
	if (!file) return false;
	const u8 signature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
	u8 header[13] = {
		(u8)(width >> 24), (u8)(width >> 16), (u8)(width >> 8), (u8)width,
		(u8)(height >> 24), (u8)(height >> 16), (u8)(height >> 8), (u8)height,
		8, 6, 0, 0, 0,
	};
	const bool ok = fwrite(signature, 1, sizeof(signature), file) == sizeof(signature)
		&& imguiOverlayWritePngChunk(file, "IHDR", header, sizeof(header))
		&& imguiOverlayWritePngChunk(file, "IDAT", compressed.data(), compressed.size())
		&& imguiOverlayWritePngChunk(file, "IEND", NULL, 0);
	fclose(file);
	return ok;
}

static void imguiOverlayExportTexturePng(const char *modelName, u16 textureId,
		const u8 *pixels, u32 width, u32 height, const char *suffix)
{
	char safeName[96];
	const char *nameStart = modelName ? strstr(modelName, "::") : NULL;
	nameStart = nameStart ? nameStart + 2 : modelName ? modelName : "model";
	const char *slash = strrchr(nameStart, '/');
	if (slash) nameStart = slash + 1;
	s32 nameLength = 0;
	while (nameStart[nameLength] && nameLength < (s32)sizeof(safeName) - 1) {
		const char c = nameStart[nameLength];
		safeName[nameLength] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
			|| (c >= '0' && c <= '9') || c == '_' || c == '-' ? c : '_';
		++nameLength;
	}
	safeName[nameLength] = '\0';

	char directory[FS_MAXPATH + 1];
	char path[FS_MAXPATH + 1];
	snprintf(directory, sizeof(directory), "%s/fojo-textures", fsGetSaveDir());
	fsCreateDir(directory);
	snprintf(path, sizeof(path), "%s/%s_%04x_%s.png", directory, safeName, textureId, suffix);
	if (imguiOverlayWriteRgbaPng(path, pixels, width, height)) {
		snprintf(g_ImGuiOverlayTextureExportStatus, sizeof(g_ImGuiOverlayTextureExportStatus), "Exported %s", path);
	} else {
		snprintf(g_ImGuiOverlayTextureExportStatus, sizeof(g_ImGuiOverlayTextureExportStatus), "Export failed: %s", path);
	}
}

static void imguiOverlayCompareTexturePixels(void)
{
	g_ImGuiOverlayTextureCompareDifferentPixels = 0;
	g_ImGuiOverlayTextureCompareChannelDelta = 0;
	g_ImGuiOverlayTextureCompareMaxDelta = 0;
	g_ImGuiOverlayTextureCompareValid = false;

	if (!g_ImGuiOverlayTexturePreviewPixels || g_ImGuiOverlayRenderedTexturePixels.empty()
			|| g_ImGuiOverlayTexturePreviewWidth != g_ImGuiOverlayRenderedPixelsWidth
			|| g_ImGuiOverlayTexturePreviewHeight != g_ImGuiOverlayRenderedPixelsHeight) {
		return;
	}

	const u32 width = g_ImGuiOverlayRenderedPixelsWidth;
	const u32 height = g_ImGuiOverlayRenderedPixelsHeight;
	for (u32 y = 0; y < height; ++y) {
		const u32 sourceY = height - 1 - y;
		const u32 renderedY = g_ImGuiOverlayRenderedTextureFlipY ? height - 1 - y : y;
		for (u32 x = 0; x < width; ++x) {
			const u8 *source = &g_ImGuiOverlayTexturePreviewPixels[(sourceY * width + x) * 4];
			const u8 *rendered = &g_ImGuiOverlayRenderedTexturePixels[(renderedY * width + x) * 4];
			bool different = false;
			for (u32 channel = 0; channel < 4; ++channel) {
				const u32 delta = source[channel] > rendered[channel]
					? source[channel] - rendered[channel] : rendered[channel] - source[channel];
				g_ImGuiOverlayTextureCompareChannelDelta += delta;
				g_ImGuiOverlayTextureCompareMaxDelta = ImMax(g_ImGuiOverlayTextureCompareMaxDelta, delta);
				different |= delta != 0;
			}
			g_ImGuiOverlayTextureCompareDifferentPixels += different ? 1 : 0;
		}
	}
	g_ImGuiOverlayTextureCompareValid = true;
}

static bool imguiOverlayRequestEngineTexture(s32 textureMod, s32 modelFileNum,
		s32 textureFileNum, u16 textureId)
{
	gfx_submit_debug_texture_gdl(NULL);
	g_ImGuiOverlayEngineProbeMetadataValid = false;
	g_ImGuiOverlayEngineProbeAttempted = true;
	g_ImGuiOverlayEngineProbeDecoded = false;
	g_ImGuiOverlayEngineProbeModelFileNum = modelFileNum;
	g_ImGuiOverlayEngineProbeTexId = textureId;
	if (textureMod < 0 || textureMod >= (s32)g_NumModDirs || modelFileNum <= 0) {
		return false;
	}

	if (g_ImGuiOverlayTextureProbeData) {
		gfx_forget_debug_texture_data(g_ImGuiOverlayTextureProbeData);
		g_ImGuiOverlayTextureProbeData = NULL;
	}

	texScopePushPair(textureMod, modelFileNum);
	struct modeldefEditorWorkspaceInfo workspaceInfo;
	const s32 encodedModelFileNum = imguiOverlayEncodeFileId(textureMod, modelFileNum);
	const bool workspaceMatches = modeldefEditorWorkspaceGetInfo(&workspaceInfo)
		&& workspaceInfo.fileid == encodedModelFileNum;
	struct tex *tex = workspaceMatches ? modeldefEditorWorkspaceFindTexture(textureId) : NULL;
	u32 compressedSize = 0;
	const s32 encodedFileNum = imguiOverlayEncodeFileId(textureMod, textureFileNum);
	u8 *compressedData = textureFileNum > 0 ? romdataFileLoad(encodedFileNum, &compressedSize) : NULL;
	const u8 header = compressedData && compressedSize > 0 ? compressedData[0] : 0;
	const u8 nativeFormat = compressedData && compressedSize > 1
		? ((header & 0x40) ? compressedData[1] : compressedData[1] >> 4) : 0xff;
	if (compressedData) {
		romdataFileFree(encodedFileNum);
	}
	if (!tex) {
		texInitPool(&g_ImGuiOverlayTextureProbePool, g_ImGuiOverlayTextureProbePoolData,
			sizeof(g_ImGuiOverlayTextureProbePoolData));
		texnum_t updateword = textureId;
		texLoad(&updateword, &g_ImGuiOverlayTextureProbePool, true);
		tex = texFindInPool(textureId, &g_ImGuiOverlayTextureProbePool);
	}
	if (tex) {
		g_ImGuiOverlayTextureProbeData = tex->data;
		texBuildDebugLoadGdl(g_ImGuiOverlayTextureProbeGdl, tex);
		gfx_submit_debug_texture_gdl(g_ImGuiOverlayTextureProbeGdl);
		g_ImGuiOverlayEngineProbeModelFileNum = modelFileNum;
		g_ImGuiOverlayEngineProbeTexId = textureId;
		g_ImGuiOverlayEngineProbeDecoded = true;
		g_ImGuiOverlayEngineProbeCompressedSize = compressedSize;
		struct modeldefEditorTextureInfo workspaceTextureInfo;
		g_ImGuiOverlayEngineProbeDecodedSize = workspaceMatches
			&& imguiOverlayGetWorkspaceTextureInfo(textureId, &workspaceTextureInfo)
			? workspaceTextureInfo.decodedsize : g_ImGuiOverlayTextureProbePool.leftpos - tex->data;
		g_ImGuiOverlayEngineProbeHeader = header;
		g_ImGuiOverlayEngineProbeNativeFormat = nativeFormat;
		g_ImGuiOverlayEngineProbeHeaderAvailable = compressedData != NULL;
		g_ImGuiOverlayEngineProbeWidth = tex->width;
		g_ImGuiOverlayEngineProbeHeight = tex->height;
		g_ImGuiOverlayEngineProbeFormat = tex->gbiformat;
		g_ImGuiOverlayEngineProbeDepth = tex->depth;
		g_ImGuiOverlayEngineProbeLutMode = tex->lutmodeindex;
		g_ImGuiOverlayEngineProbePaletteCount = tex->lutmodeindex ? tex->numcolors + 1 : 0;
		g_ImGuiOverlayEngineProbeLodCount = tex->numlods ? tex->numlods : 1;
		g_ImGuiOverlayEngineProbeHasLodData = tex->hasloddata;
		g_ImGuiOverlayEngineProbeMetadataValid = true;
	}
	texScopePop();
	return tex != NULL;
}

static void imguiOverlayDrawModelWorkspace(s32 textureMod, s32 modelFileNum)
{
	ImGui::SeparatorText("Private Model Workspace");
	const s32 encodedFileNum = imguiOverlayEncodeFileId(textureMod, modelFileNum);
	struct modeldefEditorWorkspaceInfo info;
	const bool loaded = modeldefEditorWorkspaceGetInfo(&info);
	const bool selectedLoaded = loaded && info.fileid == encodedFileNum;

	if (ImGui::Button(selectedLoaded ? "Reload selected model privately" : "Load selected model privately")) {
		gfx_submit_debug_texture_gdl(NULL);
		if (g_ImGuiOverlayTextureProbeData) {
			gfx_forget_debug_texture_data(g_ImGuiOverlayTextureProbeData);
			g_ImGuiOverlayTextureProbeData = NULL;
		}
		if (modeldefEditorWorkspaceLoad(encodedFileNum, 512 * 1024)) {
			imguiOverlayMergeWorkspaceTextureIds(textureMod);
		}
	}
	if (loaded) {
		ImGui::SameLine();
		if (ImGui::Button("Unload private model")) {
			gfx_submit_debug_texture_gdl(NULL);
			if (g_ImGuiOverlayTextureProbeData) {
				gfx_forget_debug_texture_data(g_ImGuiOverlayTextureProbeData);
				g_ImGuiOverlayTextureProbeData = NULL;
			}
			modeldefEditorWorkspaceUnload();
		}
	}

	if (modeldefEditorWorkspaceGetInfo(&info)) {
		ImGui::Text("Loaded model: mod %d, file 0x%04x%s",
			MOD_FILEID_MOD(info.fileid), MOD_FILEID_RAW(info.fileid),
			info.fileid == encodedFileNum ? " (selected)" : "");
		ImGui::Text("Model memory: %u / %u bytes; texture pool: %u / %u bytes (%d textures)",
			info.modelloadedsize, info.modelcapacity,
			info.texturebytesused, info.texturecapacity, info.texturecount);
	} else {
		ImGui::TextDisabled("No private model loaded.");
	}
}

static void imguiOverlayDrawWorkspacePalette(u16 textureId)
{
	struct modeldefEditorPaletteEntry entries[256];
	const s32 count = modeldefEditorWorkspaceGetPalette(textureId, entries, ARRAYCOUNT(entries));
	if (count <= 0) return;

	s32 unusedCount = 0;
	s32 duplicateCount = 0;
	for (s32 index = 0; index < count; ++index) {
		unusedCount += entries[index].usagecount == 0 ? 1 : 0;
		duplicateCount += entries[index].duplicateof >= 0 ? 1 : 0;
	}

	ImGui::SeparatorText("Native Palette");
	ImGui::Text("%d entries; %d unused in first LOD; %d duplicate values",
		count, unusedCount, duplicateCount);
	if (ImGui::BeginTable("Native palette entries", 6,
			ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY,
			ImVec2(0.0f, 260.0f))) {
		ImGui::TableSetupColumn("Index", ImGuiTableColumnFlags_WidthFixed, 48.0f);
		ImGui::TableSetupColumn("Color", ImGuiTableColumnFlags_WidthFixed, 46.0f);
		ImGui::TableSetupColumn("Raw", ImGuiTableColumnFlags_WidthFixed, 58.0f);
		ImGui::TableSetupColumn("RGBA", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Used", ImGuiTableColumnFlags_WidthFixed, 54.0f);
		ImGui::TableSetupColumn("Duplicate", ImGuiTableColumnFlags_WidthFixed, 68.0f);
		ImGui::TableHeadersRow();
		for (s32 index = 0; index < count; ++index) {
			const struct modeldefEditorPaletteEntry *entry = &entries[index];
			ImGui::PushID(index);
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			imguiOverlayTextMono("%02x", index);
			ImGui::TableSetColumnIndex(1);
			const ImVec4 color(entry->red / 255.0f, entry->green / 255.0f,
				entry->blue / 255.0f, entry->alpha / 255.0f);
			ImGui::ColorButton("##palette", color,
				ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
				ImVec2(24.0f, 16.0f));
			ImGui::TableSetColumnIndex(2);
			imguiOverlayTextMono("%04x", entry->rawvalue);
			ImGui::TableSetColumnIndex(3);
			imguiOverlayTextMono("%u, %u, %u, %u", entry->red, entry->green, entry->blue, entry->alpha);
			ImGui::TableSetColumnIndex(4);
			if (entry->usagecount > 0) imguiOverlayTextMono("%u", entry->usagecount); else ImGui::TextDisabled("unused");
			ImGui::TableSetColumnIndex(5);
			if (entry->duplicateof >= 0) imguiOverlayTextMono("0x%02x", entry->duplicateof); else ImGui::TextDisabled("-");
			ImGui::PopID();
		}
		ImGui::EndTable();
	}
}

static void imguiOverlayDrawWorkspaceLods(u16 textureId)
{
	struct modeldefEditorTextureLodInfo lods[8];
	const s32 count = modeldefEditorWorkspaceGetTextureLods(textureId, lods, ARRAYCOUNT(lods));
	if (count <= 0) return;

	ImGui::SeparatorText("Native LODs");
	if (ImGui::BeginTable("Native texture LODs", 7,
			ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter)) {
		ImGui::TableSetupColumn("LOD", ImGuiTableColumnFlags_WidthFixed, 36.0f);
		ImGui::TableSetupColumn("Dimensions", ImGuiTableColumnFlags_WidthFixed, 76.0f);
		ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed, 66.0f);
		ImGui::TableSetupColumn("TMEM off", ImGuiTableColumnFlags_WidthFixed, 66.0f);
		ImGui::TableSetupColumn("TMEM units", ImGuiTableColumnFlags_WidthFixed, 76.0f);
		ImGui::TableSetupColumn("Byte off", ImGuiTableColumnFlags_WidthFixed, 66.0f);
		ImGui::TableSetupColumn("Bytes", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableHeadersRow();
		for (s32 index = 0; index < count; ++index) {
			const struct modeldefEditorTextureLodInfo *lod = &lods[index];
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			imguiOverlayTextMono("%u", lod->lod);
			ImGui::TableSetColumnIndex(1);
			imguiOverlayTextMono("%ux%u", lod->width, lod->height);
			ImGui::TableSetColumnIndex(2);
			ImGui::TextUnformatted(lod->embedded ? "embedded" : lod->lod == 0 ? "base" : "generated");
			ImGui::TableSetColumnIndex(3);
			imguiOverlayTextMono("%u", lod->tmemoffset);
			ImGui::TableSetColumnIndex(4);
			imguiOverlayTextMono("%u", lod->tmemunits);
			ImGui::TableSetColumnIndex(5);
			imguiOverlayTextMono("%u", lod->decodedoffset);
			ImGui::TableSetColumnIndex(6);
			imguiOverlayTextMono("%u", lod->decodedsize);
		}
		ImGui::EndTable();
	}
}

static void imguiOverlayDiagnosticRow(const char *stage, const char *result, const char *detail)
{
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	ImGui::TextUnformatted(stage);
	ImGui::TableSetColumnIndex(1);
	ImGui::TextUnformatted(result);
	ImGui::TableSetColumnIndex(2);
	ImGui::TextWrapped("%s", detail);
}

static void imguiOverlayDrawTextureRoutingDiagnostics(s32 textureMod, s32 modelFileNum,
		u16 localTexId, u16 portTexId)
{
	const u16 engineTexId = portTexId != localTexId ? portTexId : localTexId;
	struct modTextureResolveInfo resolution;
	modTextureResolveFileDetailed(textureMod, modelFileNum, engineTexId, &resolution);
	const bool hasExtTex = extTexModelHasEntryForTexid((s16)modelFileNum, localTexId);
	const bool hasRomTexture = imguiOverlayHasRomTexture(engineTexId);
	struct modeldefEditorWorkspaceInfo workspace;
	const bool workspaceMatches = modeldefEditorWorkspaceGetInfo(&workspace)
		&& workspace.fileid == imguiOverlayEncodeFileId(textureMod, modelFileNum);
	const bool workspaceTexture = workspaceMatches
		&& modeldefEditorWorkspaceFindTexture(engineTexId) != NULL;
	const bool probeMatches = g_ImGuiOverlayEngineProbeAttempted
		&& g_ImGuiOverlayEngineProbeModelFileNum == modelFileNum
		&& g_ImGuiOverlayEngineProbeTexId == engineTexId;
	struct GfxTextureDebugInfo submitted;
	const bool gpuImported = probeMatches && gfx_get_submitted_debug_texture(&submitted);
	char detail[256];

	ImGui::SeparatorText("Texture Routing Diagnostics");
	if (ImGui::BeginTable("Texture routing diagnostics", 3,
			ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter)) {
		ImGui::TableSetupColumn("Stage", ImGuiTableColumnFlags_WidthFixed, 108.0f);
		ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthFixed, 76.0f);
		ImGui::TableSetupColumn("Detail", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableHeadersRow();

		snprintf(detail, sizeof(detail), "local 0x%04x -> engine 0x%04x%s",
			localTexId, engineTexId, engineTexId != localTexId ? " via texMap" : " (identity)");
		imguiOverlayDiagnosticRow("ID mapping", "ok", detail);

		snprintf(detail, sizeof(detail), "model 0x%04x, local 0x%04x%s",
			modelFileNum, localTexId, hasExtTex ? "; PNG-first path wins" : "; native path continues");
		imguiOverlayDiagnosticRow("ext_tex", hasExtTex ? "override" : "none", detail);

		for (s32 attemptIndex = 0; attemptIndex < resolution.attemptCount; ++attemptIndex) {
			const struct modTextureResolveAttempt *attempt = &resolution.attempts[attemptIndex];
			snprintf(detail, sizeof(detail), "%s%s", attempt->name,
				attempt->fileNum > 0 ? "" : " (not in mod filetable)");
			imguiOverlayDiagnosticRow(attemptIndex == 0 ? "Native lookup" : "", attempt->fileNum > 0 ? "hit" : "miss", detail);
		}
		if (resolution.attemptCount == 0) {
			imguiOverlayDiagnosticRow("Native lookup", "skipped", "invalid mod/model context");
		}

		if (resolution.fileNum > 0) {
			struct romdatafileslotinfo slotInfo;
			const bool hasSlot = romdataGetFileSlotInfo(textureMod, resolution.fileNum, &slotInfo);
			const s32 source = hasSlot && slotInfo.source != 0 ? slotInfo.source
				: hasSlot ? slotInfo.configuredSource : 0;
			snprintf(detail, sizeof(detail), "slot 0x%04x, local 0x%04x, source %s, %u bytes%s",
				resolution.fileNum, resolution.resolvedLocalId,
				hasSlot ? imguiOverlayFileSourceName(source) : "unknown",
				hasSlot ? slotInfo.size : 0,
				hasSlot && slotInfo.size > 4096 ? "; exceeds 4096-byte texture staging buffer" : "");
			imguiOverlayDiagnosticRow("Payload",
				hasSlot && slotInfo.size > 4096 ? "oversized" : "mod file", detail);
		} else if (hasRomTexture) {
			snprintf(detail, sizeof(detail), "g_Textures[0x%04x], %u compressed bytes",
				engineTexId, g_Textures[engineTexId + 1].dataoffset - g_Textures[engineTexId].dataoffset);
			imguiOverlayDiagnosticRow("Payload", "ROM bank", detail);
		} else {
			imguiOverlayDiagnosticRow("Payload", "missing", "no mod filetable match and no vanilla ROM texture span");
		}

		snprintf(detail, sizeof(detail), "%s%s", workspaceMatches ? "selected model loaded" : "selected model not loaded",
			workspaceMatches ? (workspaceTexture ? "; texture decoded in workspace pool" : "; texture absent from workspace pool") : "");
		imguiOverlayDiagnosticRow("Workspace", workspaceTexture ? "resident" : workspaceMatches ? "absent" : "not loaded", detail);

		imguiOverlayDiagnosticRow("CPU decode",
			!probeMatches ? "not run" : g_ImGuiOverlayEngineProbeDecoded ? "ok" : "failed",
			!probeMatches ? "click Load through engine" : g_ImGuiOverlayEngineProbeDecoded
				? "struct tex created and texture-only GDL queued" : "texLoad produced no matching struct tex");

		if (gpuImported) {
			snprintf(detail, sizeof(detail), "GL texture %u; type %u, model 0x%04x, texture 0x%04x",
				submitted.texture_id, submitted.type, submitted.id, submitted.texnum);
			imguiOverlayDiagnosticRow("Fast3D import", "ok", detail);
		} else {
			imguiOverlayDiagnosticRow("Fast3D import", probeMatches && g_ImGuiOverlayEngineProbeDecoded ? "pending" : "not run",
				probeMatches && g_ImGuiOverlayEngineProbeDecoded ? "waiting for the next renderer frame" : "CPU decode has not queued a texture GDL");
		}
		ImGui::EndTable();
	}
}

static float imguiOverlayWrapTextureCoord(float value, float size)
{
	if (size <= 0.0f) return 0.0f;
	value = fmodf(value, size);
	return value < 0.0f ? value + size : value;
}

static void imguiOverlayDrawTextureUvOverlay(const ImVec2 &imageMin, const ImVec2 &imageSize,
		s32 modelFileNum, u16 localTexId, u16 portTexId, s32 width, s32 height)
{
	if (!g_ImGuiOverlayShowTextureUvOverlay
			|| g_ImGuiOverlayTextureUsageModelFileNum != modelFileNum
			|| g_ImGuiOverlayTextureUsageLocalId != localTexId
			|| g_ImGuiOverlayTextureUsagePortId != portTexId
			|| width <= 0 || height <= 0) {
		return;
	}

	ImDrawList *drawList = ImGui::GetWindowDrawList();
	drawList->PushClipRect(imageMin, ImVec2(imageMin.x + imageSize.x, imageMin.y + imageSize.y), true);
	for (s32 triangleIndex = 0; triangleIndex < g_ImGuiOverlayTextureTriangleCount; ++triangleIndex) {
		const struct modeldefTextureTriangle *triangle = &g_ImGuiOverlayTextureTriangles[triangleIndex];
		ImVec2 points[3];
		for (s32 vertex = 0; vertex < 3; ++vertex) {
			float s = triangle->s[vertex] / 32.0f;
			float t = triangle->t[vertex] / 32.0f;
			if (g_ImGuiOverlayWrapTextureUvs) {
				s = imguiOverlayWrapTextureCoord(s, width);
				t = imguiOverlayWrapTextureCoord(t, height);
			}
			if (!g_ImGuiOverlayRenderedTextureFlipY) {
				t = height - t;
			}
			points[vertex].x = imageMin.x + s / width * imageSize.x;
			points[vertex].y = imageMin.y + t / height * imageSize.y;
		}
		const ImU32 colour = triangle->listtype == 1
			? IM_COL32(80, 210, 255, 230) : IM_COL32(255, 210, 40, 230);
		drawList->AddPolyline(points, 3, colour, ImDrawFlags_Closed, 1.5f);
	}
	drawList->PopClipRect();
}

static void imguiOverlayScanTextureUsage(s32 textureMod, s32 modelFileNum,
		u16 localTexId, u16 portTexId)
{
	const s32 encodedFileNum = imguiOverlayEncodeFileId(textureMod, modelFileNum);
	g_ImGuiOverlayTextureUsageCount = modeldefInspectTextureUsage(encodedFileNum,
		localTexId, portTexId, g_ImGuiOverlayTextureUsage,
		ARRAYCOUNT(g_ImGuiOverlayTextureUsage), &g_ImGuiOverlayTextureUsageTotal,
		g_ImGuiOverlayTextureTriangles, ARRAYCOUNT(g_ImGuiOverlayTextureTriangles),
		&g_ImGuiOverlayTextureTriangleCount, &g_ImGuiOverlayTextureTriangleTotal);
	g_ImGuiOverlayTextureUsageModelFileNum = modelFileNum;
	g_ImGuiOverlayTextureUsageLocalId = localTexId;
	g_ImGuiOverlayTextureUsagePortId = portTexId;
}

static void imguiOverlayDrawRenderedTexturePreview(s32 textureMod, s32 modelFileNum,
		u16 localTexId, u16 portTexId, s32 textureFileNum)
{
	struct GfxTextureDebugInfo info;
	ImGui::SeparatorText("Engine Rendered Preview");
	const u16 engineTexId = portTexId != localTexId ? portTexId : localTexId;
	const bool hasTextureFile = textureFileNum > 0;
	const bool hasRomTexture = imguiOverlayHasRomTexture(engineTexId);
	const bool canEngineLoad = hasTextureFile || hasRomTexture;
	ImGui::BeginDisabled(!canEngineLoad);
	if (ImGui::Button("Load through engine")) {
		if (imguiOverlayRequestEngineTexture(textureMod, modelFileNum, textureFileNum, engineTexId)) {
			imguiOverlayScanTextureUsage(textureMod, modelFileNum, localTexId, portTexId);
		}
	}
	ImGui::EndDisabled();
	if (!canEngineLoad && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
		ImGui::SetTooltip("No mod texture payload or ROM texture-bank entry exists for this ID.");
	}
	if (g_ImGuiOverlayEngineProbeModelFileNum == modelFileNum
			&& g_ImGuiOverlayEngineProbeTexId == engineTexId) {
		ImGui::SameLine();
		ImGui::TextDisabled(g_ImGuiOverlayEngineProbeDecoded
			? "private engine probe active" : "private engine probe failed to decode");
	}
	if (g_ImGuiOverlayEngineProbeMetadataValid
			&& g_ImGuiOverlayEngineProbeModelFileNum == modelFileNum
			&& g_ImGuiOverlayEngineProbeTexId == engineTexId) {
		if (g_ImGuiOverlayEngineProbeHeaderAvailable) {
			ImGui::Text("Native header: 0x%02x, %s, header LOD count %u",
				g_ImGuiOverlayEngineProbeHeader,
				(g_ImGuiOverlayEngineProbeHeader & 0x40) ? "zlib" : "native compression",
				g_ImGuiOverlayEngineProbeHeader & 0x3f);
		} else {
			ImGui::TextUnformatted("Native header: ROM texture bank (decoded metadata below)");
		}
		ImGui::Text("Decoded: %ux%u %s (GBI format %u, depth %u)",
			g_ImGuiOverlayEngineProbeWidth, g_ImGuiOverlayEngineProbeHeight,
			g_ImGuiOverlayEngineProbeHeaderAvailable
				? imguiOverlayTextureFormatName(g_ImGuiOverlayEngineProbeNativeFormat) : "engine native",
			g_ImGuiOverlayEngineProbeFormat, g_ImGuiOverlayEngineProbeDepth);
		if (g_ImGuiOverlayEngineProbeHeaderAvailable) {
			ImGui::Text("PD format code: 0x%02x", g_ImGuiOverlayEngineProbeNativeFormat);
		}
		ImGui::Text("LOD: %u, embedded LOD data: %s; palette: %u entries, LUT mode %u",
			g_ImGuiOverlayEngineProbeLodCount,
			g_ImGuiOverlayEngineProbeHasLodData ? "yes" : "no",
			g_ImGuiOverlayEngineProbePaletteCount, g_ImGuiOverlayEngineProbeLutMode);
		if (g_ImGuiOverlayEngineProbeHeaderAvailable) {
			ImGui::Text("Bytes: compressed %u, decoded pool payload %u",
				g_ImGuiOverlayEngineProbeCompressedSize, g_ImGuiOverlayEngineProbeDecodedSize);
		} else {
			ImGui::Text("Bytes: decoded pool payload %u", g_ImGuiOverlayEngineProbeDecodedSize);
		}
		imguiOverlayDrawWorkspaceLods(engineTexId);
		imguiOverlayDrawWorkspacePalette(engineTexId);
	}

	const bool privateProbeMatches = g_ImGuiOverlayEngineProbeAttempted
		&& g_ImGuiOverlayEngineProbeModelFileNum == modelFileNum
		&& g_ImGuiOverlayEngineProbeTexId == engineTexId;
	const bool hasRenderedTexture = privateProbeMatches && g_ImGuiOverlayEngineProbeDecoded
		? gfx_get_submitted_debug_texture(&info)
		: imguiOverlayFindRenderedTexture(modelFileNum, localTexId, portTexId, &info);
	if (!hasRenderedTexture) {
		if (privateProbeMatches && !g_ImGuiOverlayEngineProbeDecoded) {
			ImGui::TextDisabled("CPU texture load/decode failed.");
		} else if (privateProbeMatches) {
			ImGui::TextDisabled("CPU decode succeeded; waiting for Fast3D import.");
		} else {
			ImGui::TextDisabled("Not imported this frame. Load it above or keep the model visible.");
		}
		return;
	}
	if (!g_ImGuiOverlayRenderedTexturePixels.empty()
			&& (g_ImGuiOverlayRenderedPixelsModelFileNum != info.id
				|| g_ImGuiOverlayRenderedPixelsTexId != (s32)info.texnum)) {
		imguiOverlayClearRenderedPixels();
	}

	GLint previousBinding = 0;
	GLint width = 0;
	GLint height = 0;
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousBinding);
	glBindTexture(GL_TEXTURE_2D, info.texture_id);
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
	glBindTexture(GL_TEXTURE_2D, previousBinding);

	if (width <= 0 || height <= 0) {
		ImGui::TextDisabled("Renderer cache entry has no uploaded image.");
		return;
	}

	ImGui::Text("type %u, model 0x%04x, tex 0x%04x, GL %u, %dx%d",
		info.type, info.id, info.texnum, info.texture_id, width, height);
	const char *selectedModelName = romdataFileGetSlotName(textureMod, modelFileNum);
	ImGui::SeparatorText("Compare Engine Output");
	ImGui::TextDisabled("Raw RGBA A/B comparison; operands must have matching dimensions.");
	if (g_ImGuiOverlayReferenceTexturePixels.empty()) {
		ImGui::TextDisabled("Reference A: not set");
	} else {
		ImGui::Text("Reference A: %s | texture 0x%04x | %ux%u",
			g_ImGuiOverlayReferenceModelName, g_ImGuiOverlayReferenceTexId,
			g_ImGuiOverlayReferencePixelsWidth, g_ImGuiOverlayReferencePixelsHeight);
	}
	ImGui::Text("Current B: %s | local 0x%04x | engine 0x%04x | %dx%d",
		selectedModelName ? selectedModelName : "unknown model", localTexId, info.texnum, width, height);
	if (ImGui::Button("Set current as reference A")) {
		imguiOverlayPinRenderedReference(&info, modelFileNum, localTexId, selectedModelName, width, height);
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(g_ImGuiOverlayReferenceTexturePixels.empty());
	if (ImGui::Button("Compare A with current B")) {
		imguiOverlayCaptureRenderedPixels(&info, width, height);
		imguiOverlayCompareNativeTextures();
	}
	ImGui::EndDisabled();
	if (!g_ImGuiOverlayReferenceTexturePixels.empty()) {
		ImGui::SameLine();
		if (ImGui::SmallButton("Clear A")) {
			g_ImGuiOverlayReferenceTexturePixels.clear();
			g_ImGuiOverlayReferencePixelsWidth = 0;
			g_ImGuiOverlayReferencePixelsHeight = 0;
			g_ImGuiOverlayReferenceModelFileNum = -1;
			g_ImGuiOverlayReferenceTexId = -1;
			g_ImGuiOverlayReferenceModelName[0] = '\0';
			g_ImGuiOverlayNativeCompareValid = false;
		}
	}
	if (!g_ImGuiOverlayReferenceTexturePixels.empty()
			&& (g_ImGuiOverlayReferencePixelsWidth != (u32)width
				|| g_ImGuiOverlayReferencePixelsHeight != (u32)height)) {
		ImGui::Text("Cannot compare pixels: A is %ux%u, B is %dx%d",
			g_ImGuiOverlayReferencePixelsWidth, g_ImGuiOverlayReferencePixelsHeight, width, height);
	} else if (g_ImGuiOverlayNativeCompareValid) {
		const u64 pixelCount = (u64)g_ImGuiOverlayRenderedPixelsWidth * g_ImGuiOverlayRenderedPixelsHeight;
		const double meanDelta = pixelCount > 0
			? (double)g_ImGuiOverlayNativeCompareChannelDelta / (double)(pixelCount * 4) : 0.0;
		ImGui::Text("A/B result: %llu / %llu pixels differ (%.2f%%); mean delta %.3f, max %u",
			(unsigned long long)g_ImGuiOverlayNativeCompareDifferentPixels,
			(unsigned long long)pixelCount,
			pixelCount > 0 ? 100.0 * g_ImGuiOverlayNativeCompareDifferentPixels / pixelCount : 0.0,
			meanDelta, g_ImGuiOverlayNativeCompareMaxDelta);
	}
	if (ImGui::Button("Capture B pixels for hover inspection")) {
		imguiOverlayCaptureRenderedPixels(&info, width, height);
	}
	ImGui::SameLine();
	if (ImGui::Button("Export current B PNG")) {
		if (imguiOverlayCaptureRenderedPixels(&info, width, height)) {
			imguiOverlayExportTexturePng(selectedModelName, localTexId,
				g_ImGuiOverlayRenderedTexturePixels.data(), width, height, "B");
		}
	}
	if (!g_ImGuiOverlayReferenceTexturePixels.empty()) {
		ImGui::SameLine();
		if (ImGui::Button("Export reference A PNG")) {
			imguiOverlayExportTexturePng(g_ImGuiOverlayReferenceModelName,
				g_ImGuiOverlayReferenceTexId, g_ImGuiOverlayReferenceTexturePixels.data(),
				g_ImGuiOverlayReferencePixelsWidth, g_ImGuiOverlayReferencePixelsHeight, "A");
		}
	}
	if (g_ImGuiOverlayTextureExportStatus[0]) {
		ImGui::TextWrapped("%s", g_ImGuiOverlayTextureExportStatus);
	}
	ImGui::SetNextItemWidth(140.0f);
	ImGui::SliderInt("Rendered zoom", &g_ImGuiOverlayRenderedTextureZoom, 1, 16, "%dx");
	ImGui::SameLine();
	if (ImGui::Checkbox("Flip Y", &g_ImGuiOverlayRenderedTextureFlipY)) {
		g_ImGuiOverlayTextureCompareValid = false;
	}
	ImGui::Checkbox("UV overlay", &g_ImGuiOverlayShowTextureUvOverlay);
	ImGui::SameLine();
	ImGui::Checkbox("Wrap UVs", &g_ImGuiOverlayWrapTextureUvs);
	const bool usageMatches = g_ImGuiOverlayTextureUsageModelFileNum == modelFileNum
		&& g_ImGuiOverlayTextureUsageLocalId == localTexId
		&& g_ImGuiOverlayTextureUsagePortId == portTexId;
	if (!usageMatches) {
		ImGui::TextDisabled("UV overlay: model usage has not been scanned.");
	} else if (g_ImGuiOverlayTextureTriangleCount <= 0) {
		ImGui::TextDisabled("UV overlay: no safely attributed triangles found (%d references).",
			g_ImGuiOverlayTextureUsageTotal);
	} else if (g_ImGuiOverlayShowTextureUvOverlay) {
		ImGui::TextDisabled("UV overlay: opaque yellow, translucent cyan; wrapping normalizes each vertex.");
	}

	const ImVec2 imageSize((float)width * g_ImGuiOverlayRenderedTextureZoom,
		(float)height * g_ImGuiOverlayRenderedTextureZoom);
	if (ImGui::BeginChild("Rendered texture preview", ImVec2(0.0f, ImMin(imageSize.y + 12.0f, 520.0f)),
			ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
		const ImVec2 uv0 = g_ImGuiOverlayRenderedTextureFlipY ? ImVec2(0.0f, 1.0f) : ImVec2(0.0f, 0.0f);
		const ImVec2 uv1 = g_ImGuiOverlayRenderedTextureFlipY ? ImVec2(1.0f, 0.0f) : ImVec2(1.0f, 1.0f);
		ImGui::Image(ImTextureRef((ImTextureID)info.texture_id), imageSize, uv0, uv1);
		imguiOverlayDrawTextureUvOverlay(ImGui::GetItemRectMin(), imageSize,
			modelFileNum, localTexId, portTexId, width, height);
		if (ImGui::IsItemHovered() && !g_ImGuiOverlayRenderedTexturePixels.empty()) {
			const ImVec2 imageMin = ImGui::GetItemRectMin();
			const ImVec2 mousePos = ImGui::GetIO().MousePos;
			const u32 x = ImMin((u32)((mousePos.x - imageMin.x) * width / imageSize.x), (u32)width - 1);
			const u32 y = ImMin((u32)((mousePos.y - imageMin.y) * height / imageSize.y), (u32)height - 1);
			const u32 storedY = g_ImGuiOverlayRenderedTextureFlipY ? height - 1 - y : y;
			const u8 *pixel = &g_ImGuiOverlayRenderedTexturePixels[(storedY * width + x) * 4];
			ImGui::SetTooltip("(%u, %u)\nRGBA %u, %u, %u, %u\n#%02X%02X%02X%02X",
				x, y, pixel[0], pixel[1], pixel[2], pixel[3], pixel[0], pixel[1], pixel[2], pixel[3]);
		}
	}
	ImGui::EndChild();

	if (g_ImGuiOverlayTexturePreviewPixels && !g_ImGuiOverlayRenderedTexturePixels.empty()) {
		ImGui::SeparatorText("PNG Pipeline Check");
		if (ImGui::Button("Compare source PNG with engine output")) {
			imguiOverlayCompareTexturePixels();
		}
		if (g_ImGuiOverlayTexturePreviewWidth != g_ImGuiOverlayRenderedPixelsWidth
				|| g_ImGuiOverlayTexturePreviewHeight != g_ImGuiOverlayRenderedPixelsHeight) {
			ImGui::Text("Dimension mismatch: source %ux%u, rendered %ux%u",
				g_ImGuiOverlayTexturePreviewWidth, g_ImGuiOverlayTexturePreviewHeight,
				g_ImGuiOverlayRenderedPixelsWidth, g_ImGuiOverlayRenderedPixelsHeight);
		} else if (g_ImGuiOverlayTextureCompareValid) {
			const u64 pixelCount = (u64)g_ImGuiOverlayRenderedPixelsWidth * g_ImGuiOverlayRenderedPixelsHeight;
			const double meanDelta = pixelCount > 0
				? (double)g_ImGuiOverlayTextureCompareChannelDelta / (double)(pixelCount * 4) : 0.0;
			ImGui::Text("Different pixels: %llu / %llu (%.2f%%)",
				(unsigned long long)g_ImGuiOverlayTextureCompareDifferentPixels,
				(unsigned long long)pixelCount,
				pixelCount > 0 ? 100.0 * g_ImGuiOverlayTextureCompareDifferentPixels / pixelCount : 0.0);
			ImGui::Text("Channel delta: mean %.3f, max %u", meanDelta, g_ImGuiOverlayTextureCompareMaxDelta);
		}
	}
}

static void imguiOverlayDrawTextureUsage(s32 textureMod, s32 modelFileNum, u16 localTexId, u16 portTexId)
{
	ImGui::SeparatorText("Model GDL Usage");
	if (ImGui::Button("Scan model GDL usage")) {
		imguiOverlayScanTextureUsage(textureMod, modelFileNum, localTexId, portTexId);
	}

	if (g_ImGuiOverlayTextureUsageModelFileNum != modelFileNum
			|| g_ImGuiOverlayTextureUsageLocalId != localTexId
			|| g_ImGuiOverlayTextureUsagePortId != portTexId) {
		ImGui::TextDisabled("Scan the selected model for pre-expansion texture bindings.");
		return;
	}

	ImGui::Text("References: %d total, %d shown; triangles: %d total, %d shown",
		g_ImGuiOverlayTextureUsageTotal, g_ImGuiOverlayTextureUsageCount,
		g_ImGuiOverlayTextureTriangleTotal, g_ImGuiOverlayTextureTriangleCount);
	ImGui::TextDisabled("UV bounds cover all vertices owned by the matching node; raw S/T use 5 fractional bits.");
	if (g_ImGuiOverlayTextureUsageCount <= 0) {
		return;
	}

	if (ImGui::BeginTable("Model texture usage", 7,
			ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY,
			ImVec2(0.0f, 240.0f))) {
		ImGui::TableSetupColumn("Node", ImGuiTableColumnFlags_WidthFixed, 72.0f);
		ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 50.0f);
		ImGui::TableSetupColumn("List", ImGuiTableColumnFlags_WidthFixed, 42.0f);
		ImGui::TableSetupColumn("Cmd", ImGuiTableColumnFlags_WidthFixed, 48.0f);
		ImGui::TableSetupColumn("Slot/ID", ImGuiTableColumnFlags_WidthFixed, 70.0f);
		ImGui::TableSetupColumn("Vertices", ImGuiTableColumnFlags_WidthFixed, 58.0f);
		ImGui::TableSetupColumn("Node UV envelope", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableHeadersRow();

		for (s32 index = 0; index < g_ImGuiOverlayTextureUsageCount; ++index) {
			const struct modeldefTextureUsage *usage = &g_ImGuiOverlayTextureUsage[index];
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			imguiOverlayTextMono("+0x%04x", usage->nodeoffset);
			ImGui::TableSetColumnIndex(1);
			imguiOverlayTextMono("0x%02x", usage->nodetype & 0xff);
			ImGui::TableSetColumnIndex(2);
			ImGui::TextUnformatted(usage->listtype == 0 ? "opa" : usage->listtype == 1 ? "xlu" : "other");
			ImGui::TableSetColumnIndex(3);
			imguiOverlayTextMono("%u", usage->commandindex);
			ImGui::TableSetColumnIndex(4);
			imguiOverlayTextMono("%u/%03x", usage->textureslot, usage->textureid);
			ImGui::TableSetColumnIndex(5);
			imguiOverlayTextMono("%d", usage->numvertices);
			ImGui::TableSetColumnIndex(6);
			if (usage->numvertices > 0) {
				ImGui::Text("S %.2f..%.2f, T %.2f..%.2f",
					usage->minS / 32.0f, usage->maxS / 32.0f,
					usage->minT / 32.0f, usage->maxT / 32.0f);
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("raw S %d..%d\nraw T %d..%d",
						usage->minS, usage->maxS, usage->minT, usage->maxT);
				}
			} else {
				ImGui::TextDisabled("unavailable");
			}
		}
		ImGui::EndTable();
	}
}

// --- off-screen texture access for the skin match panel -----------------
// Texture ids a model uses, read from the modeldef rather than from what the
// renderer happened to draw this frame. Mod-local ids are mapped to their port
// ids, which is what the draw stamps and what the sidecars key on.
s32 imguiOverlayModelTextureIds(s32 fileid, u16 *out, s32 max)
{
	struct modeldefTextureUsage usages[512];
	s32 total = 0;
	const s32 textureMod = MOD_FILEID_MOD(fileid);
	const s32 count = modeldefInspectTextureUsage(fileid, 0xffff, 0xffff, usages, ARRAYCOUNT(usages), &total, NULL, 0, NULL, NULL);
	s32 n = 0;

	for (s32 i = 0; i < count && n < max; i++) {
		u16 id = usages[i].textureid;
		// the renderer's gate (modeldefRemapOneTexnumSlot): a model that
		// ships its own PNG for this id is served by ext_tex and is never
		// sent to the mod-wide port slot for it. Without the gate here the
		// panel listed Catherine's 0db5/0db6 as port 0x1012/0x1013, which
		// is where mod_fojo's texmap parks the Mikado heads' JPN textures,
		// and probed a frock. Her ruling (2026-09-28): Mikado's textures are
		// not associated with Catherine's head in any way.
		if (textureMod >= 0 && !extTexModelHasEntryForTexid((s16)MOD_FILEID_RAW(fileid), (s32)id)) {
			const u16 port = modTexMapLookup(textureMod, id);
			if (port != 0xffff && port != 0) id = port;
		}
		bool seen = false;
		for (s32 k = 0; k < n; k++) if (out[k] == id) { seen = true; break; }
		if (!seen) out[n++] = id;
	}

	return n;
}

// Get a GL texture for (model, texture id) whether or not the model is on
// screen: what the renderer drew this frame if it did, otherwise the private
// engine probe (texLoad into the probe pool, a one-texture display list the
// renderer runs next frame). The probe goes through texWriteLoadToTmemAddr
// with g_TexCurrentModelFileNum set, so it is stamped with the model's file
// number and skin match measures it exactly as a live draw. One probe lives at
// a time and the result is a frame late; callers just ask again.
bool imguiOverlayProbeModelTexture(s32 fileid, u16 texId, struct GfxTextureDebugInfo *out)
{
	const s32 raw = MOD_FILEID_RAW(fileid);
	s32 textureMod = MOD_FILEID_MOD(fileid);

	if (imguiOverlayFindRenderedTexture(raw, texId, texId, out)) {
		return true;
	}

	if (g_ImGuiOverlayEngineProbeModelFileNum == raw && g_ImGuiOverlayEngineProbeTexId == texId) {
		if (g_ImGuiOverlayEngineProbeDecoded && gfx_get_submitted_debug_texture(out)) {
			return true;
		}
		if (g_ImGuiOverlayEngineProbeAttempted) {
			return false; // in flight, or failed - do not spam the pool
		}
	}

	if (textureMod < 0) {
		textureMod = g_ModNum >= 0 ? g_ModNum : 0;
	}

	u16 resolvedLocal = texId;
	char name[128] = { 0 };
	const s32 textureFileNum = raw > 0 ? modTextureResolveFile(textureMod, raw, texId, &resolvedLocal, name, sizeof(name)) : 0;
	if (textureFileNum <= 0 && !imguiOverlayHasRomTexture(texId)) {
		return false;
	}

	imguiOverlayRequestEngineTexture(textureMod, raw, textureFileNum, texId);
	return false;
}

static void imguiOverlayDrawTexturesPanel(void)
{
	const s32 currentTextureMod = g_TexModNum;
	const s32 currentModelFileNum = g_TexCurrentModelFileNum & 0xffff;
	s32 textureMod = currentTextureMod;
	s32 modelFileNum = currentModelFileNum;
	const char *modelName = NULL;

	if (g_ImGuiOverlayTextureModelMod >= 0 && g_ImGuiOverlayTextureModelFileNum > 0) {
		textureMod = g_ImGuiOverlayTextureModelMod;
		modelFileNum = g_ImGuiOverlayTextureModelFileNum;
	}
	if (textureMod >= 0 && modelFileNum > 0
			&& (g_ImGuiOverlayScannedTextureModelMod != textureMod
				|| g_ImGuiOverlayScannedTextureModelFileNum != modelFileNum)) {
		gfx_submit_debug_texture_gdl(NULL);
		if (g_ImGuiOverlayTextureProbeData) {
			gfx_forget_debug_texture_data(g_ImGuiOverlayTextureProbeData);
			g_ImGuiOverlayTextureProbeData = NULL;
		}
		imguiOverlayClearTexturePreview();
		imguiOverlayClearRenderedPixels();
		g_ImGuiOverlayEngineProbeMetadataValid = false;
		g_ImGuiOverlayEngineProbeAttempted = false;
		g_ImGuiOverlayEngineProbeDecoded = false;
		g_ImGuiOverlayEngineProbeModelFileNum = -1;
		g_ImGuiOverlayEngineProbeTexId = -1;
		g_ImGuiOverlayTextureProbeId = 0;
		modeldefEditorWorkspaceUnload();
		imguiOverlayScanModelTextureIds(textureMod, modelFileNum);
	}

	if (textureMod >= 0 && modelFileNum > 0) {
		modelName = romdataFileGetSlotName(textureMod, modelFileNum);
	}
	const char *textureDirName = imguiOverlayModelTextureDirName(modelName);

	ImGui::SeparatorText("Current Texture Context");
	ImGui::Text("Runtime texture mod: %d", currentTextureMod);
	ImGui::Text("Runtime model file: 0x%04x", currentModelFileNum);
	ImGui::Text("Probe texture mod: %d", textureMod);
	ImGui::Text("Probe model file: 0x%04x", modelFileNum);
	ImGui::Text("Model name: %s", modelName ? modelName : "none");
	ImGui::Text("Texture dir: %s", textureDirName ? textureDirName : "none");
	ImGui::Text("Mod texMap entries: %d", modTexMapGetCount(textureMod));

	imguiOverlayDrawTextureModelSearch(currentTextureMod, currentModelFileNum);
	if (textureMod >= 0 && modelFileNum > 0) {
		imguiOverlayDrawModelWorkspace(textureMod, modelFileNum);
	}

	ImGui::SeparatorText("Texture ID Probe");
	ImGui::SetNextItemWidth(110.0f);
	ImGui::InputInt("Local/GDL texture ID", &g_ImGuiOverlayTextureProbeId, 1, 16, ImGuiInputTextFlags_CharsHexadecimal);
	if (g_ImGuiOverlayTextureProbeId < 0) {
		g_ImGuiOverlayTextureProbeId = 0;
	}
	if (g_ImGuiOverlayTextureProbeId > 0xffff) {
		g_ImGuiOverlayTextureProbeId = 0xffff;
	}

	const u16 localTexId = (u16)g_ImGuiOverlayTextureProbeId;
	const u16 portTexId = textureMod >= 0 ? modTexMapLookup(textureMod, localTexId) : 0xffff;
	const u16 reverseLocalTexId = textureMod >= 0 ? modTexMapReverseLookup(textureMod, localTexId) : 0xffff;
	const bool hasProbeId = g_ImGuiOverlayTextureProbeId > 0;
	const bool localMapped = hasProbeId && textureMod >= 0 && portTexId != localTexId;
	const bool reverseMapped = hasProbeId && textureMod >= 0 && reverseLocalTexId != 0xffff;
	const bool hasModelExtTex = modelFileNum > 0 && hasProbeId
		&& extTexModelHasEntryForTexid((s16)modelFileNum, localTexId);
	const u16 engineTexId = localMapped ? portTexId : localTexId;
	u16 resolvedLocalId = engineTexId;
	char resolvedTextureName[128] = { 0 };
	const s32 textureFileNum = modelFileNum > 0 && hasProbeId
		? modTextureResolveFile(textureMod, modelFileNum, engineTexId,
			&resolvedLocalId, resolvedTextureName, sizeof(resolvedTextureName))
		: 0;
	const bool hasTextureFile = textureFileNum > 0;
	ImGui::Text("local -> port: %s", !hasProbeId ? "enter texture ID" : localMapped ? "mapped" : "unmapped");
	if (localMapped) {
		ImGui::SameLine();
		imguiOverlayTextMono("0x%04x", portTexId);
	}
	ImGui::Text("port -> local: %s", !hasProbeId ? "enter texture ID" : reverseMapped ? "mapped" : "unmapped");
	if (reverseMapped) {
		ImGui::SameLine();
		imguiOverlayTextMono("0x%04x", reverseLocalTexId);
	}

	if (modelFileNum > 0 && hasProbeId) {
		const s8 owner = extTexGetOwnerMod(1, (u16)modelFileNum, localTexId);
		u16 width = 0;
		u16 height = 0;
		const u8 hasDimensions = extTexGetDimensions(1, (u16)modelFileNum, localTexId, &width, &height);
		const bool hasRomTexture = imguiOverlayHasRomTexture(engineTexId);
		ImGui::Text("texture source: %s", hasTextureFile ? "mod filetable" : hasRomTexture ? "ROM texture bank" : "missing");
		if (textureFileNum > 0) {
			ImGui::SameLine();
			ImGui::Text("file 0x%04x", textureFileNum);
			ImGui::Text("resolved path: %s", resolvedTextureName);
			ImGui::Text("engine ID 0x%04x -> file local ID 0x%04x", engineTexId, resolvedLocalId);
		} else if (hasRomTexture) {
			ImGui::Text("engine ID 0x%04x, ROM bytes %u", engineTexId,
				g_Textures[engineTexId + 1].dataoffset - g_Textures[engineTexId].dataoffset);
		}
		ImGui::Text("ext_tex model entry: %s", hasModelExtTex ? "yes" : "no");
		ImGui::Text("ext_tex owner mod: %d", owner);
		if (hasDimensions) {
			ImGui::Text("ext_tex dimensions: %ux%u", width, height);
		} else {
			ImGui::TextUnformatted("ext_tex dimensions: unavailable");
		}
	} else if (modelFileNum > 0) {
		ImGui::TextUnformatted("texture source: enter texture ID");
		ImGui::TextUnformatted("ext_tex model entry: enter texture ID");
	}
	if (modelFileNum > 0 && hasProbeId) {
		imguiOverlayDrawTextureRoutingDiagnostics(textureMod, modelFileNum, localTexId, portTexId);
	}
	imguiOverlayDrawTexturePreview(modelFileNum, localTexId, hasModelExtTex);
	if (modelFileNum > 0 && hasProbeId) {
		imguiOverlayDrawRenderedTexturePreview(textureMod, modelFileNum, localTexId, portTexId, textureFileNum);
		imguiOverlayDrawTextureUsage(textureMod, modelFileNum, localTexId, portTexId);
	}

	imguiOverlayDrawModelTextureFiles(textureMod, modelFileNum, textureDirName);

	ImGui::SeparatorText("Authoring Checks");
	ImGui::BulletText("Use GDL runtime texture IDs for textureId, .bin names, and texMap keys.");
	ImGui::BulletText("Do not use texconfig ptr_raw except when debugging ROM texture-bank layout.");
	ImGui::BulletText("Prefer per-model texture paths: textures/<ModelName>/<localTexId>.bin.");
	ImGui::BulletText("PNG previews use model-scoped ext_tex ownership, nearest-neighbor sampling, and GL_UNPACK_ALIGNMENT=1.");
	ImGui::BulletText("Rendered snapshots read the exact Fast3D cache texture; comparison isolates decode/upload differences from UV placement.");

	ImGui::SeparatorText("Screenshot Alignment Plan");
	ImGui::TextWrapped("First compare source and rendered pixels. If they match, continue with screenshot crops and diagnostic X/Y offsets before changing UV code.");
}

// Runs after the overlay has rendered, for the same reason as the Lua requests:
// the game frame is finished and the next has not started.
static void imguiOverlayRunReloadStageRequest(void)
{
	if (g_ImGuiReloadStagePending) {
		g_ImGuiReloadStagePending = false;
		imguiOverlayReloadStage();
	}
}

// The skin match panel takes its chr as an argument and re-latches it from the
// focus chr first, so it gets a wrapper rather than a special case in the loop.
static void imguiOverlayDrawSkinMatchPanel(void)
{
	if (g_ImGuiOverlaySkinChr && !imguiOverlayChrIsCurrent(g_ImGuiOverlaySkinChr)) {
		g_ImGuiOverlaySkinChr = NULL;
	}
	// a fresh focus (Show in Characters) also latches, so either menu item works
	if (g_ImGuiOverlayFocusChr && imguiOverlayChrIsCurrent(g_ImGuiOverlayFocusChr)) {
		g_ImGuiOverlaySkinChr = g_ImGuiOverlayFocusChr;
	}

	imguiSkinMatchDrawPanel(g_ImGuiOverlaySkinChr);
}

// ---------------------------------------------------------------------------
// Head Fit. One head on one body: where its y offset and its neck scale come
// from (bodyGetHeadFitBreakdown, so this can not disagree with the engine),
// a live adjustment on top, and a way to fold the adjustment into the table
// in memory and take it away as modconfig lines. The latch, the re-bake and
// the fold are body.c's (game/headfit.h); the console's headfit verb drives
// the same ones. Nothing here writes a file.

static const char *const g_ImGuiHeadFitTypeNames[8] = {
	"default", "female", "femaleguard", "maian", "cass", "mrblonde", "GE male", "GE female",
};

static const char *const g_ImGuiHeadFitPathNames[4] = {
	"vanilla table", "GE pair: neck loops", "entry numbers: neck loops", "GE on Maian: vanilla table",
};

static bool imguiHeadFitIndexOk(s32 index)
{
	return index >= 0 && index < g_NumHeadsAndBodies;
}

static void imguiHeadFitDropChr(void)
{
	g_ImGuiHeadFitChr = NULL;
	g_ImGuiHeadFitChrnum = -1;
}

// the chrnum is pinned for the reason the Proportions latch pins it: a slot
// pointer outlives the chr that was in it
static void imguiHeadFitTakeChr(struct chrdata *chr)
{
	if (chr && imguiOverlayChrIsCurrent(chr)) {
		g_ImGuiHeadFitChr = chr;
		g_ImGuiHeadFitChrnum = (s32)chr->chrnum;
	}
}

static void imguiHeadFitEntryLine(const char *what, s32 index)
{
	const char *name = modGetNameForHeadBodyIndex(index);
	const s32 type = g_HeadsAndBodies[index].type;

	ImGui::Text("%s %d  %s  file 0x%x  type %d %s", what, index, name ? name : "(no name)",
			(u32)g_HeadsAndBodies[index].filenum, type, g_ImGuiHeadFitTypeNames[type & 7]);
}

static void imguiHeadFitTouch(s32 index, s32 bit)
{
	g_ImGuiHeadFitTouched[index] |= bit;
}

// the lines for one entry: 1 rimy, 2 scale, 4 collary
static void imguiHeadFitWriteEntry(std::string &out, s32 index, s32 bits)
{
	char line[192];
	const char *name;

	if (!imguiHeadFitIndexOk(index) || bits == 0) {
		return;
	}

	name = modGetNameForHeadBodyIndex(index);

	snprintf(line, sizeof(line), "# %s %d %s (file 0x%x)\n", (bits & 4) ? "body" : "head", index,
			name ? name : "(no name)", (u32)g_HeadsAndBodies[index].filenum);
	out += line;

	if ((bits & 1) && g_HeadsAndBodies[index].hasrimy) {
		snprintf(line, sizeof(line), "rimy %d\n", (s32)g_HeadsAndBodies[index].rimy);
		out += line;
	}

	if (bits & 2) {
		snprintf(line, sizeof(line), "scale %.4f\n", g_HeadsAndBodies[index].scale);
		out += line;
	}

	if ((bits & 4) && g_HeadsAndBodies[index].hascollary) {
		snprintf(line, sizeof(line), "collary %d\n", (s32)g_HeadsAndBodies[index].collary);
		out += line;
	}
}

static void imguiHeadFitDrawSeed(const char *label, f32 *seed, f32 def)
{
	ImGui::PushID(label);
	ImGui::SetNextItemWidth(180.0f);
	ImGui::SliderFloat(label, seed, 0.50f, 1.50f, "%.3f");
	ImGui::SameLine();

	if (ImGui::SmallButton("reset")) {
		*seed = def;
	}

	ImGui::PopID();
}

static void imguiOverlayDrawHeadFitPanel(void)
{
	s32 headnum = -1;
	s32 bodynum = -1;
	struct headfitbreakdown fit;
	bool pair = false;

	if (g_ImGuiHeadFitChr && !(imguiOverlayChrIsCurrent(g_ImGuiHeadFitChr)
			&& (s32)g_ImGuiHeadFitChr->chrnum == g_ImGuiHeadFitChrnum)) {
		imguiHeadFitDropChr();
	}

	// ---- which pair
	ImGui::RadioButton("Menu model", &g_ImGuiHeadFitSource, 0);
	ImGui::SameLine();
	ImGui::RadioButton("Chr", &g_ImGuiHeadFitSource, 1);
	ImGui::SameLine();
	ImGui::RadioButton("Numbers", &g_ImGuiHeadFitSource, 2);

	if (g_ImGuiHeadFitSource == 0) {
		s32 menu = -1;

		for (s32 i = 0; i < MAX_PLAYERS && menu < 0; i++) {
			if (bodyHeadFitMenuPair(i, &headnum, &bodynum)) {
				menu = i;
			}
		}

		if (menu >= 0) {
			ImGui::TextDisabled("player %d's menu model", menu + 1);
		} else {
			headnum = bodynum = -1;
			ImGui::TextDisabled("no menu is showing a character");
		}
	} else if (g_ImGuiHeadFitSource == 1) {
		struct chrdata *self = (g_Vars.currentplayer && g_Vars.currentplayer->prop)
			? g_Vars.currentplayer->prop->chr
			: NULL;
		struct chrdata *chr = g_ImGuiHeadFitChr ? g_ImGuiHeadFitChr : self;

		if (chr && imguiOverlayChrIsCurrent(chr)) {
			headnum = (s32)chr->headnum;
			bodynum = (s32)chr->bodynum;

			if (g_ImGuiHeadFitChr) {
				ImGui::TextDisabled("chr 0x%04x", (u32)(u16)chr->chrnum);
				ImGui::SameLine();

				if (ImGui::SmallButton("use me")) {
					imguiHeadFitDropChr();
				}
			} else {
				ImGui::TextDisabled("you (right-click a character in Entities for someone else)");
			}
		} else {
			ImGui::TextDisabled("no live player");
		}
	} else {
		ImGui::SetNextItemWidth(110.0f);
		ImGui::InputInt("head", &g_ImGuiHeadFitTypedHead);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(110.0f);
		ImGui::InputInt("body", &g_ImGuiHeadFitTypedBody);

		headnum = g_ImGuiHeadFitTypedHead;
		bodynum = g_ImGuiHeadFitTypedBody;
	}

	if (imguiHeadFitIndexOk(headnum) && imguiHeadFitIndexOk(bodynum)) {
		imguiHeadFitEntryLine("head", headnum);
		imguiHeadFitEntryLine("body", bodynum);
		pair = bodyGetHeadFitBreakdown(headnum, bodynum, &fit) != 0;

		if (!pair) {
			ImGui::TextDisabled("not a pair: head 0, or the body carries its own head");
		}
	} else if (headnum >= 0 || bodynum >= 0) {
		ImGui::TextDisabled("head %d / body %d: out of range (0..%d)", headnum, bodynum, g_NumHeadsAndBodies - 1);
	}

	if (pair) {
		const bool maian = !fit.hasrim || !fit.hascollar;

		// ---- where the numbers come from
		ImGui::SeparatorText("Breakdown");
		ImGui::Text("path: %s", g_ImGuiHeadFitPathNames[fit.path & 3]);
		ImGui::Text("offset %d = base %d + rim %d + collar %d + jpn %d + yoffset %d + debug %d",
				fit.offset, fit.base, fit.rimterm, fit.collarterm, fit.jpn, fit.yoffset, fit.debugoffset);

		if (maian) {
			ImGui::TextDisabled("neck loops: a Maian has no constants");
		} else {
			ImGui::Text("rim %d (%s)  collar %d (%s)",
					fit.rim, fit.rimisentry ? "rimy" : "type",
					fit.collar, fit.collarisentry ? "collary" : "type");
		}

		ImGui::Text("scale %.4f = entry %.4f x pair %.4f x debug %.4f",
				fit.scale, fit.entryscale, fit.pairscale, fit.debugscale);

		// ---- the live adjustment
		ImGui::SeparatorText("Adjust");

		if (!fit.latched && g_HeadFitDebugHeadnum >= 0) {
			ImGui::TextDisabled("latched: head %d on body %d. Moving a slider here puts that one back.",
					g_HeadFitDebugHeadnum, g_HeadFitDebugBodynum);
		}

		s32 offset = fit.latched ? g_HeadFitDebugOffset : 0;
		f32 scale = fit.latched ? g_HeadFitDebugScale : 1.0f;
		bool offsetchanged = false;
		bool scalechanged = false;

		if (ImGui::Button("-##hfo")) {
			offset--;
			offsetchanged = true;
		}

		ImGui::SameLine();
		ImGui::SetNextItemWidth(200.0f);

		if (ImGui::SliderInt("##hfoffset", &offset, -200, 200)) {
			offsetchanged = true;
		}

		ImGui::SameLine();

		if (ImGui::Button("+##hfo")) {
			offset++;
			offsetchanged = true;
		}

		ImGui::SameLine();
		ImGui::TextUnformatted("Offset");

		if (ImGui::Button("-##hfs")) {
			scale -= 0.005f;
			scalechanged = true;
		}

		ImGui::SameLine();
		ImGui::SetNextItemWidth(200.0f);

		if (ImGui::SliderFloat("##hfscale", &scale, 0.50f, 1.50f, "%.3f")) {
			scalechanged = true;
		}

		ImGui::SameLine();

		if (ImGui::Button("+##hfs")) {
			scale += 0.005f;
			scalechanged = true;
		}

		ImGui::SameLine();
		ImGui::TextUnformatted("Scale");

		// latching a different pair releases the old one and re-bakes it
		if ((offsetchanged || scalechanged) && bodyHeadFitLatch(headnum, bodynum)) {
			if (offsetchanged) {
				bodyHeadFitSetOffset(offset);
			}

			if (scalechanged) {
				bodyHeadFitSetScale(scale < 0.05f ? 0.05f : scale);
			}

			bodyGetHeadFitBreakdown(headnum, bodynum, &fit);
		}

		ImGui::BeginDisabled(g_HeadFitDebugHeadnum < 0);

		if (ImGui::Button("Release")) {
			bodyHeadFitRelease();
			bodyGetHeadFitBreakdown(headnum, bodynum, &fit);
		}

		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("Drop the adjustment. The heads go back to what the table says.");
		}

		ImGui::EndDisabled();

		// ---- fold it into the table in memory
		ImGui::SeparatorText("Apply to entry (this session)");
		ImGui::RadioButton("head rimy", &g_ImGuiHeadFitSide, HEADFITSIDE_HEAD);
		ImGui::SameLine();
		ImGui::RadioButton("body collary", &g_ImGuiHeadFitSide, HEADFITSIDE_BODY);
		ImGui::SameLine();

		const bool canoffset = fit.latched && fit.debugoffset != 0 && !maian;

		ImGui::BeginDisabled(!canoffset);

		if (ImGui::Button("Apply offset")) {
			if (bodyHeadFitApplyOffset(g_ImGuiHeadFitSide)) {
				if (g_ImGuiHeadFitSide == HEADFITSIDE_HEAD) {
					imguiHeadFitTouch(headnum, 1);
				} else {
					imguiHeadFitTouch(bodynum, 4);
				}

				g_ImGuiHeadFitStatus[0] = '\0';
			} else {
				snprintf(g_ImGuiHeadFitStatus, sizeof(g_ImGuiHeadFitStatus),
						"not applied: the number would leave -1000..1000");
			}
		}

		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			if (maian) {
				ImGui::SetTooltip("A Maian has no neck loop constant to read a number against.");
			} else if (!canoffset) {
				ImGui::SetTooltip("Nothing to apply: move Offset first.");
			} else {
				ImGui::SetTooltip("Writes %s in memory so this pair reads the same with Offset back at 0.\n"
						"Every other pair this %s is in moves by the same amount.\n"
						"An entry with no number gets one; the pair then reads the neck loops, not the vanilla table.",
						g_ImGuiHeadFitSide == HEADFITSIDE_HEAD ? "the head's rimy" : "the body's collary",
						g_ImGuiHeadFitSide == HEADFITSIDE_HEAD ? "head" : "body");
			}
		}

		ImGui::EndDisabled();

		const bool canscale = fit.latched && fit.debugscale != 1.0f;

		ImGui::BeginDisabled(!canscale);

		if (ImGui::Button("Apply scale to head (every body)")) {
			if (bodyHeadFitApplyScale()) {
				imguiHeadFitTouch(headnum, 2);
			}
		}

		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("Multiplies the head entry's scale by the Scale slider, in memory.\n"
					"That is this head on every body, not this pair.");
		}

		ImGui::EndDisabled();

		if (g_ImGuiHeadFitStatus[0]) {
			ImGui::TextDisabled("%s", g_ImGuiHeadFitStatus);
		}

		// ---- take it away
		const s32 headbits = (g_HeadsAndBodies[headnum].hasrimy ? 1 : 0)
			| (g_ImGuiHeadFitTouched.count(headnum) ? (g_ImGuiHeadFitTouched[headnum] & 2) : 0);
		const s32 bodybits = g_HeadsAndBodies[bodynum].hascollary ? 4 : 0;

		ImGui::BeginDisabled(headbits == 0 && bodybits == 0);

		if (ImGui::Button("Copy as modconfig")) {
			std::string out;

			imguiHeadFitWriteEntry(out, headnum, headbits);
			imguiHeadFitWriteEntry(out, bodynum, bodybits);
			ImGui::SetClipboardText(out.c_str());
		}

		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("This pair's rimy / collary (and scale, if applied here) as lines for\n"
					"the two HeadsAndBodies blocks. Nothing is saved until they are pasted in.");
		}

		ImGui::EndDisabled();
		ImGui::SameLine();
	}

	ImGui::BeginDisabled(g_ImGuiHeadFitTouched.empty());

	char copyall[48];
	snprintf(copyall, sizeof(copyall), "Copy all applied (%d)###hfcopyall", (s32)g_ImGuiHeadFitTouched.size());

	if (ImGui::Button(copyall)) {
		std::string out;

		for (std::map<s32, s32>::const_iterator it = g_ImGuiHeadFitTouched.begin(); it != g_ImGuiHeadFitTouched.end(); ++it) {
			imguiHeadFitWriteEntry(out, it->first, it->second & 3);
			imguiHeadFitWriteEntry(out, it->first, it->second & 4);
		}

		ImGui::SetClipboardText(out.c_str());
	}

	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
		ImGui::SetTooltip("Every entry an Apply button here has written since the game started.");
	}

	ImGui::EndDisabled();

	// ---- the family scales: every GE / PD pair at once
	ImGui::SeparatorText("Family scale (all pairs)");
	imguiHeadFitDrawSeed("GE head on PD body", &g_HeadFitScaleGeOnPd, g_ImGuiHeadFitSeedGeOnPd);
	imguiHeadFitDrawSeed("PD head on GE body", &g_HeadFitScalePdOnGe, g_ImGuiHeadFitSeedPdOnGe);

	if (ImGui::Button("Copy seeds")) {
		char buf[192];

		snprintf(buf, sizeof(buf), "# head fit family scales (no modconfig key yet)\n"
				"# GE head on PD body: %.3f\n# PD head on GE body: %.3f\n",
				g_HeadFitScaleGeOnPd, g_HeadFitScalePdOnGe);
		ImGui::SetClipboardText(buf);
	}
}

// Monsterfy. Head fit's Offset used to do this by accident (the re-bake walked
// on from the head into the body); body.c keeps it as a mutator of its own.
// Separate from Head Fit on purpose: it moves the body, not the head.
static void imguiOverlayDrawMonsterfyPanel(void)
{
	s32 bodynum = -1;

	ImGui::RadioButton("Chr", &g_ImGuiMonsterfySource, 0);
	ImGui::SameLine();
	ImGui::RadioButton("Body number", &g_ImGuiMonsterfySource, 1);

	if (g_ImGuiMonsterfySource == 0) {
		struct chrdata *self = (g_Vars.currentplayer && g_Vars.currentplayer->prop)
			? g_Vars.currentplayer->prop->chr
			: NULL;
		struct chrdata *chr = (g_ImGuiHeadFitChr && imguiOverlayChrIsCurrent(g_ImGuiHeadFitChr)
				&& (s32)g_ImGuiHeadFitChr->chrnum == g_ImGuiHeadFitChrnum)
			? g_ImGuiHeadFitChr : self;

		if (chr && imguiOverlayChrIsCurrent(chr)) {
			bodynum = (s32)chr->bodynum;
			ImGui::TextDisabled(chr == self ? "you (Head Fit's chr when it has one)" : "Head Fit's chr 0x%04x",
					(u32)(u16)chr->chrnum);
		} else {
			ImGui::TextDisabled("no live player");
		}
	} else {
		ImGui::SetNextItemWidth(110.0f);
		ImGui::InputInt("body", &g_ImGuiMonsterfyTypedBody);
		bodynum = g_ImGuiMonsterfyTypedBody;
	}

	if (!imguiHeadFitIndexOk(bodynum)) {
		ImGui::TextDisabled("no body");
		return;
	}

	imguiHeadFitEntryLine("body", bodynum);

	if (g_HeadsAndBodies[bodynum].unk00_01) {
		ImGui::TextDisabled("this body carries its own head: nothing to leave out, left alone");
		return;
	}

	s32 amount = bodyMonsterfyGet(bodynum);

	ImGui::SetNextItemWidth(-1.0f);

	if (ImGui::SliderInt("##monsterfy", &amount, -400, 400, "Monsterfy %d")) {
		bodyMonsterfySet(bodynum, amount);
	}

	if (ImGui::Button("Reset this body")) {
		bodyMonsterfySet(bodynum, 0);
	}

	ImGui::SameLine();

	if (ImGui::Button("Reset all")) {
		bodyMonsterfyClearAll();
	}

	ImGui::TextWrapped("Every part of the body, its head left out, slides along its own joint's y."
			" The body model is shared: every chr wearing this body changes with it."
			" Gone at the next stage load.");
}

static const struct fojosWindow g_FojosModloaderWindows[] = {
	{  40, "Assets",      "Fojo Assets",      &g_ImGuiOverlayShowAssets,      imguiOverlayDrawAssetsPanel,      620.0f, 560.0f, 0.5f, 0.20f, NULL, kFojoDev  },
	{  50, "Textures",    "Fojo Textures",    &g_ImGuiOverlayShowTextures,    imguiOverlayDrawTexturesPanel,    520.0f, 620.0f, 1.0f, 0.25f, NULL, kFojoDev  },
	{  60, "SkinMatch",   "Fojo Skin Match",  &g_ImGuiOverlayShowSkinMatch,   imguiOverlayDrawSkinMatchPanel,   760.0f, 640.0f, 1.0f, 0.50f, NULL, kFojoDev  },
	{  65, "HeadFit",     "Fojo Head Fit",    &g_ImGuiOverlayShowHeadFit,     imguiOverlayDrawHeadFitPanel,     470.0f, 520.0f, 1.0f, 0.55f, NULL, kFojoDev  },
	{  66, "Monsterfy",   "Fojo Monsterfy",   &g_ImGuiOverlayShowMonsterfy,   imguiOverlayDrawMonsterfyPanel,   380.0f, 220.0f, 1.0f, 0.75f, NULL, kFojoDev  },
	{ 220, "Import",      "Fojo Import",      &g_ImGuiOverlayShowImport,      imguiOverlayDrawImportPanel,      460.0f, 260.0f, 0.5f, 0.65f, NULL, kFojoDev  },
};
static void imguiOverlayCmdReloadStage(void) { g_ImGuiReloadStagePending = true; }
static void imguiOverlayCmdImport(void)
{
	g_ImGuiOverlayShowImport = true;
	imguiOverlayBringFlagToCurrentWorkspace(&g_ImGuiOverlayShowImport);
}

static const struct fojosCommand g_FojosModloaderCommands[] = {
	{ 170, "Import geometry",          imguiOverlayCmdImport },
	{ 180, "Reload stage geometry",    imguiOverlayCmdReloadStage },
};

static void fojosModloaderRuntimeStage(void)
{
	ImGui::Text("Active mod: %d", g_ModNum);
}

// romdataFileGetName reads fileSlots[g_ModNum] and rejects anything at or
// past ROMDATA_MAX_FILES, so a stage setup id now that it carries an owner
// tag (bit 24) failed its range check and the Stage panel read "unregistered"
// for every modded stage. Ask the owner's row directly.
static const char *fojosModloaderFileName(s32 fileid)
{
	const s32 owner = MOD_FILEID_MOD(fileid);
	return romdataFileGetSlotName(owner >= 0 ? owner : g_ModNum, MOD_FILEID_RAW(fileid));
}

static const char *fojosModloaderHeadBodyName(s32 index)
{
	return modGetNameForHeadBodyIndex(index);
}

static void fojosModloaderSkinMatchChr(struct chrdata *chr)
{
	g_ImGuiOverlaySkinChr = chr;
	g_ImGuiOverlayShowSkinMatch = true;
}

// Skin Match takes the chr but is not opened: if the window is up it
// follows, if it is closed it stays closed.
static void fojosModloaderChrFocused(struct chrdata *chr)
{
	g_ImGuiOverlaySkinChr = chr;
	imguiHeadFitTakeChr(chr);
}

static void fojosModloaderHeadFitChr(struct chrdata *chr)
{
	imguiHeadFitTakeChr(chr);
	g_ImGuiHeadFitSource = 1;
	fojosOpenWindow("HeadFit", true);
}

// a file dropped on the game window lands in the Import panel
static bool fojosModloaderTakeDrop(const char *path)
{
	snprintf(g_ImGuiImportPath, sizeof(g_ImGuiImportPath), "%s", path);
	g_ImGuiImportKind = 0;
	g_ImGuiImportResult[0] = '\0';
	fojosOpenWindow("Import", true);
	return true;
}

static void fojosModloaderShutdown(void)
{
	modeldefEditorWorkspaceUnload();
	imguiOverlayClearTexturePreview();
	imguiOverlayClearRenderedPixels();
}

// ---------------------------------------------------------------------------
// The asset drive in the bar: # files, / stages, % textures. The shell's
// refs and the drive's are the same five fields; a pad is a pad in both.
// ---------------------------------------------------------------------------

static struct assetref fojosModloaderAssetRef(const struct fojosRef *ref)
{
	static_assert(FOJOS_REF_PAD == ASSET_DRIVE_PAD, "the shell and the asset drive must agree on what a pad ref is");
	struct assetref out;
	out.drive = ref->drive;
	out.owner = ref->owner;
	out.id = ref->id;
	out.sub = ref->sub;
	out.via = ref->via;
	return out;
}

static struct fojosRef fojosModloaderShellRef(const struct assetref *ref)
{
	struct fojosRef out;
	out.drive = ref->drive;
	out.owner = ref->owner;
	out.id = ref->id;
	out.sub = ref->sub;
	out.via = ref->via;
	return out;
}

static const char *fojosModloaderPadName(s32 stagenum, s32 padnum)
{
	struct assetref ref;
	memset(&ref, 0, sizeof(ref));
	ref.drive = ASSET_DRIVE_PAD;
	ref.owner = -1;
	ref.id = stagenum;
	ref.sub = padnum;
	ref.via = -1;
	return assetName(&ref);
}

static const char *fojosModloaderPadSymbol(s32 stagenum, s32 padnum)
{
	struct assetref ref;
	memset(&ref, 0, sizeof(ref));
	ref.drive = ASSET_DRIVE_PAD;
	ref.owner = -1;
	ref.id = stagenum;
	ref.sub = padnum;
	ref.via = -1;
	return assetPadSymbolName(&ref);
}

static s32 g_FojosModloaderFileCorpus = -1;
static s32 g_FojosModloaderStageCorpus = -1;
static s32 g_FojosModloaderTexCorpus = -1;

static const char *fojosModloaderOwnerLabel(s8 owner)
{
	return owner == ASSET_OWNER_VANILLA ? "vanilla" : (owner >= 0 && owner < 64 && g_ModNames[owner][0]) ? g_ModNames[owner] : "?";
}

// One visitor for the three corpora. The bar's sigils map onto drives
// (# file:, / stage:, % tex:) before this is ever called; the drive layer
// never sees a sigil.
static s32 fojosModloaderBarVisit(const struct assetref *ref, const char *name, void *vctx)
{
	const struct fojosModloaderBarCtx *ctx = (const struct fojosModloaderBarCtx *)vctx;
	char detail[32];
	s32 score;

	if (ctx->wanted >= 0) {
		const s32 number = ref->drive == ASSET_DRIVE_TEX ? ref->sub : ref->id;

		if (number != ctx->wanted) {
			return 1;
		}

		score = 1000;
	} else if (!fojosBarFuzzy(name, ctx->q, &score)) {
		return 1;
	}

	switch (ref->drive) {
	case ASSET_DRIVE_FILE:
		snprintf(detail, sizeof(detail), "file %d  %s", ref->id, fojosModloaderOwnerLabel(ref->owner));
		break;
	case ASSET_DRIVE_STAGE:
		snprintf(detail, sizeof(detail), "stage 0x%02x  %s", ref->id, fojosModloaderOwnerLabel(ref->owner));
		break;
	case ASSET_DRIVE_TEX:
		if (ref->owner == ASSET_OWNER_VANILLA) {
			snprintf(detail, sizeof(detail), "tex %d  vanilla", ref->id);
		} else {
			snprintf(detail, sizeof(detail), "port %d  %s", ref->sub, fojosModloaderOwnerLabel(ref->owner));
		}
		break;
	default:
		detail[0] = '\0';
		break;
	}

	const struct fojosRef shellref = fojosModloaderShellRef(ref);
	fojosBarEmit(ctx->corpus, score, name, detail, &shellref);
	return 1;
}

static void fojosModloaderBarSearch(const char *q, s32 corpus)
{
	// "#3412" / "%3412" / "/32" mean that number, not a name containing it
	bool numeric = q[0] != '\0';

	for (const char *c = q; *c; ++c) {
		if (*c < '0' || *c > '9') {
			numeric = false;
			break;
		}
	}

	struct fojosModloaderBarCtx ctx;
	ctx.q = q;
	ctx.corpus = corpus;
	ctx.wanted = numeric ? atoi(q) : -1;
	assetEnumerate(corpus == g_FojosModloaderFileCorpus ? "file:/"
			: corpus == g_FojosModloaderStageCorpus ? "stage:/" : "tex:/",
			fojosModloaderBarVisit, &ctx);
}

// the Stage panel shows the running stage; there is no row to scroll to
// yet, so this opens the panel and leaves the path in the log
static void fojosModloaderBarOpenStage(const struct fojosRef *ref, const char *label)
{
	if (ref->drive == ASSET_DRIVE_STAGE) {
		const struct assetref aref = fojosModloaderAssetRef(ref);
		char path[64];
		assetFormat(&aref, path, sizeof(path));
		sysLogPrintf(LOG_NOTE, "IMGUI: bar -> %s", path);
		fojosOpenWindow("Stage", true);
	}
}

// the probe wants the engine-side number: the texnum for vanilla, the
// assigned port id for a mod texture - which is what ref.sub carries
static void fojosModloaderBarOpenTexture(const struct fojosRef *ref, const char *label)
{
	if (ref->drive == ASSET_DRIVE_TEX) {
		imguiOverlayFocusTextureId(ref->sub);
		imguiOverlayBringFlagToCurrentWorkspace(&g_ImGuiOverlayShowTextures);
	}
}

// open Assets on the right mod with the slot table already filtered to
// the name, which is where you were going to end up anyway. A vanilla
// file is in every mod's row, so the selected mod is left alone.
static void fojosModloaderBarOpenFile(const struct fojosRef *ref, const char *label)
{
	if (ref->drive == ASSET_DRIVE_FILE) {
		if (ref->owner >= 0) {
			g_ImGuiOverlaySlotMod = ref->owner;
		}
		snprintf(g_ImGuiOverlaySlotFilter.InputBuf,
				sizeof(g_ImGuiOverlaySlotFilter.InputBuf), "%s", label);
		g_ImGuiOverlaySlotFilter.Build();
		fojosOpenWindow("Assets", true);
	}
}

static const struct fojosBarCorpus g_FojosModloaderFileCorpusDef = { '#', fojosModloaderBarSearch, fojosModloaderBarOpenFile };
static const struct fojosBarCorpus g_FojosModloaderStageCorpusDef = { '/', fojosModloaderBarSearch, fojosModloaderBarOpenStage };
static const struct fojosBarCorpus g_FojosModloaderTexCorpusDef = { '%', fojosModloaderBarSearch, fojosModloaderBarOpenTexture };

// what the debugger shows for the modloader
void fojosModloaderRegister(void)
{
	fojosSetPadNamer(fojosModloaderPadName, fojosModloaderPadSymbol);
	g_FojosModloaderFileCorpus = fojosRegisterBarCorpus(&g_FojosModloaderFileCorpusDef);
	g_FojosModloaderStageCorpus = fojosRegisterBarCorpus(&g_FojosModloaderStageCorpusDef);
	g_FojosModloaderTexCorpus = fojosRegisterBarCorpus(&g_FojosModloaderTexCorpusDef);
	fojosSetHeadBodyNamer(fojosModloaderHeadBodyName);
	fojosSetFileNamer(fojosModloaderFileName);
	fojosRegisterSection("Runtime/stage", fojosModloaderRuntimeStage);
	fojosRegisterChrAction("Skin match this chr", fojosModloaderSkinMatchChr);
	fojosRegisterChrAction("Head fit this chr", fojosModloaderHeadFitChr);
	g_ImGuiHeadFitSeedGeOnPd = g_HeadFitScaleGeOnPd;
	g_ImGuiHeadFitSeedPdOnGe = g_HeadFitScalePdOnGe;
	fojosRegisterChrFocus(fojosModloaderChrFocused);
	fojosRegisterDropHandler(fojosModloaderTakeDrop);
	fojosRegisterShutdown(fojosModloaderShutdown);
	for (size_t i = 0; i < sizeof(g_FojosModloaderWindows) / sizeof(g_FojosModloaderWindows[0]); ++i) {
		fojosRegisterWindow(&g_FojosModloaderWindows[i]);
	}
	for (size_t i = 0; i < sizeof(g_FojosModloaderCommands) / sizeof(g_FojosModloaderCommands[0]); ++i) {
		fojosRegisterCommand(&g_FojosModloaderCommands[i]);
	}
	fojosRegisterAfterRender(imguiOverlayRunReloadStageRequest);
}
