# deck-deploy

Push a PC-port build to a Steam Deck and give it a non-Steam Library entry.

```sh
tools/deck-deploy/deck-deploy --list
tools/deck-deploy/deck-deploy midas            # default arch, deck@callisto
tools/deck-deploy/deck-deploy fojo x86_64
tools/deck-deploy/deck-deploy -n fojo-net      # dry run: list the payload
tools/deck-deploy/deck-deploy --no-shortcut midas i686 deck@other-deck
tools/deck-deploy/deck-deploy --no-payload fojo-net.port4p   # launcher + entry only
```

Each deploy:

- lands in `~/Games/<slug>/<arch>/` on the Deck, with a `launch.sh` beside the
  binary. Files a run writes (ini, saves, eeprom, logs) are never in a payload,
  so a redeploy never overwrites them;
- adds or updates the Library entry "`<Name> (<arch>)`" pointing at `launch.sh`
  (`deck-shortcut.py`, which backs up `shortcuts.vdf` first). Restart Steam to
  see a new entry: it only reads `shortcuts.vdf` at startup;
- copies text-only art for that entry, generated once by `deck-art.py` and
  cached in `local/grid/`.

It never launches anything on the Deck.

## deck-push

`deck-push PROFILE [ARCH] [HOST]` is the whole push in one command: it deploys
`PROFILE`, then writes the launcher and Library entry of every profile that
rides its install (same `SLUG`, its own `LAUNCH`), so the modlist entries never
have to be looped by hand. `--no-payload` when the build is already on the
Deck; `-n` lists the payload and the riders and touches nothing.

```sh
tools/deck-deploy/deck-push fn-fojo
tools/deck-deploy/deck-push --no-payload fn-fojo
```

## Profiles

The script knows nothing about any one game. A profile in `profiles/` sets
`NAME`, `SLUG`, `ARCHES` (first is the default), `EXE`, `ARGS`, optional
`COLOR` and `LAUNCH` (launcher name, so profiles sharing an install each get
their own), and a `payload()` function that writes the install dir as a tar stream
to stdout. A new port is one new profile.

| profile | builds read from | data |
|---|---|---|
| `fojo` | `local/fojo/<arch>/pd.<arch>` | `pd-fojo-collab/pd-fojo/basedir/data` |
| `fojo-net` | `local/fojo-net/<arch>/pd.<arch>` | the fojo-net checkout's `basedir/data`; replaces the `fojo` install |
| `fojo-net.<modlist>` | the `fojo-net` install | one per modlist (`fojo`, `port4p`, `fojo+aio`, `port4p+aio`, and each of those `+fojo-campaign`): its own `launch-<modlist>.sh` passing `--modlist`, and its own Library entry "Friends of Joanna [<modlist>]". Deploy `fojo-net` first, then these with `--no-payload` |
| `fn-fojo` | `local/fn-fojo/<arch>/pd.<arch>` | the fn-fojo worktree's `basedir/data` (AIO links followed), plus `pd.jpn-final.z64` and `gex.z64` from the fojo-net checkout; same install and entries as `fojo-net` |
| `midas` | `local/midas/<arch>/` (whole install dir) | your ROM in `Data/` |

## local/ (gitignored)

State is shared by every checkout and worktree, so it is not kept beside this
copy: it lives in `pd-fojo-collab/tools/deck-deploy/local/`, where it has
always been. Without that checkout it falls back to `local/` here.

- `.ssh/` — a long-lived key and ssh config. Its paths go through
  `~/mnt/pd-fojo-collab/...`, so any Claude session's shell can use it; authorize
  `id_ed25519.pub` on the Deck once. It is only used when `~/mnt/pd-fojo-collab`
  exists (a session VM); on the Mac the script uses plain ssh with your own
  config, keys and agent. `DECK_SSH_CONFIG=<file>` forces a specific config.
- per-profile build dirs, and `grid/` art.
- `DECK_STATE=<dir>` points the whole thing elsewhere.

## Libraries

Only ship what the Deck lacks. SteamOS's `/usr/lib32` has newer libstdc++ and
libgcc than an Ubuntu build box, and Mesa needs the newer ones, so bundling them
can break GL. The Midas i686 build ships only `libSDL2-2.0.so.0` in `lib/`
(binary RUNPATH `$ORIGIN/lib`). No Steam runtime is needed today; the fallback
is Properties > Compatibility > Steam Linux Runtime on the entry.
