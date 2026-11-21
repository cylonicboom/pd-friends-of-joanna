#!/usr/bin/env python3
# deck-art.py OUTDIR APPID NAME ARCH [R,G,B] - text-only Steam Library art for a shortcut.
import sys, os
from PIL import Image, ImageDraw, ImageFont
out, appid, title, arch = sys.argv[1:5]
bg = tuple(int(x) for x in (sys.argv[5] if len(sys.argv) > 5 else "20,18,24").split(","))
bits = {"i686": "32-bit", "x86": "32-bit", "x86_64": "64-bit", "arm64": "64-bit", "aarch64": "64-bit"}.get(arch)
sub = f"{arch} ({bits}) dev build" if bits else f"{arch} dev build"
def font(names, size):
    for d in ("/usr/share/fonts/truetype/dejavu", "/usr/share/fonts/TTF", "/Library/Fonts", "/System/Library/Fonts/Supplemental"):
        for n in names:
            p = os.path.join(d, n)
            if os.path.exists(p): return ImageFont.truetype(p, size)
    return ImageFont.load_default(size)
B = lambda s: font(["DejaVuSans-Bold.ttf", "Arial Bold.ttf"], s); R = lambda s: font(["DejaVuSans.ttf", "Arial.ttf"], s)
lum = sum(bg) / 3; fg = (20, 20, 20) if lum > 140 else (240, 236, 228); dim = tuple((a + b) // 2 for a, b in zip(fg, bg))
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
card(920, 430, 84, 30, f"{appid}.png"); card(600, 900, 80, 28, f"{appid}p.png"); card(1920, 620, 130, 44, f"{appid}_hero.png")
lg = Image.new("RGBA", (1280, 360), (0, 0, 0, 0)); d = ImageDraw.Draw(lg); f = B(140)
while d.textlength(title, font=f) > 1240: f = B(f.size - 8)
b = d.textbbox((0, 0), title, font=f)
d.text(((1280 - (b[2] - b[0])) / 2 - b[0], (360 - (b[3] - b[1])) / 2 - b[1]), title, font=f, fill=(240, 236, 228, 255), stroke_width=3, stroke_fill=(0, 0, 0, 200))
lg.save(os.path.join(out, f"{appid}_logo.png")); print("art", appid)
