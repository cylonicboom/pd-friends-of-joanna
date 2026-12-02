/**
 * The sign-in pass, pd's half: see net/netpass.h. Pure - no engine, no
 * files, no log; netverify.c owns those.
 */

#include <stdlib.h>
#include <string.h>

#include "net/netpass.h"
#include "external/monocypher.h"
#include "external/monocypher-ed25519.h"

static const char s_proofTag[] = "fojo-pass-proof-v1"; // signed with its NUL

static int hexval(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/**
 * The value of a top-level "name": in a flat JSON object, without a parser:
 * the helper writes this file and keeps these keys plain (no escapes in the
 * values we take). Returns a pointer just past the colon, or NULL.
 */
static const char *findValue(const char *text, const char *name)
{
	char key[32];
	const size_t n = strlen(name);

	if (n + 3 > sizeof(key)) {
		return NULL;
	}
	key[0] = '"';
	memcpy(key + 1, name, n);
	key[n + 1] = '"';
	key[n + 2] = '\0';

	for (const char *p = strstr(text, key); p; p = strstr(p + 1, key)) {
		const char *q = p + n + 2;
		while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') {
			q++;
		}
		if (*q == ':') {
			q++;
			while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') {
				q++;
			}
			return q;
		}
		// the name as a value ("handle": "key"), not as a key: keep looking
	}
	return NULL;
}

/** Copy a JSON string value with no escapes in it. Returns its length, -1 when unusable. */
static int copyString(const char *v, char *out, int outlen)
{
	if (!v || *v != '"') {
		return -1;
	}
	v++;
	const char *e = v;
	while (*e && *e != '"') {
		if (*e == '\\' || (unsigned char)*e < 0x20) {
			return -1;
		}
		e++;
	}
	if (*e != '"' || e - v >= outlen) {
		return -1;
	}
	memcpy(out, v, (size_t)(e - v));
	out[e - v] = '\0';
	return (int)(e - v);
}

int netFlatJsonString(const char *text, const char *name, char *out, int outlen)
{
	if (outlen > 0) {
		out[0] = '\0';
	}
	return copyString(findValue(text, name), out, outlen);
}

long long netFlatJsonInt(const char *text, const char *name)
{
	const char *v = findValue(text, name);
	return v ? strtoll(v, NULL, 10) : 0;
}

int netPassParse(const char *text, struct netpassfile *out, const char **why)
{
	char hex[80];
	const char *dummy;

	if (!why) {
		why = &dummy;
	}
	memset(out, 0, sizeof(*out));

	if (copyString(findValue(text, "pass"), out->pass, sizeof(out->pass)) <= 0) {
		*why = "no \"pass\" in it";
		return 0;
	}
	if (strncmp(out->pass, "fojop1.", 7) != 0) {
		*why = "its \"pass\" is not a pass";
		netPassWipe(out);
		return 0;
	}
	// only the characters a pass is made of: nothing that could end the
	// field early on the wire or in the sidecar's event
	for (const char *p = out->pass; *p; p++) {
		const char c = *p;
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) {
			*why = "its \"pass\" is not a pass";
			netPassWipe(out);
			return 0;
		}
	}

	const int n = copyString(findValue(text, "key"), hex, sizeof(hex));
	int ok = n == 64;
	for (int i = 0; ok && i < 32; i++) {
		const int hi = hexval(hex[i * 2]);
		const int lo = hexval(hex[i * 2 + 1]);
		if (hi < 0 || lo < 0) {
			ok = 0;
		} else {
			out->seed[i] = (uint8_t)((hi << 4) | lo);
		}
	}
	crypto_wipe(hex, sizeof(hex));
	if (!ok) {
		*why = "no device key in it";
		netPassWipe(out);
		return 0;
	}

	const char *exp = findValue(text, "exp_unix");
	out->expunix = exp ? strtoll(exp, NULL, 10) : 0;
	if (out->expunix < 0) {
		out->expunix = 0;
	}
	*why = "";
	return 1;
}

static void b64url(const uint8_t *in, int n, char *out)
{
	static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	int o = 0;

	for (int i = 0; i < n; i += 3) {
		const uint32_t b0 = in[i];
		const uint32_t b1 = i + 1 < n ? in[i + 1] : 0;
		const uint32_t b2 = i + 2 < n ? in[i + 2] : 0;
		const uint32_t v = (b0 << 16) | (b1 << 8) | b2;
		out[o++] = tbl[(v >> 18) & 63];
		out[o++] = tbl[(v >> 12) & 63];
		if (i + 1 < n) out[o++] = tbl[(v >> 6) & 63];
		if (i + 2 < n) out[o++] = tbl[v & 63];
	}
	out[o] = '\0';
}

int netPassPresent(const struct netpassfile *pf, const uint8_t nonce[32], const uint8_t serverid[32],
		char *out, int outlen)
{
	static uint8_t msg[sizeof(s_proofTag) + 64 + NETPASS_MAX];
	uint8_t secret[64], pub[32], seed[32], sig[64];
	const size_t passlen = strlen(pf->pass);
	size_t n = 0;

	if (!passlen || passlen >= NETPASS_MAX || (int)(passlen + 1 + NETPASS_PROOF_B64 + 1) > outlen) {
		return 0;
	}

	memcpy(msg + n, s_proofTag, sizeof(s_proofTag)); // the NUL is part of the tag
	n += sizeof(s_proofTag);
	memcpy(msg + n, nonce, 32);
	n += 32;
	memcpy(msg + n, serverid, 32);
	n += 32;
	memcpy(msg + n, pf->pass, passlen);
	n += passlen;

	memcpy(seed, pf->seed, sizeof(seed)); // crypto_ed25519_key_pair wipes its seed argument
	// RFC 8032 Ed25519 (SHA-512), which is what the services verify with.
	// NOT crypto_eddsa_*: monocypher's own EdDSA hashes with BLAKE2b, and a
	// signature made that way verifies nowhere but in monocypher.
	crypto_ed25519_key_pair(secret, pub, seed);
	crypto_ed25519_sign(sig, secret, msg, n);
	crypto_wipe(secret, sizeof(secret));

	memcpy(out, pf->pass, passlen);
	out[passlen] = '~';
	b64url(sig, sizeof(sig), out + passlen + 1);
	return (int)(passlen + 1 + NETPASS_PROOF_B64);
}

void netPassWipe(struct netpassfile *pf)
{
	crypto_wipe(pf, sizeof(*pf));
}
