#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <strings.h> // strcasecmp (POSIX) — mirrors net.c/netmsg.c; MinGW gets
                     // it transitively but the Linux dedicated build does not.
// netenet.h must precede types.h: types.h does `#define bool s32`, and
// netenet.h `#undef bool` afterwards. Because types.h is include-guarded, its
// definition only runs once — so netenet.h has to come before the first time
// types.h is pulled in (here, via net.h), or netmsg.h's `bool` decls break.
// This mirrors net.c's include order.
#include "platform.h"
#include "net/netenet.h"
#include "net/net.h"
#include "net/netbuf.h"
#include "net/netmsg.h"
#include "net/netmaster.h"
#include "net/netsignin.h"
#include "net/netservers.h"
#include "types.h"
#include "config.h"
#include "system.h"

// Glue implemented in net.c. Declared here (not in the ENet-free net.h) because
// the signatures use ENet types. netSendConnectionless sends a connectionless
// datagram out of the *server's* ENet socket, so the master sees the same
// public ip:port that clients connect to (NAT-friendly). netParseAddr splits an
// "ip[:port]" string into an ENetAddress.
extern void netSendConnectionless(const ENetAddress *addr, const void *data, u32 len);
extern s32 netParseAddr(ENetAddress *out, const char *str);

/* config (registered below) */
// Empty = use the compiled-in NET_MASTER_DEFAULT_ADDR. A non-empty value (from
// Net.Master.Addr in pd.ini or --master) overrides the baked-in default. We keep
// this empty by default so the baked-in IP never gets written into the ini.
char g_NetMasterAddr[NET_MAX_ADDR + 1] = "";
u32  g_NetMasterPort = NET_MASTER_DEFAULT_PORT;
s32  g_NetMasterAdvertise = 1;

/* public browser state (read by the menu UI) */
s32 g_NetBrowserState = NETBROWSER_IDLE;
struct netserverentry g_NetServerList[NET_BROWSER_MAX];
s32 g_NetServerCount = 0;
struct netserverdetails g_NetServerDetails;

/* public host-request state (read by the "Host Online Game" wait dialog) */
s32 g_NetHostRequestState = NETHOSTREQ_IDLE;
char g_NetHostGrantAddr[NET_MAX_ADDR + 1] = "";
char g_NetHostGrantToken[NET_MAX_PASSWORD] = "";
char g_NetHostDenyReason[NET_HOSTREQ_REASON_LEN] = "";

/* tunables */
#define NET_MASTER_HEARTBEAT_MS 15000u // re-announce cadence; master should expire after ~3 missed (~45s)
#define NET_BROWSER_PING_MS      5000u // re-ping each listed server this often for a live ping/count
#define NET_BROWSER_RETRY_MS     3000u // resend LIST_REQUEST while still empty
#define NET_HOSTREQ_RETRY_MS     3000u // resend HOST_REQUEST while unanswered
#define NET_HOSTREQ_TIMEOUT_MS  20000u // give up (old master / unreachable) — clear error to the user

/* shared resolved master address */
static ENetAddress s_masterAddr;
static u8 s_masterResolved = 0;

/* server heartbeat state */
static u32 s_hbLastMs = 0;

/* browser transport state */
static ENetSocket s_browserSock = ENET_SOCKET_NULL;
static u32 s_listReqMs = 0;
// Per-entry direct-query bookkeeping, parallel to g_NetServerList[].
static ENetAddress s_entryAddr[NET_BROWSER_MAX];
static u8  s_entryAddrValid[NET_BROWSER_MAX];
static u32 s_entryQueryMs[NET_BROWSER_MAX];
// fojo: the browser on the list file (net/netbrowse.h). No master: the rows
// are servers.json's, and each is asked directly.
static u8 s_listMode = 0;                       // rows come from the list file
static u32 s_listTouchMs = 0;                   // when something last asked for rows
static u8 s_entryResolveTried[NET_BROWSER_MAX]; // the row's host has been looked up
static u8 s_entrySilent[NET_BROWSER_MAX];       // queries sent since its last answer
#define NET_BROWSE_SILENT_AFTER 3u    // unanswered queries before a row reads as not answering
#define NET_BROWSE_IDLE_MS      30000u // nobody asked for rows: close the socket
// Which server the Details view is currently bound to (so stray details replies
// from a previously-selected server don't overwrite the active one).
static ENetAddress s_detailsAddr;
static u8 s_detailsAddrValid = 0;

PD_CONSTRUCTOR static void netMasterConfigInit(void)
{
#if NET_MASTER_ENABLED
	configRegisterString("Net.Master.Addr", g_NetMasterAddr, sizeof(g_NetMasterAddr) - 1);
	configRegisterUInt("Net.Master.Port", &g_NetMasterPort, 0, 0xFFFF);
	configRegisterInt("Net.Master.Advertise", &g_NetMasterAdvertise, 0, 1);
#endif
}

/* helpers */

// Same 16-bit checksum the PDQM query response uses (net.c). Master-protocol
// packets carry no app-layer checksum (UDP's is relied on); only the direct
// query reply is checksummed, and this validates it.
static u16 netQueryCrc(const u8 *data, u32 len)
{
	u16 crc = 0xFFFF;
	u16 x;
	for (u32 i = 0; i < len; ++i) {
		x = crc >> 8 ^ data[i];
		x ^= x >> 4;
		crc += (crc << 8) ^ (x << 12) ^ (x << 5) ^ x;
	}
	return crc;
}

static s32 netAddrEqual(const ENetAddress *a, const ENetAddress *b)
{
	return a->port == b->port && memcmp(&a->ipv6, &b->ipv6, sizeof(a->ipv6)) == 0;
}

// Resolve g_NetMasterAddr:g_NetMasterPort into s_masterAddr once. Blocking DNS,
// but only on the first use per session. Returns 1 on success.
static u8 netMasterResolve(void)
{
	// the one door every use of a master goes through: the heartbeat, the
	// list request and the Host Online request. Shut, whatever --master or
	// an old pd.ini says.
	if (!NET_MASTER_ENABLED) {
		return 0;
	}
	if (s_masterResolved) {
		return 1;
	}
	// ini override (Net.Master.Addr) if set, else the compiled-in default IP.
	const char *addr = g_NetMasterAddr[0] ? g_NetMasterAddr : NET_MASTER_DEFAULT_ADDR;
	if (!addr[0]) {
		return 0;
	}
	memset(&s_masterAddr, 0, sizeof(s_masterAddr));
	if (enet_address_set_hostname(&s_masterAddr, addr) != 0) {
		sysLogPrintf(LOG_WARNING, "NET: could not resolve master server '%s'", addr);
		return 0;
	}
	// A 0 / unset port (e.g. a stale pd.ini) falls back to the baked-in default
	// instead of sending to the invalid port 0 — which silently breaks discovery.
	s_masterAddr.port = g_NetMasterPort ? (u16)g_NetMasterPort : (u16)NET_MASTER_DEFAULT_PORT;
	s_masterResolved = 1;
	return 1;
}

/* server side: advertise to the master */

void netMasterTick(void)
{
	if (!NET_MASTER_ENABLED || g_NetMode != NETMODE_SERVER) {
		return;
	}
	if (!g_NetMasterAdvertise) {
		return;
	}

	// Gate on the heartbeat cadence BEFORE resolving. Stamp the attempt time
	// even on failure so an unresolvable master (bad/placeholder addr, no
	// network) retries at most once per interval — not a blocking getaddrinfo
	// every frame.
	const u32 now = enet_time_get();
	if (s_hbLastMs != 0 && (now - s_hbLastMs) < NET_MASTER_HEARTBEAT_MS) {
		return;
	}
	s_hbLastMs = now ? now : 1u;

	if (!netMasterResolve()) {
		return;
	}

	u8 data[512];
	struct netbuf buf = { .data = data, .size = sizeof(data) };
	netbufStartWrite(&buf);
	netbufWriteData(&buf, NET_MASTER_MAGIC, sizeof(NET_MASTER_MAGIC) - 1);
	netbufWriteU8(&buf, NET_MASTER_MSG_HEARTBEAT);
	netmsgQuerySummaryWrite(&buf); // proto, flags, counts, game type, map, names
	netbufWriteU16(&buf, g_NetServerActualPort ? g_NetServerActualPort : (u16)g_NetServerPort);
	if (!buf.error) {
		netSendConnectionless(&s_masterAddr, buf.data, buf.wp);
	}
}

void netMasterUnregister(void)
{
	if (g_NetMode != NETMODE_SERVER || !s_masterResolved) {
		return;
	}
	if (!g_NetMasterAdvertise) {
		return;
	}

	u8 data[16];
	struct netbuf buf = { .data = data, .size = sizeof(data) };
	netbufStartWrite(&buf);
	netbufWriteData(&buf, NET_MASTER_MAGIC, sizeof(NET_MASTER_MAGIC) - 1);
	netbufWriteU8(&buf, NET_MASTER_MSG_UNREGISTER);
	netbufWriteU16(&buf, g_NetServerActualPort ? g_NetServerActualPort : (u16)g_NetServerPort);
	if (!buf.error) {
		netSendConnectionless(&s_masterAddr, buf.data, buf.wp);
	}

	s_hbLastMs = 0; // a fresh server in this process re-registers immediately
}

void netMasterHandlePacket(const u8 *data, s32 len)
{
	if (len < 6 || memcmp(data, NET_MASTER_MAGIC, sizeof(NET_MASTER_MAGIC) - 1) != 0) {
		return;
	}
	if (data[5] == NET_MASTER_MSG_REGISTER_ACK) {
		struct netbuf buf;
		netbufStartReadData(&buf, data, len);
		netbufReadSkip(&buf, 6); // magic + type
		const char *seen = netbufReadStr(&buf);
		if (!buf.error && seen && seen[0]) {
			sysLogPrintf(LOG_NOTE, "NET: master sees this server as %s", seen);
		}
	}
}

/* client side: server browser */

static void netBrowserResetList(void)
{
	memset(g_NetServerList, 0, sizeof(g_NetServerList));
	memset(s_entryAddrValid, 0, sizeof(s_entryAddrValid));
	memset(s_entryQueryMs, 0, sizeof(s_entryQueryMs));
	memset(s_entryResolveTried, 0, sizeof(s_entryResolveTried));
	memset(s_entrySilent, 0, sizeof(s_entrySilent));
	g_NetServerCount = 0;
}

static void netBrowserSendQuery(const ENetAddress *addr, u8 querytype)
{
	u8 pkt[6];
	memcpy(pkt, NET_QUERY_MAGIC, sizeof(NET_QUERY_MAGIC) - 1);
	pkt[5] = querytype;
	ENetBuffer eb;
	eb.data = pkt;
	eb.dataLength = sizeof(pkt);
	enet_socket_send(s_browserSock, addr, &eb, 1);
}

static void netBrowserSendListRequest(void)
{
	if (!netMasterResolve()) {
		g_NetBrowserState = NETBROWSER_ERROR;
		return;
	}

	u8 pkt[16];
	struct netbuf buf = { .data = pkt, .size = sizeof(pkt) };
	netbufStartWrite(&buf);
	netbufWriteData(&buf, NET_MASTER_MAGIC, sizeof(NET_MASTER_MAGIC) - 1);
	netbufWriteU8(&buf, NET_MASTER_MSG_LIST_REQUEST);
	netbufWriteU32(&buf, NET_PROTOCOL_VER);

	ENetBuffer eb;
	eb.data = buf.data;
	eb.dataLength = buf.wp;
	enet_socket_send(s_browserSock, &s_masterAddr, &eb, 1);

	s_listReqMs = enet_time_get();
	if (g_NetBrowserState != NETBROWSER_LISTED) {
		g_NetBrowserState = NETBROWSER_REQUESTING;
	}
}

static s32 netBrowserFindEntry(const ENetAddress *from)
{
	for (s32 i = 0; i < g_NetServerCount; i++) {
		if (s_entryAddrValid[i] && netAddrEqual(&s_entryAddr[i], from)) {
			return i;
		}
	}
	return -1;
}

static void netBrowserAddOrUpdate(const char *addr, u8 flags, u8 nc, u8 mc, u8 ns,
		u8 stage, u8 scen, const char *name)
{
	if (!addr || !addr[0]) {
		return;
	}

	s32 idx = -1;
	for (s32 i = 0; i < g_NetServerCount; i++) {
		if (strcmp(g_NetServerList[i].addr, addr) == 0) {
			idx = i;
			break;
		}
	}

	if (idx < 0) {
		if (g_NetServerCount >= NET_BROWSER_MAX) {
			return;
		}
		idx = g_NetServerCount++;
		memset(&g_NetServerList[idx], 0, sizeof(g_NetServerList[idx]));
		strncpy(g_NetServerList[idx].addr, addr, NET_MAX_ADDR);
		g_NetServerList[idx].addr[NET_MAX_ADDR] = '\0';
		g_NetServerList[idx].ping = NET_PING_PENDING;
		s_entryAddrValid[idx] = (u8)(netParseAddr(&s_entryAddr[idx], addr) ? 1 : 0);
		s_entryQueryMs[idx] = 0; // ping ASAP on the next tick
	}

	// Adopt the master's snapshot only until a direct reply gives live data
	// (a direct reply sets ping != NET_PING_PENDING).
	if (g_NetServerList[idx].ping == NET_PING_PENDING) {
		struct netserverentry *e = &g_NetServerList[idx];
		e->flags = flags;
		e->num_clients = nc;
		e->max_clients = mc;
		e->num_sims = ns;
		e->stagenum = stage;
		e->scenario = scen;
		strncpy(e->name, name ? name : "", NET_BROWSER_NAME_LEN - 1);
		e->name[NET_BROWSER_NAME_LEN - 1] = '\0';
	}
}

static void netBrowserParseList(const u8 *data, s32 len)
{
	struct netbuf buf;
	netbufStartReadData(&buf, data, len);
	netbufReadSkip(&buf, 6); // magic + type
	(void)netbufReadU16(&buf); // total (informational)
	(void)netbufReadU8(&buf);  // pkt_index
	(void)netbufReadU8(&buf);  // pkt_count
	const u8 n = netbufReadU8(&buf);

	for (u8 i = 0; i < n; i++) {
		const char *addr = netbufReadStr(&buf);
		const u8 flags = netbufReadU8(&buf);
		const u8 nc = netbufReadU8(&buf);
		const u8 mc = netbufReadU8(&buf);
		const u8 ns = netbufReadU8(&buf);
		const u8 stage = netbufReadU8(&buf);
		const u8 scen = netbufReadU8(&buf);
		const char *name = netbufReadStr(&buf);
		if (buf.error) {
			break;
		}
		netBrowserAddOrUpdate(addr, flags, nc, mc, ns, stage, scen, name);
	}

	if (g_NetBrowserState == NETBROWSER_REQUESTING) {
		g_NetBrowserState = NETBROWSER_LISTED;
	}
}

static void netBrowserParseQuery(const u8 *data, s32 len, const ENetAddress *from)
{
	const u16 size = (u16)(data[5] | (data[6] << 8));
	if (size < 9 || (s32)size > len) {
		return;
	}
	const u16 crcStored = (u16)(data[size - 2] | (data[size - 1] << 8));
	if (netQueryCrc(data, (u32)(size - 2)) != crcStored) {
		return;
	}

	struct netbuf buf;
	netbufStartReadData(&buf, data, (u32)(size - 2)); // readable region excludes the checksum
	netbufReadSkip(&buf, 5);    // magic
	(void)netbufReadU16(&buf);  // size field
	const u32 proto = netbufReadU32(&buf); // protocol_ver (join enforces the match)
	const u8 flags = netbufReadU8(&buf);
	const u8 nc = netbufReadU8(&buf);
	const u8 mc = netbufReadU8(&buf);
	const u8 ns = netbufReadU8(&buf);
	const u8 stage = netbufReadU8(&buf);
	const u8 scen = netbufReadU8(&buf);
	const char *name = netbufReadStr(&buf);
	(void)netbufReadStr(&buf); // rom name
	const char *mod = netbufReadStr(&buf); // mod dir basename (netModDirName)
	if (buf.error) {
		return;
	}

	// fojo: the block a fojo server adds after the summary (net/netbrowse.h).
	// 0 = none there (kai's own server, an older fojo); what follows is then
	// kai's details block or nothing, as before.
	struct netbrowseinfo info;
	const s32 infolen = netBrowseInfoRead(buf.data + buf.rp, netbufReadLeft(&buf), &info);
	if (infolen > 0) {
		netbufReadSkip(&buf, (u32)infolen);
	}

	const u32 now = enet_time_get();
	const s32 idx = netBrowserFindEntry(from);
	if (idx >= 0) {
		struct netserverentry *e = &g_NetServerList[idx];
		e->proto = proto;
		e->answered = 1;
		e->hasinfo = infolen > 0;
		if (infolen > 0) {
			u8 mymods = 0;
			const u32 mydigest = netBrowseModsDigest(&mymods);
			e->info = info;
			e->modsmatch = (info.nummods == mymods && info.modsdigest == mydigest);
		}
		s_entrySilent[idx] = 0;
		e->flags = flags;
		e->num_clients = nc;
		e->max_clients = mc;
		e->num_sims = ns;
		e->stagenum = stage;
		e->scenario = scen;
		// on the list file the row keeps the file's name: every dedicated
		// server calls itself the same thing until its operator says otherwise
		if (!s_listMode) {
			strncpy(e->name, name ? name : "", NET_BROWSER_NAME_LEN - 1);
			e->name[NET_BROWSER_NAME_LEN - 1] = '\0';
		}
		const u32 sent = s_entryQueryMs[idx];
		const u32 rtt = (sent && now >= sent) ? (now - sent) : 0u;
		e->ping = (rtt >= NET_PING_PENDING) ? (u16)(NET_PING_PENDING - 1) : (u16)rtt;
	}

	// A details block follows the summary only when we asked for it (querytype
	// DETAILS), which we only do for the Details view's selected server.
	// (a fojo block that starts right and reads wrong ends the reply here)
	if (infolen < 0 || netbufReadLeft(&buf) <= 0) {
		return;
	}

	const u8 committed = (u8)(s_detailsAddrValid && netAddrEqual(from, &s_detailsAddr));

	struct netserverdetails d;
	memset(&d, 0, sizeof(d));
	d.valid = 1;
	if (idx >= 0) {
		strncpy(d.addr, g_NetServerList[idx].addr, NET_MAX_ADDR);
	}
	strncpy(d.name, name ? name : "", NET_BROWSER_NAME_LEN - 1);
	d.flags = flags;
	d.stagenum = stage;
	d.scenario = scen;
	// Mod compatibility marker for the Details view: the join auth rejects a
	// mod-dir mismatch (basename compare, netmsgClcAuthRead), so compute the
	// same comparison here and let the UI warn before a doomed connect.
	strncpy(d.mod, mod ? mod : "", sizeof(d.mod) - 1);
	d.modmatch = strcasecmp(d.mod, netModDirName()) == 0;
	d.scorelimit = netbufReadU8(&buf);
	d.timelimit = netbufReadU8(&buf);
	d.teamscorelimit = netbufReadU16(&buf);

	const u8 np = netbufReadU8(&buf);
	for (u8 i = 0; i < np; i++) {
		const char *pn = netbufReadStr(&buf);
		const u16 png = netbufReadU16(&buf);
		const u8 tm = netbufReadU8(&buf);
		const s16 sc = netbufReadS16(&buf);
		const s16 dt = netbufReadS16(&buf);
		if (buf.error) {
			return;
		}
		if (i < NET_MAX_CLIENTS) {
			strncpy(d.players[i].name, pn ? pn : "", NET_MAX_NAME - 1);
			d.players[i].ping = png;
			d.players[i].team = tm;
			d.players[i].score = sc;
			d.players[i].deaths = dt;
		}
	}
	d.num_players = (np < NET_MAX_CLIENTS) ? np : (u8)NET_MAX_CLIENTS;

	const u8 nb = netbufReadU8(&buf);
	for (u8 i = 0; i < nb; i++) {
		const char *bn = netbufReadStr(&buf);
		const u8 tm = netbufReadU8(&buf);
		const u8 df = netbufReadU8(&buf);
		const s16 sc = netbufReadS16(&buf);
		if (buf.error) {
			return;
		}
		if (i < NET_MAX_BOTS) {
			strncpy(d.sims[i].name, bn ? bn : "", NET_MAX_NAME - 1);
			d.sims[i].team = tm;
			d.sims[i].difficulty = df;
			d.sims[i].score = sc;
		}
	}
	d.num_sims = (nb < NET_MAX_BOTS) ? nb : (u8)NET_MAX_BOTS;

	if (!buf.error && committed) {
		g_NetServerDetails = d;
	}
}

// the browser's own socket, for master pages and direct queries alike
static s32 netBrowserSockOpen(void)
{
	s_browserSock = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
	if (s_browserSock == ENET_SOCKET_NULL) {
		sysLogPrintf(LOG_ERROR, "NET: server browser socket create failed");
		g_NetBrowserState = NETBROWSER_ERROR;
		return 0;
	}
	// enet_socket_create() makes a PF_INET6 socket; clear V6ONLY (as
	// enet_host_create does) so we can reach IPv4 servers / master via
	// v4-mapped addresses. Without this, sends to IPv4 hosts silently fail.
	enet_socket_set_option(s_browserSock, ENET_SOCKOPT_IPV6_V6ONLY, 0);
	enet_socket_set_option(s_browserSock, ENET_SOCKOPT_NONBLOCK, 1);
	enet_socket_set_option(s_browserSock, ENET_SOCKOPT_BROADCAST, 1);

	s_detailsAddrValid = 0;
	g_NetServerDetails.valid = 0;
	g_NetBrowserState = NETBROWSER_IDLE;
	return 1;
}

void netBrowserOpen(void)
{
	if (s_browserSock != ENET_SOCKET_NULL) {
		return; // already open
	}
	if (!netBrowserSockOpen()) {
		return;
	}

	s_listMode = 0;
	s_masterResolved = 0; // re-resolve in case Net.Master.Addr changed
	netBrowserResetList();
	netBrowserSendListRequest();
}

/* fojo: the browser on the list file (net/netbrowse.h) */

// rebuild the rows from servers.json. A row whose address is still listed
// keeps what its server last said, so a reload does not blank the screen.
// a control byte in a string another machine wrote (chat, a server name)
// indexed the PD font table below zero, and an escape sequence reached the
// terminal; draw it as '?'. bytes >= 0x80 stay: imgui draws them as UTF-8
// and the PD text renderers skip them without a JPN glyph cache.
static void netBrowsePrintable(char *s)
{
	for (; *s; s++) {
		const u8 c = (u8)*s;
		if (c < 0x20 || c == 0x7f) {
			*s = '?';
		}
	}
}

static void netBrowseSeed(void)
{
	static struct netserverentry old[NET_BROWSER_MAX];
	static ENetAddress oldaddr[NET_BROWSER_MAX];
	static u8 oldvalid[NET_BROWSER_MAX], oldtried[NET_BROWSER_MAX], oldsilent[NET_BROWSER_MAX];
	static u32 oldquery[NET_BROWSER_MAX];
	const s32 oldcount = g_NetServerCount;

	memcpy(old, g_NetServerList, sizeof(old));
	memcpy(oldaddr, s_entryAddr, sizeof(oldaddr));
	memcpy(oldvalid, s_entryAddrValid, sizeof(oldvalid));
	memcpy(oldtried, s_entryResolveTried, sizeof(oldtried));
	memcpy(oldsilent, s_entrySilent, sizeof(oldsilent));
	memcpy(oldquery, s_entryQueryMs, sizeof(oldquery));
	netBrowserResetList();

	const s32 n = netServersCount();
	for (s32 i = 0; i < n && g_NetServerCount < NET_BROWSER_MAX; i++) {
		const struct netlistentry *row = netServersGet(i);
		const s32 idx = g_NetServerCount++;
		struct netserverentry *e = &g_NetServerList[idx];
		char addr[NET_MAX_ADDR + 1];
		s32 kept = 0;

		netServersAddr(row, addr, sizeof(addr));
		for (s32 o = 0; o < oldcount; o++) {
			if (strcmp(old[o].addr, addr) == 0) {
				*e = old[o];
				s_entryAddr[idx] = oldaddr[o];
				s_entryAddrValid[idx] = oldvalid[o];
				s_entryResolveTried[idx] = oldtried[o];
				s_entrySilent[idx] = oldsilent[o];
				s_entryQueryMs[idx] = oldquery[o];
				kept = 1;
				break;
			}
		}
		if (!kept) {
			memset(e, 0, sizeof(*e));
			snprintf(e->addr, sizeof(e->addr), "%s", addr);
			e->ping = NET_PING_PENDING;
		}
		// the name is the file's; the version is the server's once it has said
		snprintf(e->name, sizeof(e->name), "%s", row->name);
		if (!e->answered) {
			e->proto = row->proto;
		}
		snprintf(e->listcaptain, sizeof(e->listcaptain), "%s", row->captain);
		snprintf(e->updated, sizeof(e->updated), "%s", row->updated);
		snprintf(e->game, sizeof(e->game), "%s", row->game);
		snprintf(e->client, sizeof(e->client), "%s", row->client);
		netBrowsePrintable(e->name);
		netBrowsePrintable(e->listcaptain);
		netBrowsePrintable(e->updated);
		netBrowsePrintable(e->game);
		netBrowsePrintable(e->client);
	}
	g_NetBrowserState = NETBROWSER_LISTED;
}

void netBrowseOpen(void)
{
	s_listTouchMs = enet_time_get();
	if (s_browserSock != ENET_SOCKET_NULL) {
		return; // open already (ours, or kai's menu holding the master's list)
	}
	if (!netBrowserSockOpen()) {
		return;
	}
	s_listMode = 1;
	netServersPoll();
	netBrowseSeed();
	netDirectoryFetch(); // the list we have now, and a newer one on its way
}

void netBrowseRefresh(void)
{
	if (!s_listMode || s_browserSock == ENET_SOCKET_NULL) {
		return;
	}
	netServersReload();
	netBrowseSeed();
	netDirectoryFetch();
	for (s32 i = 0; i < g_NetServerCount; i++) {
		s_entryQueryMs[i] = 0;
		s_entrySilent[i] = 0;
		s_entryResolveTried[i] = s_entryAddrValid[i];
	}
}

s32 netBrowseCount(void)
{
	return s_listMode ? g_NetServerCount : 0;
}

s32 netBrowseRow(s32 i, struct netbrowserow *out)
{
	if (!s_listMode || i < 0 || i >= g_NetServerCount) {
		return 0;
	}
	const struct netserverentry *e = &g_NetServerList[i];

	memset(out, 0, sizeof(*out));
	snprintf(out->name, sizeof(out->name), "%s", e->name);
	snprintf(out->addr, sizeof(out->addr), "%s", e->addr);
	snprintf(out->listcaptain, sizeof(out->listcaptain), "%s", e->listcaptain);
	snprintf(out->updated, sizeof(out->updated), "%s", e->updated);
	snprintf(out->game, sizeof(out->game), "%s", e->game);
	snprintf(out->client, sizeof(out->client), "%s", e->client);
	out->foreign = netBrowseIsForeign(e->game, e->client);
	out->stale = netBrowseIsStale(e->updated, (s64)time(NULL), g_NetBrowseStaleHours);
	out->proto = e->proto;
	if (s_entrySilent[i] >= NET_BROWSE_SILENT_AFTER || (s_entryResolveTried[i] && !s_entryAddrValid[i])) {
		out->state = NETBROWSE_SILENT;
	} else if (e->answered) {
		out->state = NETBROWSE_UP;
	} else {
		out->state = NETBROWSE_ASKING;
	}
	if (e->answered) {
		out->ping = e->ping == NET_PING_PENDING ? 0 : e->ping;
		out->qflags = e->flags;
		out->players = e->num_clients;
		out->maxplayers = e->max_clients;
		out->sims = e->num_sims;
		out->hasinfo = e->hasinfo;
		out->info = e->info;
		out->modsmatch = e->modsmatch;
	}
	return 1;
}

void netBrowserClose(void)
{
	s_listMode = 0;
	if (s_browserSock != ENET_SOCKET_NULL) {
		enet_socket_destroy(s_browserSock);
		s_browserSock = ENET_SOCKET_NULL;
	}
	s_detailsAddrValid = 0;
	g_NetServerDetails.valid = 0;
	g_NetBrowserState = NETBROWSER_IDLE;
}

void netBrowserRefresh(void)
{
	if (s_browserSock == ENET_SOCKET_NULL) {
		return;
	}
	netBrowserResetList();
	g_NetServerDetails.valid = 0;
	g_NetBrowserState = NETBROWSER_REQUESTING;
	netBrowserSendListRequest();
}

s32 netBrowserQueryDetails(s32 index)
{
	if (index < 0 || index >= g_NetServerCount || s_browserSock == ENET_SOCKET_NULL) {
		return -1;
	}
	if (!s_entryAddrValid[index]) {
		return -1;
	}
	s_detailsAddr = s_entryAddr[index];
	s_detailsAddrValid = 1;
	// Stamp the query time so the reply (which carries the summary prefix too)
	// yields a correct ping for this entry, not one measured against the older
	// background summary ping.
	s_entryQueryMs[index] = enet_time_get();
	netBrowserSendQuery(&s_entryAddr[index], NET_QUERYTYPE_DETAILS);
	return 0;
}

void netBrowserTick(void)
{
	if (s_browserSock == ENET_SOCKET_NULL) {
		return;
	}

	const u32 now = enet_time_get();

	// 1) drain all pending datagrams (master list pages + direct query replies)
	for (;;) {
		static u8 rxbuf[1500]; // a query reply runs to 1400 (net.c netServerQueryResponse)
		ENetAddress from;
		ENetBuffer eb;
		memset(&from, 0, sizeof(from));
		eb.data = rxbuf;
		eb.dataLength = sizeof(rxbuf);
		const int r = enet_socket_receive(s_browserSock, &from, &eb, 1);
		if (r <= 0) {
			break;
		}
		if (r >= 6 && memcmp(rxbuf, NET_MASTER_MAGIC, sizeof(NET_MASTER_MAGIC) - 1) == 0) {
			if (rxbuf[5] == NET_MASTER_MSG_LIST_RESPONSE) {
				netBrowserParseList(rxbuf, r);
			}
		} else if (r >= 9 && memcmp(rxbuf, NET_QUERY_MAGIC, sizeof(NET_QUERY_MAGIC) - 1) == 0) {
			netBrowserParseQuery(rxbuf, r, &from);
		}
	}

	// 2) keep asking the master until we have a list
	if (!s_listMode && g_NetBrowserState == NETBROWSER_REQUESTING && (now - s_listReqMs) >= NET_BROWSER_RETRY_MS) {
		netBrowserSendListRequest();
	}

	// fojo: on the list file there is no master. Follow the file, look one
	// host up a frame (a name that does not resolve can block for a while,
	// so never a screenful at once), and close when nobody is looking.
	if (s_listMode) {
		if ((now - s_listTouchMs) >= NET_BROWSE_IDLE_MS) {
			netBrowserClose();
			return;
		}
		if (netServersPoll()) {
			netBrowseSeed();
		}
		for (s32 i = 0; i < g_NetServerCount; i++) {
			if (!s_entryAddrValid[i] && !s_entryResolveTried[i]) {
				s_entryResolveTried[i] = 1;
				s_entryAddrValid[i] = (u8)(netParseAddr(&s_entryAddr[i], g_NetServerList[i].addr) ? 1 : 0);
				break;
			}
		}
	}

	// 3) direct-ping each listed server on a cadence (gives true client ping +
	//    live slot counts independent of the master's snapshot)
	for (s32 i = 0; i < g_NetServerCount; i++) {
		if (!s_entryAddrValid[i]) {
			continue;
		}
		if (s_entryQueryMs[i] == 0 || (now - s_entryQueryMs[i]) >= NET_BROWSER_PING_MS) {
			netBrowserSendQuery(&s_entryAddr[i], NET_QUERYTYPE_SUMMARY);
			s_entryQueryMs[i] = now ? now : 1u;
			if (s_entrySilent[i] < 255) {
				s_entrySilent[i]++;
			}
		}
	}
}

/* client side: Host Online Game request (master spawns a dedicated instance) */

// Mirrors the browser transport: a standalone non-blocking UDP socket (the
// request happens before any g_NetHost exists), 3s retransmit, and a hard
// timeout so an old master that drops the unknown opcode yields a clear error
// instead of an endless spinner.
static ENetSocket s_hostReqSock = ENET_SOCKET_NULL;
static u32 s_hostReqSentMs = 0;
static u32 s_hostReqStartMs = 0;
static char s_hostReqName[NET_BROWSER_NAME_LEN] = "";
static s32 s_hostReqMaxPlayers = 0;
static char s_hostReqPassword[NET_MAX_PASSWORD] = "";
static u32 s_hostReqNonce = 0;

// Per-process random nonce appended to HOST_REQUEST (optional trailing field;
// older masters ignore it). The master keys grant idempotency on (source IP,
// nonce), so another player behind the SAME public IP (CGNAT / household NAT)
// can no longer be handed OUR instance's admin token. Stable for the process
// lifetime so retransmits, cancel/retry and the owner-rejoin flow keep
// returning the same instance + token; a restarted game gets a fresh nonce
// (the old instance reaps once empty). Not a secret — the admin token is the
// credential; this only needs to be unique per requester, so time + ASLR
// entropy is plenty.
static u32 netHostRequestNonce(void)
{
	if (s_hostReqNonce == 0) {
		const u64 us = sysGetMicroseconds();
		s_hostReqNonce = (u32)us ^ (u32)(us >> 32)
			^ (u32)((size_t)&s_hostReqNonce >> 4)
			^ (enet_time_get() << 16);
		if (s_hostReqNonce == 0) {
			s_hostReqNonce = 1; // 0 is the "not generated yet" sentinel
		}
	}
	return s_hostReqNonce;
}

static void netHostRequestSend(void)
{
	if (!netMasterResolve()) {
		strcpy(g_NetHostDenyReason, "Could not resolve master server");
		g_NetHostRequestState = NETHOSTREQ_ERROR;
		return;
	}

	u8 pkt[256];
	struct netbuf buf = { .data = pkt, .size = sizeof(pkt) };
	netbufStartWrite(&buf);
	netbufWriteData(&buf, NET_MASTER_MAGIC, sizeof(NET_MASTER_MAGIC) - 1);
	netbufWriteU8(&buf, NET_MASTER_MSG_HOST_REQUEST);
	netbufWriteU32(&buf, NET_PROTOCOL_VER);
	netbufWriteStr(&buf, s_hostReqName);
	netbufWriteU8(&buf, (u8)s_hostReqMaxPlayers);
	netbufWriteStr(&buf, s_hostReqPassword);
	// Optional trailing nonce (see netHostRequestNonce). Old masters read only
	// the fields above and ignore the extra bytes.
	netbufWriteU32(&buf, netHostRequestNonce());

	ENetBuffer eb;
	eb.data = buf.data;
	eb.dataLength = buf.wp;
	enet_socket_send(s_hostReqSock, &s_masterAddr, &eb, 1);

	s_hostReqSentMs = enet_time_get();
}

void netHostRequestOpen(const char *name, s32 maxplayers, const char *password)
{
	if (s_hostReqSock != ENET_SOCKET_NULL) {
		return; // already requesting
	}

	s_hostReqSock = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
	if (s_hostReqSock == ENET_SOCKET_NULL) {
		sysLogPrintf(LOG_ERROR, "NET: host request socket create failed");
		strcpy(g_NetHostDenyReason, "Socket create failed");
		g_NetHostRequestState = NETHOSTREQ_ERROR;
		return;
	}
	// Same socket options as the browser: clear V6ONLY so sends to the IPv4
	// master work via v4-mapped addresses, and don't block the frame.
	enet_socket_set_option(s_hostReqSock, ENET_SOCKOPT_IPV6_V6ONLY, 0);
	enet_socket_set_option(s_hostReqSock, ENET_SOCKOPT_NONBLOCK, 1);

	strncpy(s_hostReqName, (name && name[0]) ? name : "Hosted Game", NET_BROWSER_NAME_LEN - 1);
	s_hostReqName[NET_BROWSER_NAME_LEN - 1] = '\0';
	s_hostReqMaxPlayers = (maxplayers >= 2 && maxplayers <= NET_MAX_CLIENTS) ? maxplayers : NET_MAX_CLIENTS;
	strncpy(s_hostReqPassword, password ? password : "", NET_MAX_PASSWORD - 1);
	s_hostReqPassword[NET_MAX_PASSWORD - 1] = '\0';

	g_NetHostGrantAddr[0] = '\0';
	g_NetHostGrantToken[0] = '\0';
	g_NetHostDenyReason[0] = '\0';

	s_masterResolved = 0; // re-resolve in case Net.Master.Addr changed
	g_NetHostRequestState = NETHOSTREQ_REQUESTING;
	s_hostReqStartMs = enet_time_get();
	netHostRequestSend();
}

void netHostRequestClose(void)
{
	if (s_hostReqSock != ENET_SOCKET_NULL) {
		enet_socket_destroy(s_hostReqSock);
		s_hostReqSock = ENET_SOCKET_NULL;
	}
	// Keep grant/deny fields: the caller acts on them after closing. Reset the
	// state machine only if a request is still pending (cancelled mid-flight).
	if (g_NetHostRequestState == NETHOSTREQ_REQUESTING) {
		g_NetHostRequestState = NETHOSTREQ_IDLE;
	}
}

void netHostRequestTick(void)
{
	if (s_hostReqSock == ENET_SOCKET_NULL || g_NetHostRequestState != NETHOSTREQ_REQUESTING) {
		return;
	}

	const u32 now = enet_time_get();

	for (;;) {
		static u8 rxbuf[512];
		ENetAddress from;
		ENetBuffer eb;
		memset(&from, 0, sizeof(from));
		eb.data = rxbuf;
		eb.dataLength = sizeof(rxbuf);
		const int r = enet_socket_receive(s_hostReqSock, &from, &eb, 1);
		if (r <= 0) {
			break;
		}
		if (r < 6 || memcmp(rxbuf, NET_MASTER_MAGIC, sizeof(NET_MASTER_MAGIC) - 1) != 0) {
			continue;
		}

		struct netbuf buf;
		netbufStartReadData(&buf, rxbuf, (u32)r);
		netbufReadSkip(&buf, 6); // magic + type

		if (rxbuf[5] == NET_MASTER_MSG_HOST_GRANT) {
			const char *addr = netbufReadStr(&buf);
			const char *token = netbufReadStr(&buf);
			if (buf.error || !addr || !addr[0] || !token || !token[0]) {
				continue;
			}
			strncpy(g_NetHostGrantAddr, addr, NET_MAX_ADDR);
			g_NetHostGrantAddr[NET_MAX_ADDR] = '\0';
			strncpy(g_NetHostGrantToken, token, NET_MAX_PASSWORD - 1);
			g_NetHostGrantToken[NET_MAX_PASSWORD - 1] = '\0';
			g_NetHostRequestState = NETHOSTREQ_GRANTED;
			sysLogPrintf(LOG_NOTE, "NET: host request granted: %s", g_NetHostGrantAddr);
			return;
		}

		if (rxbuf[5] == NET_MASTER_MSG_HOST_DENY) {
			const char *reason = netbufReadStr(&buf);
			strncpy(g_NetHostDenyReason,
					(!buf.error && reason && reason[0]) ? reason : "Request denied",
					NET_HOSTREQ_REASON_LEN - 1);
			g_NetHostDenyReason[NET_HOSTREQ_REASON_LEN - 1] = '\0';
			g_NetHostRequestState = NETHOSTREQ_DENIED;
			sysLogPrintf(LOG_NOTE, "NET: host request denied: %s", g_NetHostDenyReason);
			return;
		}
	}

	if ((now - s_hostReqStartMs) >= NET_HOSTREQ_TIMEOUT_MS) {
		strcpy(g_NetHostDenyReason, "No response from master server");
		g_NetHostRequestState = NETHOSTREQ_ERROR;
		return;
	}

	if ((now - s_hostReqSentMs) >= NET_HOSTREQ_RETRY_MS) {
		netHostRequestSend();
	}
}
