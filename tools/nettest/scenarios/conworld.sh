# the feature where everyone lands on their own two feet: a host alone with
# every seat filled (b,c,c,a, nobody joins - the pawns are seated and idle),
# and a driver that runs the console's teleport and place verbs against the
# real collision test and logs where every body ended up. One process, no
# wire. Read it with: grep -a CONWORLD runs/<run>/host/out.txt
# The plan it belongs to is conworld-test-plan.md (the in-game section).
TEAM_STAGE=0
TEAM_ROLES="b,c,c,a"
CLIENTS=0
RUN_SECS=85
HOST_DRIVER=conworld
