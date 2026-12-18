#ifndef _IN_NET_H
#define _IN_NET_H

#include "types.h"
#include "constants.h"
#include "net/netbuf.h"

#define NET_PROTOCOL_VER 106 // 106: fojo - a client can tell an unsigned server. SVC_AUTH ends with {u8 channel (NETBUILD_CHANNEL_*), u8 hasbundle, bundle[32]}: the server's build as netBuildLocal labels it from manifest.sig. A client refuses an unpublished one (an unknown channel reads as unpublished) unless Net.AllowUnpublished or --allow-unpublished is on, and leaves with "Couldn't join" (c-updater-refuse-unsigned, d-updater-unsigned-optin). Self-reported, so it stops a mistake, not a server that lies. Old peers mis-parse SVC_AUTH, so mixed versions must not join. 105: fojo - a fallen buddy can be brought back up. New SVC_CHR_REVIVE 0x65 {prop, u8 stage, u8 playernum, u8 charges}: the host runs a revive item's use on a buddy's body (fojorevive.c, set by a mod's Revive block), keeps each player's charges, and sends each stage - started, working, done, stopped, too few charges - so the client plays its sound on the body and shows its line; playernum is who used the item (0xff none), and the too-few-charges line shows only on that player's machine. charges is that player's count after the stage (0xff none), which the client's HUD shows as the item's ammo; a regain is sent as its own charges stage with no prop. The buddy standing back up rides the chr state as before. An old client treats the unknown message as a broken stream, so mixed versions must not join. 104: fojo - a captain's list is the server's. New SVC_ARENAS 0x64 {u8 count, count stage slots} goes to each client right after SVC_AUTH: every row of the server's g_MpArenas (vanilla, mod, the Random rows), mod arenas by name as in 103. A server loads only the mod arenas whose files its image ships, so its list can be shorter than a client's; the Captain menu's arena list now shows a row only when the server sent it (netArenaListed), and a setup naming an arena the server lacks is refused as "this server doesn't have that arena loaded". An old client treats the unknown message as a broken stream, so mixed versions must not join. 103: fojo - a mod arena keeps its name online. A mod level that names itself is placed on a free STAGE_EXTRA row by each machine the first time it boots with it ([MpStageSlots] in that machine's pd.ini), so the same level sits on different rows on different machines. Every stagenum on the wire - CLC_ADMIN_SETUP, SVC_STAGE_START, SVC_LOBBY_STATE and SVC_VOTE_OPEN's candidates - is now {u8 num, str name} as the head and body slots are since 95 (netbufWriteStageSlot/ReadStageSlot in netslot.c): the number with an empty name for a row no mod names, 0xFF plus modStageSlotName for one a mod does, read back with modStageSlotForName. A name with no row here reads as NETSTAGE_UNKNOWN (0xFF): a captain's setup naming it is refused, a stage start naming it is dropped with a chat line. Old peers mis-parse all four, so mixed versions must not join. 102: fojo - Perfect Buddies online. A team mission seats them in the seats after the people (MAX_SEATS, 6): SVC_STAGE_START's team block carries a role for every seat (PLAYERROLE_BUDDY included) instead of four, SVC_TEAM_LOBBY grows a u8 numbuddies after the roles, and SVC_CHR_SPAWN ends with an s8 buddy (which g_Vars.aibuddies[] slot the chr is, -1 for none). Each buddy wears an operative from the mods' roster, named by modOperativeHash (0 = rolled at start): SVC_TEAM_LOBBY follows numbuddies with a u32 per buddy, and SVC_STAGE_START follows the roles with a u32 per seat (the host's roll, so every machine dresses the same buddy the same). The host spawns the buddies and the client mirrors them instead of spawning its own. Old peers mis-parse all three, so mixed versions must not join. 101: fojo - the client reads what a guard says. New SVC_CHR_LINE 0x63 {prop, u16 audioid, s16 textid, u8 colour, u8 flags}: the subtitle of a scripted line (aiSpeak, with the voice: NETLINE_VOICE | NETLINE_SPEECH) or of a guard quip (NETLINE_PLAIN; the quip voice still rides SVC_CHR_TALK). The client shows it to its local seat under its own subtitle options and the sound filter, as the host does. Co-op and team missions only. An old client treats the unknown message as a broken stream, so mixed versions must not join. 100: fojo - the mission loadout is the host's. SVC_TEAM_LOBBY (a Team Missions lobby) ends with {u8 n, n x {u8 weaponnum, s8 holderseat}}, and SVC_STAGE_START's team block ends with the same list. 99: 99: fojo - the endscreen's choice goes to the host. New CLC_TEAM_NEXT 0x14 {s8 stageindex}: a player picked Accept, Replay or Decline on a team mission's endscreen; stageindex is the mission that choice wants next (the one after, the same one, the one before). The host moves the lobby's mission there - the one after only when the objectives were completed - and sends everyone back to the lobby at once instead of after its ten seconds. A client that made the choice no longer loads anything by itself. An old host treats the unknown message as a broken stream, so mixed versions must not join. 98: fojo - the crew can skip a cutscene. New CLC_CUTSCENE_SKIP 0x13 {s16 animnum}: a client pressed a button during a team mission cutscene. The host counts one vote per player for the cutscene that is playing (the whole chain of shots) (Net.Team.CutsceneSkip: 0 nobody but a listen host, 1 a majority of the players, the default) and when more than half have asked it presses the button itself, so the scene ends for everyone the way a host's own skip always has. An old host treats the unknown message as a broken stream, so mixed versions must not join. 97: fojo - the lobby learns who is captain, and the arena gets one. SVC_TEAM_LOBBY grows a u8 captain per client (after the ready byte: NETCAPTAIN_*), then a tail after the client list: u8 mode (NETLOBBY_TEAM / NETLOBBY_ARENA), u8 rights (NETRIGHT_* - what Captain.Allow gives a captain on this host), u32 unlocked (bit per solo stage the host's save opens), the three pd mode knobs (u8 each), and in an arena lobby s16 next (playlist index, -1 unknown), u8 numsims, u8 simdiff, u8 nummatches and that many str names. A Combat Simulator dedicated server now waits in the hub for a ready-up and comes back to it after every match (SVC_TEAM_HUB, as a team mission does). Old peers mis-parse the lobby, so mixed versions must not join. 96: fojo - the map gets hands. New CLC_CONSOLE 0x12 {str line}: a client's `order` / `teleport` (console or intercom) goes to the host, which runs it as that client (NETCON_CLIENT, Net.ClientAllow) and answers by chat. An old host treats the unknown message as a broken stream, so mixed versions must not join. 95: fojo - the chore where a pak gets a password. New SVC_CHALLENGE 0x62 {nonce[32], serverid[32]} goes to every fresh peer at connect, and the client's CLC_AUTH (+ CLC_SETTINGS) now waits for it instead of going out on the connect event; CLC_AUTH grows a tail after the uuid: u8 haskey, then pk[32] + sig[64] (ed25519 over nonce || serverid, monocypher 4.0.2 vendored at port/external) when set. The host keeps pk only when the signature verifies against the nonce it issued; a bad signature is logged and treated as no key, never a kick. Same bump, the bug where everyone's wearing someone else's face: every head/body slot on the wire - CLC_SETTINGS, the SVC_STAGE_START per-client and bot blocks, CLC_ADMIN_SETUP bots (netbufWriteHeadSlot/BodySlot in netmsg.c) - is now {u8 num, str name}: the number with an empty name for a vanilla row, 0xFF plus the slot's own name for a mod row, resolved locally with modHeadSlotForName/modBodySlotForName, because mod slots are allocated per boot in roster order and per machine, so a bare number meant a different face on every peer. The team stageindex stays a bare index: it indexes g_SoloStages, vanilla-fixed. Old peers mis-parse all of it, so mixed versions must not join. 94: fojo - a client gets two names. CLC_AUTH grows two strings after the mod list: the sign-in ticket (--ticket, bytes pd never reads, handed to the sidecar in the intercom's `join` event) and the pak uuid (empty until c-pak-uuid). New SVC_DENIED 0x61 {str reason} goes to one client right before a DISCONNECT_VERIFY kick so the player sees why. Under Net.Verify=required the server holds the client in CLSTATE_AUTH until a `verdict` arrives; off is unchanged. Old peers mis-parse CLC_AUTH, so mixed versions must not join. 93: fojo - the mod handshake. CLC_AUTH grows a mod list after the password (u8 count, then {str folder name, str modversion, u32 hash} per mounted mod); the server compares it as a set and answers with SVC_MODLIST 0x60 {u8 verdict, its own list} before SVC_AUTH, or before a DISCONNECT_FILES kick so the client can say which mods differ. Old peers mis-parse CLC_AUTH, so mixed versions must not join. 92: fojo - the bug where the guards forget how to walk. SVC_PROP_MOVE's chr-state block grows an anim tail after the speed: u8 animflags (NETANIM_LOOPING, NETANIM_ENDFRAME, NETANIM_COARSE), then s16 loopframe + u8 loopmerge when looping, then s16 endframe when end-clamped. modelSetAnimation clears looping, and the client never runs the chrTick* code that turns it back on, so every replicated walk/run cycle played once and froze (or hard-wrapped to frame 0) until the host changed anim. Old peers mis-parse the block, so mixed versions must not join. 91: fojo - the hub ready-up and the way back. CLC_TEAM_READY 0x11 {u8 ready}; SVC_TEAM_LOBBY grows a u8 host-ghost flag (after the difficulty) and a u8 ready per client (after the name); SVC_TEAM_HUB 0x5f (empty) sends every client back to the hub after a team mission's endscreen. Old peers mis-parse the lobby, so mixed versions must not join. 90: fojo - each player's Team Operative carousel pick (teamagentindex, s16) rides CLC_SETTINGS and SVC_STAGE_START (the Combat per-client tail after the spectator flag, and the team block's per-client entry), and the team block carries a u8 host-ghost flag after the roles (--dedicated: the host's pawn is hidden, cloaked and invincible on every machine). Team missions pick the character from it per seat (playerChooseBodyAndHead); without it a client's pawn wore its seat's default and the pick stayed in config slot 0 - the host's seat on that client. Old peers mis-parse both, so mixed versions must not join. 89: BOTDIFF_DEMON (7) — the port-only "Demon" simulant difficulty (docs/PORT_DEMON_SIMS.md). No layout change: bot difficulty was already a u8 in SVC_STAGE_START / CLC_ADMIN_SETUP and a 3-bit field on disk. Bumped because the VALUE 7 is new and an old peer receiving it indexes g_BotDifficulties[7] — one past its 7-row table — producing an out-of-bounds read that drives that sim's aim/reaction/dizzy thresholds off garbage. New builds sanitize the field on read (netmsgSanitizeBotDifficulty) but old ones cannot, so mixed versions must not join. 88: three wire-width fixes found in the branch audit. (a) SVC_ELIM_STATE's eliminated set was a u16 bitmask over MAX_MPCHRS (48) slots — simulants wire-key at MAX_PLAYERS+ordinal (16..47), so every sim's eliminated flag truncated away (host said "out", clients never agreed, so lives HUD / elimChrCanRespawn / match-end disagreed permanently) and `1u << i` for i >= 32 was undefined behaviour on both sides; it is now one byte per combatant, appended after the team-pool block. (b) prop->syncid is u32 and g_NetNextSyncId free-runs for a whole stage, but CLC_PICKUP_REQUEST, CLC_DOOR_ACTIVATE and SVC_CARRY_STATE marshalled it as u16 — past 65535 the server resolved a DIFFERENT prop (70000 -> 4464) and ran objTestForPickup / propdoorInteract on it as the requesting client; those three are now u32 (SVC_PROP_RECONCILE keeps its documented, guarded u16 cap). The server-side hit-validation ring srvhits[].syncid was u16 for the same reason and is now u32. (c) netvotecandidate.playlist_index was s8 against a 256-entry playlist, so entry 130 wrapped to -56 and entry 255 to exactly -1 — the RANDOM sentinel — making entries past 127 unvotable; now s16 (0xFFFF sentinel on the wire). Old peers mis-parse all three, so mixed versions must not join. 87: (a) client->host weapon heartbeat — new unconditional s8 curweaponnum on netplayermove (the client's CURRENTLY-equipped weapon, sent every move, change-detected before animnum), reconciled on the host in bmoveProcessRemoteInput so a remote co-op/Combat-Sim player's third-person gun + firing are correct even when the initial/scripted loadout or a UCMD_SELECT edge was never seen (old switch-edge-only sync left the host on a stale/absent weapon -> wrong gun / no gun / no muzzle flash). (b) new u8 g_MpChallengeNumPlayers appended to SVC_STAGE_START (Combat block) and CLC_ADMIN_SETUP — Combat Sim challenge difficulty override (0=auto, 1..4 forced player count) so online co-op challenges can be made harder regardless of the connected player count. Old peers can't parse the extra move field / option byte, so mixed versions must not join. 86: "wire owns the lifetime" for chr-held drops — the server spawn-broadcasts at the objSetDropped chokepoint (corpse drops, scripted disarms, owner reaps) and clients suppress their local corpse-drop twins (chrBeginDeath). Mixed versions would disagree on who owns the floor gun (old server never broadcasts at drop -> new client shows no gun in co-op), so they must not join. 85: SVC_ALARM (0x5d) — co-op host-authoritative alarm mirror (on change + 1s heartbeat at phase 25). Also (no wire change, same bump): chrResolveId now remaps CHR_BOND/CHR_COOP to the transposed local slot on co-op clients (the generalised "option 3" — every player-targeted AI command now hits the same physical player as the host: gives, control grants/revokes, hudmsgs/subtitles, disarms, draw-weapon, fades, autowalk, aiIf* conditionals); mixed versions would run different script targeting, so they must not join. 84: MPOPTION_AUTOLIFTS (options bit 51) — "Auto Lifts" Combat Sim option disables manual lift calling (doorCallLift) and keeps lifts cycling on their own (liftTick clears OBJFLAG_DEACTIVATED/LIFT_TRIGGERDISABLE). Rides g_MpSetup.options (already wire-synced); bumped because both peers must clear the lift deactivation identically or a deactivated lift desyncs (server cycles it, an old client leaves it stuck). 83: SVC_CTC_CAPTURE (0x5c) — Capture-the-Case scoring event. The scoring branch in scenarioPickUpBriefcase returns TICKOP_NONE, so propPickupByPlayer's SVC_PROP_PICKUP broadcast never fired and clients got no capture SFX/HUD (only the score via SVC_SCORE). New one-shot event carries the capturer (wire-keyed) + captured team; clients play SFX_MP_SCOREPOINT + the 3-way "captured" HUD and clear the local capturer's briefcase (so the re-collection's pickup branch + sound/HUD work again). carryApplyWireState also restores the re-spawned ground case's weapon->team on clients (SVC_PROP_SPAWN omits it) so the pickup replay routes correctly + the case highlight colour is right. 82: SVC_SCORE killcounts column fix — the per-victim killcounts sub-array was indexed by the PACKED g_MpAllChrConfigPtrs index, but mpchr->killcounts[] is SLOT-indexed (players 0..MAX_PLAYERS-1, bots MAX_PLAYERS+; func0f18d074/MPCHR/scenarioCalculatePlayerScore). For humans packed==slot so individual scores were fine, but a bot's packed index != its slot, so every human-vs-bot kill was read/written to the wrong column → team scores (which sum killcounts via slot indices) read 0. Now converts the packed victim index to its slot via func0f18d074 on both write and read. Wire byte layout unchanged; bumped because the bot-column interpretation differs across builds. 81: MPOPTION_LASTATTACKERKILL (options bit 50) — "Last Attacker Attribution" Combat Sim option credits env/fall/knockback/suicide-play deaths to chr->lastattacker. Rides g_MpSetup.options (already wire-synced); bumped because the kill-attribution gate semantics differ across builds. 80: per-combatant wire-keying fixed for SIMULANTS — bots are packed below MAX_PLAYERS in g_MpAllChrPtrs, so the old "idx<MAX_PLAYERS?netid:raw" scheme mis-keyed every bot to 0xff and the reader dropped it (sim scores/kills/lives/race-progress never synced). Bots now key by MAX_PLAYERS+ordinal (netMpchrToWireKey). Affects SVC_SCORE, SVC_ELIM_STATE, SVC_RACE_STATE, SVC_CARRY_STATE, SVC_HTM_STATE, SVC_PAC_STATE. Human keying unchanged. 79: SVC_CARRY_STATE now carries the on-ground case syncid per token so CTC dropped/returned cases resolve by syncid (SVC_PROP_SPAWN doesn't carry weapon->team, and the team is set after the spawn broadcast). 78: carry-object scenarios made server-authoritative + synced — new SVC_CARRY_STATE (0x59: HTB/CTC per-token holder, wire-keyed, + CTC home team), SVC_HTM_STATE (0x5a: Hack-that-Mac uplink holder + active downloader + terminal team + progress), SVC_PAC_STATE (0x5b: Pop-a-Cap current victim). Clients no longer create local token/uplink ghosts (lifecycle is server-only); holder/victim state arrives on the wire. Mixed versions must not join.
// 77: Combat Sim respawn / spectator options (More Options) — 3 new high-word MPOPTION bits (46 SPECTATEONDEATH, 47 FORCEDRESPAWN, 48 RESPAWNINVULN) ride g_MpSetup.options, plus a new u8 g_MpSetup.respawndelay (0-10s) appended after racepitytime in SVC_STAGE_START / CLC_ADMIN_SETUP / SVC_LOBBY_STATE. Old peers don't parse the extra byte — mixed versions must not join.
// 76: client Slayer fly-by-wire — UCMD_FLYBYWIRE/_FBW_DETONATE/_FBW_SLOW bits + a conditional netplayermove tail {s16 fbw_pitch, s16 fbw_yaw, s8 fbw_rsticky} (per-tick steering radians ×8192) present only while UCMD_FLYBYWIRE is set; remote pawns now engage VISIONMODE_SLAYERROCKET on the server and steer their authoritative rocket from the wire rates. Old peers can't parse the tail — mixed versions must not join.
// 75: MAX_PLAYERS 8 -> 16 (NET_MAX_CLIENTS 17): chrslots widened u16 -> u32 in CLC_ADMIN_SETUP + SVC_STAGE_START; client ids now reach 16. Default server cap stays 8 (--maxclients 16 opts in). // 74: NET_MAX_CLIENTS = MAX_PLAYERS + 1 (9). A spectator host (dedicated / Host-Online, listen Host-Spectator) no longer burns a combatant slot — it sits on the extra +1 client slot so all MAX_PLAYERS (8) wire slots stay free for remote combatants (was 7 on dedicated). The lobby / SVC_STAGE_START manifests are count-prefixed and id-keyed, so the byte layout is unchanged for <=8 clients — but a 9-client server now emits client id 8, which only a proto-74 peer's netResolveWireClient accepts, so mixed versions must not join. "wire id 0 = host" is preserved.
// 73: SVC_RACE_STATE / SVC_ELIM_STATE per-combatant slices are now WIRE-KEYED (humans by netclient id, bots by mpchr index — the SVC_SCORE convention) instead of raw local slots, which differ per machine (netPlayersAllocate's local slot-0 swap) and made every client read the HOST's race progress / lives as its own. Same byte layout, different keying — mixed versions must not join.
// 72: "Race" scenario (MPSCENARIO_RACE 8, checkpoint racing over the KoH hillpads) — new SVC_RACE_STATE (0x58: per-racer progress + finish order + finish timer), and g_MpSetup.racelaps/racepitytime u8s appended after elimlives in SVC_STAGE_START and CLC_ADMIN_SETUP. See docs/PORT_RACE.md
// 71: Lives went GLOBAL (any scenario; Limits menu; elimlives 0 = off) and the short-lived Elimination scenario (id 8) was retired — same wire fields as 70 but gate semantics differ and id 8 no longer exists, so mixed versions must not join. See docs/PORT_ELIMINATION.md
// 70: "Elimination" scenario (MPSCENARIO_ELIMINATION, lives-based last-standing) — new SVC_ELIM_STATE (0x57: per-combatant lives + team pools + eliminated set), and g_MpSetup.elimlivesmode/elimlives u8s appended after zonecapturetime in SVC_STAGE_START and CLC_ADMIN_SETUP. See docs/PORT_ELIMINATION.md
// 69: "Zones" scenario (MPSCENARIO_ZONES, TS2-style territory control) — new SVC_ZONES_STATE (0x56: zone owners + team scores + score-cycle countdown), and g_MpSetup.zonescoretime/zonecapturetime u8s appended after paintclaimtime in SVC_STAGE_START and CLC_ADMIN_SETUP. See docs/PORT_ZONES.md
// 68: Graffiti "Claim Time" — g_MpSetup.paintclaimtime u8 appended after htmstaticpad in SVC_STAGE_START and CLC_ADMIN_SETUP (seconds in a room before it can be claimed; timer pauses while contested by another team). See docs/PORT_GRAFFITI.md
// 67: Classic Options — MPOPTION_CLASSIC_* high-word bits 34-45 (GE Style broken into per-behaviour options) + MPOPTION_NOCULL/NOOMLIMIT retired. Wire format unchanged (options already ride as u64) but gameplay-gate semantics differ across builds, so mixed versions must not join. See docs/PORT_GOLDENEYE.md
// 66: SVC_PAINT_STATE — "Graffiti" scenario broadcasts per-room team ownership (full owned-room list, on-change + 1s heartbeat); rooms tint to the last team to cross them. See docs/PORT_GRAFFITI.md
// 65: SVC_PROP_MOVE position quantization — when Net.Server.PosQuant is on, the per-chr coord rides as 3x s16 (6B) instead of 3x f32 (flags bit 5; out-of-range positions stay full coord). See docs/netplay-perf-review-2026.md P2
// 64: CLC_DOOR_ACTIVATE — client predicts a door and sends the host the exact door syncid, so high-ping door activation no longer depends on the host re-deriving the door from a lagged position + a momentary UCMD_ACTIVATE. See docs/netplay-perf-review-2026.md
// 63: netplayermove carries renderbehind (u8) — the client's g_NetInterpTicks render offset, so server lag-comp rewinds targets to the EXACT server-tick the shooter was displaying (inmovetick - renderbehind) instead of an RTT/2 + interp_lag symmetric-latency estimate. See docs/netplay-perf-review-2026.md lag-comp item
// 62: SVC_PROP_MOVE chr-state pose bandwidth cut — body yaw, the four aim joints, angleoffset and anim speed now ride as s16 (quantized) instead of f32 (-14 bytes/chr/tick; pos + chr->damage stay full-precision). See docs/netplay-perf-review-2026.md P1
// 61: co-op drop-in — SVC_COOP_CLAIM (seat/release dormant slots mid-mission) + SVC_PROP_RECONCILE also lists chr syncids in co-op (heals the joiner's ghost NPCs)
// 60: co-op SVC_STAGE_START manifest carries a spectator byte — mid-mission JIP joiners ride flagged spectator (sentinel playernum) instead of colliding with the host's slot 0
// 59: CLC_STAGE_READY (client world built) + JIP catch-up snapshot (replayed dynamic prop spawns, door/lift state to mid-match joiners)
// 58: SVC_STAGE_START carries g_MpSlotFnFlags[6] after the weapons block — playlist weapon/function bans + preset fn restrictions now enforced on clients
// 57: SVC_TIMESCALE — slow motion / combat boost: server mirrors the sim-step halving flag (+ boost timer) so clients tick in lockstep
// 56: CLC_BOT_CMD — clients can order own-team simulants (server validates team ownership + applies)
// 55: CLC_PICKUP_REQUEST — co-op clients can collect OBJ/weapon props (host re-validates + grants)
// 54: SVC_PROP_PICKUP carries the host's show-toast decision so co-op clients mirror it
// 53: CLC_OBJECTIVE_DONE — co-op client reports objectives it completed that the host can't witness
// 52: SVC_LOBBY_STATE carries an iscoop flag so clients show the co-op lobby window
// 47: SVC_STAGE_FLAGS — mirror host-authoritative g_StageFlags to co-op clients (scripted objective/gate completion)
// 46: SVC_CHR_TALK — replicate NPC voice lines (quips/conversation) to co-op clients
// 45: SVC_CHR_SPAWN — replicate host runtime chr spawns (reinforcements/clones) to co-op clients
// 44: SVC_OBJECTIVE — host-authoritative co-op objective status mirror
// 43: CLC_STAGE_COMPLETE — co-op client tells the host its local sim finished the mission so the host ends the stage for all
// 42: SVC_STAGE_START carries a co-op mode byte + difficulty (campaign co-op: clients load the solo stage via the co-op path instead of mpStartMatch)

#define NET_QUERY_MAGIC "PDQM\x01"

// MAX_PLAYERS combatant slots PLUS one extra client slot for a non-combatant
// host (dedicated / Host-Online / listen Host-Spectator). g_NetClients[] is
// sized [NET_MAX_CLIENTS + 1] — the trailing index is the client-side temp slot
// used before SVC_AUTH assigns a real id. Wire id 0 is always the host; remote
// combatants take ids in [1, NET_MAX_CLIENTS). A combatant host counts as one
// of MAX_PLAYERS, so a listen server effectively caps at MAX_PLAYERS clients
// (host + MAX_PLAYERS-1 remotes); only a spectator host uses all NET_MAX_CLIENTS
// (host + MAX_PLAYERS remotes). netStartServer applies that cap on g_NetMaxClients.
#define NET_MAX_CLIENTS (MAX_PLAYERS + 1)
#define NET_MAX_NAME MAX_PLAYERNAME
#define NET_ACCOUNT_LEN 128 // fojo: an opaque account principal from a verdict (did:plc:/did:web: fit)
#define NET_TICKET_LEN 1024 // fojo: --ticket bytes on CLC_AUTH
#define NET_MAX_ADDR 256

#define NET_BUFSIZE 1440

#define NET_DEFAULT_PORT 27100

// Snapshot ring buffer: stores the last N received moves per remote player for
// interpolation. Increasing this allows interpolation over a longer history at
// the cost of more memory per client.
#define NET_SNAPSHOT_COUNT    8

// Client-side prediction: how many past local positions to remember so we can
// measure prediction error when the server's authoritative state arrives.
#define NET_CSP_HISTORY_SIZE  64

// Lag compensation: server-side position history depth per remote client.
// 120 ticks ≈ 2 seconds at 60 Hz. Shots rewinding further than this will use
// the oldest available snapshot instead.
#define NET_LAGCOMP_SIZE      120

// Depth of the per-client recent server-detected-hit ring (see netclient.srvhits
// and g_NetHitValidate). A few ticks of history covers the small timing skew
// between when the server replays a remote's shot and when its CLC_HIT lands.
#define NET_SRVHIT_COUNT      12

// Killcam (MPOPTION_KILLCAM): client-side ring of recent world poses replayed
// from the killer's POV on death. 300 ticks = 5 s at 60 Hz (≈3 s preroll + a 2 s
// post-death "story" tail). Records every MP combatant (player + sim) each tick;
// bounded static buffer (~2 MB). Cosmetic, client-side only — no wire change.
// See port/src/net/netkillcam.c.
#define NET_KILLCAM_TICKS     300
// Ticks to keep recording AFTER the local pawn dies before freezing for the
// replay, so the killcam runs a couple of seconds past the kill (the killer's
// reaction / the body dropping). 120 = 2 s. The replay start is delayed by this.
#define NET_KILLCAM_POSTDEATH 120

// Server-side keep-alive cadence (ticks) for KoH-state and lobby-state
// broadcasts. ~1 second at 60 Hz. The KoH and lobby broadcasts use the same
// interval but are phase-offset by half (NET_HEARTBEAT_INTERVAL / 2) so they
// don't both land on the same tick.
#define NET_HEARTBEAT_INTERVAL 60u

// Live-tunable CSP / interp knobs. Were #define constants; converted to
// globals so the in-game /csp* and /stale console commands can adjust them
// at runtime without a rebuild. The CORR / TELEPORT thresholds are stored
// squared so the hot path comparison in netCspReconcile stays a single
// multiply + compare. Externs (rather than the original #defines) so call
// sites read the current values each frame.
//
// NET_CSP_CORR_FRAMES — ticks the CSP smooth correction spreads an error
// over. Smaller = snappier; larger = smoother but slower convergence.
// (g_NetCspCorrFrames itself is the *remaining* countdown — declared further
// down — so the tunable max lives in its own global.)
extern u32 g_NetCspCorrFramesMax;
#define NET_CSP_CORR_FRAMES ((s32)g_NetCspCorrFramesMax)

// NET_CSP_CORR_THRESH_SQ — minimum squared world-unit error before a CSP
// correction kicks in. Below it tiny server/client divergences are ignored
// to avoid continuous micro-corrections.
extern f32 g_NetCspCorrThreshSq;
#define NET_CSP_CORR_THRESH_SQ (g_NetCspCorrThreshSq)

// NET_CSP_TELEPORT_THRESH_SQ — squared distance above which the CSP path
// hard-snaps to the server position rather than smooth-correcting. Default
// 14400 (120 world units) covers max strafe-run + fastmovement + ramp +
// fall combined; anything beyond that is treated as a teleport / network
// glitch (smoothing it would chase a moving target and pinball).
extern f32 g_NetCspTeleportThreshSq;
#define NET_CSP_TELEPORT_THRESH_SQ (g_NetCspTeleportThreshSq)

// How many ticks the newest snapshot can lag behind g_NetTick before
// bwalkUpdateRemote hard-snaps to it instead of lerping between stale
// entries. Default 30 (~500ms) tolerates UpdateFrames=2..3 + jitter.
extern u32 g_NetStaleSnapshotTicks;

// Remote-player extrapolation window (ticks). When the newest snapshot is older
// than the interpolation target, bwalkUpdateRemote dead-reckons from last
// velocity for up to this many ticks instead of freezing. 0 = converge to newest
// (no extrapolation). Tunable via /extrap. See bondwalk.c. Also used by the
// network-chr (sim/co-op-NPC) interpolation below.
extern u32 g_NetExtrapMaxTicks;

// Network-replicated chr POSE interpolation (Combat Sim bots now; campaign NPCs
// under online co-op — same model: server runs the AI, replicates state, client
// interpolates). One snapshot is the chr's full facing pose at a wire instant.
struct netchrpose {
	struct coord pos;
	f32 yrot;            // body yaw (radians)
	f32 angleoffset;     // waist twist (aibot; decouples facing from move dir)
	f32 aimupback;       // upper-body aim joints (gun direction)
	f32 aimsideback;
	f32 aimuplshoulder;
	f32 aimuprshoulder;
	s16 animnum;         // server's leg/body animation at this instant (0 = none)
	s16 framea;          // server's anim frame index at this instant
	f32 speed;           // server's anim playback speed at this instant
	f32 loopframe;       // server's loop-back frame (animflags & NETANIM_LOOPING)
	s16 endframe;        // server's end frame, -1 = none
	u8 animflags;        // NETANIM_*
	u8 loopmerge;        // server's loop-back blend time
	RoomNum rooms[8];    // wire room membership (applied time-aligned with pos in netChrInterpolate)
};

// netChrRecordSnapshot stamps the wire pose with the local receive tick into the
// chr's ring (called from the SVC_PROP_MOVE apply); netChrInterpolate runs every
// frame on the client and reconstructs the WHOLE pose (position + facing + aim)
// for one consistent past instant — the same scheme bwalkUpdateRemote uses for
// remote players, extended to the full facing pose so body/facing/gun agree.
// Bounded extrapolation when packets are late. Both no-op when there are no
// snapshots (or when g_NetChrInterp is 0), so they're safe to call on any chr.
void netChrRecordSnapshot(struct chrdata *chr, const struct netchrpose *pose);
void netChrInterpolate(struct chrdata *chr);

// The anim tail SVC_PROP_MOVE carries after animnum/frame/speed (proto 92).
// modelSetAnimation clears looping and the end frame; on the host the chr's
// own action tick sets them again right after, but a client never runs that
// tick for a replicated chr, so the wire has to carry them.
#define NETANIM_LOOPING  0x01 // loopframe + loopmerge follow
#define NETANIM_ENDFRAME 0x02 // endframe follows
#define NETANIM_COARSE   0x04 // the chr is off the host's own screen, where the host
                              // ticks it a batch at a time (or, standing, not at
                              // all): its frame is no target for the client's
                              // frame correction, which free-runs it instead
// Give the model's CURRENT anim the host's loop / end-frame settings. Call
// only when the model is already playing the anim the tail was sent for.
void netChrApplyAnimTail(struct model *model, u8 animflags, f32 loopframe, u8 loopmerge, s16 endframe);

// Live toggle for the chr pose interpolation (console /chrinterp, default 1).
// 0 reverts to the receive-time per-packet apply (for A/B comparison).
extern s32 g_NetChrInterp;
extern u32 g_NetAnimStatSamples, g_NetAnimStatNudges, g_NetAnimStatSnaps, g_NetAnimStatRestarts;
extern f32 g_NetAnimStatErrSum;
extern s32 g_NetAnimCorrect;
extern s32 g_NetAnimTail;
f32 netChrAnimLastErr(const struct chrdata *chr); // diag: last signed frame error the correction saw
 // /animcorrect toggle (default 1): soft-correct replicated chr anim frames toward the host's
extern s32 g_NetCoopChrLifecycle;
extern s32 g_NetCoopObjWireDriven;

// Campaign co-op body type (F2, docs/PORT_COOP_ONLINE.md). PER-PLAYER choice:
// g_NetCoopBodyMode is THIS machine's local player's selection; it rides
// CLC_SETTINGS to the host (settings.coopbodytype). At SVC_STAGE_START the host
// resolves every player's choice into per-player bits in g_NetCoopBodyBits (bit i
// = player i uses the masculine body) — COOPBODY_RANDOM is rolled host-side so all
// machines agree — and ships the bitmask. Jo's body+head are outfit-driven per
// level (playerChooseBodyAndHead); the "masculine" model is a per-outfit
// counterpart, falling back to the feminine model until that art exists (so this
// is currently a no-op visually). The HEAD is always the player's Combat Sim
// profile head, independent of body type.
#define COOPBODY_FEMININE  0
#define COOPBODY_MASCULINE 1
#define COOPBODY_RANDOM    2
extern s32 g_NetCoopHosting;  // host: this server was started for campaign co-op (advertised as netlobbystate.iscoop)
extern s32 g_NetCoopBodyMode; // COOPBODY_* — local player's choice (synced via CLC_SETTINGS)
extern u8 g_NetCoopBodyBits;  // resolved per-player masculine bitmask (host-assembled, synced)

// Campaign co-op LIVES mutator (F3, docs/PORT_COOP_ONLINE.md). Host setting,
// synced in SVC_STAGE_START. COOP_LIVES_OFF keeps the stock steal-half-a-buddy's-
// health revive; PER_PLAYER / SHARED replace it with a respawn budget — each death
// spends a life (own counter, or a shared pool of count*N), and at zero the player
// stays down. Host-authoritative: the host owns the counters and the all-out
// mission-end. (Per-player HUD readout + full counter sync is F3b.)
#define COOP_LIVES_OFF       0
#define COOP_LIVES_PERPLAYER 1
#define COOP_LIVES_SHARED    2
extern s32 g_NetCoopLivesMode;          // COOP_LIVES_* — host setting, synced
extern s32 g_NetCoopLivesCount;         // lives granted per player (host setting, synced)
extern s32 g_NetCoopLives[MAX_PLAYERS]; // per-player remaining (host-authoritative)
extern s32 g_NetCoopSharedLives;        // shared pool remaining (host-authoritative)

// Combat Sim challenge difficulty override (port-only, session-only, synced via
// SVC_STAGE_START). 0 = auto (scale by the real player count, vanilla). 1..4 =
// force that many "players" for challenge scaling so an online co-op challenge
// can be made harder regardless of how many humans are actually connected —
// feeds both mpCalculateTeamScoreLimit (score target) and challengePerformSanity-
// Checks (simulant count + difficulty table). Host setting; clients receive it.
extern s32 g_MpChallengeNumPlayers;

// Server-side CLC_HIT validation against the server's own lag-comp'd hit
// detection. 0 = off (trust the client, current behaviour); 1 = log-only
// (validate and log would-be rejections via netDiagLogf but still apply the hit
// — use this to measure agreement before enforcing); 2 = enforce (drop a claimed
// hit the server's authoritative trace never detected). Config
// Net.Server.HitValidate / console /hitvalidate. Default 0.
extern s32 g_NetHitValidate;

// Server-side: record that this client's shot was detected hitting prop `syncid`
// by the authoritative lag-comp'd shotCalculateHits pass (called from prop.c).
void netServerRecordDetectedHit(struct netclient *cl, u16 syncid);

// Server-side: did the server recently detect `shooter` hitting `syncid`? Used to
// validate a CLC_HIT claim. Returns 1 if found within the recent tick window.
s32 netServerHitWasDetected(const struct netclient *shooter, u16 syncid);

// Hidden test feature (toggle /hitmarker): brief centred hitmarker on a confirmed
// local hit. g_NetHitmarkerExpireTick is set when the local player's shot
// registers a chr/player hit (see chraction.c). Off by default.
extern s32 g_NetHitmarkerEnabled;
extern u32 g_NetHitmarkerExpireTick;
#define NET_HITMARKER_TICKS 12u // hitmarker visible window (~200ms at 60Hz)

// Kill feed: rolling list of recent eliminations shown top-left. New entries
// land at index 0 and older ones shift down. Tuned so a 4-way deathmatch keeps
// most of the action visible without flooding.
//
// Entries store shooter and victim names separately rather than a pre-formatted
// string so the renderer can colour each name independently (shooter green,
// victim red, separator white). An empty shooter name means "self-kill" — the
// victim died from suicide, environment damage, or unknown.
#define NET_KILLFEED_MAX            5
#define NET_KILLFEED_DURATION_TICKS (60 * 6)  // 6 seconds at 60Hz
#define NET_KILLFEED_NAME           24
// Team-byte sentinels. 0xff = unknown team → render falls back to the
// local-red / remote-green palette by name-match (online). 0xfe = "this is a
// local human player" → always red (offline, where there's no g_NetLocalClient
// to match names against). Real teams are 0..7. 0xfe is never put on the wire
// (offline has no SVC_KILL), so no protocol impact.
#define NET_KILLFEED_TEAM_NONE      0xff
#define NET_KILLFEED_TEAM_LOCAL     0xfe

struct netkillfeedentry {
	u32 expire_tick;
	char shooter[NET_KILLFEED_NAME];
	char victim[NET_KILLFEED_NAME];
	// MPTEAM index for each side, or 0xff for "no team / unknown". Render uses
	// these to colour the names from g_TeamColours[] so the feed visually
	// matches radar / on-chr highlights instead of always going green/red.
	u8 shooter_team;
	u8 victim_team;
};

// One renderable kill-feed line, freshest first. Colours are pre-resolved
// (team colour, or local-red / remote-green fallback) so the HUD render path
// in hudmsg.c stays free of the net-side colour/name-match logic. shooter is
// NULL for a suicide / environment kill ("victim [died]").
struct netkillfeedrenderentry {
	const char *shooter;
	const char *victim;
	u32 shooter_col;
	u32 victim_col;
};

// Lobby state: cached locally by the client when in CLSTATE_LOBBY.
// Populated from SVC_LOBBY_STATE broadcasts sent by the server every ~1s.
// Cleared on disconnect. Display strings are pre-resolved server-side so
// the render path can display them directly.
#define NET_LOBBY_TEAMNAME_LEN   12
#define NET_LOBBY_ARENANAME_LEN  32
#define NET_LOBBY_SCENNAME_LEN   32
#define NET_LOBBY_WPNSETNAME_LEN 32
#define NET_LOBBY_WPNNAME_LEN    24

struct netlobbyclient {
	char name[NET_MAX_NAME];
	u16 ping;
	u8 team;
	// Non-zero when the client is in host-spectator mode (no mpchr, no scoring).
	// Mirrored from netclient.is_spectator in SVC_LOBBY_STATE so the lobby UI
	// on remote clients can mark the host as "(spectator)" before stage start.
	u8 is_spectator;
};

struct netlobbybot {
	char name[NET_MAX_NAME];
	u8 team;
	u8 difficulty;
};

struct netlobbystate {
	u8 valid;
	u8 iscoop; // host is running a campaign co-op lobby (clients show the co-op window, not the Combat Sim one)
	u8 scenario;
	u8 stagenum;
	u64 options; // mirrors g_MpSetup.options (64-bit)
	u8 scorelimit;
	u8 timelimit;
	u16 teamscorelimit;
	u8 num_clients;
	struct netlobbyclient clients[NET_MAX_CLIENTS];
	u8 num_bots;
	struct netlobbybot bots[NET_MAX_BOTS];
	char teamnames[MAX_TEAMS][NET_LOBBY_TEAMNAME_LEN];
	char arena_name[NET_LOBBY_ARENANAME_LEN];
	char scenario_name[NET_LOBBY_SCENNAME_LEN];
	char weaponset_name[NET_LOBBY_WPNSETNAME_LEN];
	char weapon_names[NUM_MPWEAPONSLOTS][NET_LOBBY_WPNNAME_LEN];
};

#define NET_NULL_CLIENT 0xFF
#define NET_NULL_PROP 0

// Sanity ceiling for client-reported hit damage (CLC_HIT). No legitimate weapon
// hit in this engine approaches this; it's a finite-magnitude backstop so a
// hostile client can't push an extreme value into the damage/health math. It is
// NOT a substitute for server-side damage authority (hit detection here is still
// client-reported) — see netmsgClcHitRead and docs/netplay-code-review-2026.md.
#define NET_MAX_HIT_DAMAGE 1000000.0f

// Sentinel playernum for a spectator netclient. Host spectator clients keep a
// netclient entry (so they receive broadcasts and can chat) but do not occupy
// a slot in g_PlayerConfigsArray / g_Vars.players / g_MpAllChrPtrs. Code that
// dereferences cl->playernum against those arrays must guard against this
// value. netPlayersAllocate skips spectator clients when assigning sequential
// playernums; remaining 0..MAX_PLAYERS-1 slots are free for combatants.
#define NET_PLAYERNUM_SPECTATOR 0xFE

#define NETCHAN_DEFAULT 0
#define NETCHAN_CONTROL 1
#define NETCHAN_COUNT 2

#define DISCONNECT_UNKNOWN  0
#define DISCONNECT_SHUTDOWN 1
#define DISCONNECT_VERSION 2
#define DISCONNECT_KICKED 3
#define DISCONNECT_BANNED 4
#define DISCONNECT_TIMEOUT 5
#define DISCONNECT_FULL 6
#define DISCONNECT_LATE 7
#define DISCONNECT_FILES 8
#define DISCONNECT_PASSWORD 9
#define DISCONNECT_VERIFY 10 // fojo: the server would not or could not verify the sign-in; SVC_DENIED carried the reason
#define DISCONNECT_LANONLY 11 // fojo: a LAN-only host refused a peer from outside its network (no layout change: an older client prints Unknown)

#define CLSTATE_DISCONNECTED 0
#define CLSTATE_CONNECTING 1
#define CLSTATE_AUTH 2
#define CLSTATE_LOBBY 3
#define CLSTATE_GAME 4

#define UCMD_FIRE (1 << 0)
#define UCMD_ACTIVATE (1 << 1)
#define UCMD_RELOAD (1 << 2)
#define UCMD_AIMMODE (1 << 3)
#define UCMD_DUCK (1 << 4)
#define UCMD_SQUAT (1 << 5)
#define UCMD_ZOOMIN (1 << 6)
#define UCMD_SELECT (1 << 7)
#define UCMD_SELECT_DUAL (1 << 8)
#define UCMD_EYESSHUT (1 << 9)
#define UCMD_SECONDARY (1 << 10)
// STATE bit, not an input: the owner's chr is currently cloaked (cloaking
// device or RCP-120 cloak). The cloak DECISION (devicesactive / ammo drain /
// cloakpause) runs only on the owning machine; remote machines mirror this bit
// onto the chr's CHRHFLAG_CLOAKED (edge-detected in bmoveProcessRemoteInput so
// the on/off sound plays once per transition). Carried in every move, so a
// dropped packet self-heals on the next one. Old peers ignore the bit — no
// protocol bump.
#define UCMD_CLOAKED (1 << 11)
// Fly-by-wire (Slayer secondary, proto 76). FLYBYWIRE is a LEVEL bit: set every
// move while the owner is flying its rocket — it gates the conditional steering
// tail in netplayermove (fbw_pitch/fbw_yaw/fbw_rsticky) AND tells the server's
// slayer steering branch the client considers itself engaged. FBW_DETONATE is a
// one-shot (Z press; deduped server-side by inmove tick), FBW_SLOW a level
// (slow-button held).
#define UCMD_FLYBYWIRE (1 << 12)
#define UCMD_FBW_DETONATE (1 << 13)
#define UCMD_FBW_SLOW (1 << 14)
#define UCMD_RESPAWN (1 << 27)
#define UCMD_CHAT (1 << 28)
#define UCMD_IMPORTANT_MASK (UCMD_FIRE | UCMD_ACTIVATE | UCMD_RELOAD | UCMD_AIMMODE | UCMD_SELECT | UCMD_SELECT_DUAL | UCMD_FLYBYWIRE | UCMD_FBW_DETONATE)
#define UCMD_FL_FORCEPOS (1 << 29)
#define UCMD_FL_FORCEANGLE (1 << 30)
#define UCMD_FL_FORCEGROUND (1 << 31)
#define UCMD_FL_FORCEMASK (UCMD_FL_FORCEPOS | UCMD_FL_FORCEANGLE | UCMD_FL_FORCEGROUND)

// One saved local-player position per tick, used by CSP reconciliation.
struct csp_snapshot {
	u32 tick;
	struct coord pos;
};

// One saved world-space position per tick per remote client, used by the
// server for lag compensation hit rewinds.
struct lagcomp_snapshot {
	u32 tick;
	struct coord pos;
};

// Killcam: one combatant's full visual pose for a single recorded tick. `pose`
// reuses the chr-state snapshot (body pos/anim/aim/rooms); the camera fields
// (campos/theta/verta) capture a player's first-person eye so the replay can
// render from the killer's exact historical view. valid = this combatant was
// live and recordable this tick.
struct netkillcamentry {
	struct netchrpose pose;
	struct coord campos;
	f32 theta;
	f32 verta;
	// Final camera basis captured verbatim from the player's cam_pos/look/up
	// (haspcam = this combatant was a player with a real first-person camera).
	// Replaying these directly avoids re-deriving the view from angles (no
	// convention mismatch); the killcam camera reads them via netKillcamGetCamera.
	struct coord camlook;
	struct coord camup;
	s32 camroom;
	u8 haspcam;
	// islocalplayer = captured from a NON-remote local player, so campos/camlook/
	// camup are a real, freshly-computed first-person basis. A remote player has a
	// player slot (haspcam=1) but its cam is never computed on the recording host
	// (stale → "floating"); the demo player uses this to fall back to a yaw-only
	// eye-cam for non-local combatants. The killcam ignores this field.
	u8 islocalplayer;
	u8 gunfire;
	u8 valid;
	s16 heldweapon[2]; // weaponnum per hand (-1 = empty); for the demo first-person viewmodel
	s16 clipammo[2];   // loadedammo[0] per hand for a LOCAL player (-1 = unknown: remote/sim);
	                   // demo replays the recorder's own clip + reload on the followed view
};

// One recorded tick: every MP combatant (index = g_MpAllChrPtrs slot).
struct netkillcamframe {
	u32 frame; // lvframe60 when recorded (0 = empty slot)
	struct netkillcamentry ents[MAX_MPCHRS];
};

// Killcam runtime state (client-side, cosmetic). The ring records continuously
// while MPOPTION_KILLCAM is set; on the local pawn's death it replays the window
// ending at the death frame from the killer's POV.
struct netkillcamstate {
	s32 active;          // 1 = replaying
	u32 head;            // newest ring index
	u32 count;           // frames recorded since reset (caps at NET_KILLCAM_TICKS)
	s32 playoffset;      // replay cursor: frames into the window (0..window-1)
	s32 windowlen;       // number of frames to replay (<= NET_KILLCAM_TICKS)
	s32 killerchrindex;  // g_MpAllChrPtrs slot of the killer (-1 = unknown)
	s32 pendingkiller;   // latched killer index from the last kill of the local pawn
	u32 deathframe;      // lvframe60 at death
	struct netkillcamentry saved[MAX_MPCHRS]; // live poses saved across a replay-render bracket
};

struct netplayermove {
	u32 tick; // g_NetTIck value when this struct was written; if 0, this struct is invalid
	u32 ucmd; // player commands (UCMD_)
	f32 leanofs; // analog lean value (-1 .. 1; equal to player->swaytarget / 75.f)
	f32 crouchofs; // analog crouch value (-90 for SQUAT, 0 for STAND; player->crouchofs)
	f32 zoomfov; // manual zoom fov for the current gun; synced only if UCMD_AIMING is set
	f32 movespeed[2]; // move inputs, [0] is forward, [1] is sideways; used mostly for animation
	f32 angles[2]; // view angles, [0] is theta, [1] is verta
	f32 crosspos[2]; // crosshair position in aiming mode; normalized to default aspect ratio
	s8 weaponnum; // switch to this weapon if UCMD_SELECT is set
	s8 curweaponnum; // the weapon the client currently holds in the right hand (proto 87); sent every move so the host reconciles a remote pawn's gun even when a UCMD_SELECT edge / scripted loadout was never seen. Before animnum => change-detected by netClientNeedMove.
	struct coord pos; // player position at g_NetTick == tick
	// Fly-by-wire steering (proto 76): per-60Hz-tick rotation in radians,
	// fixed-point ×8192 (stick + mouse + invert already folded by the client —
	// control-mode agnostic, and radians don't saturate on mouse flicks the way
	// a raw stick value would). On the wire only while UCMD_FLYBYWIRE is set
	// (conditional tail, the zoomfov/UCMD_AIMMODE pattern). Placed BEFORE
	// animnum so netClientNeedMove's memcmp change-detects them.
	s16 fbw_pitch;
	s16 fbw_yaw;
	s8 fbw_rsticky; // raw thrust-boost stick (-128..127)
	s16 animnum; // chr->model->anim->animnum at write time, 0 if unknown
	s16 animframe; // integer frame index of the active animation (chr->model->anim->framea)
	u8 renderbehind; // client's g_NetInterpTicks at write time (server lag-comp render offset, proto 63). Appended after the anim tail so it's outside netClientNeedMove's memcmp (it's ~constant, must not force sends)
};

struct netclient {
	struct _ENetPeer *peer;
	u32 id; // remote client number, server is always 0, even on clients
	u32 state; // CLSTATE_

	struct {
		char name[NET_MAX_NAME];
		u16 options;
		u8 headnum;
		u8 bodynum;
		u8 team;
		u8 coopbodytype; // F2: COOPBODY_* — this player's co-op body-type choice
		s16 teamagentindex; // fojo: the Team Operative carousel pick (proto 90)
		f32 fovy;
		f32 fovzoommult;
	} settings;

	struct mpplayerconfig *config;
	struct player *player;
	u8 playernum;
	// Host spectator flag — when non-zero this client is a non-combatant
	// observer. config/player are NULL on a spectator and playernum equals
	// NET_PLAYERNUM_SPECTATOR. Wired in CLC_SETTINGS (lobby) and re-broadcast
	// in SVC_STAGE_START's per-client manifest so all peers agree.
	u8 is_spectator;
	u8 ready; // fojo: ready in the hub (the host's table; the host's own for itself)
	// Join-in-progress transient flag. Set to 1 when netServerEvConnect
	// accepts a late client (host is already in CLSTATE_GAME) and forces
	// is_spectator=1 so they observe the current round without trying to
	// allocate a player slot mid-match. mpStartMatch (server-side, at the
	// next round's start) walks g_NetClients[] and clears both this flag
	// and is_spectator for any client with this set, so they spawn cleanly
	// into the new round. Not sent over the wire — local server state only.
	u8 jip_pending_unspectate;
	// Server-side one-shot: the JIP catch-up snapshot was sent to this client
	// (in response to its CLC_STAGE_READY). Guards a misbehaving client from
	// requesting repeated snapshots.
	u8 jip_snapshot_sent;

	// Server-side only: set when this client has authenticated as an admin via
	// the CLC_ADMIN `login` command (password matches g_NetAdminPassword).
	// Grants access to admin commands; an admin may additionally "take control"
	// (recorded in g_NetAdminController) to suspend the playlist/vote auto-
	// advance and drive the match manually. Never sent over the wire.
	u8 is_admin;

	// fojo: the client's two names (c-net-two-tiers). uuid is what the client
	// claimed on CLC_AUTH, an identifier and never a credential; account is an
	// opaque principal set ONLY by a verdict from the sidecar (empty on a
	// barebones server, where nothing verifies). uuidowned: the verdict said
	// the uuid is linked to that account. Never sent over the wire.
	char uuid[37];
	char account[NET_ACCOUNT_LEN];
	u8 uuidowned;
	// the captain key (netcaptainkey.c, proto 95): nonce we challenged this
	// client with at connect; pk is filled ONLY by a signature that verified
	// against it, so a set haspk is proof of possession, not a claim
	u8 nonce[32];
	u8 pk[32];
	u8 haspk;
	// Net.Verify=required: parked in CLSTATE_AUTH waiting for `verdict <joinid>`
	u8 verifyheld;
	u32 joinid;
	u32 holdsince; // enet_time_get() ms when the hold began

	struct netplayermove outmove[2]; // last 2 outgoing player inputs, newest one first
	// Ring buffer of incoming player moves. inmove_head is the index of the
	// newest entry; older entries go backwards modulo NET_SNAPSHOT_COUNT.
	struct netplayermove inmove[NET_SNAPSHOT_COUNT];
	u32 inmove_head; // index of newest entry in inmove[]
	u32 inmovetick; // last inmove tick which was applied to the player
	u32 oneshot_fwd_tick; // server: inmove tick whose one-shot ucmd bits (RELOAD/SELECT) were last forwarded into the rebroadcast — forwarding them every frame replayed a stale reload tap forever on observers
	u32 fbw_detonate_tick; // server: inmove tick whose UCMD_FBW_DETONATE was consumed by the slayer steering (one-shot dedupe, the oneshot_fwd_tick pattern)
	u8 renderbehind; // server-side: the firing client's render offset (g_NetInterpTicks) from its last applied inmove; lag-comp rewinds to inmovetick - renderbehind (proto 63)
	u32 outmoveack; // last acked outmove tick
	u32 forcetick; // tick on which the client's position was forced, or 0 if not forcing
	u32 lerpticks; // how many ticks we've been lerping the position
	// Adaptive interpolation: smoothed peak-hold estimate of how many ticks the
	// freshest received snapshot lags our local g_NetTick (≈ the full network
	// path for this client, in ticks). Re-estimated on every snapshot arrival in
	// netUpdateInterpLag. The interpolators subtract it so remote entities render
	// behind the *snapshot stream* rather than behind the local free-running
	// clock — which makes interpolation immune to the stage-start clock offset
	// and to 60Hz drift, and lets it work at any ping. 0 until the first snapshot.
	f32 interp_lag;

	// Server-side only: ring buffer of recent world positions for lag
	// compensation. Written each tick; indexed by lagcomp_head (newest).
	struct lagcomp_snapshot lagcomp[NET_LAGCOMP_SIZE];
	u32 lagcomp_head;

	// Server-side only: recent chr/player prop syncids this client's shots were
	// detected hitting by the server's own lag-comp'd shotCalculateHits pass.
	// Used to validate the client's CLC_HIT claims (see g_NetHitValidate): the
	// client shouldn't be able to claim a hit the server's authoritative,
	// lag-compensated trace never registered. Ring of {syncid, tick}.
	// syncid is u32: a u16 here aliased a shot at prop 70000 onto prop 4464
	// once the stage counter passed 65535, validating hits against the wrong
	// prop.
	struct { u32 syncid; u32 tick; } srvhits[NET_SRVHIT_COUNT];
	u32 srvhits_head;

	struct netbuf out; // outbound messages are written here, except broadcasts
	struct netbuf in; // incoming packets are fed here

	u8 out_data[NET_BUFSIZE]; // buffer for out
};

extern s32 g_NetMode;

extern s32 g_NetJoinLatch;
extern s32 g_NetHostLatch;

// Direct dedicated/headless boot: consumes the host/join latch without the
// agent file-select + main menu (netmenu.c; called from playerTickPauseMenu's
// MENUROOT_FILEMGR case). Returns false while the game pak is still
// preparing (retry next frame), true once the latch was consumed.
s32 netDedicatedBootTick(void);

// fojo: Team Missions over the wire (netteam.c). --team arms a start on the
// host; both ends load the stage through netTeamEnterStage with the roles
// manifest from SVC_STAGE_START (NETSTAGEMODE_TEAM).
extern s32 g_NetTeamStageIndex;
extern s32 g_NetTeamDifficulty;
extern s32 g_NetTeamWait;
extern s32 g_NetTeamArmed;
extern u8 g_NetTeamRoles[MAX_PLAYERS];
extern char g_NetTeamRolesCfg[16]; // pd.ini form of g_NetTeamRoles, "b,c,a,n"
void netTeamRolesFromCfg(void);     // apply g_NetTeamRolesCfg (after config load)
void netTeamRolesToCfg(void);       // write g_NetTeamRoles back
void netTeamInitFromArgs(void);
extern s32 g_NetTeamBuddies;        // Perfect Buddies a start seats after the people (Net.Team.Buddies)
extern u32 g_NetTeamBuddyOps[MAX_SEATS - 1]; // each buddy's operative, modOperativeHash; 0 = rolled at start
// roles and buddyops: MAX_SEATS of each; buddyops[seat] is a buddy seat's
// operative (modOperativeHash), 0 to roll one. buddyops may be NULL.
void netTeamEnterStage(s32 stageindex, s32 difficulty, const u8 *roles, const u32 *buddyops);
void netTeamServerTick(void);
void netTeamDiagTick(void);

// The Team Missions lobby as the window sees it (fojOS, imgui_netplay.cpp).
// The host builds it from g_NetClients + g_NetTeamRoles every frame and
// broadcasts it as SVC_TEAM_LOBBY (once a second, and when it changes) to
// clients sitting in the hub; a client just reads it. seat is the wire
// playernum the client will get at stage start (netPlayersAllocate's order:
// host 0, then remotes in client-table order), -1 when it won't get one.
struct netteamlobbyclient {
	u8 id;
	s8 seat;
	u16 ping;
	char name[NET_MAX_NAME];
	u8 ready; // fojo (proto 91)
	u8 captain; // fojo (proto 97): NETCAPTAIN_* as the host has it right now
};

// which lobby this is (proto 97): a Team Missions hub, or a Combat Simulator
// dedicated server's (a --playlist server: netlobby.c)
#define NETLOBBY_TEAM  0
#define NETLOBBY_ARENA 1

// what a captain may do on this host: Captain.Allow as bits, 0 with
// Captain.Enable off. The GUI draws a control only for a bit that is set;
// the host still judges every line (netConAllowed), this is only what to show.
#define NETRIGHT_STAGE   0x01
#define NETRIGHT_DIFF    0x02
#define NETRIGHT_ROLES   0x04
#define NETRIGHT_OPTIONS 0x08
#define NETRIGHT_KICK    0x10
#define NETRIGHT_START   0x20
#define NETRIGHT_MATCH   0x40
#define NETRIGHT_SIMS    0x80
#define NETRIGHT_ALL     0xff

#define NETLOBBY_MATCHES   16 // playlist rows a lobby carries by name
#define NETLOBBY_MATCHNAME 32 // PLAYLIST_NAME_MAXLEN

#define NETLOBBY_ITEMS 8 // LOADOUT_MAX_ITEMS (game/loadout.h)

struct netteamlobby {
	u8 valid;
	s8 stageindex;
	u8 difficulty;
	u8 roles[MAX_PLAYERS];
	u8 numbuddies; // proto 102: Perfect Buddies the start seats after the people
	u32 buddyops[MAX_SEATS - 1]; // proto 102: each one's operative (modOperativeHash), 0 = rolled
	u8 numclients;
	struct netteamlobbyclient clients[NET_MAX_CLIENTS];
	// proto 97
	u8 mode;       // NETLOBBY_*
	u8 rights;     // NETRIGHT_*
	u32 unlocked;  // bit per g_SoloStages row netTeamStageUnlocked opens on the host
	u8 options[3]; // enemyhealth, enemydamage, enemyaccuracy (the `options` verb's)
	// an arena lobby's: the match the next start runs
	s16 next;      // its playlist row, -1 when it is nobody's row (not picked yet)
	u8 numsims;
	u8 simdiff;    // BOTDIFF_*
	u8 nummatches;
	char matches[NETLOBBY_MATCHES][NETLOBBY_MATCHNAME];
	// proto 100, a Team Missions lobby's: the mission's items and who holds each
	u8 numitems;
	u8 items[NETLOBBY_ITEMS];    // weapon numbers, the host's read of the picked stage
	s8 holders[NETLOBBY_ITEMS];  // a seat, or -1 for whoever is the operative
};

extern struct netteamlobby g_NetTeamLobby;

void netTeamLobbyBuild(void);                  // host: refresh g_NetTeamLobby from live state
void netTeamLobbyTick(void);                   // host: broadcast (from netEndFrame)
s32 netTeamSetStage(s32 stageindex);           // host; 0 if locked / out of range
void netTeamSetDifficulty(s32 difficulty);     // host
void netTeamSetRole(s32 seat, u8 role);        // host; any seat; BOND moves the operative there
s32 netTeamSetRoles(const u8 *roles, char *why, u32 whylen); // host; whole list, one operative, host seat filled
s32 netTeamSetBuddies(s32 count);              // host; clamped to 0..MAX_SEATS-1, returns what it took
void netTeamSetBuddyOp(s32 index, u32 ophash); // host; buddy index from 0, 0 = roll at start
s32 netTeamBuddySeats(s32 seated);             // how many buddies a start gives seated people
void netTeamNormaliseRoles(u8 *roles);         // one operative (first b wins, none = seat 0), host seat filled
s32 netTeamStageUnlocked(s32 stageindex);      // host's save, the Team Missions menu's rule
s32 netTeamCanStart(char *why, u32 whylen);    // host; why = the reason when 0
s32 netTeamStart(void);                        // host: enter the stage now
void netTeamLoadoutSync(void);                 // host, in the hub: read the picked stage's items, drop holders the roles no longer allow
s32 netTeamSetLoadout(s32 weaponnum, s32 seat, char *why, u32 whylen); // host; seat -1 = the operative; 0 = refused
s32 netTeamLoadoutHolder(const struct netteamlobby *lb, s32 index); // either end: the seat that holds a lobby item as the roles stand
void netTeamLoadoutName(s32 weaponnum, char *out, u32 outlen); // the item's name on this machine, one line

// the lobby both modes share (netlobby.c, proto 97)
struct playlistentry;
s32 netArenaIsServer(void);                    // a dedicated server with a playlist: a Combat Simulator lobby
const char *netArenaStageName(s32 stagenum);  // any arena's name, mod arenas included; "?" when there is none
void netArenaServerTick(void);                 // host, every frame: the hub ready-up that starts a match
void netArenaReturnToLobby(void);              // host: a match and its vote are over - everyone back to the hub
void netArenaNoteApplied(const struct playlistentry *resolved, s32 index); // host: this is what g_MpSetup now holds
s32 netArenaSetMatch(s32 index, char *why, u32 whylen); // host: playlist row (-1 a weighted random one); 0 = refused, 2 = kept for the next lobby
s32 netArenaSetSims(s32 count, s32 diff, char *why, u32 whylen); // host: diff -1 keeps it; same returns
s32 netArenaStart(char *why, u32 whylen);      // host: start the match now, ready or not

// one Combat Simulator match's whole setup: the body of CLC_ADMIN_SETUP,
// which an admin in control sends to start a match and a captain with the
// `match` right sends to set up the next one (the offline Game Setup screens)
struct netmatchsetupbot {
	u8 head, body, team, type, diff;
	char name[36];
};
struct netmatchsetup {
	u8 stagenum, scenario, scorelimit, timelimit;
	u16 teamscorelimit;
	u32 chrslots;
	u64 options;
	u8 weapons[NUM_MPWEAPONSLOTS];
	u8 kohstatichill;
	u8 ctcteambase[4];
	u8 htbstaticpad, htmstaticpad;
	u8 paintclaimtime, zonescoretime, zonecapturetime;
	u8 elimlivesmode, elimlives;
	u8 racelaps, racepitytime, respawndelay;
	u8 challengenumplayers;
	u8 botcount, numbots;
	struct netmatchsetupbot bots[NET_MAX_BOTS];
};
void netMatchSetupCommit(const struct netmatchsetup *s); // host (netmsg.c): into g_MpSetup and the sims; starts nothing
s32 netArenaTakeSetup(struct netclient *cl, const struct netmatchsetup *s, char *why, u32 whylen); // host: a captain's setup is the next match; 0 = refused, 1 = applied, 2 = kept for the next lobby
void netMenuOpenMatchSetup(void); // netmenu.c: the Match Setup dialog, for the fojOS lobby's button
s32 netArenaHostSetup(char *why, u32 whylen); // listen host: its own g_MpSetup is the next match; 0 = refused, 1 = applied, 2 = kept for the next lobby
void netArenaReset(void); // host, netStartServer: no match applied, nothing pending
const char *netArenaNextName(void);            // host: the next match's name ("" if none)
void netArenaAdvance(void);                    // host: game over - the next playlist row in order, no vote
s32 netArenaIsCustom(void);                    // host: the next match is a captain's own setup, not a playlist row
void netArenaLobbyFill(struct netteamlobby *lb); // host: the arena half of the lobby
u8 netLobbyRightsMask(void);                   // host: Captain.Allow as NETRIGHT_* bits
u8 netLobbyLocalRights(void);                  // either end: what the person at this machine may change (host: all)
s32 netLobbyLocalCaptain(void);                // either end: NETCAPTAIN_* of the local client, as the lobby has it
s32 netLobbyCmdf(const char *fmt, ...);        // a lobby control's line: run here (host) or sent to the host (client)
void netMenuLobbyTick(void);                   // netmenu.c: a client arriving in the hub gets the lobby dialog, once
bool netMenuLobbyTerminal(struct prop *prop);    // netmenu.c: Jo's PC opens the lobby while connected at the Institute
bool netMenuLobbyLocksDoor(struct prop *playerprop, struct prop *doorprop); // netmenu.c: Jo's office locked from the inside in the lobby
void netLobbyRolesLine(const u8 *roles, char *out, u32 outlen); // "b,c,a,n" for the `roles` verb

// What the host's cutscene mirror has shown this stage (SVC_CUTSCENE). The
// client's own scripts don't start or end cutscenes (chraicommands 0111 /
// 00dd), they WAIT on these so the list's choreography - hides, spawns,
// chr anims - runs in step with the host's scene instead of racing ahead.
s32 netCutsceneStarted(s16 animnum);   // the wire started this anim at some point this stage
s32 netCutsceneEnded(s16 animnum);     // ...and has since ended it (or started another)
void netCutsceneScriptStarted(s16 animnum); // a client script's 0111 got past this anim
s16 netCutsceneScriptAnim(void);       // ...the last such anim, -1 if none this stage
void netCutsceneEndedEarly(s16 animnum, s32 framesleft); // the host ended this scene with frames left: a skip
s32 netCutsceneListWasCut(void);       // the running ailist started a scene the host skipped
void netCutsceneHistoryReset(void);    // stage entry
void netCutsceneHistoryNote(s32 active, s16 animnum);

// Chat as the window sees it: a ring of the lines the console used to show.
#define NET_CHATLOG_LINES 48
#define NET_CHATLOG_LEN   160
void netChatLogPush(const char *line);
s32 netChatLogCount(void);
const char *netChatLogGet(s32 index);          // 0 = oldest kept
void netChatLogClear(void);
void netChatSend(const char *text);            // "<name>: text" to everyone; a '/' line is a console command

// the server console (netconsole.c): --console reads the terminal once a frame;
// the host's chat line feeds the same dispatcher
void netConsoleTick(void);

// --dedicated (fojo): nobody plays at the host, so its seat's pawn is a
// ghost - hidden (no render, no collision), cloaked to NPC sight, invincible
// - on every machine. Host: set from the --dedicated latch; client: from
// SVC_STAGE_START's team block. netGhostTick re-asserts it every frame (the
// intro script unhides the co-op seats when it ends).
extern u8 g_NetHostGhost;

// The hub ready-up (fojo, proto 91). A player readies in the lobby window or
// with the console's ready / unready (/ready in chat, any player). The host
// starts once every seated player is ready - a --dedicated host is not a
// player and never needs to be. --team with an explicit --team-wait keeps the
// old one-shot count start (the harness).
void netTeamSetReady(s32 ready);               // the local player
s32 netTeamLocalReady(void);                   // as the host last said (client) / own flag (host)
void netTeamClientReady(struct netclient *cl, s32 ready); // host: a player's ready changed

// host or join from anywhere (netteam.c): away from the hub the game goes
// there first and the session starts on arrival
s32 netHubReady(char *why, u32 whylen);      // 1 in the hub now, 2 can get there, 0 not yet (why)
s32 netHubThenJoin(const char *addr);         // 0 started or on its way, else netStartClient's error
s32 netHubThenHost(u16 port, s32 maxclients);
s32 netHubPending(void);                      // 0 nothing, 1 a host is waiting on the hub, 2 a join
void netHubPendingTick(void);                 // every frame, online or not

// the endscreen's choice (proto 99, netteam.c)
s32 netTeamEndscreenChoice(s32 stageindex);                  // the menus: 1 = the wire has it, load nothing here
void netTeamEndscreenAsk(struct netclient *cl, s32 want);    // host: this player chose

// the crew skips a cutscene (proto 98, netteam.c)
extern u32 g_NetTeamEarned;                              // Net.Team.Earned: missions crews earned here, a bit per g_SoloStages row; a dedicated server keeps it in pd.ini
extern u32 g_NetTeamSaveFlags;                           // Net.Team.SaveFlags: save flags crews set here, bit n = gamefile flag NET_TEAM_SAVEFLAG_BASE + n; a dedicated server keeps it in pd.ini
#define NET_TEAM_SAVEFLAG_BASE 0x30                         // covers gamefile flags 0x30-0x4f, the stage-to-stage ones among them
void netTeamKeepSaveFlag(s32 flag);                          // a dedicated server: keep this save flag in pd.ini (no-op elsewhere)
void netTeamApplySaveFlags(void);                            // put the kept save flags back into g_GameFile after its defaults load
extern s32 g_NetServerUnlockAll;                         // Net.Server.UnlockAll (default 1): a dedicated server unlocks everything, as the cheats menu's Unlock Everything; --no-unlock-all turns it off
extern s32 g_NetTeamCutsceneSkip;                        // Net.Team.CutsceneSkip: 0 off, 1 majority
void netTeamCutsceneVote(struct netclient *cl, s16 animnum); // host: this player asked to skip
u32 netTeamCutscenePress(u32 buttons);                   // playerTickCutscene: what the buttons mean under net
void netTeamCutsceneTick(void);                          // host, every frame
// Back to the hub after a team mission: the host sends SVC_TEAM_HUB ten
// seconds after the endscreen comes up and both ends leave the stage the way
// the endscreen's decline does.
void netTeamReturnToHub(void);
void netRestoreLocalProfileToSlot0(void);      // net.c: the hub seats the local player in slot 0
void netSnapshotLocalProfile(void);             // net.c: retake the local snapshot from slot 0 (hub only)
void netNoteLocalStats(void);                   // net.c: a match's awards just ran; keep the local pawn's totals with the profile
s32 netLocalSeatAway(void);                     // the local pawn's team seat when it is not slot 0, else -1
const char *netLocalPlayerName(void);           // the local player's own name, whatever slot 0 wears
void netGhostTick(void);
u32 netGhostUnsetMask(struct chrdata *chr, u32 flags); // ailist unset_chr_chrflag: never unhide the ghost
s32 netConsoleExec(const char *line, s32 fromchat);

// fojo console origins (netconsole.c). Who is running a line decides what it
// may run (netConAllowed) and where the replies go (netConPrintf).
#define NETCON_ROOT   0 // the terminal, or the host's own chat line: anything
#define NETCON_CLIENT 1 // a remote player's line: player verbs, Net.ClientAllow, and Captain.Allow for a standing captain
#define NETCON_API    2 // the intercom: what Api.Allow lists
struct netconorigin {
	s32 kind;
	s32 fromchat;                              // the line came from a chat box: the '/' is required
	struct netclient *cl;                      // NETCON_CLIENT: who; replies go to them alone
	void (*reply)(void *ctx, const char *line); // where each reply line goes; NETCON_API always, others if set
	void *ctx;
	s32 ok;                                    // out: 1 ran, 0 refused or unknown
};
s32 netConsoleExecFrom(const char *line, struct netconorigin *from);
// a root line to run from the scheduler, not from where it was typed
s32 netConsoleQueue(const char *line, void (*reply)(void *ctx, const char *line));
void netConsoleRunQueued(void);
s32 netConAllowed(const struct netconorigin *from, const char *verb);
extern char g_NetConApiAllow[128];    // Api.Allow in pd.ini
extern char g_NetConClientAllow[128]; // Net.ClientAllow in pd.ini
extern char g_NetConCaptainAllow[128]; // Captain.Allow in pd.ini: a standing captain's verbs (c-net-captain #526)
// is this verb one a standing captain holds? Captain.Allow less the floor
s32 netConCaptainVerb(const char *verb);
s32 netConClientMay(const struct netclient *cl, const char *verb); // host: may this client set what verb sets (2 = on a captain's rights)
// why this captain may not kick this client now, or NULL when they may: the
// floor under a captain's kick (lobby only, not the host's seat, not a standing captain)
const char *netConCaptainKickRefusal(const struct netclient *by, const struct netclient *target, s32 inhub);
// a reply line to whoever ran the line being run now (netconsole.c)
void netConPrintf(const char *fmt, ...);
// the origin of the line being run now; NULL outside netConsoleExecFrom
struct netconorigin *netConOrigin(void);
// the world verbs (netconworld.c)
void netConState(const char *arg);
void netConList(const char *arg);
void netConSquad(const char *arg);
void netConTeleport(const char *arg);
void netConPlace(const char *arg);
void netConOrder(const char *arg);
// the body verbs (netconbody.c)
void netConBody(const char *arg);
void netConView(const char *arg);
void netConHeadFit(const char *arg);
// the manual (netconman.c): `man [verb]`
void netConMan(const char *arg);
// a client's forwarded console line (CLC_CONSOLE); 0 when not connected
s32 netClientSendConsole(const char *line);

// join verification (netverify.c): the CLSTATE_AUTH hold under Net.Verify=required
extern char g_NetVerifyCfg[16];
extern u32 g_NetVerifyTimeoutSecs;
extern char g_NetJoinTicket[NET_TICKET_LEN];
s32 netVerifyRequired(void);
extern s32 g_NetHostVerify; // fojo: this session's sign-in from the Host tab: -1 Net.Verify decides, 0 anyone, 1 required (fojo-helper checks)
extern s32 g_NetHostVerifyPick; // Net.Host.SignIn: 0 anyone, 1 required
void netVerifyLoadTicket(const char *path); // --ticket at launch
void netVerifyRefreshTicket(void);          // read --ticket's file, else Net.TicketFile, again: before every join
s32 netVerifyHaveTicket(void);              // this machine has a ticket to offer (not: that it is still good)
const char *netVerifySignedInAs(s32 *signedin); // the pass's handle for a menu ("" if none); *signedin = a pass that has not run out
extern char g_NetTicketFile[256];           // Net.TicketFile, default $S/ticket.json
extern char g_NetPassFile[256];             // Net.PassFile, default "": pass.json beside the ticket file
s32 netVerifyJoinToken(char *out, s32 outlen); // CLC_AUTH's ticket field: pass+proof (2), ticket (1) or nothing (0)
s32 netVerifyHold(struct netclient *cl, const char *ticket); // 1 = held, do not admit
s32 netVerifyVerdict(const char *line, char *out, s32 outlen);
void netVerifyTick(void);

// the standing list (netcaptain.c): Captain.Standing (ini) ∪ Captain.StandingFile
// (sidecar-owned), principals `pk:<b64>` / `account:<opaque>`; `uuid:` refused.
extern char g_NetCaptainStanding[1024];
extern char g_NetCaptainStandingFile[256];
s32 netCaptainIsStanding(const struct netclient *cl);              // the predicate the captain system keys on
s32 netCaptainPrincipalFor(const struct netclient *cl, char *out, s32 outlen); // account: > pk: > "" (returns 0)
s32 netCaptainStandingReload(void);                                 // both sources; returns the count
void netCaptainStandingTick(void);                                  // mtime watch on the file, once a second
s32 netCaptainStandingAdd(const char *principal);                   // ini list: 1 added, 0 present, -1 refused
s32 netCaptainStandingRm(const char *principal);                    // ini list: 1 removed, 0 absent, -1 refused
s32 netCaptainStandingEntry(s32 i, char *out, s32 outlen, s32 *fromfile);

// the chair and the vote (netcaptainvote.c, c-net-captain #526): the crew
// elects one captain when no standing captain is connected; the operator
// appoints, vetoes, signs and strikes from the console.
#define NETCAPTAIN_NONE     0
#define NETCAPTAIN_ELECTED  1 // the chair: voted in, or appointed from the console
#define NETCAPTAIN_STANDING 2 // on the standing list
extern s32 g_NetCaptainEnable;         // Captain.Enable: the master switch; 0 = nobody holds a captain's rights
extern s32 g_NetCaptainElect;          // Captain.Elect: the crew may nominate and vote
extern s32 g_NetCaptainCosign;         // Captain.Cosign: a won vote waits for `captain sign`
extern u32 g_NetCaptainVoteSecs;       // Captain.VoteSecs
extern u32 g_NetCaptainVetoCooldown;   // Captain.VetoCooldown
s32 netCaptainRights(const struct netclient *cl); // whose rights this client holds right now
s32 netCaptainSuspended(void);                    // `captain none` was run: standing rights are off
void netCaptainVoteTick(void);                    // once a frame: who left, displacement, the vote's clock
void netCaptainShow(void);                        // bare `captain`
void netCaptainOperator(const char *sub, const char *arg); // root's: <id|name> | none | veto | sign
void netConNominate(const char *arg);
void netConVote(const char *arg);
struct netclient *netConFindClient(const char *arg); // netconsole.c: a remote client by id or name
void netServerAdmit(struct netclient *cl); // netmsg.c: the tail of CLC_AUTH - seat in the lobby, SVC_AUTH, "joined"
extern char g_NetDenyReason[NET_CHATLOG_LEN]; // client: what SVC_DENIED said, shown with the disconnect

// the intercom (netapi.c): local-only UDP command port, off unless
// --api-port / Net.Api.Port. Console grammar in, JSON out; see the file.
extern u32 g_NetApiPort;
void netApiTick(void);
s32 netApiIsOn(void);
s32 netApiEnsureOpen(void);   // on as configured, else at any free port; 1 when on
s32 netApiSubscribed(void);   // a subscriber's lease is live
const char *netApiInfoPath(void); // api.json's full path
void netApiEvent(const char *event, const char *fields); // fields: JSON members without braces, or NULL
s32 netApiJsonEscape(char *out, s32 outlen, s32 at, const char *s); // append s as JSON string contents; new length
s32 netRandomBytes(u8 *out, s32 n); // the OS random source (/dev/urandom, rand_s); 0 if it has none

// the captain key (netcaptainkey.c): one ed25519 keypair per pak, proved on
// join by signing the server's challenge. A pak uuid is never a credential;
// this is.
extern u8 g_NetServerId[32];            // per boot, rides SVC_CHALLENGE; what a signature binds to
extern u8 g_NetChallengeNonce[32];      // client: the last SVC_CHALLENGE
extern u8 g_NetChallengeServerId[32];
extern s32 g_NetHaveChallenge;
void netServerIdEnsure(void);
void netCaptainKeyLoad(void);
s32 netCaptainKeyNew(void);
void netCaptainKeyCli(void);
s32 netCaptainKeySign(const u8 nonce[32], const u8 serverid[32], u8 pk[32], u8 sig[64]);
s32 netCaptainKeyVerify(const u8 nonce[32], const u8 pk[32], const u8 sig[64]);
void netPkBase64(const u8 pk[32], char out[45]);
void netPkShort(const u8 *pk, char out[12]); // first 8 chars of the base64, or "none"

// Dedicated-server mode. 0 = listen server (host plays), 1 = headless dedicated
// (no SDL window, no audio device, server-only tick), 2 = windowed dedicated
// (window open showing a status overlay, no local combatant). Set from the
// --dedicated / --dedicated-windowed CLI flags before videoInit/audioInit, or
// at runtime by the "Dedicated Server" menu handler (mode 2 only). When
// non-zero, g_NetLocalClient->is_spectator is forced to 1 in netStartServer
// and no local player slot is allocated.
extern s32 g_NetDedicatedMode;
extern s32 g_NetDedicatedLatch;
extern char g_NetServerName[64];
extern char g_NetPlaylistPath[260];

// Join password. g_NetServerPassword is the password this host requires (empty
// = open server); it is never sent over the wire — only a "passworded" flag is
// advertised, and the server string-compares the client's CLC_AUTH password
// against it. g_NetJoinPassword is the password the local client will send in
// its next CLC_AUTH (set by the browser / join menu before netStartClient).
#define NET_MAX_PASSWORD 64
extern char g_NetServerPassword[NET_MAX_PASSWORD];
extern char g_NetJoinPassword[NET_MAX_PASSWORD];

// Length-independent password compare. Unlike strcmp it does not early-exit on
// the first mismatching character, so its timing doesn't leak how many leading
// characters of `secret` the candidate matched. `cand` is only read within its
// own length, so a short attacker-supplied candidate is never over-read.
// Returns 1 if equal, 0 otherwise. (ENet itself is unencrypted, so this is
// defence-in-depth for the admin password, not strong transport security.)
s32 netSecureStrEqual(const char *secret, const char *cand);

// Admin remote control. g_NetAdminPassword (Server.AdminPassword / --admin-password;
// empty = admin disabled) gates the CLC_ADMIN `login` command. An authenticated
// admin may "take control" of the server, which suspends the dedicated playlist
// auto-start and the end-of-round vote so the admin can drive the match (end it,
// reconfigure, start) manually. g_NetAdminController holds the client id that
// currently holds control, or NET_NULL_CLIENT when nobody does.
extern char g_NetAdminPassword[NET_MAX_PASSWORD];
extern u32 g_NetAdminController;

// Host Online Game (master-spawned dedicated instance; docs/PORT_HOSTED_SERVER.md).
// g_NetHostOnlineMode is set from grant-accept until netDisconnect: this client
// is the instance's auto-admin "host" and drives the full Combat Sim hosting UI.
// The token is the per-instance admin password granted by the master; the
// one-shot setup-load latch and the push watchdog stamp are shared with
// menutick.c's post-match menu re-entry and the "Begin Match" interception.
extern s32 g_NetHostOnlineMode;
extern char g_NetAutoAdminToken[NET_MAX_PASSWORD];
extern s32 g_NetHostOnlineSetupLoad;
extern u32 g_NetHostOnlinePushTick;

// Send one CLC_ADMIN command line to the server (the console's /admin path).
// No-op unless connected as a client at CLSTATE_AUTH+.
void netClientSendAdminLine(const char *line);

// Re-apply the LOCAL pads to our own slot after mpReset's slot-indexed contpad
// assignment (slot i = pad i), which is wrong for a net local player seated at
// slot N >= 1 (spectator-host servers don't slot-0-swap). Called from mpReset
// per combatant slot; no-op for remote slots / non-net.
void netMpConfigFixLocalPads(s32 slot);

// True when g_Vars.currentplayer should receive mouse input: under netplay
// the single local (non-remote) pawn — which can sit at any slot — otherwise
// local player 0 (splitscreen: only player 1 owns the mouse). Replaces the
// raw currentplayernum == 0 gates at the mouse-input sites.
s32 netPlayerOwnsMouse(void);

// True when g_Vars.currentplayer is the PRIMARY LOCAL viewport: the
// netplay-safe form of the raw `currentplayernum == 0` idiom for sites that
// mean "the one local player" (once-per-frame HUD state advances, local-only
// cutscene gates). Offline/splitscreen: viewport 0 verbatim. Do NOT use for
// splitscreen viewport-layout math — those `== 0` gates key on the viewport
// index and must stay raw.
s32 netPlayerIsPrimaryLocal(void);

// Chaos external-event UDP ingress (docs/PORT_CHAOS.md): when Chaos.EventPort
// is nonzero, a localhost-only datagram socket turns each received text
// datagram into a Lua external event (luaExtEventPush -> pd.ext_poll). The
// Twitch/YouTube integration window: any companion chat bot posts events here.
// Drained lazily from pd.ext_poll, no per-frame cost when unused.
extern s32 g_ChaosEventPort;
void netChaosEventDrain(void);

// Host Online: reload a fresh CITRAINING world and re-enter the Combat Sim
// hosting UI through the post-match latch (menutick.c). Defined in netmenu.c.
void netHostOnlineEnterSetup(void);

// Killcam (MPOPTION_KILLCAM), port/src/net/netkillcam.c. Cosmetic, client-side.
extern struct netkillcamstate g_NetKillcam;
void netKillcamReset(void);                 // clear the ring (stage load)
void netKillcamRecordTick(void);            // capture all combatants this tick
void netKillcamCaptureLiveFrame(struct netkillcamframe *f); // shared capture primitive (killcam ring + demo recorder)
void netKillcamApplyEntry(struct chrdata *chr, const struct netkillcamentry *e); // shared apply primitive (demo player puppets combatants)
void netKillcamNoteKill(struct chrdata *killer, struct chrdata *victim); // latch killer of local pawn (SVC_KILL / mpstats)
struct chrdata *netKillcamFindChrByName(const char *name); // resolve a combatant chr by config name (cross-machine stable)
void netKillcamOnLocalDeath(void);          // dead-edge: begin replay if enabled + a killer is latched
s32 netKillcamActive(void);                 // 1 while replaying
void netKillcamStop(void);                  // end replay (skip / respawn / stage end)
// lvRender hook: when replaying, save live poses, apply the current replay frame,
// and return the killer's g_MpAllChrPtrs slot to render from (-1 = not active).
// Caller renders that combatant's viewport, then calls netKillcamRenderEnd().
s32 netKillcamRenderBegin(void);
void netKillcamRenderEnd(void);
// Camera override for the replay: when active, fills the killer's recorded eye /
// look / up / room for the current replay frame and returns 1 (netSpectateApply
// uses it so the view follows the killer's HISTORICAL aim, not their live one).
s32 netKillcamGetCamera(struct coord *eye, struct coord *look, struct coord *up, s32 *room);

// net frame, ticks at 60 fps, starts at 0 when the server is started
extern u32 g_NetTick;
extern u32 g_NetNextSyncId;
extern u32 g_NetFirstDynamicSyncId;

extern u64 g_NetRngSeeds[2];
extern u32 g_NetRngLatch;

// Dedicated seed used only by mpChooseTrack so that music selection stays in
// sync between host and clients. Seeded at stage start from g_RngSeed; only
// advanced when a new track is picked, so it never drifts due to server-side
// RNG consumers (AI, sims, particle effects) that the clients don't run.
extern u64 g_NetMusicRngSeed;

extern u32 g_NetInterpTicks;
extern s32 g_NetLagCompExact; // 1 = exact rewind (inmovetick - renderbehind, proto 63); 0 = legacy RTT/2 + interp_lag estimate. Live A/B via /lagcomp
extern s32 g_NetRelevancy; // P2: 1 = per-client relevancy-culled sim/NPC chr-state (default); 0 = identical broadcast to all. /relevancy
extern f32 g_NetRelevancyDist; // cull distance for a sim not sharing the client pawn's room (world units). /relevancy dist N
extern s32 g_NetPosQuant; // P2: 1 = quantize SVC_PROP_MOVE positions to s16 (proto 65, ~6B vs 12B, default); 0 = full coord. /posquant
extern f32 g_NetPosQuantScale; // world units per s16 step (default 1.0 = ~1-unit precision, +/-32767 range). /posquant scale N
extern u32 g_NetServerPort;

// How far a host started from the game reaches (fojo, the Host tab). The
// pick is Net.Host.Reach in pd.ini; the live value is set by the Host tab
// for the session it starts and goes back to NETREACH_ANY when the session
// ends, so a --host / --dedicated server is never touched by it.
//   NETREACH_ANY      whatever the config says (Net.UPnP.Enabled), as before
//   NETREACH_LAN      no router port, and peers from outside this machine's
//                     networks are refused: connects (DISCONNECT_LANONLY) and
//                     the browser's query alike
//   NETREACH_INTERNET the router is asked to open the port (UPnP, unless
//                     Net.UPnP.Enabled is 0), anyone with the address joins
#define NETREACH_ANY      0
#define NETREACH_LAN      1
#define NETREACH_INTERNET 2
extern s32 g_NetHostReach;     // this session's; NETREACH_ANY outside a Host-tab session
extern s32 g_NetHostReachPick; // Net.Host.Reach: the Host tab's last pick, LAN or internet
extern s32 g_NetHostArena; // fojo: this session's host plays a Combat Simulator lobby without a playlist (the Host tab's mode); 0 outside one
extern s32 g_NetHostModePick; // Net.Host.Mode: 0 Team Missions, 1 Combat Simulator
// a peer address on a network this machine is on: loopback, the private v4
// ranges, link-local, 100.64/10 (CGNAT, which is what a tailnet hands out),
// and the v6 equivalents (::1, fe80::/10, fc00::/7). Takes an ENetAddress.
struct _ENetAddress;
s32 netAddrIsNearby(const struct _ENetAddress *addr);
// Actual bound listen port of the running server (set in netStartServer). The
// master heartbeat advertises this so the tracker pairs it with the source IP.
extern u16 g_NetServerActualPort;
extern char g_NetLastJoinAddr[NET_MAX_ADDR + 1];
// Client side: why the server let go of us last ("Couldn't join: ..." when it
// refused us before the lobby, "Disconnected: ..." after). Empty after a leave
// of our own, cleared when netStartClient opens the next connection. The
// window shows it; the reason codes are safe for a player to read.
extern char g_NetLastDisconnect[NET_CHATLOG_LEN];
extern s32 g_NetAllowUnpublished;            // Net.AllowUnpublished: join a server whose build is unsigned
s32 netAllowUnpublished(void);               // that, or --allow-unpublished for this run
void netRefuseServerBuild(const char *why);  // netmsg.c's SVC_AUTH: leave once the read is done

extern s32 g_NetDebugDraw;

// Client-side prediction: ring buffer of local-player positions, one per tick.
// Written by the client each frame; read when the server's ack arrives.
extern struct csp_snapshot g_NetCspHistory[NET_CSP_HISTORY_SIZE];
extern u32 g_NetCspHead;
// Pending smooth correction: g_NetCspCorrFrames counts down each tick from
// g_NetCspCorrFramesMax (NET_CSP_CORR_FRAMES); the per-tick step is delta/frames.
extern struct coord g_NetCspCorrDelta;
extern s32 g_NetCspCorrFrames;

extern s32 g_NetMaxClients;
extern s32 g_NetNumClients;
extern struct netclient g_NetClients[NET_MAX_CLIENTS + 1]; // last is an extra temporary client
extern struct netclient *g_NetLocalClient;

extern struct netbuf g_NetMsg;
extern struct netbuf g_NetMsgRel;

extern struct netlobbystate g_NetLobbyState;

// Vote-for-next-map state machine (port-only, dedicated/server side and
// client-side cache). Server opens a ballot at end-of-round (g_MpPaused ==
// MPPAUSEMODE_GAMEOVER on the host), broadcasts candidates, tallies after
// vote_seconds, and advances to the winner. Client mirrors the cache so
// /vote N and a future overlay menu can read the candidates list.
#define NET_VOTE_MAX_CANDIDATES 6

#define NETVOTE_IDLE     0
#define NETVOTE_OPEN     1
#define NETVOTE_RESULTS  2

struct netvotecandidate {
	// s16: PLAYLIST_MAX_ENTRIES is 256, so an s8 wrapped entry 130 to -56 and
	// entry 255 to exactly -1 — the RANDOM sentinel. Entries past 127 could
	// never be voted for; the ballot slot rendered as "Random" and the vote
	// resolved to a freshly-picked entry instead.
	s16 playlist_index;     // -1 (0xFFFF on wire) for the RANDOM slot
	u8  stagenum;
	u8  scenario;
	u8  preset_index;       // 0xFF = default
	u8  bot_count;
	u8  timelimit;
	u8  scorelimit;
	char name[32];
};

struct netvotestate {
	u8  state;              // NETVOTE_*
	u8  num_candidates;
	u8  vote_seconds;
	u8  winning_index;
	u8  winner_was_random;
	u32 deadline_tick;      // server-side tick at which the vote closes
	struct netvotecandidate candidates[NET_VOTE_MAX_CANDIDATES];
	u8  tally[NET_VOTE_MAX_CANDIDATES];
	s8  client_vote[NET_MAX_CLIENTS + 1]; // server-side: each client's choice, -1 = none
};

extern struct netvotestate g_NetVote;

// Server-side: open a vote ballot from the current playlist. Builds the
// candidate list (with optional RANDOM slot), broadcasts SVC_VOTE_OPEN,
// transitions state to NETVOTE_OPEN. No-op if vote already open or playlist
// empty.
void netServerVoteOpen(void);

// Server-side: tally + broadcast SVC_VOTE_RESULTS + apply winning entry +
// mpStartMatch. Called from netEndFrame when g_NetTick >= deadline_tick.
void netServerVoteClose(void);

// Server-side: record a CLC_VOTE from a client into the tally.
void netServerVoteRecord(struct netclient *cl, u8 candidate_index);

// Client-side: send a CLC_VOTE for the local choice. Returns -1 if no vote
// is currently open or the candidate index is out of range. /vote N hook.
s32 netClientVoteCast(s32 candidate_index);

const char *netFormatClientAddr(const struct netclient *cl);

void netInit(void);
s32 netDisconnect(void);
void netStartFrame(void);
void netEndFrame(void);

// Campaign co-op: enter a solo stage in N-player co-op (host trigger + client
// SVC_STAGE_START handler both call this). numplayers = total co-op players N
// (host + remote partners), up to MAX_PLAYERS.
void netCoopEnterStage(s32 stagenum, s32 difficulty, s32 numplayers);
void netCoopResetStageState(void);

// fojo: "is this a co-op style game" for the wire. Kai keyed everything on
// g_Vars.coopplayernum >= 0 (one coop buddy). A Team Mission is co-op for
// the wire's purposes whatever the roles are (an operative + an anti only
// has coopplayernum -1). Drop-in / dormant-slot code stays on kai's gate.
#define NET_COOP_GAME() (g_Vars.coopplayernum >= 0 || g_MissionConfig.isteam)

// chraction.c: stage flags a co-op client's own scripts set (OR-merged over the host mirror)
extern u32 g_NetCoopLocalStageFlags;

// Co-op drop-in: net co-op stages always allocate this many player slots
// regardless of the connected count, so the prop/syncid layout is identical
// on every machine (the deterministic-allocation invariant) and a mid-mission
// joiner can claim a pre-allocated dormant slot. Matches the locked co-op
// plan cap of 4 players (PORT_COOP_PLAN.md); extra connectees stay spectators.
#define NET_COOP_MAX_SLOTS MAX_LOCAL_PLAYERS

// Seat a netclient on co-op player slot `playernum` (drop-in claim): binds
// netclient<->player, wakes the dormant pawn (unhide, clear isdormant/isdead),
// sets the config (local profile restore for the claimant; remote-config
// otherwise) and the F2 body bit. Shared by the server's claim decision and
// the client-side SVC_COOP_CLAIM apply.
void netCoopSeatClient(struct netclient *ncl, s32 playernum, const char *name, u8 bodybit);

// Server: pick a slot for a mid-mission co-op joiner (reserved-by-name first
// — reclaim after a disconnect — else first dormant), seat it, respawn the
// pawn through the checkpoint path and broadcast SVC_COOP_CLAIM. No-op if no
// slot is free (the joiner stays a spectator).
void netServerCoopClaim(struct netclient *cl);

// Mark co-op slot `playernum` dormant again (release): park the pawn dead +
// hidden and unbind any netclient holding it. Used at release-on-disconnect
// (server + SVC_COOP_CLAIM release broadcast on clients).
void netCoopDormantSlot(s32 playernum);

s32 netStartServer(u16 port, s32 maxclients);
s32 netStartClient(const char *addr);

u32 netSend(struct netclient *dstcl, struct netbuf *buf, const s32 reliable, const s32 chan);

// Console command handler — returns 1 if the line was consumed as a netplay
// command (and shouldn't be relayed as chat), 0 otherwise. Lines beginning
// with '/' are commands; everything else is regular chat. Implemented in
// net.c so the command set lives alongside the state it manipulates.
s32 netConsoleCommand(const char *line);

// Simulated outgoing latency in ms. When > 0 every outbound packet (chat
// included) is queued and released after the requested delay. Set via
// '/lag <ms>' in the console.
extern s32 g_NetSimLagMs;

void netChat(struct netclient *dst, const char *text);
void netChatPrintf(struct netclient *dst, const char *fmt, ...);

// Server-side: execute an admin command line received via CLC_ADMIN from cl
// (or from the local host console). All output is sent back to cl via SVC_ADMIN
// using netAdminReply. Authentication and "in control" checks are enforced
// inside. Defined in net.c.
void netServerAdminCommand(struct netclient *cl, const char *line);

// Send one formatted SVC_ADMIN reply line to a single client (admin console
// output). On the local host (cl == g_NetLocalClient) it logs locally instead.
void netAdminReply(struct netclient *cl, const char *fmt, ...);

// Client-side admin "start": serialize the locally-configured g_MpSetup + bot
// configs and push them to the server (CLC_ADMIN_SETUP), which then starts the
// match and broadcasts it to all clients. On a listen host it just starts.
void netAdminPushStart(void);
bool netAdminAutoEndForRestart(void); // auto-end in-progress match on a setup push (one-click restart)

// Client-side: load the Combat Sim setup file + prime the Combat Sim menu so the
// admin can configure the match via the normal built-in menu before pushing it.
// Defined in netmenu.c where the menu handlers live.
void netAdminConfigure(void);

void netServerStageStart(void);
void netServerStageEnd(void);

// JIP catch-up snapshot: replay to ONE freshly-authed mid-match joiner the
// world state its fresh stage load can't reproduce — runtime-spawned
// weapon/obj props (dropped guns, projectiles, mines; syncid >=
// g_NetFirstDynamicSyncId) plus current door modes and lift state. Called
// right after the JIP SVC_STAGE_START is shipped (netmsgClcAuthRead).
// Everything else heals via the existing heartbeats (score, stats,
// prop-reconcile, KoH, timescale) within ~1s. Server-only no-op otherwise.
void netServerSendJipSnapshot(struct netclient *cl);
void netClientStageComplete(void);
void netServerBroadcastObjectives(void);
void netClientSendObjectiveDone(s32 objindex);
// Combat Sim: forward a simulant order from the client's active menu to the
// server (CLC_BOT_CMD). botindex/targetindex are g_MpAllChrPtrs indices (wire-
// stable: players sit at their playernum, bots follow via the deterministic
// allocation invariant). targetindex is only meaningful for AIBOTCMD_ATTACK;
// pass -1 otherwise. The server validates team ownership before applying.
void netClientSendBotCmd(s32 botindex, u32 command, s32 targetindex);
void netClientRequestPickup(struct prop *prop);
void netServerBroadcastChrSpawn(struct prop *prop, f32 angle, u32 spawnflags, s8 buddy);
// the g_Vars.aibuddies[] slot the chr being spawned will fill, -1 for none:
// player.c's buddy spawn sets it around chrSpawnAtCoord so the broadcast says
// so (proto 102)
extern s32 g_NetBuddySpawnIndex;
#define NETBUDDY_DRESSED 0x40 // with the slot: wears its seat's operative, so dress it from the roster
#define NETBUDDY_SLOT    0x3f
void netServerBroadcastChrTalk(struct prop *prop, s32 audioid);
// SVC_CHR_LINE flags (proto 101)
#define NETLINE_VOICE  0x01 // play the audio on the chr (aiSpeak)
#define NETLINE_SPEECH 0x02 // hudmsgCreateAsSubtitle, timed to that voice in a cutscene
#define NETLINE_PLAIN  0x04 // hudmsgCreateWithColour (quips)
void netServerBroadcastChrLine(struct prop *prop, s32 audioid, s32 textid, u8 colour, u8 flags);
void netServerBroadcastChrRevive(struct prop *prop, s32 stage, s32 playernum, s32 charges);
// F3 lives: "N lives remaining" respawn notification. The host calls
// netServerNotifyLives on a respawn (shared -> all players; individual -> just the
// victim); it shows the message to host-local players and sends SVC_COOP_LIVES to
// the relevant client(s), whose netCoopShowLivesMsg renders it for their local player.
void netServerNotifyLives(s32 victimplayernum, s32 count, bool shared);
void netCoopShowLivesMsg(s32 count);
void netServerKick(struct netclient *cl, const u32 reason);
// Like netServerKick, but the disconnect waits for everything already queued
// to that client to be acknowledged (enet_peer_disconnect drops the queue).
// For a kick that carries its reason in a message sent just before it.
void netServerKickAfterSend(struct netclient *cl, const u32 reason);

// Co-op host-authoritative objective status, set by SVC_OBJECTIVE on the client
// and overlaid onto the client's local objectiveCheck() (union). Sized
// MAX_OBJECTIVES in net.c; declared incomplete here so net.h needn't pull in
// constants.h. Indexed by objective index.
extern u32 g_NetCoopObjStatuses[];
extern u8 g_NetCoopClientObjDone[]; // host: objectives a client reported done via CLC_OBJECTIVE_DONE (latched into objectiveCheck)
extern u8 g_NetCoopObjToastShown[]; // co-op: per-objective completion-toast-shown latch (shows the toast once the HUD is up even if it completed during a cutscene)
extern s8 g_NetPickupWireShowMsg;   // client: -1 = normal local gate; 0/1 = host's toast decision for a wire-driven SVC_PROP_PICKUP

struct netclient *netClientForPlayerNum(s32 playernum);

void netClientSyncRng(void);
void netClientSettingsChanged(void);

void netPlayersAllocate(void);
void netSyncIdsAllocate(void);

// Co-op scripted player-target remap ("option 3", see PORT_NET_KNOWN_ISSUES).
// A script-resolved player slot is in the HOST's numbering (its local slots
// are the wire slots); on a client netPlayersAllocate transposed local slots
// 0 <-> svplayernum, so transpose the resolved slot back to hit the same
// physical player the host targets. Identity on the server / N64-less builds
// without a swap. Self-inverse.
s32 netCoopRemapWirePlayernum(s32 playernum);

// Entity interpolation: update a client's interp_lag estimate from a freshly
// received snapshot's tick. Peak-holds the worst recent (g_NetTick - snaptick)
// staleness and decays it slowly, giving a self-sizing jitter buffer. Called
// from both move-read paths (server: netmsgClcMoveRead; client:
// netmsgSvcPlayerMoveRead) after the inmove ring push. No-op when snaptick == 0.
void netUpdateInterpLag(struct netclient *cl, u32 snaptick);

// Client-side prediction: compare server's authoritative position at ack_tick
// to what the client predicted, and schedule a smooth correction if the error
// exceeds NET_CSP_CORR_THRESH_SQ.
void netCspReconcile(u32 ack_tick, const struct coord *server_pos, f32 server_theta);

// Client-side prediction: apply one tick's worth of the pending smooth
// correction. Call once per game tick after physics have run.
void netCspTick(void);

// Lag compensation: snapshot a remote client's current world position.
// Called by the server each tick for every connected client.
void netLagCompSave(struct netclient *cl);

// Lag compensation: rewind all remote client positions to what the shooter saw.
// Must be followed by netLagCompEnd() after hit detection.
void netLagCompBegin(const struct netclient *shooter);

// Lag compensation: restore all positions modified by netLagCompBegin().
void netLagCompEnd(void);

Gfx *netDebugRender(Gfx *gdl);

// Kill feed: append an entry to the on-screen elimination list. The server
// calls this directly on the host (where it also generates the broadcast),
// and the client calls it from SVC_KILL receive. Pass an empty or NULL
// shooter to mark a self-kill (suicide / environmental death).
void netKillFeedAdd(const char *shooter, const char *victim, u8 shooter_team, u8 victim_team);

// Wipe the kill feed. Called on net session teardown and at every match start
// (mpStartMatch) so stale entries don't carry into the next match — important
// offline, where expiry keys off lvframe60 which resets each stage.
void netKillFeedClear(void);

// netprobe.c: --netprobe / Net.Probe, what happens to loose weapons and thrown things
extern s32 g_NetProbe;
void netProbeInit(void);
void netProbeStageReset(void);
void netProbef(const char *ev, const char *fmt, ...);
const char *netProbeProp(const struct prop *prop, char *buf, u32 len);
s32 netProbeFirstN(u32 syncid, s32 rx, s32 n);
void netProbeDrop(struct prop *prop, u32 droptype);
void netProbeDeath(struct chrdata *chr);
void netProbeProjTicked(struct prop *prop);
void netProbeTick(void);

// Kill feed: collect up to `max` live (non-expired) entries into `out`, freshest
// first, with colours resolved. Expires dead entries as a side effect. Returns
// the number written. The actual per-viewport drawing lives in hudmsg.c
// (hudmsgRenderKillFeed) so it can use the HUD coordinate/scaling machinery.
s32 netKillFeedGetRenderEntries(struct netkillfeedrenderentry *out, s32 max);

// Vanity easter egg: render the boxed lower-left "Graslu" banner (pickup-message
// style) when the hidden /graslu command has toggled it on and a level is
// running. Called on the HUD layer from playerRenderHud (just after
// hudmsgsRender) — not as a top-level overlay, so don't also call it from pdmain.
Gfx *netGrasluRender(Gfx *gdl);

// Companion red "Redvox57" vanity banner; same HUD slot/renderer as Graslu.
Gfx *netRedvox57Render(Gfx *gdl);

// Renders the egg banners' FADE-OUT only, for the frames where the player HUD is
// removed (lv.c's `var80075d60 != 2` path). netGrasluRender/netRedvox57Render
// drive the fade-in/hold while the HUD is drawn; this drives the animate-away when
// it is removed, so the banner slides out instead of vanishing. No-op once gone.
Gfx *netCoopEggsRenderHidden(Gfx *gdl);

// Hidden test hitmarker: centred marker shown briefly after a confirmed local
// hit (toggle /hitmarker). No-op unless enabled and within the flash window.
Gfx *netHitmarkerRender(Gfx *gdl);

// Spectate mode. When non-NULL, the local player's first-person camera is
// overridden to ride along with the target chr (player or sim). Cleared by
// /spec off or when the target disappears. Drive it from the /spec console
// command, or set directly from a HUD binding. Render hook lives in
// playerTick (see netSpectateApply).
extern struct chrdata *g_NetSpectateChr;

// Cycle the spectate target. direction: +1 = next, -1 = prev. Selects from
// live players and sims (skips the local player and dead targets). Sets
// g_NetSpectateChr to the chosen chr, or NULL if no valid target.
void netSpectateCycle(s32 direction);

// Clear the spectate override and restore normal first-person view.
void netSpectateStop(void);

// Per-frame hook: when g_NetSpectateChr is set, override the local player's
// camera pose to follow the target. Called from playerTick after physics so
// it has the final-for-this-frame pos to read.
void netSpectateApply(void);

// Manual spectate toggle (client): enter spectate of the first live target if
// not spectating, else return to first-person. For a key bind / console command.
void netSpectateToggle(void);

// Per-frame client hook: auto-spectate on death, return to own view on respawn.
// Call once per frame for the local client (alongside netSpectateApply).
void netSpectateAutoUpdate(void);

// Append one line to the active diagnostic log if /diag has opened one.
// Format is "<tick>,<realtime_s>,<event>,<formatted args>". No-op when the
// log isn't open, so call sites can sprinkle these without guarding.
void netDiagLogf(const char *event, const char *fmt, ...);

// Server-side deferred hit processing: called from netmsgClcHitRead instead
// of chrDamage directly. Queues the hit for processing in netEndFrame, after
// the send buffers have been reset but before the first flush. This ensures
// SVC_CHR_DAMAGE (and SVC_KILL / SVC_SCORE on kill) lands in a fresh buffer
// and is actually broadcast to clients.
void netServerEnqueueHit(struct prop *target, f32 damage, const struct coord *vector,
        const struct gset *gset, s16 hitpart, s16 side, const s16 *arg10,
        s32 playernum, struct prop *shooter_prop);

// Lag-style defer for client-reported destructible-prop hits (CLC_PROP_HIT).
// Same rationale as netServerEnqueueHit: objDamage broadcasts SVC_PROP_DAMAGE,
// so it must run in netEndFrame (after the buffer reset, before flush).
void netServerEnqueuePropHit(struct prop *prop, f32 damage, const struct coord *pos,
        s32 weaponnum, s32 playernum);

// Client -> server: report our local player's gunfire hit on a destructible prop.
// Called from objTakeGunfire; no-op unless we're a connected client in-game.
void netClientReportPropHit(struct prop *prop, f32 damage, const struct coord *pos, s32 weaponnum);

// "Graffiti" scenario (MPSCENARIO_PAINTROOM) shared state. The owner array
// + room count live in g_ScenarioData.paint (scenarios.c); these accessors let
// the net layer (netmsg.c/net.c) read/write ownership and the host signal that
// the painted set changed this frame so netEndFrame broadcasts SVC_PAINT_STATE.
// paintSetRoomOwner applies one room's owner + the LIGHTOP_HIGHLIGHT/reshade so
// both the host tick and the client wire-apply share one code path.
u8 *paintGetRoomOwner(s32 *roomcount_out);
void paintSetRoomOwner(s32 roomnum, u8 owner);

// "Zones" scenario (MPSCENARIO_ZONES) shared state — the same arrangement as
// the Graffiti accessors above. zonesGetData exposes the zone/score state for
// the SVC_ZONES_STATE writer (struct scenariodata_zones is in types.h);
// zonesApplyWireState is the client-side apply (owners via the shared setter
// so rooms re-tint, authoritative team scores, cycle countdown resync);
// g_MpZonesDirty is the host's on-change broadcast signal.
struct scenariodata_zones *zonesGetData(void);
void zonesApplyWireState(const u8 *owners, s32 count, const s32 *teamscores, s32 cycle240);
extern u8 g_MpZonesDirty;
void paintHandleDeath(s32 aplayernum, s32 vplayernum); // kill claims the killer's room (mpstatsRecordDeath hook)
extern u8 g_MpPaintDirty; // host: painted set changed this frame -> broadcast in netEndFrame

// Global Lives system shared state (elimination.inc; scenario-independent,
// active when g_MpSetup.elimlives > 0) — the zones/paint accessor pattern.
// elimGetData feeds the SVC_ELIM_STATE writer; elimApplyWireState is the
// client apply; elimHandleDeath is the mpstatsRecordDeath hook (spends a
// life); elimChrCanRespawn gates the MP player respawn (player.c) and the
// bot corpse-fade respawn (chraction.c).
struct elimdata *elimGetData(void);
// `eliminated` is one byte per combatant, NOT a bitmask: bots wire-key at
// MAX_PLAYERS+ordinal (16..47), so the old u16 mask dropped every simulant
// and shifted past the type width for slots >= 32 (UB).
void elimApplyWireState(const u8 *lives, const u8 *teamlives, const u8 *eliminated);
void elimHandleDeath(s32 aplayernum, s32 vplayernum);
bool elimChrCanRespawn(struct chrdata *chr);
bool elimShouldEndMatch(void); // polled from lv.c's match-end block (NOT elimTick — the reasons counter resets each frame)
extern u8 g_MpElimDirty;

// "Race" scenario (MPSCENARIO_RACE) shared state — the same accessor
// pattern. raceGetData feeds the SVC_RACE_STATE writer; raceApplyWireState
// is the client apply; raceShouldEndMatch is polled from lv.c's match-end
// block (same rule as elimShouldEndMatch above).
struct scenariodata_race *raceGetData(void);
void raceApplyWireState(const u8 *nextcp, const u8 *lapsdone, const u8 *finishpos,
		u8 finishcount, u8 humancount, u8 pitystarted, s32 pity240);
bool raceShouldEndMatch(void);
extern u8 g_MpRaceDirty;

// Carry-object scenarios (Hold-the-Briefcase + Capture-the-Case) shared state.
// The token lifecycle (create/respawn) is server-only; clients learn who holds each
// token via SVC_CARRY_STATE. netmsg.c does the wire-keying; these scenario-side
// functions deal in LOCAL mpchr indices (-1 = on ground / none).
//   carryGetHolders: server fills holdermpchr[i] (-1 ground) + caseteams[i] +
//     groundsyncids[i] (the on-ground case prop's syncid, 0 when held) per token,
//     returns the token count (1 HTB, 4 CTC, 0 otherwise).
//   carryApplyWireState: client applies — resolves token pointers (held -> holder chr
//     prop; ground -> groundprops[i], which netmsg resolves from the wire syncid) + bot
//     holder flags; never raises the dirty flag on a client. holderkinds[i]: 0/1.
// g_MpCarryDirty is the host's on-change broadcast signal.
s32  carryGetHolders(s32 *holdermpchr, u8 *caseteams, u32 *groundsyncids);
void carryApplyWireState(const u8 *holderkinds, const s32 *holdermpchr, const u8 *caseteams,
		struct prop **groundprops, s32 count);
extern u8 g_MpCarryDirty;
// Client apply for SVC_CTC_CAPTURE: replay the capture (score) SFX + 3-way HUD and
// clear the local capturer's briefcase so the next collection routes correctly.
void ctcApplyCaptureEvent(s32 capturermpchr, s32 capturedteam);

// "Hack that Mac" (MPSCENARIO_HACKERCENTRAL) shared state — uplink holder + the
// active downloader's terminal/progress. Holder/downloader are LOCAL mpchr indices
// (-1 = none). g_MpHtmDirty is the host's on-change broadcast signal.
// numpoints is a MAX_MPCHRS array in LOCAL packed-mpchr index space (netmsg wire-keys
// it via netChrArrayToWire) — the HTM scoreboard reads it directly, so it must ride too.
void htmGetState(s32 *holdermpchr, u8 *dlactive, s32 *dldownloadermpchr,
		s32 *dlterminalnum, u16 *dltime240, u8 *terminalteam, u8 *numpoints);
void htmApplyWireState(s32 holdermpchr, u8 dlactive, s32 dldownloadermpchr,
		s32 dlterminalnum, u16 dltime240, u8 terminalteam, const u8 *numpoints);
extern u8 g_MpHtmDirty;

// "Pop a Cap" (MPSCENARIO_POPACAP) shared state — the current hunted victim (LOCAL
// mpchr index, -1 = none) + rotation age. g_MpPacDirty is the host's signal.
// killcounts/survivalcounts are MAX_MPCHRS arrays in LOCAL packed-mpchr index space
// (netmsg wire-keys them via netChrArrayToWire, like the Elim lives array) — the PAC
// scoreboard reads them directly, so they must ride the wire too.
void pacGetState(s32 *victimmpchr, u16 *age240, u8 *killcounts, u8 *survivalcounts);
void pacApplyWireState(s32 victimmpchr, u16 age240, const u8 *killcounts, const u8 *survivalcounts);
extern u8 g_MpPacDirty;

#endif // _IN_NET_H
