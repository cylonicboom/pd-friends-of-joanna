# the one where a --connect with no --player comes in as its own profile:
# the client's page stays in the pool and pd.ini names it (Game.DefaultProfile),
# with an operative picked. In the hub it must wear its own name, file and
# pick, before the mission and after it, and the finished mission must land
# in its file (c-net-cli-forgets-profile #700, c-net-seat-one-keeps-score #701).
# The mission is flagrun's: a blind --dedicated host finishes it, nobody plays.
TEAM_STAGE=0
TEAM_ROLES="c,b"
TEAM_DIFF=0
CLIENTS=1
RUN_SECS=150
HOST_DRIVER=flagrun
CLIENT_DRIVER=flagrun
EXTRA_HOST_ARGS="--dedicated"
EXPECT_COMPLETE=1
CLIENT_PROFILE=default
CLIENT_AGENT=2
EXPECT_STATS=1
