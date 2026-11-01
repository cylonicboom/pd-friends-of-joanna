# fojo-tui

the terminal dashboards. one binary, a deck per role:

| deck | for | what it shows |
|---|---|---|
| `gameplay` | a player, next to their client | objectives, inventory, options (not built) |
| `dev` | catherine, next to her client | gameplay + the knobs: teleport, flip objectives, orders (map pane built) |
| `admin` | the dedicated box, in a tmux window | players, standing, diary tail (not built) |

today every deck is the same three panes: the map, the height strip (or
the floors, in floors mode), the intercom log. the deck only changes the title.

## how it talks to pd

the intercom, and nothing else. `port/src/net/netapi.c` on the pd side,
`crates/sockcore/src/intercom.rs` here: console grammar in, JSON out,
`subscribe` for events, token in `$S/api.json`, loopback only.

- `--api path/to/api.json` → every line the TUI issues goes through
  `Intercom::exec` and the reply lands in the log pane.
- no `--api` → dry. every line is still logged, marked `(no pd)`, so the
  map and the floors can be worked on with no game running. this is the
  mode everything so far was built and tested in.

**ruled:** the admin deck runs *local* on the server box. mosh+tmux is
the remote layer; the intercom stays loopback and nothing in fojo-sock
grows a second listener.

**bus shape (not built):** the intercom keeps one subscriber. on a box
where sidecar or helper already runs, fan-out to TUIs belongs inside
*that* process (a unix socket, same JSON frames); where neither runs the
TUI opens the intercom itself. no new resident daemon.

## the map pane

`src/map.rs`. a top-down plot of one floor on a ratatui `Canvas` with
braille markers (2×4 dots per cell). x across, z down; pd's y is up and
is what floors bucket on.

- rooms' tiles are filled (scanline on the dot grid, `FilledPoly`);
  rooms from other floors draw as dim outlines (`g` toggles).
- pads are dots; the hovered/selected pad gets a `pad NN` label.
- chrs are glyphs by side: `@` me, `●` mine, `○` friend, `▲` hostile,
  `·` neutral, `x` dead.
- mouse: cell → world in `world_at`; `hit` finds the nearest chr, then
  pad, within about a cell, else the room whose *drawn tile* contains the
  point (tile-based, so a ramp room is hittable where it shows).
- left click selects. right click:
  - with one of my pawns (`Side::Mine`) selected → `order 0x<chr> goto <anchor>`
  - otherwise → `teleport <anchor>`
  - `<anchor>` is the bar's spelling: `pad 0x..`, `chr 0x..`, `room 0x..`

`Side::Mine` is a hook. which chrs a player commands, and what the order
set is beyond `goto`, is the campaign's control model and is not decided
in this crate.

## height mode (the default)

`src/height.rs`. **the feature where the map reads height as colour.**
every tile on the stage draws at once; nothing is bucketed.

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
- `f` flips to floors mode. the snapshot takes `--mode`, `--focus`,
  `--band`, `--no-ghosts`, `--click c,r` (repeatable).

## floors (floors mode, `f`)


`src/floors.rs`. pd has no floor concept (the overlay's "Go to floor 1–4"
are imgui workspaces). floors are the TUI's own y ranges per stage,
in `floors.ini`:

```ini
[a51]
floor.f1 = -2333:-1477
floor.f2 = -1477:-1035
floor.f3 = -1035:
room.0x06 = f1,f2        ; a stairwell shows on both
```

- `Floors::guess` seeds a stage with no section: rooms bucketed on
  mid-height, a new floor at every gap wider than `GAP` (150), tall rooms
  (> 2×GAP) excluded from clustering and then pinned to every floor they
  cross.
- a tile draws on floor *n* if its own height is in range (so a ramp room
  shows the part of itself that is on this floor); a pinned room's tiles
  all follow the pin.
- `[` `]` nudge this floor's lower bound by 25, `{` `}` the upper; the
  neighbour's bound moves with it so ranges stay contiguous. `s` writes
  the `[stage]` section (replacing it if present).
- the heuristic is the seed, not the authority. on A51 it gives 7 floors
  and gets the sloped bits wrong; that is the dial-in case by design.

pd never learns floors. the map filters before drawing.

## stage data

`src/stage.rs` is the shape the TUI reads: rooms (bbox + tiles), pads
(pos + room), chrs (pos, room, act, side). the serde names are the
proposal for what pd will emit.

until pd writes a dump, `tools/stage-from-assets.py` builds one from the
decomp's extracted assets:

```
tools/stage-from-assets.py ~/src/pd/friends-of-joanna/fojo-net ntsc-final lue lue a51 > stages/a51.json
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
fojo-tui --stage stages/a51.json --floors /tmp/f.ini snapshot \
    --size 132x38 --floor 5 --select 2 --rclick 53,29 --hover 55,29 --html
```

`--html` emits a `<pre>` with one span per style run; the artifact
*Fojo Map Pane* is two of these pasted into a page.

## what the pd side owes (none started)

the TUI issues verbs that do not exist in `netconsole.c` yet:

| verb | does | notes |
|---|---|---|
| `teleport <anchor>` | what the bar's `!` does | the bar's verb table should move to C so imgui bar and console share it |
| `order <chr> goto <anchor>` | a chr action, probably `chrGoToPad` | **decision open:** override-and-resume vs pull-off-ailist until `release`; and whether client orders are host-only in v1 (host owns the chrs) |
| `list rooms\|pads\|chrs` | the catalog the fuzzy bar matches against | match in the TUI, not in pd; nucleo or a port of `imguiOverlayBarFuzzy` |
| `state` | positions, acts, objectives, inventory | polled at 250 ms, no change events |
| stage dump on load | rooms + tiles + pads | far over the 4K datagram cap: a file at the seam (`$S/stage.json`), like `api.json`, not the intercom |

all gated by `Api.Allow` like every other console verb.

## what the TUI owes

- the fuzzy bar (over `list` catalogs, local matching)
- the `state` poll feeding chr positions
- gameplay deck: objectives / inventory / options
- admin deck: players, standing, `pd.log` tail (the sidecar already tails it)
- the intercom sink has not been exercised against a running pd
- `intercom.rs`'s STATUS comment says the pd side is unbuilt; it is built

## board

card `c-fojo-tui` on the Fojo Situation Board; decisions
`d-order-vs-ailists`, `d-order-host-only`.
