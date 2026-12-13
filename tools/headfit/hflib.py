"""Shared pieces for tools/headfit: read rig and vertex measurements out of
Perfect Dark head and body model files.

Everything here is a static read of model bytes. Positions are rest-pose sums of
POSITION node offsets down the tree (no animation, no rotation, no entry scale).
Nothing in this file proves how a head looks in game.

The roster and the model bytes come from tools/skinmatch/smlib.py; the node
loader is tools/pdhead (smlib.P).
"""
import hashlib, os, re, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools", "skinmatch"))
import smlib  # noqa: E402

P = smlib.P

T_POSITION, T_DISTANCE, T_BBOX, T_TOGGLE, T_HEADSPOT, T_DL = 0x02, 0x08, 0x0a, 0x12, 0x17, 0x18
VTX_SIZE = 12          # include/PR/gbi.h Vtx: s16 x,y,z; u8 flags, colour; s16 s,t
SKEL_CHR, SKEL_HEAD = 9, 13
PART_HEADSPOT = 4      # part number of the HEADSPOT node in a body's parts table
GE_MOD = "mod_gex_characters"

# ------------------------------------------------------------------ roster

def _mod_extras(mod):
    """scale / yoffset / height per HeadsAndBodies block, same block order as
    smlib.mod_roster() (which does not carry these keys)."""
    out = []
    txt = open(os.path.join(smlib.MODS, mod, "modconfig.txt"), errors="replace").read()
    for blk in re.finditer(r"^HeadsAndBodies\s*\{(.*?)^\}", txt, flags=re.S | re.M):
        kv = {}
        for line in blk.group(1).splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split(None, 1)
            if len(parts) == 2:
                kv[parts[0]] = parts[1].strip().strip('"')
        if "filenum" not in kv:
            continue
        out.append(kv)
    return out

def _vanilla_extras():
    """index -> (scale, animscale) from g_HeadsAndBodiesOriginal."""
    src = open(os.path.join(REPO, "src/game/modeldata/robot.c")).read()
    body = src[src.index("g_HeadsAndBodiesOriginal[] = {"):]
    body = body[:body.index("\n};")]
    body = re.sub(r"#if VERSION >= VERSION_NTSC_1_0\n(.*?)#else\n.*?#endif\n", r"\1", body, flags=re.S)
    out = {}
    for m in re.finditer(r"/\*0x([0-9a-f]{4})\*/[^\n]*?FILE_\w+,\s*([0-9.]+),\s*([0-9.]+)", body):
        out[int(m.group(1), 16)] = (m.group(2), m.group(3))
    return out

def stem(e):
    """A filenum with the per-mod copy suffix and the trailing Z removed, lower
    case: mod_aio_characters names its copy of CheadxeniaZ
    Cheadxenia_aio_charactersZ."""
    f = e["file"].lower()
    if f.endswith("z"):
        f = f[:-1]
    if e["mod"] and e["mod"].startswith("mod_"):
        suf = "_" + e["mod"][4:].lower()
        if f.endswith(suf):
            f = f[:-len(suf)]
    return f

def roster():
    """Every HeadsAndBodies entry (vanilla table, then each mod in name order),
    as smlib gives them, plus entry_scale / animscale / yoffset as strings
    ('' when the entry does not set one)."""
    out = []
    vx = _vanilla_extras()
    for e in smlib.vanilla_roster():
        s, a = vx.get(e["index"], ("", ""))
        e.update(entry_scale=s, animscale=a, yoffset="")
        out.append(e)
    mods = smlib.mod_roster()
    extras = {}
    counters = {}
    for e in mods:
        if e["mod"] not in extras:
            extras[e["mod"]] = _mod_extras(e["mod"])
            counters[e["mod"]] = 0
        kv = extras[e["mod"]][counters[e["mod"]]]
        counters[e["mod"]] += 1
        if kv["filenum"] != e["file"]:
            raise RuntimeError("modconfig block order drifted from smlib.mod_roster in " + e["mod"])
        e.update(entry_scale=kv.get("scale", ""), animscale=kv.get("animscale", ""),
                 yoffset=kv.get("yoffset", ""))
        out.append(e)
    return out

_cache = {}

def load(e):
    """(model bytes unzipped, where, md5 of the unzipped bytes) or (None, None, '')."""
    key = (e["mod"], e["rom"], e["file"])
    if key not in _cache:
        try:
            raw, where = smlib.model_bytes(e)
        except SystemExit:
            raw, where = None, None
        if raw is None:
            _cache[key] = (None, None, "")
        else:
            d = P.rare_unzip(raw) or raw
            _cache[key] = (d, where, hashlib.md5(d).hexdigest())
    return _cache[key]

# ------------------------------------------------------------------ tree

def u32(d, o):
    return struct.unpack_from(">I", d, o)[0]

def parent_off(d, o):
    return u32(d, o + 8) & 0xffffff

def parts(d, md):
    """part number -> node offset, from the modeldef's parts table."""
    base = u32(d, 8) & 0xffffff
    n = md["numparts"]
    out = {}
    if not base:
        return out
    for i in range(n):
        ptr = u32(d, base + 4 * i) & 0xffffff
        num = struct.unpack_from(">h", d, base + 4 * n + 2 * i)[0]
        out[num] = ptr
    return out

def position(d, n):
    """POSITION rodata. Callers mask the node type with 0xff first: GE-rig
    bodies carry type 0x102 on some position nodes."""
    x, y, z = struct.unpack_from(">3f", d, n["rodata"])
    part, m0, m1, m2 = struct.unpack_from(">Hhhh", d, n["rodata"] + 12)
    return dict(x=x, y=y, z=z, part=part, m0=m0, m1=m1, m2=m2)

def tree(d, md):
    """P.walk plus, per node: 'anc' (list of ancestor nodes, root first),
    't' (type & 0xff), 'lowlod' (under a DISTANCE node whose near > 0) and
    'toggle' (under a TOGGLE node)."""
    nodes = P.walk(d, md["root"])
    stack = []
    for n in nodes:
        del stack[n["depth"]:]
        n["anc"] = list(stack)
        n["t"] = n["type"] & 0xff
        n["lowlod"] = False
        n["toggle"] = False
        for a in stack:
            if a["t"] == T_DISTANCE and struct.unpack_from(">f", d, a["rodata"])[0] > 0:
                n["lowlod"] = True
            if a["t"] == T_TOGGLE:
                n["toggle"] = True
        stack.append(n)
    return nodes

def abspos(d, n, legacy=False):
    """Rest-pose position of a node: the sum of POSITION offsets from the root
    down to and including the node. legacy=True skips nodes whose raw type is
    not exactly 0x02 (i.e. the 0x102 ones) -- this reproduces the numbers the
    first hand measurements used, and is kept only so they can be matched."""
    x = y = z = 0.0
    for a in n["anc"] + [n]:
        if a["t"] != T_POSITION:
            continue
        if legacy and a["type"] != T_POSITION:
            continue
        p = position(d, a)
        x += p["x"]; y += p["y"]; z += p["z"]
    return x, y, z

def bbox(d, n):
    return struct.unpack_from(">i6f", d, n["rodata"])

# ------------------------------------------------------------------ meshes

def dl_mesh(d, n):
    """(vertices, triangles) for a DL node, by running its opaque and
    translucent display lists against a 16-slot vertex buffer.

    vertices: {(file offset, matrix index): (x, y, z, matrix index)}
    triangles: [((x, y, z, m), (x, y, z, m), (x, y, z, m))]

    G_MTX (0x01) with a segment-3 address selects the matrix
    (index = (w1 & 0xffffff) // 0x40). G_VTX (0x04) loads ((w0>>20)&0xf)+1
    vertices into the buffer from slot (w0>>16)&0xf; its segment-4 address is
    an offset into this node's own vertex array. G_TRI4 (0xb1) draws up to
    four triangles of buffer slots (src/include/gbiex.h gSPTri4); a triangle
    naming a slot twice is padding. 0xb8 ends the list."""
    ro = n["rodata"]
    vbase = u32(d, ro + 12) & 0xffffff
    verts, tris = {}, []
    for g in struct.unpack_from(">II", d, ro):
        if not g or (g >> 24) != 5:
            continue
        o = g & 0xffffff
        cur = None
        buf = [None] * 16
        k = 0
        while o + 8 <= len(d) and k < 4000:
            w0, w1 = struct.unpack_from(">II", d, o)
            c = w0 >> 24
            k += 1
            if c == 0x01 and (w1 >> 24) == 3:
                cur = (w1 & 0xffffff) // 0x40
            elif c == 0x04:
                nv = ((w0 >> 20) & 0xf) + 1
                v0 = (w0 >> 16) & 0xf
                a = vbase + (w1 & 0xffffff) if (w1 >> 24) == 4 else (w1 & 0xffffff)
                for i in range(nv):
                    vo = a + i * VTX_SIZE
                    if vo + VTX_SIZE > len(d) or v0 + i > 15:
                        break
                    x, y, z = struct.unpack_from(">3h", d, vo)
                    verts[(vo, cur)] = (x, y, z, cur)
                    buf[v0 + i] = (x, y, z, cur)
            elif c == 0xb1:
                for i in range(4):
                    a = (w1 >> (8 * i)) & 0xf
                    b = (w1 >> (8 * i + 4)) & 0xf
                    cc = (w0 >> (4 * i)) & 0xf
                    if a == b or b == cc or a == cc:
                        continue
                    t = (buf[a], buf[b], buf[cc])
                    if None not in t:
                        tris.append(t)
            elif c == 0xb8:
                break
            o += 8
    return verts, tris

def ext(vals):
    return (min(vals), max(vals)) if vals else ("", "")

def edges_of(tris):
    """{(vertex, vertex) sorted: number of triangles using it}; a vertex is
    (x, y, z, matrix), so duplicates split for texturing weld together."""
    out = {}
    for t in tris:
        for i in range(3):
            a, b = t[i], t[(i + 1) % 3]
            if a == b:
                continue
            k = (a, b) if a <= b else (b, a)
            out[k] = out.get(k, 0) + 1
    return out

def geom_hash(tris, extra=()):
    """md5 over the welded triangle set (and anything in extra): two files
    with different bytes but the same mesh get the same hash."""
    key = sorted(tuple(sorted((v[0], v[1], v[2], _mkey(v[3])) for v in t)) for t in tris)
    return hashlib.md5(repr((key, extra)).encode()).hexdigest()

def _mkey(m):
    return -1 if m is None else m

def boundary_vertices(edges, keep=lambda v: True):
    """Vertices on edges used by exactly one triangle (an open rim)."""
    out = set()
    for (a, b), c in edges.items():
        if c == 1 and keep(a) and keep(b):
            out.add(a); out.add(b)
    return out

# ------------------------------------------------------------------ bodies

def measure_body(d):
    md = P.modeldef(d)
    nodes = tree(d, md)
    r = dict(skel=md["skel"] & 0xffff, nummatrices=md["nummatrices"], model_scale=md["scale"])
    by_off = {n["off"]: n for n in nodes}
    ps = parts(d, md)
    hs = by_off.get(ps.get(PART_HEADSPOT, 0))
    if hs is None or hs["t"] != T_HEADSPOT:
        hs = next((n for n in nodes if n["t"] == T_HEADSPOT), None)
        r["headspot_via"] = "scan" if hs else "none"
    else:
        r["headspot_via"] = "part4"
    pos_nodes = [n for n in nodes if n["t"] == T_POSITION]
    r["n_position"] = len(pos_nodes)
    r["n_position_0x102"] = sum(1 for n in pos_nodes if n["type"] != T_POSITION)
    if pos_nodes:
        r["foot_y"] = min(abspos(d, n)[1] for n in pos_nodes)
        plain = [n for n in pos_nodes if n["type"] == T_POSITION]
        if plain:
            r["foot_y_legacy"] = min(abspos(d, n, True)[1] for n in plain)
    neck = None
    if hs is not None:
        r["headspot_x"], r["headspot_y"], r["headspot_z"] = abspos(d, hs)
        r["headspot_y_legacy"] = abspos(d, hs, True)[1]
        chain = [a for a in hs["anc"] if a["t"] == T_POSITION]
        if chain:
            neck = chain[-1]
            r["neck_mtx"] = position(d, neck)["m0"]
            r["neck_local_y"] = position(d, neck)["y"]
        if len(chain) > 1:
            r["torso_mtx"] = position(d, chain[-2])["m0"]
        if "foot_y" in r:
            r["standing_h"] = r["headspot_y"] - r["foot_y"]
    # shoulders: POSITION nodes whose rodata part field is 3 / 4 and whose
    # parent position is the neck's parent (the torso)
    torso_off = None
    if neck is not None:
        tc = [a for a in neck["anc"] if a["t"] == T_POSITION]
        torso_off = tc[-1]["off"] if tc else None
    for n in pos_nodes:
        p = position(d, n)
        pc = [a for a in n["anc"] if a["t"] == T_POSITION]
        if torso_off and p["part"] in (3, 4) and pc and pc[-1]["off"] == torso_off:
            tag = "shoulder_l" if p["part"] == 3 else "shoulder_r"
            x, y, z = abspos(d, n)
            r[tag + "_x"], r[tag + "_y"], r[tag + "_z"] = x, y, z
    if "shoulder_l_x" in r and "shoulder_r_x" in r:
        r["shoulder_span"] = r["shoulder_l_x"] - r["shoulder_r_x"]
    # the body's own head hitbox: BBOX whose nearest POSITION ancestor owns matrix 0
    for n in nodes:
        if n["t"] != T_BBOX:
            continue
        pc = [a for a in n["anc"] if a["t"] == T_POSITION]
        if pc and position(d, pc[-1])["m0"] == 0:
            b = bbox(d, n)
            r["hb_hitpart"] = b[0]
            for k, v in zip(("hb_xmin", "hb_xmax", "hb_ymin", "hb_ymax", "hb_zmin", "hb_zmax"), b[1:]):
                r[k] = v
            break
    # neck stub: vertices of the highest LOD drawn with matrix 0
    verts, tris = {}, []
    for n in nodes:
        if n["t"] != T_DL or n["lowlod"]:
            continue
        v, t = dl_mesh(d, n)
        verts.update(v); tris.extend(t)
    stub = [v for v in verts.values() if v[3] == 0]
    r["geom"] = geom_hash(tris, tuple((round(position(d, n)["x"], 2), round(position(d, n)["y"], 2),
                                       round(position(d, n)["z"], 2), n["type"]) for n in pos_nodes))
    r["verts_drawn"] = len(verts)
    r["tris_drawn"] = len(tris)
    r["stub_n"] = len(stub)
    if stub:
        xs = [v[0] for v in stub]; ys = [v[1] for v in stub]; zs = [v[2] for v in stub]
        r["stub_xmin"], r["stub_xmax"] = ext(xs)
        r["stub_ymin"], r["stub_ymax"] = ext(ys)
        r["stub_zmin"], r["stub_zmax"] = ext(zs)
        rim = boundary_vertices(edges_of(tris), lambda v: v[3] == 0)
        r["collar_via"] = "rim"
        if len(rim) < 3:
            tol = max(3.0, 0.10 * (max(ys) - min(ys)))
            rim = set(v for v in stub if v[1] >= max(ys) - tol)
            r["collar_via"] = "top"
        r["collar_n"] = len(rim)
        r["collar_ymin"], r["collar_ymax"] = ext([v[1] for v in rim])
        r["collar_w"] = max(v[0] for v in rim) - min(v[0] for v in rim)
        r["collar_d"] = max(v[2] for v in rim) - min(v[2] for v in rim)
    return r

# GE rig fingerprints as first measured by hand: (nummatrices, HEADSPOT y,
# lowest POSITION y), both sums taken WITHOUT the 0x102 position nodes
# (the "legacy" sums above). bucket = the proposed HeadsAndBodies type.
GE_RIGS = [
    ("GE male guard",        20, 480.4, -106.9, 6),
    ("GE Bond",              20, 471.9, -112.3, 6),
    # ten Bond bodies per mod read -111.6 at the foot; hers, 2026-12-12: Bond
    ("GE Bond",              20, 471.9, -111.6, 6),
    ("GE Natalya",           20, 476.1, -103.2, 7),
    ("GE Xenia",             20, 492.0, -106.9, 7),
    ("GE female civilian",   20, 410.8,  -94.6, 8),
    ("GE female scientist",  20, 437.8,  -97.9, 8),
    ("GE Mayday",            20, 547.9, -106.9, 9),
    ("GE Jaws",              20, 576.0, -128.1, 10),
    ("GE small",             20, 378.5,  -85.2, 11),
]
BUCKET_NAMES = {6: "GE male", 7: "GE female", 8: "GE female short", 9: "GE female tall",
                10: "GE giant", 11: "GE small"}

def match_rig(r, tol=0.1):
    """(rig name, bucket) for a measured body: one of GE_RIGS, or ('PD', '')
    for a 19-matrix rig, or ('unknown', ''). A GE rig must match within tol on
    both legacy sums; nothing is rounded to the nearest known rig."""
    if r.get("skel") != SKEL_CHR or "headspot_y_legacy" not in r:
        return "unknown", ""
    if r["nummatrices"] == 19:
        return "PD", ""
    for name, nm, hy, fy, b in GE_RIGS:
        if (r["nummatrices"] == nm and abs(r["headspot_y_legacy"] - hy) <= tol
                and abs(r.get("foot_y_legacy", 9e9) - fy) <= tol):
            return name, b
    return "unknown", ""

# ------------------------------------------------------------------ heads

NLEVELS = 32       # horizontal cuts through the head
NECK_BAND = 1.10   # a cut still counts as neck while it is within 10% of the narrowest
PART_HEAD_HAT = 1  # MODELPART_HEAD_HAT (src/include/constants.h)

def cut(edges, y):
    """x and z extents of the mesh where the plane at height y cuts it."""
    xs, zs = [], []
    for (a, b) in edges:
        if (a[1] - y) * (b[1] - y) < 0:
            t = (y - a[1]) / (b[1] - a[1])
            xs.append(a[0] + t * (b[0] - a[0]))
            zs.append(a[2] + t * (b[2] - a[2]))
    if len(xs) < 2:
        return None
    return min(xs), max(xs), min(zs), max(zs)

def measure_head(d):
    """See README.md for what each key means and for the skull/neck split."""
    md = P.modeldef(d)
    nodes = tree(d, md)
    r = dict(skel=md["skel"] & 0xffff, nummatrices=md["nummatrices"], model_scale=md["scale"])
    r["n_position"] = sum(1 for n in nodes if n["t"] == T_POSITION)
    bb = next((n for n in nodes if n["t"] == T_BBOX), None)
    if bb is not None:
        b = bbox(d, bb)
        r["bbox_hitpart"] = b[0]
        for k, v in zip(("bbox_xmin", "bbox_xmax", "bbox_ymin", "bbox_ymax", "bbox_zmin", "bbox_zmax"), b[1:]):
            r[k] = v
    r["has_hat"] = int(PART_HEAD_HAT in parts(d, md))
    core, togg, tris = {}, {}, []
    for n in nodes:
        if n["t"] != T_DL or n["lowlod"]:
            continue
        v, t = dl_mesh(d, n)
        if n["toggle"]:
            togg.update(v)
        else:
            core.update(v); tris.extend(t)
    allv = list(core.values()) + list(togg.values())
    r["dl_matrices"] = "/".join(str(m) for m in sorted(set(_mkey(v[3]) for v in allv)))
    r["verts"] = len(allv)
    r["verts_toggle"] = len(togg)
    r["tris"] = len(tris)
    r["geom"] = geom_hash(tris, tuple(sorted(togg.values(), key=lambda v: (v[0], v[1], v[2], _mkey(v[3])))))
    if not allv:
        r["split_flag"] = "no vertices"
        return r
    r["vx_min"], r["vx_max"] = ext([v[0] for v in allv])
    r["vy_min"], r["vy_max"] = ext([v[1] for v in allv])
    r["vz_min"], r["vz_max"] = ext([v[2] for v in allv])
    if togg:
        r["toggle_ymin"], r["toggle_ymax"] = ext([v[1] for v in togg.values()])
    v = list(core.values()) or allv
    ys = [p[1] for p in v]
    zs = [p[2] for p in v]
    ymin, ymax = min(ys), max(ys)
    zmin, zmax = min(zs), max(zs)
    H = ymax - ymin
    r["crown_y"] = ymax
    r["base_y"] = ymin
    flags = []
    if not tris or H == 0 or zmax == zmin:
        r["split_flag"] = "no triangles"
        return r
    # where the lowest part of the mesh sits front to back (+z is the front:
    # a body's toes point to +z)
    low = [p for p in v if p[1] <= ymin + 0.06 * H]
    zf = (sum(p[2] for p in low) / len(low) - zmin) / (zmax - zmin)
    r["base_zfrac"] = zf
    r["base_kind"] = "chin" if zf >= 0.6 else ("back" if zf <= 0.4 else "mid")
    edges = edges_of(tris)
    step = H / NLEVELS
    level = [ymin + (i + 0.5) * step for i in range(NLEVELS)]
    cuts = [cut(edges, y) for y in level]
    width = [None if c is None else c[1] - c[0] for c in cuts]
    r["profile"] = " ".join("%d:%s" % (round(level[i]), "-" if w is None else "%d" % round(w))
                            for i, w in enumerate(width))
    cand = [i for i, w in enumerate(width) if w is not None]
    if not cand:
        r["split_flag"] = "no cuts"
        return r
    wi = max(cand, key=lambda i: (width[i], i))
    r["skull_w"] = width[wi]
    r["skull_w_y"] = level[wi]
    # nape: the lowest cut that reaches the rear quarter of the head
    for i in cand:
        if cuts[i][2] <= zmin + 0.25 * (zmax - zmin):
            r["nape_y"] = level[i]
            break
    # neck rim: open edges in the lower half; open edges in the upper half
    # mean the crown is cut away (under a hat part)
    rim = boundary_vertices(edges)
    lower = [p for p in rim if p[1] < ymin + 0.5 * H]
    r["rim_upper_n"] = len(rim) - len(lower)
    r["rim_n"] = len(lower)
    if len(lower) >= 3:
        r["rim_y"] = sum(p[1] for p in lower) / len(lower)
        r["rim_ymin"], r["rim_ymax"] = ext([p[1] for p in lower])
        r["rim_xmin"], r["rim_xmax"] = ext([p[0] for p in lower])
        r["rim_zmin"], r["rim_zmax"] = ext([p[2] for p in lower])
        r["rim_w"] = r["rim_xmax"] - r["rim_xmin"]
        r["rim_d"] = r["rim_zmax"] - r["rim_zmin"]
    else:
        flags.append("no neck rim found")
    if togg and max(p[1] for p in togg.values()) > ymax + 2:
        flags.append("toggle part above crown: crown_y is a lower bound")
    # width rule: narrowest cut below the widest, then up while within NECK_BAND
    below = [i for i in cand if i < wi]
    wsplit = None
    if below:
        ni = min(below, key=lambda i: (width[i], -i))
        top = ni
        for i in range(ni + 1, wi):
            if width[i] is None:
                continue
            if width[i] <= NECK_BAND * width[ni]:
                top = i
            else:
                break
        wsplit = level[top] + 0.5 * step
        r["neck_min_w"] = width[ni]
        r["neck_min_w_y"] = level[ni]
        r["wsplit_y"] = wsplit
        r["wsplit_top_cut"] = top
    if r["base_kind"] == "chin":
        split, r["split_rule"] = float(ymin), "chin"
    elif wsplit is not None:
        split, r["split_rule"] = wsplit, "width"
        flags.append("base is not a chin: split by width rule")
    else:
        split, r["split_rule"] = float(ymin), "none"
        flags.append("no split found")
    r["split_y"] = split
    r["skull_h"] = ymax - split
    r["neck_len"] = split - ymin
    sk = [c for i, c in enumerate(cuts) if c is not None and level[i] > split]
    lo, hi = split + 0.25 * (ymax - split), split + 0.75 * (ymax - split)
    mid = sorted(c[1] - c[0] for i, c in enumerate(cuts) if c is not None and lo <= level[i] <= hi)
    if mid:
        r["mid_w"] = mid[len(mid) // 2] if len(mid) % 2 else 0.5 * (mid[len(mid) // 2 - 1] + mid[len(mid) // 2])
    if sk:
        r["skull_zmin"] = min(c[2] for c in sk)
        r["skull_zmax"] = max(c[3] for c in sk)
        r["skull_d"] = r["skull_zmax"] - r["skull_zmin"]
    r["split_flag"] = "; ".join(flags)
    return r
