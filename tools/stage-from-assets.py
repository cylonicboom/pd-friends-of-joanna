#!/usr/bin/env python3
"""Build a fojo-tui stage json from the decomp's extracted assets.

Dev-side only: stands in for pd's own stage dump until the pd side writes
one. Reads the tiles and pads json the asset pipeline extracts
(src/assets/<rom>/tiles/<bg>.json, src/assets/<rom>/pads/<pads>.json) and
writes the shape crates/tui/src/stage.rs loads with --stage.

    stage-from-assets.py <pd tree> <rom> <bg> <pads> <name> > a51.json
    stage-from-assets.py ~/src/pd/friends-of-joanna/fojo-net ntsc-final lue lue a51

bg and pads differ on stages that share geometry: Infiltration is lue/lue,
Rescue lue/lip, Escape lue/tra (src/game/stagetable.c).

Pads carry no room in the asset json (pd resolves it at load); the nearest
tile centroid decides here, which is right for every pad that sits on its
floor and wrong for the odd one hanging in a doorway.
"""
import json
import sys


def main():
    if len(sys.argv) != 6:
        sys.exit(__doc__)
    tree, rom, bg, pads, name = sys.argv[1:]
    tiles = json.load(open(f"{tree}/src/assets/{rom}/tiles/{bg}.json"))["rooms"]
    padlist = json.load(open(f"{tree}/src/assets/{rom}/pads/{pads}.json"))["pads"]

    rooms = []
    centroids = []  # (x, y, z, room id)
    for rname, rtiles in tiles.items():
        rid = int(rname.rsplit("_", 1)[1], 16)
        out_tiles = []
        allv = []
        for t in rtiles:
            vs = t.get("vertices") or []
            if len(vs) < 3:
                continue
            allv += vs
            y = sum(v["y"] for v in vs) / len(vs)
            cx = sum(v["x"] for v in vs) / len(vs)
            cz = sum(v["z"] for v in vs) / len(vs)
            centroids.append((cx, y, cz, rid))
            out_tiles.append({"y": round(y), "v": [[v["x"], v["z"]] for v in vs]})
        if not allv:
            continue
        rooms.append({
            "id": rid,
            "bbmin": {"x": min(v["x"] for v in allv), "y": min(v["y"] for v in allv), "z": min(v["z"] for v in allv)},
            "bbmax": {"x": max(v["x"] for v in allv), "y": max(v["y"] for v in allv), "z": max(v["z"] for v in allv)},
            "tiles": out_tiles,
        })

    out_pads = []
    for p in padlist:
        pid = int(p["id"].rsplit("_", 1)[1], 16)
        x, y, z = p["pos"]
        best = min(centroids, key=lambda c: (c[0] - x) ** 2 + (c[2] - z) ** 2 + 4 * (c[1] - y) ** 2)
        out_pads.append({"id": pid, "pos": {"x": x, "y": y, "z": z}, "room": best[3]})

    json.dump({"name": name, "rooms": rooms, "pads": out_pads, "chrs": []}, sys.stdout, separators=(",", ":"))


if __name__ == "__main__":
    main()
