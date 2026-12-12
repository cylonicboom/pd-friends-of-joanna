// The block a server adds to its query reply, on its own. No pd, no ROM.
//
//   cc -std=gnu11 -Wall -Wextra -DNETBROWSE_TEST -Iport/include
//      tools/nettest/netbrowse_test.c -o /tmp/netbrowse_test
//   /tmp/netbrowse_test
//
// Prints one line per case and exits non-zero if any failed.
#include <stdio.h>
#include "../../port/src/net/netbrowseinfo.c"

static int s_fail = 0;

static void check(const char *what, int ok)
{
	printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok) {
		s_fail++;
	}
}

static struct netbrowseinfo team(void)
{
	struct netbrowseinfo in;
	memset(&in, 0, sizeof(in));
	in.mode = NETBROWSE_MODE_TEAM;
	in.flags = NETBROWSE_F_SIGNIN | NETBROWSE_F_CAPTAINS | NETBROWSE_F_INHUB;
	in.difficulty = 2;
	in.numseats = 4;
	memcpy(in.seatrole, "bcca", 4);
	in.seattaken[0] = NETBROWSE_SEAT_TAKEN;
	in.seattaken[2] = NETBROWSE_SEAT_BUDDY;
	in.captainkind = 2;
	in.numcaptains = 1;
	in.nummods = 3;
	in.modsdigest = 0xdeadbeefu;
	strcpy(in.stage, "STAGE_EXTRACTION");
	strcpy(in.captain, "joanna");
	in.hasbuildinfo = 1;
	in.hasbuild = 1;
	for (s32 i = 0; i < NETBROWSE_HASH_LEN; i++) {
		in.build[i] = (u8)(0xa0 + i);
		in.modset[i] = (u8)(0x10 + i);
	}
	strcpy(in.buildlabel, "v0.5.0");
	in.channel = NETBROWSE_CHANNEL_TEST;
	in.listed = 2;
	strcpy(in.mods[0].name, "mod_one");
	memset(in.mods[0].hash, 0x11, NETBROWSE_MODHASH_LEN);
	strcpy(in.mods[1].name, "mod_two");
	memset(in.mods[1].hash, 0x22, NETBROWSE_MODHASH_LEN);
	return in;
}

// where a string's length byte sits: the byte before its first character
static s32 strAt(const u8 *b, s32 n, const char *s)
{
	const s32 l = (s32)strlen(s);
	for (s32 i = 1; i + l <= n; i++) {
		if (b[i - 1] == l && !memcmp(b + i, s, (size_t)l)) {
			return i - 1;
		}
	}
	return -1;
}

int main(void)
{
	u8 buf[NETBROWSE_BLOCK_MAX], big[NETBROWSE_BLOCK_MAX + 100];
	struct netbrowseinfo in = team(), out;
	s32 n, r;

	n = netBrowseInfoWrite(buf, sizeof(buf), &in);
	check("a team row writes", n > 5 && buf[0] == 'F' && buf[1] == 'J' && buf[2] == 2 && (buf[3] | (buf[4] << 8)) == n - 5);
	r = netBrowseInfoRead(buf, n, &out);
	check("and reads back whole, taking exactly its own bytes", r == n && memcmp(&in, &out, sizeof(in)) == 0);

	// followed by other bytes (kai's details block): only the block is taken
	memset(big, 0x5a, sizeof(big));
	memcpy(big, buf, n);
	check("bytes after the block are left for whoever reads next", netBrowseInfoRead(big, sizeof(big), &out) == n && out.modsdigest == 0xdeadbeefu);

	// not a block at all
	check("kai's details bytes are not a block", netBrowseInfoRead((const u8 *)"\x0a\x0a\x14\x00\x02", 5, &out) == 0);
	check("nothing is not a block", netBrowseInfoRead(buf, 0, &out) == 0 && netBrowseInfoRead(buf, 4, &out) == 0);

	// starts like one, reads wrong
	check("a block cut short is refused", netBrowseInfoRead(buf, n - 1, &out) == -1);
	{
		u8 bad[NETBROWSE_BLOCK_MAX];
		memcpy(bad, buf, n);
		bad[3] = 6; bad[4] = 0; // body length says 6: the seats run past it
		check("a body length too small for its own seats is refused", netBrowseInfoRead(bad, n, &out) == -1);
		memcpy(bad, buf, n);
		bad[5 + 3] = 200; // 200 seats
		check("a seat count past the body is refused", netBrowseInfoRead(bad, n, &out) == -1);
		memcpy(bad, buf, n);
		bad[strAt(buf, n, "mod_two")] = 90; // the last string's length byte: runs off the end
		check("a string running past the body is refused", netBrowseInfoRead(bad, n, &out) == -1);
		memcpy(bad, buf, n);
		bad[2] = 0;
		check("version 0 is refused", netBrowseInfoRead(bad, n, &out) == -1);
	}

	// a later version with fields we do not know: skipped by the body length
	{
		u8 v3[NETBROWSE_BLOCK_MAX + 8];
		memcpy(v3, buf, n);
		memset(v3 + n, 0x77, 6);
		v3[2] = 3;
		v3[3] = (u8)((n - 5 + 6) & 0xff);
		v3[4] = (u8)((n - 5 + 6) >> 8);
		r = netBrowseInfoRead(v3, n + 6, &out);
		check("a later version's extra fields are stepped over", r == n + 6 && !strcmp(out.captain, "joanna") && !strcmp(out.mods[1].name, "mod_two"));
	}

	// which build: version 2
	{
		struct netbrowseinfo v1 = team();
		u8 old[NETBROWSE_BLOCK_MAX];
		s32 cut = strAt(buf, n, "v0.5.0") - 1 - NETBROWSE_HASH_LEN; // where version 2's fields start
		memcpy(old, buf, (size_t)cut);
		old[2] = 1;
		old[3] = (u8)((cut - 5) & 0xff);
		old[4] = (u8)((cut - 5) >> 8);
		r = netBrowseInfoRead(old, cut, &out);
		check("a version 1 block still reads, and says it told no build", r == cut && !out.hasbuildinfo && !out.hasbuild && !strcmp(out.captain, "joanna") && out.modsdigest == v1.modsdigest);
		check("version 2 carries the build, label, channel, mod set and listed mods",
				out.listed == 0 && (netBrowseInfoRead(buf, n, &out), out.hasbuildinfo && out.hasbuild && out.build[31] == 0xa0 + 31
				&& !strcmp(out.buildlabel, "v0.5.0") && out.channel == NETBROWSE_CHANNEL_TEST && out.modset[0] == 0x10
				&& out.listed == 2 && out.mods[1].hash[7] == 0x22));

		u8 bad[NETBROWSE_BLOCK_MAX];
		for (s32 c = cut; c < n; c += 7) {
			memcpy(bad, buf, n);
			bad[3] = (u8)((c - 5) & 0xff);
			bad[4] = (u8)((c - 5) >> 8);
			if (netBrowseInfoRead(bad, c, &out) != -1) {
				check("version 2 fields cut anywhere are refused", 0);
				break;
			}
			if (c + 7 >= n) {
				check("version 2 fields cut anywhere are refused", 1);
			}
		}

		memcpy(bad, buf, n);
		bad[strAt(buf, n, "v0.5.0") + 7] = 9; // the channel byte, after the label
		check("a channel nobody knows reads as unpublished", netBrowseInfoRead(bad, n, &out) == n && out.channel == NETBROWSE_CHANNEL_UNPUBLISHED);

		struct netbrowseinfo nob = team();
		nob.hasbuild = 0;
		n = netBrowseInfoWrite(bad, sizeof(bad), &nob);
		check("no bundle sends no bundle id", netBrowseInfoRead(bad, n, &out) == n && !out.hasbuild && out.build[0] == 0 && out.hasbuildinfo);

		// a server listing more mods than a row keeps: the row takes eight, the rest are stepped over
		u8 many[NETBROWSE_BLOCK_MAX];
		s32 at = cut + 1 + NETBROWSE_HASH_LEN + 7 + 1 + NETBROWSE_HASH_LEN;
		memcpy(many, buf, (size_t)at);
		many[at++] = 12;
		for (s32 i = 0; i < 12; i++) {
			many[at++] = 1;
			many[at++] = (u8)('a' + i);
			memset(many + at, i, NETBROWSE_MODHASH_LEN);
			at += NETBROWSE_MODHASH_LEN;
		}
		many[3] = (u8)((at - 5) & 0xff);
		many[4] = (u8)((at - 5) >> 8);
		r = netBrowseInfoRead(many, at, &out);
		check("twelve listed mods fill eight and the rest are stepped over", r == at && out.listed == NETBROWSE_LISTED && !strcmp(out.mods[7].name, "h") && out.mods[7].hash[0] == 7);
		n = netBrowseInfoWrite(buf, sizeof(buf), &in); // put buf back
	}

	// what comes off the network is not trusted
	{
		struct netbrowseinfo evil = team();
		u8 e[NETBROWSE_BLOCK_MAX];
		strcpy(evil.captain, "a\nb\x1b[31m");
		evil.mode = 9;
		evil.difficulty = 77;
		evil.seatrole[1] = '\n';
		evil.seattaken[1] = 99;
		n = netBrowseInfoWrite(e, sizeof(e), &evil);
		r = netBrowseInfoRead(e, n, &out);
		check("control bytes in a name become '?'", r == n && !strcmp(out.captain, "a?b?[31m"));
		check("an unknown mode reads as not said, a wild difficulty is clamped", out.mode == NETBROWSE_MODE_UNKNOWN && out.difficulty == 3);
		check("an unknown role letter and seat state are made safe", out.seatrole[1] == '?' && out.seattaken[1] == NETBROWSE_SEAT_TAKEN);
	}
	{
		// more seats on the wire than a row holds: the row takes what fits
		u8 many[NETBROWSE_BLOCK_MAX];
		s32 at = 5;
		many[at++] = NETBROWSE_MODE_TEAM; many[at++] = 0; many[at++] = 0; many[at++] = 12;
		for (s32 i = 0; i < 12; i++) { many[at++] = 'c'; many[at++] = 0; }
		many[at++] = 0; many[at++] = 0; many[at++] = 0;
		many[at++] = 1; many[at++] = 0; many[at++] = 0; many[at++] = 0;
		many[at++] = 0; many[at++] = 0; // two empty strings
		many[0] = 'F'; many[1] = 'J'; many[2] = 1; many[3] = (u8)(at - 5); many[4] = 0;
		r = netBrowseInfoRead(many, at, &out);
		check("twelve seats on the wire fill eight and no more", r == at && out.numseats == NETBROWSE_SEATS && out.modsdigest == 1);
	}

	// long strings are cut to fit, and still read
	{
		struct netbrowseinfo lng = team();
		memset(lng.stage, 'S', sizeof(lng.stage)); // no NUL at all
		memset(lng.captain, 'c', sizeof(lng.captain));
		memset(lng.buildlabel, 'l', sizeof(lng.buildlabel));
		lng.listed = 20; // more than a row holds: eight go on the wire
		for (s32 i = 0; i < NETBROWSE_LISTED; i++) {
			memset(lng.mods[i].name, 'm', sizeof(lng.mods[i].name));
		}
		n = netBrowseInfoWrite(buf, sizeof(buf), &lng);
		r = netBrowseInfoRead(buf, n, &out);
		check("strings with no terminator are cut to their field", r == n && strlen(out.stage) == NETBROWSE_STAGE_LEN - 1 && strlen(out.captain) == NETBROWSE_NAME_LEN - 1);
		check("the largest block fits the buffer the server gives it", n > 0 && n <= NETBROWSE_BLOCK_MAX);
		check("a buffer too small writes nothing", netBrowseInfoWrite(buf, 20, &lng) == 0);
	}

	// the mod-set digest
	{
		u32 a = netBrowseModsDigestAdd(netBrowseModsDigestAdd(0, "mod_one", "1.0"), "mod_two", "2.1");
		u32 b = netBrowseModsDigestAdd(netBrowseModsDigestAdd(0, "mod_two", "2.1"), "MOD_ONE", "1.0");
		u32 c = netBrowseModsDigestAdd(netBrowseModsDigestAdd(0, "mod_one", "1.1"), "mod_two", "2.1");
		u32 d = netBrowseModsDigestAdd(0, "mod_one1.0", "");
		check("the digest does not care about order or the folder's case", a == b);
		check("a different version is a different set", a != c);
		check("name and version do not run together", netBrowseModsDigestAdd(0, "mod_one", "1.0") != d);
	}

	// ---- which rows show (2026-12-03: liveness as row states plus filters)

	// the time the directory writes
	{
		s64 t = 0;
		check("a JS toISOString time reads", netBrowseParseTime("2026-12-03T20:37:39.273Z", &t) && t == 1796330259);
		check("no fraction reads the same second", netBrowseParseTime("2026-12-03T20:37:39Z", &t) && t == 1796330259);
		check("an offset is taken back to UTC", netBrowseParseTime("2026-12-03T12:37:39-08:00", &t) && t == 1796330259);
		check("the epoch is 0", netBrowseParseTime("1970-01-01T00:00:00Z", &t) && t == 0);
		check("a leap day reads", netBrowseParseTime("2028-02-29T00:00:00Z", &t) && t == 1835395200);
		check("no zone is refused", !netBrowseParseTime("2026-12-03T20:37:39", &t));
		check("a date alone is refused", !netBrowseParseTime("2026-12-03", &t));
		check("month 13 is refused", !netBrowseParseTime("2026-13-03T20:37:39Z", &t));
		check("trailing junk is refused", !netBrowseParseTime("2026-12-03T20:37:39Zjunk", &t));
		check("empty and NULL are refused", !netBrowseParseTime("", &t) && !netBrowseParseTime(NULL, &t));
	}

	// stale
	{
		const s64 now = 1796330259; // 2026-12-03T20:37:39Z
		check("a week old at a week's limit is not stale", !netBrowseIsStale("2026-11-26T20:37:39Z", now, 168));
		check("a second past it is", netBrowseIsStale("2026-11-26T20:37:38Z", now, 168));
		check("an hour old is not", !netBrowseIsStale("2026-12-03T19:37:39Z", now, 168));
		check("no time is never stale", !netBrowseIsStale("", now, 168) && !netBrowseIsStale(NULL, now, 168));
		check("an unreadable time is never stale", !netBrowseIsStale("last tuesday", now, 1));
		check("0 hours turns staleness off", !netBrowseIsStale("2001-01-01T00:00:00Z", now, 0));
	}

	// the filter
	{
		struct netbrowsefilter def, f;
		struct netbrowserow up, silent, asking, stale, cs, full, sign, theirs, packed;
		memset(&def, 0, sizeof(def));

		memset(&up, 0, sizeof(up));
		up.state = NETBROWSE_UP;
		up.hasinfo = 1;
		up.modsmatch = 1;
		up.info = team(); // seats b taken, c open, c buddy, a open; needs sign-in
		silent = up; silent.state = NETBROWSE_SILENT; silent.hasinfo = 0;
		asking = up; asking.state = NETBROWSE_ASKING; asking.hasinfo = 0;
		stale = up; stale.stale = 1;
		cs = up; cs.info.mode = NETBROWSE_MODE_COMBAT; cs.players = 2; cs.maxplayers = 4;
		full = cs; full.players = 4;
		sign = up;
		up.info.flags &= ~NETBROWSE_F_SIGNIN;
		theirs = up; theirs.modsmatch = 0;
		packed = up;
		for (int i = 0; i < packed.info.numseats; i++) {
			packed.info.seattaken[i] = NETBROWSE_SEAT_TAKEN;
		}

		check("by default an answering row shows", netBrowseRowShown(&up, &def));
		check("by default a row still being asked shows", netBrowseRowShown(&asking, &def));
		check("by default a silent row is hidden", !netBrowseRowShown(&silent, &def));
		check("by default a stale row is hidden", !netBrowseRowShown(&stale, &def));
		f = def; f.showsilent = 1;
		check("showsilent brings it back", netBrowseRowShown(&silent, &f));
		f = def; f.showstale = 1;
		check("showstale brings it back", netBrowseRowShown(&stale, &f));
		f = def; f.showsilent = 1;
		check("showing silent rows does not show stale ones", !netBrowseRowShown(&stale, &f));

		f = def; f.mode = NETBROWSE_MODE_TEAM;
		check("mode team keeps a team row", netBrowseRowShown(&up, &f));
		check("and drops a combat one", !netBrowseRowShown(&cs, &f));
		check("and a row that has not said its mode", !netBrowseRowShown(&asking, &f));
		f = def; f.mode = NETBROWSE_MODE_COMBAT;
		check("mode combat keeps a combat row", netBrowseRowShown(&cs, &f) && !netBrowseRowShown(&up, &f));

		f = def; f.mymods = 1;
		check("my mods keeps a matching set", netBrowseRowShown(&up, &f));
		check("and drops another", !netBrowseRowShown(&theirs, &f));

		f = def; f.openseats = 1;
		check("a free seat: a team row with an open seat shows", netBrowseRowShown(&up, &f));
		check("a buddy's seat is not free", !netBrowseRowShown(&packed, &f));
		check("a combat row under its cap shows, one at it does not", netBrowseRowShown(&cs, &f) && !netBrowseRowShown(&full, &f));
		check("a row with no answer has no known seat", !netBrowseRowShown(&asking, &f));

		f = def; f.nosignin = 1;
		check("no sign-in drops a row that needs it", !netBrowseRowShown(&sign, &f));
		check("and keeps one that does not", netBrowseRowShown(&up, &f));
	}

	// another game or port (2026-12-03: the base record is open to every port)
	{
		check("pd/fojo is ours", !netBrowseIsForeign("pd", "fojo"));
		check("a file that says neither is ours, as before", !netBrowseIsForeign("", "") && !netBrowseIsForeign(NULL, NULL));
		check("GoldenEye is not", netBrowseIsForeign("ge", "midas") && netBrowseIsForeign("ge", ""));
		check("nor another Perfect Dark port", netBrowseIsForeign("pd", "pdz") && netBrowseIsForeign("pd", "pd-port"));
		check("a client alone counts", netBrowseIsForeign("", "midas"));

		struct netbrowsefilter def, f;
		struct netbrowserow ours, theirs;
		memset(&def, 0, sizeof(def));
		memset(&ours, 0, sizeof(ours));
		ours.state = NETBROWSE_UP;
		theirs = ours;
		theirs.foreign = 1;
		check("by default another port is hidden", netBrowseRowShown(&ours, &def) && !netBrowseRowShown(&theirs, &def));
		f = def; f.showforeign = 1;
		check("showforeign brings it back", netBrowseRowShown(&theirs, &f));
	}

	printf("%d failed\n", s_fail);
	return s_fail ? 1 : 0;
}
