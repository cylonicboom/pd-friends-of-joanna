#ifndef _IN_NETBROWSE_H
#define _IN_NETBROWSE_H

/**
 * What a server says about itself, and the rows a browser draws from it
 * (board c-net-server-browser #603, plan: The Buzzer Panel Goes Native).
 *
 * The list of servers comes from a file (net/netservers.h); pd never
 * fetches it. What each one is doing right now comes from the server: the
 * browser sends kai's connectionless query (PDQM) to every listed address
 * and the server answers with kai's summary - protocol, flags, players -
 * followed by the block below. kai's summary was written for the Combat
 * Simulator: it has no mode, and names the stage by number. The block adds
 * what a browser needs for both modes, and names the stage by its row name
 * (her 2026-10-29 requirement: names, not numbers, across machines).
 *
 * The block, little-endian, after the summary's three strings:
 *
 *   'F' 'J'  u8 version (1)  u16 body length
 *   u8 mode        NETBROWSE_MODE_*
 *   u8 flags       NETBROWSE_F_*
 *   u8 difficulty  team missions: 0 agent .. 3 perfect dark
 *   u8 seats       then per seat: u8 role letter (b c a), u8 taken (NETBROWSE_SEAT_*)
 *   u8 captain kind (0 none, 1 the chair, 2 standing)  u8 captains aboard
 *   u8 mods        u32 mod-set digest (netBrowseModsDigest)
 *   str stage      the stage table's row name ("STAGE_EXTRACTION"); u8 length, bytes
 *   str captain    a captain's name, "" for none
 *
 * Version 2 adds which build this is (net/netbuild.h, the feature where pd
 * can say which build it is). Advertised only: nothing here decides who may
 * join, so it needed no protocol bump, and a version 1 reader steps over it.
 *
 *   u8 hasbuild    1 when a bundle manifest ships beside the server's binary
 *   u8 build[32]   the bundle id (zero when hasbuild is 0)
 *   str label      the manifest's label; a self-built binary's commit
 *   u8 channel     NETBROWSE_CHANNEL_*
 *   u8 modset[32]  the ordered mod set id
 *   u8 listed      then per mod, in roster order: str name, u8 hash[8] (the
 *                  first 8 bytes of its mod hash). As many as fit the
 *                  block; listed < mods means the list was cut, and the
 *                  mod set id still covers them all
 *
 * A reader skips whatever a later version adds by the body length. A
 * server that sends no block (kai's own, an older fojo) is still a row:
 * it just has no mode.
 *
 * netbrowseinfo.c is the codec and has no pd dependencies;
 * tools/nettest/netbrowse_test.c builds it on its own.
 */

#if !defined(NETBROWSE_TEST) && !defined(NETSERVERS_TEST)
#include "types.h"
#endif

#define NETBROWSE_MODE_UNKNOWN 0 // no block: the server did not say
#define NETBROWSE_MODE_COMBAT  1 // Combat Simulator
#define NETBROWSE_MODE_TEAM    2 // Team Missions

#define NETBROWSE_F_SIGNIN   (1 << 0) // Net.Verify=required: a join needs a ticket
#define NETBROWSE_F_CAPTAINS (1 << 1) // Captain.Enable
#define NETBROWSE_F_ELECTS   (1 << 2) // Captain.Elect
#define NETBROWSE_F_INHUB    (1 << 3) // in the lobby, not in a mission or match

#define NETBROWSE_SEAT_OPEN  0
#define NETBROWSE_SEAT_TAKEN 1 // a player sits there
#define NETBROWSE_SEAT_BUDDY 2 // a Perfect Buddy will

#define NETBROWSE_CHANNEL_UNPUBLISHED 0 // NETBUILD_CHANNEL_*
#define NETBROWSE_CHANNEL_STABLE      1
#define NETBROWSE_CHANNEL_TEST        2

#define NETBROWSE_SEATS     8
#define NETBROWSE_STAGE_LEN 40
#define NETBROWSE_NAME_LEN  16 // NET_MAX_NAME
#define NETBROWSE_HASH_LEN  32 // NETBUILD_HASH_LEN
#define NETBROWSE_LABEL_LEN 41 // NETBUILD_LABEL_LEN
#define NETBROWSE_LISTED    8  // mods a block names; the mod set id covers the rest
#define NETBROWSE_MODNAME_LEN 21
#define NETBROWSE_MODHASH_LEN 8
#define NETBROWSE_BLOCK_MAX 512

struct netbrowseinfo {
	u8 mode;
	u8 flags;
	u8 difficulty;
	u8 numseats;
	u8 seatrole[NETBROWSE_SEATS];  // 'b' the operative, 'c' coop, 'a' counter-operative
	u8 seattaken[NETBROWSE_SEATS]; // NETBROWSE_SEAT_*
	u8 captainkind;
	u8 numcaptains;
	u8 nummods;
	u32 modsdigest;
	char stage[NETBROWSE_STAGE_LEN];
	char captain[NETBROWSE_NAME_LEN];
	// version 2: which build (all zero from a version 1 server)
	u8 hasbuildinfo;               // the block said which build; the rest of these are filled
	u8 hasbuild;                   // a bundle id follows
	u8 build[NETBROWSE_HASH_LEN];
	char buildlabel[NETBROWSE_LABEL_LEN];
	u8 channel;                    // NETBROWSE_CHANNEL_*
	u8 modset[NETBROWSE_HASH_LEN];
	u8 listed;
	struct {
		char name[NETBROWSE_MODNAME_LEN];
		u8 hash[NETBROWSE_MODHASH_LEN];
	} mods[NETBROWSE_LISTED];
};

// write the block into dst. returns its size, or 0 when it does not fit
s32 netBrowseInfoWrite(u8 *dst, s32 cap, const struct netbrowseinfo *in);
// read a block at src. returns the bytes it takes (skip them), 0 when what
// is there is not a block, -1 when it starts like one and is malformed
s32 netBrowseInfoRead(const u8 *src, s32 len, struct netbrowseinfo *out);
// order-free digest of a mod set: feed it each mod's name and version
u32 netBrowseModsDigestAdd(u32 digest, const char *name, const char *version);

// ---- the rows a browser draws: the list file's entry + the server's answer

#define NETBROWSE_ASKING 0 // listed, no answer yet
#define NETBROWSE_UP     1 // answering
#define NETBROWSE_SILENT 2 // answered nothing to several queries in a row

struct netbrowserow {
	char name[64];       // the server's own once it answers, the file's until then
	char addr[256];      // host:port as netStartClient takes it
	char listcaptain[64]; // the file's captain column (what the directory last heard)
	u8 state;            // NETBROWSE_ASKING | UP | SILENT
	u16 ping;            // ms, meaningful when UP
	u32 proto;           // the server's when it answered, else the file's, else 0
	u8 qflags;           // kai's NET_QF_*: in progress, password, dedicated
	u8 players, maxplayers, sims;
	u8 hasinfo;          // the answer carried a block: info is filled
	struct netbrowseinfo info;
	u8 modsmatch;        // hasinfo && its mod set is this install's
	char updated[32];    // the list file's updated_at: when the directory entry was last written
	u8 stale;            // updated is older than Net.Browse.StaleHours
	char game[16];       // the list file's game ("pd", "ge") and client ("fojo", "pdz", ...)
	char client[24];
	u8 foreign;          // another game or another port: this install cannot join it
};

// ---- which rows a browser shows (Catherine, 2026-12-03: liveness is row
// states plus filters, not one source picked over another). A server that
// is not answering, or whose directory entry has not been rewritten in a
// while, is hidden by default and one switch away.

#define NETBROWSE_STALE_HOURS 168 // a week, the default for Net.Browse.StaleHours

// kept in pd.ini as Net.Browse.ShowSilent, ShowStale, Mode, MyMods,
// FreeSeat and NoSignin (Catherine, 2026-12-03: filters persist)
struct netbrowsefilter {
	s32 showsilent; // show rows that stopped answering (off: hidden)
	s32 showstale;  // show rows whose entry is older than Net.Browse.StaleHours (off: hidden)
	s32 mode;       // 0 any, else NETBROWSE_MODE_TEAM or NETBROWSE_MODE_COMBAT
	s32 mymods;     // only servers running this install's mod set
	s32 openseats;  // only servers with room for one more
	s32 nosignin;   // hide servers that need sign-in
	s32 showforeign; // show other games and ports (Net.Browse.ShowOtherPorts; off: hidden)
};

// seconds since 1970 from an ISO 8601 time ("2026-12-03T20:37:39.273Z", or
// with a +hh:mm / -hh:mm offset). 1 when it read one, else 0
s32 netBrowseParseTime(const char *iso, s64 *out);
// 1 when updated reads and is more than hours old at now. An absent or
// unreadable time is never stale (the directory said nothing), and hours 0
// turns staleness off
s32 netBrowseIsStale(const char *updated, s64 now, s32 hours);
// 1 when the filter lets the row through
s32 netBrowseRowShown(const struct netbrowserow *row, const struct netbrowsefilter *f);

// this install: Perfect Dark, run by fojo. A server whose list entry names
// another game or another client is one this install cannot join: protocol
// versions only compare within one client. An entry that names neither is
// an operator's own file and is taken as fojo's, as before.
#define NETBROWSE_GAME   "pd"
#define NETBROWSE_CLIENT "fojo"
s32 netBrowseIsForeign(const char *game, const char *client);

#if !defined(NETBROWSE_TEST) && !defined(NETSERVERS_TEST)
// open the browser on the list file (no master server), or keep it open:
// anything that shows rows calls this while it does. It closes itself when
// nobody has called for a while.
void netBrowseOpen(void);
// read the file again and ask every server again
void netBrowseRefresh(void);
s32 netBrowseCount(void);
s32 netBrowseRow(s32 i, struct netbrowserow *out); // 1 when i is a row
// one line per row for a terminal or chat: what `servers` prints
void netBrowseLine(const struct netbrowserow *row, s32 n, char *out, u32 outlen);
// "Team Missions" | "Combat Simulator" | "?"
const char *netBrowseModeName(u8 mode);
// the stage as this install names it, or the row name when it has no such stage
void netBrowseStageLabel(const struct netbrowseinfo *info, char *out, u32 outlen);
// why a join would be turned away, "" when nothing says it would
void netBrowseWhyNot(const struct netbrowserow *row, char *out, u32 outlen);
s32 netBrowseOnlyNeedsSignin(const struct netbrowserow *row); // sign-in is the only thing in the way

// host side: this server, now (netbrowse.c)
void netBrowseDescribe(struct netbrowseinfo *out);
// this install's mod set, as the block carries it
u32 netBrowseModsDigest(u8 *outcount);
// the `servers` console verb
void netConServers(const char *arg);

// the filter both faces share, kept in pd.ini, and the stale threshold,
// Net.Browse.StaleHours
extern struct netbrowsefilter g_NetBrowseFilter;
extern s32 g_NetBrowseStaleHours;
// a face changed g_NetBrowseFilter: queue pd.ini to be written
void netBrowseFilterChanged(void);
// the rows g_NetBrowseFilter lets through, in list order
s32 netBrowseShownCount(void);
s32 netBrowseShownRow(s32 k);   // the row index of the k-th shown row, -1 past the end
s32 netBrowseShownPos(s32 row); // where a row sits among the shown, -1 when it is hidden

// netmenu.c: `servers menu`. NULL when the Online menu went up, else why not.
const char *netMenuOpenOnline(void);
#endif

#endif
