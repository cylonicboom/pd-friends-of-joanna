#include <string.h>
#include <stdio.h>
#include "types.h"
#include "system.h"
#include "fs.h"
#include "mod.h"
#include "net/netbuild.h"
#include "net/netbuildkeys.h"
#include "external/monocypher-ed25519.h"

// pd's side of net/netbuild.h: find the manifest beside the executable, say
// which channel signed it, and hash the mounted mods. The hashing itself is
// netbuildid.c.

static struct netbuild g_NetBuild;
static s32 g_NetBuildDone = 0;

const char *netBuildChannelName(u8 channel)
{
	switch (channel) {
	case NETBUILD_CHANNEL_STABLE: return "stable";
	case NETBUILD_CHANNEL_TEST: return "test";
	}
	return "unpublished";
}

static s32 netBuildUnhex(const char *hex, u8 *out, s32 n)
{
	if ((s32)strlen(hex) != n * 2) {
		return 0;
	}
	for (s32 i = 0; i < n * 2; i++) {
		const char c = hex[i];
		const s32 v = (c >= '0' && c <= '9') ? c - '0'
				: (c >= 'a' && c <= 'f') ? c - 'a' + 10
				: (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
		if (v < 0) {
			return 0;
		}
		if (i & 1) {
			out[i / 2] |= (u8)v;
		} else {
			out[i / 2] = (u8)(v << 4);
		}
	}
	return 1;
}

// one line of base64, as dossier.py writes a signature. returns the bytes
// decoded, or -1
static s32 netBuildUnbase64(const char *in, u32 len, u8 *out, s32 max)
{
	u32 acc = 0;
	s32 bits = 0, n = 0;

	for (u32 i = 0; i < len; i++) {
		const char c = in[i];
		s32 v;
		if (c >= 'A' && c <= 'Z') v = c - 'A';
		else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
		else if (c >= '0' && c <= '9') v = c - '0' + 52;
		else if (c == '+') v = 62;
		else if (c == '/') v = 63;
		else if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
		else return -1;
		acc = (acc << 6) | (u32)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (n >= max) {
				return -1;
			}
			out[n++] = (u8)(acc >> bits);
		}
	}
	return n;
}

// which channel's key signed these manifest bytes
static u8 netBuildChannelOf(const u8 *manifest, u32 len)
{
	u32 siglen = 0;
	char *sigtext;
	u8 sig[64];
	u8 channel = NETBUILD_CHANNEL_UNPUBLISHED;

	if (fsFileSize("$E/manifest.sig") < 0) {
		return channel;
	}
	sigtext = fsFileLoad("$E/manifest.sig", &siglen);
	if (!sigtext) {
		return channel;
	}
	if (netBuildUnbase64(sigtext, siglen, sig, sizeof(sig)) == 64) {
		static const struct { const char *hex; u8 channel; } keys[] = {
			{ NETBUILD_KEY_STABLE, NETBUILD_CHANNEL_STABLE },
			{ NETBUILD_KEY_TEST, NETBUILD_CHANNEL_TEST },
		};
		for (u32 i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
			u8 pub[32];
			if (netBuildUnhex(keys[i].hex, pub, 32) && crypto_ed25519_check(sig, pub, manifest, len) == 0) {
				channel = keys[i].channel;
				break;
			}
		}
		if (channel == NETBUILD_CHANNEL_UNPUBLISHED) {
			sysLogPrintf(LOG_NOTE, "NET: build: manifest.sig does not check out against a compiled-in key");
		}
	} else {
		sysLogPrintf(LOG_WARNING, "NET: build: manifest.sig is not one base64 ed25519 signature");
	}
	sysMemFree(sigtext);
	return channel;
}

static void netBuildFolderName(const char *dir, char *out, u32 outlen)
{
	u32 end = (u32)strlen(dir);
	while (end > 0 && (dir[end - 1] == '/' || dir[end - 1] == '\\')) {
		--end;
	}
	u32 start = end;
	while (start > 0 && dir[start - 1] != '/' && dir[start - 1] != '\\') {
		--start;
	}
	u32 len = end - start;
	if (len >= outlen) {
		len = outlen - 1;
	}
	memcpy(out, dir + start, len);
	out[len] = '\0';
}

// netmods.c's rule for "mounted": a roster folder with either file
static s32 netBuildModMounted(const char *dir)
{
	char path[FS_MAXPATH + 32];
	snprintf(path, sizeof(path), "%s/modconfig.txt", dir);
	if (fsFileSize(path) >= 0) {
		return 1;
	}
	snprintf(path, sizeof(path), "%s/filetable.dat", dir);
	return fsFileSize(path) >= 0;
}

const struct netbuild *netBuildLocal(void)
{
	struct netbuild *b = &g_NetBuild;
	char hex[NETBUILD_HEX_LEN + 1];

	if (g_NetBuildDone) {
		return b;
	}
	g_NetBuildDone = 1;
	memset(b, 0, sizeof(*b));

	// the bundle: manifest.json beside the executable, as promote ships it
	if (fsFileSize("$E/manifest.json") >= 0) {
		u32 len = 0;
		u8 *manifest = fsFileLoad("$E/manifest.json", &len);
		if (manifest) {
			b->hasbundle = 1;
			netBuildSha256(manifest, len, b->bundle);
			netBuildJsonString((const char *)manifest, len, "label", b->label, sizeof(b->label));
			netBuildJsonString((const char *)manifest, len, "commit", b->commit, sizeof(b->commit));
			b->channel = netBuildChannelOf(manifest, len);
			sysMemFree(manifest);
		}
	}
	if (!b->hasbundle) {
		// built here, not promoted: what the build itself knows
		snprintf(b->commit, sizeof(b->commit), "%s", VERSION_HASH);
		snprintf(b->label, sizeof(b->label), "%s", VERSION_HASH[0] ? VERSION_HASH : "unpublished");
	}

	// the mod set, in roster order
	modScanAllMods();
	for (u32 i = 0; i < g_NumModDirs && b->nummods < NETBUILD_MAX_MODS; i++) {
		if (!modDirs[i][0] || !netBuildModMounted(modDirs[i])) {
			continue;
		}
		struct netbuildmod *m = &b->mods[b->nummods];
		// a roster entry is often "$B/mods/<name>": opendir needs it spelled out
		char dir[FS_MAXPATH + 1];
		snprintf(dir, sizeof(dir), "%s", fsFullPath(modDirs[i]));
		netBuildFolderName(modDirs[i], m->name, sizeof(m->name));
		const s32 files = netBuildModHash(dir, m->hash);
		if (files < 0) {
			sysLogPrintf(LOG_WARNING, "NET: build: could not read all of %s; its hash will not match anybody's", modDirs[i]);
		}
		m->files = files < 0 ? 0 : (u32)files;
		netBuildHex(m->hash, hex);
		sysLogPrintf(LOG_NOTE, "NET: build: mod %s %.12s (%u files)", m->name, hex, m->files);
		b->nummods++;
	}
	netBuildModSetId(b->mods, b->nummods, b->modset);

	if (b->hasbundle) {
		netBuildHex(b->bundle, hex);
		sysLogPrintf(LOG_NOTE, "NET: build: bundle %.12s %s, %s", hex, b->label, netBuildChannelName(b->channel));
	} else {
		sysLogPrintf(LOG_NOTE, "NET: build: no manifest.json beside the executable: unpublished %s", b->label);
	}
	netBuildHex(b->modset, hex);
	sysLogPrintf(LOG_NOTE, "NET: build: mod set %.12s (%u mods)", hex, b->nummods);
	return b;
}

void netBuildWarm(void)
{
	netBuildLocal();
}
