#ifndef _IN_NETPASS_H
#define _IN_NETPASS_H

/**
 * The sign-in pass (fojo-sock `sockcore::pass`): what lets a player sign in
 * about once a month instead of before every session.
 *
 * A ticket is a bearer string good for ten minutes. A pass is good for
 * weeks and is not a bearer string: auth signed it for one DID *and one
 * device key*, and the private half of that key lives in the helper's
 * pass.json on this machine and nowhere else. At a join pd signs the
 * server's own challenge (SVC_CHALLENGE's nonce and server id) with that
 * key and sends `<pass>~<proof>` in the field a ticket rides in. The
 * sidecar checks auth's signature on the pass, then the proof. A copy of
 * the join off the wire replays nowhere: the next join has another nonce,
 * another server another id.
 *
 * pd still never reads what a pass says. This file only finds three plain
 * things in pass.json and makes one signature. No engine headers: it builds
 * for tools/nettest with monocypher alone.
 */

#include <stdint.h>

#define NETPASS_MAX 900      // a pass as text; a real one is ~450 bytes
#define NETPASS_PROOF_B64 86 // base64url, no padding, of a 64-byte signature

struct netpassfile {
	char pass[NETPASS_MAX]; // "fojop1.<payload>.<sig>", exactly as auth wrote it
	uint8_t seed[32];       // the device key. SECRET: never logged, wiped when dropped
	int64_t expunix;        // the helper's copy of the pass's expiry, 0 when absent
};

/**
 * Find "pass", "key" (64 hex) and "exp_unix" in the text of a pass.json.
 * Returns 1 when the pass and the key are both there and well formed, else
 * 0 with *why naming what is wrong (never quoting the file).
 */
int netPassParse(const char *text, struct netpassfile *out, const char **why);

/**
 * `<pass>~<proof>` for one challenge, NUL-terminated, into out. Returns the
 * length written, 0 when it does not fit.
 * proof = base64url(ed25519(seed, "fojo-pass-proof-v1\0" || nonce || serverid || pass)),
 * RFC 8032 Ed25519 - monocypher's optional SHA-512 half, not its BLAKE2b EdDSA.
 */
int netPassPresent(const struct netpassfile *pf, const uint8_t nonce[32], const uint8_t serverid[32],
		char *out, int outlen);

/**
 * The helper's files are flat JSON objects whose values need no escaping,
 * so pd reads them without a parser. A top-level string value by key into
 * out (returns its length, -1 when absent, escaped or too long), and an
 * integer one (0 when absent).
 */
int netFlatJsonString(const char *text, const char *name, char *out, int outlen);
long long netFlatJsonInt(const char *text, const char *name);

/** Forget the key. */
void netPassWipe(struct netpassfile *pf);

#endif
