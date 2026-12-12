#!/usr/bin/env python3
"""Seed numbers for fitting any head onto any body.

Reads heads.csv and bodies.csv (written by measure.py), finds each model's neck
loop from the model bytes (hflib), and writes next to itself:

  fit_entries.csv  one row per roster entry: the number it would carry
  fit_pairs.csv    head bucket x body bucket: the exact per-pair offset N
                   and, apart from it, the family's scale seed
  fit.md           the rule, the evidence, the formula, residuals, examples

Everything is a static read of model bytes. Nothing here was seen in game.

    python3 -B tools/headfit/fit.py

Python 3.10, standard library only.
"""
import sys
sys.dont_write_bytecode = True
import collections, csv, math, os, statistics

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import hflib   # noqa: E402
import engine  # noqa: E402

P = hflib.P

# Scale seeds per family pair (owner's ruling, judged on the skull). Reported
# next to the offset and never used in it: the body's collar loop is drawn on
# matrix 0, the neck joint the head scale multiplies, so collar and head scale
# together about the joint origin and two loops that are level at one scale
# are level at every scale.
S_GE_HEAD_ON_PD_BODY = 0.92
S_PD_HEAD_ON_GE_BODY = 1.09
ANCHORS = ["top", "bottom", "mean", "back", "side"]
TIE = 0.5        # native scores this close count as a tie
TYPE_NAMES = {0: "DEFAULT", 1: "FEMALE", 2: "FEMALEGUARD", 3: "MAIAN", 4: "CASS",
              5: "MRBLONDE", 6: "GE male", 7: "GE female"}
TN = {"HEADBODYTYPE_" + v: k for k, v in TYPE_NAMES.items() if k < 6}
FAR = 5          # a vanilla entry this far from its type's constant is named
VANILLA = "(vanilla)"

# ------------------------------------------------------------------ helpers

def rnd(x):
    return int(math.floor(x + 0.5))

def q(v, p):
    v = sorted(v)
    i = p * (len(v) - 1)
    lo = int(i)
    hi = min(lo + 1, len(v) - 1)
    return v[lo] + (v[hi] - v[lo]) * (i - lo)

def num(x):
    return ("%.2f" % x).rstrip("0").rstrip(".") if isinstance(x, float) else str(x)

def typ(r):
    t = r["type"].split("#")[0].strip()
    return TN[t] if t in TN else int(t)

def mode(vals):
    c = collections.Counter(vals)
    return sorted(c.items(), key=lambda kv: (-kv[1], kv[0]))[0][0]

# ------------------------------------------------------------------ neck loops

def open_loops(tris, keep=lambda v: True):
    """Connected groups of open edges (edges used by one triangle), as
    [(sorted [(x, y, z)], closed)]. closed: every vertex has two neighbours."""
    adj = collections.defaultdict(set)
    for (a, b), c in hflib.edges_of(tris).items():
        if c == 1 and keep(a) and keep(b):
            adj[a[:3]].add(b[:3])
            adj[b[:3]].add(a[:3])
    seen, out = set(), []
    for v in sorted(adj):
        if v in seen:
            continue
        stack, comp = [v], []
        seen.add(v)
        while stack:
            u = stack.pop()
            comp.append(u)
            for w in adj[u]:
                if w not in seen:
                    seen.add(w)
                    stack.append(w)
        out.append((sorted(comp), all(len(adj[u]) >= 2 for u in comp)))
    return out

def neck_loop(loops):
    """The neck loop: of the open loops that go round the y axis (x and z
    extents both straddle 0) with at least 4 vertices, the one with the lowest
    mean y. Hair, hat and collar-flap loops sit higher; small holes do not go
    round the axis."""
    ok = []
    for pts, closed in loops:
        xs = [p[0] for p in pts]
        zs = [p[2] for p in pts]
        if len(pts) >= 4 and min(xs) < 0 < max(xs) and min(zs) < 0 < max(zs):
            ok.append((sum(p[1] for p in pts) / len(pts), pts, closed))
    partial = False
    if not ok:
        # no loop goes round the axis: take the lowest loop that at least
        # spans both sides in x (a collar with part of the ring covered)
        partial = True
        for pts, closed in loops:
            xs = [p[0] for p in pts]
            if len(pts) >= 4 and min(xs) < 0 < max(xs):
                ok.append((sum(p[1] for p in pts) / len(pts), pts, closed))
    if not ok:
        return None, None, False
    ok.sort(key=lambda t: t[0])
    return ok[0][1], ok[0][2], partial

def head_loops(d):
    md = P.modeldef(d)
    tris = []
    for n in hflib.tree(d, md):
        if n["t"] != hflib.T_DL or n["lowlod"] or n["toggle"]:
            continue
        tris.extend(hflib.dl_mesh(d, n)[1])
    return open_loops(tris)

def body_loops(d):
    md = P.modeldef(d)
    tris = []
    for n in hflib.tree(d, md):
        if n["t"] != hflib.T_DL or n["lowlod"]:
            continue
        tris.extend(hflib.dl_mesh(d, n)[1])
    return open_loops(tris, lambda v: v[3] == 0)

def anchors(pts):
    ys = [p[1] for p in pts]
    back = min(pts, key=lambda p: (p[2], p[1]))
    xs = sorted(pts)
    return {"top": max(ys), "bottom": min(ys), "mean": sum(ys) / len(ys),
            "back": back[1], "side": (xs[0][1] + xs[-1][1]) / 2}

# ------------------------------------------------------------------ load

def load():
    heads = list(csv.DictReader(open(os.path.join(HERE, "heads.csv"))))
    bodies = list(csv.DictReader(open(os.path.join(HERE, "bodies.csv"))))
    bytes_of = {}
    for e in hflib.roster():
        bytes_of.setdefault((e["mod"] or VANILLA, e["file"]), e)
    for kind, rows in (("head", heads), ("body", bodies)):
        for r in rows:
            r["kind"] = kind
            r["t"] = typ(r)
            r["key"] = r["mod"] + ":" + r["file"]
            r["loop"] = r["an"] = None
            r["nloops"] = 0
            r["closed"] = None
            if r["status"] != "measured":
                continue
            e = bytes_of.get((r["mod"], r["file"]))
            d = hflib.load(e)[0] if e else None
            if d is None:
                continue
            loops = head_loops(d) if kind == "head" else body_loops(d)
            r["nloops"] = len(loops)
            pts, closed, r["partial"] = neck_loop(loops)
            if pts:
                r["loop"], r["closed"], r["an"] = pts, closed, anchors(pts)
    return heads, bodies

def fam_bucket(r):
    """Family bucket of an entry. GE entries split by ismale (the 6 / 7
    convention); PD entries by their type."""
    if r["family"] == "GE":
        if r["kind"] == "body" and r["t"] == 3:
            return "GE-listed, type 3 (Maian rig)"
        return "GE male" if r["ismale"] == "1" else "GE female"
    if r["family"] == "PD":
        return "PD %d %s" % (r["t"], TYPE_NAMES.get(r["t"], "?"))
    return "unknown"

def model_type(r):
    """The type the entry has under the families convention: GE entries are 6
    or 7 whatever the roster says today (mod_aio_characters types them 0)."""
    b = fam_bucket(r)
    return 6 if b == "GE male" else 7 if b == "GE female" else r["t"]

def scale_family(r):
    b = fam_bucket(r)
    return "GE" if b in ("GE male", "GE female") else "unknown" if b == "unknown" else "PD"

def pair_scale(h, b):
    fh, fb = scale_family(h), scale_family(b)
    if "unknown" in (fh, fb):
        return None
    if fh == fb:
        return 1.0
    return S_GE_HEAD_ON_PD_BODY if fh == "GE" else S_PD_HEAD_ON_GE_BODY

def rig_rows(b):
    """Extra body rows for the outlier rigs named in families.md."""
    if b["family"] != "GE":
        return []
    out = []
    rig = b["rig"]
    neck = round(float(b["headspot_y_legacy"]), 1) if b["headspot_y_legacy"] else None
    if rig == "GE male guard":
        out.append("rig: GE male guard")
    if rig == "GE Natalya":
        out.append("rig: GE Natalya")
    for name in ("GE Mayday", "GE Xenia", "GE Jaws", "GE small"):
        if rig == name:
            out.append("rig: " + name)
    if rig in ("GE female civilian", "GE female scientist"):
        out.append("rig: GE female short")
    if rig == "GE Bond" or (rig == "unknown" and neck == 471.9):
        out.append("rig: GE Bond and Bond variants")
    if rig == "unknown" and neck == 454.4:
        out.append("rig: Boris")
    if rig == "unknown" and neck == 470.0:
        out.append("rig: Ourumov")
    if rig == "unknown" and neck == 472.9:
        out.append("rig: Valentin / Santa")
    return out

# ------------------------------------------------------------------ main

def main():
    heads, bodies = load()
    A = None  # chosen anchor, set below

    H = [h for h in heads if h["an"]]
    B = [b for b in bodies if b["an"] and b["hasownhead"] != "1"]
    Hd = [h for h in H if not h["dup_of"]]
    Bd = [b for b in B if not b["dup_of"]]

    # ---------------------------------------------------------- A. anchor
    native = collections.defaultdict(list)
    for h in H:
        if h["mod"] == VANILLA:
            for b in B:
                if b["mod"] == VANILLA and b["t"] == h["t"]:
                    native["PD %d %s" % (h["t"], TYPE_NAMES[h["t"]])].append((h, b))
        if h["mod"] == hflib.GE_MOD:
            for b in B:
                if b["mod"] == hflib.GE_MOD and b["name"] == "body_" + h["name"][5:]:
                    native["GE, head_X on body_X"].append((h, b))
    def eng_now(h, b):
        return engine.offset(h["t"], b["t"], int(h["yoffset"] or 0))[0]
    nat = {}   # group -> anchor -> residual list
    weld = {}
    for g, prs in native.items():
        nat[g] = {a: [h["an"][a] + eng_now(h, b) - b["an"][a] for h, b in prs] for a in ANCHORS}
        nat[g]["csv rim_ymax - collar_ymax"] = [
            float(h["rim_ymax"]) + eng_now(h, b) - float(b["collar_ymax"]) for h, b in prs
            if h["rim_ymax"] and b["collar_ymax"]]
        weld[g] = (sum(1 for h, b in prs if set(h["loop"]) == set(b["loop"])), len(prs))

    # a type whose own native pair is off by the same large amount on every
    # anchor: the body's stub is not where the shipped head sits. Its body
    # constant is taken from the head (the shipped pair is the reference).
    off_types = {}
    for g in nat:
        if g.startswith("PD ") and min(abs(statistics.median(nat[g][a])) for a in ANCHORS) > 10:
            off_types[int(g.split()[1])] = g
    # type constants: the most common value among vanilla entries of the type
    def consts(a):
        rim, col, ov = {}, {}, {}
        for t in range(6):
            hv = [h["an"][a] for h in Hd if h["mod"] == VANILLA and h["t"] == t]
            bv = [b["an"][a] for b in Bd if b["mod"] == VANILLA and b["t"] == t]
            if hv:
                rim[t] = mode(hv)
            if bv:
                col[t] = mode(bv)
            if t in off_types and t in rim and t in col:
                ov[t] = (col[t], rim[t])
                col[t] = rim[t]
        return rim, col, ov
    # vanilla cross-type check: engine offset vs what the anchor asks, type constants
    cross = {}
    for a in ANCHORS:
        rim, col, _ = consts(a)
        rows = []
        for ht in sorted(rim):
            for bt in sorted(col):
                if ht != bt:
                    rows.append((ht, bt, engine.offset(ht, bt)[0], col[bt] - rim[ht]))
        cross[a] = rows
    def mabs(v):
        return sum(abs(x) for x in v) / len(v) if v else 0.0
    # score: mean |residual| per native group, groups weighted equally. Anchors
    # within TIE of the best are a tie; the vanilla cross-type check decides.
    groups = [g for g in nat if g not in off_types.values()]
    score = {}
    for a in ANCHORS:
        score[a] = (round(sum(mabs(nat[g][a]) for g in groups) / len(groups), 2),
                    round(mabs([e - n for _, _, e, n in cross[a]]), 2))
    best = min(v[0] for v in score.values())
    tied = [a for a in ANCHORS if score[a][0] <= best + TIE]
    A = min(tied, key=lambda a: (score[a][1], score[a][0]))

    RIM, COL, override = consts(A)
    for t, bucket in ((6, "GE male"), (7, "GE female")):
        hv = [h["an"][A] for h in Hd if fam_bucket(h) == bucket]
        bv = [b["an"][A] for b in Bd if fam_bucket(b) == bucket]
        if hv:
            RIM[t] = mode(hv)
        if bv:
            COL[t] = mode(bv)
    RIM = {t: rnd(v) for t, v in RIM.items()}
    COL = {t: rnd(v) for t, v in COL.items()}
    bias = [e - n for _, _, e, n in cross[A]]

    def rimy(h, a=None):
        return rnd(h["an"][a or A])
    def coly(b, a=None):
        if b["mod"] == VANILLA and b["t"] in off_types:
            return rnd(consts(a or A)[1][b["t"]])
        return rnd(b["an"][a or A])
    def exact_at(h, b, a):
        return coly(b, a) - rimy(h, a)

    # ---------------------------------------------------------- B. exact
    def exact(h, b, honour=False):
        """(N, s). N = collary - rimy: integers, no scale term. s is the
        pair's scale seed, reported beside N; None for an unknown-family pair.
        honour: less the yoffset the head entry already carries."""
        s = pair_scale(h, b)
        yo = int(h["yoffset"] or 0) if honour else 0
        return coly(b) - rimy(h) - yo, s

    # ---------------------------------------------------------- C. reduced
    def carries(r):
        return r["mod"] != VANILLA
    def reduced(h, b, fields=True):
        ht, bt = model_type(h), model_type(b)
        if ht <= 5 and bt <= 5:
            f = engine.offset(ht, bt)[0]
        elif ht in RIM and bt in COL:
            f = COL[bt] - RIM[ht]
        else:
            return None
        hh = bb = 0
        if fields and carries(h) and ht in RIM:
            hh = RIM[ht] - rimy(h)
        if fields and carries(b) and bt in COL:
            bb = coly(b) - COL[bt]
        return f + hh + bb

    # ---------------------------------------------------------- entries csv
    def entry_flags(r):
        fl, bad = [], False
        if r["status"] != "measured":
            return [r["status"]], True
        if not r["an"]:
            return ["no neck loop found"], True
        if r.get("partial"):
            fl.append("partial neck loop: does not go round the y axis"); bad = True
        elif r["closed"] is False:
            fl.append("neck loop has a gap or an edge shared by two triangles")
        if len(r["loop"]) < 5:
            fl.append("neck loop has %d vertices" % len(r["loop"])); bad = True
        if r["family"] == "unknown":
            fl.append("unknown family: no pair scale assigned"); bad = True
        if r["kind"] == "head":
            if int(r["rim_upper_n"] or 0) > 0:
                fl.append("hat-cut mesh: open edges in the upper half")
            if r["rim_ymax"] and (float(r["rim_ymax"]) != r["an"]["top"]
                                  or float(r["rim_w"]) != max(p[0] for p in r["loop"]) - min(p[0] for p in r["loop"])):
                fl.append("heads.csv rim columns include other open edges (rim_ymax %s, rim_w %s)"
                          % (r["rim_ymax"], r["rim_w"]))
            if r["an"]["top"] > 100:
                fl.append("neck loop is above y 100"); bad = True
        else:
            if r["hasownhead"] == "1":
                fl.append("body has its own head"); bad = True
            if int(r["stub_n"] or 0) > 60:
                fl.append("more than 60 vertices on matrix 0")
            if r["collar_via"] == "top":
                fl.append("bodies.csv collar taken from stub top")
            if r["t"] in override and r["mod"] == VANILLA:
                fl.append("measured stub %s is %s; shipped head sits at %s, constant used"
                          % (A, num(r["an"][A]), override[r["t"]][1])); bad = True
            if fam_bucket(r).startswith("GE-listed"):
                fl.append("listed in mod_gex_characters but typed 3 on the PD rig: treated as its type"); bad = True
        t = model_type(r)
        c = (RIM if r["kind"] == "head" else COL).get(t)
        if c is None:
            fl.append("no type constant for type %d" % t)
        elif r["mod"] == VANILLA and t not in (override if r["kind"] == "body" else {}):
            dev = rnd(r["an"][A]) - c
            if abs(dev) >= FAR:
                fl.append("vanilla entry %+d from its type constant; cannot carry a field" % dev); bad = True
        return fl, bad

    ent_rows = []
    for r in heads + bodies:
        fl, bad = entry_flags(r)
        t = model_type(r)
        c = (RIM if r["kind"] == "head" else COL).get(t, "")
        val = ""
        if r["an"]:
            val = rimy(r) if r["kind"] == "head" else rnd(r["an"][A])
        lp = r["loop"] or []
        ent_rows.append([
            r["kind"], r["name"], r["mod"], r["file"], r["family"], fam_bucket(r), r["t"], t,
            r["ismale"], r["dup_of"], r["entry_scale"], r["yoffset"],
            "rimy" if r["kind"] == "head" else "collary", val, c,
            (val - c) if val != "" and c != "" else "",
            "yes" if r["mod"] != VANILLA else "no",
            len(lp), min(p[1] for p in lp) if lp else "", max(p[1] for p in lp) if lp else "",
            (max(p[0] for p in lp) - min(p[0] for p in lp)) if lp else "",
            r["nloops"], "no" if bad else "yes", "; ".join(fl)])
    with open(os.path.join(HERE, "fit_entries.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["kind", "name", "mod", "file", "family", "bucket", "type_now", "type_model",
                    "ismale", "dup_of", "entry_scale", "yoffset", "field", "value",
                    "type_constant", "value_minus_constant", "can_carry_field",
                    "loop_n", "loop_ymin", "loop_ymax", "loop_w", "open_loops", "reliable", "flag"])
        w.writerows(ent_rows)

    # ---------------------------------------------------------- pairs csv
    HB = ["PD 0 DEFAULT", "PD 1 FEMALE", "PD 2 FEMALEGUARD", "PD 4 CASS", "PD 5 MRBLONDE",
          "GE male", "GE female", "unknown"]
    BB = HB[:5] + ["GE male", "GE female", "rig: GE male guard", "rig: GE Bond and Bond variants",
                   "rig: Boris", "rig: Ourumov", "rig: Valentin / Santa", "rig: GE Jaws",
                   "rig: GE small", "rig: GE Natalya", "rig: GE Xenia", "rig: GE Mayday",
                   "rig: GE female short", "GE-listed, type 3 (Maian rig)", "unknown"]
    hb = collections.defaultdict(list)
    bb = collections.defaultdict(list)
    for h in Hd:
        hb[fam_bucket(h)].append(h)
    for b in Bd:
        bb[fam_bucket(b)].append(b)
        for rr in rig_rows(b):
            bb[rr].append(b)
    def conv_type(bucket, rows):
        if bucket.startswith("PD "):
            return int(bucket.split()[1])
        ts = set(model_type(r) for r in rows)
        return ts.pop() if len(ts) == 1 else None
    all_now = collections.defaultdict(list)   # mesh key -> every roster row's type today
    for r in heads + bodies:
        all_now[r["dup_of"] or r["key"]].append(r["t"])
    pair_rows = []
    for x in HB:
        for y in BB:
            hs, bs = hb.get(x, []), bb.get(y, [])
            if not hs or not bs:
                continue
            ns, nh, ss, red_err = [], [], set(), []
            for h in hs:
                for b in bs:
                    n, s = exact(h, b)
                    ns.append(n)
                    nh.append(exact(h, b, True)[0])
                    ss.add(s)
                    r = reduced(h, b)
                    if r is not None and s is not None and 6 <= max(model_type(h), model_type(b)):
                        red_err.append(abs(r - n))
            ht, bt = conv_type(x, hs), conv_type(y, bs)
            conv = engine.offset(ht, bt)[0] if ht is not None and bt is not None else ""
            today = sorted(set(engine.offset(a, c)[0] for h in hs for b in bs
                               for a in all_now[h["key"]] for c in all_now[b["key"]]))
            s = ss.pop() if len(ss) == 1 else None
            pair_rows.append([
                x, y, "not assigned (N at 1)" if s is None else num(s), len(ns), len(hs), len(bs),
                num(statistics.median(ns)), num(q(ns, .25)), num(q(ns, .75)),
                num(q(ns, .75) - q(ns, .25)), min(ns), max(ns), conv,
                "|".join(str(v) for v in today),
                num(statistics.median(nh)),
                num(statistics.median(red_err)) if red_err else "",
                max(red_err) if red_err else ""])
    with open(os.path.join(HERE, "fit_pairs.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["head_bucket", "body_bucket", "pair_scale_s", "n_pairs", "n_heads", "n_bodies",
                    "N_median", "N_q1", "N_q3", "N_iqr", "N_min", "N_max",
                    "engine_now_family_types", "engine_now_roster_types",
                    "N_median_less_head_yoffset",
                    "reduced_abs_err_median", "reduced_abs_err_max"])
        w.writerows(pair_rows)

    # ---------------------------------------------------------- residuals
    def errs(pairs, fields=True, against=None):
        out = []
        for h, b in pairs:
            n = exact(h, b)[0]
            r = against(h, b) if against else reduced(h, b, fields)
            if r is not None:
                out.append((r - n, h, b))
        return out
    def summ(e):
        v = [abs(x[0]) for x in e]
        if not v:
            return "0", "-", "-", "-", "-"
        worst = max(e, key=lambda x: (abs(x[0]), x[1]["key"], x[2]["key"]))
        return (str(len(v)), num(statistics.median(v)), num(q(v, .9)), str(max(v)),
                "%s on %s (%+d)" % (worst[1]["file"], worst[2]["file"], worst[0]))
    sf = scale_family
    ge_h = [h for h in Hd if sf(h) == "GE"]
    pd_h = [h for h in Hd if sf(h) == "PD"]
    ge_b = [b for b in Bd if sf(b) == "GE"]
    pd_b = [b for b in Bd if sf(b) == "PD" and model_type(b) in COL]
    pd_h = [h for h in pd_h if model_type(h) in RIM]
    res = []
    X1 = [(h, b) for h in ge_h for b in pd_b]
    X2 = [(h, b) for h in pd_h for b in ge_b]
    res.append(("GE head on PD body (s %s)" % num(S_GE_HEAD_ON_PD_BODY),) + summ(errs(X1)))
    res.append(("  of which the PD body is vanilla (type constant only)",)
               + summ(errs([p for p in X1 if p[1]["mod"] == VANILLA])))
    res.append(("PD head on GE body (s %s)" % num(S_PD_HEAD_ON_GE_BODY),) + summ(errs(X2)))
    res.append(("  of which the PD head is vanilla (type constant only)",)
               + summ(errs([p for p in X2 if p[0]["mod"] == VANILLA])))
    res.append(("all cross-family pairs",) + summ(errs(X1 + X2)))
    res.append(("all cross-family pairs, no per-entry fields at all (type constants only)",)
               + summ(errs(X1 + X2, fields=False)))
    res.append(("all cross-family pairs, today's engine with types 6 / 7",)
               + summ(errs(X1 + X2, against=lambda h, b: engine.offset(model_type(h), model_type(b))[0])))
    G = [(h, b) for h in ge_h for b in ge_b]
    zero = lambda h, b: 0
    Gd = [p for p in G if model_type(p[0]) != model_type(p[1])]
    Gs = [p for p in G if model_type(p[0]) == model_type(p[1])]
    Gsr = [p for p in Gs if set(p[0]["loop"]) != set(p[1]["loop"])]
    res2 = [
        ("GE head on GE body, different type (6 on 7, 7 on 6): today's 0",) + summ(errs(Gd, against=zero)),
        ("  same pairs, type constants only",) + summ(errs(Gd, fields=False)),
        ("  same pairs, per-entry fields",) + summ(errs(Gd)),
        ("GE head on GE body, same type: today's 0",) + summ(errs(Gs, against=zero)),
        ("  of which head and body neck loops differ: today's 0",) + summ(errs(Gsr, against=zero)),
        ("  same pairs, per-entry fields",) + summ(errs(Gs)),
    ]
    # vanilla pairs keep the engine's numbers
    van = [(h, b) for h in H if h["mod"] == VANILLA for b in B if b["mod"] == VANILLA]
    kept = sum(1 for h, b in van if reduced(h, b) == engine.offset(h["t"], b["t"])[0])
    # PD x PD pairs with a mod entry that carries a field: change against today
    pdmod = [(h, b) for h in pd_h for b in pd_b if carries(h) or carries(b)]
    moved = [(reduced(h, b) - engine.offset(h["t"], b["t"])[0], h, b) for h, b in pdmod]
    moved_n = sum(1 for m in moved if m[0])
    moved_max = max(moved, key=lambda m: abs(m[0])) if moved else None

    # vanilla entries far from the type constant
    far = []
    for r in Hd + Bd:
        if r["mod"] != VANILLA:
            continue
        c = (RIM if r["kind"] == "head" else COL).get(r["t"])
        if c is None or (r["kind"] == "body" and r["t"] in override):
            continue
        dev = rnd(r["an"][A]) - c
        if abs(dev) >= FAR:
            far.append((r["kind"], r["file"], TYPE_NAMES[r["t"]], rnd(r["an"][A]), c, dev))
    tight = []
    for kind, rows, C in (("head", Hd, RIM), ("body", Bd, COL)):
        for t in sorted(C):
            if t > 5:
                rr = [r for r in rows if model_type(r) == t]
            else:
                rr = [r for r in rows if r["mod"] == VANILLA and r["t"] == t]
            v = [rnd(r["an"][A]) for r in rr]
            if not v:
                continue
            note = ""
            if kind == "body" and t in override:
                note = "measured stub %s; constant taken from the shipped head" % num(override[t][0])
            tight.append((kind, t, TYPE_NAMES[t], C[t], len(v), sum(1 for x in v if x == C[t]),
                          min(v), max(v), note))

    # ---------------------------------------------------------- examples
    def find(rows, mod, file):
        for r in rows:
            if r["mod"] == mod and r["file"] == file:
                return r
        return None
    EX = [
        ("mod_aio_characters", "Cheadmayday_aio_charactersZ", VANILLA, "Cdark_leatherZ"),
        (hflib.GE_MOD, "CheadmaydayZ", VANILLA, "Cdark_leatherZ"),
        (hflib.GE_MOD, "CheadmaydayZ", hflib.GE_MOD, "CmaydayZ"),
        (hflib.GE_MOD, "CheadnatalyaZ", VANILLA, "Cdark_leatherZ"),
        (hflib.GE_MOD, "CheadtrevelyanZ", VANILLA, "Carea51guardZ"),
        (hflib.GE_MOD, "CheadjawsZ", VANILLA, "Carea51guardZ"),
        (VANILLA, "Cheaddark_combatZ", hflib.GE_MOD, "CmaydayZ"),
        (VANILLA, "Cheaddark_combatZ", hflib.GE_MOD, "CnatalyaZ"),
        (VANILLA, "CheadrossZ", hflib.GE_MOD, "CtrevelyanZ"),
        (VANILLA, "CheadrossZ", hflib.GE_MOD, "CjawsZ"),
        (hflib.GE_MOD, "CheadtrevelyanZ", hflib.GE_MOD, "CmaydayZ"),
        (hflib.GE_MOD, "CheadmaydayZ", hflib.GE_MOD, "CtrevelyanZ"),
        (VANILLA, "CheadrossZ", VANILLA, "Cdark_leatherZ"),
        (VANILLA, "Cheaddark_combatZ", VANILLA, "Carea51guardZ"),
    ]
    ex_rows = []
    for hm, hf, bm, bf in EX:
        h, b = find(heads, hm, hf), find(bodies, bm, bf)
        if not h or not b or not h["an"] or not b["an"]:
            ex_rows.append(("%s:%s" % (hm, hf), "%s:%s" % (bm, bf)) + ("not measured",) * 9)
            continue
        n, s = exact(h, b)
        now = eng_now(h, b)
        ex_rows.append((h["key"], b["key"], "%d on %d" % (h["t"], b["t"]), rimy(h), coly(b),
                        now, rimy(h) + now - coly(b), num(s) if s else "-", n, reduced(h, b),
                        " / ".join(str(exact_at(h, b, a)) for a in ANCHORS)))

    # ---------------------------------------------------------- existing scale / yoffset
    tuned = []
    for h in heads:
        if h["an"] and (h["yoffset"] or (h["entry_scale"] and float(h["entry_scale"]) != 1)):
            k = float(h["entry_scale"] or 1)
            yo = int(h["yoffset"] or 0)
            t = h["t"]
            if t in COL:
                tuned.append((h["key"], h["family"], t, h["entry_scale"] or "-", yo, rimy(h),
                              COL[t], rimy(h) + yo - COL[t],
                              COL[t] - rimy(h)))

    # ---------------------------------------------------------- fit.md
    o = []
    w = o.append
    w("# Head fit: where the rim meets the collar")
    w("")
    w("Generated by `python3 -B tools/headfit/fit.py` from `heads.csv`, `bodies.csv` and the model")
    w("bytes. Do not edit by hand. The tables are `fit_entries.csv` and `fit_pairs.csv`.")
    w("")
    w("**Nothing here was seen in game.** MEASURED means computed from model bytes and the engine's")
    w("offset arithmetic (`engine.py`). INFERRED means a reading of those numbers. The pair scales")
    w("%s (GE head on PD body) and %s (PD head on GE body) are the owner's seeds, taken as given."
      % (num(S_GE_HEAD_ON_PD_BODY), num(S_PD_HEAD_ON_GE_BODY)))
    w("")
    w("**Offset and scale are separate.** The offset is `collary - rimy` and has no scale in it.")
    w("An earlier version of this file divided the collar by the pair scale `s`")
    w("(`N = round(collary / s - rimy)`). That was wrong: it treated the collar as fixed while the")
    w("head scaled. The collar loop is drawn on matrix 0 (section 1), the same neck joint the head")
    w("scale multiplies, so the collar scales about the joint origin together with the head, and")
    w("loops that are level at one scale are level at every scale. Every N below is on the")
    w("corrected rule; numbers copied from the earlier version are stale wherever `s` was not 1.")
    w("")
    w("## 1. The neck loop")
    w("")
    w("`heads.csv` takes every open edge in the lower half of a head as the rim. On heads with hair,")
    w("a hat brim or a collar flap that mixes in other open edges. This tool splits the open edges")
    w("into connected loops and keeps one: of the loops that go round the y axis with at least 4")
    w("vertices, the one with the lowest mean y. Bodies: the same, on vertices drawn with matrix 0.")
    w("If no loop goes round the axis, the lowest loop that spans both sides in x is used and the")
    w("entry is flagged.")
    w("")
    nloop_h = sum(1 for h in heads if h["status"] == "measured" and not h["an"])
    nloop_b = sum(1 for b in bodies if b["status"] == "measured" and not b["an"])
    diff = [h for h in Hd if h["rim_ymax"] and float(h["rim_ymax"]) != h["an"]["top"]]
    w("- MEASURED: %d of %d measured head rows and %d of %d measured body rows have a neck loop."
      % (len(H), len(H) + nloop_h, len([b for b in bodies if b["an"]]),
         len([b for b in bodies if b["an"]]) + nloop_b))
    w("- MEASURED: on %d of %d distinct head meshes the loop's top differs from `rim_ymax` in"
      % (len(diff), len(Hd)))
    w("  `heads.csv`, so the csv rim extents there include other open edges.")
    for g in sorted(weld):
        w("- MEASURED: %s: head loop and body loop are the same vertex set on %d of %d pairs."
          % (g, weld[g][0], weld[g][1]))
    mm = []
    for h, b in native.get("GE, head_X on body_X", []):
        lw = max(p[0] for p in h["loop"]) - min(p[0] for p in h["loop"])
        bw = max(p[0] for p in b["loop"]) - min(p[0] for p in b["loop"])
        if h["rim_w"] != b["collar_w"]:
            mm.append("%s (csv %s vs %s; loops %d vs %d)" % (h["name"][5:], h["rim_w"], b["collar_w"], lw, bw))
    if mm:
        w("- MEASURED: the rim / collar width mismatches in `families.md` on name-matched pairs: "
          + "; ".join(mm) + ".")
    w("")
    w("## 2. The anchor")
    w("")
    w("Native pairs, engine's current offset applied, residual = head loop anchor + offset - body")
    w("loop anchor, in matrix-0 y. Vanilla: every vanilla head with every vanilla body of the same")
    w("type (bodies with their own head left out). GE: `head_X` with `body_X` by name in")
    w("`mod_gex_characters`, %d pairs. All MEASURED." % len(native.get("GE, head_X on body_X", [])))
    w("")
    w("| pairs | n | anchor | median | IQR | min | max | exactly 0 |")
    w("|---|---|---|---|---|---|---|---|")
    for g in sorted(nat):
        for a in ANCHORS + ["csv rim_ymax - collar_ymax"]:
            v = nat[g][a]
            if not v:
                continue
            w("| %s | %d | %s | %s | %s | %s | %s | %d |" % (
                g, len(v), a, num(statistics.median(v)), num(q(v, .75) - q(v, .25)),
                num(min(v)), num(max(v)), sum(1 for x in v if x == 0)))
    w("")
    w("Anchors: `top` / `bottom` highest / lowest loop vertex, `mean` the mean vertex y, `back` the")
    w("rearmost vertex, `side` the mean of the two outermost in x. The last row of each group is")
    w("the csv rim, for comparison.")
    w("")
    w("Vanilla cross-type check. Type constants are the most common loop value among vanilla")
    w("entries of a type. `asked` is body constant minus head constant; `engine` is today's offset.")
    w("")
    w("| anchor | mean abs residual, native | mean abs (engine - asked), vanilla cross-type |")
    w("|---|---|---|")
    for a in sorted(ANCHORS, key=lambda a: score[a]):
        w("| %s%s | %s | %s |" % (a, " (chosen)" if a == A else "", num(score[a][0]), num(score[a][1])))
    w("")
    w("Native score: mean absolute residual per group, groups weighted equally%s."
      % ("".join(", %s left out (below)" % g for g in sorted(off_types.values()))))
    w("")
    w("**Chosen: `%s`.** Rim meets collar when the %s of the head's neck loop is level with the %s"
      % (A, A, A))
    w("of the body's neck loop.")
    w("")
    gg = nat.get("GE, head_X on body_X", {})
    w("- MEASURED: on the %d GE name-matched pairs the largest residual per anchor is %s."
      % (len(gg.get(A, [])), ", ".join("%s %s" % (a, num(max(abs(x) for x in gg[a]))) for a in ANCHORS if gg.get(a))))
    w("  Where head and body share one loop, native pairs cannot tell anchors apart.")
    w("- MEASURED: native scores within %s of the best count as a tie (%s). The tie is broken by"
      % (num(TIE), ", ".join(tied)))
    w("  the vanilla cross-type check.")
    w("- INFERRED: which point of two differently shaped loops should meet is a choice, and it")
    w("  matters: section 5 gives N under every anchor. `%s` is the one the vanilla cross-type" % A)
    w("  numbers sit closest to.")
    w("- MEASURED: against `%s` the vanilla cross-type offsets are a median %s away (min %s, max %s)."
      % (A, num(statistics.median(bias)), num(min(bias)), num(max(bias))))
    w("  Negative: the engine puts the head lower than level.")
    w("")
    w("Vanilla cross-type pairs against the chosen anchor (MEASURED):")
    w("")
    w("| head type | body type | engine | asked by `%s` | engine - asked |" % A)
    w("|---|---|---|---|---|")
    for ht, bt, e, n in cross[A]:
        w("| %d %s | %d %s | %d | %s | %s |" % (ht, TYPE_NAMES[ht], bt, TYPE_NAMES[bt], e, num(n), num(e - n)))
    w("")
    for t, (m, c) in sorted(override.items()):
        w("- MEASURED: type %d %s does not follow the rule on its own native pair: the body's stub"
          % (t, TYPE_NAMES[t]))
        w("  loop %s is %s, the shipped head's is %s, and the engine applies no offset. The engine's" % (A, num(m), num(c)))
        w("  cross-type numbers for this body type match a collar at %s, not %s. INFERRED: the stub" % (num(c), num(m)))
        w("  on this body is not the seam. The body constant for type %d is set to %s." % (t, num(c)))
    w("- No constants for type 3 MAIAN: its vanilla models are not human and were not measured.")
    w("")
    w("## 3. The exact per-pair offset")
    w("")
    w("    rimy(H) + N = collary(B)        N = collary(B) - rimy(H)")
    w("")
    w("`rimy` / `collary`: the %s of the neck loop, integer model units. Both sides sit on the" % A)
    w("neck joint and take the same scale, so it cancels: N is an integer and needs no rounding.")
    w("")
    w("The scale seed `s` is reported beside N and is not part of it: 1 inside a family, %s GE"
      % num(S_GE_HEAD_ON_PD_BODY))
    w("head on PD body, %s PD head on GE body. Pairs with an `unknown`-family entry have no `s`"
      % num(S_PD_HEAD_ON_GE_BODY))
    w("and are kept in their own bucket. `fit_pairs.csv` gives n, median, quartiles, min and max")
    w("of N per head bucket x body bucket, over distinct meshes. The rig rows repeat bodies")
    w("already counted in `GE male` / `GE female`.")
    w("")
    w("Head entries that already carry `scale` or `yoffset` (MEASURED; `gap` is where the loop %s" % A)
    w("sits against the collar constant of the head's own type today, `rimy + yoffset - collar`,")
    w("in joint units, so the same at any scale (negative: below); `rule` is the yoffset the")
    w("anchor would ask for):")
    w("")
    w("| head | family | type | scale | yoffset | rimy | collar constant | gap | rule |")
    w("|---|---|---|---|---|---|---|---|---|")
    for t in tuned:
        w("| " + " | ".join(str(x) for x in t) + " |")
    w("")
    w("`fit_pairs.csv` column `N_median_less_head_yoffset` subtracts the yoffset a head entry")
    w("already carries; it differs from `N_median` only in buckets holding these heads. (It was")
    w("`N_median_honouring_head_scale_yoffset` when the offset still had a scale in it.)")
    w("")
    w("## 4. The reduced model")
    w("")
    w("    N = F[headtype][bodytype] + (RIM[headtype] - rimy(H)) + (collary(B) - COL[bodytype])")
    w("")
    w("- `F` for two types in 0..5: today's engine offset, unchanged.")
    w("- `F` when either type is 6 or 7: `COL[bodytype] - RIM[headtype]`.")
    w("- An entry with no generated field contributes 0 for its bracket. Vanilla entries have none.")
    w("- All integers: no scale, no rounding. The head entry's `yoffset` is added as today.")
    w("- With both fields present on a 6 / 7 pair this is the exact N of section 3.")
    w("")
    w("Generated fields: `rimy` on a head entry, `collary` on a body entry, integers, the values in")
    w("`fit_entries.csv`. Per-type constants (`n at constant` counts distinct meshes: vanilla for")
    w("types 0-5, all GE-family meshes for 6 and 7):")
    w("")
    w("| | type | constant | meshes | at constant | min | max | note |")
    w("|---|---|---|---|---|---|---|---|")
    for kind, t, name, c, n, at, lo, hi, note in tight:
        w("| %s | %d %s | %s %d | %d | %d | %d | %d | %s |" % (
            kind, t, name, "RIM" if kind == "head" else "COL", c, n, at, lo, hi, note))
    w("")
    w("Vanilla entries %d or more from their type's constant (MEASURED). They cannot carry a field," % FAR)
    w("so on a cross-family pair they are off by this much:")
    w("")
    w("| | file | type | value | constant | difference |")
    w("|---|---|---|---|---|---|")
    for f in sorted(far, key=lambda f: (f[0], -abs(f[5]), f[1])):
        w("| %s | %s | %s | %d | %d | %+d |" % f)
    w("")
    w("Reduced against exact, distinct meshes, absolute error in head model units (MEASURED). The")
    w("`s` in a row label is that family's scale seed, for reference; it does not enter N:")
    w("")
    w("| pairs | n | median | 90th pct | max | worst |")
    w("|---|---|---|---|---|---|")
    for r in res:
        w("| " + " | ".join(r) + " |")
    w("")
    w("- MEASURED: %d of %d vanilla head x vanilla body pairs keep today's engine offset exactly."
      % (kept, len(van)))
    if moved_max:
        w("- MEASURED: PD x PD pairs where a mod entry carries a field: %d of %d move from today's"
          % (moved_n, len(pdmod)))
        w("  number; largest %+d (%s on %s)." % (moved_max[0], moved_max[1]["file"], moved_max[2]["file"]))
    w("")
    w("GE on GE. Today these get 0, same type or not (neither switch names 6 or 7). Error of")
    w("each option against the exact N (MEASURED):")
    w("")
    w("| pairs | n | median | 90th pct | max | worst |")
    w("|---|---|---|---|---|---|")
    for r in res2:
        w("| " + " | ".join(r) + " |")
    w("")
    w("INFERRED: GE pairs should use the per-entry fields in both cases. A head on its own body")
    w("still gets 0, because its `rimy` equals the body's `collary`.")
    w("")
    w("## 5. Named pairs")
    w("")
    w("`engine today` uses the types in the roster today. `gap today` is where the head loop %s" % A)
    w("sits against the body loop %s with that offset, in joint units (negative: below). `s` is" % A)
    w("the pair's scale seed, shown for reference; N does not depend on it. All MEASURED.")
    w("")
    w("The last column is the exact N under each anchor (%s): the spread is the cost of the" % " / ".join(ANCHORS))
    w("anchor choice.")
    w("")
    w("| head | body | types today | rimy | collary | engine today | gap today | s | exact N | reduced N | N by anchor |")
    w("|---|---|---|---|---|---|---|---|---|---|---|")
    for r in ex_rows:
        w("| " + " | ".join(str(x) for x in r) + " |")
    w("")
    w("## 6. Limits")
    w("")
    w("- No frame was rendered. The anchor says where two loops are level, not that a neck looks")
    w("  right.")
    w("- Only y is fitted. The head's loop and the body's collar loop scale together, so their")
    w("  widths keep the ratio measured here. What is not measured: where the scaled collar meets")
    w("  the rest of the body, which is on other joints and does not scale with it. Compare the")
    w("  hand-set heads in section 3 with the rule's number.")
    w("- PD-family mod entries can carry a field too; then their PD x PD pairs move off today's")
    w("  numbers by their distance from the type constant (section 4). Leaving the field off keeps")
    w("  them where they are. A head that already has a hand-set `yoffset` keeps it on top.")
    w("- `mod_aio_characters` types its GE entries 0. The model treats every GE-family entry as 6")
    w("  or 7 by `ismale`; until those entries are retyped the engine sees them as DEFAULT.")
    w("- `unknown`-family entries have a loop value but no pair scale.")
    w("- Entries marked `reliable = no` in `fit_entries.csv`: no neck loop, partial or tiny loop,")
    w("  own head, unknown family, a vanilla entry far from its type constant, or a type-constant")
    w("  override. Other flags are notes and leave the entry reliable.")
    w("- `reduced_abs_err_*` in `fit_pairs.csv` is filled only where a type 6 or 7 is involved;")
    w("  PD x PD pairs keep the engine's table by design.")
    w("- Type 3 MAIAN has no constants; pairs with a type 3 entry and a 6 / 7 entry have no")
    w("  reduced N.")
    w("")
    w("## 7. Rerun")
    w("")
    w("    python3 -B tools/headfit/fit.py")
    w("")
    w("Needs what `measure.py` needs. Rerun `measure.py` first if the roster changed.")
    with open(os.path.join(HERE, "fit.md"), "w") as f:
        f.write("\n".join(o) + "\n")
    print("anchor:", A, score)
    print("RIM", RIM, "COL", COL, "override", override)
    print("wrote fit_entries.csv (%d rows), fit_pairs.csv (%d rows), fit.md" % (len(ent_rows), len(pair_rows)))


if __name__ == "__main__":
    main()
