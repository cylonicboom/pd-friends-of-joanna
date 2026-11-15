# the chore where the manual keeps up

`man` on the console (`port/src/net/netconman.c`) prints a page per verb.
This is the brief for whoever keeps those pages true as the verbs change:
a scheduled run, or a person. It is written so a run can follow it without
knowing anything else about the tree.

## what is there

| file | what it is |
|---|---|
| `port/src/net/netconsole.c` | the verb table `s_conVerbs` and the dispatcher. **Not yours to edit.** |
| `port/src/net/netconman.c` | the pages, `s_conPages`: verb, summary, usage, notes. **Yours.** |
| `tools/bin/conman-check` | says whether pages and verbs are in step. No git, no build. |
| `tools/bin/conman-session` | lays the files out off `comp/fojo` and commits a change from a session. |
| `docs/console-man.reviewed` | the git blob of each handler file as of the last review. Written by `conman-check --stamp`, never by hand. |

`man` alone lists every verb; `man <verb>` prints summary, usage, notes and
a `who:` line. `man <verb> <sub>...` prints a sub page (below). The `who:` line is not in the page: the game asks
`netConAllowed()` when it prints, so it follows `Api.Allow` and
`Net.ClientAllow` on that machine. Do not write rights into a page, with
one exception the check enforces: a `CONV_FLOOR` verb's notes say
`Root only`.

All of this is engine. None of it is story, and no page carries any.

## the run

Work from the clone's root (`fojo-net`). `comp/fojo` is the branch the manual
lives on; the run reads it and never moves it.

```sh
export CONMAN_AUTHOR="<the name and email she gave the run>"
tools/bin/conman-session open          # scratch copy in $HOME/conman
tools/bin/conman-session check ; echo "exit $?"
```

The root checkout is the assembled `fojo`, which carries the tooling only
once it has been rebuilt over this. If `tools/bin/conman-session` is not
there, take the script from the branch and tell it where the clone is:

```sh
git show comp/fojo:tools/bin/conman-session > $HOME/conman-session
export CONMAN_REPO=$PWD
bash $HOME/conman-session open      # and so on: `bash $HOME/conman-session` for `tools/bin/conman-session`
```

- **exit 0** - in step. Report "in step, <n> verbs" and stop. Do not commit.
- **exit 1** - `BROKEN` lines. Fix each one (below), check again.
- **exit 2** - `REVIEW` lines only. A handler file changed since the pages
  were last read against it. Do the review (below).

### a BROKEN line

| line | what to do |
|---|---|
| verb `x` has no page | read `x`'s handler, write its page, in table order |
| page `x` has no verb | the verb was removed or renamed. Remove the page, or rename it if the handler is plainly the same one under a new name |
| pages are not in s_conVerbs order | reorder the rows; change no text |
| a line / a page / the index is too long | shorten the text. Never raise `NETCONMAN_BUDGET` or `MAX_LINE`: they are the intercom's datagram, not a style rule |
| CONV_FLOOR / `Root only` mismatch | make the notes agree with the flag in `s_conVerbs` |
| `<file>` is in SOURCES and not in the tree | the file was renamed or split. Find where the handlers went, fix `SOURCES` in `conman-check` |
| cannot find `s_conVerbs[]` / a page row has N fields | the table changed shape. **Stop and report**; the check needs a person |

### a REVIEW line

Each one names a file and gives a `git diff <old> <new>` of two blobs. Run
it (from the clone root). For every hunk ask one thing: **does this change
what a person types or what they get back?** New sub-verb, new argument, a
changed reply format, a changed limit, a changed "host only" rule: yes, edit
the page. A refactor, a comment, a log line, a bug fix that leaves the
grammar alone: no.

If the old blob is not in the repository (`git cat-file -e <old>` fails),
there is no diff to read: read every page against its handler instead.

When every hunk is accounted for, and only then:

```sh
tools/bin/conman-session check --stamp
```

Stamping says "a reader went through these files". Never stamp to make exit
2 go away.

### finishing

```sh
tools/bin/conman-session check          # must be exit 0
tools/bin/conman-session check --pages  # read what you wrote, as it prints
tools/bin/conman-session cc             # gcc -fsyntax-only; exit 3 = could not, say so
tools/bin/conman-session commit -m "man: <what changed>"
```

The commit lands on `wt/conman-<date>`, off `comp/fojo`. It is not merged
and not pushed, and the run does neither. `commit` refuses any file but the
manual's own; if it refuses, you changed something that is not yours - put
it back, do not reach for `--any`.

## writing a page

A page is four C strings: `{ "verb", "summary", "usage", "notes" }`.

- **Read the handler, not the help line and not the old page.** The grammar
  is in the `strcmp` / `netConWorldEat` / `sscanf` calls; the reply formats
  are in the `netConPrintf` / `netConWorldLine` format strings. Copy formats
  from there. If you cannot find where something is decided, leave it out.
- **summary**: what the verb is for, lowercase, no full stop, 60 chars at most.
- **usage**: one form per line, each starting with the verb. `<x>` is
  something you supply, `[x]` optional, `a|b` a choice. Spell them the way
  the handler's own usage reply does.
- **notes**: what it does, what the reply looks like when that is a format
  something parses (state, list, squad), who it is refused for when the
  handler refuses ("host only", "lobby only"). Plain sentences, wrapped
  near 76 columns with `\n"` at each line end. No rights (see above), no
  history, no reasons, no examples of things that are not in the code.
- Reply-format lines go in backticks, exactly as printed.
- A verb whose handler is in a file `SOURCES` does not list: add the file to
  `SOURCES` in `tools/bin/conman-check` in the same commit, then `--stamp`.
- An alias (`?` for `help`) shares a page: add it to `ALIASES` in
  `conman-check` and to `netConManFind` if `man <alias>` should resolve.

## sub pages

A verb whose handler branches on a second word can have a page per branch:
a row named for the words that reach it, `"body for"`, `"body for ratio"`.
`man body for ratio` prints it; so does `man body ratio`, because the last
words are enough when only one page in the verb's family ends with them. A
page gets a `more:` line naming the sub pages one word below it; that line
is made when the page prints and is not written in the row.

- **When to write one.** The sub-command takes arguments or gives a reply
  that the verb's page cannot say in a line or two. `body reset` does not
  earn one; `body for ratio` does. The verb's own page still lists every
  form in its usage, one line each, so nothing is reachable only through a
  sub page.
- **Where it goes.** Straight after its verb's row, a page before the pages
  below it (`body for` before `body for ratio`). The check enforces both.
- **Usage lines** start with the verb, as typed in full:
  `body for <body|any> [as <operative>] ratio ...`, not `ratio ...`.
- **Rights** are the verb's. A sub page says `Root only` exactly when its
  verb's page does.
- Each sub page has its own `NETCONMAN_BUDGET`. `man` alone lists verbs
  only, so sub pages cost the index nothing.
- A sub-command that is removed takes its page with it; one that is renamed
  has its row renamed. The check cannot see sub-commands in the handler -
  there is no table of them - so this is found in a REVIEW, not as BROKEN.

As of 2026-11-15: `body` (9), `captain` (2), `standing` (4), `list` (4),
`order` (3) and `stage` (1) have sub pages. `order`'s are named for the
keyword, not the chr before it: `order goto`, typed `order <chr> goto`.

### a new verb or a new sub-command

The page is part of the change, in the same commit as the handler:

1. a verb: its row in `s_conVerbs`, its line in `help`, its page. A
   sub-command: its form in the verb's usage, and a sub page if it takes
   arguments or replies with something worth spelling out.
2. a handler in a file `conman-check`'s `SOURCES` does not list: add it.
3. `tools/bin/conman-check` until it exits 0, `--stamp` once the pages have
   been read against the handler as it now is.

`conman-check` fails on a verb with no page. It cannot fail on a
sub-command with none, so that one is on whoever adds it.

## not the run's to decide

Stop, change nothing more, and put it in the report when:

- a verb looks wrong, unfinished or unsafe - the page describes the code as
  it is; the code is someone else's
- two verbs or two pages contradict each other and the handler does not
  settle it
- the fix would touch `netconsole.c`, `net.h`, any handler, or any branch
  other than the run's own
- `comp/fojo` cannot be read, or `conman-session` says the base moved twice
  running

Hard rules, no exceptions: never push; never merge; never move `comp/fojo`,
`fojo` or any `comp/*` branch; no tool or AI attribution trailer on the
commit; never run bare `git commit`, `git add`, `git checkout` or
`git merge` in this clone from a session (the mount cannot unlink and they
jam the repository for everyone).

## the report, and the review

Every run that commits ends with a report she reads before anything lands:

- the branch and short hash
- per page touched: the verb, what changed, and the `file:line` in the
  handler that says so
- verification, at the level actually done: `conman-check` exit 0;
  `cc` syntax ok or "could not"; **not built** unless a real clang build ran
- anything from "not the run's to decide"

It goes on the Fojo Situation Board as a note on the card for this chore
(`c-console-man`), with `status` left for her. The branch waits. She merges
it into `comp/fojo` or says why not; a run that finds an earlier
`wt/conman-*` branch still unmerged says so first and builds on nothing.

## what was checked when this landed, and what was not

- every page was read against its handler on `comp/fojo` at `474bb50e3`
- `netconman.c` and the edited `netconsole.c` pass
  `gcc -fsyntax-only` with the port's flags and the four clang-parity
  `-Werror`s; `netconman.c` was also linked against stubs and every page
  printed
- **not** built with clang, **not** run in the game. `man` has not been typed
  into a real console, a chat line or the intercom yet
