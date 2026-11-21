# tools/skinmatch

Offline side of the skin match (`port/src/skinmatch.c`, the `skinMatch()`
fragment shader in `port/fast3d/gfx_opengl.cpp`, the Fojo Skin Match panel).

| file | what it is |
|---|---|
| `gen.py` | writes sidecars for every human head and body that has none: `<tex>.skin.png` masks for bodies, `<tex>.skin.json` tag points for heads |
| `sheets.py` | review sheets of what gen.py makes (`gen.py sheets`) |
| `sim.py` | numpy port of the measuring and of the shader, for looking at a change across many heads and bodies without booting the game |
| `segment.py`, `color.py`, `smlib.py` | skin segmentation and tag picking; Oklab; the roster and where each model and texture comes from |
| `labels.json` | per-texture verdicts for body textures, made by eye on contact sheets |
| `generated.json` | every sidecar gen.py wrote and its md5 |

    tools/skinmatch/gen.py inventory
    tools/skinmatch/gen.py bodies --pdt ../docker-caroll/bin/pdt      # dry run
    tools/skinmatch/gen.py bodies --write
    tools/skinmatch/gen.py heads --write
    tools/skinmatch/gen.py sheets            # -> _skinmatch_review/
    tools/skinmatch/sim.py grid -o grid.png --mode all --heads CheadmaydayZ,CheadCatherineZ --bodies Cdark_frockZ

The ROMs are read from this tree's `basedir/data` (`pd.ntsc-final.z64`,
`gex.z64`, `pd.jpn-final.z64`). A model whose ROM is not there is reported as
`source missing` and left exactly as it is. A component worktree carries only
the ntsc ROM and no mod payloads, so there pass
`--sources ../fojo-net/basedir/data` to gen.py and sim.py. `--pdt` is only needed once: it dumps the ROMs' and mods' textures into the
cache (`~/.cache/fojo-skinmatch`, `--cache` to move it). numpy and Pillow.

## What is never touched

A model with any `.skin.*` file that gen.py did not write - or wrote and you
have since edited (md5 differs from `generated.json`) - is tagged, and gen.py
leaves the whole model alone. Its own untouched output it regenerates freely.

Skipped by design: Skedar, Maians, robots, Dr Caroll (`smlib.NONHUMAN`); bodies
that carry their own head; and four human heads with no honest skin to sample
(`gen.HEAD_SKIP`).

## Conventions that cost time to find

- A sidecar PNG is stored bottom-up, like the ext_tex override PNGs. `pdt
  tex2png` output is top-down. gen.py flips on write; the engine flips on load.
- Tag `y` is the top-down row of the decoded texture. Head textures are stored
  chin-up, so a small `y` is near the chin. sheets.py draws faces upright.
- A mod's sidecars go in `mods/<mod>/ext_tex/<name>/` under the name in the
  mod's filetable (`Cmayday_aio_charactersZ`), not the on-disk basename.
- The GLSL was checked against sim.py by compiling the `skinMatch()` text out
  of gfx_opengl.cpp under Mesa and diffing pixels. Change them together.

## Body labels

`labels.json` is keyed `<texture source>:<texid>`. A texture shared by ten
bodies is judged once. To overrule one: change its label and rerun
`gen.py bodies --write`. Brown leather, wood, khaki and red cloth are
skin-coloured to any per-texel test - that is why this is a list and not a
threshold - so a body whose skin was rejected with its jacket is a label to
flip, not a bug to chase in segment.py.

## Tagging a head by hand

gen.py's tags are a first pass. To place them yourself without the panel:
print the face's Oklab L grid and pick 3x3 patches by number (`sim.measure_head`
on one tag returns what the engine will measure). What worked on Fosler and
Willow: forehead and both cheeks for the light end, the side of the jaw and the
chin for the dark end, nothing on the nose shadow, lips, brows or hairline, and
a dark-to-light span near 0.10 L. Under about 0.04 the range remap flattens
every body drawn under that head. A pale head whose tags average close to
SKINMATCH_TONE_AUTO_PALE (0.70) should carry `"tone":0` so a later nudge
cannot tip it into the tone transfer.
