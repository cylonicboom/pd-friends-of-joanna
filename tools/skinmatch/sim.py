#!/usr/bin/env python3
"""tools/skinmatch/sim.py — the skin match, offline.

A numpy port of the measuring side (port/src/skinmatch.c) and the fragment
shader (port/fast3d/gfx_opengl.cpp, skinMatch), so a change to either can be
looked at across many heads and bodies without booting the game. Keep the two
in step: `measure_body`, `measure_head` and `shade` each name the C or GLSL
they mirror.

  sim.py grid -o out.png [--heads a,b,..] [--bodies x,y,..] [--mode legacy|tone|both|auto|all]

Garment (tights) layers are simulated: `fit_garment` mirrors fitGarment and
`shade(..., layer=, garments=)` the shader's un-garment / re-garment. gen.py
writes no layer ids; a layer comes from a mask painted in the panel.

A texture with too little bare skin of its own borrows the bare skin of the
model's other masked textures (skinmatchBodyRemeasure / lendBare), so the
grid measures each texture against the pool when it is short.
"""
import argparse, json, os, re, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import smlib as S, color as K, gen

def measure_body(rgb, mask):
    """skinmatchBodyRemeasure: mean Oklab of the darkest and lightest 6% of the
    bare skin, plus (new) its median - the body's tone."""
    lab = K.srgb8_to_oklab(rgb)[mask]
    if len(lab) < 4:
        return None
    order = np.argsort(lab[:, 0], kind="stable")
    k = max(1, len(lab) * 6 // 100)
    dark = lab[order[:k]].mean(0)
    light = lab[order[-k:]].mean(0)
    mid = lab[order[len(order) * 2 // 5: max(len(order) * 3 // 5, len(order) * 2 // 5 + 1)]].mean(0)
    return dict(dark=dark, light=light, mid=mid)

MIN_OWN_BARE = 4   # SKINMATCH_MIN_OWN_BARE
MIN_FIT_BARE = 8   # SKINMATCH_MIN_FIT_BARE

def fit_garment(bare_rgb, cov_rgb, nudge=0.0):
    """fitGarment: covered = gain * bare + off per channel in linear RGB, least
    squares over 8 bins of each sorted by Oklab L. bare_rgb, cov_rgb: (N,3) u8.
    Returns gain/off as resolve sends them: gain -1 for an unfitted or opaque
    layer, which the shader leaves as drawn."""
    out = dict(ntexels=len(cov_rgb), valid=0, opaque=0, flat=0,
               gain=np.full(3, -1.0), off=np.zeros(3))
    if len(cov_rgb) < 8 or len(bare_rgb) < 8:
        return out
    def prof(px):
        L = K.srgb8_to_oklab(px[None])[0][:, 0]
        lin = K.srgb_to_lin(px[np.argsort(L, kind="stable")].astype(np.float64) / 255.0)
        n = len(lin)
        return np.array([lin[n * q // 8:n * (q + 1) // 8].mean(0) for q in range(8)])
    bq, cq = prof(bare_rgb), prof(cov_rgb)
    gain, off = np.zeros(3), np.zeros(3)
    for c in range(3):
        x, y = bq[:, c], cq[:, c]
        varx = (x * x).sum() - x.sum() ** 2 / 8
        if varx < 1e-5 or abs(y[-1] - y[0]) < 0.004:
            out["flat"] = 1
            gain[c] = y.sum() / x.sum() if x.sum() > 1e-3 else 0.0
        else:
            gain[c] = ((x * y).sum() - x.sum() * y.sum() / 8) / varx
            off[c] = (y.sum() - gain[c] * x.sum()) / 8
    gain, off = np.clip(gain, 0, 1.5), np.clip(off, -0.2, 0.6)
    alpha = float(np.clip(1 - gain.mean(), 0.02, 0.98))
    if nudge:
        tint = np.clip(off / alpha, 0, 1)
        a2 = float(np.clip(alpha + nudge / 100.0, 0.02, 0.98))
        gain, off = gain * (1 - a2) / (1 - alpha), tint * a2
    out.update(valid=1, alpha=alpha, opaque=int(gain.mean() < 0.15))
    if not out["opaque"]:
        out.update(gain=gain, off=off)
    return out

def measure_head(rgb, tags, nudge=(0, 0)):
    """skinmatchHeadRemeasure: each tag is the mean Oklab of its (2r+1)^2
    footprint; dark and light are the extreme tags by L; (new) mid is the mean
    of all tags."""
    lab = K.srgb8_to_oklab(rgb)
    h, w = lab.shape[:2]
    samples = []
    for x, y, r in tags:
        ys = slice(max(0, y - r), min(h, y + r + 1))
        xs = slice(max(0, x - r), min(w, x + r + 1))
        samples.append(lab[ys, xs].reshape(-1, 3).mean(0))
    s = np.array(samples)
    dark = s[np.argmin(s[:, 0])].copy()
    light = s[np.argmax(s[:, 0])].copy()
    if len(s) == 1:
        dark[0] -= 0.08
        light[0] += 0.08
    dark[0] += nudge[0] / 100.0
    light[0] += nudge[1] / 100.0
    mid = s.mean(0)
    mid[0] += (nudge[0] + nudge[1]) / 200.0
    return dict(dark=dark, light=light, mid=mid)

def auto_tone(head):
    """skinmatchResolve's auto rule: pale heads keep the range remap exactly,
    dark heads get the tone transfer, and the band between blends."""
    x = min(1.0, max(0.0, (head["mid"][0] - TONE_AUTO_DARK) / (TONE_AUTO_PALE - TONE_AUTO_DARK)))
    return 1.0 - x * x * (3.0 - 2.0 * x)

TONE_AUTO_DARK = 0.56   # head tone (Oklab L) at and below which tone is 1
TONE_AUTO_PALE = 0.70   # at and above which it is 0

def shade(rgb, mask, body, head, strength=1.0, detail=0.5, tone=0.0, layer=None, garments=None):
    """The fragment shader's skinMatch(). layer: per-texel garment id (0 bare),
    garments: four fit_garment results. A garment texel is un-garmented to the
    skin under it, matched as bare skin, and garmented again; its weight is 1.

    tone = 0 is the range remap the shader has always done: a texel's place
    between the body's dark and light picks the same place between the head's.
    It needs the head's tags to span as much shading as the body's skin does,
    and flattens the body when they do not - worst on a dark head, where what
    is left is a single dark fill.

    tone = 1 keeps the body's own shading and moves only its tone. A texel is
    k times as light as the body's tone; it comes out k times as light as the
    head's (a multiply in linear light is a multiply in Oklab L), rolling off
    toward white above the tone so a highlight cannot clip. Its chroma is the
    head's, scaled with it, and bent by `detail` of the texel's own departure
    from the body's chroma (more saturated in a crease, a touch redder at a
    knuckle).
    """
    srgb = rgb.astype(np.float64) / 255.0
    lin = K.srgb_to_lin(srgb)
    if layer is None:
        layer = np.zeros(rgb.shape[:2], np.int32)
    gain = np.ones(rgb.shape[:2] + (3,))
    goff = np.zeros(rgb.shape[:2] + (3,))
    keep = np.zeros(rgb.shape[:2], bool)
    for L in range(1, 5):
        sel = layer == L
        if not sel.any():
            continue
        g = garments[L - 1] if garments else None
        if g is None or g["gain"][0] < 0:
            keep |= sel
            continue
        gain[sel] = np.maximum(g["gain"], 0.02)
        goff[sel] = g["off"]
    lin = np.where((layer > 0)[..., None], (lin - goff) / gain, lin)
    lab = K.lin_to_oklab(np.maximum(lin, 0))
    span = max(0.02, body["light"][0] - body["dark"][0])
    t = np.clip((lab[..., 0] - body["dark"][0]) / span, -0.25, 1.25)[..., None]
    bl = body["dark"] * (1 - t) + body["light"] * t
    hl = head["dark"] * (1 - t) + head["light"] * t
    new = hl + (lab - bl) * detail
    if tone > 0:
        Lb = max(body["mid"][0], 1e-3)
        Lh = min(max(head["mid"][0], 1e-3), 0.999)
        k = lab[..., 0] / Lb
        Lt = np.where(k <= 1.0, Lh * k, Lh + (1.0 - Lh) * (1.0 - np.exp(-(k - 1.0) * Lh / (1.0 - Lh))))
        cb = max(float(np.hypot(*body["mid"][1:])), 0.005)
        ct = np.hypot(lab[..., 1], lab[..., 2])
        # the texel's saturation against the body's, each relative to its own L
        rs = np.clip((ct / np.maximum(lab[..., 0], 1e-3)) / (cb / Lb), 0.25, 2.5) ** detail
        cross = body["mid"][1] * lab[..., 2] - body["mid"][2] * lab[..., 1]
        dot = body["mid"][1] * lab[..., 1] + body["mid"][2] * lab[..., 2]
        ang = np.where(ct > 0.005, np.arctan2(cross, dot), 0.0) * detail
        ca, sa = np.cos(ang), np.sin(ang)
        scale = (Lt / Lh) * rs
        ta = (head["mid"][1] * ca - head["mid"][2] * sa) * scale
        tb = (head["mid"][1] * sa + head["mid"][2] * ca) * scale
        tl = np.stack([Lt, ta, tb], -1)
        new = new * (1 - tone) + tl * tone
    nl = K.oklab_to_lin(new)
    nl = np.where((layer > 0)[..., None], nl * gain + goff, nl)
    out = K.lin_to_srgb(nl)
    w = np.where(layer > 0, 1.0, mask.astype(np.float64))
    w = np.where(keep, 0.0, w)
    w = (w * strength)[..., None]
    return ((srgb * (1 - w) + out * w) * 255 + 0.5).astype(np.uint8)

# ---------------------------------------------------------------- sidecars

def find(name):
    for e in gen.roster():
        if e["file"] == name or e["file"][:-1] == name or e["name"] == name:
            return e
    raise SystemExit("sim: no head or body called %s" % name)

def load_head(cache, e):
    d = S.sidecar_dir(e)
    for f in S.existing_sidecars(e):
        if f.endswith(".skin.json"):
            txt = open(os.path.join(d, f)).read()
            if '"tags"' not in txt:
                continue
            tags = [(int(x), int(y), int(r)) for x, y, r in
                    re.findall(r'"x":\s*(-?\d+),\s*"y":\s*(-?\d+),\s*"r":\s*(\d+)', txt)]
            m = re.search(r'"nudge":\s*\[\s*([-\d.]+)\s*,\s*([-\d.]+)', txt)
            nudge = (float(m.group(1)), float(m.group(2))) if m else (0, 0)
            rgb, _ = gen.load_tex(cache, e, int(f[:4], 16))
            return rgb, tags, nudge
    return None

def load_body_layers(cache, e):
    """[(texhex, rgb, skin bool, layer int, nudges)] for every masked texture."""
    d = S.sidecar_dir(e)
    out = []
    for f in S.existing_sidecars(e):
        if not f.endswith(".skin.png"):
            continue
        rgb, _ = gen.load_tex(cache, e, int(f[:4], 16))
        if rgb is None:
            continue
        m = np.array(Image.open(os.path.join(d, f)).convert("RGB"))[::-1]
        k = m.shape[0] // rgb.shape[0]
        if k > 1:
            m = m[k // 2::k, k // 2::k]
        lay = np.where(m[..., 1] > 4, 0, m[..., 1]).astype(np.int32)
        nudges = [0.0] * 4
        jp = os.path.join(d, f[:-3] + "json")
        if os.path.exists(jp):
            g = json.load(open(jp)).get("garments", {})
            nudges = [float(g.get(str(i + 1), {}).get("nudge", 0)) for i in range(4)]
        out.append((f[:4], rgb, (m[..., 0] > 127) & (lay == 0), lay, nudges))
    return out

def measure_model(texs):
    """skinmatchBodyRemeasure over one model's textures, borrowing included.
    -> [(texhex, rgb, body descriptor or None, layer, garments, borrowed, bare)]"""
    res = []
    for i, (hx, rgb, skin, lay, nudges) in enumerate(texs):
        own = rgb[skin]
        body = measure_body(rgb, skin) if len(own) >= MIN_OWN_BARE else None
        pool, borrowed = own, False
        if len(own) < MIN_FIT_BARE:
            lent = [t[1][t[2]] for j, t in enumerate(texs) if j != i]
            if lent and sum(len(x) for x in lent):
                pool = np.concatenate([own] + lent); borrowed = True
                if body is None and len(pool) >= MIN_OWN_BARE:
                    body = measure_body(pool[None], np.ones((1, len(pool)), bool))
        garments = [fit_garment(pool, rgb[lay == L], nudges[L - 1]) for L in range(1, 5)]
        res.append((hx, rgb, body, lay, garments, borrowed, skin))
    return res

def load_body(cache, e, limit=6):
    """[(rgb, mask)] for the body's masked textures, biggest skin area first."""
    d = S.sidecar_dir(e)
    out = []
    for f in S.existing_sidecars(e):
        if not f.endswith(".skin.png"):
            continue
        rgb, _ = gen.load_tex(cache, e, int(f[:4], 16))
        if rgb is None:
            continue
        m = np.array(Image.open(os.path.join(d, f)).convert("RGB"))[::-1]
        k = m.shape[0] // rgb.shape[0]
        if k > 1:
            m = m[k // 2::k, k // 2::k]
        mask = (m[..., 0] > 127) & (m[..., 1] == 0)
        if mask.sum() >= 4:
            out.append((rgb, mask))
    out.sort(key=lambda t: -int(t[1].sum()))
    return out[:limit]

def strip(texs, k=3):
    W = sum(a.shape[1] for a in texs) * k + 2 * (len(texs) - 1)
    H = max(a.shape[0] for a in texs) * k
    im = Image.new("RGB", (W, H), (25, 25, 40))
    x = 0
    for a in texs:
        t = Image.fromarray(a)
        im.paste(t.resize((t.width * k, t.height * k), Image.NEAREST), (x, 0))
        x += a.shape[1] * k + 2
    return im

def cmd_grid(a):
    heads = [find(n) for n in a.heads.split(",")]
    bodies = [find(n) for n in a.bodies.split(",")]
    modes = {"legacy": [0.0], "tone": [a.tone], "both": [0.0, a.tone], "auto": [None], "all": [0.0, None, 1.0]}[a.mode]
    font = ImageFont.load_default(size=13)
    cols = []
    for b in bodies:
        texs = load_body(a.cache, b)
        if not texs:
            print("sim: %s has no masks" % b["file"])
            continue
        cells = [("original  " + b["file"], strip([t for t, _ in texs]))]
        for h in heads:
            hd = load_head(a.cache, h)
            if not hd:
                print("sim: %s has no tags" % h["file"])
                continue
            hm = measure_head(*hd)
            for tone in modes:
                label = "legacy" if tone == 0 else "tone %.2f" % tone if tone is not None else "auto (tone %.2f)" % auto_tone(hm)
                tone = auto_tone(hm) if tone is None else tone
                outs = []
                for rgb, mask in texs:
                    bm = measure_body(rgb, mask)
                    outs.append(shade(rgb, mask, bm, hm, tone=tone))
                cells.append(("%s  %s" % (h["file"][5:-1][:16], label), strip(outs)))
        cols.append(cells)
    # the faces down the left edge
    face = []
    for h in heads:
        hd = load_head(a.cache, h)
        if hd:
            face.append(strip([hd[0][::-1]], 2))
    rowh = max(c[1].height for col in cols for c in col) + 18
    nrows = max(len(col) for col in cols)
    W = 70 + sum(max(c[1].width for c in col) + 10 for col in cols)
    sh = Image.new("RGB", (W, nrows * rowh), (10, 10, 20))
    d = ImageDraw.Draw(sh)
    per = len(modes)
    for i, f in enumerate(face):
        sh.paste(f.resize((64, min(rowh * per - 4, 128))), (2, rowh * (1 + i * per)))
    x = 70
    for col in cols:
        for i, (label, im) in enumerate(col):
            d.text((x, i * rowh), label, fill=(255, 255, 0), font=font)
            sh.paste(im, (x, i * rowh + 16))
        x += max(c[1].width for c in col) + 10
    sh.save(a.out)
    print(a.out, sh.size)

def cmd_garments(a):
    """One row per body texture that carries a garment layer: the original,
    then each head. Prints each layer's fit."""
    heads = [find(n) for n in a.heads.split(",")]
    font = ImageFont.load_default(size=13)
    rows = []
    for name in a.bodies.split(","):
        b = find(name)
        for hx, rgb, body, lay, garments, borrowed, skin in measure_model(load_body_layers(a.cache, b)):
            if not (lay > 0).any():
                continue
            for L, g in enumerate(garments, 1):
                if g["ntexels"]:
                    print("%s %s L%d texels %d valid %d opaque %d flat %d gain %s off %s%s" % (
                        b["file"], hx, L, g["ntexels"], g["valid"], g["opaque"], g["flat"],
                        np.round(g["gain"], 3), np.round(g["off"], 3), "  (bare skin lent)" if borrowed else ""))
            if body is None:
                print("%s %s: no bare skin here or on the model, not drawn" % (b["file"], hx))
                continue
            cells = [("original  %s %s" % (b["file"], hx), strip([rgb], 4))]
            for h in heads:
                hd = load_head(a.cache, h)
                if not hd:
                    continue
                hm = measure_head(*hd)
                tone = auto_tone(hm)
                out = shade(rgb, skin, body, hm, tone=tone, layer=lay, garments=garments)
                cells.append(("%s auto %.2f" % (h["file"][5:-1][:14], tone), strip([out], 4)))
            rows.append(cells)
    if not rows:
        print("sim: no garment layers on", a.bodies)
        return
    cw = max(c[1].width for r in rows for c in r) + 10
    rh = max(c[1].height for r in rows for c in r) + 18
    sh = Image.new("RGB", (cw * max(len(r) for r in rows), rh * len(rows)), (10, 10, 20))
    d = ImageDraw.Draw(sh)
    for y, r in enumerate(rows):
        for x, (label, im) in enumerate(r):
            d.text((x * cw, y * rh), label, fill=(255, 255, 0), font=font)
            sh.paste(im, (x * cw, y * rh + 16))
    sh.save(a.out)
    print(a.out, sh.size)

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["grid"])
    ap.add_argument("-o", "--out", default="skinmatch-grid.png")
    ap.add_argument("--cache", default=os.path.expanduser("~/.cache/fojo-skinmatch"))
    ap.add_argument("--heads", default="CheadCatherineZ,CheadFoslerferZ,CheadWillowZ,CheadmaydayZ,CheadrobertZ,CheadwinnerZ")
    ap.add_argument("--bodies", default="Cdark_frockZ,Cdark_negotiatorZ,CmaydayZ")
    ap.add_argument("--mode", default="both", choices=["legacy", "tone", "both", "auto", "all"])
    ap.add_argument("--tone", type=float, default=1.0)
    ap.add_argument("--garments", action="store_true", help="grid the textures that carry a garment layer, with lent bare skin")
    ap.add_argument("--sources", default=None, help="see gen.py --sources")
    a = ap.parse_args()
    if a.sources:
        S.set_sources(a.sources)
    if a.garments:
        cmd_garments(a)
    else:
        cmd_grid(a)

if __name__ == "__main__":
    main()
