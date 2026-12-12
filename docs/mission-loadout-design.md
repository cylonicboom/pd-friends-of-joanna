# Mission Loadout — design notes

Working handle: the feature where everyone packs their own bag.
State at 2026-12-10 23:25 PT. This file supersedes the project doc
`claude/mission-loadout-design.md` (20:45 version), which could not be
updated from the chat and has one wrong claim in it (see "correction").

`intro_weapon_from` is on `fojo` as `00c0aec31` (she applied it 12-10).
One more patch is waiting in `_inbox/` (see "in the inbox"). Nothing has
been run in the game. The tree was read at
`e8d342af6` ("0.3.9.6"), the head of both the public and the local `fojo`.
Not on the board yet.

## what it is

A pre-mission screen for Team Missions where the mission's equipment is
spread across the human teammates.

## her rulings (2026-12-10)

- **Menu**: a top-level entry in Team Missions called "Mission Loadout".
  Its state depends on the selected level and must be managed when the
  level changes.
- **Script-given start gear moves to the intro list**, and the engine
  workaround comes out. The intro list is the single source of what is
  dealable.
- **The difficulty gate is a new intro command**, not a new meaning for
  `intro_weapon`'s third param.
- **The give fan-out loop is removed all at once**, not stage by stage.
- **Setup edits go in stages-fojo.**
- **Scope: items and gadgets only, for now.** Guns are out, and mines,
  grenades and N-bombs count as guns. Proposed test (not yet agreed):
  dealable = `weaponnum >= WEAPON_NIGHTVISION` (0x2d); everything from
  `WEAPON_UNARMED` to `WEAPON_PSYCHOSISGUN` (0x2c) goes to everyone as
  today. That puts the ECM mine (0x35) on the item side and combat boost
  (0x23) on the gun side.
- **Menu rows**: one row per item with a dropdown of player names (her
  sketch). One holder per row, no "everyone" option.
- **A stage with no dealable items greys the menu entry out.**
- **Loadouts are cached for re-used player combinations**, order not
  mattering. A third or fourth person joining makes it a new set.
- **Player identity for the cache is a real per-profile UUIDv7, used alone
  as the key.** Reverses the 2026-10-25 "one UUID per mempak, not per
  profile" ruling.
- **Deleting a profile clears its loadout cache entries.**

## her rulings on the two UUIDs (2026-12-10)

- **Account linking moves to the profile UUID.** First-to-link policy from
  10-25 carries over.
- **Bans record both** the pak UUID and the profile UUID; a join is
  refused on a match of either. Account bans unchanged.
- **The captain key stays as it is.**
- The pak UUID keeps: the page's identity (serial clashes, the hash-out to
  the ini) and one half of a ban.
- **No migration**: every link and ban so far is test-account data.

Not ruled: whether a standing-captain list should ever match on a pak
UUID.

## correction: who a script give reaches

The 20:45 project doc says script gives go to every player. Wrong.
`isChrIdMpHumanHench` (`src/game/chr.c:7496`) is true only for `CHR_COOP`,
`CHR_ANTI`, `CHR_P1P2`, `CHR_P1P2_OPPOSITE`, and only with 2+ players. So in
`aiGiveObjectToChr` (`src/game/chraicommands.c:2492`):

| target | sites | today |
|---|---|---|
| `CHR_BOND` | 23 | the operative only (vanilla branch) |
| `CHR_COOP` | 20 | every co-op player picks up the co-op copy |
| `CHR_P1P2` | 1 (`setuplee.c`, `OBJ_AR34`) | every player |

Vanilla setups carry two props per item, one per target
(`OBJ_DATAUPLINK_BOND` / `_COOP`, `OBJ_ECMMINE_BOND` / `_COOP`, …).
Without a co-op twin: `setuppam.c` `OBJ_BACKUPDISK`, `setupazt.c`
`OBJ_MEDICALSCANNER`, `setupdish.c` `0x3c`. `setuppete.c` gives two
briefcases to each side.

Removing the loop changes 21 sites: each `CHR_COOP` give lands on one co-op
player, so seats 3 and 4 stop getting script gear.

## open conflict (hers to rule)

The loop is engine code and reaches every stages mod. The setup edits
that replace it go in stages-fojo only (same `src/setups/*.c`, built with
`-D FOJO_FANFIC`). On stages-port4p alone, seats 3 and 4 would lose script
gear. Options put to her:

1. The moved gives go in unguarded source, so port4p gets them and
   stages-fojo inherits them. Reverses "stages-fojo" for this slice.
2. Keep stages-fojo; port4p-only play has script gear on two seats, as
   vanilla co-op did.
3. Keep stages-fojo; the loop stays until the fanfic build no longer needs
   it and is removed under a build or mod condition.

Either way the loop removal lands in the same change as the moved gives.

## in the inbox

`_inbox/intro-weapon-from.patch` — one commit, "add intro_weapon_from
intro command", authored as her, no trailers, 8 files +50/-3.

- `intro_weapon_from(weapon, weapon2, mindiff)`, opcode 19
  (`INTROCMD_WEAPONFROM`), four words. Given when `lvGetDifficulty() >=
  mindiff`, the other side of `if_difficulty_lt`. `weapon2` is the left
  hand of a pair or -1. Not given to an anti.
- Wired in: `constants.h`, `intro.h`, `playerreset.c` (new
  `introWeaponIsGiven`, also used by `playerStartNewLife` in `player.c`),
  `mplayer/scenarios.c`, the `setupFindPadObjects` lengths table in
  `setup.c`, `cmd_size` in `port/src/preprocess/filesetup.c`.
- Checked: `git apply --check` passes on the `fojo` worktree; the five
  touched `.c` files pass `gcc -fsyntax-only` with the flags from
  `build/compile_commands.json`, on patched copies outside the tree.
  **Not checked**: clang, a link, the game.
- Goes on `fojo`: the pad_objects intro commands are on no `comp/*`
  branch.
- No setup uses it yet. No gated twin for `ammo`.

`_inbox/mission-loadout.patch` (applied by her as `e17dba551`) — one commit on top of that one, "mission
loadout: one holder per item", authored as her, no trailers, 7 files.

- `src/game/loadout.c` / `game/loadout.h`: `g_Loadout` (stage, difficulty,
  up to 8 items, a holder seat each, -1 = whoever is the operative);
  `loadoutIsDealable` (`weaponnum >= WEAPON_NIGHTVISION`);
  `loadoutRebuild(stagenum, difficulty)` reads the stage's setup into a
  block of its own (not the menu model memory `setupLoadBriefing` uses),
  walks the intro list and frees it; `loadoutPlayerGets(weaponnum,
  playernum)` is the test at reset.
- `playerreset.c` and `player.c` (`playerStartNewLife`): an intro weapon is
  also gated on `loadoutPlayerGets`. Outside a Team Mission, and for guns,
  nothing changes.
- `setup.c`: the intro lengths table is hoisted to file scope behind
  `setupIntroCmdLength`.
- `mainmenu.c`: "Mission Loadout" in the Team Missions hub after Player
  Roles; a dialog of 8 dropdown rows (unused ones hidden) labelled with the
  weapon's own name, options = seats whose role is Operative or
  Co-Operative. The entry is disabled when the mission has no items.
- **Local play only.** In a net game (`g_NetMode != NETMODE_NONE`) every
  item is the operative's and the entry is disabled: the picks are not on
  the wire. No cache of picks, no profile UUID.
- Behaviour change with no menu touched: in a Team Mission the co-op
  players no longer start with the stage's intro gadgets (CamSpy, the
  scanners, night vision, …); the operative holds them.
- Assumes a hub seat number is the player number in the mission. Not
  verified.
- Checked: `git apply --check` on `fojo` at `00c0aec31`; the five `.c`
  files pass `gcc -fsyntax-only` with her build's flags. **Not checked**:
  clang, a link, the game, the menu on screen.

`_inbox/loadout-bugs.patch` — one commit on top of `e17dba551` (the
mission-loadout commit as she applied it), "loadout deals the tracer bug
and comms rider". Her ruling 12-10: Chicago's tracker and Area 51
Infiltration's are in scope.

- `setuppete.c`, under `FOJO_FANFIC`: `intro_weapon_from(WEAPON_TRACERBUG,
  -1, DIFF_PA)` + `ammo_from(AMMOTYPE_BUG, 1, DIFF_PA)` in the intro; the
  gives of `OBJ_BRIEFCASE3` (bond's bug) and `OBJ_BRIEFCASE5` (co-op's) in
  `func1400_give_briefcases` are skipped.
- `setuplue.c`, under `FOJO_FANFIC`: the same for `WEAPON_COMMSRIDER` at
  `DIFF_SA`; the gives of `OBJ_BUG1_BOND` / `OBJ_BUG1_COOP` are skipped.
  `OBJ_BUG2_*` (the explosive) is a stdobject, not a weapon number, and
  stays a script give.
- `ammo_from(ammotype, value, mindiff)`, opcode 20 (`INTROCMD_AMMOFROM`).
- `loadoutPlayerGetsAmmo`: ammo no gun uses goes to the item's holder
  alone. Needed because both stages' scripts tell who has the bug by
  `AMMOTYPE_BUG` (`tracerbug_logic`, `check_bug_wasted`); the two bugs
  share that ammo type, so the stage's own item decides.
- An `intro_weapon_from` is never the weapon in hand at the start
  (Chicago has no other intro weapon).
- **One bug per mission now, where co-op had two.** Both stages forgive
  the first wasted bug (`ONE_BUG_REMAINING` / `ONE_BUG_WASTED`) because
  each side had its own. With one bug and two watching lists, a miss sets
  both flags and fails the objective. Read from the scripts, not run.
  Hers to rule: 1 bug, or 2 on the holder (not traced).
- Checked: applies to `e17dba551`; seven `.c` files and both setups (with
  and without `-DFOJO_FANFIC`) pass `gcc -fsyntax-only` with her build's
  flags. **Not checked**: clang, mksetups, the game.

`_inbox/loadout-explosive.patch` — one commit on top of the bugs commit,
"loadout deals infiltration's explosive". Her ruling 12-10: include it.

- `setuplue.c`, under `FOJO_FANFIC`: `intro_weapon(WEAPON_EXPLOSIVES, -1)`
  (all difficulties, as the script had it); `OBJ_BUG2_BOND` and
  `OBJ_BUG2_COOP` are disabled instead of given. They are stdobjects named
  as the explosive by `rename_object`, parked on `PAD_LUE_035B`; the bond
  copy is collectable, so it is put away and not left there.
- Why a bare weapon works: `func1011_bunker_explosives` tests
  `if_chr_weapon_equipped(CHR_P1P2, WEAPON_EXPLOSIVES)` and calls
  `remove_weapon_from_inventory(WEAPON_EXPLOSIVES)`, both by weapon
  number; `invitem_explosives` is a real weapon entry; the inventory name
  comes from `invGetTextOverrideForWeapon` (`inv.c:998`). Read, not run.
- Not known: which player `remove_weapon_from_inventory` acts on
  (`invRemoveItemByNum` on the current player). If it is not the one who
  placed it, the holder keeps the brick in the inventory after placing.
- Checked: applies to her HEAD; `setuplue.c` passes `gcc -fsyntax-only`
  with and without `-DFOJO_FANFIC`. **Not checked**: mksetups, the game.

## what else the tree says (read, not run)

- **Intro weapons go to every non-anti player** (`playerreset.c:236`,
  `cmd->param3 == 0 && currentplayer != g_Vars.anti`); same for ammo.
- **A script give hands over a prop; an intro weapon does not.**
  `OBJ_BACKUPDISK` is a `weapon(...)` in the props list
  (`setuppam.c:557`) with a `rename_object`. Its give is gated
  (`if_difficulty_lt(DIFF_PA, …)`, `:4301`), so it becomes
  `intro_weapon_from(WEAPON_BACKUPDISK, -1, DIFF_PA)`. Its check is by
  weapon number (`:4327`). Its custom name should survive: names are
  looked up by weapon number (`inv.c:998`, `invGetTextOverrideForWeapon`).
- A give whose object a collect or holograph objective names cannot become
  a bare intro weapon without that objective changing. Not inventoried.
- **Reading gear before accept has a precedent**: `setupLoadBriefing`
  (`setup.c:1224`, from `mainmenu.c:1016`) loads the selected stage's setup
  while the hub is up.
- **Pak file ids**: a re-save keeps the id (`pak.c:1105`); new ids are
  `++maxfileid` recomputed from the files present (`pak.c:3782`), so an id
  is re-used after the newest file is deleted.
- **`[MpPlayer.<deviceserial>-<fileid>]` blocks exist** (`config.c:649`,
  `seatprofile.c:73`); `configForgetKey` exists (`config.c:227`). Profile
  delete (`filemgr.c:1126`, `:1454`) was not seen forgetting a block.
- **The pak UUID is a wire slot, not a value**: `CLC_AUTH` writes it empty
  (`netmsg.c:569`), no minting code under `port/src`. No ban list under
  `port/src/net`, only the disconnect string (`net.c:1023`). Proto is 97.
- stages-fojo has no `FOJO_FANFIC` block in `setuppam.c` or `setupame.c`
  yet.

## proposed shape (not ruled)

- Item list derived from the selected stage's intro list, never stored.
- Cache key: stage by name + sorted set of human players' profile UUIDs.
  Value: item name -> profile UUID. Buddies not in the key. A cached deal
  is validated against the current item list and dropped if it no longer
  matches.
- Deal applied at player reset from a table kept with the mission config,
  keyed by slot (role arrays are empty in the accept frame).
- Netplay: host owns the cache and the deal; items cross the wire by name;
  each client's profile UUID reaches the host at join (proto bump).
- Profile UUID: minted at creation, backfilled on first load, kept in the
  profile's `[MpPlayer.*]` block, removed with the profile.
- An inventory tool beside `objinventory.py`: per co-op stage, item -> give
  site -> target -> check sites -> start vs mid-mission -> gate -> named by
  an objective or not. Kept in the repo.

## suggested order (hers to reorder)

1. The inventory tool and its json.
2. The profile UUID: mint, store, send at join.
3. Move start-of-mission gives to the intro; remove the loop with it.
4. The seat -> items table, applied at reset.
5. The menu and the cache.
6. Linking and bans on the profile UUID.

## known gaps

- A profile deleted outside the game leaves its ini block; a re-used file
  id would inherit the old profile UUID.
- Profile delete does not appear to forget the `[MpPlayer.*]` block today.
- Mid-mission script gives are events. Pre-dealing one changes the
  mission; those come to her as a list.
- Lives `0`: a dead seat stays dead with its gear
  (`claude/fojos-deck-pass-handoff.md`).

## perforation

- **Generic**: the inventory tool, the seat -> items table, applying it at
  reset, `intro_weapon_from`, removing the fan-out loop, the cache and its
  key, the profile UUID, linking and bans on it, the wire message, menu
  plumbing.
- **Hers**: which items are dealable vs pinned to the operative, default
  deals per mission, anything tying gear to a specific operative, the
  menu's name and all on-screen wording, any mid-mission give she decides
  to pre-deal, and (by her ruling) the setup edits, in stages-fojo.

## her open calls

1. Who deals: each player claims, or a captain / host assigns.
2. ECM mine as an item and combat boost as a gun: confirm or move.
3. A leaver's gear: the replacing buddy carries it, it returns to the
   operative, or it is gone.
4. Lives `0`: is gear dying with its carrier intended.
5. A new `Captain.Allow` right, or ride `roles`.
6. The port4p conflict above (options 1 to 3).
7. Where the cache lives: its own file, or the Reality.
8. On a cache miss when someone joins a group that had a deal: keep the
   existing picks, or start fresh.
9. Dedicated servers: is the cache per server.
10. Should a standing-captain list ever match on a pak UUID.
11. A gated twin for `ammo` (`ammo_from`): wanted or not.
