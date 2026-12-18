# the one where a client's mission reaches its own file: the client plays at
# wire seat 1 (a team mission never moves it to slot 0, where its file
# lives), the host finishes the mission, and back in the hub the client's
# own page (--player) must have the mission in it and its own name on it
# (c-net-seat-one-keeps-score #701). flagrun's mission, a --player client.
TEAM_STAGE=0
TEAM_ROLES="c,b"
TEAM_DIFF=0
CLIENTS=1
RUN_SECS=150
HOST_DRIVER=flagrun
CLIENT_DRIVER=flagrun
EXTRA_HOST_ARGS="--dedicated"
EXPECT_COMPLETE=1
CLIENT_AGENT=2
EXPECT_STATS=1
