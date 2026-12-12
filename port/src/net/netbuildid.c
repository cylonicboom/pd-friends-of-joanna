/**
 * Which build this is, the parts with no pd in them: sha256, a manifest's
 * label, a mod folder's hash and the mod set id. See net/netbuild.h for the
 * exact bytes each id is taken over. tools/nettest/netbuild_test.c builds
 * this file on its own with -DNETBUILD_TEST, and checks it against
 * tools/ci/dossier.py.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

#ifdef NETBUILD_TEST
#include <stdint.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
#else
#include "platform.h"
#include "types.h"
#endif
#include "net/netbuild.h"

// ---------------------------------------------------------------- sha256

static const u32 s_k[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256Block(u32 st[8], const u8 *p)
{
	u32 w[64];

	for (s32 i = 0; i < 16; i++) {
		w[i] = ((u32)p[i * 4] << 24) | ((u32)p[i * 4 + 1] << 16) | ((u32)p[i * 4 + 2] << 8) | (u32)p[i * 4 + 3];
	}
	for (s32 i = 16; i < 64; i++) {
		const u32 s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
		const u32 s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}

	u32 a = st[0], b = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], h = st[7];
	for (s32 i = 0; i < 64; i++) {
		const u32 t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + s_k[i] + w[i];
		const u32 t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	st[0] += a; st[1] += b; st[2] += c; st[3] += d;
	st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

void netBuildSha256Init(struct netbuildsha256 *c)
{
	static const u32 iv[8] = {
		0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
	};
	memcpy(c->state, iv, sizeof(iv));
	c->bytes = 0;
	c->fill = 0;
}

void netBuildSha256Add(struct netbuildsha256 *c, const void *data, u32 len)
{
	const u8 *p = (const u8 *)data;

	c->bytes += len;
	while (len > 0) {
		if (c->fill == 0 && len >= 64) {
			sha256Block(c->state, p);
			p += 64;
			len -= 64;
			continue;
		}
		u32 n = 64 - c->fill;
		if (n > len) {
			n = len;
		}
		memcpy(c->block + c->fill, p, n);
		c->fill += n;
		p += n;
		len -= n;
		if (c->fill == 64) {
			sha256Block(c->state, c->block);
			c->fill = 0;
		}
	}
}

void netBuildSha256End(struct netbuildsha256 *c, u8 out[NETBUILD_HASH_LEN])
{
	const u64 bits = c->bytes * 8;

	c->block[c->fill++] = 0x80;
	if (c->fill > 56) {
		memset(c->block + c->fill, 0, 64 - c->fill);
		sha256Block(c->state, c->block);
		c->fill = 0;
	}
	memset(c->block + c->fill, 0, 56 - c->fill);
	for (s32 i = 0; i < 8; i++) {
		c->block[56 + i] = (u8)(bits >> (56 - i * 8));
	}
	sha256Block(c->state, c->block);
	for (s32 i = 0; i < 8; i++) {
		out[i * 4] = (u8)(c->state[i] >> 24);
		out[i * 4 + 1] = (u8)(c->state[i] >> 16);
		out[i * 4 + 2] = (u8)(c->state[i] >> 8);
		out[i * 4 + 3] = (u8)c->state[i];
	}
	memset(c, 0, sizeof(*c));
}

void netBuildSha256(const void *data, u32 len, u8 out[NETBUILD_HASH_LEN])
{
	struct netbuildsha256 c;
	netBuildSha256Init(&c);
	netBuildSha256Add(&c, data, len);
	netBuildSha256End(&c, out);
}

s32 netBuildSha256File(const char *path, u8 out[NETBUILD_HASH_LEN], u64 *size)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		return 0;
	}

	static u8 buf[1 << 16];
	struct netbuildsha256 c;
	size_t n;
	s32 ok = 1;

	netBuildSha256Init(&c);
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
		netBuildSha256Add(&c, buf, (u32)n);
	}
	if (ferror(f)) {
		ok = 0;
	}
	fclose(f);
	if (size) {
		*size = c.bytes;
	}
	netBuildSha256End(&c, out);
	return ok;
}

void netBuildHex(const u8 *hash, char *out)
{
	static const char digits[] = "0123456789abcdef";
	for (s32 i = 0; i < NETBUILD_HASH_LEN; i++) {
		out[i * 2] = digits[hash[i] >> 4];
		out[i * 2 + 1] = digits[hash[i] & 15];
	}
	out[NETBUILD_HEX_LEN] = '\0';
}

// ---------------------------------------------------------------- the manifest

// past one json value starting at p (string, object, array, or a bare word).
// returns end on anything it cannot follow
static const char *jsonSkip(const char *p, const char *end)
{
	if (p >= end) {
		return end;
	}
	if (*p == '"') {
		for (p++; p < end; p++) {
			if (*p == '\\') {
				p++;
			} else if (*p == '"') {
				return p + 1;
			}
		}
		return end;
	}
	if (*p == '{' || *p == '[') {
		s32 depth = 0;
		while (p < end) {
			if (*p == '"') {
				p = jsonSkip(p, end);
				continue;
			}
			if (*p == '{' || *p == '[') {
				depth++;
			} else if (*p == '}' || *p == ']') {
				if (--depth == 0) {
					return p + 1;
				}
			}
			p++;
		}
		return end;
	}
	while (p < end && *p != ',' && *p != '}' && *p != ']') {
		p++;
	}
	return p;
}

static const char *jsonSpace(const char *p, const char *end)
{
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
		p++;
	}
	return p;
}

// unescape the json string at p (on its opening quote) into out. \uXXXX past
// ascii becomes '?': a label is for people, and nothing compares it
static void jsonUnescape(const char *p, const char *end, char *out, u32 outlen)
{
	u32 w = 0;

	for (p++; p < end && *p != '"' && w + 1 < outlen; p++) {
		char c = *p;
		if (c == '\\' && p + 1 < end) {
			c = *++p;
			switch (c) {
			case 'n': c = '\n'; break;
			case 't': c = '\t'; break;
			case 'r': c = '\r'; break;
			case 'b': c = '\b'; break;
			case 'f': c = '\f'; break;
			case 'u': {
				u32 v = 0;
				s32 i;
				for (i = 0; i < 4 && p + 1 < end; i++) {
					const char h = *++p;
					v = v * 16 + (u32)(h >= 'a' ? h - 'a' + 10 : h >= 'A' ? h - 'A' + 10 : h - '0');
				}
				c = v < 0x80 ? (char)v : '?';
				break;
			}
			default: break; // \" \\ \/
			}
		}
		out[w++] = c;
	}
	out[w] = '\0';
}

s32 netBuildJsonString(const char *json, u32 len, const char *key, char *out, u32 outlen)
{
	const char *end = json + len;
	const char *p = jsonSpace(json, end);
	const u32 keylen = (u32)strlen(key);

	if (outlen) {
		out[0] = '\0';
	}
	if (p >= end || *p != '{') {
		return 0;
	}
	p++;
	while (1) {
		p = jsonSpace(p, end);
		if (p >= end || *p != '"') {
			return 0;
		}
		const char *k = p;
		p = jsonSkip(p, end);
		const s32 match = (u32)(p - k) == keylen + 2 && memcmp(k + 1, key, keylen) == 0;
		p = jsonSpace(p, end);
		if (p >= end || *p != ':') {
			return 0;
		}
		p = jsonSpace(p + 1, end);
		if (match) {
			if (p >= end || *p != '"' || !outlen) {
				return 0;
			}
			jsonUnescape(p, end, out, outlen);
			return 1;
		}
		p = jsonSpace(jsonSkip(p, end), end);
		if (p >= end || *p != ',') {
			return 0;
		}
		p++;
	}
}

// ---------------------------------------------------------------- mod folders

struct modfile {
	char *path; // relative, '/'-separated
	u64 size;
	u8 hash[NETBUILD_HASH_LEN];
};

struct modwalk {
	struct modfile *files;
	s32 count, cap;
	s32 failed;
};

#define MODWALK_DEPTH 24 // symlinks are followed: a loop ends here

static void modWalk(struct modwalk *w, const char *root, const char *rel, s32 depth)
{
	char dirpath[4096];
	snprintf(dirpath, sizeof(dirpath), "%s%s%s", root, rel[0] ? "/" : "", rel);

	DIR *dr = opendir(dirpath);
	if (!dr) {
		w->failed = 1;
		return;
	}
	if (depth > MODWALK_DEPTH) {
		closedir(dr);
		w->failed = 1;
		return;
	}

	struct dirent *de;
	while ((de = readdir(dr)) != NULL) {
		if (de->d_name[0] == '.') {
			continue; // . .. and hidden files: Finder's .DS_Store, an editor's swap
		}
		char sub[4096], full[4096];
		if ((size_t)snprintf(sub, sizeof(sub), "%s%s%s", rel, rel[0] ? "/" : "", de->d_name) >= sizeof(sub)
				|| (size_t)snprintf(full, sizeof(full), "%s/%s", root, sub) >= sizeof(full)) {
			w->failed = 1; // a path this long would hash as some other path
			continue;
		}

		struct stat st;
		if (stat(full, &st) != 0) {
			continue; // a dangling link: nothing anybody could load
		}
		if (S_ISDIR(st.st_mode)) {
			modWalk(w, root, sub, depth + 1);
			continue;
		}
		if (!S_ISREG(st.st_mode)) {
			continue;
		}
		if (w->count == w->cap) {
			const s32 cap = w->cap ? w->cap * 2 : 64;
			struct modfile *grown = (struct modfile *)realloc(w->files, (size_t)cap * sizeof(*grown));
			if (!grown) {
				w->failed = 1;
				break;
			}
			w->files = grown;
			w->cap = cap;
		}
		struct modfile *f = &w->files[w->count];
		f->path = (char *)malloc(strlen(sub) + 1);
		if (!f->path) {
			w->failed = 1;
			break;
		}
		strcpy(f->path, sub);
		if (!netBuildSha256File(full, f->hash, &f->size)) {
			free(f->path);
			w->failed = 1;
			continue;
		}
		w->count++;
	}
	closedir(dr);
}

static int modFileCmp(const void *a, const void *b)
{
	// strcmp compares as unsigned char: the byte order dossier.py sorts in
	return strcmp(((const struct modfile *)a)->path, ((const struct modfile *)b)->path);
}

s32 netBuildModHash(const char *dir, u8 out[NETBUILD_HASH_LEN])
{
	struct modwalk w;
	memset(&w, 0, sizeof(w));

	{
		struct stat st;
		if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
			return -1;
		}
	}
	modWalk(&w, dir, "", 0);
	if (w.count > 1) {
		qsort(w.files, (size_t)w.count, sizeof(*w.files), modFileCmp);
	}

	struct netbuildsha256 c;
	netBuildSha256Init(&c);
	netBuildSha256Add(&c, "fojo-mod/1\n", 11);
	for (s32 i = 0; i < w.count; i++) {
		char num[24], hex[NETBUILD_HEX_LEN + 1];
		const s32 n = snprintf(num, sizeof(num), "%llu", (unsigned long long)w.files[i].size);
		netBuildHex(w.files[i].hash, hex);
		netBuildSha256Add(&c, w.files[i].path, (u32)strlen(w.files[i].path) + 1); // with its NUL
		netBuildSha256Add(&c, num, (u32)n + 1);
		netBuildSha256Add(&c, hex, NETBUILD_HEX_LEN);
		netBuildSha256Add(&c, "\n", 1);
		free(w.files[i].path);
	}
	netBuildSha256End(&c, out);
	free(w.files);
	return w.failed ? -1 : w.count;
}

void netBuildModSetId(const struct netbuildmod *mods, s32 n, u8 out[NETBUILD_HASH_LEN])
{
	struct netbuildsha256 c;
	netBuildSha256Init(&c);
	netBuildSha256Add(&c, "fojo-modset/1\n", 14);
	for (s32 i = 0; i < n; i++) {
		char name[sizeof(mods[i].name)], hex[NETBUILD_HEX_LEN + 1];
		u32 len = 0;
		for (; len < sizeof(name) - 1 && mods[i].name[len]; len++) {
			const char ch = mods[i].name[len];
			name[len] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch;
		}
		name[len] = '\0';
		netBuildHex(mods[i].hash, hex);
		netBuildSha256Add(&c, name, len + 1);
		netBuildSha256Add(&c, hex, NETBUILD_HEX_LEN);
		netBuildSha256Add(&c, "\n", 1);
	}
	netBuildSha256End(&c, out);
}
