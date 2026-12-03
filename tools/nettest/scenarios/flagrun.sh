# the one where the mission finishes itself: a blind --dedicated host sets
# every completing stage flag the stage asks at this difficulty, ends the
# mission, and everyone lands back in the lobby. nobody plays; the wire is
# what is judged. Defection on Agent unless --stage N / --diff N say otherwise.
TEAM_STAGE=0
TEAM_ROLES="c,b"
TEAM_DIFF=0
CLIENTS=1
RUN_SECS=150
HOST_DRIVER=flagrun
CLIENT_DRIVER=flagrun
EXTRA_HOST_ARGS="--dedicated"
EXPECT_COMPLETE=1
