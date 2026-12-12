#!/usr/bin/env python3
"""dossier.py - a release's manifest, its bundle id, and the signed index.

A bundle is one playable folder as CI builds it (foj-<arch>-<os>: the binary
beside data/). Its manifest lists every file in it with size and sha256, in a
fixed byte form, so the same folder always gives the same bytes. The bundle
id is the sha256 of those bytes. Nothing else names a build.

    dossier.py manifest <dir> --label <tag> --commit <sha> --platform <p> [-o FILE]
        write the manifest (default <dir>/manifest.json), print the bundle id.
        manifest.json and manifest.sig at the top of <dir> are never listed,
        so the manifest can ship inside the bundle it describes.
    dossier.py id <manifest>
        print the bundle id of a manifest file.
    dossier.py check <dir> [<manifest>]
        every listed file is present with its size and hash, and nothing
        unlisted is there. Exit 1 and name each difference otherwise.
    dossier.py entry <manifest> <archive> --url <url> [-o FILE]
        one index entry: the bundle id, its label and platform, and where
        the archive lives, with the archive's own size and sha256.
    dossier.py index <out> [--from <index>] <entry or index>...
        add entries to an index (a fresh one without --from). An argument
        may be one entry or a whole index, such as a release's
        foj-<tag>-dossier.json. An id already there is kept as it was;
        nothing is ever dropped.
    dossier.py modhash <dir>
    dossier.py modhash <manifest> --folder data/mods/<name>
        a mod folder's hash, from its files or from a bundle manifest's
        rows for that folder (the same answer when nothing changed).
    dossier.py modset <name>=<modhash>...
        the mod set id of those mods, in that order (roster order).
    dossier.py pubhex <pem>
        an ed25519 public key as the 64 hex digits pd compiles in
        (port/include/net/netbuildkeys.h).
    dossier.py sign <file> --key <pem>        write <file>.sig
    dossier.py verify <file> --pub <pem> [--sig <sig>]
        exit 0 only when the signature checks out against that public key.

Signatures are ed25519 over the exact file bytes, made and checked with the
openssl command line (3.0 or newer, which every GitHub runner has), written
as one line of base64 - 64 bytes once decoded, so anything holding an
ed25519 verifier (the helper's, pd's vendored monocypher) can check them.

The mod hash and the mod set id are what pd advertises beside the bundle id
(port/include/net/netbuild.h says the exact bytes; pd's side is
port/src/net/netbuildid.c, and tools/ci/nettest-romfree checks that the two
agree):

    mod hash    sha256 of "fojo-mod/1\n" then, per file under the folder
                sorted by path bytes: path NUL size NUL sha256-hex "\n".
                Names starting with '.' are skipped, symlinks followed.
    mod set id  sha256 of "fojo-modset/1\n" then, per mod in roster order:
                lowercased folder name NUL mod-hash-hex "\n".

Channel is deliberately not in the manifest: promoting a test build to
stable must not change its id. Which index lists a bundle says its channel.

Python 3 standard library only.
"""

import argparse
import base64
import hashlib
import json
import os
import stat
import subprocess
import sys
import tempfile

FORMAT = "fojo-dossier/1"
INDEX_FORMAT = "fojo-dossier-index/1"
SELF_NAMES = ("manifest.json", "manifest.sig")


def die(msg):
	print(f"dossier: {msg}", file=sys.stderr)
	sys.exit(1)


def canonical(obj):
	# sorted keys, no spaces, ascii only: the same object is always the same bytes
	return (json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=True) + "\n").encode("ascii")


def sha256_file(path):
	h = hashlib.sha256()
	with open(path, "rb") as f:
		for chunk in iter(lambda: f.read(1 << 20), b""):
			h.update(chunk)
	return h.hexdigest()


def walk(root):
	"""Every regular file under root as (posix relative path, abs path, lstat)."""
	out = []
	for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
		dirnames.sort()
		for d in dirnames:
			if os.path.islink(os.path.join(dirpath, d)):
				die(f"{os.path.join(dirpath, d)} is a symlink; a bundle holds plain files only")
		for name in filenames:
			full = os.path.join(dirpath, name)
			rel = os.path.relpath(full, root).replace(os.sep, "/")
			if rel in SELF_NAMES:
				continue
			st = os.lstat(full)
			if stat.S_ISLNK(st.st_mode):
				die(f"{full} is a symlink; a bundle holds plain files only")
			if not stat.S_ISREG(st.st_mode):
				die(f"{full} is not a regular file")
			out.append((rel, full, st))
	out.sort(key=lambda t: t[0].encode("utf-8"))
	return out


def file_rows(root):
	rows = []
	for rel, full, st in walk(root):
		row = {"path": rel, "size": st.st_size, "sha256": sha256_file(full)}
		if st.st_mode & 0o111:
			row["exec"] = True
		rows.append(row)
	return rows


def read_manifest(path):
	with open(path, "rb") as f:
		raw = f.read()
	try:
		obj = json.loads(raw)
	except ValueError as e:
		die(f"{path}: not json ({e})")
	if obj.get("format") != FORMAT:
		die(f"{path}: format is {obj.get('format')!r}, expected {FORMAT!r}")
	if canonical(obj) != raw:
		die(f"{path}: not in canonical form, so its id would not be stable")
	return raw, obj


def bundle_id(raw):
	return hashlib.sha256(raw).hexdigest()


def cmd_manifest(a):
	if not os.path.isdir(a.dir):
		die(f"{a.dir} is not a folder")
	files = file_rows(a.dir)
	if not files:
		die(f"{a.dir} has no files")
	obj = {
		"format": FORMAT,
		"label": a.label,
		"commit": a.commit,
		"platform": a.platform,
		"files": files,
	}
	raw = canonical(obj)
	out = a.o or os.path.join(a.dir, "manifest.json")
	with open(out, "wb") as f:
		f.write(raw)
	print(bundle_id(raw))


def cmd_id(a):
	raw, _ = read_manifest(a.manifest)
	print(bundle_id(raw))


def cmd_check(a):
	path = a.manifest or os.path.join(a.dir, "manifest.json")
	_, obj = read_manifest(path)
	want = {r["path"]: r for r in obj["files"]}
	have = {r["path"]: r for r in file_rows(a.dir)}
	bad = 0
	for p in sorted(want):
		w, h = want[p], have.get(p)
		if h is None:
			print(f"missing  {p}")
			bad += 1
		elif (w["size"], w["sha256"]) != (h["size"], h["sha256"]):
			print(f"changed  {p}")
			bad += 1
		elif w.get("exec", False) != h.get("exec", False):
			print(f"mode     {p}")
			bad += 1
	for p in sorted(set(have) - set(want)):
		print(f"extra    {p}")
		bad += 1
	if bad:
		die(f"{a.dir} does not match {path}: {bad} difference{'s' if bad != 1 else ''}")
	print(f"ok {len(want)} files")


def cmd_entry(a):
	raw, obj = read_manifest(a.manifest)
	entry = {
		"id": bundle_id(raw),
		"label": obj["label"],
		"commit": obj["commit"],
		"platform": obj["platform"],
		"archive": {
			"name": os.path.basename(a.archive),
			"url": a.url,
			"size": os.path.getsize(a.archive),
			"sha256": sha256_file(a.archive),
		},
		"manifest_url": a.manifest_url or "",
	}
	data = canonical(entry)
	if a.o:
		with open(a.o, "wb") as f:
			f.write(data)
	else:
		sys.stdout.buffer.write(data)


def cmd_index(a):
	if a.frm:
		with open(a.frm, "rb") as f:
			idx = json.loads(f.read())
		if idx.get("format") != INDEX_FORMAT:
			die(f"{a.frm}: format is {idx.get('format')!r}, expected {INDEX_FORMAT!r}")
	else:
		idx = {"format": INDEX_FORMAT, "bundles": []}
	known = {b["id"] for b in idx["bundles"]}
	added = 0
	new = []
	for path in a.entries:
		with open(path, "rb") as f:
			obj = json.loads(f.read())
		# an entry, or a whole index (a release's foj-<tag>-dossier.json)
		new.extend(obj["bundles"] if obj.get("format") == INDEX_FORMAT else [obj])
	for e in new:
		if e["id"] in known:
			print(f"kept     {e['id'][:12]} {e['label']} {e['platform']} (already listed)")
			continue
		idx["bundles"].append(e)
		known.add(e["id"])
		added += 1
		print(f"added    {e['id'][:12]} {e['label']} {e['platform']}")
	# order by label then platform so a diff of two indexes reads well; ids decide nothing here
	idx["bundles"].sort(key=lambda b: (b["label"], b["platform"], b["id"]))
	with open(a.out, "wb") as f:
		f.write(canonical(idx))
	print(f"{a.out}: {len(idx['bundles'])} bundles, {added} new")


MOD_DEPTH = 24  # pd's walk gives up past this many folders deep (a symlink loop)


def mod_rows(root):
	"""(path bytes, size, sha256 hex) for every file a mod hash covers."""
	rows = []

	def walk(rel, depth):
		if depth > MOD_DEPTH:
			die(f"{root}: more than {MOD_DEPTH} folders deep (a symlink loop?)")
		here = os.path.join(root, rel) if rel else root
		for name in os.listdir(here):
			if name.startswith("."):
				continue
			sub = f"{rel}/{name}" if rel else name
			full = os.path.join(root, sub)
			try:
				st = os.stat(full)
			except OSError:
				continue  # a dangling link
			if stat.S_ISDIR(st.st_mode):
				walk(sub, depth + 1)
			elif stat.S_ISREG(st.st_mode):
				rows.append((sub.encode("utf-8", "surrogateescape"), st.st_size, sha256_file(full)))

	walk("", 0)
	return rows


def mod_hash(rows):
	h = hashlib.sha256(b"fojo-mod/1\n")
	for path, size, digest in sorted(rows, key=lambda r: r[0]):
		h.update(path + b"\0" + str(size).encode("ascii") + b"\0" + digest.encode("ascii") + b"\n")
	return h.hexdigest()


def cmd_modhash(a):
	if a.folder is None:
		if not os.path.isdir(a.path):
			die(f"{a.path} is not a folder")
		print(mod_hash(mod_rows(a.path)))
		return
	_, obj = read_manifest(a.path)
	prefix = a.folder.strip("/") + "/"
	rows = []
	for r in obj["files"]:
		if not r["path"].startswith(prefix):
			continue
		rel = r["path"][len(prefix):]
		if any(part.startswith(".") for part in rel.split("/")):
			continue
		rows.append((rel.encode("utf-8"), r["size"], r["sha256"]))
	if not rows:
		die(f"{a.path} lists nothing under {prefix}")
	print(mod_hash(rows))


def cmd_modset(a):
	h = hashlib.sha256(b"fojo-modset/1\n")
	for arg in a.mods:
		name, sep, digest = arg.rpartition("=")
		if not sep or not name or len(digest) != 64 or any(c not in "0123456789abcdef" for c in digest):
			die(f"{arg}: expected <folder>=<64 lowercase hex digits>")
		h.update(name.lower().encode("utf-8") + b"\0" + digest.encode("ascii") + b"\n")
	print(h.hexdigest())


ED25519_SPKI = bytes.fromhex("302a300506032b6570032100")


def cmd_pubhex(a):
	with open(a.pem, "r", encoding="ascii") as f:
		lines = [l.strip() for l in f if l.strip() and not l.startswith("-----")]
	try:
		der = base64.b64decode("".join(lines), validate=True)
	except ValueError as e:
		die(f"{a.pem}: not a PEM key ({e})")
	if len(der) != 44 or not der.startswith(ED25519_SPKI):
		die(f"{a.pem}: not an ed25519 public key")
	print(der[12:].hex())


def openssl(args, **kw):
	try:
		return subprocess.run(["openssl", *args], check=False, capture_output=True, **kw)
	except FileNotFoundError:
		die("openssl is not on PATH")


def cmd_sign(a):
	with tempfile.TemporaryDirectory() as td:
		raw_sig = os.path.join(td, "sig")
		r = openssl(["pkeyutl", "-sign", "-inkey", a.key, "-rawin", "-in", a.file, "-out", raw_sig])
		if r.returncode != 0:
			die(f"openssl could not sign {a.file}: {r.stderr.decode(errors='replace').strip()}")
		with open(raw_sig, "rb") as f:
			sig = f.read()
	if len(sig) != 64:
		die(f"signature is {len(sig)} bytes, not 64: is {a.key} an ed25519 key?")
	out = a.o or a.file + ".sig"
	with open(out, "wb") as f:
		f.write(base64.b64encode(sig) + b"\n")
	print(f"signed {a.file} -> {out}")


def cmd_verify(a):
	sigpath = a.sig or a.file + ".sig"
	try:
		with open(sigpath, "rb") as f:
			sig = base64.b64decode(f.read().strip(), validate=True)
	except (OSError, ValueError) as e:
		die(f"{sigpath}: unreadable signature ({e})")
	if len(sig) != 64:
		die(f"{sigpath}: signature is {len(sig)} bytes, not 64")
	with tempfile.TemporaryDirectory() as td:
		raw_sig = os.path.join(td, "sig")
		with open(raw_sig, "wb") as f:
			f.write(sig)
		r = openssl(["pkeyutl", "-verify", "-pubin", "-inkey", a.pub, "-rawin", "-in", a.file, "-sigfile", raw_sig])
	if r.returncode != 0:
		die(f"{a.file}: signature does not verify against {a.pub}")
	print(f"verified {a.file}")


def main():
	p = argparse.ArgumentParser(prog="dossier.py", description=__doc__.split("\n\n")[0])
	sub = p.add_subparsers(dest="cmd", required=True)

	s = sub.add_parser("manifest")
	s.add_argument("dir")
	s.add_argument("--label", required=True)
	s.add_argument("--commit", required=True)
	s.add_argument("--platform", required=True)
	s.add_argument("-o")
	s.set_defaults(fn=cmd_manifest)

	s = sub.add_parser("id")
	s.add_argument("manifest")
	s.set_defaults(fn=cmd_id)

	s = sub.add_parser("check")
	s.add_argument("dir")
	s.add_argument("manifest", nargs="?")
	s.set_defaults(fn=cmd_check)

	s = sub.add_parser("entry")
	s.add_argument("manifest")
	s.add_argument("archive")
	s.add_argument("--url", required=True)
	s.add_argument("--manifest-url")
	s.add_argument("-o")
	s.set_defaults(fn=cmd_entry)

	s = sub.add_parser("index")
	s.add_argument("out")
	s.add_argument("--from", dest="frm")
	s.add_argument("entries", nargs="*")
	s.set_defaults(fn=cmd_index)

	s = sub.add_parser("modhash")
	s.add_argument("path")
	s.add_argument("--folder")
	s.set_defaults(fn=cmd_modhash)

	s = sub.add_parser("modset")
	s.add_argument("mods", nargs="*")
	s.set_defaults(fn=cmd_modset)

	s = sub.add_parser("pubhex")
	s.add_argument("pem")
	s.set_defaults(fn=cmd_pubhex)

	s = sub.add_parser("sign")
	s.add_argument("file")
	s.add_argument("--key", required=True)
	s.add_argument("-o")
	s.set_defaults(fn=cmd_sign)

	s = sub.add_parser("verify")
	s.add_argument("file")
	s.add_argument("--pub", required=True)
	s.add_argument("--sig")
	s.set_defaults(fn=cmd_verify)

	a = p.parse_args()
	a.fn(a)


if __name__ == "__main__":
	main()
