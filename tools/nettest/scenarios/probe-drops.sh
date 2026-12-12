# the one where we watch what the guards drop: a --dedicated Team Missions
# host and one client, both with --netprobe. The host's driver kills a guard
# every few seconds (pd.chr_damage) and drops a live grenade above the
# client's player (pd.grenade); the client takes a grenade and throws it.
# Nothing is judged for this: read the NETPROBE lines in host/out.txt and
# cl1/out.txt side by side (death, drop, spawn_tx/rx, move_tx/rx, loose).
TEAM_STAGE=0
TEAM_ROLES="c,b"
CLIENTS=1
RUN_SECS=100
HOST_DRIVER=probeplay
CLIENT_DRIVER=probeplay
EXTRA_HOST_ARGS="--dedicated --netprobe"
EXTRA_CLIENT_ARGS="--netprobe"
