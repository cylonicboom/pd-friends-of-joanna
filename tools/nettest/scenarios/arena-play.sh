# the one where the arena has people in it: a --dedicated Combat Simulator
# server, two clients ready up and walk the arena for the rest of the run.
# Read the host's diag for `pickup` lines (who the host gave what) and the
# verdict's "every human got a seat".
ARENA_PLAYLIST=arena-lobby.ini
TEAM_STAGE=0
TEAM_ROLES="b,c"
CLIENTS=2
RUN_SECS=120
CLIENT_DELAY=12
HOST_DRIVER=arenaplay
CLIENT_DRIVER=arenaplay
EXTRA_HOST_ARGS="--dedicated"
ARENA_LOOP=0
