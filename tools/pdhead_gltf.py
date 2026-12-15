"""Minimal glTF 2.0 reader for pdhead: positions, triangles, UVs and materials.

Reads .gltf (JSON with external or embedded buffers) and .glb. Node transforms
are applied, so a mesh moved or scaled in Blender comes in where it was left.
Only what `pdhead build` needs is read; anything else in the file is ignored.
"""
import base64, json, math, os, struct

GLB_MAGIC = 0x46546C67   # "glTF"
CHUNK_JSON, CHUNK_BIN = 0x4E4F534A, 0x004E4942

COMPONENT = {5120: "b", 5121: "B", 5122: "h", 5123: "H", 5125: "I", 5126: "f"}
WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}
MODE_TRIANGLES = 4

def _load(path):
    raw = open(path, "rb").read()
    if len(raw) >= 12 and struct.unpack_from("<I", raw)[0] == GLB_MAGIC:
        off, js, binchunk = 12, None, None
        while off + 8 <= len(raw):
            n, typ = struct.unpack_from("<II", raw, off)
            body = raw[off+8:off+8+n]
            if typ == CHUNK_JSON: js = json.loads(body)
            elif typ == CHUNK_BIN and binchunk is None: binchunk = body
            off += 8 + n
        if js is None:
            raise ValueError("%s: a .glb with no JSON chunk" % path)
        return js, binchunk
    return json.loads(raw), None

def _buffers(g, path, binchunk):
    d, out = os.path.dirname(path), []
    for i, b in enumerate(g.get("buffers", [])):
        u = b.get("uri")
        if u is None:
            if binchunk is None:
                raise ValueError("%s: buffer %d has no uri and the file has no binary chunk" % (path, i))
            out.append(binchunk)
        elif u.startswith("data:"):
            out.append(base64.b64decode(u.split(",", 1)[1]))
        else:
            out.append(open(os.path.join(d, u), "rb").read())
    return out

def _accessor(g, bufs, i):
    a = g["accessors"][i]
    if "bufferView" not in a:
        return [(0,) * WIDTH[a["type"]]] * a["count"]       # sparse/zero-filled: all zeros
    v = g["bufferViews"][a["bufferView"]]
    n, f = WIDTH[a["type"]], COMPONENT[a["componentType"]]
    size = struct.calcsize(f)
    stride = v.get("byteStride") or size * n
    off = v.get("byteOffset", 0) + a.get("byteOffset", 0)
    buf = bufs[v["buffer"]]
    rows = [struct.unpack_from("<%d%s" % (n, f), buf, off + k*stride) for k in range(a["count"])]
    if a.get("normalized") and f != "f":
        top = float((1 << (8*size - (1 if f.islower() else 0))) - 1)
        rows = [tuple(x / top for x in r) for r in rows]
    return rows

# 4x4 column-major matrices, as glTF stores them
def _mul(a, b):
    return [sum(a[r + 4*k] * b[k + 4*c] for k in range(4)) for c in range(4) for r in range(4)]

def _trs(node):
    if "matrix" in node:
        return list(node["matrix"])
    tx, ty, tz = node.get("translation", (0, 0, 0))
    qx, qy, qz, qw = node.get("rotation", (0, 0, 0, 1))
    sx, sy, sz = node.get("scale", (1, 1, 1))
    r = [1 - 2*(qy*qy + qz*qz), 2*(qx*qy + qz*qw),     2*(qx*qz - qy*qw),
         2*(qx*qy - qz*qw),     1 - 2*(qx*qx + qz*qz), 2*(qy*qz + qx*qw),
         2*(qx*qz + qy*qw),     2*(qy*qz - qx*qw),     1 - 2*(qx*qx + qy*qy)]
    return [r[0]*sx, r[1]*sx, r[2]*sx, 0,
            r[3]*sy, r[4]*sy, r[5]*sy, 0,
            r[6]*sz, r[7]*sz, r[8]*sz, 0,
            tx, ty, tz, 1]

def _apply(m, p):
    x, y, z = p
    return (m[0]*x + m[4]*y + m[8]*z + m[12],
            m[1]*x + m[5]*y + m[9]*z + m[13],
            m[2]*x + m[6]*y + m[10]*z + m[14])

IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]

def _mesh_nodes(g):
    """(node index, world matrix) for every node with a mesh, in scene order."""
    nodes = g.get("nodes", [])
    scenes = g.get("scenes") or [{"nodes": list(range(len(nodes)))}]
    roots = scenes[g.get("scene", 0)].get("nodes", [])
    out, seen = [], set()
    def walk(i, parent):
        if i in seen:
            raise ValueError("node %d appears twice in the node tree" % i)
        seen.add(i)
        m = _mul(parent, _trs(nodes[i]))
        if "mesh" in nodes[i]:
            out.append((i, m))
        for c in nodes[i].get("children", []):
            walk(c, m)
    for r in roots:
        walk(r, IDENTITY)
    return out

def png_size(path):
    """(width, height) from a PNG's header, or None if it isn't a readable PNG."""
    try:
        with open(path, "rb") as f:
            head = f.read(24)
    except OSError:
        return None
    if head[:8] != b"\x89PNG\r\n\x1a\n" or head[12:16] != b"IHDR":
        return None
    return struct.unpack(">II", head[16:24])

def read_mesh(path):
    """Positions, triangles, UVs, per-face material, and each material's image.

    Returns (pos, tris, uv, uvindex, materials, images, info) in the shape
    pdhead_fbx.read_mesh uses, plus info: a list with one dict per material,
    {"name", "image_path", "texid"} where texid is the material's
    extras.pd_texid (set by pdasset export and kept through Blender) or None.
    """
    g, binchunk = _load(path)
    bufs = _buffers(g, path, binchunk)
    d = os.path.dirname(path)

    gmats = g.get("materials", [])
    matindex, info, images = {}, [], []
    def material(mi):
        if mi not in matindex:
            m = gmats[mi] if mi is not None else {}
            img = None
            t = ((m.get("pbrMetallicRoughness") or {}).get("baseColorTexture") or {}).get("index")
            if t is not None:
                src = g["textures"][t].get("source")
                if src is not None:
                    im = g["images"][src]
                    if "uri" in im and not im["uri"].startswith("data:"):
                        img = im["uri"]
                    else:
                        img = im.get("name")
            matindex[mi] = len(info)
            images.append(os.path.basename(img) if img else None)
            info.append({"name": m.get("name") or ("material %s" % mi),
                         "image_path": os.path.join(d, img) if img else None,
                         "texid": (m.get("extras") or {}).get("pd_texid")})
        return matindex[mi]

    pos, uv, tris, mat = [], [], [], []
    for ni, world in _mesh_nodes(g):
        node = g["nodes"][ni]
        mesh = g["meshes"][node["mesh"]]
        for pi, p in enumerate(mesh["primitives"]):
            where = "mesh %r (node %r) part %d" % (mesh.get("name"), node.get("name"), pi)
            if p.get("mode", MODE_TRIANGLES) != MODE_TRIANGLES:
                raise ValueError("%s is drawn as lines or points, not triangles; "
                                 "only faces can become a model" % where)
            attrs = p["attributes"]
            if "TEXCOORD_0" not in attrs:
                raise ValueError("%s has no UV map. Unwrap it in Blender "
                                 "(UV > Unwrap) and export again" % where)
            base = len(pos)
            pos += [_apply(world, v) for v in _accessor(g, bufs, attrs["POSITION"])]
            uv += [tuple(t) for t in _accessor(g, bufs, attrs["TEXCOORD_0"])]
            n = len(pos) - base
            idx = ([r[0] for r in _accessor(g, bufs, p["indices"])]
                   if "indices" in p else list(range(n)))
            if len(idx) % 3:
                raise ValueError("%s has %d indices, not a multiple of three" % (where, len(idx)))
            mi = material(p.get("material"))
            for k in range(0, len(idx), 3):
                tris.append([(base + idx[k+j], base + idx[k+j]) for j in range(3)])
                mat.append(mi)
    if not tris:
        raise ValueError("%s: no triangles in any mesh" % path)
    return pos, tris, uv, list(range(len(uv))), mat, images, info

# ── writing ──────────────────────────────────────────────────────────

def write(out, parts, texsizes, imgdir, source, skel, flip_v=False):
    """Write parts as a glTF 2.0 file with an embedded buffer.

    parts: [{"node": off, "name": str, "groups": {texid: [tri, ...]}}] where
    each tri is three (x, y, z, s, t) vertices in model units and S/T as the
    display list has them (1/32 texel). One glTF node per model node, carrying
    extras.pd_node; one material per texture id, carrying extras.pd_texid,
    whose image is <imgdir>/<texid>.png. UVs are v = t / (32 * height), the
    same top-left origin glTF uses, unless flip_v asks for 1 - v.
    """
    buf, views, accs, meshes, nodes, mats, images, textures = bytearray(), [], [], [], [], {}, [], []
    def view(data, target):
        while len(buf) % 4:
            buf.append(0)
        views.append({"buffer": 0, "byteOffset": len(buf), "byteLength": len(data), "target": target})
        buf.extend(data)
        return len(views) - 1
    ntris = 0
    for p in parts:
        prims = []
        for texid, tris in p["groups"].items():
            if texid not in mats:
                images.append({"uri": "%s/%04x.png" % (imgdir, texid) if imgdir else "%04x.png" % texid})
                textures.append({"source": len(images) - 1, "sampler": 0})
                mats[texid] = len(mats)
            w, h = texsizes.get(texid, (32, 32))
            pos, uv = [], []
            for tri in tris:
                for (x, y, z, s, t) in tri:
                    v = t / (32.0 * h)
                    pos += [x, y, z]
                    uv += [s / (32.0 * w), 1.0 - v if flip_v else v]
            n = len(pos) // 3
            ntris += n // 3
            pv = view(struct.pack("<%df" % len(pos), *pos), 34962)
            uvv = view(struct.pack("<%df" % len(uv), *uv), 34962)
            iv = view(struct.pack("<%dI" % n, *range(n)), 34963)
            xs, ys, zs = pos[0::3], pos[1::3], pos[2::3]
            accs += [{"bufferView": pv, "componentType": 5126, "count": n, "type": "VEC3",
                      "min": [min(xs), min(ys), min(zs)], "max": [max(xs), max(ys), max(zs)]},
                     {"bufferView": uvv, "componentType": 5126, "count": n, "type": "VEC2"},
                     {"bufferView": iv, "componentType": 5125, "count": n, "type": "SCALAR"}]
            a = len(accs)
            prims.append({"attributes": {"POSITION": a - 3, "TEXCOORD_0": a - 2},
                          "indices": a - 1, "material": mats[texid]})
        if prims:
            meshes.append({"name": p["name"], "primitives": prims})
            nodes.append({"name": p["name"], "mesh": len(meshes) - 1, "extras": {"pd_node": p["node"]}})
    matlist = [None] * len(mats)
    for texid, i in mats.items():
        matlist[i] = {"name": "tex_%04x" % texid, "extras": {"pd_texid": texid},
                      "pbrMetallicRoughness": {"baseColorTexture": {"index": i}, "metallicFactor": 0.0}}
    g = {"asset": {"version": "2.0", "generator": "pdhead export"},
         "scene": 0, "scenes": [{"nodes": list(range(len(nodes)))}], "nodes": nodes, "meshes": meshes,
         "materials": matlist, "images": images, "textures": textures,
         "samplers": [{"magFilter": 9728, "minFilter": 9728}],
         "buffers": [{"byteLength": len(buf),
                      "uri": "data:application/octet-stream;base64," + base64.b64encode(bytes(buf)).decode()}],
         "bufferViews": views, "accessors": accs,
         "extras": {"pd_source": source, "pd_skel": skel}}
    with open(out, "w") as f:
        json.dump(g, f, indent=1)
    return ntris, list(mats)
