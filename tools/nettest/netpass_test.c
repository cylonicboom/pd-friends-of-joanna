/**
 * netpass_test: pd's half of the sign-in pass, with no ROM and no engine.
 *
 *   cc -std=gnu11 -Wall -Wextra -Iport/include port/src/net/netpass.c \
 *      port/external/monocypher.c port/external/monocypher-ed25519.c tools/nettest/netpass_test.c
 *
 * The fixed vector is shared with fojo-sock (crates/sockcore/src/pass.rs,
 * fixed_vector_shared_with_pd): ed25519 signatures are deterministic, so
 * the token pd builds in C must be byte for byte the one the services'
 * Rust builds - and so the one the sidecar accepts. Change the constants in
 * both places or in neither.
 */
#include <stdio.h>
#include <string.h>

#include "net/netpass.h"
#include "external/monocypher.h"

static int s_checks, s_failed;

#define CHECK(cond, what) do { \
	s_checks++; \
	if (!(cond)) { s_failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } \
} while (0)

#define VECTOR_PASS "fojop1.eyJkaWQiOiJkaWQ6cGxjOnZlY3RvciIsImhhbmRsZSI6InZlY3Rvci50ZXN0Iiwia2V5IjoiZ1RsM0RxaDlGMTlXbzFSbXcweC16TXVOaXBHMDdqZWlYZllQVzRfSnM1USIsImlhdCI6IjIwMjYtMTItMDFUMDA6MDA6MDBaIiwiZXhwIjoiMjAyNi0xMi0zMVQwMDowMDowMFoifQ.roSQw6YmlPAHK5u9LSug2-Il0YMKtWs7sTk39_ObaGqNk-6sLVaOJJaUlMyNFD33dNyi34miZhbQ94S0Qs2HAQ"
#define VECTOR_PROOF "99lz_9ePbpjQCLA-sm7_VSAbfuQiMQewoUppm_ZtV6161oDqxVkvyxHRWlgCLK5kw0x7YMZIOcZ2LSdZCubrCA"
#define SEED_HEX "0202020202020202020202020202020202020202020202020202020202020202"

int main(void)
{
	struct netpassfile pf;
	const char *why = NULL;
	uint8_t nonce[32], serverid[32];
	char out[1024];

	for (int i = 0; i < 32; i++) {
		nonce[i] = (uint8_t)i;
		serverid[i] = (uint8_t)(0xa0 + i);
	}

	// the helper's file, pretty-printed the way serde writes it
	const char *file =
		"{\n  \"version\": 1,\n  \"pass\": \"" VECTOR_PASS "\",\n  \"key\": \"" SEED_HEX "\",\n"
		"  \"did\": \"did:plc:vector\",\n  \"handle\": \"vector.test\",\n"
		"  \"exp\": \"2026-12-31T00:00:00Z\",\n  \"exp_unix\": 1798675200,\n  \"saved_at\": \"2026-12-01T00:00:00Z\"\n}\n";
	CHECK(netPassParse(file, &pf, &why) == 1, "the helper's file parses");
	CHECK(strcmp(pf.pass, VECTOR_PASS) == 0, "the pass comes out whole");
	CHECK(pf.seed[0] == 2 && pf.seed[31] == 2, "the key comes out");
	CHECK(pf.expunix == 1798675200LL, "exp_unix comes out");

	int n = netPassPresent(&pf, nonce, serverid, out, sizeof(out));
	CHECK(n == (int)strlen(VECTOR_PASS "~" VECTOR_PROOF), "the token's length");
	CHECK(strcmp(out, VECTOR_PASS "~" VECTOR_PROOF) == 0, "the token is byte for byte the services' own");

	// another challenge, another proof; the pass part does not move
	nonce[0] ^= 1;
	char other[1024];
	netPassPresent(&pf, nonce, serverid, other, sizeof(other));
	CHECK(strncmp(other, out, strlen(VECTOR_PASS) + 1) == 0, "the pass part is the same at another join");
	CHECK(strcmp(other, out) != 0, "another nonce gives another proof");
	nonce[0] ^= 1;
	serverid[5] ^= 1;
	netPassPresent(&pf, nonce, serverid, other, sizeof(other));
	CHECK(strcmp(other, out) != 0, "another server id gives another proof");
	serverid[5] ^= 1;

	// a buffer one byte short takes nothing
	CHECK(netPassPresent(&pf, nonce, serverid, other, n) == 0, "a buffer too small is refused");
	CHECK(netPassPresent(&pf, nonce, serverid, other, n + 1) == n, "a buffer that just fits is used");

	// compact JSON, keys in another order, no exp_unix
	CHECK(netPassParse("{\"key\":\"" SEED_HEX "\",\"pass\":\"" VECTOR_PASS "\"}", &pf, &why) == 1, "compact, reordered");
	CHECK(pf.expunix == 0, "no exp_unix reads as 0");
	// the word key as somebody's handle does not get taken for the key
	CHECK(netPassParse("{\"handle\":\"key\",\"pass\":\"" VECTOR_PASS "\",\"key\":\"" SEED_HEX "\"}", &pf, &why) == 1,
			"a value that says key is not the key");
	CHECK(pf.seed[7] == 2, "and the real key is found after it");

	// files that are not a pass file
	CHECK(netPassParse("", &pf, &why) == 0 && why[0], "empty");
	CHECK(netPassParse("{\"ticket\":\"fojo1.a.b\"}", &pf, &why) == 0, "a ticket file");
	CHECK(netPassParse("{\"pass\":\"fojo1.a.b\",\"key\":\"" SEED_HEX "\"}", &pf, &why) == 0, "a ticket in the pass field");
	CHECK(netPassParse("{\"pass\":\"" VECTOR_PASS "\"}", &pf, &why) == 0, "no key");
	CHECK(netPassParse("{\"pass\":\"" VECTOR_PASS "\",\"key\":\"abcd\"}", &pf, &why) == 0, "a short key");
	CHECK(netPassParse("{\"pass\":\"" VECTOR_PASS "\",\"key\":\"zz02020202020202020202020202020202020202020202020202020202020202\"}", &pf, &why) == 0, "a key that is not hex");
	CHECK(netPassParse("{\"pass\":\"fojop1.a b~c\",\"key\":\"" SEED_HEX "\"}", &pf, &why) == 0, "a pass with a space and a ~ in it");
	CHECK(netPassParse("{\"pass\":\"fojop1.a\\\"b\",\"key\":\"" SEED_HEX "\"}", &pf, &why) == 0, "a pass with an escape in it");
	CHECK(netPassParse("{\"pass\":\"" VECTOR_PASS, &pf, &why) == 0, "cut off mid string");
	{
		// a refused file leaves no key behind
		int clean = 1;
		netPassParse("{\"pass\":\"nope\",\"key\":\"" SEED_HEX "\"}", &pf, &why);
		for (int i = 0; i < 32; i++) clean &= pf.seed[i] == 0;
		CHECK(clean, "a refused file leaves no key in the struct");
	}
	{
		// a pass too long for the buffer
		static char big[2048];
		int o = snprintf(big, sizeof(big), "{\"pass\":\"fojop1.");
		memset(big + o, 'A', 1000);
		snprintf(big + o + 1000, sizeof(big) - o - 1000, "\",\"key\":\"" SEED_HEX "\"}");
		CHECK(netPassParse(big, &pf, &why) == 0, "a pass longer than NETPASS_MAX");
	}

	printf("%s netpass_test: %d checks, %d failed\n", s_failed ? "FAIL" : "PASS", s_checks, s_failed);
	return s_failed ? 1 : 0;
}
