"""Skin segmentation for body textures and tag picking for head textures.
numpy + PIL only. Arrays are top-down in the engine's upload order, the
orientation `pdt tex2png` writes; sidecar PNGs are that flipped vertically."""
import numpy as np
import color as K

def _shift(m, dy, dx, fill=False):
    out = np.full_like(m, fill)
    h, w = m.shape
    ys, yd = (slice(0, h - dy), slice(dy, h)) if dy >= 0 else (slice(-dy, h), slice(0, h + dy))
    xs, xd = (slice(0, w - dx), slice(dx, w)) if dx >= 0 else (slice(-dx, w), slice(0, w + dx))
    out[yd, xd] = m[ys, xs]
    return out

def dilate(m, edge=False):
    out = m.copy()
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            out |= _shift(m, dy, dx, edge)
    return out

def erode(m, edge=True):
    out = m.copy()
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            out &= _shift(m, dy, dx, edge)
    return out

def components(m):
    """Label 4-connected components. Returns (labels, sizes) with label 0 = background."""
    h, w = m.shape
    lab = np.zeros((h, w), np.int32)
    sizes = [0]
    for y0 in range(h):
        for x0 in range(w):
            if not m[y0, x0] or lab[y0, x0]:
                continue
            n = len(sizes)
            stack = [(y0, x0)]
            lab[y0, x0] = n
            c = 0
            while stack:
                y, x = stack.pop()
                c += 1
                for yy, xx in ((y - 1, x), (y + 1, x), (y, x - 1), (y, x + 1)):
                    if 0 <= yy < h and 0 <= xx < w and m[yy, xx] and not lab[yy, xx]:
                        lab[yy, xx] = n
                        stack.append((yy, xx))
            sizes.append(c)
    return lab, np.array(sizes)

def skin_mask(rgb, anchor=None, tol=0.075):
    """Proposed skin region of a body texture.

    rgb: HxWx3 uint8. anchor: optional Oklab (a, b) of the body's known skin;
    when given, texels must also sit within `tol` of it in chroma so tan cloth
    beside pink skin is not swept in. Returns a bool mask.
    """
    lab = K.srgb8_to_oklab(rgb)
    m = K.skinlike(lab)
    if anchor is not None:
        d = np.hypot(lab[..., 1] - anchor[0], lab[..., 2] - anchor[1])
        m &= d < tol
    # close pinholes (creases, nails), then drop specks
    m = erode(dilate(m, False), True) | m
    lab_, sizes = components(m)
    keep = np.zeros_like(m)
    floor = max(6, int(0.015 * m.size))
    for n in range(1, len(sizes)):
        if sizes[n] >= floor:
            keep |= lab_ == n
    return keep

def local_std(L, r=2):
    """Std of L over a (2r+1)^2 window, edges clamped."""
    h, w = L.shape
    P = np.pad(L, r, mode="edge")
    acc = np.zeros_like(L)
    acc2 = np.zeros_like(L)
    n = 0
    for dy in range(2 * r + 1):
        for dx in range(2 * r + 1):
            v = P[dy:dy + h, dx:dx + w]
            acc += v
            acc2 += v * v
            n += 1
    mean = acc / n
    return np.sqrt(np.maximum(acc2 / n - mean * mean, 0))

def face_core(rgb):
    """The smooth, evenly lit skin of a head texture: skin-coloured, away from
    edges of the skin region (eyes, lips, hairline), low local contrast (hair
    is streaky, skin is not), and not in the shadow tail."""
    lab = K.srgb8_to_oklab(rgb)
    L = lab[..., 0]
    m = K.skinlike(lab, hmin=-8)
    # hair sits at the top of every head texture, front or profile, and a smooth
    # blonde or ginger fringe is skin-coloured. Rows are chin-up, so the top of
    # the head is the last rows.
    m[int(m.shape[0] * 0.74):] = False
    if m.sum() < 30:
        return None, lab
    # the dominant skin chroma: median of the skin-like texels, then a tight gate
    a0, b0 = np.median(lab[m][:, 1]), np.median(lab[m][:, 2])
    m &= np.hypot(lab[..., 1] - a0, lab[..., 2] - b0) < 0.035
    sd = local_std(L, 2)
    smooth = sd < max(0.025, np.percentile(sd[m], 55)) if m.any() else m
    core = erode(m & smooth, False)
    if core.sum() < 12:
        core = m & smooth
    if core.sum() < 6:
        return None, lab
    # largest few components only, so a stray smooth lock of hair does not count
    lab_, sizes = components(core)
    order = np.argsort(sizes[1:])[::-1] + 1
    keep = np.zeros_like(core)
    total = 0
    for n in order[:3]:
        if sizes[n] < max(6, 0.25 * sizes[order[0]]):
            break
        keep |= lab_ == n
        total += sizes[n]
    if not keep.any():
        return None, lab
    # deep shadow out (under the chin, beside the nose): the darkest tenth.
    # What is left still runs from the shaded side of the face to the lit
    # side, which is the range the matcher remaps a body onto.
    Lk = L[keep]
    keep &= L >= np.percentile(Lk, 10)
    return keep, lab

def pick_tags(rgb, n=5, front=False):
    """Up to n tag points (x, y, r=1) spread over the tone range of the face
    core, darkest to lightest. y is the top-down row, the engine's convention."""
    core, lab = face_core(rgb)
    if core is None:
        return [], None
    h, w = core.shape
    L = lab[..., 0]
    if front:
        # a face seen from the front: keep to the middle of it, clear of the
        # hairline, sideburns and jaw edge. Rows are chin-up (row 0 is the chin).
        win = np.zeros_like(core)
        win[int(h * 0.18):int(h * 0.78), int(w * 0.16):w - int(w * 0.16)] = True
        if (core & win).sum() >= 3 * n:
            core = core & win
    # a tag samples 3x3: its whole footprint must be core
    foot = erode(core, False)
    if foot.sum() < 3 * n:
        foot = core
    ys, xs = np.nonzero(foot)
    if len(ys) == 0:
        return [], core
    # 3x3 mean L at each candidate, the value the engine will measure
    P = np.pad(L, 1, mode="edge")
    m3 = sum(P[dy:dy + h, dx:dx + w] for dy in range(3) for dx in range(3)) / 9.0
    vals = m3[ys, xs]
    tags = []
    for q in np.linspace(3, 97, n):
        target = np.percentile(vals, q)
        order = np.argsort(np.abs(vals - target))
        for i in order[:40]:
            x, y = int(xs[i]), int(ys[i])
            if all(abs(x - tx) > 2 or abs(y - ty) > 2 for tx, ty, _ in tags):
                tags.append((x, y, 1))
                break
    return tags, core

def frontness(rgb):
    """How much a head texture looks like a face seen from the front: a face is
    mirror-symmetric in lightness, a profile or a strip of hair is not. 0..1.
    Flat fills score 0 - there is no range in them to tag."""
    L = K.srgb8_to_oklab(rgb)[..., 0]
    if L.std() < 0.03:
        return 0.0
    a = L - L.mean()
    b = a[:, ::-1]
    den = np.sqrt((a * a).sum() * (b * b).sum())
    return float(max(0.0, (a * b).sum() / den)) if den > 0 else 0.0

def eyes(rgb):
    """Evidence of a pair of eyes: two dark spots mirrored about the centre
    line with lit skin between them (the bridge of the nose) and lit skin on
    the cheeks under them. Returns a contrast in Oklab L; about 0.1 and up is
    a face. Symmetric hair and bare scalp score near zero - neither has dark
    spots with skin on three sides."""
    lab = K.srgb8_to_oklab(rgb)
    L = lab[..., 0]
    skin = K.skinlike(lab, hmin=-8)
    h, w = L.shape
    if h < 24 or w < 24 or skin.mean() < 0.25:
        return 0.0
    best = 0.0
    step = max(3, int(h * 0.13))
    for y in range(int(h * 0.28), int(h * 0.72)):
        mid = L[y - 1:y + 1, w // 2 - 1:w // 2 + 1]
        if not skin[y - 1:y + 1, w // 2 - 1:w // 2 + 1].all():
            continue
        for x in range(int(w * 0.14), int(w * 0.40)):
            e1 = L[y - 1:y + 1, x:x + 2].mean()
            e2 = L[y - 1:y + 1, w - 2 - x:w - x].mean()
            for cy in (y - step, y + step):
                if cy < 1 or cy >= h:
                    continue
                if not (skin[cy, x] and skin[cy, w - 1 - x]):
                    continue
                lit = min(mid.mean(), L[cy - 1:cy + 1, x:x + 2].mean(), L[cy - 1:cy + 1, w - 2 - x:w - x].mean())
                best = max(best, lit - max(e1, e2))
    return float(best)
