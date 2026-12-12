# the one where the captain packs the bags: a --dedicated host nobody plays at
# and two clients on dataDyne Investigation, which deals one item (the
# CamSpy, 0x2e). The host's console gives it to seat 3 (cl2, co-op) in the
# hub; every machine must then give it to player 2 and to nobody else.
TEAM_STAGE=1
TEAM_ROLES="c,b,c"
CLIENTS=2
RUN_SECS=75
HOST_DRIVER=loadoutdeal
CLIENT_DRIVER=idle
EXTRA_HOST_ARGS="--dedicated"
EXPECT_LOADOUT="0x2e:2"
