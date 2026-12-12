#!/usr/bin/env python3
"""Measure every head and body model in the roster and write heads.csv,
bodies.csv and families.md next to this file. See README.md.

    python3 tools/headfit/measure.py

Static reads of model bytes only. Nothing here renders anything.
"""
import csv, os, statistics, sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import hflib  # noqa: E402

smlib, P = hflib.smlib, hflib.P

COMMON = ["name", "mod", "file", "rom", "where", "md5", "geom", "dup_of", "family", "family_basis",
          "type", "ismale", "hasownhead", "entry_scale", "animscale", "yoffset", "status"]
BODY = COMMON + ["skel", "nummatrices", "model_scale", "rig", "bucket",
        "headspot_y", "foot_y", "standing_h", "headspot_y_legacy", "foot_y_legacy",
        "headspot_x", "headspot_z", "headspot_via", "neck_mtx", "torso_mtx", "neck_local_y",
        "n_position", "n_position_0x102",
        "shoulder_l_x", "shoulder_l_y", "shoulder_l_z", "shoulder_r_x", "shoulder_r_y", "shoulder_r_z",
        "shoulder_span",
        "stub_n", "stub_xmin", "stub_xmax", "stub_ymin", "stub_ymax", "stub_zmin", "stub_zmax",
        "collar_via", "collar_n", "collar_ymin", "collar_ymax", "collar_w", "collar_d",
        "hb_hitpart", "hb_xmin", "hb_xmax", "hb_ymin", "hb_ymax", "hb_zmin", "hb_zmax",
        "verts_drawn", "tris_drawn"]
HEAD = COMMON + ["skel", "nummatrices", "model_scale", "n_position", "dl_matrices",
        "bbox_hitpart", "bbox_xmin", "bbox_xmax", "bbox_ymin", "bbox_ymax", "bbox_zmin", "bbox_zmax",
        "verts", "verts_toggle", "tris", "has_hat",
        "vx_min", "vx_max", "vy_min", "vy_max", "vz_min", "vz_max", "toggle_ymin", "toggle_ymax",
        "crown_y", "base_y", "base_zfrac", "base_kind",
        "skull_w", "skull_w_y", "mid_w", "skull_d", "skull_zmin", "skull_zmax",
        "split_y", "split_rule", "skull_h", "neck_len", "nape_y",
        "wsplit_y", "neck_min_w", "neck_min_w_y",
        "rim_n", "rim_y", "rim_ymin", "rim_ymax", "rim_xmin", "rim_xmax", "rim_w",
        "rim_zmin", "rim_zmax", "rim_d", "rim_upper_n",
        "split_flag", "profile"]

def fmt(v):
    if isinstance(v, float):
        s = "%.1f" % v if abs(v) >= 10 else "%.3f" % v
        return s.rstrip("0").rstrip(".") if "." in s else s
    return "" if v is None else str(v)

def gather():
    R = hflib.roster()
    ge_stems, ge_md5 = set(), set()
    for e in R:
        e["d"], e["where"], e["md5"] = hflib.load(e)
        if e["mod"] == hflib.GE_MOD:
            ge_stems.add(hflib.stem(e))
            if e["md5"]:
                ge_md5.add(e["md5"])
    heads, bodies = [], []
    first = {}
    meas = {}
    for e in R:
        row = {k: e.get(k, "") for k in ("name", "file", "rom", "type", "ismale", "hasownhead",
                                         "entry_scale", "animscale", "yoffset", "md5")}
        row["mod"] = e["mod"] or "(vanilla)"
        row["where"] = e["where"] or ""
        d = e["d"]
        if d is None:
            row.update(status="unresolved: no model bytes", family="unknown", family_basis="")
            (heads if smlib.is_head(e) else bodies).append(row)
            continue
        md = P.modeldef(d)
        skel = md["skel"] & 0xffff
        row["skel"], row["nummatrices"], row["model_scale"] = skel, md["nummatrices"], md["scale"]
        # family: ground truth first, never from names
        if e["mod"] == hflib.GE_MOD:
            fam, basis = "GE", "entry is in " + hflib.GE_MOD
        elif e["source"] == "vanilla":
            fam, basis = "PD", "vanilla table"
        elif hflib.stem(e) in ge_stems:
            fam, basis = "GE", "filenum stem matches a " + hflib.GE_MOD + " filenum"
        elif e["md5"] in ge_md5:
            fam, basis = "GE", "same bytes as a " + hflib.GE_MOD + " model"
        elif (e["where"] or "") in ("rom:pd", "rom:jpn"):
            fam, basis = "PD", "model bytes read from " + e["where"]
        else:
            fam, basis = "unknown", ""
        human = smlib.is_human(e)
        if skel == hflib.SKEL_HEAD:
            if not human:
                row.update(status="skipped: non-human", family=fam, family_basis=basis)
            else:
                if e["md5"] not in meas:
                    try:
                        meas[e["md5"]] = hflib.measure_head(d)
                    except (Exception, SystemExit) as x:
                        meas[e["md5"]] = dict(split_flag="measure failed: %r" % (x,))
                row.update(meas[e["md5"]])
                row.update(status="measured", family=fam, family_basis=basis)
            heads.append(row)
        else:
            if skel != hflib.SKEL_CHR:
                row.update(status="skipped: skel %d" % skel, family=fam, family_basis=basis)
            elif not human:
                row.update(status="skipped: non-human", family=fam, family_basis=basis)
            else:
                if e["md5"] not in meas:
                    try:
                        m = hflib.measure_body(d)
                        m["rig"], m["bucket"] = hflib.match_rig(m)
                    except (Exception, SystemExit) as x:
                        m = dict(rig="measure failed: %r" % (x,))
                    meas[e["md5"]] = m
                m = meas[e["md5"]]
                row.update(m)
                if fam == "unknown":
                    if m.get("rig") == "PD":
                        fam, basis = "PD", "19-matrix rig"
                    elif m.get("bucket"):
                        fam, basis = "GE", "rig fingerprint: " + m["rig"]
                row.update(status="measured", family=fam, family_basis=basis)
            bodies.append(row)
    for rows in (heads, bodies):
        for row in rows:
            g = row.get("geom")
            if g:
                row["dup_of"] = first.get(g, "")
                first.setdefault(g, row["mod"] + ":" + row["file"])
    return heads, bodies

def write_csv(path, cols, rows):
    with open(path, "w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(cols)
        for r in rows:
            w.writerow([fmt(r.get(c, "")) for c in cols])

# ------------------------------------------------------------------ families.md

def num(r, k):
    v = r.get(k)
    return v if isinstance(v, (int, float)) and not isinstance(v, bool) else None

def vals(rows, k):
    return [num(r, k) for r in rows if num(r, k) is not None]

def med(rows, k):
    v = vals(rows, k)
    return statistics.median(v) if v else None

def st(rows, k):
    v = vals(rows, k)
    if not v:
        return "-"
    return "%s (%s..%s) n=%d" % (fmt(float(statistics.median(v))), fmt(float(min(v))), fmt(float(max(v))), len(v))

def rng(rows, k):
    v = vals(rows, k)
    if not v:
        return "-"
    a, b = fmt(float(min(v))), fmt(float(max(v)))
    return a if a == b else a + ".." + b

def ratio(a, b):
    return "-" if not a or not b else "%.3f" % (a / b)

def uniq(rows):
    return [r for r in rows if r["status"] == "measured" and not r.get("dup_of")]

def table(out, head, rows):
    out.append("| " + " | ".join(head) + " |")
    out.append("|" + "|".join("---" for _ in head) + "|")
    for r in rows:
        out.append("| " + " | ".join(str(c) for c in r) + " |")
    out.append("")

def names(rows, n=4):
    seen = []
    for r in rows:
        if r["file"] not in seen:
            seen.append(r["file"])
    return ", ".join(seen[:n]) + (" (+%d)" % (len(seen) - n) if len(seen) > n else "")

def sexes(rows):
    s = sorted(set(str(r["ismale"]) for r in rows))
    return "/".join({"1": "male", "0": "female"}.get(x, x) for x in s)

HAT = "toggle part above crown"

def write_families(path, heads, bodies):
    o = []
    mb = [r for r in bodies if r["status"] == "measured"]
    mh = [r for r in heads if r["status"] == "measured"]
    ub, uh = uniq(bodies), uniq(heads)
    o += ["# Head and body families", "",
          "Generated by `python3 tools/headfit/measure.py` from `heads.csv` and `bodies.csv`. Do not edit by hand.",
          "",
          "Everything below is a static read of model files: rest-pose sums of joint offsets and vertex",
          "extents in raw model units, before any HeadsAndBodies `scale`, model scale or animation is",
          "applied. None of it is a render. Counts are of distinct meshes unless a line says roster rows.",
          "",
          "%d head rows (%d measured, %d distinct meshes); %d body rows (%d measured, %d distinct meshes)."
          % (len(heads), len(mh), len(uh), len(bodies), len(mb), len(ub)), ""]

    # ---- 1 rigs
    o += ["## 1. Body rigs", "",
          "`neck y` and `foot (legacy)` are the two sums the first hand measurements used: they skip the",
          "position nodes typed 0x102, so on a GE rig `neck y` is the neck joint's offset from the torso",
          "joint, not a height. `headspot y`, `foot y` and `standing` include every position node.", ""]
    cl = {}
    for r in mb:
        if num(r, "headspot_y_legacy") is None:
            k = (r.get("nummatrices"), None, None)
        else:
            k = (r["nummatrices"], round(r["headspot_y_legacy"], 1), round(r.get("foot_y_legacy", 0), 1))
        cl.setdefault(k, []).append(r)
    rows = []
    for k in sorted(cl, key=lambda k: (k[0], k[1] or 0, k[2] or 0)):
        rs = cl[k]
        u = uniq(rs) or rs[:1]
        rows.append([k[0], "-" if k[1] is None else k[1], "-" if k[2] is None else k[2],
                     rs[0].get("rig", ""), rs[0].get("bucket", "") or "-",
                     rng(u, "headspot_y"), rng(u, "foot_y"), rng(u, "standing_h"),
                     rng(u, "collar_ymin") + " / " + rng(u, "collar_ymax"), rng(u, "collar_w"),
                     len(u), len(rs), "/".join(sorted(set(r["family"] for r in rs))), sexes(rs),
                     ", ".join(sorted(set(str(r["type"]).split("#")[0].strip().replace("HEADBODYTYPE_", "") for r in rs))),
                     names(rs, 3)])
    table(o, ["matrices", "neck y", "foot (legacy)", "rig", "bucket", "headspot y", "foot y", "standing",
              "collar y min / max", "collar w", "meshes", "rows", "family", "sex", "types in use", "examples"], rows)

    o += ["### The proposed type split", "",
          "Proposed: 6 GE male (guard 480.4, Bond 471.9), 7 GE female (Natalya 476.1, Xenia 492.0), 8 GE female",
          "short (civilian 410.8, scientist 437.8), 9 GE female tall (Mayday 547.9), 10 GE giant (Jaws 576.0),",
          "11 GE small (378.5). A body is put in a bucket only when matrices, neck y and legacy foot y all",
          "match a known rig within 0.1; nothing is rounded to the nearest.", ""]
    rows = []
    for b in sorted(hflib.BUCKET_NAMES):
        rs = [r for r in mb if r.get("bucket") == b]
        u = uniq(rs) or rs[:1]
        rows.append([b, hflib.BUCKET_NAMES[b], ", ".join(sorted(set(r["rig"] for r in rs))) or "-", len(u), len(rs),
                     sexes(rs), rng(u, "headspot_y"), rng(u, "standing_h"),
                     rng(u, "collar_ymin") + " / " + rng(u, "collar_ymax"), rng(u, "collar_w"),
                     rng(u, "hb_ymin") + " / " + rng(u, "hb_ymax"),
                     ", ".join(sorted(set(str(r["type"]).split("#")[0].strip() for r in rs)))])
    table(o, ["bucket", "name", "rigs", "meshes", "rows", "sex", "headspot y", "standing", "collar y min / max",
              "collar w", "head hitbox y min / max", "types in use now"], rows)
    for b in sorted(hflib.BUCKET_NAMES):
        rs = [r for r in mb if r.get("bucket") == b]
        byrig = {}
        for r in rs:
            byrig.setdefault(r["rig"], []).append(r)
        o.append("- **%d %s**" % (b, hflib.BUCKET_NAMES[b]))
        for rig in sorted(byrig):
            o.append("  - %s: %s" % (rig, ", ".join(sorted(set(r["mod"] + ":" + r["file"] for r in byrig[rig])))))
    o.append("")
    none = [r for r in mb if not r.get("bucket") and r.get("rig") != "PD"]
    o += ["Bodies that are not on the 19-matrix PD rig and match no known GE rig (%d rows):" % len(none), ""]
    table(o, ["entry", "family", "matrices", "neck y", "foot (legacy)", "headspot y", "standing", "type"],
          [[r["mod"] + ":" + r["file"], r["family"], r.get("nummatrices", ""), fmt(r.get("headspot_y_legacy", "")),
            fmt(r.get("foot_y_legacy", "")), fmt(r.get("headspot_y", "")), fmt(r.get("standing_h", "")),
            str(r["type"]).split("#")[0].strip()] for r in none])
    ge_none = [r for r in none if r["family"] == "GE"]
    o += ["What the measurements say about the split:", ""]
    o.append("- %d of %d GE-family body rows fall in a bucket; %d match no known rig (table above)."
             % (sum(1 for r in mb if r["family"] == "GE" and r.get("bucket")),
                sum(1 for r in mb if r["family"] == "GE"), len(ge_none)))
    for b in sorted(hflib.BUCKET_NAMES):
        rs = [r for r in mb if r.get("bucket") == b]
        if len(set(r["ismale"] for r in rs)) > 1:
            o.append("- bucket %d holds both sexes by `ismale`." % b)
    bs = []
    for b in sorted(hflib.BUCKET_NAMES):
        byrig = {}
        for r in mb:
            if r.get("bucket") == b:
                byrig.setdefault(r["rig"], r)
        for rig, r in byrig.items():
            bs.append((r["standing_h"], r["headspot_y"], b, rig))
    bs.sort()
    o.append("- rigs in order of standing height (headspot y in brackets): "
             + "; ".join("%s %s [%s] -> %d" % (rig, fmt(s), fmt(h), b) for s, h, b, rig in bs) + ".")
    for i in range(len(bs) - 1):
        if bs[i][2] != bs[i + 1][2]:
            inner = [x for x in bs if x[2] == bs[i][2]]
            spread = max(x[0] for x in inner) - min(x[0] for x in inner)
            gap = bs[i + 1][0] - bs[i][0]
            if spread > gap:
                o.append("- bucket %d spans %s in standing height, more than the %s between %s (%d) and %s (%d)."
                         % (bs[i][2], fmt(spread), fmt(gap), bs[i][3], bs[i][2], bs[i + 1][3], bs[i + 1][2]))
    o.append("")

    # ---- 2 per family
    o += ["## 2. Per family", "",
          "Median (min..max) n. Heads are grouped by family and `ismale`; family comes from ground truth",
          "only (see README), so most heads of mods other than %s are `unknown`." % hflib.GE_MOD, "",
          "`skull h` is crown minus split y. `skull h, closed crown` leaves out heads whose hat or hair part",
          "rises above the measured crown, where crown y is only a lower bound. `neck` is the carried neck",
          "length (split y minus lowest y).", ""]
    hg = []
    for fam in ("PD", "GE", "unknown"):
        for sex in (1, 0):
            hg.append(("%s %s" % (fam, "male" if sex else "female"),
                       [r for r in uh if r["family"] == fam and r["ismale"] == sex]))
    table(o, ["heads", "n", "chin-based", "skull w (widest cut)", "mid w", "skull h", "skull h, closed crown",
              "neck", "skull depth", "lowest y", "crown y", "rim w", "rim y min", "rim y max"],
          [[nm, len(rs), sum(1 for r in rs if r.get("split_rule") == "chin"), st(rs, "skull_w"), st(rs, "mid_w"),
            st(rs, "skull_h"), st([r for r in rs if HAT not in r.get("split_flag", "")], "skull_h"),
            st(rs, "neck_len"), st(rs, "skull_d"), st(rs, "base_y"), st(rs, "crown_y"), st(rs, "rim_w"),
            st(rs, "rim_ymin"), st(rs, "rim_ymax")] for nm, rs in hg])
    bg = [("PD rig male", [r for r in ub if r.get("rig") == "PD" and r["ismale"] == 1]),
          ("PD rig female", [r for r in ub if r.get("rig") == "PD" and r["ismale"] == 0])]
    for b in sorted(hflib.BUCKET_NAMES):
        bg.append(("%d %s" % (b, hflib.BUCKET_NAMES[b]), [r for r in ub if r.get("bucket") == b]))
    bg.append(("no known rig", [r for r in ub if not r.get("bucket") and r.get("rig") != "PD"]))
    table(o, ["bodies", "n", "standing", "headspot y", "collar w", "collar depth", "collar y min", "collar y max",
              "stub verts", "shoulder span", "entry scale"],
          [[nm, len(rs), st(rs, "standing_h"), st(rs, "headspot_y"), st(rs, "collar_w"), st(rs, "collar_d"),
            st(rs, "collar_ymin"), st(rs, "collar_ymax"), st(rs, "stub_n"), st(rs, "shoulder_span"),
            ", ".join(sorted(set(str(r["entry_scale"]) for r in rs if r["entry_scale"] != ""))[:6]) or "-"]
           for nm, rs in bg])

    # ---- 3 seeds
    o += ["## 3. Seed numbers", "",
          "**These are raw-model-unit ratios, not head scales.** How a head unit compares with a body unit",
          "once each entry's `scale`, the model scale and the HEADSPOT attachment are applied is being traced",
          "separately; until that lands, no number here can be used as a final pair scale.", "",
          "### Skull size, PD : GE (median PD / median GE)", ""]
    def grp(fam, sex=None, closed=False):
        rs = [r for r in uh if r["family"] == fam and (sex is None or r["ismale"] == sex)]
        if closed:
            rs = [r for r in rs if HAT not in r.get("split_flag", "")]
        return rs
    rows = []
    for label, key, closed in (("skull w (widest cut)", "skull_w", False), ("mid w", "mid_w", False),
                               ("skull h", "skull_h", False), ("skull h, closed crown", "skull_h", True),
                               ("skull depth", "skull_d", False), ("neck rim w", "rim_w", False)):
        row = [label]
        for sex in (None, 1, 0):
            p, g = grp("PD", sex, closed), grp("GE", sex, closed)
            a, b = med(p, key), med(g, key)
            row.append("%s / %s = %s (n %d / %d)" % ("-" if a is None else fmt(float(a)), "-" if b is None else fmt(float(b)),
                                                   ratio(a, b), len(vals(p, key)), len(vals(g, key))))
        rows.append(row)
    table(o, ["metric", "overall", "male", "female"], rows)
    o += ["### Head to body, native pairs (median skull h / median standing height)", "",
          "Family medians, not individual pairs. Heads: closed-crown heads of the named group.", ""]
    pairs = [("PD rig male", "PD", 1), ("PD rig female", "PD", 0), ("6 GE male", "GE", 1), ("7 GE female", "GE", 0),
             ("8 GE female short", "GE", 0), ("9 GE female tall", "GE", 0), ("10 GE giant", "GE", 1),
             ("11 GE small", "GE", 1)]
    bd = dict(bg)
    rows = []
    for bn, fam, sex in pairs:
        hs_, bs_ = grp(fam, sex, True), bd[bn]
        a, b = med(hs_, "skull_h"), med(bs_, "standing_h")
        c, d2 = med(grp(fam, sex), "rim_w"), med(bs_, "collar_w")
        rows.append([bn, "%s %s" % (fam, "male" if sex else "female"),
                     "-" if a is None else fmt(float(a)), "-" if b is None else fmt(float(b)), ratio(a, b),
                     "-" if c is None else fmt(float(c)), "-" if d2 is None else fmt(float(d2)), ratio(c, d2)])
    table(o, ["bodies", "heads", "skull h", "standing", "skull h / standing", "head rim w", "body collar w",
              "rim w / collar w"], rows)
    o += ["### Head to body, name-matched entries in %s" % hflib.GE_MOD, "",
          "`head_X` paired with `body_X` by entry name. The pairing is by name only and is not checked",
          "against how the game pairs them.", ""]
    hb = {r["name"][5:]: r for r in mh if r["mod"] == hflib.GE_MOD and r["name"].startswith("head_")}
    rows = []
    for r in mb:
        if r["mod"] == hflib.GE_MOD and r["name"].startswith("body_") and r["name"][5:] in hb:
            h = hb[r["name"][5:]]
            rows.append([r["name"][5:], r.get("rig", ""), r.get("bucket", "") or "-", fmt(h.get("skull_h", "")),
                         "yes" if HAT in h.get("split_flag", "") else "", fmt(r.get("standing_h", "")),
                         ratio(num(h, "skull_h"), num(r, "standing_h")), fmt(h.get("rim_w", "")),
                         fmt(r.get("collar_w", "")), r["entry_scale"], h["entry_scale"]])
    table(o, ["name", "rig", "bucket", "skull h", "crown is lower bound", "standing", "skull h / standing",
              "head rim w", "body collar w", "body entry scale", "head entry scale"], rows)

    # ---- 4 outliers
    o += ["## 4. Outliers and failures", ""]
    bad = [r for r in heads + bodies if r["status"].startswith("unresolved")]
    o.append("Unresolved (no model bytes): %d." % len(bad))
    for r in bad:
        o.append("- %s:%s (%s)" % (r["mod"], r["file"], r["name"]))
    o.append("")
    sk = [r for r in heads + bodies if r["status"].startswith("skipped")]
    o.append("Skipped (%d): " % len(sk) + ", ".join("%s:%s [%s]" % (r["mod"], r["file"], r["status"][9:]) for r in sk) + ".")
    o.append("")
    o += ["Heads whose lowest part is not a chin, or with no neck rim, or that failed (distinct meshes):", ""]
    table(o, ["entry", "family", "base kind", "base z frac", "lowest y", "split y", "crown y", "flags"],
          [[r["mod"] + ":" + r["file"], r["family"], r.get("base_kind", ""), fmt(r.get("base_zfrac", "")),
            fmt(r.get("base_y", "")), fmt(r.get("split_y", "")), fmt(r.get("crown_y", "")), r.get("split_flag", "")]
           for r in uh if r.get("split_rule") != "chin" or "no neck rim" in r.get("split_flag", "")
           or "failed" in r.get("split_flag", "")])
    nh = sum(1 for r in uh if HAT in r.get("split_flag", ""))
    o.append("%d of %d distinct head meshes have a hat or hair part above the measured crown (crown y is a lower bound)."
             % (nh, len(uh)))
    o.append("")
    odd = [r for r in uh if r.get("dl_matrices") not in ("0", "-1/0") or r.get("nummatrices") != 1 or r.get("n_position")]
    o.append("Heads that are not one-matrix, position-free, matrix-0 models: %d." % len(odd))
    for r in odd:
        o.append("- %s:%s matrices=%s dl matrices=%s position nodes=%s" % (r["mod"], r["file"], r.get("nummatrices"),
                                                                       r.get("dl_matrices"), r.get("n_position")))
    o.append("")
    o += ["Bodies where the neck checks do not hold (HEADSPOT's joint is not matrix 0, torso is not matrix 1,",
          "no vertices on matrix 0, or more than 60 of them):", ""]
    table(o, ["entry", "matrices", "headspot via", "neck mtx", "torso mtx", "stub verts", "hasownhead"],
          [[r["mod"] + ":" + r["file"], r.get("nummatrices", ""), r.get("headspot_via", ""), r.get("neck_mtx", ""),
            r.get("torso_mtx", ""), r.get("stub_n", ""), r.get("hasownhead", "")]
           for r in ub if r.get("neck_mtx") != 0 or r.get("torso_mtx") != 1 or not r.get("stub_n") or r["stub_n"] > 60])
    fu = {}
    for r in mh + mb:
        if r["family"] == "unknown":
            fu[r["mod"]] = fu.get(r["mod"], 0) + 1
    o.append("Rows with family `unknown`: " + (", ".join("%s %d" % kv for kv in sorted(fu.items())) or "none") + ".")
    o.append("")
    with open(path, "w") as f:
        f.write("\n".join(o))

def main():
    heads, bodies = gather()
    write_csv(os.path.join(HERE, "heads.csv"), HEAD, heads)
    write_csv(os.path.join(HERE, "bodies.csv"), BODY, bodies)
    write_families(os.path.join(HERE, "families.md"), heads, bodies)
    def count(rows, s):
        return sum(1 for r in rows if r["status"].startswith(s))
    for nm, rows in (("heads", heads), ("bodies", bodies)):
        print("%s.csv: %d rows (%d measured, %d skipped, %d unresolved), %d distinct models measured" % (
            nm, len(rows), count(rows, "measured"), count(rows, "skipped"), count(rows, "unresolved"),
            len(set(r["md5"] for r in rows if r["status"] == "measured"))))
    print("families.md written")

if __name__ == "__main__":
    main()
