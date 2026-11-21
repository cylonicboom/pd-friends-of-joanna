#!/usr/bin/env python3
"""tools/skinmatch/gen.py — skin-match sidecars for every human head and body
that has none yet.

  gen.py bodies [--write]     masks (<tex>.skin.png) for untagged human bodies
  gen.py bodies --fill        ... and, on hand-tagged bodies, for skin textures that
                              have no sidecar yet (existing files are never touched)
  gen.py heads  [--write]     tag points (<tex>.skin.json) for untagged human heads
  gen.py sheets               review sheets of everything generated
  gen.py inventory            what the roster holds and what is tagged

A model that already has ANY .skin.* file is tagged and is never touched.
Without --write nothing is written into basedir; the proposal goes to the
cache only. Skedar, Maians, robots and bodies that carry their own head are
skipped (the engine never matches them).

Body textures are labelled per texture in labels.json (reviewed by eye, see
its _doc). Head tags come from segment.pick_tags.

Needs numpy and Pillow, and `pdt` for the first texture dump (--pdt).
"""
import argparse, json, os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import smlib as S, color as K, segment as G

HERE = os.path.dirname(os.path.abspath(__file__))
LABELS = json.load(open(os.path.join(HERE, "labels.json")))["labels"]
BODY_JSON = '{"garments":{"1":{"nudge":0},"2":{"nudge":0},"3":{"nudge":0},"4":{"nudge":0}},"strength":1,"detail":0.5}\n'

MANIFEST = os.path.join(HERE, "generated.json")
_man = json.load(open(MANIFEST))["files"] if os.path.isfile(MANIFEST) else {}

def _md5(p):
    import hashlib
    return hashlib.md5(open(p, "rb").read()).hexdigest()

def hand_tagged(e):
    """True when the model has a sidecar this tool did not write, or one it
    wrote that has been edited since. Those models are never touched."""
    d = S.sidecar_dir(e)
    for f in S.existing_sidecars(e):
        rel = os.path.relpath(os.path.join(d, f), S.REPO)
        if _man.get(rel) != _md5(os.path.join(d, f)):
            return True
    return False

def record(path):
    _man[os.path.relpath(path, S.REPO)] = _md5(path)

def save_manifest():
    doc = json.load(open(MANIFEST)) if os.path.isfile(MANIFEST) else {"_doc": ""}
    doc["files"] = dict(sorted(_man.items()))
    json.dump(doc, open(MANIFEST, "w"), indent=0)

def retire_stale(e, keep):
    """Drop sidecars this tool wrote earlier for a model and is not writing
    now (a head whose pick moved to another texture would otherwise carry two
    tag files, and the engine takes whichever it scans first)."""
    d = S.sidecar_dir(e)
    for f in S.existing_sidecars(e):
        p = os.path.join(d, f)
        rel = os.path.relpath(p, S.REPO)
        if f in keep or rel not in _man:
            continue
        try:
            os.remove(p)
        except OSError:
            # a mount that will not unlink: park it where the scan cannot see it
            bin_ = os.path.join(S.REPO, "_to_delete", "skinmatch", os.path.basename(d))
            os.makedirs(bin_, exist_ok=True)
            os.replace(p, os.path.join(bin_, f))
        del _man[rel]

def roster():
    return S.vanilla_roster() + S.mod_roster()

def load_tex(cache, e, texid):
    p, flip, origin = S.texture_path(cache, e, texid, None)
    if not p:
        return None, None
    a = np.array(Image.open(p).convert("RGB"))
    if flip:
        a = a[::-1]
    key = os.path.basename(os.path.dirname(p)).replace("tex_", "").replace("mod_", "") + ":%04x" % texid
    if origin == "ext_tex":
        key = e["file"] + ":%04x" % texid
    return a, key

def want_body(e):
    return not S.is_head(e) and S.is_human(e) and not e["hasownhead"]

# Human heads with no honest skin to sample: a skull mask, a face that is
# mostly white beard, a head whose only skin-coloured texture is its hair, a
# stylised grey face. Left untagged (so unmatched) until someone tags them by
# hand in the panel.
HEAD_SKIP = ("baronsamedi2", "santa", "mrblonde", "mrx")

def want_head(e):
    if any(s in e["file"].lower() for s in HEAD_SKIP):
        return False
    return S.is_head(e) and S.is_human(e)

def body_masks(cache, e):
    """{texid: (rgb, mask)} for one body, and the labels that decided it."""
    raw, _ = S.model_bytes(e)
    if raw is None:
        return None   # its ROM or mod file is not in this tree: leave it alone
    texs = []
    for texid, w, h in S.model_textures(raw):
        a, key = load_tex(cache, e, texid)
        if a is None:
            continue
        texs.append((texid, a, LABELS.get(key, "unseen")))
    out = {}
    anchors = []
    for texid, a, lab in texs:
        if lab == "all":
            m = np.ones(a.shape[:2], bool)
        elif lab == "auto":
            m = G.skin_mask(a)
        elif lab == "fg":
            m = K.srgb8_to_oklab(a)[..., 0] > 0.24
            m = G.erode(G.dilate(m, False), True) | m
        else:
            continue
        if m.sum() < 6:
            continue
        out[texid] = (a, m)
        ab = K.srgb8_to_oklab(a)[m]
        anchors.append((np.median(ab[:, 1]), np.median(ab[:, 2]), m.sum()))
    if anchors:
        wsum = sum(n for _, _, n in anchors)
        anchor = (sum(a_ * n for a_, _, n in anchors) / wsum, sum(b_ * n for _, b_, n in anchors) / wsum)
        for texid, a, lab in texs:
            if lab == "refine":
                m = G.skin_mask(a, anchor=anchor, tol=0.04)
                if m.sum() >= 6:
                    out[texid] = (a, m)
    return out

def write_mask(path, m):
    h, w = m.shape
    px = np.zeros((h, w, 4), np.uint8)
    px[..., 0] = m * 255
    px[..., 3] = 255
    Image.fromarray(px[::-1]).save(path)   # sidecars are stored bottom-up

def head_tags(cache, e):
    """(texid, rgb, tags, core) for the head texture that shows the most face."""
    raw, _ = S.model_bytes(e)
    if raw is None:
        return "missing"   # its ROM or mod file is not in this tree: leave it alone
    best = None
    for texid, w, h in S.model_textures(raw):
        a, key = load_tex(cache, e, texid)
        if a is None or a.shape[0] < 16 or a.shape[1] < 16:
            continue
        sym = G.frontness(a)
        eyes = G.eyes(a)
        front = eyes >= 0.1 and sym > 0.5
        tags, core = G.pick_tags(a, front=front)
        if len(tags) < 2:
            continue
        # a flat fill last (no range in it to tag); a texture with a pair of
        # eyes in it first, the more symmetric the better; otherwise the most
        # smooth skin
        flat = K.srgb8_to_oklab(a)[..., 0].std() < 0.03
        if flat:
            score = (-1, float(core.sum()))
        elif eyes >= 0.1:
            score = (2, eyes * (0.3 + sym))
        else:
            score = (0, float(core.sum()) * (0.2 + sym))
        if best is None or score > best[0]:
            best = (score, texid, a, tags, core, score[0] == 2)
    return best[1:] if best else None

def cmd_bodies(a):
    n = nmask = 0
    report = []
    for e in roster():
        if not want_body(e):
            continue
        if hand_tagged(e):
            if not a.fill:
                report.append((e, "tagged", 0))
                continue
            # --fill: a hand-tagged body keeps every file it has; it only GAINS
            # masks for skin textures that have no sidecar at all. A body
            # masked on one hand texture out of five matches on that one and
            # stays its own colour on the other four.
            masks = body_masks(a.cache, e)
            d = S.sidecar_dir(e)
            have = {f[:4] for f in S.existing_sidecars(e)}
            add = {t: v for t, v in (masks or {}).items() if "%04x" % t not in have}
            report.append((e, "filled" if add else "tagged", len(add)))
            if add:
                n += 1
                nmask += len(add)
            if a.write:
                for texid, (rgb, m) in add.items():
                    for name, put in (("%04x.skin.png" % texid, lambda p: write_mask(p, m)),
                                      ("%04x.skin.json" % texid, lambda p: open(p, "w").write(BODY_JSON))):
                        put(os.path.join(d, name))
                        record(os.path.join(d, name))
            continue
        masks = body_masks(a.cache, e)
        if masks is None:
            report.append((e, "source missing", 0))
            continue
        report.append((e, "generated" if masks else "no skin found", len(masks)))
        if not masks:
            continue
        n += 1
        nmask += len(masks)
        if a.write:
            d = S.sidecar_dir(e)
            os.makedirs(d, exist_ok=True)
            retire_stale(e, {"%04x.skin.%s" % (t, x) for t in masks for x in ("png", "json")})
            for texid, (rgb, m) in masks.items():
                for name, put in (("%04x.skin.png" % texid, lambda p: write_mask(p, m)),
                                  ("%04x.skin.json" % texid, lambda p: open(p, "w").write(BODY_JSON))):
                    put(os.path.join(d, name))
                    record(os.path.join(d, name))
    for e, what, k in report:
        print("%-28s %-34s %-14s %d" % (e["mod"] or "vanilla", e["file"], what, k))
    if a.write:
        save_manifest()
    print("%d bodies, %d masks%s" % (n, nmask, "" if a.write else "  (dry run, --write to save)"))

def cmd_heads(a):
    n = 0
    for e in roster():
        if not want_head(e):
            continue
        if hand_tagged(e):
            print("%-28s %-34s tagged" % (e["mod"] or "vanilla", e["file"]))
            continue
        r = head_tags(a.cache, e)
        if r == "missing":
            print("%-28s %-34s source missing" % (e["mod"] or "vanilla", e["file"]))
            continue
        if not r:
            print("%-28s %-34s no face found" % (e["mod"] or "vanilla", e["file"]))
            if a.write:
                retire_stale(e, set())
            continue
        texid, rgb, tags, core, front = r
        n += 1
        print("%-28s %-34s %04x %-5s %s" % (e["mod"] or "vanilla", e["file"], texid, "front" if front else "SIDE", tags))
        if a.write:
            d = S.sidecar_dir(e)
            os.makedirs(d, exist_ok=True)
            p = os.path.join(d, "%04x.skin.json" % texid)
            retire_stale(e, {"%04x.skin.json" % texid})
            with open(p, "w") as f:
                f.write('{"tags":[%s],"nudge":[0,0]}\n' % ",".join('{"x":%d,"y":%d,"r":%d}' % t for t in tags))
            record(p)
    if a.write:
        save_manifest()
    print("%d heads%s" % (n, "" if a.write else "  (dry run, --write to save)"))

def cmd_inventory(a):
    for e in roster():
        kind = "head" if S.is_head(e) else "body"
        why = "" if S.is_human(e) else "nonhuman"
        if kind == "body" and e["hasownhead"]:
            why = "own head"
        print("%-28s %-4s %-34s %-9s %s" % (e["mod"] or "vanilla", kind, e["file"], why,
              " ".join(S.existing_sidecars(e))))

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["bodies", "heads", "sheets", "inventory"])
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--fill", action="store_true",
                    help="bodies: also add masks to hand-tagged bodies, only for skin textures with no sidecar")
    ap.add_argument("--cache", default=os.path.expanduser("~/.cache/fojo-skinmatch"))
    ap.add_argument("--pdt", default=None, help="path to docker-caroll's bin/pdt, for the first texture dump")
    ap.add_argument("--out", default=os.path.join(S.REPO, "_skinmatch_review"))
    ap.add_argument("--sources", default=None,
                    help="a basedir/data holding the ROMs and mod payloads to read, when this tree has none "
                         "(e.g. ../fojo-net/basedir/data); sidecars are still written into this tree")
    a = ap.parse_args()
    if a.sources:
        S.set_sources(a.sources)
    os.makedirs(a.cache, exist_ok=True)
    if a.pdt:
        S.ensure_tex_dumps(a.cache, a.pdt)
    if a.cmd == "sheets":
        import sheets
        return sheets.run(a)
    {"bodies": cmd_bodies, "heads": cmd_heads, "inventory": cmd_inventory}[a.cmd](a)

if __name__ == "__main__":
    main()
