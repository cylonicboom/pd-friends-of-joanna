#!/usr/bin/env python3
# deck-art.py OUTDIR APPID NAME ARCH [R,G,B] - text-only Steam Library art for a shortcut.
#
# A "Friends of Joanna [modlist]" entry gets the fojo poster: monospace, one
# +NAME per friend over "Friends of JOANNA", then the modlist row
# +campaign +fojo +AIO. The parts of the name are the parts of the modlist, so
# each entry lights the ones its modlist carries and dims the rest - the
# friends are lit only where the fojo mods (and so the roster) are mounted.
# Velvet is on the Team Missions roster in every list, so she is always lit.
# A Friends of Joanna entry with no [modlist] is the pd.ini default, fojo+aio.
# Anything else gets the plain title card.
import sys, os, re
from PIL import Image, ImageDraw, ImageFont
out, appid, title, arch = sys.argv[1:5]
bg = tuple(int(x) for x in (sys.argv[5] if len(sys.argv) > 5 and sys.argv[5] else "20,18,24").split(","))
bits = {"i686": "32-bit", "x86": "32-bit", "x86_64": "64-bit", "arm64": "64-bit", "aarch64": "64-bit"}.get(arch)
sub = f"{arch} ({bits}) dev build" if bits else f"{arch} dev build"
FONT_DIRS = ("/usr/share/fonts/truetype/dejavu", "/usr/share/fonts/TTF", "/usr/share/fonts/truetype/liberation",
             "/System/Library/Fonts", "/Library/Fonts", "/System/Library/Fonts/Supplemental")
def font(names, size):
    for d in FONT_DIRS:
        for n in names:
            p = os.path.join(d, n)
            if os.path.exists(p):
                # Menlo.ttc: face 1 is bold
                return ImageFont.truetype(p, size, index=1 if n.endswith(".ttc") and "Bold" in names[0] else 0)
    return ImageFont.load_default(size)
B = lambda s: font(["DejaVuSans-Bold.ttf", "Arial Bold.ttf"], s); R = lambda s: font(["DejaVuSans.ttf", "Arial.ttf"], s)
MB = lambda s: font(["DejaVuSansMono-Bold.ttf", "LiberationMono-Bold.ttf", "Menlo.ttc", "Andale Mono.ttf"], s)
MR = lambda s: font(["DejaVuSansMono.ttf", "LiberationMono-Regular.ttf", "Menlo.ttc", "Andale Mono.ttf"], s)
lum = sum(bg) / 3; fg = (20, 20, 20) if lum > 140 else (240, 236, 228); dim = tuple((a + b) // 2 for a, b in zip(fg, bg))

def hexc(h): return tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))
def mix(c, t): return tuple(round(a * t + b * (1 - t)) for a, b in zip(c, bg))

# --- the fojo poster ---------------------------------------------------------
# Their favourite colours: the Operative colours in fojo-net
# basedir/data/mods/mod_fojo-characters-fojo/modconfig.txt (the hud tints), alpha dropped.
FRIENDS = [("WILLOW", "8e96c8", "fojo"), ("CALICO", "a6e6bc", "fojo"), ("POPLIN", "fb9c8d", "fojo"),
           ("MIKADO", "ffd0a6", "fojo"), ("VELVET", "e0a6c4", None)]
GREEN = "7ee0e6"   # Joanna's
PARTS = [("+campaign", "b9a6ff", "fojo-campaign"), ("+fojo", "8fd3ff", "fojo"), ("+AIO", "ff8fb8", "aio")]
LIT, DIM = 1.0, 0.22

m = re.match(r"Friends of Joanna(?:\s*\[(.+)\])?\s*$", title)
mods = set((m.group(1) or "fojo+aio").split("+")) if m else None

def poster_lines():
    """[(runs, scale)], a run being (text, rgb). Scales are relative to the friends' size."""
    L = []
    for name, col, needs in FRIENDS:
        on = needs is None or needs in mods
        L.append(([("+" + name, mix(hexc(col), LIT if on else DIM))], 1.0, False))
    g = hexc(GREEN)
    # JOANNA at the friends' size, so she lines up under them; "Friends of" smaller, before her
    L.append(([("Friends of ", mix(g, 0.8), 0.5), ("JOANNA", g, 1.0)], 1.0, True))
    row = []
    for i, (txt, col, part) in enumerate(PARTS):
        row.append(((" " if i else "") + txt, mix(hexc(col), LIT if part in mods else DIM)))
    L.append((row, 0.52, False))
    return L

def runs_of(runs, sc):
    """(text, rgb[, scale]) runs -> (text, rgb, scale, regular). A run's own scale means the name line."""
    return [(r[0], r[1], r[2], True) if len(r) > 2 and r[2] < 1 else (r[0], r[1], r[2] if len(r) > 2 else sc, False) for r in runs]

def line_width(d, runs, unit, sc):
    return sum(d.textlength(t, font=(MR if reg else MB)(max(1, round(unit * s)))) for t, _, s, reg in runs_of(runs, sc))

def draw_block(d, lines, x, y, unit, lead=0.12, gaps=None):
    """Monospace block at (x, y), every line right-aligned: the names are all
    one size and end in one column, JOANNA under the friends. Runs on a line
    share its baseline."""
    bw = block_size(d, lines, unit, lead, gaps)[0]
    for i, (runs, sc, _) in enumerate(lines):
        if gaps and i in gaps: y += unit * gaps[i]
        rs = runs_of(runs, sc); top = max(s for _, _, s, _ in rs)
        base = y + MB(max(1, round(unit * top))).getmetrics()[0]
        cx = x + bw - line_width(d, runs, unit, sc)
        for t, c, s, reg in rs:
            f = (MR if reg else MB)(max(1, round(unit * s)))
            d.text((cx, base), t, font=f, fill=c, anchor="ls")
            cx += d.textlength(t, font=f)
        y += unit * top * (1 + lead)
    return y

def block_size(d, lines, unit, lead=0.12, gaps=None):
    w = h = 0
    for i, (runs, sc, _) in enumerate(lines):
        if gaps and i in gaps: h += unit * gaps[i]
        w = max(w, line_width(d, runs, unit, sc)); h += unit * max(s for _, _, s, _ in runs_of(runs, sc)) * (1 + lead)
    return w, h

def fit(d, lines, maxw, maxh, gaps=None, start=400):
    u = start
    while u > 8:
        w, h = block_size(d, lines, u, gaps=gaps)
        if w <= maxw and h <= maxh: return u, w, h
        u -= 2
    return u, *block_size(d, lines, u, gaps=gaps)

def poster(w, h, fn, transparent=False, stack=True):
    im = Image.new("RGBA" if transparent else "RGB", (w, h), (0, 0, 0, 0) if transparent else bg); d = ImageDraw.Draw(im)
    lines = poster_lines(); friends, joanna, row = lines[:5], lines[5], lines[6]
    if stack == "hero":    # Steam lays the logo over the hero, so the hero carries only the friends, in a row
        row = [[(t + ("" if i == len(friends) - 1 else " "), c) for t, c in runs][0] for i, (runs, _, _) in enumerate(friends)]
        line = [(row, 1.0, False)]
        u, bw, bh = fit(d, line, w * 0.90, h * 0.30)
        draw_block(d, line, (w - bw) / 2, h * 0.14, u)
    elif stack:            # portrait or landscape: everything stacked, centred as one block
        gaps = {6: 0.45}
        portrait = h >= w
        u, bw, bh = fit(d, lines, w * 0.84, h * (0.80 if portrait else 0.78), gaps)
        x, y = (w - bw) / 2, (h - bh) / 2 - h * (0.03 if portrait else 0.04)
        draw_block(d, lines, x, y, u, gaps=gaps)
        fs = R(max(12, round(h * (0.024 if portrait else 0.04)))); sb = d.textbbox((0, 0), sub, font=fs)
        d.text(((w - (sb[2] - sb[0])) / 2, h - h * (0.05 if portrait else 0.04) - (sb[3] - sb[1])), sub, font=fs, fill=dim)
    else:                  # logo: the name and the modlist only
        right = [joanna, row]
        u, bw, bh = fit(d, right, w * 0.94, h * 0.90, {1: 0.3})
        draw_block(d, right, (w - bw) / 2, (h - bh) / 2, u, gaps={1: 0.3})
    im.save(os.path.join(out, fn))

# --- the plain card ----------------------------------------------------------
def wrap(d, text, f, w):
    words, lines, cur = text.split(), [], ""
    for wd in words:
        t = (cur + " " + wd).strip()
        if cur and d.textlength(t, font=f) > w: lines.append(cur); cur = wd
        else: cur = t
    return lines + [cur]
def card(w, h, ts, ss, fn):
    im = Image.new("RGB", (w, h), bg); d = ImageDraw.Draw(im); ft, fs = B(ts), R(ss)
    tl = wrap(d, title, ft, w * 0.86); boxes = [d.textbbox((0, 0), t, font=ft) for t in tl]
    sb = d.textbbox((0, 0), sub, font=fs); gap = ts * 0.25
    tot = sum(b[3] - b[1] for b in boxes) + gap * (len(tl) - 1) + ss * 0.8 + (sb[3] - sb[1]); y = (h - tot) / 2
    for t, b in zip(tl, boxes):
        d.text(((w - (b[2] - b[0])) / 2 - b[0], y - b[1]), t, font=ft, fill=fg); y += b[3] - b[1] + gap
    y += ss * 0.8 - gap; d.text(((w - (sb[2] - sb[0])) / 2 - sb[0], y - sb[1]), sub, font=fs, fill=dim)
    im.save(os.path.join(out, fn))
def logo(fn):
    lg = Image.new("RGBA", (1280, 360), (0, 0, 0, 0)); d = ImageDraw.Draw(lg); f = B(140)
    while d.textlength(title, font=f) > 1240: f = B(f.size - 8)
    b = d.textbbox((0, 0), title, font=f)
    d.text(((1280 - (b[2] - b[0])) / 2 - b[0], (360 - (b[3] - b[1])) / 2 - b[1]), title, font=f, fill=(240, 236, 228, 255), stroke_width=3, stroke_fill=(0, 0, 0, 200))
    lg.save(os.path.join(out, fn))

if mods is not None:
    poster(920, 430, f"{appid}.png"); poster(600, 900, f"{appid}p.png"); poster(1920, 620, f"{appid}_hero.png", stack="hero")
    poster(1280, 360, f"{appid}_logo.png", transparent=True, stack=False)
else:
    card(920, 430, 84, 30, f"{appid}.png"); card(600, 900, 80, 28, f"{appid}p.png"); card(1920, 620, 130, 44, f"{appid}_hero.png")
    logo(f"{appid}_logo.png")
print("art", appid)
