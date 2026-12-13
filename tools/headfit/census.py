#!/usr/bin/env python3
"""tools/headfit/census.py: one row per head and body entry of the given mods.

    census.py [--sources <basedir/data>] <mod> ... > census.csv

Rig and fingerprint from bodies.csv (measured from model bytes), type, yoffset
and rimy / collary as the modconfig sets them now, where the head sits on a
reference pair with and without the seeded numbers, and skin match status
from the sidecars against tools/skinmatch/generated.json.

Reference pairs: a head is put on Joanna's combat body (vanilla dark_combat,
PD female), a body gets Joanna's combat head. `exact` is the measured neck
loops (body collar loop top minus head rim loop top, fit.py's top anchor);
`now` and `seeded` are the engine's number (body.c headFitOffset, mirrored
here) without and with the seed; `err` is engine minus exact, model units.
Nothing here was seen in game.
"""
import csv, os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools", "skinmatch"))
sys.path.insert(0, HERE)
import smlib as S  # noqa: E402
import engine  # noqa: E402

RIM = {0: 69, 1: 29, 2: 73, 4: 54, 5: 30, 6: 2, 7: -11}   # body.c g_HeadFitRims
COL = {0: 69, 1: 29, 2: 73, 4: 55, 5: 30, 6: 2, 7: -11}   # body.c g_HeadFitCollars
REF_BODY = ("(vanilla)", "dark_combat")
REF_HEAD = ("(vanilla)", "headdark_combat")


def engine_offset(ht, bt, rimy=None, collary=None, yoffset=0):
    """body.c headFitOffset for one pair, JPN term left out."""
    if ht == 3 or bt == 3 or ht not in RIM or bt not in COL:
        return None
    ge = ht in (6, 7) or bt in (6, 7)
    if not ge and rimy is None and collary is None:
        return engine.offset(ht, bt, yoffset)[0]
    if ge:
        base = COL[bt] - RIM[ht]
    elif ht == bt:
        base = 0
    else:
        base = engine.offset(ht, bt, 0)[0]
    rt = RIM[ht] - rimy if rimy is not None else 0
    ct = collary - COL[bt] if collary is not None else 0
    return base + rt + ct + yoffset


def modconfig(mod):
    """name -> {type, yoffset, rimy, collary, seeded} from the mod's modconfig."""
    out = {}
    text = open(os.path.join(ROOT, "basedir", "data", "mods", mod, "modconfig.txt")).read()
    for blk in re.findall(r"HeadsAndBodies\s*\{(.*?)\n\}", text, re.S):
        d = {"seeded": "headfit seed" in blk}
        for k in ("name", "type", "yoffset", "rimy", "collary"):
            m = re.search(r'^\s*%s\s+"?([^"\s#]+)' % k, blk, re.M)
            if m:
                d[k] = m.group(1)
        if "name" in d:
            out[d["name"]] = d
    return out


def main():
    args = sys.argv[1:]
    if "--sources" in args:
        i = args.index("--sources")
        S.set_sources(args[i + 1])
        del args[i:i + 2]
    import gen as G  # after set_sources
    fit = {(r["mod"], r["name"]): r for r in csv.DictReader(open(os.path.join(HERE, "fit_entries.csv")))}
    bod = {(r["mod"], r["name"]): r for r in csv.DictReader(open(os.path.join(HERE, "bodies.csv")))}
    roster = {(e["mod"] or "(vanilla)", e["name"]): e for e in G.roster()}
    refb, refh = fit[REF_BODY], fit[REF_HEAD]
    w = csv.writer(sys.stdout)
    w.writerow(["mod", "kind", "name", "file", "family", "rig", "nummatrices", "headspot_y_legacy",
                "foot_y_legacy", "type", "yoffset", "field", "seed", "seeded_in_modconfig",
                "ref_pair", "exact", "now", "err_now", "seeded", "err_seeded", "skin"])
    for mod in args:
        cfg = modconfig(mod)
        for (m, name), r in fit.items():
            if m != mod:
                continue
            c = cfg.get(name, {})
            ht_or_bt = int(c.get("type", r["type_now"] or 0))
            yo = int(c.get("yoffset", 0))
            seed = int(r["value"]) if r["value"] and r["family"] == "GE" and r["reliable"] == "yes" else None
            b = bod.get((m, name), {})
            if r["kind"] == "head":
                partner = refb
                pt = int(partner["type_now"])
                exact = int(partner["value"]) - int(r["value"]) if r["value"] else None
                now = engine_offset(ht_or_bt, pt, yoffset=yo)
                sd = engine_offset(ht_or_bt, pt, rimy=seed, yoffset=yo) if seed is not None else now
                ref = "on dark_combat"
            else:
                partner = refh
                pt = int(partner["type_now"])
                exact = int(r["value"]) - int(partner["value"]) if r["value"] else None
                now = engine_offset(pt, ht_or_bt)
                sd = engine_offset(pt, ht_or_bt, collary=seed) if seed is not None else now
                ref = "headdark_combat on it"
            e = roster.get((m, name))
            if e is None:
                skin = "not in roster"
            elif r["kind"] == "head" and not G.want_head(e):
                skin = "skipped: " + ("non-human" if not S.is_human(e) else "no honest skin (HEAD_SKIP)")
            elif r["kind"] == "body" and not G.want_body(e):
                skin = "skipped: " + ("non-human" if not S.is_human(e) else "carries its own head")
            elif not S.existing_sidecars(e):
                skin = "none"
            elif G.hand_tagged(e):
                skin = "hand-tagged"
            else:
                skin = "generated (%d files)" % len(S.existing_sidecars(e))
            err = lambda v: "" if v is None or exact is None else v - exact
            w.writerow([m, r["kind"], name, r["file"], r["family"], b.get("rig", ""), b.get("nummatrices", ""),
                        b.get("headspot_y_legacy", ""), b.get("foot_y_legacy", ""), ht_or_bt, yo,
                        r["field"], "" if seed is None else seed, int(bool(c.get("seeded"))),
                        ref, "" if exact is None else exact, "" if now is None else now, err(now),
                        "" if sd is None else sd, err(sd), skin])


if __name__ == "__main__":
    main()
