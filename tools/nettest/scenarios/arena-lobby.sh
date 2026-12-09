# the one where the arena gets a lobby: a --dedicated Combat Simulator server
# (a playlist) waits in the hub instead of starting by itself. cl1 is made
# captain from the host's console and picks row 1 and four hard sims, the way
# the lobby windows do (the same console lines); cl2's pick is refused. Both
# ready up, the match starts, the host ends it, the vote runs, everyone comes
# back to the lobby, and a second ready-up starts a second match.
ARENA_PLAYLIST=arena-lobby.ini
TEAM_STAGE=0
TEAM_ROLES="b,c"
CLIENTS=2
RUN_SECS=150
CLIENT_DELAY=12
HOST_DRIVER=arenaloop
CLIENT_DRIVER=arenaloop
EXTRA_HOST_ARGS="--dedicated"
HOST_CAPTAINS=1
EXPECT_CAPTAIN=1
