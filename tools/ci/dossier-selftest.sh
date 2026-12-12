#!/bin/sh
# dossier-selftest.sh - what tools/ci/dossier.py promises, checked.
#
#   sh tools/ci/dossier-selftest.sh
#
# Needs python3 and openssl 3. Makes a throwaway key and a toy bundle in a
# temp folder; touches nothing else. promote.yml runs this before it writes
# a release's dossier.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
d="python3 $here/dossier.py"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
fails=0

ok()   { echo "ok   $1"; }
fail() { echo "FAIL $1"; fails=$((fails + 1)); }

mkdir -p "$t/b/data/mods/x"
printf 'pd\n' > "$t/b/pd"; chmod +x "$t/b/pd"
printf 'cfg\n' > "$t/b/data/mods/x/modconfig.txt"
printf 'rom bits\n' > "$t/b/data/readme.txt"

id1=$($d manifest "$t/b" --label v0 --commit abc --platform x86_64-linux)
id2=$($d manifest "$t/b" --label v0 --commit abc --platform x86_64-linux)
[ "$id1" = "$id2" ] && ok "the same folder gives the same id twice" || fail "id changed between two runs ($id1 / $id2)"

[ "$($d id "$t/b/manifest.json")" = "$id1" ] && ok "id reads back from the manifest" || fail "id does not read back"

grep -q '"manifest.json"' "$t/b/manifest.json" && fail "the manifest lists itself" || ok "the manifest does not list itself"

$d check "$t/b" >/dev/null 2>&1 && ok "an untouched bundle checks clean" || fail "an untouched bundle fails its check"

cp "$t/b/manifest.json" "$t/m0.json"
printf 'cfg changed\n' > "$t/b/data/mods/x/modconfig.txt"
$d check "$t/b" "$t/m0.json" >/dev/null 2>&1 && fail "a changed file still checks clean" || ok "a changed file fails the check"
id3=$($d manifest "$t/b" --label v0 --commit abc --platform x86_64-linux)
[ "$id3" != "$id1" ] && ok "a changed file changes the id" || fail "a changed file kept the id"

chmod -x "$t/b/pd"
$d check "$t/b" >/dev/null 2>&1 && fail "a lost exec bit still checks clean" || ok "a lost exec bit fails the check"
chmod +x "$t/b/pd"

printf 'x\n' > "$t/b/stray"
$d check "$t/b" >/dev/null 2>&1 && fail "an extra file still checks clean" || ok "an extra file fails the check"
mv "$t/b/stray" "$t/stray"

ln -s pd "$t/b/link"
$d manifest "$t/b" --label v0 --commit abc --platform x86_64-linux >/dev/null 2>&1 && fail "a symlink was listed" || ok "a symlink is refused"
mv "$t/b/link" "$t/link"

openssl genpkey -algorithm ed25519 -out "$t/k.pem" 2>/dev/null
openssl pkey -in "$t/k.pem" -pubout -out "$t/k.pub" 2>/dev/null
openssl genpkey -algorithm ed25519 -out "$t/other.pem" 2>/dev/null
openssl pkey -in "$t/other.pem" -pubout -out "$t/other.pub" 2>/dev/null

$d sign "$t/b/manifest.json" --key "$t/k.pem" -o "$t/b/manifest.sig" >/dev/null
$d verify "$t/b/manifest.json" --pub "$t/k.pub" --sig "$t/b/manifest.sig" >/dev/null 2>&1 && ok "a good signature verifies" || fail "a good signature is refused"
$d verify "$t/b/manifest.json" --pub "$t/other.pub" --sig "$t/b/manifest.sig" >/dev/null 2>&1 && fail "the wrong key verifies" || ok "the wrong key is refused"
cp "$t/b/manifest.json" "$t/m1.json"
sed 's/"v0"/"v1"/' "$t/m1.json" > "$t/m2.json"
$d verify "$t/m2.json" --pub "$t/k.pub" --sig "$t/b/manifest.sig" >/dev/null 2>&1 && fail "an edited manifest verifies" || ok "an edited manifest is refused"
[ "$(tr -d '\n' < "$t/b/manifest.sig" | base64 -d | wc -c)" -eq 64 ] && ok "the signature is 64 raw bytes" || fail "the signature is not 64 bytes"

$d check "$t/b" >/dev/null 2>&1 && ok "manifest.sig beside the manifest is not an extra file" || fail "manifest.sig counts as an extra file"

tar czf "$t/b.tar.gz" -C "$t" b
$d entry "$t/b/manifest.json" "$t/b.tar.gz" --url https://example.invalid/b.tar.gz -o "$t/e1.json"
$d index "$t/i.json" "$t/e1.json" >/dev/null
$d index "$t/i2.json" --from "$t/i.json" "$t/e1.json" >/dev/null
n=$(python3 -c 'import json,sys; print(len(json.load(open(sys.argv[1]))["bundles"]))' "$t/i2.json")
[ "$n" = 1 ] && ok "adding a listed id again keeps one entry" || fail "the index holds $n entries for one id"
cmp -s "$t/i.json" "$t/i2.json" && ok "re-adding changes no bytes" || fail "re-adding changed the index bytes"

mkdir -p "$t/c"; printf 'other\n' > "$t/c/pd.exe"
$d manifest "$t/c" --label v1 --commit def --platform x86_64-windows >/dev/null
zip_or_tar="$t/c.tar.gz"; tar czf "$zip_or_tar" -C "$t" c
$d entry "$t/c/manifest.json" "$zip_or_tar" --url https://example.invalid/c.tar.gz -o "$t/e2.json"
$d index "$t/rel.json" "$t/e2.json" >/dev/null
$d index "$t/i3.json" --from "$t/i.json" "$t/rel.json" >/dev/null
n=$(python3 -c 'import json,sys; print(len(json.load(open(sys.argv[1]))["bundles"]))' "$t/i3.json")
[ "$n" = 2 ] && ok "a release's index merges into a channel index" || fail "merging a release's index left $n entries, not 2"

$d sign "$t/i.json" --key "$t/k.pem" >/dev/null
printf ' ' >> "$t/i.json"
$d verify "$t/i.json" --pub "$t/k.pub" >/dev/null 2>&1 && fail "an index with a byte added verifies" || ok "an index with a byte added is refused"

# the mod hash and the mod set id (what pd advertises; port/src/net/netbuildid.c)
mkdir -p "$t/m/sub"
printf 'cfg\n' > "$t/m/modconfig.txt"; printf 'deep\n' > "$t/m/sub/f.bin"
h1=$($d modhash "$t/m")
printf 'junk' > "$t/m/.DS_Store"; mkdir -p "$t/m/.git"; printf 'x' > "$t/m/.git/HEAD"
[ "$($d modhash "$t/m")" = "$h1" ] && ok "hidden files do not change a mod hash" || fail "a .DS_Store changed the mod hash"
printf 'cfg!\n' > "$t/m/modconfig.txt"
[ "$($d modhash "$t/m")" != "$h1" ] && ok "a changed file changes the mod hash" || fail "a changed file kept the mod hash"
printf 'cfg\n' > "$t/m/modconfig.txt"
mv "$t/m/sub/f.bin" "$t/m/f.bin"
[ "$($d modhash "$t/m")" != "$h1" ] && ok "a moved file changes the mod hash" || fail "a moved file kept the mod hash"
mv "$t/m/f.bin" "$t/m/sub/f.bin"
mkdir -p "$t/bm/data/mods"; cp -R "$t/m" "$t/bm/data/mods/mx"; rm -rf "$t/bm/data/mods/mx/.git" "$t/bm/data/mods/mx/.DS_Store"
$d manifest "$t/bm" --label v0 --commit abc --platform x86_64-linux >/dev/null
[ "$($d modhash "$t/bm/manifest.json" --folder data/mods/mx)" = "$h1" ] && ok "a mod hash works out the same from a bundle manifest" || fail "the manifest's rows give another mod hash"
a=$(printf '%064d' 1); b=$(printf '%064d' 2)
s1=$($d modset one=$a two=$b); s2=$($d modset two=$b one=$a); s3=$($d modset ONE=$a two=$b)
[ "$s1" != "$s2" ] && ok "roster order changes the mod set id" || fail "the mod set id ignores order"
[ "$s1" = "$s3" ] && ok "the folder's case does not" || fail "the folder's case changed the mod set id"
[ "$($d pubhex "$t/k.pub" | wc -c)" -eq 65 ] && ok "a public key prints as 64 hex digits" || fail "pubhex did not print 64 hex digits"

# every .pub in dossier-keys/ is the key pd compiles in
keys="$here/../../port/include/net/netbuildkeys.h"
for ch in stable test; do
	pub="$here/dossier-keys/$ch.pub"
	upper=$(echo "$ch" | tr a-z A-Z)
	want=""
	[ -f "$pub" ] && want=$($d pubhex "$pub")
	have=$(sed -n "s/^#define NETBUILD_KEY_$upper *\"\([0-9a-f]*\)\"/\1/p" "$keys")
	[ "$want" = "$have" ] && ok "pd's $ch key matches dossier-keys/$ch.pub" || fail "netbuildkeys.h's $ch key is '$have' but dossier-keys/$ch.pub says '$want'"
done

if [ "$fails" -ne 0 ]; then
	echo "$fails check(s) failed"
	exit 1
fi
echo "all dossier checks pass"
