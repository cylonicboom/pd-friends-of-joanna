/**
 * The block a server adds to its query reply, written and read. See
 * net/netbrowse.h for the layout. No pd dependencies:
 * tools/nettest/netbrowse_test.c builds this file on its own with
 * -DNETBROWSE_TEST.
 */

#include <string.h>

#ifdef NETBROWSE_TEST
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef int64_t s64;
#else
#include "platform.h"
#include "types.h"
#endif
#include "net/netbrowse.h"

#define BLOCK_VERSION 2 // 2: which build (hasbuild .. listed mods)
#define BLOCK_HEAD    5 // 'F' 'J' version, u16 body length

static s32 infoPutStr(u8 *dst, s32 at, s32 cap, const char *s, s32 max)
{
	s32 n = 0;

	while (n < max - 1 && s[n]) {
		n++;
	}
	if (at + 1 + n > cap) {
		return -1;
	}
	dst[at++] = (u8)n;
	memcpy(dst + at, s, n);
	return at + n;
}

s32 netBrowseInfoWrite(u8 *dst, s32 cap, const struct netbrowseinfo *in)
{
	const s32 seats = in->numseats > NETBROWSE_SEATS ? NETBROWSE_SEATS : in->numseats;
	s32 at = BLOCK_HEAD;

	if (cap < BLOCK_HEAD + 11 + seats * 2) {
		return 0;
	}
	dst[at++] = in->mode;
	dst[at++] = in->flags;
	dst[at++] = in->difficulty;
	dst[at++] = (u8)seats;
	for (s32 i = 0; i < seats; i++) {
		dst[at++] = in->seatrole[i];
		dst[at++] = in->seattaken[i];
	}
	dst[at++] = in->captainkind;
	dst[at++] = in->numcaptains;
	dst[at++] = in->nummods;
	dst[at++] = (u8)(in->modsdigest & 0xff);
	dst[at++] = (u8)((in->modsdigest >> 8) & 0xff);
	dst[at++] = (u8)((in->modsdigest >> 16) & 0xff);
	dst[at++] = (u8)((in->modsdigest >> 24) & 0xff);
	at = infoPutStr(dst, at, cap, in->stage, NETBROWSE_STAGE_LEN);
	if (at < 0) {
		return 0;
	}
	at = infoPutStr(dst, at, cap, in->captain, NETBROWSE_NAME_LEN);
	if (at < 0) {
		return 0;
	}

	// version 2: which build
	{
		const s32 listed = in->listed > NETBROWSE_LISTED ? NETBROWSE_LISTED : in->listed;
		if (at + 1 + NETBROWSE_HASH_LEN > cap) {
			return 0;
		}
		dst[at++] = in->hasbuild ? 1 : 0;
		if (in->hasbuild) {
			memcpy(dst + at, in->build, NETBROWSE_HASH_LEN);
		} else {
			memset(dst + at, 0, NETBROWSE_HASH_LEN);
		}
		at += NETBROWSE_HASH_LEN;
		at = infoPutStr(dst, at, cap, in->buildlabel, NETBROWSE_LABEL_LEN);
		if (at < 0 || at + 2 + NETBROWSE_HASH_LEN > cap) {
			return 0;
		}
		dst[at++] = in->channel;
		memcpy(dst + at, in->modset, NETBROWSE_HASH_LEN);
		at += NETBROWSE_HASH_LEN;
		dst[at++] = (u8)listed;
		for (s32 i = 0; i < listed; i++) {
			at = infoPutStr(dst, at, cap, in->mods[i].name, NETBROWSE_MODNAME_LEN);
			if (at < 0 || at + NETBROWSE_MODHASH_LEN > cap) {
				return 0;
			}
			memcpy(dst + at, in->mods[i].hash, NETBROWSE_MODHASH_LEN);
			at += NETBROWSE_MODHASH_LEN;
		}
	}

	const s32 body = at - BLOCK_HEAD;
	dst[0] = 'F';
	dst[1] = 'J';
	dst[2] = BLOCK_VERSION;
	dst[3] = (u8)(body & 0xff);
	dst[4] = (u8)((body >> 8) & 0xff);
	return at;
}

// a length-prefixed string into out[max]. what a row shows came off the
// network: control bytes and anything past ASCII become '?', so a name can
// not carry a newline into a log or a colour code into a menu
static s32 infoGetStr(const u8 *src, s32 at, s32 end, char *out, s32 max)
{
	if (at >= end) {
		return -1;
	}
	const s32 n = src[at++];
	if (at + n > end) {
		return -1;
	}
	s32 w = 0;
	for (s32 i = 0; i < n && w < max - 1; i++) {
		const u8 c = src[at + i];
		out[w++] = (c < 0x20 || c > 0x7e) ? '?' : (char)c;
	}
	out[w] = '\0';
	return at + n;
}

s32 netBrowseInfoRead(const u8 *src, s32 len, struct netbrowseinfo *out)
{
	if (len < BLOCK_HEAD || src[0] != 'F' || src[1] != 'J') {
		return 0;
	}
	if (src[2] < 1) {
		return -1;
	}
	const s32 body = src[3] | (src[4] << 8);
	const s32 end = BLOCK_HEAD + body;
	if (end > len) {
		return -1;
	}

	s32 at = BLOCK_HEAD;
	memset(out, 0, sizeof(*out));
	if (at + 4 > end) {
		return -1;
	}
	out->mode = src[at++];
	out->flags = src[at++];
	out->difficulty = src[at++];
	const s32 seats = src[at++];
	if (at + seats * 2 + 7 > end) {
		return -1;
	}
	for (s32 i = 0; i < seats; i++) {
		const u8 role = src[at++];
		const u8 taken = src[at++];
		if (i < NETBROWSE_SEATS) {
			// only the letters a browser knows how to name
			out->seatrole[i] = (role == 'b' || role == 'c' || role == 'a') ? role : '?';
			out->seattaken[i] = taken > NETBROWSE_SEAT_BUDDY ? NETBROWSE_SEAT_TAKEN : taken;
		}
	}
	out->numseats = (u8)(seats > NETBROWSE_SEATS ? NETBROWSE_SEATS : seats);
	out->captainkind = src[at++];
	out->numcaptains = src[at++];
	out->nummods = src[at++];
	out->modsdigest = (u32)src[at] | ((u32)src[at + 1] << 8) | ((u32)src[at + 2] << 16) | ((u32)src[at + 3] << 24);
	at += 4;
	at = infoGetStr(src, at, end, out->stage, NETBROWSE_STAGE_LEN);
	if (at < 0) {
		return -1;
	}
	at = infoGetStr(src, at, end, out->captain, NETBROWSE_NAME_LEN);
	if (at < 0) {
		return -1;
	}
	if (out->mode > NETBROWSE_MODE_TEAM) {
		out->mode = NETBROWSE_MODE_UNKNOWN;
	}
	if (out->difficulty > 3) {
		out->difficulty = 3;
	}

	// version 2: which build
	if (src[2] >= 2) {
		if (at + 1 + NETBROWSE_HASH_LEN > end) {
			return -1;
		}
		out->hasbuild = src[at++] ? 1 : 0;
		memcpy(out->build, src + at, NETBROWSE_HASH_LEN);
		at += NETBROWSE_HASH_LEN;
		if (!out->hasbuild) {
			memset(out->build, 0, NETBROWSE_HASH_LEN);
		}
		at = infoGetStr(src, at, end, out->buildlabel, NETBROWSE_LABEL_LEN);
		if (at < 0 || at + 2 + NETBROWSE_HASH_LEN > end) {
			return -1;
		}
		out->channel = src[at++];
		if (out->channel > NETBROWSE_CHANNEL_TEST) {
			out->channel = NETBROWSE_CHANNEL_UNPUBLISHED; // a channel we do not know vouches for nothing
		}
		memcpy(out->modset, src + at, NETBROWSE_HASH_LEN);
		at += NETBROWSE_HASH_LEN;
		const s32 listed = src[at++];
		for (s32 i = 0; i < listed; i++) {
			char name[NETBROWSE_MODNAME_LEN] = {0};
			at = infoGetStr(src, at, end, name, NETBROWSE_MODNAME_LEN);
			if (at < 0 || at + NETBROWSE_MODHASH_LEN > end) {
				return -1;
			}
			if (i < NETBROWSE_LISTED) {
				memcpy(out->mods[i].name, name, sizeof(name));
				memcpy(out->mods[i].hash, src + at, NETBROWSE_MODHASH_LEN);
			}
			at += NETBROWSE_MODHASH_LEN;
		}
		out->listed = (u8)(listed > NETBROWSE_LISTED ? NETBROWSE_LISTED : listed);
		out->hasbuildinfo = 1;
	}
	// a later version's extra fields sit between `at` and `end`: stepped over
	return end;
}

// FNV-1a over the lowercased name, a NUL, and the version; the per-mod
// hashes are summed so the order the folders were found in does not matter
u32 netBrowseModsDigestAdd(u32 digest, const char *name, const char *version)
{
	u32 h = 2166136261u;

	for (const char *p = name; *p; p++) {
		u8 c = (u8)*p;
		if (c >= 'A' && c <= 'Z') {
			c = (u8)(c + 32);
		}
		h = (h ^ c) * 16777619u;
	}
	h = (h ^ 0) * 16777619u;
	for (const char *p = version; *p; p++) {
		h = (h ^ (u8)*p) * 16777619u;
	}
	return digest + h;
}

// ---------------------------------------------------------------- which rows show

static s32 timeDigits(const char **p, s32 n, s32 *out)
{
	s32 v = 0;
	for (s32 i = 0; i < n; i++) {
		const char c = (*p)[i];
		if (c < '0' || c > '9') {
			return 0;
		}
		v = v * 10 + (c - '0');
	}
	*p += n;
	*out = v;
	return 1;
}

// days since 1970-01-01 of a civil date (Howard Hinnant's days_from_civil)
static s64 timeDays(s32 y, s32 m, s32 d)
{
	y -= m <= 2;
	const s64 era = (y >= 0 ? y : y - 399) / 400;
	const s64 yoe = y - era * 400;
	const s64 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	const s64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

s32 netBrowseParseTime(const char *iso, s64 *out)
{
	const char *p = iso;
	s32 y, mo, d, h, mi, sec, oh = 0, om = 0, sign = 0;

	if (!p || !timeDigits(&p, 4, &y) || *p++ != '-' || !timeDigits(&p, 2, &mo) || *p++ != '-'
			|| !timeDigits(&p, 2, &d) || (*p != 'T' && *p != 't' && *p != ' ')) {
		return 0;
	}
	p++;
	if (!timeDigits(&p, 2, &h) || *p++ != ':' || !timeDigits(&p, 2, &mi) || *p++ != ':' || !timeDigits(&p, 2, &sec)) {
		return 0;
	}
	if (*p == '.') { // fractions of a second: read past them
		p++;
		if (*p < '0' || *p > '9') {
			return 0;
		}
		while (*p >= '0' && *p <= '9') {
			p++;
		}
	}
	if (*p == 'Z' || *p == 'z') {
		p++;
	} else if (*p == '+' || *p == '-') {
		sign = *p++ == '-' ? -1 : 1;
		if (!timeDigits(&p, 2, &oh) || *p++ != ':' || !timeDigits(&p, 2, &om) || oh > 23 || om > 59) {
			return 0;
		}
	} else {
		return 0; // no zone: not a time anyone can compare
	}
	if (*p || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || sec > 60) {
		return 0;
	}
	*out = timeDays(y, mo, d) * 86400 + h * 3600 + mi * 60 + sec - sign * (oh * 3600 + om * 60);
	return 1;
}

s32 netBrowseIsStale(const char *updated, s64 now, s32 hours)
{
	s64 t;

	if (hours <= 0 || !updated || !updated[0] || !netBrowseParseTime(updated, &t)) {
		return 0;
	}
	return now - t > (s64)hours * 3600;
}

s32 netBrowseIsForeign(const char *game, const char *client)
{
	return (game && game[0] && strcmp(game, NETBROWSE_GAME) != 0)
			|| (client && client[0] && strcmp(client, NETBROWSE_CLIENT) != 0);
}

s32 netBrowseRowShown(const struct netbrowserow *row, const struct netbrowsefilter *f)
{
	const s32 up = row->state == NETBROWSE_UP;

	// another game or port first: whatever else it says, this install
	// cannot join it
	if (row->foreign && !f->showforeign) {
		return 0;
	}

	if (row->state == NETBROWSE_SILENT && !f->showsilent) {
		return 0;
	}
	if (row->stale && !f->showstale) {
		return 0;
	}
	// the rest asks what the server said: a row that has not said it is not
	// shown under a filter that needs it, and turns up once it has
	if (f->mode && !(up && row->hasinfo && row->info.mode == f->mode)) {
		return 0;
	}
	if (f->mymods && !(up && row->hasinfo && row->modsmatch)) {
		return 0;
	}
	if (f->nosignin && up && row->hasinfo && (row->info.flags & NETBROWSE_F_SIGNIN)) {
		return 0;
	}
	if (f->openseats) {
		s32 room = 0;
		if (!up) {
			return 0;
		}
		if (row->hasinfo && row->info.mode == NETBROWSE_MODE_TEAM) {
			for (s32 i = 0; i < row->info.numseats; i++) {
				room |= row->info.seattaken[i] == NETBROWSE_SEAT_OPEN;
			}
		} else {
			room = !row->maxplayers || row->players < row->maxplayers;
		}
		if (!room) {
			return 0;
		}
	}
	return 1;
}
