# lib.sh - sourced by deck-deploy, deck-push and deck-stage. Expects $here (this directory).
root=$(cd "$here/../.." && pwd)                    # the checkout this copy lives in
# sibling checkouts: ../<name> beside this one on the Mac, ~/mnt/<name> in a session VM
sibling() { for d in "$root/../$1" "$HOME/mnt/$1"; do [ -d "$d" ] && { (cd "$d" && pwd); return; }; done; echo "no checkout for $1" >&2; return 1; }
# State (staged builds, the art cache, a session's ssh key) lives in the project, gitignored:
# tools/deck-deploy/local/ in the MAIN checkout, so every worktree of it (fn-fojo, fn-net, ...)
# shares one copy instead of each growing its own. DECK_STATE=<dir> points it elsewhere.
_main() { local d; d=$(git -C "$root" rev-parse --git-common-dir 2>/dev/null) || return 1
  [ "${d#/}" != "$d" ] || d=$root/$d; (cd "$d/.." 2>/dev/null && [ -d tools ] && pwd); }
main=$(_main) || main=$root
STATE=${DECK_STATE:-$main/tools/deck-deploy/local}
# ssh: yours, as it is - config, keys, agent. Two exceptions: DECK_SSH_CONFIG=<file> forces a config,
# and a Claude session's VM (it has ~/mnt) uses the long-lived key kept in $STATE/.ssh, if there is one.
if [ -n "${DECK_SSH_CONFIG:-}" ]; then
  ssh() { command ssh -F "$DECK_SSH_CONFIG" "$@"; }; scp() { command scp -F "$DECK_SSH_CONFIG" "$@"; }
elif [ -d "$HOME/mnt" ] && [ -f "$STATE/.ssh/id_ed25519" ]; then
  _k=(-i "$STATE/.ssh/id_ed25519" -o IdentitiesOnly=yes -o UserKnownHostsFile="$STATE/.ssh/known_hosts" -o StrictHostKeyChecking=accept-new -o ConnectTimeout=8)
  ssh() { command ssh "${_k[@]}" "$@"; }; scp() { command scp "${_k[@]}" "$@"; }
fi
