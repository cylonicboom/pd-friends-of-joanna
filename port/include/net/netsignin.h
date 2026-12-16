#ifndef _IN_NETSIGNIN_H
#define _IN_NETSIGNIN_H

/**
 * Signing in from inside the game.
 *
 * pd still speaks no HTTP and never sees a password. It starts the helper
 * (`fojo-helper login --code`) as a short-lived child and reads the status
 * file the helper writes beside the ticket: a short code and an address.
 * The player types the code on any browser - a phone - and signs in there;
 * the helper collects the pass (net/netpass.h) and leaves, and the next
 * join signs in with it. About once a month.
 *
 * What keeps this safe:
 * - only a person starts it: a menu item or the `signin` verb. Nothing a
 *   server sends can start it or steer it.
 * - the program run is the helper beside the game's own executable, or the
 *   one pd.ini names (Net.Helper). It is run with an argument vector, not a
 *   command line, and no argument comes from the network.
 * - the address to open comes from the helper, which refuses one that is
 *   not its auth's own; pd additionally refuses anything not https.
 * - one child at a time, reaped by the tick, killed on cancel and at exit.
 */

#include "types.h"

#define NETSIGNIN_IDLE     0 // nothing is going on
#define NETSIGNIN_STARTING 1 // the helper is up and has not said anything yet
#define NETSIGNIN_WAITING  2 // there is a code on screen
#define NETSIGNIN_DONE     3 // signed in; note says as whom
#define NETSIGNIN_FAILED   4 // note says why

struct netsignin {
	s32 state;
	char code[24];   // "KXRD-7Q2M"
	char url[160];   // where to type it
	char open[220];  // the same with the code in it, for a button or a QR code
	char note[170];  // DONE: who. FAILED: why
	s64 expiresunix; // when the code runs out, 0 unknown
	s32 qrsize;      // modules per side, 0 when there is no QR code
	u8 qr[64 * 64];  // row-major, 1 = dark
};

extern char g_NetHelperPath[256]; // Net.Helper, default "": fojo-helper beside the game
extern char g_NetAuthUrl[200];    // Net.Auth, default "": the build's default (netAuthUrl), else whatever the helper remembers
extern char g_NetDirectoryUrl[256]; // Net.Directory, default "": <netAuthUrl()>/fojo/discovered.json
extern char g_NetCaBundle[256];   // Net.CaBundle, default "": a private CA for a LAN stack (FOJO_CA_BUNDLE for the helper)

const char *netAuthUrl(void);          // the sign-in service pd names: Net.Auth, else the build's FOJO_NET_AUTH_DEFAULT; "" for neither
s32 netSigninStart(void);              // 1 started (or already going); 0 and the state is FAILED with why
void netSigninCancel(void);            // stop the helper; back to IDLE
void netSigninTick(void);              // every frame, online or not: cheap when idle
void netSigninShutdown(void);          // at exit: no orphan
const struct netsignin *netSigninGet(void);
s32 netSigninBusy(void);               // STARTING or WAITING
s32 netSigninOpenBrowser(void);        // open the address on this machine; 0 when there is none to open
s32 netSigninSecondsLeft(void);        // for the code; -1 unknown
s32 netSigninSignOut(char *why, u32 whylen); // `fojo-helper logout`: the pass and its key go; 0 and why when it could not
s32 netDirectoryFetch(void);           // have the helper fetch the published list into Net.ServersFile; 0 when there is nothing to ask or to ask with
void netConSignin(const char *arg);    // the `signin` verb

/*
 * A listen host that requires sign-in (the Host tab's switch): pd starts
 * `fojo-helper verify` for the session, which reads api.json, subscribes on
 * the intercom and answers each `join` event with a `verdict`, as the
 * sidecar does on a dedicated box. pd still never reads a pass. Stopped at
 * netDisconnect and at exit.
 */
#define NETHOSTVERIFY_OFF      0 // not asked for this session
#define NETHOSTVERIFY_STARTING 1 // running, not subscribed yet
#define NETHOSTVERIFY_ON       2 // running and subscribed: joins get checked
#define NETHOSTVERIFY_FAILED   3 // no helper, no intercom, or it stopped; note says why

s32 netHostVerifyStart(void);          // 1 started; 0 and the state is FAILED with why
void netHostVerifyStop(void);
s32 netHostVerifyState(const char **note);

#endif
