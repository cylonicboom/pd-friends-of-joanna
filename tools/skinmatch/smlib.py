"""Shared pieces for tools/skinmatch: the roster of heads and bodies a fojo-net
basedir can draw, where each model file and each of its textures comes from,
and the texture orientation the engine's sidecars use.

A cache directory holds what is expensive to recompute (ROM texture dumps via
`pdt tex-scan`, model files pulled out of ROMs). Nothing here writes into the
repo.
"""
import importlib.machinery, importlib.util, json, os, re, struct, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
DATA = os.path.join(REPO, "basedir", "data")
MODS = os.path.join(DATA, "mods")
# Where ROMs and mod payloads are READ from. Sidecars are always written under
# DATA; a component worktree that carries no ROMs or mod files points this at a
# tree that does (gen.py --sources).
SRC_DATA = DATA
SRC_MODS = MODS

def set_sources(data):
    global SRC_DATA, SRC_MODS
    SRC_DATA = os.path.abspath(data)
    SRC_MODS = os.path.join(SRC_DATA, "mods")
ROMS = {"pd": "pd.ntsc-final.z64", "gex": "gex.z64", "jpn": "pd.jpn-final.z64"}

def _load_pdhead():
    path = os.path.join(REPO, "tools", "pdhead")
    ld = importlib.machinery.SourceFileLoader("pdhead", path)
    sp = importlib.util.spec_from_loader("pdhead", ld)
    m = importlib.util.module_from_spec(sp)
    ld.exec_module(m)
    return m

P = _load_pdhead()

# ---------------------------------------------------------------- roster

# Not human, by name. The engine's own denylist (skinmatch.c) covers the
# vanilla ones by id; mods add their own Skedar, Maians and robots.
NONHUMAN = re.compile(
    r"skedar|maian|elvis|theking|drcaroll|carroll|eyespy|chicrob|robot|drone"
    r"|a51faceplate|faceplate|tron|alien|zombie|skeleton|monster|ghost"
    r"|goomba|koopa|yoshi|toad|bowser|donkey|diddy|conker|banjo|kazooie|turok",
    re.I)

def vanilla_roster():
    src = open(os.path.join(REPO, "src/game/modeldata/robot.c")).read()
    body = src[src.index("g_HeadsAndBodiesOriginal[] = {"):]
    body = body[:body.index("\n};")]
    # keep the VERSION >= NTSC_1_0 arm of the one #if
    body = re.sub(r"#if VERSION >= VERSION_NTSC_1_0\n(.*?)#else\n.*?#endif\n", r"\1", body, flags=re.S)
    out = []
    for m in re.finditer(r"/\*0x([0-9a-f]{4})\*/\s*(\d),\s*(\d),\s*(\d),\s*(\w+),\s*(\d+),\s*(FILE_\w+)", body):
        idx, ismale, hasown, _, typ, height, fid = m.groups()
        fname = "C" + fid[len("FILE_C"):].lower() + "Z"
        out.append(dict(source="vanilla", mod=None, rom="pd", index=int(idx, 16),
                        name=fname[1:-1], file=fname, ismale=int(ismale),
                        hasownhead=int(hasown), type=typ))
    return out

def mod_roster():
    out = []
    for mod in sorted(os.listdir(MODS)):
        cfg = os.path.join(MODS, mod, "modconfig.txt")
        if not os.path.isfile(cfg):
            continue
        txt = open(cfg, errors="replace").read()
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
            out.append(dict(source="mod", mod=mod, rom=kv.get("requiresrom", "pd"),
                            name=kv.get("name", ""), file=kv["filenum"],
                            ismale=int(kv.get("ismale", "1")),
                            hasownhead=int(kv.get("hasownhead", "0")),
                            type=kv.get("type", "0")))
    return out

def is_head(e):
    return e["file"].lower().startswith("chead") or e["name"].lower().startswith("head_")

def is_human(e):
    if e["type"] in ("HEADBODYTYPE_MAIAN",):
        return False
    return not NONHUMAN.search(e["name"]) and not NONHUMAN.search(e["file"])

# ---------------------------------------------------------------- files

_romfiles = {}

def rom_files(rom):
    """name -> bytes for every file in a ROM, by the engine's own table walk."""
    if rom in _romfiles:
        return _romfiles[rom]
    if not os.path.isfile(os.path.join(SRC_DATA, ROMS[rom])):
        # a worktree without this ROM: its models are simply not available here
        _romfiles[rom] = {}
        return _romfiles[rom]
    data = open(os.path.join(SRC_DATA, ROMS[rom]), "rb").read()
    files = {}
    # the file offset table sits in the zipped data segment; find the segment
    # by trying the known ntsc-final offset first, then scanning for it
    for segoff, taboff in ((0x39850, 0x28800 if rom == "jpn" else 0x28080),):
        try:
            seg = P.rare_unzip(data[segoff:segoff + 0x100000])
        except Exception:
            continue
        offs = []
        i = 0
        while True:
            v = struct.unpack_from(">I", seg, taboff + i * 4)[0]
            if i > 0 and v == 0:
                break
            offs.append(v)
            i += 1
        nametab = [o for o in offs if o][-1]
        for idx in range(1, len(offs) - 1):
            no = struct.unpack_from(">I", data, nametab + idx * 4)[0]
            s = data[nametab + no:nametab + no + 48].split(b"\0")[0].decode("latin1")
            a = offs[idx]
            b = next((o for o in offs[idx + 1:] if o), None)
            if a and b and s:
                files[s] = data[a:b]
        break
    _romfiles[rom] = files
    return files

_filetables = {}

def filetable(mod):
    """name -> entry from the mod's <mod>_filetable.json (empty when absent)."""
    if mod not in _filetables:
        p = os.path.join(SRC_MODS, mod, mod + "_filetable.json")
        t = {}
        if os.path.isfile(p):
            for f in json.load(open(p)).get("files", []):
                t[f["name"]] = f
        _filetables[mod] = t
    return _filetables[mod]

def model_bytes(e):
    """The model file for a roster entry, and a word on where it came from.

    A mod names its files in its filetable: an entry either carries a path
    inside the mod or points at a ROM file by alias. Sets e["texrom"] to the
    ROM whose texture table the model's ids index.
    """
    e["texrom"] = e["rom"] if e["rom"] in ROMS else "pd"
    if e["mod"]:
        ft = filetable(e["mod"]).get(e["file"], {})
        for rel in (ft.get("path"), os.path.join("files", e["file"])):
            if rel and os.path.isfile(os.path.join(SRC_MODS, e["mod"], rel)):
                e["texrom"] = "pd" if not ft.get("source", {}).get("rom") else ft["source"]["rom"]
                return open(os.path.join(SRC_MODS, e["mod"], rel), "rb").read(), "mod:" + e["mod"]
        src = ft.get("source", {})
        if src.get("rom") in ROMS:
            f = rom_files(src["rom"]).get(src.get("alias", e["file"]))
            if f:
                e["texrom"] = src["rom"]
                return f, "rom:" + src["rom"]
    for rom in (e["rom"], "pd"):
        if rom in ROMS and os.path.isfile(os.path.join(SRC_DATA, ROMS[rom])):
            f = rom_files(rom).get(e["file"])
            if f:
                e["texrom"] = rom
                return f, "rom:" + rom
    return None, None

def model_textures(raw):
    """[(texid, w, h)] from the model's texconfig table."""
    m = raw
    if m[:2] == b"\x11\x73":
        m = P.rare_unzip(m)
    md = P.modeldef(m)
    out = []
    for t in P.texconfigs(m, md["numtex"]):
        if not t["pointer"]:
            out.append((t["texid"], t["width"], t["height"]))
    return out

# ---------------------------------------------------------------- textures

def tex_cache(cache, key):
    return os.path.join(cache, "tex_" + key)

def ensure_tex_dumps(cache, pdt):
    """Dump every ROM's textures and every mod's textures/ dir, once."""
    jobs = [(k, os.path.join(SRC_DATA, v)) for k, v in ROMS.items()]
    for mod in sorted(os.listdir(SRC_MODS)):
        t = os.path.join(SRC_MODS, mod, "textures")
        if os.path.isdir(t):
            jobs.append((mod, t))
    for key, src in jobs:
        out = tex_cache(cache, key)
        if os.path.isdir(out) and os.listdir(out):
            continue
        if not os.path.exists(src):
            continue
        os.makedirs(out, exist_ok=True)
        subprocess.run([sys.executable, pdt, "tex-scan", src, "-o", out],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def texture_path(cache, e, texid, where):
    """Decoded PNG for a model's texture and its orientation.

    Returns (path, flipped, origin). `flipped` is True for an ext_tex override,
    which is stored bottom-up like the sidecar masks; ROM and mod .bin dumps
    are top-down.
    """
    name = "%04x" % texid
    if e["mod"]:
        md = os.path.join(MODS, e["mod"])
        p = os.path.join(md, "ext_tex", e["file"], name + ".png")
        if os.path.isfile(p):
            return p, True, "ext_tex"
        p = os.path.join(tex_cache(cache, e["mod"]), name + ".png")
        if os.path.isfile(p):
            return p, False, "modtex"
    p = os.path.join(DATA, "ext_tex", e["file"], name + ".png")
    if os.path.isfile(p):
        return p, True, "ext_tex"
    for rom in (e.get("texrom", e["rom"]), "pd"):
        p = os.path.join(tex_cache(cache, rom), name + ".png")
        if os.path.isfile(p):
            return p, False, "rom:" + rom
    return None, False, None

def sidecar_dir(e):
    if e["mod"]:
        return os.path.join(MODS, e["mod"], "ext_tex", e["file"])
    return os.path.join(DATA, "ext_tex", e["file"])

def existing_sidecars(e):
    d = sidecar_dir(e)
    if not os.path.isdir(d):
        return []
    return sorted(f for f in os.listdir(d) if ".skin." in f)
