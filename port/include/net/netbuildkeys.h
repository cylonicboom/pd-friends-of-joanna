#ifndef _IN_NET_NETBUILDKEYS_H
#define _IN_NET_NETBUILDKEYS_H

/**
 * The two dossier public keys pd checks manifest.sig against, as the hex
 * of the raw 32-byte ed25519 key. The same keys as
 * tools/ci/dossier-keys/stable.pub and test.pub; once those exist,
 *
 *     python3 tools/ci/dossier.py pubhex tools/ci/dossier-keys/stable.pub
 *
 * prints the line to put here, and dossier-selftest.sh fails while a .pub
 * and this file disagree. Empty: no key yet, and every build reads as
 * unpublished.
 */

#define NETBUILD_KEY_STABLE ""
#define NETBUILD_KEY_TEST   ""

#endif
