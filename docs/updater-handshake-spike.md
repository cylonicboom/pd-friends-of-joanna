# the spike where we find out what the handshake really checks

What "same version" means to fojo-net today, and what a release carries, read
from `fojo` at 2a0fc37 (`NET_PROTOCOL_VER` 97). Read, not run. Line numbers
are that commit's; a newer tree has moved them.

## The connect, in the order a joiner meets it

| check | where | compares | on a mismatch |
|---|---|---|---|
| protocol | `net.c:2315` | the enet connect data against `NET_PROTOCOL_VER` | `DISCONNECT_VERSION`, before a slot is given |
| rom | `netmsg.c:629` | the rom **filename** (`g_RomName`, `romdata.c:177`), case-blind | `DISCONNECT_FILES` |
| password | `netmsg.c:640` | the server password | `DISCONNECT_PASSWORD` |
| active mod | `netmsg.c:657` | the active mod folder's name | `SVC_MODLIST` rejected, then `DISCONNECT_FILES` |
| mod set | `netmsg.c:666` (`netModsDiff`) | every mounted mod by {folder name, modversion}, as a set | same as above |
| mod content | `netmsg.c:678` | per-mod hash | logged, **let in** |

Nothing else names a build. Two binaries from different commits on the same
protocol, rom name and mod set are the same version as far as the wire knows.

Three things that matter for the updater:

- **The rom check is a filename.** `g_RomName` is `pd.<romid>.z64`, or
  whatever `--rom-file` was given verbatim (`romdata.c:2224`), path and all.
  Nothing hashes rom content today, so a rom mismatch row has nothing to
  compare yet; it will need a hash of its own.
- **A mod's hash covers two files.** `netModsLocal` (`netmods.c:63`) hashes
  `modconfig.txt` and `filetable.dat` with 32-bit FNV-1a, nothing else. A
  changed model or texture in a mod is invisible to the handshake, and even a
  hash difference only warns. Matching extra mods by hash, as ruled, needs a
  hash that covers the mod's files; the dossier's sha256 per file is that.
- **The mod set is order-free.** `netModsDiff` compares sets, and the info
  reply's digest sums per-mod FNV hashes (`netbrowseinfo.c:164`), so roster
  order, which decides which bytes win, is in neither.

## What the browser and the info reply say

`netmsgQuerySummaryWrite` (`netmsg.c:6131`) leads the info reply and the
master heartbeat with `NET_PROTOCOL_VER`, then flags and counts. A row is
joinable only when its protocol equals ours and its mods match
(`netbrowse.c:294`, `netBrowseOnlyNeedsSignin` at `netbrowse.c:311`);
`modsmatch` is mod count plus the order-free digest (`netmaster.c:402`). The
bundle id and mod set id go beside the protocol, as ruled.

## What a release carries now

`c-cpp.yml` builds one folder per platform, `foj-<arch>-<os>`: the binary,
`data/` copied from `basedir/data`, the readme and changelog (macOS adds
SDL2.framework). `promote.yml` downloads a successful run, `tools/ci/bundle.sh`
archives each folder as `foj-<tag>-<arch>-<os>.<zip|tar.gz|tar.xz>` with one
sha256 checksums file, and uploads them to a release you made by hand. The
version the game reports is `tools/release.config.json`'s tag, not the
release tag. Nothing signed, nothing per file, nothing a joiner could ask for
by id. The feature where a release carries its own dossier adds that.

Not checked: whether `actions/upload-artifact` keeps the binary's executable
bit through download. Its documentation says artifacts do not keep file
modes, so the promoted Linux and macOS archives may ship `pd` without it.
The dossier records the mode it finds, so the first signed release will show
which it is.
