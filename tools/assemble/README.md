# fojo-assemble

Builds `fojo-next/<date>` from the component branches listed in
`components.toml` at the repo root. Python 3 stdlib, git, nothing else.

```
tools/bin/fojo-assemble --dry-run            # predict; makes no worktree, no refs
tools/bin/fojo-assemble                      # assemble for real
tools/bin/fojo-assemble --build 'make -C build'
```

Run it from your checkout (not from `tools/assemble/work`).

## components.toml

- `base` — what fojo tracks (`upstream/port`). Only reported.
- `pin` — the commit every assembly starts from. Bumped by hand on catch-up.
- `[[component]]` — `name`, `branch`, optional `after = [...]` and `source`
  (the remote an imported component re-syncs from). Order is file order,
  bent by `after`; `after = ["*"]` means after everything else. Unknown names
  in `after`, cycles and missing branches are errors (exit 2), named.

## What a real run does

1. Picks the result ref: `fojo-next/<date>`, or `fojo-next/<date>-<pin7>` if
   that exists. If both exist it stops before merging anything.
2. Fresh detached worktree at `pin` in `tools/assemble/work`.
3. `git merge --no-ff` of each component, in order, with rerere on.
4. On a conflict rerere can't replay: stops, prints the component, the
   already-merged components that touched the same files, and the files.
   Exit 1. The worktree is left mid-merge for you.
5. Otherwise creates the result ref (a new branch; existing refs are never
   moved, nothing is pushed), runs `--build` in the worktree if given, and
   removes the worktree unless the build failed.

`--dry-run` chains `git merge-tree --write-tree` (git 2.38+) through the same
components, replays known resolutions the same way, and reports the same
check-in. Its trees match the real run's.

## Resolving a conflict once

```
cd tools/assemble/work
# fix the files, then
git add -A && git commit --no-edit     # rerere records the resolution
cd - && tools/bin/fojo-assemble        # replays it, copies it to tools/rr-cache
git add tools/rr-cache && git commit -m "rr-cache learns <pair>"
```

git keeps resolutions in `<git-common-dir>/rr-cache`, which no clone carries
and `git gc` prunes. `tools/rr-cache` is the tracked copy: each real run first
harvests resolved entries from the common dir into it, then seeds the common
dir from it. Copying rather than symlinking keeps `git gc` from deleting
tracked files. Side effect: once the common dir has an `rr-cache`, git turns
rerere on for every merge in that repo unless `rerere.enabled` says otherwise.

## The check-in

Printed by every run; real runs also append it to
`tools/assemble/runs/<date>.txt` (gitignored, per machine).

- `pin … behind base by N` — upstream commits not yet caught up on.
- per component: tip, `behind pin N` (pin commits the branch lacks — nonzero
  means it needs the catch-up merge), and `clean` / `replayed` / `CONFLICT`.
  In a dry-run, `(after conflict)` marks predictions past the point a real run
  would stop.
- `conflict:` — the pair and files, or `none`.
- `rerere:` — which files were replayed from a recorded resolution, and any new
  resolutions copied into `tools/rr-cache` that still need committing.
- `build:` — `skipped`, `pass`, or `FAIL (exit N)`.
- `result:` — the ref made, or `none`.

A run is not finished until the check-in has been read.

Exit codes: 0 done, 1 conflict or failed build, 2 config/branch/ref error.
