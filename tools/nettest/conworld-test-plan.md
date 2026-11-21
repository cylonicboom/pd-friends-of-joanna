# conworld: an adversarial plan for teleport and place

The console's world verbs that move a body (`port/src/net/netconworld.c`):

    teleport <anchor>              the issuer's own player
    teleport player <n> <anchor>   one named seat            (root)
    teleport players <anchor>      every seated player       (root)
    place <chr> <anchor>           a chr, now, no walking    (root)

The rules they are held to, as ruled 2026-11-15:

1. Nobody lands inside anybody. A taken spot means the nearest clear one.
2. No clear spot is a refusal. That body stays where it was; nothing stacks.
3. Rule 1 holds for every form, the plain one-player `teleport` included.
4. Naming another player, moving everyone, and placing a chr are the host's
   own call: the terminal or the host's chat line, never a client's line or
   the intercom's.

The plan tries to break each rule, and the grammar around them, on purpose.

## two halves

| | what runs | needs | proves |
|---|---|---|---|
| **the check** | `tools/nettest/conworld-test <build dir>` | a configured build dir. No ROM, no window, no network | grammar, rights, who is moved, the four rules, that a refusal leaves no trace |
| **in the game** | `tools/nettest/nettest run conworld` and `conworld-two` | a ROM, Xvfb, a built binary | that the engine's own collision test and netplay agree with the check |

The check is the CI half: one compile, under a second to run, exit 0 / 1 /
2 (passed / a case failed / the test did not build). After any build step:

    tools/nettest/conworld-test build

It compiles the real `netconworld.c` against `conworld_test.c`, which stands
in for the engine with a toy world: rooms are boxes, bodies are circles, and
`chrAdjustPosForSpawn` is one that keeps its contract (the spot if clear,
else a ring of eight). A player is hit where its cached cylinder
(`periminfo`) is, not where its prop is, because that is how the game does
it and it is the first thing the game caught the verbs getting wrong.

**The toy cannot tell you the engine agrees with it.** That is what the
in-game half is for, and it found two faults the toy had been blind to (see
"what the game found"). Both are now modelled in the toy, so the check
guards them.

## the cases

After every line, whatever it was: no body at a non-number, every perimeter
back on, nothing moved out of the level or over a drop, no moved body
inside another, every player's collision cylinder where its prop is, and the
current player put back.

### grammar (T)

| id | attack | must |
|---|---|---|
| T01 | `teleport player` with no seat, `1x`, `1pad`, `+` | usage refusal, nobody moves |
| T02 | seat -1, 4, 99999999999, 0x7fffffff, -99999999999 | `no player`, nobody moves |
| T03 | no anchor, `playerz`, `playerspad`, `player1`, `everyone` | anchor refusal, nobody moves |
| T04 | `pad`, `pad 999`, `pad -1`, `pad 0x7fffffff` | `no such pad` |
| T05 | `pos nan`, `inf`, `-inf`, `1e39`, `NAN(0x1234)`, `infinity`, in each slot | refusal; **the old verb put the player at NaN** |
| T06 | `pos` with fewer than three numbers | refusal |
| T07 | upper case, runs of spaces and tabs | same as the tidy line |
| T08 | hex seat and pad | moves that seat to that pad |
| T09 | a 255-byte line of junk after the verb | refusal, no crash |
| T10 | the plain form's reply | byte-for-byte the line fojo-tui reads |

### rights (R)

| id | attack | must |
|---|---|---|
| R01 | a client's plain `teleport` | moves that client's own player only |
| R02 | a client names a player, itself included | refused |
| R03 | a client says `players` | refused |
| R04 | the intercom names a player or says `players` | refused; its plain form still moves the machine's own player |
| R05 | any form, and `place`, on a client machine | refused: the host's |
| R06 | a spectating client | `no player of yours` |
| R07 | `place` from a client or the intercom | refused in the handler |
| R08 | a client sends `players nonsense` | refused at the gate, before the anchor is read |
| R09 | `place` in the verb table | is `CONV_FLOOR` (checked by the runner: the table is `netconsole.c`'s) |

### who is moved (G)

| id | attack | must |
|---|---|---|
| G01 | a seat nobody sits in | named, nobody else moves |
| G02 | `players` with seats 0 and 2 only | both move, no complaint about 1 and 3 |
| G03 | a dedicated host | no player of its own; `players` still moves the seats |
| G04 | on a host | every moved player force-snapped; remote ones get a `forcetick` |
| G05 | a refused player on a host | not snapped |
| G06 | offline | nothing snapped |
| G07 | `player <n>` for each n | that seat and no other |
| G08 | a remote player moved on a host | every snapshot in its ring says the new spot |

### stacking (S)

| id | attack | must |
|---|---|---|
| S01 | four players, one pad | four spots; the first is the pad |
| S02 | a chr on the pad | the player lands beside it; the chr is not moved |
| S03 | the player already on the pad | stays exactly there: not in its own way |
| S04 | the same `players` line five times | never stacks, never loses anyone, never drifts |
| S05 | a corridor that fits three | three move, the fourth is refused and stays; `3 of 4 players moved` |
| S06 | a closet that fits one | one moves, three stay |
| S07 | the closet with a chr in it | nobody moves, the move primitive is never reached |
| S08 | outside the level; air with no floor under it | refused |
| S09 | gather on a player (`chr <its chrnum>`) | that one stays, the rest beside |
| S10 | gather on a chr | nobody in it or in each other |
| S11 | teleport to yourself | a no-op that says so, not a refusal |
| S12 | one seat spectating | the camera goes to the point untested; bodies still spread |
| S13 | `room` anchors, open and too small | like a pad |
| S14 | a chr of radius 50 | everyone outside the whole radius |
| S15 | chrs already standing on ring spots | players use the rest |
| S16 | a pad against a wall | the near half of the ring still seats them; ok matches the count |
| S17 | refusals in the middle of the list | later seats still get their turn |
| S18 | all 15 ways some of them start on or around the pad | four spots, no overlap |
| S19 | a chr with its back to a wall, approached from beyond the wall | lands on another side of it, not refused |

### place (P)

| id | attack | must |
|---|---|---|
| P01 | `place 10 pad 1`, `place chr 10 pad 1` | on the pad; `placed chr 10 at (...) room 1` |
| P02 | a player on the anchor | beside; the player is not moved |
| P03 | no chr, no anchor, `10x`, `x10`, bad pad | usage / anchor refusal |
| P04 | a player's chrnum | refused: `is a player` |
| P05 | chr 77, -1, 99999999999; a dead chr | refused |
| P06 | each mix of the chr's two warp flags, with unrelated bits set | lifted for the move, put back after, moved or refused |
| P07 | a chr placed on itself | a no-op that says so |
| P08 | a chr placed on another | beside it; the other is not moved |
| P09 | closet taken; the void; the drop | refused, the chr is where it was |
| P10 | `pos nan`, `pos .. inf` | refused |
| P11 | a chr already on the anchor | stays exactly there |
| P12 | three chrs then `players` on one pad | everyone finds room or is refused; nobody inside anybody |

## is the check any good

Run against the tree from before the change (`CONWORLD_SRC=` the old file):
**271 checks fail across 51 of the 57 cases**, T05's NaN among them.

Each of these one-line breakages of the new code was put in and the check
run; every one is caught:

| broken on purpose | caught by |
|---|---|
| mover's own perimeter left on for the test | S03, P11 |
| perimeter never put back | 33 cases |
| no floor probe | S08, P09 |
| no finite check on `pos` | T05, P10 |
| no root gate on `teleport player(s)` | R02, R03, R04, R08 |
| no root gate in `place` | R07 |
| warp flags not restored | P06 |
| warp flags not lifted | P01, P02, P06, P08, P11, P12 |
| current player not restored | 22 cases |
| stack on refusal (the old fallback) | G05, S05, S06, S07, S08, S13, S16, S17 |
| the anchor being the mover not special-cased | S09, S11 |
| seat range unchecked | T02 |
| a dead chr placed / a player placed | P05 / P04 |
| only one side of a chr anchor tried | S19 |
| collision cylinder not refreshed after a move | 27 cases |
| snapshot ring not rewritten for a remote player | G08 |

A new rule earns a case and a mutant here before it is believed.

## in the game

    tools/nettest/nettest run conworld     --build <dir> --basedir <data dir>
    tools/nettest/nettest run conworld-two --build <dir> --basedir <data dir>
    grep -a 'CONWORLD\|\[server\]' tools/nettest/runs/<run>/host/pd.log

`conworld` is a host alone (one player; unfilled seats are not pawns).
`conworld-two` adds one idle client. The host's driver
(`scripts/conworld.lua`) picks the two chrs nearest the operative and runs:
gather on a chr, gather on the operative's own spot, gather on the chr
again, place a chr beside a chr, place a chr on the operative, `pos nan`,
the void, a seat that does not exist, one player to a chr, and the gather
three times over. After each line it logs every position and the closest
pair: `apart` or `STACKED`.

It is a local run, not CI: it needs a ROM, and a run is 80-100 s.

### what the game found

Run on the Linux VM (gcc build, llvmpipe, Defection), 2026-11-15:

1. **The second player landed 13.6 units from the first.** Other bodies
   collide with a player's cached cylinder (`periminfo`), refreshed by that
   player's own tick. A player just moved was still "standing" where it
   came from, so the next seat was tested against thin air. Fixed:
   `playerUpdatePerimInfo()` after the move. After: 80.0 apart.
2. **A remote player moved by the host was back where it started four
   ticks later**, every time. A remote pawn stands where its client's
   snapshots say; the jump read as drift and snapped back to the snapshot,
   and the force went out carrying the old spot. Fixed: the snapshot ring
   is rewritten with the new spot until the client acks. After: host and
   client agree on that seat exactly.
3. **Not fixed, and older than this work:** when the *host's own* player
   teleports to another floor, a client sees it at the right x and z and
   the wrong height (109 against -1366 on Defection). Measured the same on
   the tree from before the change with the old `teleport chr 36`. The
   client's re-seat of a snapped remote pawn (`bwalkUpdateRemote`) does not
   find the new rooms that far away. It is the net layer's, not these
   verbs'; `conworld-two`'s "positions agree" FAIL on seat 0 is this.

`conworld-two` also FAILs "chr anim correction steady". So does the tree
from before the change with one teleport. Not this work's either.

## not covered

- The engine's `chrAdjustPosForSpawn` itself, beyond the in-game runs above.
- More than two players in the game: three or four processes do not fit a
  session's run. The check covers four in the toy.
- A placed chr as a client sees it. `conworld-two` places chrs with a client
  connected and the prop audit stays PASS, but nothing compares the chr's
  position on both ends.
- Dead players: they are moved like anyone. Nobody has ruled otherwise.
- clang: both halves were built with gcc and the four clang-parity
  `-Werror`s. `pdt build-port` on the Mac is still owed.
