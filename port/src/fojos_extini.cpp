// fojOS for the save system and the profiler: Saves, Profiler, flush saves.
// Registered through fojos.h; the shell is imgui_overlay.cpp.

#include "fojos_internal.h"

static bool g_ImGuiOverlayShowProfiler = false;
static bool g_ImGuiOverlayShowSaves = false;

// The flush is asked for while the panel draws and done once the overlay has
// rendered, between two game frames - a pak write has no business running
// half way through a draw list.
static bool g_ImGuiSavesFlushPending = false;
static char g_ImGuiSavesResult[512];
static bool g_ImGuiSavesResultOk = true;

static f32 imguiOverlayCyclesToMs(u32 cycles)
{
	return (f32)((double)cycles * 1000.0 / (double)OS_CPU_COUNTER);
}

static f32 imguiOverlayProfileSpanMs(const struct profileframerecord *record,
		enum profilemarkerslot start, enum profilemarkerslot end)
{
	const u32 mask = (1 << start) | (1 << end);
	if ((record->markermask & mask) != mask) {
		return 0.0f;
	}

	return imguiOverlayCyclesToMs(record->markers[end] - record->markers[start]);
}

static void imguiOverlayDrawProfilerGraph(f32 *frameTimes, s32 count, f32 maxMs)
{
	const f32 graphHeight = 150.0f;
	const f32 graphWidth = ImGui::GetContentRegionAvail().x;
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImVec2 size(graphWidth > 1.0f ? graphWidth : 1.0f, graphHeight);
	ImDrawList *drawList = ImGui::GetWindowDrawList();
	const f32 scaleMax = maxMs > 33.33f ? maxMs : 33.33f;
	const f32 barWidth = size.x / (f32)(count > 0 ? count : 1);
	const f32 line16 = origin.y + size.y - (16.6667f / scaleMax) * size.y;
	const f32 line33 = origin.y + size.y - (33.3333f / scaleMax) * size.y;

	drawList->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(12, 15, 18, 190));
	drawList->AddLine(ImVec2(origin.x, line16), ImVec2(origin.x + size.x, line16), IM_COL32(70, 160, 90, 150));
	drawList->AddLine(ImVec2(origin.x, line33), ImVec2(origin.x + size.x, line33), IM_COL32(200, 140, 55, 150));

	for (s32 i = 0; i < count; ++i) {
		const f32 value = frameTimes[i] > scaleMax ? scaleMax : frameTimes[i];
		const f32 height = (value / scaleMax) * size.y;
		const f32 x0 = origin.x + i * barWidth;
		const f32 x1 = origin.x + (i + 1) * barWidth - 1.0f;
		const f32 y0 = origin.y + size.y - height;
		const ImU32 colour = frameTimes[i] > 33.3333f ? IM_COL32(220, 80, 70, 230)
			: frameTimes[i] > 16.6667f ? IM_COL32(220, 170, 60, 230)
			: IM_COL32(85, 185, 115, 230);
		drawList->AddRectFilled(ImVec2(x0, y0), ImVec2(x1 > x0 ? x1 : x0 + 1.0f, origin.y + size.y), colour);
	}

	drawList->AddText(ImVec2(origin.x + 4.0f, line16 - 14.0f), IM_COL32(150, 220, 165, 220), "16.7 ms");
	drawList->AddText(ImVec2(origin.x + 4.0f, line33 - 14.0f), IM_COL32(235, 190, 120, 220), "33.3 ms");
	ImGui::Dummy(size);
}

static void imguiOverlayAddProfilerTopRow(const struct imguiOverlayProfilerTopRow *row)
{
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	ImGui::TextUnformatted(row->name);
	ImGui::TableSetColumnIndex(1);
	imguiOverlayTextMono("%6.3f", row->latest);
	ImGui::TableSetColumnIndex(2);
	imguiOverlayTextMono("%6.3f", row->avg);
	ImGui::TableSetColumnIndex(3);
	imguiOverlayTextMono("%6.3f", row->max);
	ImGui::TableSetColumnIndex(4);
	ImGui::ProgressBar(row->pct / 100.0f, ImVec2(-1.0f, 0.0f), "");
	ImGui::TableSetColumnIndex(5);
	imguiOverlayTextMono("%5.1f", row->pct);
}

static void imguiOverlayDrawProfilerPanel(void)
{
	struct profileframerecord record;
	struct profileframerecord latest;
	const s32 count = profileGetFrameHistoryCount();
	f32 frameTimes[PROFILE_HISTORY_LEN];
	f32 latestSpans[4] = { 0.0f };
	f32 sumSpans[4] = { 0.0f };
	f32 maxSpans[4] = { 0.0f };
	s32 spanCounts[4] = { 0 };
	f32 minMs = 0.0f;
	f32 maxMs = 0.0f;
	f32 sumMs = 0.0f;
	s32 valid = 0;

	if (count <= 0) {
		ImGui::TextUnformatted("Waiting for frame samples...");
		return;
	}

	for (s32 i = 0; i < count; ++i) {
		profileGetFrameHistoryRecord(i, &record);
		const f32 frameMs = record.diffframe60f * (1000.0f / 60.0f);
		const f32 spans[4] = {
			imguiOverlayProfileSpanMs(&record, PROFILE_SLOT_MAINTICK_START, PROFILE_SLOT_MAINTICK_END),
			imguiOverlayProfileSpanMs(&record, PROFILE_SLOT_AUDIOFRAME_START, PROFILE_SLOT_AUDIOFRAME_END),
			imguiOverlayProfileSpanMs(&record, PROFILE_SLOT_RSP_START, PROFILE_SLOT_RSP_END),
			imguiOverlayProfileSpanMs(&record, PROFILE_SLOT_RDP_START, PROFILE_SLOT_RDP_END),
		};
		frameTimes[i] = frameMs;
		if (valid == 0 || frameMs < minMs) {
			minMs = frameMs;
		}
		if (valid == 0 || frameMs > maxMs) {
			maxMs = frameMs;
		}
		sumMs += frameMs;
		valid++;

		for (s32 span = 0; span < 4; ++span) {
			if (spans[span] > 0.0f) {
				sumSpans[span] += spans[span];
				if (spanCounts[span] == 0 || spans[span] > maxSpans[span]) {
					maxSpans[span] = spans[span];
				}
				spanCounts[span]++;
			}
		}
	}

	profileGetFrameHistoryRecord(count - 1, &latest);
	const f32 avgMs = valid > 0 ? sumMs / valid : 0.0f;
	const f32 latestMs = latest.diffframe60f * (1000.0f / 60.0f);
	latestSpans[0] = imguiOverlayProfileSpanMs(&latest, PROFILE_SLOT_MAINTICK_START, PROFILE_SLOT_MAINTICK_END);
	latestSpans[1] = imguiOverlayProfileSpanMs(&latest, PROFILE_SLOT_AUDIOFRAME_START, PROFILE_SLOT_AUDIOFRAME_END);
	latestSpans[2] = imguiOverlayProfileSpanMs(&latest, PROFILE_SLOT_RSP_START, PROFILE_SLOT_RSP_END);
	latestSpans[3] = imguiOverlayProfileSpanMs(&latest, PROFILE_SLOT_RDP_START, PROFILE_SLOT_RDP_END);
	struct imguiOverlayProfilerTopRow topRows[] = {
		{ "main", latestSpans[0], spanCounts[0] ? sumSpans[0] / spanCounts[0] : 0.0f, maxSpans[0], latestMs > 0.0f ? latestSpans[0] * 100.0f / latestMs : 0.0f },
		{ "audio", latestSpans[1], spanCounts[1] ? sumSpans[1] / spanCounts[1] : 0.0f, maxSpans[1], latestMs > 0.0f ? latestSpans[1] * 100.0f / latestMs : 0.0f },
		{ "rsp", latestSpans[2], spanCounts[2] ? sumSpans[2] / spanCounts[2] : 0.0f, maxSpans[2], latestMs > 0.0f ? latestSpans[2] * 100.0f / latestMs : 0.0f },
		{ "rdp", latestSpans[3], spanCounts[3] ? sumSpans[3] / spanCounts[3] : 0.0f, maxSpans[3], latestMs > 0.0f ? latestSpans[3] * 100.0f / latestMs : 0.0f },
	};

	for (s32 pass = 0; pass < (s32)ARRAYCOUNT(topRows) - 1; ++pass) {
		for (s32 i = 0; i < (s32)ARRAYCOUNT(topRows) - 1 - pass; ++i) {
			if (topRows[i].latest < topRows[i + 1].latest) {
				struct imguiOverlayProfilerTopRow tmp = topRows[i];
				topRows[i] = topRows[i + 1];
				topRows[i + 1] = tmp;
			}
		}
	}

	ImGui::Text("pd top - frame %u  stage 0x%02x  samples %d/%d",
			latest.frame, (unsigned int)latest.stage, count, PROFILE_HISTORY_LEN);
	ImGui::Separator();
	if (ImGui::BeginTable("pd top header", 4, ImGuiTableFlags_SizingFixedFit)) {
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::Text("frame %6.2f ms", latestMs);
		ImGui::TableSetColumnIndex(1);
		ImGui::Text("avg %6.2f", avgMs);
		ImGui::TableSetColumnIndex(2);
		ImGui::Text("min %6.2f", minMs);
		ImGui::TableSetColumnIndex(3);
		ImGui::Text("max %6.2f", maxMs);
		ImGui::EndTable();
	}
	imguiOverlayDrawProfilerGraph(frameTimes, count, maxMs);

	if (ImGui::BeginTable("pd top", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerV)) {
		ImGui::TableSetupColumn("phase", ImGuiTableColumnFlags_WidthFixed, 70.0f);
		ImGui::TableSetupColumn("latest", ImGuiTableColumnFlags_WidthFixed, 72.0f);
		ImGui::TableSetupColumn("avg", ImGuiTableColumnFlags_WidthFixed, 72.0f);
		ImGui::TableSetupColumn("max", ImGuiTableColumnFlags_WidthFixed, 72.0f);
		ImGui::TableSetupColumn("load", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("%frame", ImGuiTableColumnFlags_WidthFixed, 58.0f);
		ImGui::TableHeadersRow();
		for (s32 i = 0; i < (s32)ARRAYCOUNT(topRows); ++i) {
			imguiOverlayAddProfilerTopRow(&topRows[i]);
		}
		ImGui::EndTable();
	}

	if (ImGui::BeginTable("pd counters", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter)) {
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::Text("rooms\n%d", latest.rooms);
		ImGui::TableSetColumnIndex(1);
		ImGui::Text("chrs\n%d", latest.chrs);
		ImGui::TableSetColumnIndex(2);
		ImGui::Text("props\n%d/%d", latest.onscreenprops, latest.maxprops);
		ImGui::TableSetColumnIndex(3);
		ImGui::Text("stage free\n%u KiB", latest.stagefree / 1024);
		ImGui::EndTable();
	}
	ImGui::TextDisabled("gfx pending: %u", latest.gfxpending);

	// zone profiler (port/src/prof.c): the inside of the main-tick span, per
	// zone and per seat, from the last complete frame
	if (ImGui::CollapsingHeader("Zones", ImGuiTreeNodeFlags_DefaultOpen)) {
		bool on = g_ProfOn != 0;
		if (ImGui::Checkbox("profile zones", &on)) {
			g_ProfOn = on ? 1 : 0;
		}
		if (const char *dump = profDumpPath()) {
			ImGui::SameLine();
			ImGui::TextDisabled("dumping to %s", dump);
		}
		if (g_ProfOn) {
			const struct profcell *cells = profLastFrame();
			const double tomsec = 1000.0 / (double)profTicksPerSecond();
			// which seat columns carry anything this frame
			bool seatused[PROF_SEATS] = { false };
			for (s32 z = 0; z < PROF_ZONE_COUNT; ++z) {
				for (s32 st = 0; st < PROF_SEATS; ++st) {
					const struct profcell *c = &cells[z * PROF_SEATS + st];
					if (c->calls || c->count) {
						seatused[st] = true;
					}
				}
			}
			s32 ncols = 1;
			for (s32 st = 0; st < PROF_SEATS; ++st) {
				if (seatused[st]) {
					ncols++;
				}
			}
			if (ImGui::BeginTable("pd zones", ncols, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_SizingFixedFit)) {
				ImGui::TableSetupColumn("zone");
				for (s32 st = 0; st < PROF_SEATS; ++st) {
					if (!seatused[st]) {
						continue;
					}
					char hdr[16];
					if (st == PROF_SEAT_NONE) {
						snprintf(hdr, sizeof(hdr), "frame");
					} else {
						snprintf(hdr, sizeof(hdr), "seat %d", st);
					}
					ImGui::TableSetupColumn(hdr);
				}
				ImGui::TableHeadersRow();
				for (s32 z = 0; z < PROF_ZONE_COUNT; ++z) {
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					ImGui::TextUnformatted(profZoneName(z));
					s32 col = 1;
					for (s32 st = 0; st < PROF_SEATS; ++st) {
						if (!seatused[st]) {
							continue;
						}
						ImGui::TableSetColumnIndex(col++);
						const struct profcell *c = &cells[z * PROF_SEATS + st];
						if (c->calls) {
							// self ms, inclusive ms when children exist, calls, count
							if (c->incl != c->self) {
								imguiOverlayTextMono("%.3f/%.3f", (double)c->self * tomsec, (double)c->incl * tomsec);
							} else {
								imguiOverlayTextMono("%.3f", (double)c->self * tomsec);
							}
							if (c->calls > 1) {
								ImGui::SameLine();
								imguiOverlayTextMonoDisabled("x%u", c->calls);
							}
							if (c->count) {
								ImGui::SameLine();
								ImGui::TextDisabled("n=%u", c->count);
							}
						} else if (c->count) {
							ImGui::TextDisabled("n=%u", c->count);
						} else {
							ImGui::TextDisabled("-");
						}
					}
				}
				ImGui::EndTable();
			}
			ImGui::TextDisabled("ms self/incl, xcalls, n=count. --profdump <path> streams every edge as .fxt");
		}
	}

	if (ImGui::CollapsingHeader("Markers")) {
		static const char *markerNames[PROFILE_MARKER_SLOT_COUNT] = {
			"main start", "main end", "audio start", "audio end",
			"rsp start", "rsp end", "rdp start", "rdp end",
		};

		for (s32 i = 0; i < PROFILE_MARKER_SLOT_COUNT; ++i) {
			if (latest.markermask & (1 << i)) {
				ImGui::Text("%s: 0x%08x", markerNames[i], latest.markers[i]);
			} else {
				ImGui::TextDisabled("%s: missing", markerNames[i]);
			}
		}
	}
}

static void imguiOverlaySlotCell(s32 slot, const char *name)
{
	if (slot > kFojoMaxPersistableSlot) {
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.8f, 0.35f, 1.0f));
		ImGui::Text("%d %s", slot, name ? name : "?");
		ImGui::PopStyleColor();

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Past the 7-bit save field. Only the name hash brings this back.");
		}
	} else {
		ImGui::Text("%d %s", slot, name ? name : "-");
	}
}

static void imguiOverlayDrawSavesPanel(void)
{
	s32 i;

	ImGui::SeparatorText("Queue");
	{
		u32 pending = saveQueueFramesPending();

		if (saveQueueIsDirty()) {
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.8f, 0.35f, 1.0f));
			ImGui::Text("dirty - waiting %u frames (deadline %u)", pending, saveQueueDeadlineFrames());
			ImGui::PopStyleColor();
		} else {
			ImGui::TextDisabled("clean");
		}

		ImGui::SameLine();
		ImGui::TextDisabled("| %u flushes this session", saveQueueFlushCount());
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Writes are marked, not performed, and committed on a frame\n"
				"that had budget to spare - or at the deadline if none does.");
	}

	ImGui::SeparatorText("Flush");

	if (ImGui::Button("Flush MP profile saves")) {
		g_ImGuiSavesFlushPending = true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Capture every player's current head and body as name hashes,\n"
				"write each pak-bound profile back to its slot, then write pd.ini.\n"
				"What a clean exit would do, without the exit.");
	}

	if (g_ImGuiSavesResult[0] != '\0') {
		if (g_ImGuiSavesResultOk) {
			ImGui::TextWrapped("%s", g_ImGuiSavesResult);
		} else {
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
			ImGui::TextWrapped("%s", g_ImGuiSavesResult);
			ImGui::PopStyleColor();
		}
	}

	ImGui::SeparatorText("Loaded saves");

	if (ImGui::BeginTable("FojoSaveSlots", 7,
			ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
		ImGui::TableSetupColumn("P");
		ImGui::TableSetupColumn("Name");
		ImGui::TableSetupColumn("Guid");
		ImGui::TableSetupColumn("Pak");
		ImGui::TableSetupColumn("Profile");
		ImGui::TableSetupColumn("Head");
		ImGui::TableSetupColumn("Body");
		ImGui::TableHeadersRow();

		for (i = 0; i < MAX_PLAYERS; i++) {
			const struct mpplayerconfig *cfg = &g_PlayerConfigsArray[i];
			const struct fileguid *guid = &cfg->fileguid;
			bool bound = guid->fileid != 0 || guid->deviceserial != 0;
			bool local = guid->deviceserial == kFojoLocalDeviceSerial;
			s32 device = (bound && !local) ? pakFindMountedBySerial(guid->deviceserial) : -1;
			char name[sizeof(cfg->base.name) + 1];

			// base.name is a fixed field and is not guaranteed terminated.
			memcpy(name, cfg->base.name, sizeof(cfg->base.name));
			name[sizeof(cfg->base.name)] = '\0';

			ImGui::TableNextRow();

			ImGui::TableNextColumn();
			imguiOverlayTextMono("%d", i + 1);

			ImGui::TableNextColumn();
			if (name[0] != '\0') {
				ImGui::TextUnformatted(name);
			} else {
				ImGui::TextDisabled("-");
			}

			ImGui::TableNextColumn();
			if (!bound) {
				ImGui::TextDisabled("none");
			} else {
				imguiOverlayTextMono("%x-%x", guid->deviceserial, guid->fileid);
			}

			ImGui::TableNextColumn();
			if (device >= 0) {
				ImGui::Text("device %d", device);
			} else if (local) {
				ImGui::TextDisabled("ini only");
			} else if (bound) {
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
				ImGui::TextUnformatted("no device");
				ImGui::PopStyleColor();
			} else {
				ImGui::TextDisabled("-");
			}

			// Which extended profile this player writes to, and whether that
			// profile is really its own. configindex starts at zero and is only
			// set by a profile file load or save, so a player that has done
			// neither points at profile 0 - someone else's row.
			ImGui::TableNextColumn();
			{
				s32 idx = cfg->configindex;
				bool owns = idx >= 0 && idx < g_NumProfiles && idx < CONFIG_MAX_PROFILES
						&& g_ExtendedProfiles[idx].fileguid.fileid == guid->fileid
						&& g_ExtendedProfiles[idx].fileguid.deviceserial == guid->deviceserial;

				if (owns) {
					char slug[128];
					mpProfileDebugSlug(idx, slug, sizeof(slug));
					ImGui::Text("%d %s", idx, slug[0] != '\0' ? slug : "");
				} else {
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.7f, 0.7f, 0.7f, 1.0f));
					ImGui::Text("%d unbound", idx);
					ImGui::PopStyleColor();

					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("This player has never loaded or saved a profile file,\n"
								"so its index still names another player's profile.\n"
								"A flush skips it rather than writing there.");
					}
				}
			}

			ImGui::TableNextColumn();
			imguiOverlaySlotCell(cfg->base.mpheadnum, modHeadSlotName(cfg->base.mpheadnum));

			ImGui::TableNextColumn();
			imguiOverlaySlotCell(cfg->base.mpbodynum, modBodySlotName(cfg->base.mpbodynum));
		}

		ImGui::EndTable();
	}

	ImGui::SeparatorText("Extended ini data");
	ImGui::Text("Profiles registered: %d of %d", g_NumProfiles, CONFIG_MAX_PROFILES);

	for (i = 0; i < g_NumProfiles && i < CONFIG_MAX_PROFILES; i++) {
		char slug[128];
		char label[160];
		s32 k;

		mpProfileDebugSlug(i, slug, sizeof(slug));
		snprintf(label, sizeof(label), "[%s]###FojoProfile%d", slug[0] != '\0' ? slug : "unnamed", i);

		if (!ImGui::CollapsingHeader(label, ImGuiTreeNodeFlags_DefaultOpen)) {
			continue;
		}

		ImGui::PushID(i);

		if (ImGui::BeginTable("FojoProfileProps", 2,
				ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
			for (k = 0; k < mpProfileDebugPropCount(); k++) {
				const char *propname = mpProfileDebugPropName(k);

				if (!propname) {
					continue;
				}

				// ptr[0] is the fileguid, so the properties start at 1 - the
				// same offset iniBindProfileProperties registers them at.
				const extplayerprop *prop = &g_ExtendedProfiles[i].ptr[k + 1];

				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(propname);
				ImGui::TableNextColumn();

				if (!mpProfileDebugPropIsS32(k)) {
					imguiOverlayTextMono("%u", prop->u8);
					continue;
				}

				imguiOverlayTextMono("%d", prop->s32);

				// The two hash rows are the reason this panel exists: the
				// number alone says nothing about whether the head comes back.
				bool ishead = strcmp(propname, "HeadNameHash") == 0;
				bool isbody = strcmp(propname, "BodyNameHash") == 0;

				if ((!ishead && !isbody) || prop->s32 == 0) {
					continue;
				}

				s32 slot = ishead ? modHeadSlotForHash((u32) prop->s32)
						: modBodySlotForHash((u32) prop->s32);

				ImGui::SameLine();

				if (slot >= 0) {
					const char *slotname = ishead ? modHeadSlotName(slot) : modBodySlotName(slot);
					ImGui::TextDisabled("-> %s (%d)", slotname ? slotname : "?", slot);
				} else {
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
					ImGui::TextUnformatted("-> unresolved");
					ImGui::PopStyleColor();

					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("No loaded mod reserves that name, so the saved\n"
								"index is left as it is rather than guessed at.");
					}
				}
			}

			ImGui::EndTable();
		}

		ImGui::PopID();
	}

	ImGui::PushTextWrapPos(0.0f);
	ImGui::TextDisabled("Sections and keys are named exactly as they appear in pd.ini.");
	ImGui::PopTextWrapPos();
}

static void imguiOverlayRunSaveRequests(void)
{
	s32 saved = 0;
	s32 inionly = 0;
	s32 failed = 0;
	s32 i;

	if (!g_ImGuiSavesFlushPending) {
		return;
	}

	g_ImGuiSavesFlushPending = false;

	for (i = 0; i < MAX_PLAYERS; i++) {
		const struct fileguid *guid = &g_PlayerConfigsArray[i].fileguid;
		s32 device;

		if (!guid->fileid && !guid->deviceserial) {
			continue;
		}

		// mpplayerfileSave does this itself, but a player with no pak file
		// never reaches it, and its ini section still wants the current head.
		mpProfileFlushSlotHashes(i);

		if (guid->deviceserial == kFojoLocalDeviceSerial) {
			inionly++;
			continue;
		}

		device = pakFindBySerial(guid->deviceserial);

		if (device < 0) {
			failed++;
			continue;
		}

		if (mpplayerfileSave(i, device, guid->fileid, guid->deviceserial) == 0) {
			saved++;
		} else {
			failed++;
		}
	}

	iniProcessPendingProfiles();

	// Commit eeprom too, not just the ini - the pak writes above only marked
	// it dirty. saveQueueFlush is a no-op when nothing is pending.
	saveQueueFlush();

	// the bind strings lag the live binds until something rebuilds them
	inputSaveBinds();

	// configSave returns 1 on success and 0 when it cannot open the file.
	if (configSave(CONFIG_PATH)) {
		snprintf(g_ImGuiSavesResult, sizeof(g_ImGuiSavesResult),
				"%d to pak, %d ini-only, %d failed; wrote pd.ini", saved, inionly, failed);
		g_ImGuiSavesResultOk = failed == 0;
	} else {
		snprintf(g_ImGuiSavesResult, sizeof(g_ImGuiSavesResult),
				"%d to pak, %d ini-only, %d failed; pd.ini could not be written",
				saved, inionly, failed);
		g_ImGuiSavesResultOk = false;
	}
}

static const struct fojosWindow g_FojosExtIniWindows[] = {
	{  80, "Profiler",    "Fojo Profiler",    &g_ImGuiOverlayShowProfiler,    imguiOverlayDrawProfilerPanel,    620.0f, 360.0f, 0.5f, 1.00f, NULL, kFojoDev  },
	{ 170, "Saves",       "Fojo Saves",       &g_ImGuiOverlayShowSaves,       imguiOverlayDrawSavesPanel,       520.0f, 420.0f, 0.5f, 0.50f, NULL, kFojoDev  },
};
static void imguiOverlayCmdFlushSaves(void)  { g_ImGuiSavesFlushPending = true; }

static const struct fojosCommand g_FojosExtIniCommands[] = {
	{ 110, "Flush saves",              imguiOverlayCmdFlushSaves },
};

// what the debugger shows for the save system and profiler
void fojosExtIniRegister(void)
{
	for (size_t i = 0; i < sizeof(g_FojosExtIniWindows) / sizeof(g_FojosExtIniWindows[0]); ++i) {
		fojosRegisterWindow(&g_FojosExtIniWindows[i]);
	}
	for (size_t i = 0; i < sizeof(g_FojosExtIniCommands) / sizeof(g_FojosExtIniCommands[0]); ++i) {
		fojosRegisterCommand(&g_FojosExtIniCommands[i]);
	}
	fojosRegisterAfterRender(imguiOverlayRunSaveRequests);
}
