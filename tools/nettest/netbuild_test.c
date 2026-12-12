// Which build this is, the pd-free half (port/src/net/netbuildid.c), on its
// own. No pd, no ROM.
//
//   cc -std=gnu11 -Wall -Wextra -DNETBUILD_TEST -Iport/include
//      tools/nettest/netbuild_test.c -o /tmp/netbuild_test
//   /tmp/netbuild_test                    the cases below, one line each
//   /tmp/netbuild_test modhash <dir>      print a folder's mod hash
//   /tmp/netbuild_test modset <name>=<hex>...  print a mod set id
//   /tmp/netbuild_test id <file>          print a file's sha256 (a bundle id)
//
// The three commands are what tools/ci/nettest-romfree holds against
// tools/ci/dossier.py, so pd and the release tooling cannot drift apart.
#include <stdio.h>
#include "../../port/src/net/netbuildid.c"

static int s_fail = 0;

static void check(const char *what, int ok)
{
	printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok) {
		s_fail++;
	}
}

static int hexIs(const u8 *hash, const char *want)
{
	char hex[NETBUILD_HEX_LEN + 1];
	netBuildHex(hash, hex);
	return strcmp(hex, want) == 0;
}

static int unhex(const char *s, u8 *out)
{
	if (strlen(s) != NETBUILD_HEX_LEN) {
		return 0;
	}
	for (int i = 0; i < NETBUILD_HASH_LEN; i++) {
		unsigned v;
		if (sscanf(s + i * 2, "%2x", &v) != 1) {
			return 0;
		}
		out[i] = (u8)v;
	}
	return 1;
}

static int command(int argc, char **argv)
{
	u8 h[NETBUILD_HASH_LEN];
	char hex[NETBUILD_HEX_LEN + 1];

	if (!strcmp(argv[1], "modhash") && argc == 3) {
		if (netBuildModHash(argv[2], h) < 0) {
			fprintf(stderr, "cannot read %s\n", argv[2]);
			return 1;
		}
	} else if (!strcmp(argv[1], "id") && argc == 3) {
		if (!netBuildSha256File(argv[2], h, NULL)) {
			fprintf(stderr, "cannot read %s\n", argv[2]);
			return 1;
		}
	} else if (!strcmp(argv[1], "modset")) {
		static struct netbuildmod mods[NETBUILD_MAX_MODS];
		int n = 0;
		for (int i = 2; i < argc && n < NETBUILD_MAX_MODS; i++, n++) {
			const char *eq = strrchr(argv[i], '=');
			if (!eq || (size_t)(eq - argv[i]) >= sizeof(mods[n].name) || !unhex(eq + 1, mods[n].hash)) {
				fprintf(stderr, "%s: expected <folder>=<64 hex digits>\n", argv[i]);
				return 1;
			}
			memcpy(mods[n].name, argv[i], (size_t)(eq - argv[i]));
			mods[n].name[eq - argv[i]] = '\0';
		}
		netBuildModSetId(mods, n, h);
	} else {
		fprintf(stderr, "usage: netbuild_test [modhash <dir> | modset <name>=<hex>... | id <file>]\n");
		return 2;
	}
	netBuildHex(h, hex);
	printf("%s\n", hex);
	return 0;
}

int main(int argc, char **argv)
{
	u8 h[NETBUILD_HASH_LEN];

	if (argc > 1) {
		return command(argc, argv);
	}

	// sha256 against FIPS 180-2's vectors
	netBuildSha256("", 0, h);
	check("sha256 of nothing", hexIs(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
	netBuildSha256("abc", 3, h);
	check("sha256 of abc", hexIs(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
	{
		const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
		netBuildSha256(m, (u32)strlen(m), h);
		check("sha256 of the two-block message (padding spills a block)", hexIs(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
	}
	{
		// a million a's, fed in pieces that never line up with a block
		static char a[1024];
		struct netbuildsha256 c;
		u32 fed = 0, step = 1;
		memset(a, 'a', sizeof(a));
		netBuildSha256Init(&c);
		while (fed < 1000000) {
			u32 n = step;
			if (n > 1000000 - fed) {
				n = 1000000 - fed;
			}
			netBuildSha256Add(&c, a, n);
			fed += n;
			step = step % 997 + 7;
		}
		netBuildSha256End(&c, h);
		check("sha256 of a million a's fed in odd pieces", hexIs(h, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
	}

	// the manifest's label: a top-level member, not one that only looks like it
	{
		const char *m = "{\"commit\":\"abc123\",\"files\":[{\"path\":\"data/\\\"label\\\":\\\"evil\\\"\",\"sha256\":\"00\",\"size\":1},"
				"{\"label\":\"nested\",\"path\":\"x\",\"sha256\":\"00\",\"size\":2}],"
				"\"format\":\"fojo-dossier/1\",\"label\":\"v0.5.0 \\\"rc\\\"\",\"platform\":\"x86_64-linux\"}\n";
		char out[NETBUILD_LABEL_LEN];
		check("the top-level label is found past the files", netBuildJsonString(m, (u32)strlen(m), "label", out, sizeof(out)) && !strcmp(out, "v0.5.0 \"rc\""));
		check("the commit is found", netBuildJsonString(m, (u32)strlen(m), "commit", out, sizeof(out)) && !strcmp(out, "abc123"));
		check("a member that is not there is not found", !netBuildJsonString(m, (u32)strlen(m), "channel", out, sizeof(out)) && out[0] == '\0');
		check("a member that is not a string is not taken", !netBuildJsonString(m, (u32)strlen(m), "files", out, sizeof(out)));
		check("not an object finds nothing", !netBuildJsonString("[\"label\"]", 9, "label", out, sizeof(out)));
		check("a manifest cut short finds nothing past the cut", !netBuildJsonString(m, 40, "label", out, sizeof(out)));
		char small[6];
		check("a long label is cut to its field", netBuildJsonString(m, (u32)strlen(m), "label", small, sizeof(small)) && !strcmp(small, "v0.5."));
		const char *u = "{\"label\":\"a\\u0041\\u00e9\\n\"}";
		check("\\u escapes: ascii kept, the rest a '?'", netBuildJsonString(u, (u32)strlen(u), "label", out, sizeof(out)) && !strcmp(out, "aA?\n"));
	}

	// the mod set id: order and the folder's case
	{
		struct netbuildmod m[2];
		u8 a[NETBUILD_HASH_LEN], b[NETBUILD_HASH_LEN], c[NETBUILD_HASH_LEN], e[NETBUILD_HASH_LEN];
		memset(m, 0, sizeof(m));
		strcpy(m[0].name, "mod_one");
		m[0].hash[0] = 1;
		strcpy(m[1].name, "mod_two");
		m[1].hash[0] = 2;
		netBuildModSetId(m, 2, a);
		struct netbuildmod r[2] = { m[1], m[0] };
		netBuildModSetId(r, 2, b);
		strcpy(m[0].name, "MOD_One");
		netBuildModSetId(m, 2, c);
		netBuildModSetId(m, 0, e);
		check("roster order changes the mod set id", memcmp(a, b, sizeof(a)) != 0);
		check("the folder's case does not", memcmp(a, c, sizeof(a)) == 0);
		check("no mods is the hash of the header alone", memcmp(e, (netBuildSha256("fojo-modset/1\n", 14, b), b), sizeof(e)) == 0);
	}

	check("a folder that is not there has no mod hash", netBuildModHash("/nonexistent/fojo/mod", h) == -1);

	printf("%s\n", s_fail ? "some netbuild checks failed" : "all netbuild checks pass");
	return s_fail ? 1 : 0;
}
