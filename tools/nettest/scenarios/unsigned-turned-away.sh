# the one where a client turns away an unsigned server: no --allow-unpublished
# on the client, every build unsigned (no keys yet), so the client must refuse
# the server's build at SVC_AUTH, say why, and never take a seat; the host
# never sees it in its lobby (c-updater-refuse-unsigned #703).
TEAM_STAGE=0
TEAM_ROLES="b,c"
CLIENTS=1
RUN_SECS=60
ALLOW_UNPUBLISHED=0
EXPECT_REFUSED=1
