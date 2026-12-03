#!/usr/bin/env python3
"""objinventory.py - what every retail solo stage asks of the players.

Reads the stage order (src/game/mainmenu.c g_SoloStages), each stage's setup
file (src/game/stagetable.c) and the objective blocks in src/setups/setup*.c,
and writes tools/nettest/objectives.json: per stage, per objective, which
difficulties carry it and what completes or fails it.

Run it again when a setup changes; nothing else reads the C. This is the
retail setups as the tree builds them - a mod that patches a setup file
(an .xdelta under basedir) is not seen here.

  tools/nettest/objinventory.py            # rewrite objectives.json
  tools/nettest/objinventory.py --table    # and print a table
"""
import json, os, re, sys

root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
rd = lambda p: open(os.path.join(root, p), encoding="utf-8", errors="replace").read()

solo = re.search(r"g_SoloStages\[NUM_SOLOSTAGES\] = \{(.*?)\n\};", rd("src/game/mainmenu.c"), re.S).group(1)
order = re.findall(r"\{\s*(STAGE_\w+)\s*,", solo)
consts = dict(re.findall(r"#define (STAGE_\w+)\s+(0x[0-9a-fA-F]+)", rd("src/include/constants.h")))
setupof = dict(re.findall(r"(STAGE_\w+)\s*,.*?FILE_USETUP(\w+?)\s*,", rd("src/game/stagetable.c")))

DIFFS = [("DIFFBIT_A", "A"), ("DIFFBIT_SA", "SA"), ("DIFFBIT_PA", "PA"), ("DIFFBIT_PD", "PD")]
KINDS = {
    "complete_flags": "flag", "fail_flags": "fail_flag",
    "require_object_collected": "collect", "require_object_destroyed": "destroy",
    "require_object_thrown": "throw", "require_object_holographed": "holograph",
    "require_room_entered": "enter_room", "require_object_thrown_in_room": "throw_in_room",
}

stages = []
for index, stage in enumerate(order):
    name = setupof.get(stage)
    entry = {"index": index, "stage": stage, "stagenum": consts.get(stage), "setup": None, "objectives": []}
    path = "src/setups/setup%s.c" % name.lower() if name else None
    if path and os.path.exists(os.path.join(root, path)):
        entry["setup"] = path
        text = rd(path)
        for m in re.finditer(r"beginobjective\((\d+),\s*(\w+),\s*(.*?)\)\s*(?://\s*\"(.*?)\")?\s*\n(.*?)endobjective", text, re.S):
            num, lang, mask, label, body = m.groups()
            obj = {"n": int(num), "text": label or lang, "lang": lang,
                   "difficulties": [short for bit, short in DIFFS if re.search(r"\b%s\b" % bit, mask)],
                   "complete": [], "fail": []}
            for kind, args in re.findall(r"^\s*(\w+)\((.*?)\)\s*$", body, re.M):
                if kind not in KINDS:
                    continue
                item = {"kind": KINDS[kind], "args": [a.strip() for a in args.split(",")]}
                (obj["fail"] if kind == "fail_flags" else obj["complete"]).append(item)
            entry["objectives"].append(obj)
    stages.append(entry)

out = os.path.join(root, "tools/nettest/objectives.json")
with open(out, "w") as f:
    json.dump({"source": "src/setups (retail, as built; mod patches not seen)", "stages": stages}, f, indent=1)
    f.write("\n")

if "--table" in sys.argv:
    for s in stages:
        print("%2d %-20s %-26s %d objectives" % (s["index"], s["stage"], s["setup"] or "(no setup found)", len(s["objectives"])))
        for o in s["objectives"]:
            how = "; ".join("%s %s" % (c["kind"], " ".join(c["args"])) for c in o["complete"]) or "(nothing listed)"
            print("     %d [%s] %s  <- %s%s" % (o["n"], "/".join(o["difficulties"]), o["text"], how,
                  "  (fails: %d)" % len(o["fail"]) if o["fail"] else ""))
kinds = {}
for s in stages:
    for o in s["objectives"]:
        for c in o["complete"]:
            kinds[c["kind"]] = kinds.get(c["kind"], 0) + 1
print("objinventory: %d stages, %d objectives, by kind %s -> %s" % (
    len(stages), sum(len(s["objectives"]) for s in stages), kinds, os.path.relpath(out, root)), file=sys.stderr)
