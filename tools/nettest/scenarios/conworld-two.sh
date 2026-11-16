# conworld with a second body: a host and one client (b,c). The host's
# driver gathers both players with teleport players and places chrs beside
# them; the client only stands there. What it adds to conworld: two players
# through the real collision test, and the client taking the host's snap
# (the verdict's "positions agree").
TEAM_STAGE=0
TEAM_ROLES="b,c"
CLIENTS=1
RUN_SECS=100
HOST_DRIVER=conworld
CLIENT_DRIVER=idle
