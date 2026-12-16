#!/bin/sh
# fetch.sh <repo> <release-tag or ""> <rust-target> <out-dir> <optional: true|false>
#
# Download fojo-helper-<target> from a pd-sock release, check it against the
# release's SHA256SUMS and copy it into <out-dir> as fojo-helper (.exe for
# windows), with the release and the sha256 in the run summary. gh reads
# GH_TOKEN from the environment.
set -u

repo=$1 tag=$2 target=$3 out=$4 optional=$5
summary=${GITHUB_STEP_SUMMARY:-/dev/null}

case "$target" in
    *-windows-*) exe=fojo-helper.exe ;;
    *)           exe=fojo-helper ;;
esac
asset="fojo-helper-$target${exe#fojo-helper}"

fail() {
    if [ "$optional" = true ]; then
        echo "::warning::no fojo-helper for $target ($1); the artifact goes out without it"
        echo "- $target: **no fojo-helper** ($1)" >> "$summary"
        exit 0
    fi
    echo "::error::no fojo-helper for $target ($1)"
    echo "- $target: **no fojo-helper** ($1)" >> "$summary"
    exit 1
}

sha256() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | cut -c1-64
    else
        shasum -a 256 "$1" | cut -c1-64
    fi
}

# gh takes no tag as "the latest release"
if [ -n "$tag" ]; then set -- "$tag"; else set --; fi
tag=$(gh release view "$@" --repo "$repo" --json tagName --jq .tagName) ||
    fail "couldn't read a release of $repo; if it's private, set the PD_SOCK_TOKEN secret"

tmp=$(mktemp -d)
gh release download "$tag" --repo "$repo" --dir "$tmp" \
    --pattern "$asset" --pattern SHA256SUMS ||
    fail "$repo $tag has no $asset or no SHA256SUMS"

want=$(awk -v a="$asset" '$2 == a || $2 == "*" a { print $1 }' "$tmp/SHA256SUMS")
got=$(sha256 "$tmp/$asset")
[ -n "$want" ] || fail "$repo $tag's SHA256SUMS doesn't list $asset"
[ "$want" = "$got" ] || fail "$asset from $repo $tag doesn't match SHA256SUMS"

mkdir -p "$out"
cp "$tmp/$asset" "$out/$exe"
chmod +x "$out/$exe"
rm -rf "$tmp"
echo "fojo-helper $target from $repo $tag: $got"
echo "- $target: fojo-helper from $repo \`$tag\`, sha256 \`$got\`" >> "$summary"
