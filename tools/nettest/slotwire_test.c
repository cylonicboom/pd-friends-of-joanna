// head/body/stage slots on the wire (port/src/net/netslot.c), against the real
// netbuf.c with the mod slot tables stubbed: two machines whose mod rows
// landed on different numbers must still agree on the face.
//
// Builds with the engine's own defines and include set, from a configured
// build dir B (types.h needs them):
//   DEF=$(grep '^C_DEFINES' $B/CMakeFiles/pd.dir/flags.make | cut -d= -f2-)
//   INC=$(grep '^C_INCLUDES' $B/CMakeFiles/pd.dir/flags.make | cut -d= -f2-)
//   cc -std=c11 -funsigned-char -fwrapv -Wall $DEF $INC -include versioninfo.h port/src/net/netslot.c port/src/net/netbuf.c tools/nettest/slotwire_test.c -o /tmp/slotwire && /tmp/slotwire
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "types.h"
#include "net/netbuf.h"
#include "net/netmsg.h"

// --- stubs: machine A allocated mod_head "hat" at 160, machine B at 171 ---
static s32 s_machine = 0; // 0 = A (writer), 1 = B (reader)
static const struct { const char *name; s32 slotA, slotB; } s_heads[] = { { "hat", 160, 171 }, { "visor", 161, 170 }, { "ghost", 162, 200 } };
static const struct { const char *name; s32 slotA, slotB; } s_bodies[] = { { "coat", 90, 95 } };
#define N(a) ((s32)(sizeof(a)/sizeof((a)[0])))
// machine B's MP head and body lists end here; "ghost" names a row past them
s32 g_NumMpHeads = 180;
s32 g_NumMpBodies = 100;
const char *modHeadSlotName(s32 slot) { for (s32 i = 0; i < N(s_heads); i++) if ((s_machine ? s_heads[i].slotB : s_heads[i].slotA) == slot) return s_heads[i].name; return NULL; }
const char *modBodySlotName(s32 slot) { for (s32 i = 0; i < N(s_bodies); i++) if ((s_machine ? s_bodies[i].slotB : s_bodies[i].slotA) == slot) return s_bodies[i].name; return NULL; }
s32 modHeadSlotForName(const char *n) { for (s32 i = 0; i < N(s_heads); i++) if (!strcmp(s_heads[i].name, n)) return s_machine ? s_heads[i].slotB : s_heads[i].slotA; return -1; }
// a named mod level: A placed "darknoon" on 0x50, B on 0x57; "STAGE_24" is a
// mod's claim of a fixed row, the same on both
static const struct { const char *name; s32 slotA, slotB; } s_stages[] = { { "darknoon", 0x50, 0x57 }, { "gex_mp6", 0x51, 0x50 }, { "STAGE_24", 0x24, 0x24 } };
const char *modStageSlotName(s32 slot) { for (s32 i = 0; i < N(s_stages); i++) if ((s_machine ? s_stages[i].slotB : s_stages[i].slotA) == slot) return s_stages[i].name; return NULL; }
s32 modStageSlotForName(const char *n) { for (s32 i = 0; i < N(s_stages); i++) if (!strcmp(s_stages[i].name, n)) return s_machine ? s_stages[i].slotB : s_stages[i].slotA; return -1; }
s32 modBodySlotForName(const char *n) { for (s32 i = 0; i < N(s_bodies); i++) if (!strcmp(s_bodies[i].name, n)) return s_machine ? s_bodies[i].slotB : s_bodies[i].slotA; return -1; }
static s32 s_logs = 0;
void sysLogPrintf(s32 level, const char *fmt, ...) { (void)level; va_list ap; va_start(ap, fmt); printf("  log: "); vprintf(fmt, ap); printf("\n"); va_end(ap); s_logs++; }

static u8 roundtrip(u8 headA, u8 bodyA, u8 *bodyB)
{
	u8 data[256];
	struct netbuf buf = { 0 };
	buf.data = data; buf.size = sizeof(data);
	s_machine = 0;
	netbufStartWrite(&buf);
	netbufWriteHeadSlot(&buf, headA);
	netbufWriteBodySlot(&buf, bodyA);
	s_machine = 1;
	netbufStartRead(&buf);
	const u8 h = netbufReadHeadSlot(&buf);
	*bodyB = netbufReadBodySlot(&buf);
	return h;
}

static u8 stagetrip(u8 stageA)
{
	u8 data[256];
	struct netbuf buf = { 0 };
	buf.data = data; buf.size = sizeof(data);
	s_machine = 0;
	netbufStartWrite(&buf);
	netbufWriteStageSlot(&buf, stageA);
	s_machine = 1;
	netbufStartRead(&buf);
	return netbufReadStageSlot(&buf);
}

int main(void)
{
	int fails = 0;
	u8 b;
	// vanilla rows: the number travels unchanged
	u8 h = roundtrip(5, 3, &b); printf("vanilla head 5 body 3   -> %u %u (want 5 3)\n", h, b); fails += h != 5 || b != 3;
	h = roundtrip(0, 0, &b);    printf("vanilla head 0 body 0   -> %u %u (want 0 0)\n", h, b); fails += h != 0 || b != 0;
	// mod rows: A's 160/90 arrive as B's 171/95 - the same face, a different number
	h = roundtrip(160, 90, &b); printf("mod hat/coat A160/90    -> %u %u (want 171 95)\n", h, b); fails += h != 171 || b != 95;
	h = roundtrip(161, 3, &b);  printf("mod visor A161, body 3  -> %u %u (want 170 3)\n", h, b); fails += h != 170 || b != 3;
	// an unknown name: B has no such mod -> slot 0 + a log line, never 0xFF
	s_logs = 0;
	{
		u8 data[256]; struct netbuf buf = { 0 }; buf.data = data; buf.size = sizeof(data);
		netbufStartWrite(&buf); netbufWriteU8(&buf, 0xFF); netbufWriteStr(&buf, "nosuchhead");
		netbufStartRead(&buf); h = netbufReadHeadSlot(&buf);
		printf("unknown mod name        -> %u, %d log (want 0, 1)\n", h, s_logs); fails += h != 0 || s_logs != 1;
	}
	// a number past B's lists (a hostile or broken sender): slot 0 + a log
	// line, never an index off the end of the head or body table
	s_logs = 0;
	h = roundtrip(250, 254, &b); printf("vanilla head 250 body 254 -> %u %u, %d log (want 0 0, 2)\n", h, b, s_logs); fails += h != 0 || b != 0 || s_logs != 2;
	h = roundtrip(162, 3, &b);   printf("mod ghost past B's list -> %u %u (want 0 3)\n", h, b); fails += h != 0 || b != 3;
	h = roundtrip(179, 99, &b);  printf("last rows 179/99        -> %u %u (want 179 99)\n", h, b); fails += h != 179 || b != 99;
	// a truncated packet reads as 0 with the buffer flagged, not garbage
	{
		u8 data[2] = { 0xFF, 0x05 }; struct netbuf buf = { 0 }; buf.data = data; buf.size = 2; buf.wp = 2;
		netbufStartRead(&buf); h = netbufReadHeadSlot(&buf);
		printf("truncated               -> %u error=%u (want 0, nonzero)\n", h, buf.error); fails += h != 0 || !buf.error;
	}
	// stages: vanilla rows travel as numbers, a named mod level by its name
	u8 st = stagetrip(0x1f); printf("vanilla stage 0x1f      -> 0x%02x (want 0x1f)\n", st); fails += st != 0x1f;
	st = stagetrip(0x50);    printf("darknoon A0x50          -> 0x%02x (want 0x57)\n", st); fails += st != 0x57;
	st = stagetrip(0x51);    printf("gex_mp6 A0x51           -> 0x%02x (want 0x50)\n", st); fails += st != 0x50;
	st = stagetrip(0x24);    printf("claimed STAGE_24        -> 0x%02x (want 0x24)\n", st); fails += st != 0x24;
	s_logs = 0;
	{
		u8 data[256]; struct netbuf buf = { 0 }; buf.data = data; buf.size = sizeof(data);
		netbufStartWrite(&buf); netbufWriteU8(&buf, 0xFF); netbufWriteStr(&buf, "nosuchlevel");
		netbufWriteU8(&buf, 0xFF); netbufWriteStr(&buf, "nosuchlevel");
		netbufStartRead(&buf); st = netbufReadStageSlot(&buf); const u8 st2 = netbufReadStageSlot(&buf);
		printf("unknown level twice     -> 0x%02x 0x%02x, %d log (want 0xff 0xff, 1)\n", st, st2, s_logs);
		fails += st != NETSTAGE_UNKNOWN || st2 != NETSTAGE_UNKNOWN || s_logs != 1;
	}
	// the server's arena list (proto 104): vanilla, darknoon (A0x50 -> B0x57),
	// a level B lacks, the Random row; B marks its own rows, not A's numbers
	s_logs = 0;
	{
		u8 data[256]; struct netbuf buf = { 0 }; buf.data = data; buf.size = sizeof(data);
		const u8 list[] = { 0x1f, 0x50, 0x01 };
		u8 bits[NETSTAGE_BITS];
		s_machine = 0;
		netbufStartWrite(&buf); netbufWriteStageList(&buf, list, 3);
		netbufWriteU8(&buf, 0xFF); netbufWriteStr(&buf, "nosuchlevel"); // trailing junk after the list
		data[0] = 4; // and claim a fourth entry: the unknown name
		s_machine = 1;
		netbufStartRead(&buf);
		const u32 n = netbufReadStageList(&buf, bits);
#define HAS(st) ((bits[(st) >> 3] >> ((st) & 7)) & 1)
		printf("arena list              -> %u marked, 0x1f %d 0x57 %d 0x50 %d 0x01 %d (want 3, 1 1 0 1)\n", n, HAS(0x1f), HAS(0x57), HAS(0x50), HAS(0x01));
		fails += n != 3 || !HAS(0x1f) || !HAS(0x57) || HAS(0x50) || !HAS(0x01) || buf.error;
	}
	{
		// a list that claims five rows and carries one: the one is kept, the
		// buffer is flagged
		u8 data[256]; struct netbuf buf = { 0 }; buf.data = data; buf.size = sizeof(data);
		const u8 list[] = { 0x1f };
		u8 bits[NETSTAGE_BITS];
		netbufStartWrite(&buf); netbufWriteStageList(&buf, list, 1);
		data[0] = 5; buf.size = buf.wp; // the packet ends where the writer stopped
		netbufStartRead(&buf);
		const u32 n = netbufReadStageList(&buf, bits);
		printf("arena list truncated    -> %u marked error=%u (want 1, nonzero)\n", n, buf.error); fails += n != 1 || !buf.error;
	}
	printf("%s\n", fails ? "FAIL" : "PASS");
	return fails;
}
