/**
 * The server list, read from a file. See net/netservers.h.
 *
 * The parser below is the only JSON reader in pd and it is deliberately
 * small: objects, arrays, strings, numbers and the three literals, 32
 * levels deep at most. It keeps the handful of keys a row needs and steps
 * over everything else, so the file can grow fields without a pd change.
 * It has no pd dependencies; tools/nettest/netservers_test.c builds it on
 * its own with -DNETSERVERS_TEST.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>

#ifdef NETSERVERS_TEST
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
#else
#include "platform.h"
#include "types.h"
#include "config.h"
#include "system.h"
#include "fs.h"
#endif
#include "net/netservers.h"

#define JS_MAX_DEPTH    32
#define JS_DEFAULT_PORT 27100

struct js {
	const char *p;
	const char *err;
};

static void jsWs(struct js *j)
{
	while (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n') {
		j->p++;
	}
}

static s32 jsFail(struct js *j, const char *why)
{
	if (!j->err) {
		j->err = why;
	}
	return 0;
}

static s32 jsHex4(const char *p, u32 *out)
{
	u32 v = 0;
	for (s32 i = 0; i < 4; i++) {
		const char c = p[i];
		v <<= 4;
		if (c >= '0' && c <= '9') v |= (u32)(c - '0');
		else if (c >= 'a' && c <= 'f') v |= (u32)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F') v |= (u32)(c - 'A' + 10);
		else return 0;
	}
	*out = v;
	return 1;
}

// append one byte to out, always leaving room for the terminator
static void jsPut(char *out, u32 outlen, u32 *n, char c)
{
	if (out && *n + 1 < outlen) {
		out[(*n)++] = c;
	}
}

static void jsPutUtf8(char *out, u32 outlen, u32 *n, u32 cp)
{
	// never split a sequence: write it whole or not at all
	const u32 need = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
	if (!out || *n + need >= outlen) {
		return;
	}
	if (need == 1) {
		out[(*n)++] = (char)cp;
	} else if (need == 2) {
		out[(*n)++] = (char)(0xc0 | (cp >> 6));
		out[(*n)++] = (char)(0x80 | (cp & 0x3f));
	} else if (need == 3) {
		out[(*n)++] = (char)(0xe0 | (cp >> 12));
		out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3f));
		out[(*n)++] = (char)(0x80 | (cp & 0x3f));
	} else {
		out[(*n)++] = (char)(0xf0 | (cp >> 18));
		out[(*n)++] = (char)(0x80 | ((cp >> 12) & 0x3f));
		out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3f));
		out[(*n)++] = (char)(0x80 | (cp & 0x3f));
	}
}

/**
 * A string. out may be NULL to step over it. Control characters, raw or
 * escaped, become spaces: these strings end up on screen and in a log.
 */
static s32 jsStr(struct js *j, char *out, u32 outlen)
{
	u32 n = 0;
	if (*j->p != '"') {
		return jsFail(j, "expected a string");
	}
	j->p++;
	while (*j->p && *j->p != '"') {
		unsigned char c = (unsigned char)*j->p++;
		if (c == '\\') {
			const char e = *j->p;
			if (!e) {
				break;
			}
			j->p++;
			switch (e) {
				case '"': case '\\': case '/': jsPut(out, outlen, &n, e); break;
				case 'b': case 'f': case 'n': case 'r': case 't': jsPut(out, outlen, &n, ' '); break;
				case 'u': {
					u32 cp;
					if (!jsHex4(j->p, &cp)) {
						return jsFail(j, "bad \\u escape");
					}
					j->p += 4;
					if (cp >= 0xd800 && cp <= 0xdbff) {
						u32 lo;
						if (j->p[0] == '\\' && j->p[1] == 'u' && jsHex4(j->p + 2, &lo) && lo >= 0xdc00 && lo <= 0xdfff) {
							j->p += 6;
							cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
						} else {
							cp = '?';
						}
					} else if (cp >= 0xdc00 && cp <= 0xdfff) {
						cp = '?';
					}
					if (cp < 0x20 || cp == 0x7f) {
						cp = ' ';
					}
					jsPutUtf8(out, outlen, &n, cp);
					break;
				}
				default:
					return jsFail(j, "bad escape");
			}
		} else {
			jsPut(out, outlen, &n, (c < 0x20 || c == 0x7f) ? ' ' : (char)c);
		}
	}
	if (*j->p != '"') {
		return jsFail(j, "unterminated string");
	}
	j->p++;
	if (out && outlen) {
		out[n] = '\0';
	}
	return 1;
}

static s32 jsNum(struct js *j, double *out)
{
	char *end = NULL;
	const double v = strtod(j->p, &end);
	if (end == j->p) {
		return jsFail(j, "expected a number");
	}
	j->p = end;
	if (out) {
		*out = v;
	}
	return 1;
}

static s32 jsLit(struct js *j, const char *word)
{
	const size_t len = strlen(word);
	if (strncmp(j->p, word, len) != 0) {
		return 0;
	}
	j->p += len;
	return 1;
}

// step over any value
static s32 jsSkip(struct js *j, s32 depth)
{
	jsWs(j);
	if (depth > JS_MAX_DEPTH) {
		return jsFail(j, "nested too deep");
	}
	const char c = *j->p;
	if (c == '"') {
		return jsStr(j, NULL, 0);
	}
	if (c == '{' || c == '[') {
		const char close = c == '{' ? '}' : ']';
		j->p++;
		jsWs(j);
		if (*j->p == close) {
			j->p++;
			return 1;
		}
		for (;;) {
			jsWs(j);
			if (c == '{') {
				if (!jsStr(j, NULL, 0)) {
					return 0;
				}
				jsWs(j);
				if (*j->p != ':') {
					return jsFail(j, "expected ':'");
				}
				j->p++;
			}
			if (!jsSkip(j, depth + 1)) {
				return 0;
			}
			jsWs(j);
			if (*j->p == ',') {
				j->p++;
				continue;
			}
			if (*j->p == close) {
				j->p++;
				return 1;
			}
			return jsFail(j, c == '{' ? "expected ',' or '}'" : "expected ',' or ']'");
		}
	}
	if (jsLit(j, "true") || jsLit(j, "false") || jsLit(j, "null")) {
		return 1;
	}
	return jsNum(j, NULL);
}

// a string, or null/anything else stepped over and left empty
static s32 jsStrOrSkip(struct js *j, char *out, u32 outlen)
{
	jsWs(j);
	if (*j->p == '"') {
		return jsStr(j, out, outlen);
	}
	return jsSkip(j, 1);
}

// a whole number in [0, max], or anything else stepped over and left alone
static s32 jsUintOrSkip(struct js *j, u32 max, u32 *out)
{
	jsWs(j);
	if ((*j->p >= '0' && *j->p <= '9') || *j->p == '-') {
		double v;
		if (!jsNum(j, &v)) {
			return 0;
		}
		if (v >= 0.0 && v <= (double)max && v == (double)(u32)v) {
			*out = (u32)v;
		}
		return 1;
	}
	return jsSkip(j, 1);
}

/**
 * A host is a DNS name or an address literal: letters, digits, '.', '-',
 * '_', ':' and '%' (v6 and its zone), with or without its own brackets.
 * Anything else is not a host and the row is dropped, so nothing odd from
 * the file reaches the address parser or the screen.
 */
static s32 netServersHostOk(const char *h)
{
	if (!*h) {
		return 0;
	}
	for (; *h; h++) {
		const char c = *h;
		const s32 ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
				|| c == '.' || c == '-' || c == '_' || c == ':' || c == '%' || c == '[' || c == ']';
		if (!ok) {
			return 0;
		}
	}
	return 1;
}

static s32 netServersEntry(struct js *j, struct netlistentry *e)
{
	char account[NET_SERVERS_WHO_LEN] = "";
	u32 port = JS_DEFAULT_PORT;
	u32 proto = 0;
	u32 standing = 0;

	memset(e, 0, sizeof(*e));
	jsWs(j);
	if (*j->p != '{') {
		return jsFail(j, "a server is not an object");
	}
	j->p++;
	jsWs(j);
	if (*j->p == '}') {
		j->p++;
		return 1;
	}
	for (;;) {
		char key[24];
		jsWs(j);
		if (!jsStr(j, key, sizeof(key))) {
			return 0;
		}
		jsWs(j);
		if (*j->p != ':') {
			return jsFail(j, "expected ':'");
		}
		j->p++;

		s32 ok;
		if (!strcmp(key, "name")) {
			ok = jsStrOrSkip(j, e->name, sizeof(e->name));
		} else if (!strcmp(key, "host")) {
			ok = jsStrOrSkip(j, e->host, sizeof(e->host));
		} else if (!strcmp(key, "port")) {
			ok = jsUintOrSkip(j, 65535, &port);
		} else if (!strcmp(key, "proto")) {
			ok = jsUintOrSkip(j, 0x7fffffff, &proto);
		} else if (!strcmp(key, "captain_name")) {
			ok = jsStrOrSkip(j, e->captain, sizeof(e->captain));
		} else if (!strcmp(key, "captain")) {
			ok = jsStrOrSkip(j, account, sizeof(account));
		} else if (!strcmp(key, "updated_at")) {
			ok = jsStrOrSkip(j, e->updated, sizeof(e->updated));
		} else if (!strcmp(key, "game")) {
			ok = jsStrOrSkip(j, e->game, sizeof(e->game));
		} else if (!strcmp(key, "client")) {
			ok = jsStrOrSkip(j, e->client, sizeof(e->client));
		} else if (!strcmp(key, "standing")) {
			jsWs(j);
			if (*j->p == '[') {
				j->p++;
				jsWs(j);
				ok = 1;
				if (*j->p == ']') {
					j->p++;
				} else {
					for (;;) {
						if (!jsSkip(j, 2)) {
							ok = 0;
							break;
						}
						standing++;
						jsWs(j);
						if (*j->p == ',') {
							j->p++;
							continue;
						}
						if (*j->p == ']') {
							j->p++;
							break;
						}
						ok = jsFail(j, "expected ',' or ']'");
						break;
					}
				}
			} else {
				ok = jsSkip(j, 1);
			}
		} else {
			ok = jsSkip(j, 1);
		}
		if (!ok) {
			return 0;
		}

		jsWs(j);
		if (*j->p == ',') {
			j->p++;
			continue;
		}
		if (*j->p == '}') {
			j->p++;
			break;
		}
		return jsFail(j, "expected ',' or '}'");
	}

	if (!e->captain[0]) {
		snprintf(e->captain, sizeof(e->captain), "%s", account);
	}
	e->port = (u16)(port ? port : JS_DEFAULT_PORT);
	e->proto = proto;
	e->standing = (u8)(standing > 255 ? 255 : standing);
	return 1;
}

s32 netServersParse(const char *json, struct netlistentry *out, s32 max, s32 *skipped, char *err, u32 errlen)
{
	struct js j = { json, NULL };
	s32 count = 0;
	s32 drop = 0;
	s32 sawlist = 0;

	if (err && errlen) {
		err[0] = '\0';
	}
	if (skipped) {
		*skipped = 0;
	}

	// a UTF-8 byte order mark, if an editor left one
	if ((unsigned char)j.p[0] == 0xef && (unsigned char)j.p[1] == 0xbb && (unsigned char)j.p[2] == 0xbf) {
		j.p += 3;
	}
	jsWs(&j);
	if (*j.p != '{') {
		jsFail(&j, "does not start with '{'");
		goto fail;
	}
	j.p++;
	jsWs(&j);
	if (*j.p == '}') {
		j.p++;
		goto done;
	}
	for (;;) {
		char key[16];
		jsWs(&j);
		if (!jsStr(&j, key, sizeof(key))) {
			goto fail;
		}
		jsWs(&j);
		if (*j.p != ':') {
			jsFail(&j, "expected ':'");
			goto fail;
		}
		j.p++;
		jsWs(&j);
		if (!strcmp(key, "servers") && *j.p == '[') {
			sawlist = 1;
			j.p++;
			jsWs(&j);
			if (*j.p == ']') {
				j.p++;
			} else {
				for (;;) {
					struct netlistentry e;
					if (!netServersEntry(&j, &e)) {
						goto fail;
					}
					if (!e.name[0] || !netServersHostOk(e.host)) {
						drop++;
					} else if (count < max) {
						out[count++] = e;
					} else {
						drop++;
					}
					jsWs(&j);
					if (*j.p == ',') {
						j.p++;
						continue;
					}
					if (*j.p == ']') {
						j.p++;
						break;
					}
					jsFail(&j, "expected ',' or ']'");
					goto fail;
				}
			}
		} else if (!jsSkip(&j, 1)) {
			goto fail;
		}
		jsWs(&j);
		if (*j.p == ',') {
			j.p++;
			continue;
		}
		if (*j.p == '}') {
			j.p++;
			break;
		}
		jsFail(&j, "expected ',' or '}'");
		goto fail;
	}

done:
	if (!sawlist) {
		jsFail(&j, "no \"servers\" list");
		goto fail;
	}
	if (skipped) {
		*skipped = drop;
	}
	return count;

fail:
	if (err && errlen) {
		snprintf(err, errlen, "%s (byte %d)", j.err ? j.err : "not a servers file", (s32)(j.p - json));
	}
	return -1;
}

void netServersAddr(const struct netlistentry *e, char *out, u32 outlen)
{
	if (strchr(e->host, ':') && e->host[0] != '[') {
		snprintf(out, outlen, "[%s]:%u", e->host, (u32)e->port);
	} else {
		snprintf(out, outlen, "%s:%u", e->host, (u32)e->port);
	}
}

#ifndef NETSERVERS_TEST

char g_NetServersFile[256] = "$S/servers.json"; // Net.ServersFile

static struct netlistentry s_entries[NET_SERVERS_MAX];
static s32 s_count = 0;
static char s_error[160] = "";
static char s_path[FS_MAXPATH + 1] = "";
static time_t s_mtime = 0;
static off_t s_size = 0;
static time_t s_lastcheck = 0;
static s32 s_loaded = 0;

const char *netServersPath(void)
{
	// fsFullPath answers from a buffer every caller shares; keep our own copy
	snprintf(s_path, sizeof(s_path), "%s", g_NetServersFile[0] ? fsFullPath(g_NetServersFile) : "");
	return s_path;
}

// mtime and size together: a file rewritten twice inside one second keeps
// its mtime, and a read that caught a write halfway must not be the last word
static time_t netServersStat(const char *path, off_t *size)
{
	struct stat st;
	if (!path[0] || stat(path, &st) != 0) {
		*size = 0;
		return 0;
	}
	*size = st.st_size;
	return st.st_mtime;
}

s32 netServersReload(void)
{
	static char buf[NET_SERVERS_FILE_MAX + 1];
	static struct netlistentry fresh[NET_SERVERS_MAX];
	const char *path = netServersPath();

	s_loaded = 1;
	s_error[0] = '\0';
	s_mtime = netServersStat(path, &s_size);
	s_lastcheck = time(NULL);

	// no file is no list. a file that is there but cannot be read as one
	// (below) keeps the last good list on screen, with the reason beside it.
	if (!path[0]) {
		s_count = 0;
		snprintf(s_error, sizeof(s_error), "Net.ServersFile is empty");
		return -1;
	}
	FILE *f = fopen(path, "rb");
	if (!f) {
		s_count = 0;
		snprintf(s_error, sizeof(s_error), "no file there yet");
		return -1;
	}
	const size_t n = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	if (n > NET_SERVERS_FILE_MAX) {
		snprintf(s_error, sizeof(s_error), "larger than %d KB, not read", NET_SERVERS_FILE_MAX / 1024);
		sysLogPrintf(LOG_WARNING, "NET: servers: %s is %s", path, s_error);
		return -1;
	}
	buf[n] = '\0';
	if (strlen(buf) != n) {
		snprintf(s_error, sizeof(s_error), "has a zero byte in it, not read");
		sysLogPrintf(LOG_WARNING, "NET: servers: %s %s", path, s_error);
		return -1;
	}

	s32 skipped = 0;
	const s32 count = netServersParse(buf, fresh, NET_SERVERS_MAX, &skipped, s_error, sizeof(s_error));
	if (count < 0) {
		sysLogPrintf(LOG_WARNING, "NET: servers: %s: %s", path, s_error);
		return -1;
	}
	memcpy(s_entries, fresh, sizeof(s_entries));
	s_count = count;
	sysLogPrintf(LOG_NOTE, "NET: servers: %d from %s%s", count, path, skipped ? " (some rows skipped: no name, no usable host, or past the limit)" : "");
	return count;
}

s32 netServersPoll(void)
{
	const time_t now = time(NULL);
	if (s_loaded && now == s_lastcheck) {
		return 0;
	}
	if (!s_loaded) {
		netServersReload();
		return 1;
	}
	s_lastcheck = now;
	off_t size;
	if (netServersStat(netServersPath(), &size) != s_mtime || size != s_size) {
		netServersReload();
		return 1;
	}
	return 0;
}

s32 netServersCount(void)
{
	return s_count;
}

const struct netlistentry *netServersGet(s32 i)
{
	return (i >= 0 && i < s_count) ? &s_entries[i] : NULL;
}

const char *netServersError(void)
{
	return s_error;
}

PD_CONSTRUCTOR static void netServersConfigInit(void)
{
	configRegisterString("Net.ServersFile", g_NetServersFile, sizeof(g_NetServersFile));
}

#endif
