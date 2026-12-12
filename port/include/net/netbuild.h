#ifndef _IN_NET_NETBUILD_H
#define _IN_NET_NETBUILD_H

/**
 * Which build this is: the feature where pd can say which build it is
 * (updater plan "The guest room keeps every build", board c-updater-dossier).
 *
 * Two ids, both sha256, both worked out the same way by pd, by
 * tools/ci/dossier.py and by whatever fetches builds:
 *
 * bundle id    the sha256 of the manifest.json that ships beside the
 *              executable (tools/ci/dossier.py writes it in promote.yml).
 *              No manifest there: no bundle id, and the build reads as
 *              unpublished. pd hashes the file's bytes as they are; it does
 *              not rebuild or check the listing (that is `dossier.py check`).
 *
 * channel      stable or test when manifest.sig is an ed25519 signature of
 *              the manifest by that channel's key (netbuildkeys.h, the same
 *              keys as tools/ci/dossier-keys/). Anything else - no manifest,
 *              no signature, no key compiled in, a signature that does not
 *              check out - is unpublished.
 *
 * mod hash     one mounted mod folder, by content. Every regular file under
 *              the folder, symlinks followed, names starting with '.' skipped
 *              (a .DS_Store must not make two copies differ), sorted by the
 *              bytes of the '/'-separated relative path:
 *
 *                  "fojo-mod/1\n"
 *                  then per file: path NUL size(decimal) NUL sha256(hex) "\n"
 *
 *              The rows are the ones a bundle manifest already lists for
 *              data/mods/<folder>/..., so a mod's hash can be worked out from
 *              a manifest without the files.
 *
 * mod set id   the mounted mods in roster order (modDirs[], the order that
 *              decides which bytes win), each with its mod hash:
 *
 *                  "fojo-modset/1\n"
 *                  then per mod: lowercased folder NUL modhash(hex) "\n"
 *
 *              Every mounted mod counts, the bundle's own included.
 *              Mounted means what the mod handshake counts (netmods.c): a
 *              roster folder with a modconfig.txt or a filetable.dat.
 *
 * netbuildid.c is the pd-free part (hashing, the manifest's label, the two
 * ids, the folder walk); tools/nettest/netbuild_test.c builds it on its own
 * with -DNETBUILD_TEST. netbuild.c is pd's side.
 */

#if !defined(NETBUILD_TEST) && !defined(NETBROWSE_TEST) && !defined(NETSERVERS_TEST)
#include "types.h"
#endif

#define NETBUILD_HASH_LEN  32
#define NETBUILD_HEX_LEN   (NETBUILD_HASH_LEN * 2)
#define NETBUILD_LABEL_LEN 41 // a tag or a commit, for people; cut to fit
#define NETBUILD_MAX_MODS  32 // NET_MAX_MODS

#define NETBUILD_CHANNEL_UNPUBLISHED 0
#define NETBUILD_CHANNEL_STABLE      1
#define NETBUILD_CHANNEL_TEST        2

struct netbuildmod {
	char name[64];                 // folder name, as on the roster
	u8 hash[NETBUILD_HASH_LEN];
	u32 files;
};

struct netbuild {
	u8 hasbundle;                  // a manifest.json was found beside the executable
	u8 bundle[NETBUILD_HASH_LEN];  // its sha256: the bundle id
	char label[NETBUILD_LABEL_LEN]; // the manifest's label, else VERSION_HASH
	char commit[NETBUILD_LABEL_LEN];
	u8 channel;                    // NETBUILD_CHANNEL_*
	u8 modset[NETBUILD_HASH_LEN];
	u8 nummods;
	struct netbuildmod mods[NETBUILD_MAX_MODS];
};

// ---- pd-free (netbuildid.c)

struct netbuildsha256 {
	u32 state[8];
	u64 bytes;
	u8 block[64];
	u32 fill;
};

void netBuildSha256Init(struct netbuildsha256 *c);
void netBuildSha256Add(struct netbuildsha256 *c, const void *data, u32 len);
void netBuildSha256End(struct netbuildsha256 *c, u8 out[NETBUILD_HASH_LEN]);
void netBuildSha256(const void *data, u32 len, u8 out[NETBUILD_HASH_LEN]);
// sha256 of a file; 0 when it cannot be read. *size gets its length
s32 netBuildSha256File(const char *path, u8 out[NETBUILD_HASH_LEN], u64 *size);

// lowercase hex, NUL-terminated; out holds NETBUILD_HEX_LEN + 1
void netBuildHex(const u8 *hash, char *out);

// a top-level string member of a json object, unescaped into out (cut to
// outlen). 1 when found. Only strings: what a manifest's label and commit are
s32 netBuildJsonString(const char *json, u32 len, const char *key, char *out, u32 outlen);

// the mod hash of a folder (see above). returns the number of files hashed,
// or -1 when the folder cannot be read
s32 netBuildModHash(const char *dir, u8 out[NETBUILD_HASH_LEN]);

// the mod set id of mods[0..n) in that order
void netBuildModSetId(const struct netbuildmod *mods, s32 n, u8 out[NETBUILD_HASH_LEN]);

// ---- pd (netbuild.c)

// what this build is. worked out once (the mod hashes read every file of
// every mounted mod), then the same answer. netBuildWarm does it early, so
// a server pays for it when it starts and not on its first query
const struct netbuild *netBuildLocal(void);
void netBuildWarm(void);
// "stable", "test", "unpublished"
const char *netBuildChannelName(u8 channel);

#endif
