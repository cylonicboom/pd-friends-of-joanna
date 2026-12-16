#!/bin/sh
# modes.sh — give a run's programs back their exec bit.
#
#   sh tools/ci/modes.sh <artifacts-dir>
#
# actions/upload-artifact zips what it uploads and every file comes back
# 0644, so a downloaded foj-<arch>-<os> folder holds a pd.<arch> nobody can
# run and a fojo-helper the game refuses (it checks X_OK before starting it).
# This puts +x back on the programs at the top of each folder: pd.* and
# fojo-helper. Windows and Switch files need no bit and are left alone.
# Run it before the dossier, which records the bit, and before bundling.
set -eu

src=$1
for dir in "$src"/foj-*; do
	[ -d "$dir" ] || continue
	case "$dir" in *-windows|*-nswitch) continue ;; esac
	for f in "$dir"/pd.* "$dir"/fojo-helper; do
		[ -f "$f" ] || continue
		case "$f" in *.exe|*.dll|*.nro|*.md|*.ini|*.log) continue ;; esac
		chmod +x "$f"
		echo "exec $(basename "$dir")/$(basename "$f")"
	done
done
