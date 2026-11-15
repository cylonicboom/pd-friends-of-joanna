/**
 * `man`: the console's manual. One page per verb in netconsole.c's table.
 *
 *   man            every verb with its one-line summary
 *   man <verb>     that verb's page: summary, usage, notes, who may run it
 *
 * A page is a row in s_conPages below: the verb, a summary, the usage lines
 * and the notes. The "who" line is not written down - it is asked of
 * netConAllowed() when the page is printed, so it follows Api.Allow and
 * Net.ClientAllow as they are set on this machine.
 *
 * Pages go out through netConPrintf like any reply, so they reach the
 * terminal, the chat window and the intercom alike. The intercom wraps a
 * whole reply in one 4K datagram: keep a page under NETCONMAN_BUDGET bytes
 * and a line under 300, which tools/bin/conman-check enforces along with
 * "every verb has a page and every page has a verb". Run it after touching
 * a verb; docs/console-man.md is the long form.
 */

#include <stdio.h>
#include <string.h>
#include <ctype.h>
#ifndef _WIN32
#include <strings.h>
#endif
#include "types.h"
#include "net/net.h"

#define NETCONMAN_BUDGET 3000

struct netconpage {
	const char *verb;
	const char *summary;
	const char *usage; // one form per line
	const char *notes; // free text, one reply line per line; NULL for none
};

// keep the rows in netconsole.c's s_conVerbs order; conman-check compares the two
static const struct netconpage s_conPages[] = {
	{ "help", "the verbs, a line or two per family",
		"help\n"
		"?",
		"The short list. `man <verb>` is the long form for one verb." },
	{ "man", "the manual page for a verb",
		"man\n"
		"man <verb>",
		"Alone, lists every verb with its summary. With a verb, prints its usage,\n"
		"notes and who may run it on this machine as it is configured now.\n"
		"Reading a page is local: a client's own game answers, the host is not asked." },
	{ "mark", "drop a marker in the profiler trace and pd.log",
		"mark <text>",
		"An instant event on the frame track of a --prof / --profdump trace.\n"
		"With the profiler off the text is logged only." },
	{ "status", "what this game is doing",
		"status",
		"Three lines: hosting / client / offline with the port and client count;\n"
		"the picked stage, difficulty and seat roles; in the hub or in a mission." },
	{ "players", "who is connected",
		"players",
		"One line per client: `#<id> <name> - <state>, seat <n>, <ping>ms`, with\n"
		"(host) on the host's own and [standing captain] where that applies.\n"
		"The id is what kick and standing add take." },
	{ "kick", "drop a client",
		"kick <id|name>",
		"Host only. The id is the number `players` shows; a name must match whole,\n"
		"case-insensitive. The host cannot kick itself." },
	{ "say", "a server line in everyone's chat",
		"say <text>",
		"Goes out as `[server] <text>`. Nothing is echoed besides the line itself." },
	{ "stage", "show, pick or list the Team Mission stage",
		"stage\n"
		"stage list\n"
		"stage <n|name>",
		"Alone, shows the pick. `list` prints the unlocked solo stages with their\n"
		"index. An argument picks one (host only): a solo stage index, a STAGE_*\n"
		"row name, or any part of the display name, case-insensitive\n"
		"(`stage defection`). A locked stage is refused." },
	{ "roles", "show or set the role of each seat",
		"roles\n"
		"roles <letter per seat>",
		"One letter per seat, first seat the host's, commas and spaces optional:\n"
		"b the operative (o also reads), c coop, a anti, n nobody. The same\n"
		"spelling as --team-roles. Setting is host only; the reply is the roles\n"
		"as they now stand, or why the set was refused." },
	{ "diff", "show or set the mission difficulty",
		"diff\n"
		"diff <0-3>",
		"0 agent, 1 special agent, 2 perfect agent, 3 perfect dark. Setting is\n"
		"host only." },
	{ "ready", "mark yourself ready in the hub",
		"ready",
		"The player's own verb, lobby only. `unready` takes it back." },
	{ "unready", "take your ready back",
		"unready",
		"The player's own verb, lobby only." },
	{ "captain", "this machine's captain key",
		"captain key\n"
		"captain key new\n"
		"captain standing <...>",
		"`key` shows the public half as pk:<base64>, or says there is none.\n"
		"`key new` rotates it; rejoin for the new one to count.\n"
		"`captain standing ...` is the `standing` verb under another spelling and\n"
		"is checked against `standing`'s rights, not captain's." },
	{ "standing", "the standing-captain list",
		"standing\n"
		"standing list\n"
		"standing reload\n"
		"standing add <id|name|principal>\n"
		"standing rm <id|name|principal>",
		"The list has two sources, pd.ini and a file; a file entry shows (file)\n"
		"and is changed in the file, then `reload`. add and rm are host only and\n"
		"take a connected player (the id or name `players` shows) or a principal\n"
		"spelled pk:... or account:... (a uuid: entry is refused: the log says\n"
		"why). A player with no key and no account cannot be added until they\n"
		"run `captain key new` and rejoin." },
	{ "start", "start the armed Team Mission",
		"start",
		"Host only. Refused with the reason when the lobby is not ready to go." },
	{ "verdict", "answer a held join",
		"verdict <joinid> accept|deny [account:<x>] [owns-uuid] [reason]",
		"Host only, and only under Net.Verify=required, where a joining client is\n"
		"held until this arrives. The joinid is the one in the intercom's `join`\n"
		"event. account:<x> names the principal the join is accepted as; on a\n"
		"deny the rest of the line is the reason the player is shown. This is\n"
		"the sidecar's verb; a person rarely types it." },
	{ "state", "who is where in the stage, paged",
		"state\n"
		"state from <n>",
		"First line `stage <num> me <playernum|-1> chrs <count>`, then per chr\n"
		"`c <chrnum> <x> <y> <z> <room> <action> <side>[<order>]`.\n"
		"side: p<N> player N, f friend, h hostile, n non-combatant, judged from\n"
		"the issuer's own player. order: o running orders, w holding after a wait.\n"
		"A reply that stops short ends with `more <n>`; ask again with `from <n>`." },
	{ "list", "catalogs of the loaded stage, paged",
		"list rooms|pads|chrs|weapons\n"
		"list <kind> from <n>",
		"rooms   `r <id> <x> <y> <z>` (the room's centre)\n"
		"pads    `p <id> <room> <x> <y> <z>`\n"
		"chrs    `c <chrnum> <body> <head> <team>`\n"
		"weapons `w <num> <short name>`\n"
		"Paged like state: a last line `more <n>` means `from <n>` carries on." },
	{ "squad", "the issuer's side: health, shield, guns",
		"squad",
		"First line `squad <frame> me <playernum|-1> side <c|a|->`, then per member\n"
		"`s <playernum|-> <chrnum> <role> <body> <head> <wR> <wL> <aR> <aL> <cR> <cL> <health> <shield>`.\n"
		"role: b operative, c coop, a anti, u an ai buddy. w is a weaponnum (-1\n"
		"empty hand), a the rounds loaded, c the clip, `-` where pd does not track\n"
		"them. health and shield are per mille. An anti sees the antis; anyone\n"
		"else sees the operative, the coops and the buddies. Never paged." },
	{ "teleport", "move your own player to an anchor",
		"teleport <anchor>",
		"anchor: pad <n> | chr <n> | room <n> | pos <x> <y> <z>. Numbers take 0x\n"
		"or decimal. A chr anchor lands near the chr; a room is its centre.\n"
		"Moves the issuer's own player and no one else's. Typed on a client the\n"
		"line is sent to the host and answered from there." },
	{ "order", "queue steps for a chr in place of its ailist",
		"order <chr>\n"
		"order <chr> goto <anchor>\n"
		"order <chr> wait\n"
		"order <chr> release\n"
		"order release all",
		"anchor: pad <n> | chr <n> | room <n> | pos <x> <y> <z>.\n"
		"With only a chr, says what it has queued. goto adds a step; wait makes\n"
		"it hold when the queue runs out; release hands it back to its ailist.\n"
		"A player cannot be ordered. A remote player may order only chrs on\n"
		"their own side. Typed on a client the line is sent to the host." },
	{ "body", "the proportion editor's joint scales",
		"body\n"
		"body map\n"
		"body latch [chrnum]\n"
		"body set <group> <len> <width> <depth>\n"
		"body joint <mtx> <x> <y> <z>\n"
		"body isolate on|off\n"
		"body measure\n"
		"body reset\n"
		"body release",
		"latch takes a chr (the issuer's own with no number) and prints its map,\n"
		"one joint per line; `body` alone prints it again.\n"
		"groups: head torso pelvis upperarms forearms hands thighs shins feet. A\n"
		"paired group sets both sides. joint sets one matrix on its raw local axes.\n"
		"Scales run 0.05 to 4. isolate says whether a child takes its parent's\n"
		"stretch. measure reads each joint's matrix back as last drawn: the length\n"
		"of its three axes, then its position. reset puts every scale back to 1;\n"
		"release lets go of the chr." },
	{ "view", "first or third person for your own camera",
		"view\n"
		"view third|first",
		"Replies `view wants <x>, is <y>`: what was asked for and what the camera\n"
		"is doing this frame, which can differ for a moment." },
	{ "endmission", "end the running mission",
		"endmission",
		"Root only: no allow-list opens it. The host ends the mission; in the hub\n"
		"there is none to end." },
	{ "lua", "run a line of Lua in the game's state",
		"lua <code>\n"
		"lua reload",
		"Root only: no allow-list opens it. `reload` reloads the scripts; anything\n"
		"else is run as a chunk." },
	{ "quit", "shut the game down",
		"quit",
		"Root only: no allow-list opens it. Exits the way SIGTERM does." },
};

static const struct netconpage *netConManFind(const char *verb)
{
	if (strcmp(verb, "?") == 0) {
		verb = "help";
	}
	for (u32 i = 0; i < ARRAYCOUNT(s_conPages); i++) {
		if (strcasecmp(s_conPages[i].verb, verb) == 0) {
			return &s_conPages[i];
		}
	}
	return NULL;
}

// print `text` one reply line per '\n', each behind `prefix`
static void netConManLines(const char *prefix, const char *text)
{
	char line[320];

	while (*text) {
		const char *e = strchr(text, '\n');
		const s32 n = e ? (s32)(e - text) : (s32)strlen(text);
		snprintf(line, sizeof(line), "%s%.*s", prefix, n, text);
		netConPrintf("%s", line);
		text += n;
		if (*text == '\n') {
			text++;
		}
	}
}

// who may run it here and now: asked of netConAllowed, not written down
static void netConManWho(const char *verb)
{
	struct netconorigin api = { NETCON_API, 0, NULL, NULL, NULL, 1 };
	struct netconorigin cl = { NETCON_CLIENT, 0, NULL, NULL, NULL, 1 };
	const s32 a = netConAllowed(&api, verb);
	const s32 c = netConAllowed(&cl, verb);

	if (a && c) {
		netConPrintf("who: root, the intercom, a remote player");
	} else if (a) {
		netConPrintf("who: root, the intercom (Api.Allow); not a remote player (Net.ClientAllow)");
	} else if (c) {
		netConPrintf("who: root, a remote player (Net.ClientAllow); not the intercom (Api.Allow)");
	} else {
		netConPrintf("who: root; not the intercom (Api.Allow), not a remote player (Net.ClientAllow)");
	}
}

void netConMan(const char *arg)
{
	char verb[32];
	s32 n = 0;

	while (arg && (*arg == ' ' || *arg == '/')) {
		arg++;
	}
	while (arg && *arg && *arg != ' ' && n < (s32)sizeof(verb) - 1) {
		verb[n++] = (char)tolower((unsigned char)*arg++);
	}
	verb[n] = '\0';

	if (!*verb) {
		for (u32 i = 0; i < ARRAYCOUNT(s_conPages); i++) {
			netConPrintf("%-10s %s", s_conPages[i].verb, s_conPages[i].summary);
		}
		netConPrintf("man <verb> for the page");
		return;
	}

	const struct netconpage *page = netConManFind(verb);
	if (!page) {
		if (netConOrigin()) {
			netConOrigin()->ok = 0;
		}
		netConPrintf("no manual entry for %s (man lists them)", verb);
		return;
	}

	netConPrintf("%s - %s", page->verb, page->summary);
	netConManLines("usage: ", page->usage);
	if (page->notes) {
		netConManLines("  ", page->notes);
	}
	netConManWho(page->verb);
}
