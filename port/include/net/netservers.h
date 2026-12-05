#ifndef _IN_NETSERVERS_H
#define _IN_NETSERVERS_H

/**
 * The server list, read from a file.
 *
 * pd never fetches anything. fojo-helper (or a person with a text editor)
 * writes servers.json; pd reads it and the lobby's Servers tab draws it.
 * The shape is fojo-sock's sockcore::servers::ServersFile.
 *
 *   Net.ServersFile   where the file is. default "$S/servers.json" (the
 *                     save dir). point fojo-helper at the same place with
 *                     `fojo-helper servers --url ... --out <path>`.
 *
 * The file is re-read when its mtime or size moves (checked at most once a
 * second, and only while something is asking) or on netServersReload(). A
 * file that stops parsing keeps the last good list; a file that goes away
 * empties it.
 */

#ifndef NETSERVERS_TEST
#include "types.h"
#endif

#define NET_SERVERS_MAX      64
#define NET_SERVERS_NAME_LEN 64
#define NET_SERVERS_HOST_LEN 200
#define NET_SERVERS_WHO_LEN  128
#define NET_SERVERS_FILE_MAX (256 * 1024)

struct netlistentry {
	char name[NET_SERVERS_NAME_LEN];
	char host[NET_SERVERS_HOST_LEN];
	u16 port;                         // 27100 when the file leaves it out
	u32 proto;                        // NET_PROTOCOL_VER the server runs; 0 = not said
	char captain[NET_SERVERS_WHO_LEN]; // captain_name, else the captain's account, else ""
	char updated[32];                 // updated_at as written, "" when absent
	u8 standing;                      // how many standing captains it lists
	// from the open base record (institute.baeddel.net.server): which game
	// ("pd", "ge") and which port or fork ("fojo", "pd-port", "pdz", "midas").
	// "" when the file does not say: an operator's own servers.json, read as
	// a fojo server as before
	char game[16];
	char client[24];
};

extern char g_NetServersFile[256];

/**
 * Parse a servers.json. Returns the number of entries written to out (at
 * most max), or -1 with a reason in err when the text is not a servers
 * file at all. An entry with no name or no usable host is skipped and
 * counted in *skipped. Unknown keys are ignored.
 */
s32 netServersParse(const char *json, struct netlistentry *out, s32 max, s32 *skipped, char *err, u32 errlen);

// re-read the file now. returns the entry count, or -1 (see netServersError)
s32 netServersReload(void);
// re-read if the file's mtime moved. returns 1 when it reloaded
s32 netServersPoll(void);
s32 netServersCount(void);
const struct netlistentry *netServersGet(s32 i);
// "" when the last read was fine; otherwise why there is no list
const char *netServersError(void);
// the resolved path the list is read from
const char *netServersPath(void);
// "host:port" (or "[v6]:port") for netStartClient
void netServersAddr(const struct netlistentry *e, char *out, u32 outlen);

#endif
