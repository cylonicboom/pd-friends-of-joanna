# dossier keys

Two ed25519 keys sign release dossiers (see `tools/ci/dossier.py` and
`.github/workflows/promote.yml`): **stable** for full releases, **test** for
pre-releases. Separate keys, so a leaked test key cannot vouch for a stable
build.

This folder holds only the public halves, `stable.pub` and `test.pub`.
promote.yml checks every signature it makes against them before uploading.
The private halves live in two places and nowhere else: the repository
secrets `FOJO_DOSSIER_KEY_STABLE` / `FOJO_DOSSIER_KEY_TEST`, and your own
backup, kept with the auth service's signing key.

## Making them

On your own machine, not in CI and not in a chat:

```sh
openssl genpkey -algorithm ed25519 -out fojo-dossier-stable.pem
openssl pkey -in fojo-dossier-stable.pem -pubout -out tools/ci/dossier-keys/stable.pub
openssl genpkey -algorithm ed25519 -out fojo-dossier-test.pem
openssl pkey -in fojo-dossier-test.pem -pubout -out tools/ci/dossier-keys/test.pub
```

Then paste each `.pem` whole (BEGIN and END lines included) into its secret
under Settings > Secrets and variables > Actions, commit the two `.pub`
files, and move the `.pem` files to the backup.

Until a secret exists, promote still works: the manifests go out unsigned,
the run warns, and the run summary's signature column says `unsigned`. The
updater will not trust an unsigned bundle.

## Adding a release to a channel index

promote.yml leaves `foj-<tag>-dossier.json` (and `.sig`) on the release: the
index entries for its bundles. The channel index the helper reads lives on
ezra.onl. Adding a release to it, by hand for now:

```sh
d=tools/ci/dossier.py
python3 $d verify foj-<tag>-dossier.json --pub tools/ci/dossier-keys/<channel>.pub
python3 $d index <channel>.json --from <channel>.json foj-<tag>-dossier.json
python3 $d sign <channel>.json --key fojo-dossier-<channel>.pem
python3 $d verify <channel>.json --pub tools/ci/dossier-keys/<channel>.pub
```

`index` never drops an id, so every build ever listed stays fetchable.
Publishing `<channel>.json` and `<channel>.json.sig` to ezra.onl is yours.
