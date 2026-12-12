# the one where the server opens every door: a --dedicated host on a fresh
# save. Unlocks are a dedicated server's default, so the last special mission
# (index 20), which no save in the harness has opened, can be picked.
# UNLOCK=0 runs the same thing with --no-unlock-all: the pick is refused.
# UNLOCK=0 EARNED=6 adds missions 1 and 2 as earned earlier (Net.Team.Earned):
# the list is then 0 to 2.
TEAM_STAGE=0
TEAM_ROLES="c,b"
CLIENTS=1
RUN_SECS=45
HOST_DRIVER=unlockall
CLIENT_DRIVER=idle
EXTRA_HOST_ARGS="--dedicated --team-wait 9"
[ "${UNLOCK:-1}" = 1 ] || EXTRA_HOST_ARGS="$EXTRA_HOST_ARGS --no-unlock-all"
HOST_TEAM_EARNED="${EARNED:-}"
