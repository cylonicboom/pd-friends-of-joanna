/**
 * netslot.c - head, body and stage slots on the wire. Kept apart from netmsg.c so
 * tools/nettest/slotwire_test.c can build it against the real netbuf.c with
 * the mod tables stubbed. See the block comment below for the why.
 */

#include <string.h>
#include "platform.h"
#include "types.h"
#include "system.h"
#include "mod.h"
#include "net/netbuf.h"
#include "net/netmsg.h"

/*
 * Head and body slots on the wire (proto 95: the bug where everyone's
 * wearing someone else's face). A mod head/body slot is allocated per boot
 * in roster order, and per machine, so the bare number means a different
 * face on every peer. The identity is the slot's NAME (modHeadSlotName /
 * modBodySlotName); the number is a local allocation detail. On the wire a
 * slot is {u8 num, str name}: a vanilla row sends its number and an empty
 * name; a mod row sends 0xFF and its name, which the reader resolves locally.
 * An unknown name (a mod the reader does not have, which the mod handshake
 * should already have refused) falls back to slot 0 with one log line,
 * never an out-of-range index.
 */
#define NETSLOT_MOD 0xFF

void netbufWriteHeadSlot(struct netbuf *dst, u8 num)
{
	const char *name = modHeadSlotName(num);
	netbufWriteU8(dst, name ? NETSLOT_MOD : num);
	netbufWriteStr(dst, name ? name : "");
}

void netbufWriteBodySlot(struct netbuf *dst, u8 num)
{
	const char *name = modBodySlotName(num);
	netbufWriteU8(dst, name ? NETSLOT_MOD : num);
	netbufWriteStr(dst, name ? name : "");
}

static u8 netbufReadSlot(struct netbuf *src, s32 (*forname)(const char *), const char *what)
{
	const u8 num = netbufReadU8(src);
	const char *name = netbufReadStr(src);
	if (src->error) {
		return 0;
	}
	if (name && name[0]) {
		const s32 slot = forname(name);
		if (slot >= 0 && slot <= 0xFE) {
			return (u8)slot;
		}
		sysLogPrintf(LOG_WARNING, "NET: %s slot '%s' is not loaded here; wearing slot 0", what, name);
		return 0;
	}
	return num == NETSLOT_MOD ? 0 : num;
}

// The number is the sender's, so it is checked against this machine's MP head
// and body lists: past the end, playerChooseBodyAndHead and mpGetBodyId read
// off the table on the server and on every peer the settings are relayed to.
// A head past mpGetNumHeads2() is a camera-photo head, which only exists on
// the machine that took the photo.
extern s32 g_NumMpHeads;
extern s32 g_NumMpBodies;

static u8 netbufBoundSlot(u8 slot, s32 count, const char *what)
{
	if ((s32)slot < count) {
		return slot;
	}
	static s32 logged = 0;
	if (logged < 5) {
		logged++;
		sysLogPrintf(LOG_WARNING, "NET: %s slot %u is past this machine's %d; wearing slot 0", what, (u32)slot, count);
	}
	return 0;
}

u8 netbufReadHeadSlot(struct netbuf *src) { return netbufBoundSlot(netbufReadSlot(src, modHeadSlotForName, "head"), g_NumMpHeads, "head"); }
u8 netbufReadBodySlot(struct netbuf *src) { return netbufBoundSlot(netbufReadSlot(src, modBodySlotForName, "body"), g_NumMpBodies, "body"); }


/*
 * Stages on the wire (proto 103). A mod level that names itself (stage
 * "darknoon" { ... }) is placed on a free STAGE_EXTRA row the first time a
 * machine boots with it, and that machine keeps the row in its own pd.ini
 * under [MpStageSlots]. Two machines that met the level at different times
 * hold it on different rows, so a bare stagenum picked on one meant no arena,
 * or another arena, on the other: a captain's mod arena was refused and the
 * menu fell back to the server's. The same shape as the head and body slots
 * above: {u8 num, str name}, the number with an empty name for a row no mod
 * names, 0xFF and the row's name (modStageSlotName) for one a mod does.
 * A name this machine has no row for reads as NETSTAGE_UNKNOWN, which no arena
 * row carries, so a setup naming it is refused rather than played elsewhere.
 */
void netbufWriteStageSlot(struct netbuf *dst, u8 num)
{
	const char *name = modStageSlotName(num);
	netbufWriteU8(dst, name ? NETSLOT_MOD : num);
	netbufWriteStr(dst, name ? name : "");
}

u8 netbufReadStageSlot(struct netbuf *src)
{
	static char s_lastunknown[64];
	const u8 num = netbufReadU8(src);
	const char *name = netbufReadStr(src);
	if (src->error) {
		return NETSTAGE_UNKNOWN;
	}
	if (name && name[0]) {
		const s32 slot = modStageSlotForName(name);
		if (slot >= 0 && slot < NETSTAGE_UNKNOWN) {
			return (u8)slot;
		}
		// the lobby repeats every second: say it once per name
		if (strncmp(s_lastunknown, name, sizeof(s_lastunknown) - 1) != 0) {
			strncpy(s_lastunknown, name, sizeof(s_lastunknown) - 1);
			s_lastunknown[sizeof(s_lastunknown) - 1] = '\0';
			sysLogPrintf(LOG_WARNING, "NET: stage '%s' is not loaded here", name);
		}
		return NETSTAGE_UNKNOWN;
	}
	return num;
}

/*
 * A list of stages (proto 104, SVC_ARENAS): u8 count, then count stage slots.
 * Read back as a bit per this machine's stagenum; a name with no row here
 * marks nothing. Returns how many rows were marked.
 */
void netbufWriteStageList(struct netbuf *dst, const u8 *nums, u32 count)
{
	if (count > 255) {
		count = 255;
	}
	netbufWriteU8(dst, (u8)count);
	for (u32 i = 0; i < count; i++) {
		netbufWriteStageSlot(dst, nums[i]);
	}
}

u32 netbufReadStageList(struct netbuf *src, u8 *bits)
{
	const u8 count = netbufReadU8(src);
	u32 marked = 0;

	memset(bits, 0, NETSTAGE_BITS);
	for (u32 i = 0; i < count && !src->error; i++) {
		const u8 st = netbufReadStageSlot(src);
		if (src->error || st == NETSTAGE_UNKNOWN) {
			continue;
		}
		if (!(bits[st >> 3] & (1 << (st & 7)))) {
			bits[st >> 3] |= 1 << (st & 7);
			marked++;
		}
	}
	return marked;
}
