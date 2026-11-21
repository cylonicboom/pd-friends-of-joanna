"""Review sheets for gen.py: what would be (or was) generated, drawn so a
person can say yes or no at a glance. Faces are drawn the right way up."""
import os
import numpy as np
from PIL import Image, ImageDraw, ImageFont
import smlib as S, color as K
import gen

def font(n):
    try:
        return ImageFont.load_default(size=n)
    except TypeError:
        return ImageFont.load_default()

def up(a, k):
    im = Image.fromarray(a)
    return im.resize((im.width * k, im.height * k), Image.NEAREST)

def overlay(a, m):
    b = a.copy()
    b[~m] = (b[~m] * 0.2 + np.array([0, 0, 90])).astype(np.uint8)
    return b

def pack(cells, cols, path, bg=(25, 25, 40)):
    if not cells:
        return
    cw = max(c.width for c in cells) + 6
    ch = max(c.height for c in cells) + 6
    rows = (len(cells) + cols - 1) // cols
    sh = Image.new("RGB", (cols * cw, rows * ch), bg)
    for i, c in enumerate(cells):
        sh.paste(c, ((i % cols) * cw, (i // cols) * ch))
    sh.save(path)
    print(path, sh.size)

def head_cell(e, texid, a, tags, core, front=True, k=3, existing=False):
    h, w = a.shape[:2]
    # heads are stored chin-up; flip for the eye, and flip the tag rows with them
    img = up(a[::-1], k)
    ov = a.copy()
    if core is not None:
        ov[~core] = (ov[~core] * 0.35).astype(np.uint8)
    img2 = up(ov[::-1], k)
    cell = Image.new("RGB", (w * k * 2 + 4, h * k + 34), (25, 25, 40))
    cell.paste(img, (0, 34))
    cell.paste(img2, (w * k + 4, 34))
    d = ImageDraw.Draw(cell)
    for n, (x, y, r) in enumerate(tags):
        fy = h - 1 - y
        for ox in (0, w * k + 4):
            d.rectangle([ox + (x - r) * k, 34 + (fy - r) * k, ox + (x + r + 1) * k - 1, 34 + (fy + r + 1) * k - 1],
                        outline=(0, 255, 0) if not existing else (255, 0, 255))
    d.text((0, 0), e["file"][5:-1][:22], fill=(255, 255, 0), font=font(13))
    d.text((0, 16), "%s %04x%s" % ((e["mod"] or "vanilla").replace("mod_", "")[:10], texid, " TAGGED" if existing else "" if front else " not-front"),
           fill=(0, 255, 255), font=font(12))
    return cell

def body_cell(e, masks, k=2):
    items = sorted(masks.items())
    W = sum(a.shape[1] * k * 2 + 8 for _, (a, m) in items)
    H = max(a.shape[0] for _, (a, m) in items) * k + 30
    cell = Image.new("RGB", (max(W, 260), H), (25, 25, 40))
    d = ImageDraw.Draw(cell)
    d.text((0, 0), "%s  [%s]" % (e["file"], (e["mod"] or "vanilla").replace("mod_", "")), fill=(255, 255, 0), font=font(13))
    x = 0
    for texid, (a, m) in items:
        cell.paste(up(a, k), (x, 16))
        cell.paste(up(overlay(a, m), k), (x + a.shape[1] * k + 2, 16))
        d.text((x, H - 13), "%04x" % texid, fill=(0, 255, 255), font=font(11))
        x += a.shape[1] * k * 2 + 8
    return cell

def run(a):
    os.makedirs(a.out, exist_ok=True)
    cells = []
    side = []
    for e in gen.roster():
        if not gen.want_head(e) or gen.hand_tagged(e):
            continue
        r = gen.head_tags(a.cache, e)
        if r and r != "missing":
            (side if not r[4] else cells).append(head_cell(e, *r))
    cells.sort(key=lambda c: 0)
    for i in range(0, len(cells), 48):
        pack(cells[i:i + 48], 8, os.path.join(a.out, "heads-%02d.png" % (i // 48)))
    pack(side, 8, os.path.join(a.out, "heads-notfront.png"))
    rows = []
    for e in gen.roster():
        if not gen.want_body(e) or gen.hand_tagged(e):
            continue
        masks = gen.body_masks(a.cache, e)
        if masks:
            rows.append(body_cell(e, masks))
    for i in range(0, len(rows), 24):
        chunk = rows[i:i + 24]
        W = max(c.width for c in chunk)
        sh = Image.new("RGB", (W, sum(c.height + 6 for c in chunk)), (10, 10, 20))
        y = 0
        for c in chunk:
            sh.paste(c, (0, y))
            y += c.height + 6
        p = os.path.join(a.out, "bodies-%02d.png" % (i // 24))
        sh.save(p)
        print(p, sh.size)
