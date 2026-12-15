/**
 * `man`: the console's manual. One page per verb in netconsole.c's table,
 * and a sub page for any sub-command that needs more than its verb's page
 * has room for.
 *
 *   man                  every verb with its one-line summary
 *   man <verb>           that verb's page: summary, usage, notes, who may run it
 *   man <verb> <sub>...  a sub page: `man body for`, `man body for ratio`
 *
 * A page is a row in s_conPages below: the verb, a summary, the usage lines
 * and the notes. A sub page is a row named for the words that reach it
 * ("body for ratio"), sitting after its verb's row; a page lists the sub
 * pages one word below it on a `more:` line. The last words are enough when
 * they pick one page out of a verb's family: `man body ratio`. The "who" line is not written down - it is asked of
 * netConAllowed() when the page is printed, so it follows Api.Allow,
 * Net.ClientAllow and Captain.Allow as they are set on this machine.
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

// keep the verbs' rows in netconsole.c's s_conVerbs order, each verb's sub
// pages straight after it, a page before the pages below it; conman-check
// compares the two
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
		"With the profiler off the text is logged only.\n"
		"A remote player's line gets `mark: only on your own machine`." },
	{ "status", "what this game is doing",
		"status",
		"Three lines: hosting / client / offline with the port and client count;\n"
		"the picked stage, difficulty and seat roles; in the hub or in a mission." },
	{ "players", "who is connected",
		"players",
		"One line per client: `#<id> <name> - <state>, seat <n>, <ping>ms`, with\n"
		"(host) on the host's own, and [standing captain] or [captain] (the\n"
		"chair) on a player holding a captain's rights.\n"
		"The id is what kick and standing add take." },
	{ "servers", "the server list, with what each server is running",
		"servers\n"
		"servers refresh\n"
		"servers menu",
		"The browser's rows, a line each, read on the machine it is typed on: a\n"
		"client's own game answers, the host is not asked, and a remote player's\n"
		"line that reaches it gets `servers: only on your own machine`. The list\n"
		"is the file Net.ServersFile names (servers.json in the save folder\n"
		"unless set); each listed server is then asked directly and its answer\n"
		"fills the line in.\n"
		"`#<n> <name> <host:port> - up <ms>ms, Team Missions, <mission>,\n"
		"<difficulty>, seats <taken>/<all> (open: <roles>)`, or `Combat Simulator,\n"
		"<arena>, players <n>/<max>`; then `captain <name> (standing)` or `(the\n"
		"chair)` or `no captain (the crew votes)`, and `needs sign-in`, `in\n"
		"progress`, `password` where they apply. A dedicated server's own seat\n"
		"is not counted.\n"
		"A row ends `[cannot join: <why>]` when a join would be turned away: a\n"
		"different version, mods that are not this install's, a mission in\n"
		"progress, full.\n"
		"`stale (listed <when>)` when the file's updated_at for that server is\n"
		"older than Net.Browse.StaleHours (a week unless set; 0 turns it off).\n"
		"`[hidden by Filters]` marks a row the Online menu and the fojOS Servers\n"
		"tab are not showing: by default a server not answering, or stale; the\n"
		"Filters screen there shows them again and narrows by mode, mods, a\n"
		"free seat and sign-in. The filters are kept in pd.ini (Net.Browse.*).\n"
		"This verb still prints every row.\n"
		"`no answer yet` right after opening - ask again in a moment. `not\n"
		"answering` after three unanswered queries or a host that does not\n"
		"resolve. A server that says nothing of its mode is one that sent only\n"
		"the older reply.\n"
		"refresh reads the file again and asks every server again; both also\n"
		"happen by themselves while the list is being looked at.\n"
		"Last line: `<n> listed (<the file>)`.\n"
		"menu puts the game's own Online menu on screen - the same list as a\n"
		"menu, with Join by Address - and answers `servers: the Online menu is\n"
		"up`, or `servers: no menu - <why>`: only from the Institute, and not on\n"
		"a dedicated server." },
	{ "signin", "sign in, by a code typed on a phone",
		"signin\n"
		"signin status\n"
		"signin browser\n"
		"signin cancel",
		"For servers that need sign-in. Runs on the machine it is typed on and\n"
		"never on another's: a remote player's line gets `signin: only on your\n"
		"own machine`.\n"
		"The game starts the sign-in helper (fojo-helper beside the game, or\n"
		"Net.Helper) and shows what it says. No password is typed into the game:\n"
		"you sign in on a browser, your phone's or any other, and the game is\n"
		"handed a pass good for about a month.\n"
		"signin starts one if none is going, then answers as status does.\n"
		"status: `signin: starting - ask again in a moment`, then `signin: on any\n"
		"browser open <address> and enter <code> (<n> s left)`, then `signin:\n"
		"signed in as <who>` or `signin: failed - <why>`. With none going:\n"
		"`signin: nothing going - there is a ticket or a pass here` or `- no\n"
		"ticket or pass here`.\n"
		"browser opens the address on this machine: `signin: opened <address>`,\n"
		"or `signin: no address to open yet`.\n"
		"cancel stops it: `signin: cancelled` or `signin: nothing to cancel`.\n"
		"The same is on the Online menu (Sign In), and Connect on a server that\n"
		"only wants sign-in starts it and joins when it is done.\n"
		"Not on Windows yet: it says to run `fojo-helper login --code` yourself." },
	{ "kick", "drop a client",
		"kick <id|name>",
		"Host only. The id is the number `players` shows; a name must match whole,\n"
		"case-insensitive. The host cannot kick itself. On a client the line goes\n"
		"to the host, which decides.\n"
		"A captain's kick is refused, with the reason, during a mission\n"
		"(`kick: a captain kicks in the lobby, not during a mission`), on the\n"
		"host's seat, on themselves and on any standing captain." },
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
		"(`stage defection`). A locked stage is refused. On a client a line with\n"
		"an argument goes to the host, which decides; alone it reads this\n"
		"machine's own." },
	{ "stage list", "the stages that can be picked",
		"stage list",
		"One line per unlocked solo stage, `<index> <name>`, by the rule the\n"
		"mission list uses on the host's save. The index is what `stage <n>` takes.\n"
		"On a client the host is asked." },
	{ "roles", "show or set the role of each seat",
		"roles\n"
		"roles <letter per seat>",
		"One letter per seat, first seat the host's, commas and spaces optional:\n"
		"b the operative (o also reads), c coop, a anti, n nobody. The same\n"
		"spelling as --team-roles. Setting is host only; the reply is the roles\n"
		"as they now stand, or why the set was refused. On a client a set goes to\n"
		"the host, which decides." },
	{ "diff", "show or set the mission difficulty",
		"diff\n"
		"diff <0-3>",
		"0 agent, 1 special agent, 2 perfect agent, 3 perfect dark. Setting is\n"
		"host only; on a client a set goes to the host, which decides." },
	{ "ready", "mark yourself ready in the hub",
		"ready",
		"The player's own verb, lobby only. `unready` takes it back." },
	{ "unready", "take your ready back",
		"unready",
		"The player's own verb, lobby only." },
	{ "options", "show or set the mission's knobs",
		"options\n"
		"options <name>\n"
		"options <name> <0-255>",
		"The knobs are kept on the host: enemyhealth, enemydamage and\n"
		"enemyaccuracy, each 0 to 255 with 128 the game's own. The host sends\n"
		"them with every Team Mission start, so every machine plays by the same\n"
		"three.\n"
		"Alone: `options enemyhealth <n>, enemydamage <n>, enemyaccuracy <n>`.\n"
		"With a name: `options <name> <n>`. Reading is anyone's; on a client the\n"
		"line goes to the host, which answers.\n"
		"Setting replies `options <name> <n> (was <m>)`, with ` - from the next\n"
		"mission` when one is running. It is the host's, or a captain's while\n"
		"Captain.Allow lists options; anyone else gets `options: not yours to\n"
		"set - that is the host's, or a captain's`. A value out of range gets\n"
		"`options: <name> takes 0 to 255 (128 is the game's own)`." },
	{ "loadout", "show or deal a Team Mission's items",
		"loadout\n"
		"loadout <item> <seat>\n"
		"loadout <item> op",
		"A Team Mission's items and gadgets are each held by one player on the\n"
		"operative's side; guns go to everyone. The table is kept on the host,\n"
		"read from the picked mission at the picked difficulty, and sent with\n"
		"the mission start so every machine gives the same things to the same\n"
		"seats. A Combat Simulator lobby has none.\n"
		"Alone: a line per item, `loadout 0x<nn> <name>: seat <n>`, with\n"
		"` (the operative)` when the item follows the operative's role, or\n"
		"`loadout: this mission deals no items`. Reading is anyone's; on a\n"
		"client the line goes to the host, which answers.\n"
		"<item> is the number the list shows, hex or decimal. <seat> is 1 to 4\n"
		"as `roles` counts them and must be the operative's or a coop seat; op\n"
		"gives the item back to whoever is the operative. An item held by a seat\n"
		"that is later made anti or nobody returns to the operative.\n"
		"Dealing is the host's, or a captain's while Captain.Allow lists roles;\n"
		"anyone else gets `loadout: not yours to set - that is the host's, or a\n"
		"captain's`. It is refused while a mission runs, for a seat off the\n"
		"operative's side and for an item the mission does not have, each with\n"
		"`loadout: <why>`." },
	{ "buddies", "show or set a Team Mission's Perfect Buddies",
		"buddies\n"
		"buddies <0-5>\n"
		"buddies pick <1-5> <operative|random>",
		"How many Perfect Buddies the next Team Mission seats. They sit in the\n"
		"seats after the people, six seats in all, so with four players at most\n"
		"two come. The count is kept on the host (Net.Team.Buddies), which spawns\n"
		"them beside the operative; every other machine shows the host's. A\n"
		"Combat Simulator lobby has none.\n"
		"The reply is `buddies <n>`, or `buddies <n> (<m> fit beside <p>\n"
		"players)` when the lobby has too many people for all of them. Reading is\n"
		"anyone's; on a client the line goes to the host, which answers. When the\n"
		"mods have operatives, a line per buddy follows: `buddy <n>: <name>`, or\n"
		"`buddy <n>: random`.\n"
		"Setting is the host's, or a captain's while Captain.Allow lists roles;\n"
		"anyone else gets `buddies: not yours to set - that is the host's, or a\n"
		"captain's`. A count out of range gets `buddies: buddies <0-5>`." },
	{ "buddies pick", "choose who a Perfect Buddy is",
		"buddies pick <1-5> <operative|random>",
		"Buddy <n> wears that operative from the mods' roster, named by its name\n"
		"or short name in any case; random rolls one when the mission starts.\n"
		"Buddies are counted in seat order, the first after the people being 1.\n"
		"The host rolls and sends who each buddy is with the mission start, so\n"
		"every machine dresses the same buddy the same. The reply is the\n"
		"`buddies` reply. A name the roster lacks gets `buddies: no operative is\n"
		"called <name>`; with no operatives at all every buddy is the game's own\n"
		"and the pick is refused saying so. Rights as `buddies`." },
	{ "match", "show or pick a Combat Simulator lobby's next match",
		"match\n"
		"match list\n"
		"match random\n"
		"match <n|name>",
		"A Combat Simulator server's own: one with a playlist, which waits in\n"
		"the lobby for everyone to ready up and comes back to it after every\n"
		"match. Anywhere else: `match: this is not a Combat Simulator server`.\n"
		"The next match is a row of the server's playlist. After a match the\n"
		"row after the last one played comes up, in order, with no vote; a\n"
		"playlist of one row moves it to another of the host's arenas at\n"
		"random, every other setting the row's own, and the row is then named\n"
		"for that arena. This verb picks over that. A change in the Captain\n"
		"menu's Game Setup rows (sent whole as it is made) replaces it\n"
		"with a setup of the captain's own until the next pick.\n"
		"Alone: `match <n> <name>, <sims> sims`, `match: a captain's own setup\n"
		"on <arena>, <sims> sims`, or `match: none picked yet`.\n"
		"An argument picks: a row number, any part of a row's name,\n"
		"case-insensitive (the first row that has it), or random for a weighted\n"
		"draw. The reply is the match as it now stands. A row that is not there\n"
		"gets `match: no row called '<arg>' (match list)`.\n"
		"Picked while a match is running, it is kept for the lobby after it:\n"
		"`match <n> <name> - after this match`, and it beats the order.\n"
		"Reading is anyone's; on a client the line goes to the host, which\n"
		"answers. Picking is the host's, or a captain's while Captain.Allow\n"
		"lists match; anyone else gets `match: not yours to pick - that is the\n"
		"host's, or a captain's`.\n"
		"The lobby windows show the same thing: the Lobby dialog and the fojOS\n"
		"Netplay tab draw a captain's controls from what this host allows." },
	{ "match list", "the playlist rows that can be picked",
		"match list",
		"One line per row of the server's playlist, `<n> <name>`, with `  (next)`\n"
		"on the one the next start runs. The number is what `match <n>` takes.\n"
		"On a client the host is asked." },
	{ "sims", "show or set a Combat Simulator lobby's simulants",
		"sims\n"
		"sims <0-8>\n"
		"sims <0-8> <difficulty>",
		"How many simulants the next match has and how hard they are. A\n"
		"Combat Simulator server's own, as `match` is.\n"
		"Alone: `sims <n> <difficulty>`.\n"
		"Difficulty is meat, easy, normal, hard, perfect or dark, or 0 to 5 in\n"
		"that order; left out, it stays as it is. The reply is the simulants as\n"
		"they now stand. Anything else gets `sims: 0 to 8, then meat, easy,\n"
		"normal, hard, perfect or dark (or 0 to 5)`.\n"
		"Picking a match puts back that row's own simulants: set them after.\n"
		"Set while a match is running, it is kept for the lobby after it:\n"
		"`sims <n> <difficulty> - after this match`.\n"
		"Reading is anyone's. Setting is the host's, or a captain's while\n"
		"Captain.Allow lists sims; anyone else gets `sims: not yours to set -\n"
		"that is the host's, or a captain's`." },
	{ "captain", "who is captain, and the operator's say over it",
		"captain\n"
		"captain <id|name>\n"
		"captain none\n"
		"captain veto\n"
		"captain sign\n"
		"captain key [new]\n"
		"captain standing <...>",
		"Alone, anyone's: a `captain: #<id> <name> (standing)` or `(the chair)`\n"
		"line per player holding a captain's rights, or `captain: nobody`, then\n"
		"the open vote if there is one. On a client the host is asked.\n"
		"Captains are a server's choice: with Captain.Enable=0 (the default)\n"
		"nobody holds a captain's rights and the reply is `captain: captains are\n"
		"off on this server (Captain.Enable)`; nominate, vote and the operator's\n"
		"verbs are refused the same way.\n"
		"A captain runs what Captain.Allow lists. A standing captain (`man\n"
		"standing`) holds that from the moment they join. The chair is one player\n"
		"the crew voted in (`man nominate`) or the operator appointed, and it\n"
		"counts only while no standing captain is connected.\n"
		"`captain <id|name>`, none, veto and sign are the operator's, from the\n"
		"server's terminal or the host's own chat line: anyone else, the intercom\n"
		"included, gets `captain <sub>: not yours to run - appointing, none, veto\n"
		"and sign are the operator's`.\n"
		"`captain <id|name>` seats a connected player with no vote and tells the\n"
		"room `the operator appointed <name> captain`. It is refused while a\n"
		"standing captain is aboard, and for a player who is one." },
	{ "captain key", "show or rotate this machine's captain key",
		"captain key\n"
		"captain key new",
		"Alone: `captain key pk:<base64>`, the public half, or `captain key: none`.\n"
		"new mints another and replies `captain key rotated - rejoin for it to\n"
		"count`, then shows it; `captain key: could not mint one (no random\n"
		"source)` if it cannot.\n"
		"The key is this machine's: a remote player's line gets `captain key:\n"
		"only on your own machine`." },
	{ "captain standing", "the standing verb under captain's name",
		"captain standing <...>",
		"Hands the rest of the line to `standing` after checking the issuer\n"
		"against `standing`'s rights: `standing: not yours to run` when they\n"
		"fall short. `man standing` has the sub-commands." },
	{ "captain none", "strike the colours: nobody is captain",
		"captain none",
		"The operator's. Empties the chair, ends the open vote and suspends every\n"
		"standing captain's rights until the server restarts. The room is told\n"
		"`the operator struck the colours - nobody is captain`. Where\n"
		"Captain.Elect is on the crew may vote again, and `captain <id|name>`\n"
		"still appoints." },
	{ "captain veto", "end the open vote",
		"captain veto",
		"The operator's. The room is told `the vote for <name> was vetoed by the\n"
		"operator (<y> yes, <n> no of <crew>)`, and the nominee cannot be put up\n"
		"again for Captain.VetoCooldown seconds (300 unless set).\n"
		"`captain veto: no vote is open` when there is none." },
	{ "captain sign", "seat the winner of a vote that is waiting",
		"captain sign",
		"The operator's, for a server with Captain.Cosign=1: a vote that passed\n"
		"waits there for this line, and runs out unsigned on the vote's own clock\n"
		"(Captain.VoteSecs). Signed, the room is told `<name> is captain (<y>\n"
		"yes, <n> no of <crew>)`.\n"
		"`captain sign: no passed vote is waiting` otherwise." },
	{ "nominate", "put a player up for captain",
		"nominate <id|name>",
		"The crew's verb, on a server with Captain.Enable=1 and Captain.Elect=1.\n"
		"Opens a vote on\n"
		"making a connected player captain; the nominator's own vote is a yes.\n"
		"The room is told `<a> nominates <b> for captain - /vote yes or /vote\n"
		"no, <n> s`. <id|name> is as `players` shows them.\n"
		"One vote at a time. Refused, with the reason: when Captain.Enable or\n"
		"Captain.Elect is off,\n"
		"while a standing captain is aboard, while a vote is open, for the\n"
		"sitting captain, for a name nobody has, and for a nominee the operator\n"
		"vetoed within Captain.VetoCooldown.\n"
		"Putting up someone other than the sitting captain is how a crew\n"
		"replaces one. The operator does not nominate: `captain <id|name>`\n"
		"appoints. On a client the line goes to the host." },
	{ "vote", "yes or no on the open nomination",
		"vote yes\n"
		"vote no",
		"The crew's verb; y and n read too. The voter is told `vote: yes on\n"
		"<name> (<y> yes, <n> no of <crew>)`, and a voter's last word is the one\n"
		"counted. The host's own seat is not crew and has no vote.\n"
		"The vote closes when yes is more than half of the crew connected (the\n"
		"nominee is captain), when no is half or more, when the nominee leaves,\n"
		"when a standing captain joins, or after Captain.VoteSecs (60 unless\n"
		"set). A tie or a timeout fails.\n"
		"With Captain.Cosign=1 a vote that passed waits for the operator's\n"
		"`captain sign`. On a client the line goes to the host." },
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
	{ "standing list", "who is a standing captain",
		"standing\n"
		"standing list",
		"One principal per line, with `  (file)` after one that comes from the\n"
		"standing file and not pd.ini, then `<n> standing captain(s)`." },
	{ "standing reload", "read the standing file again",
		"standing reload",
		"Replies `reloaded <n>`. The game also re-reads the file by itself when\n"
		"it changes; this is the nudge for doing it now." },
	{ "standing add", "make a player or a principal a standing captain",
		"standing add <id|name|principal>",
		"Host only. <id|name> is a connected player as `players` shows them;\n"
		"a principal is spelled pk:... or account:... .\n"
		"`standing: added <principal>`, `standing: <principal> is already listed`,\n"
		"or `standing: refused <principal> (the log says why)`.\n"
		"`standing add: no player <x> (players lists them)` for a name nobody\n"
		"has; a player with no key and no account is told to run `captain key\n"
		"new` and rejoin." },
	{ "standing rm", "take a standing captain off the pd.ini list",
		"standing rm <id|name|principal>",
		"Host only. Takes the same spellings as add.\n"
		"`standing: removed <principal>`, `standing: <principal> is not in the\n"
		"ini list (a file entry goes by the file)`, or `standing: refused\n"
		"<principal> (the log says why)`." },
	{ "start", "start the mission or the match, ready or not",
		"start",
		"Host only. On a Team Missions server it starts the armed mission, and\n"
		"is refused with the reason when the lobby is not ready to go. On a\n"
		"Combat Simulator server it starts the next match (`man match`) without\n"
		"waiting for the ready-up: `starting`, or `can't start: a match is\n"
		"running` or `can't start: nobody is here to play`.\n"
		"On a client the line goes to the host, which decides. Not one of a\n"
		"captain's verbs unless Captain.Allow lists it." },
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
	{ "list rooms", "every room and its centre",
		"list rooms\n"
		"list rooms from <n>",
		"`r <id> <x> <y> <z>` per room, the centre in whole units, from room 1.\n"
		"`more <n>` on the last line means `list rooms from <n>` carries on.\n"
		"Refused outside a stage." },
	{ "list pads", "every pad, its room and position",
		"list pads\n"
		"list pads from <n>",
		"`p <id> <room> <x> <y> <z>` per pad in the stage's pads file.\n"
		"`more <n>` on the last line means `list pads from <n>` carries on.\n"
		"Refused outside a stage." },
	{ "list chrs", "every chr in the stage, its body, head and team",
		"list chrs\n"
		"list chrs from <n>",
		"`c <chrnum> <body> <head> <team>` per chr that has a prop. body and\n"
		"head are HeadsAndBodies indexes. `more <n>` carries on with\n"
		"`list chrs from <n>`; that <n> counts chr slots, not chrnums.\n"
		"Refused outside a stage." },
	{ "list weapons", "every weapon number and its short name",
		"list weapons\n"
		"list weapons from <n>",
		"`w <num> <short name>` per weapon that has a name; the number is the\n"
		"weaponnum squad reports. `more <n>` carries on with `list weapons from\n"
		"<n>`. Refused outside a stage." },
	{ "squad", "the issuer's side: health, shield, guns",
		"squad",
		"First line `squad <frame> me <playernum|-1> side <c|a|->`, then per member\n"
		"`s <playernum|-> <chrnum> <role> <body> <head> <wR> <wL> <aR> <aL> <cR> <cL> <health> <shield>`.\n"
		"role: b operative, c coop, a anti, u an ai buddy. w is a weaponnum (-1\n"
		"empty hand), a the rounds loaded, c the clip, `-` where pd does not track\n"
		"them. health and shield are per mille. An anti sees the antis; anyone\n"
		"else sees the operative, the coops and the buddies. Never paged." },
	{ "teleport", "move a player to an anchor",
		"teleport <anchor>\n"
		"teleport player <n> <anchor>\n"
		"teleport players <anchor>",
		"anchor: pad <n> | chr <n> | room <n> | pos <x> <y> <z>. Numbers take 0x\n"
		"or decimal; a pos must be finite. A chr anchor lands beside the chr; a\n"
		"room is its centre. Alone, moves the issuer's own player.\n"
		"Nobody lands inside anybody: a taken spot means the nearest clear one\n"
		"around it, and none clear means `teleport: no clear spot for player <n>\n"
		"at <anchor>` and that player stays. A spectating player is a camera and\n"
		"goes to the point itself.\n"
		"Replies `teleported player <n> to (<x>, <y>, <z>) room <r>`. Typed on a\n"
		"client the line is sent to the host and answered from there." },
	{ "teleport player", "move one named player to an anchor",
		"teleport player <n> <anchor>",
		"n is the seat, 0 up. The host's own call: from the terminal or the\n"
		"host's chat line only, never a client's line or the intercom's, which\n"
		"get `teleport: moving someone else is the host's own call`.\n"
		"An empty seat: `teleport: no player <n>`. A player named as their own\n"
		"chr anchor: `teleport: player <n> is the anchor, stays`." },
	{ "teleport players", "move every seated player to an anchor",
		"teleport players <anchor>",
		"The host's own call, like teleport player. Seats are moved in order,\n"
		"each seeing where the last one landed, so they fan out around the\n"
		"anchor; empty seats are skipped without a word. One line per player,\n"
		"then `teleport: <moved> of <seated> players moved` if anyone had no\n"
		"clear spot. Those players stay where they were." },
	{ "place", "put a chr at an anchor now, no walking",
		"place <chr> <anchor>",
		"anchor: pad <n> | chr <n> | room <n> | pos <x> <y> <z>.\n"
		"order ... goto walks a chr there; this puts it there. It lands on the\n"
		"anchor, or the nearest clear spot around it, or beside a chr anchor,\n"
		"and keeps facing the way it faced. Its ailist or its orders carry on\n"
		"from the new spot.\n"
		"Replies `placed chr <n> at (<x>, <y>, <z>) room <r>`, or `place: no\n"
		"clear spot for chr <n> at <anchor>` and the chr stays. A player is not\n"
		"placed (teleport player <n> moves one), nor is a dead chr.\n"
		"Root only. On a client: `place: the host runs the chrs`." },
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
	{ "order goto", "add a place to go to a chr's queue",
		"order <chr> goto <anchor>",
		"anchor: pad <n> | chr <n> | room <n> | pos <x> <y> <z>.\n"
		"Replies `order: chr <n> <what was queued>`, or the same line with why\n"
		"it was not. The chr leaves its ailist for the queue." },
	{ "order wait", "make a chr hold when its queue runs out",
		"order <chr> wait",
		"Replies `order: chr <n> <what was queued>, holds when done`. Without\n"
		"it a chr that finishes its queue goes back to its ailist." },
	{ "order release", "hand a chr, or every chr, back to its ailist",
		"order <chr> release\n"
		"order release all",
		"`order: chr <n> back on its ailist`, or `order: chr <n> had no orders`.\n"
		"all: `order: every chr is back on its ailist`." },
	{ "body", "body shapes: the editor's scales and the rules",
		"body\n"
		"body map\n"
		"body latch [chrnum]\n"
		"body set <group> <len> <width> <depth>\n"
		"body joint <mtx> <x> <y> <z>\n"
		"body isolate on|off\n"
		"body measure\n"
		"body reset\n"
		"body release\n"
		"body shape\n"
		"body for <body|any> [as <operative>] set|ratio|height|heightirl|clear|dump ...\n"
		"body height <cm>|free\n"
		"body heightirl <height>|free\n"
		"body bake body|operative|outfit\n"
		"body dump\n"
		"body ruler [auto|value]",
		"latch takes a chr (the issuer's own with no number) and prints its map,\n"
		"one joint per line; `body` alone prints it again.\n"
		"groups: head torso pelvis upperarms forearms hands thighs shins feet. A\n"
		"paired group sets both sides. joint sets one matrix on its raw local axes.\n"
		"Scales run 0.05 to 4. isolate says whether a child takes its parent's\n"
		"stretch. measure reads each joint's matrix back as last drawn: the length\n"
		"of its three axes, then its position. reset puts every scale back to 1;\n"
		"release lets go of the chr.\n"
		"set and joint are the editor's override on the latched chr alone. A rule\n"
		"(body for) is what a body or an operative is given wherever they appear." },
	{ "body shape", "the latched chr's shape as it resolves",
		"body shape",
		"`chr <n> body <n> <name> head <n> <name>`, then\n"
		"`stature <+units> lift <+units> fit <f> stride <f>`: what her shape adds\n"
		"to her standing height, how far her root is raised to keep her feet down,\n"
		"the uniform scale holding her to a height or under the cap, and her step\n"
		"against the stock body's.\n"
		"`rig <n> shaped <n> drawn <n>; row eye <n> crown <n>; model scale <f>`:\n"
		"how tall she stands by her rig as shipped, in her shape, and as drawn\n"
		"after the fit, beside what her body's row says. The two disagree by\n"
		"inches on some bodies. `anim <n> speed <f> animscale <f>` follows, and\n"
		"for a player `eye <n> crown <n>`. `height held at <n>` if a rule holds her.\n"
		"Then `group len width depth long` and a line per group: its scales with\n"
		"her ratios resolved on her own rig, and its length as drawn.\n"
		"Needs a latched chr." },
	{ "body for", "a rule for a body, an operative, or her in a body",
		"body for <body|any> [as <operative>] set <group> <len> <width> <depth>\n"
		"body for <body|any> [as <operative>] ratio <parts>.<axis>:<parts>.<axis> <value>\n"
		"body for <body|any> [as <operative>] ratio clear\n"
		"body for <body|any> [as <operative>] height <cm>|free\n"
		"body for <body|any> [as <operative>] heightirl <height>|free\n"
		"body for <body|any> [as <operative>] clear\n"
		"body for <body|any> [as <operative>] [dump]",
		"<body> is a body's modconfig name; any with `as` is her whatever she\n"
		"wears. <operative> is an operative's name or short name, or a head's name.\n"
		"A chr's shape is the last rule naming only her body, times her rule for\n"
		"that body if she has one, her general rule if not.\n"
		"Each edit replies with the rule as the BodyShape block that would make it.\n"
		"clear takes the console's rules for that pair away and leaves a\n"
		"modconfig's: `<n> console rule(s) cleared`. dump, or nothing, prints the\n"
		"rule in force." },
	{ "body for set", "a group's scales in a rule",
		"body for <body|any> [as <operative>] set <group> <len> <width> <depth>",
		"groups: head torso pelvis upperarms forearms hands thighs shins feet.\n"
		"len is along the bone, width and depth across it. Scales run 0.05 to 4." },
	{ "body for ratio", "how two sets of parts stand to each other",
		"body for <body|any> [as <operative>] ratio <parts>.<axis>:<parts>.<axis> <value>\n"
		"body for <body|any> [as <operative>] ratio clear",
		"The left side is moved until it is <value> of the right:\n"
		"`ratio thighs.len:torso.len 0.9`. <parts> is a group, or several joined\n"
		"with +: `thighs+shins.len:torso.len`. A group's singular reads too, and\n"
		"lowerarm for forearms. <axis> is len, width or depth.\n"
		"len goes with len and compares real lengths off the body's own rig, so 1\n"
		"is as long as. width and depth go with each other and compare scales.\n"
		"The value runs 0.05 to 20. A rule holds 8; one between the same two sides\n"
		"replaces the value it had. They resolve in order, the body's rule's and\n"
		"then hers, after the rule's scales. `ratio clear`: `<n> ratio(s) cleared`." },
	{ "body for height", "hold her crown at a height",
		"body for <body|any> [as <operative>] height <cm>|free\n"
		"body height <cm>|free",
		"Her whole body is scaled, up or down, to stand her crown at <cm> in\n"
		"engine centimetres, so her proportions are kept. What is scaled is the\n"
		"height her rig stands (body shape's `rig` line), not her body's row, so\n"
		"two bodies held at one height are drawn the same height. Heights run 60 to the\n"
		"cap every player's crown is held to; one outside is brought in:\n"
		"`held at <n>` or `held at <n> (asked <m>; heights run 60 to the cap, <c>)`.\n"
		"free lets her stand as tall as her shape makes her: `height free`.\n"
		"Hers wins over her body's. heightirl states it as a real height.\n"
		"Without `for` it is the latched chr's: filed under her head, so it is\n"
		"hers whatever she wears, or under her body if her head has no name. The\n"
		"first reply line says which: `for any as <head>:` or `for <body> (her\n"
		"head has no name):`." },
	{ "body for heightirl", "hold her at a real-life height",
		"body for <body|any> [as <operative>] heightirl <height>|free\n"
		"body heightirl <height>|free",
		"<height> is 5'8\", 5'8, 5ft8, 173, 173cm or 1.73m, from 60 to 300 cm.\n"
		"It is read off the ruler (body ruler) each time it is used, so moving\n"
		"the ruler moves everyone stated this way.\n"
		"`<cm> cm real is <n> on the ruler (<ruler>): held there`, or\n"
		"`... held at the cap, <c>` when a ruler set by hand leaves it over.\n"
		"On auto a new tallest moves the ruler, and a second line says so:\n"
		"`the ruler moved from <f>: everyone stated in real heights moved with it`.\n"
		"free is height free. Without `for` it is the latched chr's, filed as\n"
		"`body height` files it." },
	{ "body bake", "file the editor's override as a rule",
		"body bake body|operative|outfit",
		"Folds the override on the latched chr into the console's rule for her\n"
		"body, for her, or for her in this body, and clears the override; then\n"
		"prints body shape. Works in groups: a joint moved on its own, or one side\n"
		"without the other, does not survive it. Refused with nobody latched, or\n"
		"when her body or head has no name to file it under." },
	{ "body dump", "every rule, as modconfig",
		"body dump",
		"Each rule in force as a BodyShape block, modconfigs' first and then the\n"
		"console's. `no rules` if there are none." },
	{ "body ruler", "engine centimetres per real centimetre",
		"body ruler\n"
		"body ruler auto\n"
		"body ruler <value>",
		"What heightirl reads a real height off; the proportions panel's chart\n"
		"shrink is the same number.\n"
		"auto, which it starts on: the ruler is whatever stands the tallest real\n"
		"height any rule states exactly on the cap, or 1 if nobody is over it. So\n"
		"real heights scale to fit and keep their order.\n"
		"<value> runs 0.2 to 3 and takes it off auto, as dragging chart shrink\n"
		"does; then a height over the cap is held at the cap.\n"
		"`ruler <f>, auto: the tallest stated, <cm> cm real, stands at the cap of\n"
		"<n>`, `ruler <f>, auto: nobody is stated over the cap of <n>`, or\n"
		"`ruler <f>, set by hand: the cap of <n> is <cm> cm real`." },
	{ "view", "first or third person for your own camera",
		"view\n"
		"view third|first",
		"Replies `view wants <x>, is <y>`: what was asked for and what the camera\n"
		"is doing this frame, which can differ for a moment." },
	{ "headfit", "one head on one body: its offset and scale, live",
		"headfit\n"
		"headfit show\n"
		"headfit latch <head> <body>\n"
		"headfit offset <n>\n"
		"headfit scale <x>\n"
		"headfit release\n"
		"headfit seed ge-on-pd|pd-on-ge <x>",
		"<head> and <body> are HeadsAndBodies numbers. latch takes one pair; a\n"
		"second latch puts the first pair back. offset is added to the pair's y\n"
		"offset, in head model units, and every live copy of the head moves:\n"
		"chrs wearing it and a menu model showing it. scale multiplies the pair's\n"
		"neck scale, 0.05 to 4. release drops both and puts the heads back.\n"
		"seed sets a family scale, 0.05 to 4: a GE head on a PD body, or a PD\n"
		"head on a GE body. It is every such pair at once and needs no latch.\n"
		"Nothing is saved: the adjustment and the seeds last until the game quits.\n"
		"Every form ends with the readout `headfit` alone gives:\n"
		"`seed ge-on-pd <f> pd-on-ge <f>`, then `nothing latched`, or\n"
		"`head <n> <name> type <n> on body <n> <name> type <n>: <path>`,\n"
		"`offset <n> = base <n> + rim <n> + collar <n> + jpn <n> + yoffset <n> + debug <n>`,\n"
		"`scale <f> = entry <f> x pair <f> x debug <f>`.\n"
		"<path> is which way the offset was worked out: `vanilla table`,\n"
		"`ge pair`, `entry numbers`, or `ge on maian, vanilla table`.\n"
		"The Head Fit window in the debugger drives the same latch." },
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

/**
 * The page for a line of words. The longest run of them from the front that
 * names a page; or, when that leaves words over, the one page in the same
 * verb's family that ends with everything after the verb (`body ratio` for
 * "body for ratio"). *left is what could not be placed, or NULL.
 */
static const struct netconpage *netConManResolve(const char *words, const char **left)
{
	char buf[96];
	const struct netconpage *page = NULL;
	const struct netconpage *tail = NULL;
	const char *rest;
	s32 tails = 0;
	size_t vlen;

	*left = NULL;
	snprintf(buf, sizeof(buf), "%s", words);

	while (buf[0]) {
		char *sp;

		page = netConManFind(buf);
		if (page) {
			break;
		}
		sp = strrchr(buf, ' ');
		if (!sp) {
			return NULL;
		}
		*sp = '\0';
	}

	if (!page || strlen(buf) == strlen(words)) {
		return page;
	}

	// words were left over: do the ones after the verb end exactly one page?
	rest = strchr(words, ' ');
	vlen = rest ? (size_t)(rest - words) : strlen(words);

	for (u32 i = 0; rest && i < ARRAYCOUNT(s_conPages); i++) {
		const char *name = s_conPages[i].verb;
		const size_t nlen = strlen(name);
		const size_t rlen = strlen(rest);

		if (nlen > rlen && strncasecmp(name, words, vlen) == 0 && name[vlen] == ' '
				&& strcasecmp(name + nlen - rlen, rest) == 0) {
			tail = &s_conPages[i];
			tails++;
		}
	}

	if (tails == 1) {
		return tail;
	}

	*left = words + strlen(buf) + 1;
	return page;
}

// the sub pages one word below `page`, on one line
static void netConManMore(const struct netconpage *page)
{
	char line[320] = "more:";
	const size_t plen = strlen(page->verb);
	size_t off = strlen(line);
	s32 n = 0;

	for (u32 i = 0; i < ARRAYCOUNT(s_conPages); i++) {
		const char *name = s_conPages[i].verb;

		if (strncmp(name, page->verb, plen) == 0 && name[plen] == ' ' && !strchr(name + plen + 1, ' ')
				&& off < sizeof(line) - 1) {
			off += snprintf(line + off, sizeof(line) - off, "%s man %s", n ? " |" : "", name);
			n++;
		}
	}

	if (n) {
		netConPrintf("%s", line);
	}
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
	// a standing captain is a remote player with more: say so where it adds
	if (!c && g_NetCaptainEnable && netConCaptainVerb(verb)) {
		netConPrintf("     and a captain on this host (Captain.Allow)");
	}
}

void netConMan(const char *arg)
{
	char words[96];
	char verb[32];
	const char *left = NULL;
	s32 n = 0;

	// the words, lower case, one space apart
	while (arg && *arg && n < (s32)sizeof(words) - 1) {
		if (*arg == ' ' || *arg == '\t' || (n == 0 && *arg == '/')) {
			if (n > 0 && words[n - 1] != ' ') {
				words[n++] = ' ';
			}
			arg++;
		} else {
			words[n++] = (char)tolower((unsigned char)*arg++);
		}
	}
	while (n > 0 && words[n - 1] == ' ') {
		n--;
	}
	words[n] = '\0';

	if (!*words) {
		for (u32 i = 0; i < ARRAYCOUNT(s_conPages); i++) {
			if (!strchr(s_conPages[i].verb, ' ')) {
				netConPrintf("%-10s %s", s_conPages[i].verb, s_conPages[i].summary);
			}
		}
		netConPrintf("man <verb> for the page; a page lists its sub pages");
		return;
	}

	const struct netconpage *page = netConManResolve(words, &left);
	if (!page) {
		if (netConOrigin()) {
			netConOrigin()->ok = 0;
		}
		netConPrintf("no manual entry for %s (man lists them)", words);
		return;
	}

	if (left) {
		netConPrintf("no page for `%s` under %s; this is %s:", left, page->verb, page->verb);
	}

	netConPrintf("%s - %s", page->verb, page->summary);
	netConManLines("usage: ", page->usage);
	if (page->notes) {
		netConManLines("  ", page->notes);
	}
	netConManMore(page);

	// rights are the verb's, whichever of its pages this is
	snprintf(verb, sizeof(verb), "%s", page->verb);
	if (strchr(verb, ' ')) {
		*strchr(verb, ' ') = '\0';
	}
	netConManWho(verb);
}
