# fojo-tui

the terminal dashboards. one binary, a deck per role:

| deck | for | what it shows |
|---|---|---|
| `gameplay` | a player, next to their client | objectives, inventory, options (not built) |
| `dev` | a developer, next to their client | gameplay + the knobs: teleport, flip objectives, orders (map pane built) |
| `admin` | the dedicated box, in a tmux window | players, standing, diary tail (not built) |

a tab bar across the top switches the view: `1` / `F1` the squad, `2` /
`F2` the map (its height strip and the intercom log), or click a label.
the gameplay deck opens on the squad, the others on the map; `--tab`
overrides. only the tab on screen polls pd.

## how it talks to pd

the intercom, and nothing else. `port/src/net/netapi.c` on the pd side,
`sockcore`'s `src/intercom.rs` in [pd-sock](https://github.com/cylonicboom/pd-sock)
on this one: console grammar in, JSON out,
`subscribe` for events, token in `$S/api.json`, loopback only.

- `--api path/to/api.json` → every line the TUI issues goes through
  `Intercom::exec` and the reply lands in the log pane, and the map polls
  `state` every 250 ms (`src/poll.rs`) so the chrs on it are pd's own.
- no `--api` → dry. every line is still logged, marked `(no pd)`, and a
  stage dump gets ten made-up chrs, so the map can be worked on with no
  game running.

pd's `Api.Allow` decides what the intercom may run. its default covers
`state`, `list` and `squad`; for the map's clicks to act, add the two that
change things. pd writes this key back to pd.ini, so a pd.ini from before
`squad` existed still has the old list and needs it added:

```ini
[Api]
Allow=verdict,standing,state,list,squad,teleport,order
```

**ruled:** the admin deck runs *local* on the server box. mosh+tmux is
the remote layer; the intercom stays loopback and nothing in pd-sock
or here grows a second listener.

**bus shape (not built):** the intercom keeps one subscriber. on a box
where sidecar or helper already runs, fan-out to TUIs belongs inside
*that* process (a unix socket, same JSON frames); where neither runs the
TUI opens the intercom itself. no new resident daemon.

## the map

`src/height.rs`, with the shared bits (hit type, view state, glyphs) in
`src/map.rs`. a top-down plot on braille cells (2×4 dots each), x across,
z down. pd's y is up and is shown as colour. **the feature where the map
reads height as colour**; there are no floors (dropped 2026-11-01).
every tile on the stage draws at once.

- hue is height, one ramp for the whole stage (1st–99th percentile of
  tile y): blue low → cyan → green → yellow → orange → pink high.
- brightness is distance from the *zone*: `focus_y ± band` (band 150).
  full inside, fading to 20% over 2.5 band-heights outside.
- `Raster` buckets each cell's braille dots into *layers* (samples more
  than `LAYER_GAP` = 100 apart in y). built once per pane size; the zone
  moves without a rebuild.
- overlap: the layer nearest the zone is the dots, every other layer in
  the cell is mixed into the cell background at its own brightness × 0.45.
  a tinted background means something above or below.
- left click selects and centres the zone on what was hit; the same cell
  again steps one layer down its stack (wrapping). `Tab`/`Shift-Tab` step
  the stack under the mouse. wheel/`↑↓` scrub by 50, `PgUp/PgDn` by a
  zone, `+ -` resize the zone, `.` centres on me, `g` hides what is
  outside the zone.
- the height strip (right pane) is the stage's y range in ramp colours,
  the zone bracketed, the stack under the mouse listed at its heights;
  click a row to centre there.
- pads show only inside the zone, as an extra dot on their tile; the
  hovered/selected pad gets a `pad NN` label.
- chrs are glyphs by side: `@` me, `●` mine, `○` friend, `▲` hostile,
  `·` neutral, `x` dead; outside the zone they draw dim with `▴`/`▾`.
- hit test (`height::hit`): the nearest chr within about a cell (in-zone
  ones win), then the nearest in-zone pad, else the room of the layer
  the cell is showing.
- right click:
  - with one of my pawns (`Side::Mine`) selected → `order 0x<chr> goto <anchor>`
  - otherwise → `teleport <anchor>`
  - `<anchor>` is the bar's spelling: `pad 0x..`, `chr 0x..`, `room 0x..`

`Side::Mine` is a hook. which chrs a player commands, and what the order
set is beyond `goto`, is the campaign's control model and is not decided
in this crate.

## the squad

`src/squad.rs`. **the feature where the squad reports in.** one card per
member of your side, polled from pd's `squad` every 250 ms while the tab
shows. pd decides the side: an anti sees the antis, anyone else the
operative, the coops and the ai buddies. weapon names come from `list
weapons`, fetched once when the TUI goes live.

a full card is the notebook sketch:

- left rail: left hand's rounds, filled from the bottom; the divider on
  the right: the right hand's
- across the top: health (`█`, red under 25%); across the bottom: shield
  (`▄`, lower half so it never reads as a second health bar)
- a chip row per hand, one glyph per round (scaled when the clip is wider
  than the card)
- the right column: the right hand's gun and `loaded/clip`, the left
  hand's below it, health % at the foot
- buddies have no chips: pd does not track a chr's rounds. their card
  says `ammo untracked` and shows the gun in hand
- your own card has a thick border and a filled title

the grid follows the terminal (`squad::layout`): up to 3 columns while a
full card (30 wide) fits, then the tallest form that fits every card with
no scrolling: full (8 to 11 rows; taller only adds empty space), compact
(a bordered card, bars and guns on one line, chips on a second), or one
line per member. so 3×2 on a landscape terminal, 2×3 at middling width,
1×6 down a strip beside the game.

### roster.ini

a card's colour and label come from an ini that lives with the player,
not in this repo: `--roster <path>`, else
`$XDG_CONFIG_HOME/fojo-tui/roster.ini`, else
`~/.config/fojo-tui/roster.ini`. without one, slots take the default
palette (the sketch's six pens, in slot order) and buddies are grey.

```ini
chips = ticks          # dots | ticks | squares | blocks

[head N]               # most specific: the head a member wears
colour = #rrggbb
name = ...             # optional; replaces P1 / chr 0x2a in the title

[body N]
colour = #rrggbb

[slot N]               # a player slot (playernum), 0-based
colour = #rrggbb
```

a member takes the first of head, body, slot the file names. dark
colours are lifted toward white for glyphs on a dark terminal
(`squad::lift`), and the title ink on a filled title follows the fill's
luminance (`squad::ink_on`).

## stage data

`src/stage.rs` is the shape the TUI reads: rooms (bbox + tiles), pads
(pos + room), chrs (pos, room, act, side). the serde names are the
proposal for what pd will emit.

until pd writes a dump, `tools/stage-from-assets.py` builds one from the
decomp's extracted assets:

```
cd tools/pd-tui
tools/stage-from-assets.py ../.. ntsc-final lue lue a51 > stages/a51.json
```

bg and pads differ on stages that share geometry (stagetable.c):
Infiltration lue/lue, Rescue lue/lip, Escape lue/tra. pad→room is the
nearest tile centroid, which is wrong for a pad hanging in a doorway.
`stages/` is gitignored. `--stage` loads a dump and drops ten made-up
chrs onto real pads (`with_fake_chrs`); no `--stage` uses the synthetic
two-storey `fake_stage()` the tests run on.

## snapshots

`fojo-tui snapshot` renders one frame to stdout and exits. this is how
mockups are made, so a mockup is always the widget's actual output:

```
fojo-tui --stage stages/a51.json snapshot --size 132x38 \
    --focus -650 --click 57,18 --click 57,18 --hover 57,18 --html
fojo-tui --tab squad snapshot --size 48x80     # the squad, beside a game
```

with no `--api` the squad tab draws a made-up squad (four players, two
buddies), so its layouts can be looked at with no pd.

`--html` emits a `<pre>` with one span per style run; the artifact
*Fojo Height Map* is these pasted into a page (*Fojo Map Pane* is the
floors-era first cut). `--focus`, `--band`, `--no-ghosts`, `--click c,r`
(repeatable), `--select <chrnum>`, `--rclick c,r` and `--hover c,r` set
the frame up; clicks run before the right click, the hover last.

## the pd side

`port/src/net/netconworld.c` + `port/src/chrorder.c` in this repo
(chrs take orders, the map gets hands, the squad reports in). replies are
lines, paged under the 4K datagram: a short page ends `more <N>` and the
same verb `from <N>` carries on.

| verb | does |
|---|---|
| `state [from N]` | `stage <num> me <pn> chrs <n>`, then `c <chrnum> <x> <y> <z> <room> <act> <side>[o\|w]` per chr. side is `p<N>`, `f`, `h`, `n` against the asking player; `o` under orders, `w` holding |
| `list rooms\|pads\|chrs\|weapons [from N]` | `r <id> <x> <y> <z>` (centre) / `p <id> <room> <x> <y> <z>` / `c <chrnum> <body> <head> <team>` / `w <num> <name>` |
| `squad` | `squad <frame> me <pn> side <c\|a\|->`, then `s <pn\|-> <chrnum> <role> <body> <head> <wR> <wL> <aR> <aL> <cR> <cL> <health> <shield>` per member. role `b`/`c`/`a`/`u` (buddy); `-` where pd tracks no rounds; health and shield per mille. never paged: one datagram, one frame |
| `teleport <anchor>` | moves the asker's own player with the bar's primitive (`modSpectateTeleport`); a remote player is force-snapped like a respawn |
| `order <chr> goto <anchor>` | queues a step (8 max). the chr is off its ailist while it has a queue |
| `order <chr> wait` | holds when the queue is done, until `release` |
| `order <chr> release`, `order release all` | back to the ailist |

anchors: `pad <n>`, `chr <n>`, `room <n>` (its centre), `pos <x> <y> <z>`.
the map sends `pos` for a click on floor (the middle of that cell's tile,
at the layer shown), `pad` / `chr` when it hits one.

**ruled (2026-11-01):** an order pulls the chr off its ailist; when the
queue runs dry it goes back, unless a `wait` was queued. a walk that
circles a goal it cannot reach is called arrived after 5 s within 150
units; one that has not moved in 30 s of game time is dropped (off-screen
chrs get their action ticked in batches, seconds apart).

**ruled (2026-11-01):** a client's `order` / `teleport` goes to the host
over the wire (`CLC_CONSOLE`, proto 96), runs there as that client under
`Net.ClientAllow` (default `order`; `teleport` is opt-in), and the answer
comes back as chat, which the client's intercom subscriber gets as a
`chat` event. a client may order chrs on its own side, never a player -
pd's placeholder for the campaign's control model, and the map's `Mine`
mirrors it (`f` and not a player).

still owed: the bar's verb table moved to C so imgui bar and console share
it; `$S/stage.json` written on stage load (geometry is far over the 4K cap,
so a file at the seam, like `api.json`).

## what the TUI owes

- the fuzzy bar (over `list` catalogs, local matching)
- gameplay deck: objectives / inventory / options (`state` carries none yet);
  the squad tab is its first piece
- admin deck: players, standing, `pd.log` tail (the sidecar already tails it)
- subscribe to the intercom so a client sees the host's answers (`chat` events)
- `intercom.rs`'s STATUS comment says the pd side is unbuilt; it is built

keys on a selected chr of yours: right-click queues a goto, `w` queues a
hold, `r` releases it. with nothing selected, right-click teleports you.

## board

card `c-fojo-tui` on the Fojo Situation Board; decisions
`d-order-vs-ailists` and `d-order-host-only` are ruled (above).
