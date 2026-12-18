# the one where both clients keep their Combat Simulator score: a pawnless
# --dedicated playlist server, two clients (seats 0 and 1) whose pages stay
# in the pool, named by Game.DefaultProfile. Two matches, the host ending
# the first; at the end each client's own file must have them, under its
# own name, and the hub must wear its own profile (#700, #701).
ARENA_PLAYLIST=arena-lobby.ini
TEAM_STAGE=0
TEAM_ROLES="b,c"
CLIENTS=2
RUN_SECS=150
CLIENT_DELAY=12
HOST_DRIVER=arenaloop
CLIENT_DRIVER=arenaloop
EXTRA_HOST_ARGS="--dedicated"
CLIENT_PROFILE=default
CLIENT_AGENT=2
EXPECT_STATS=1
