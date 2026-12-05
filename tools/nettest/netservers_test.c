// The servers.json reader, on its own. No pd, no ROM.
//
//   cc -std=gnu11 -Wall -Wextra -DNETSERVERS_TEST -Iport/include
//      tools/nettest/netservers_test.c -o /tmp/netservers_test
//   /tmp/netservers_test
//
// Prints one line per case and exits non-zero if any failed.
#include "../../port/src/net/netservers.c"

static int s_fail = 0;

static void check(const char *what, int ok)
{
	printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok) {
		s_fail++;
	}
}

static struct netlistentry e[NET_SERVERS_MAX];
static char err[160];
static s32 skipped;

static s32 parse(const char *json)
{
	memset(e, 0xa5, sizeof(e));
	return netServersParse(json, e, NET_SERVERS_MAX, &skipped, err, sizeof(err));
}

int main(void)
{
	char addr[300];

	// what fojo-helper writes (serde_json of ServersFile), and deploy/servers.example.json
	s32 n = parse("{\"version\":1,\"servers\":[{\"name\":\"baeddel\",\"host\":\"baeddel.institute\",\"port\":27100,\"proto\":96,"
			"\"standing\":[\"account:did:plc:abc\",\"pk:AAAA\"],\"captain\":\"did:plc:abc\",\"updated_at\":\"2026-11-21T19:00:00Z\"},"
			"{\"name\":\"b\",\"host\":\"10.0.0.5\",\"captain_name\":\"Joanna\"}]}");
	check("helper shape: two rows", n == 2 && skipped == 0);
	check("row 0 fields", n == 2 && !strcmp(e[0].name, "baeddel") && !strcmp(e[0].host, "baeddel.institute") && e[0].port == 27100
			&& e[0].proto == 96 && e[0].standing == 2 && !strcmp(e[0].captain, "did:plc:abc") && !strcmp(e[0].updated, "2026-11-21T19:00:00Z"));
	check("row 1 defaults: port 27100, proto 0, captain_name", n == 2 && e[1].port == 27100 && e[1].proto == 0 && e[1].standing == 0
			&& !strcmp(e[1].captain, "Joanna") && !e[1].updated[0]);

	n = parse("{\"servers\":[{\"name\":\"x\",\"host\":\"h\",\"captain\":\"did:plc:x\",\"captain_name\":\"Velvet\"}]}");
	check("captain_name wins over the account", n == 1 && !strcmp(e[0].captain, "Velvet"));
	n = parse("{\"servers\":[{\"captain_name\":\"Velvet\",\"captain\":\"did:plc:x\",\"host\":\"h\",\"name\":\"x\"}]}");
	check("...in either key order", n == 1 && !strcmp(e[0].captain, "Velvet"));

	check("empty list is a list", parse("{\"servers\":[]}") == 0 && !err[0]);
	check("whitespace and a BOM", parse("\xef\xbb\xbf \n{ \"servers\" : [ { \"name\" : \"a\" , \"host\" : \"h\" } ] }\n") == 1);
	check("unknown keys and nested junk are stepped over",
			parse("{\"future\":{\"a\":[1,2,{\"b\":null}],\"c\":true},\"servers\":[{\"name\":\"a\",\"host\":\"h\",\"tags\":[\"x\",[1.5e3,-2]],\"players\":{\"n\":3}}],\"z\":false}") == 1
			&& !strcmp(e[0].name, "a"));
	check("null captain is no captain", parse("{\"servers\":[{\"name\":\"a\",\"host\":\"h\",\"captain\":null,\"updated_at\":null}]}") == 1 && !e[0].captain[0]);

	// rows that are dropped, not fatal
	n = parse("{\"servers\":[{\"host\":\"h\"},{\"name\":\"a\"},{\"name\":\"a\",\"host\":\"\"},{},{\"name\":\"ok\",\"host\":\"h\"}]}");
	check("no name / no host rows are skipped", n == 1 && skipped == 4 && !strcmp(e[0].name, "ok"));
	n = parse("{\"servers\":[{\"name\":\"a\",\"host\":\"evil host\"},{\"name\":\"b\",\"host\":\"h;rm\"},{\"name\":\"c\",\"host\":\"h/../x\"},{\"name\":\"d\",\"host\":\"h\\u0000x\"},{\"name\":\"e\",\"host\":\"a@b\"}]}");
	check("hosts with anything but name/address characters are skipped", n == 0 && skipped == 5);
	n = parse("{\"servers\":[{\"name\":\"a\",\"host\":\"h\",\"port\":99999,\"proto\":-4},{\"name\":\"b\",\"host\":\"h\",\"port\":\"27105\",\"proto\":1.5},{\"name\":\"c\",\"host\":\"h\",\"port\":0}]}");
	check("out-of-range or wrong-type port/proto fall back to the defaults", n == 3 && e[0].port == 27100 && e[0].proto == 0
			&& e[1].port == 27100 && e[1].proto == 0 && e[2].port == 27100);

	// strings
	n = parse("{\"servers\":[{\"name\":\"a\\\"b\\\\c\\/d\\nE\\u00e9\\ud83d\\ude00\\ud800!\",\"host\":\"h\"}]}");
	check("escapes: quote, slash, newline to space, \\u to utf-8, pair, lone surrogate to ?",
			n == 1 && !strcmp(e[0].name, "a\"b\\c/d E\xc3\xa9\xf0\x9f\x98\x80?!"));
	n = parse("{\"servers\":[{\"name\":\"a\tb\x01" "c\",\"host\":\"h\"}]}");
	check("raw control bytes become spaces", n == 1 && !strcmp(e[0].name, "a b c"));
	{
		static char big[4096];
		char name[400];
		memset(name, 'n', sizeof(name) - 1);
		name[sizeof(name) - 1] = '\0';
		snprintf(big, sizeof(big), "{\"servers\":[{\"name\":\"%s\",\"host\":\"h\"}]}", name);
		n = parse(big);
		check("a long name is cut to fit and terminated", n == 1 && strlen(e[0].name) == NET_SERVERS_NAME_LEN - 1);
		// 62 ascii then a 2-byte char then more: the 2-byte char straddles the end and must not be split
		memset(name, 'n', 62);
		strcpy(name + 62, "\xc3\xa9\xc3\xa9zzz");
		snprintf(big, sizeof(big), "{\"servers\":[{\"name\":\"%s\",\"host\":\"h\"}]}", name);
		n = parse(big);
		check("raw utf-8 at the cut is bytes, never past the buffer", n == 1 && strlen(e[0].name) <= NET_SERVERS_NAME_LEN - 1);
		snprintf(big, sizeof(big), "{\"servers\":[{\"name\":\"%.*s\\u00e9\\u00e9\",\"host\":\"h\"}]}", 62, name);
		n = parse(big);
		check("an escaped char that will not fit whole is left out", n == 1 && strlen(e[0].name) == 62);
	}

	// more rows than the table
	{
		static char big[32768];
		size_t at = (size_t)snprintf(big, sizeof(big), "{\"servers\":[");
		for (int i = 0; i < NET_SERVERS_MAX + 7; i++) {
			at += (size_t)snprintf(big + at, sizeof(big) - at, "%s{\"name\":\"s%d\",\"host\":\"h%d\"}", i ? "," : "", i, i);
		}
		snprintf(big + at, sizeof(big) - at, "]}");
		n = parse(big);
		check("rows past the limit are counted, not written", n == NET_SERVERS_MAX && skipped == 7 && !strcmp(e[NET_SERVERS_MAX - 1].name, "s63"));
	}

	// not a servers file
	check("empty text", parse("") == -1 && err[0]);
	check("an array at the top", parse("[{\"name\":\"a\",\"host\":\"h\"}]") == -1);
	check("no servers key", parse("{\"version\":1}") == -1 && strstr(err, "servers"));
	check("servers is not a list", parse("{\"servers\":\"nope\"}") == -1);
	check("html (a 404 page saved as the file)", parse("<!DOCTYPE html><html>") == -1);
	check("cut off mid-row", parse("{\"servers\":[{\"name\":\"a\",\"host\":\"h\"},{\"name\":\"b\",\"ho") == -1 && err[0]);
	check("cut off mid-string", parse("{\"servers\":[{\"name\":\"a") == -1);
	check("trailing comma in the list", parse("{\"servers\":[{\"name\":\"a\",\"host\":\"h\"},]}") == -1);
	check("a row that is not an object", parse("{\"servers\":[42]}") == -1);
	check("bad escape", parse("{\"servers\":[{\"name\":\"a\\q\",\"host\":\"h\"}]}") == -1);
	check("bad \\u", parse("{\"servers\":[{\"name\":\"\\u12g4\",\"host\":\"h\"}]}") == -1);
	check("\\u cut off at the end", parse("{\"servers\":[{\"name\":\"\\u12") == -1);
	{
		static char deep[400];
		memset(deep, '[', 200);
		deep[200] = '\0';
		static char big[600];
		snprintf(big, sizeof(big), "{\"x\":%s", deep);
		check("200 levels deep is refused, not recursed", parse(big) == -1 && strstr(err, "deep"));
	}

	// the address a row joins
	n = parse("{\"servers\":[{\"name\":\"a\",\"host\":\"baeddel.institute\",\"port\":27105},{\"name\":\"b\",\"host\":\"fe80::1\"},{\"name\":\"c\",\"host\":\"[::1]\",\"port\":5}]}");
	netServersAddr(&e[0], addr, sizeof(addr));
	check("addr: name:port", n == 3 && !strcmp(addr, "baeddel.institute:27105"));
	netServersAddr(&e[1], addr, sizeof(addr));
	check("addr: bare v6 gets brackets", !strcmp(addr, "[fe80::1]:27100"));
	netServersAddr(&e[2], addr, sizeof(addr));
	check("addr: bracketed v6 is left alone", !strcmp(addr, "[::1]:5"));

	// what the discovery bot writes: the open base record's game and client
	n = parse("{\"version\":1,\"collections\":[\"institute.baeddel.net.server\",\"institute.baeddel.net.captains\"],\"servers\":["
			"{\"name\":\"lan-team\",\"host\":\"lobby.lan\",\"port\":27100,\"game\":\"pd\",\"client\":\"fojo\",\"proto\":96,"
			"\"standing\":[\"account:did:plc:x\"],\"captains_updated_at\":\"2026-12-03T20:37:39Z\",\"did\":\"did:plc:y\","
			"\"uri\":\"at://did:plc:y/institute.baeddel.net.server/lan-team\",\"seen_at\":\"2026-12-03T20:38:39Z\"},"
			"{\"name\":\"midas\",\"host\":\"ge.lan\",\"game\":\"ge\",\"client\":\"midas\"}]}");
	check("discovered.json: both rows, the bookkeeping stepped over", n == 2 && skipped == 0 && e[0].standing == 1);
	check("game and client are read", n == 2 && !strcmp(e[0].game, "pd") && !strcmp(e[0].client, "fojo")
			&& !strcmp(e[1].game, "ge") && !strcmp(e[1].client, "midas"));
	n = parse("{\"servers\":[{\"name\":\"a\",\"host\":\"h\"}]}");
	check("a file with no game or client leaves both empty", n == 1 && !e[0].game[0] && !e[0].client[0]);

	printf("%d failed\n", s_fail);
	return s_fail ? 1 : 0;
}
