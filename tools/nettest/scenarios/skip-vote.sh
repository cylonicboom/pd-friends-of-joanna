# the one where the crew skips the cutscene: a --dedicated host nobody plays
# at and two clients in Defection's intro (62 s unskipped). cl1 presses a button first
# - one vote of two, the scene plays on. cl2 presses a few seconds later - two of
# two, the host ends the scene for everyone.
TEAM_STAGE=0
TEAM_ROLES="c,b,c"
CLIENTS=2
RUN_SECS=90
HOST_DRIVER=skipvote
CLIENT_DRIVER=skipvote
EXTRA_HOST_ARGS="--dedicated"
EXPECT_SKIPVOTE=1
