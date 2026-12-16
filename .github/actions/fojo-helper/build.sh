#!/bin/sh
# build.sh <fojo-sock> <rust-target> <out-dir> <optional: true|false>
#
# cargo build of fojo-sock's helper package for one target, copied into
# <out-dir> as fojo-helper (fojo-helper.exe for a windows target), with its
# sha256 and fojo-sock's commit in the run summary.
set -u

sock=$1 target=$2 out=$3 optional=$4
summary=${GITHUB_STEP_SUMMARY:-/dev/null}
commit=$(git -C "$sock" rev-parse --short=12 HEAD 2>/dev/null || echo unknown)

fail() {
	if [ "$optional" = true ]; then
		echo "::warning::fojo-helper for $target did not build ($1); the artifact goes out without it"
		echo "- $target: **no fojo-helper** ($1, fojo-sock $commit)" >> "$summary"
		exit 0
	fi
	echo "::error::fojo-helper for $target did not build ($1)"
	exit 1
}

case "$target" in
	*-windows-msvc)
		exe=fojo-helper.exe
		# the C runtime inside it, so a player needs no VC++ redistributable
		RUSTFLAGS="${RUSTFLAGS:-} -C target-feature=+crt-static"
		export RUSTFLAGS
		;;
	*-windows-*) exe=fojo-helper.exe ;;
	*)           exe=fojo-helper ;;
esac

if command -v rustup >/dev/null 2>&1; then
	rustup target add "$target" || fail "rustup could not add $target"
fi
cargo --version || fail "no cargo on this runner"
cargo build --release --locked -p helper --target "$target" \
	--manifest-path "$sock/Cargo.toml" || fail "cargo build failed"

bin="$sock/target/$target/release/$exe"
[ -f "$bin" ] || fail "no $bin after the build"
mkdir -p "$out"
cp "$bin" "$out/$exe"
chmod +x "$out/$exe"

if command -v sha256sum >/dev/null 2>&1; then
	sum=$(sha256sum "$out/$exe" | cut -c1-64)
else
	sum=$(shasum -a 256 "$out/$exe" | cut -c1-64)
fi
echo "fojo-helper $target from fojo-sock $commit: $sum"
echo "- $target: fojo-helper from fojo-sock \`$commit\`, sha256 \`$sum\`" >> "$summary"
