# Canyon walls as jointed rock (VCH-185)

[ADR 0142](../../../adr/0142-canyon-walls-break-into-joint-blocks.md); the owner's references:
[references/canyons](../../references/canyons/). Follows the [terrain-look round](../terrain-look/README.md), whose
walls had their colored beds but read as smooth plastic.

Every shot is the planet lab on the slice planet (seed 42, `S:1000400100008000`, s = 0.1), release, Metal, headless,
300 to 400 frames, the sun at 15:00, 2560 x 1440 downscaled to 1280. "Before" is the same build with the previous
desert (canyons@3) and temperate (no region cliffs) versions. The places are walls a probe found in the canyon
country around 39.9° N, 173.7° E (where the slice's canyon bookmark landed before this change; it now picks
39.8° N, 173.2° E, the flattest ground there having moved).

## Before and after

A desert canyon wall from about a kilometer (39.874° N, 173.650° E, 300 m up, looking 135°): smooth benches become fractured
columns and blocks, ledges stepping across the joints, dark joints between them:

| Before | After |
|---|---|
| ![](wallC_before.jpg) | ![](wallC_after.jpg) |

Closer, 40 m over a ledge (39.870° N, 173.654° E):

| Before | After |
|---|---|
| ![](wallD_before.jpg) | ![](wallD_after.jpg) |

A wall of the eroded canyon region from 700 m up (39.890° N, 173.620° E, looking 135° and down 14°), against the
owner's [reference 1](../../references/canyons/owner_ref_1.png): the beds' bands stay, the faces break into ledges and
blocks with shadows between them, the rim is ragged. The region erodes its input with the desert's joint blocks, so its
eroded walls keep them:

| Before | After |
|---|---|
| ![](wallE_before.jpg) | ![](wallE_after.jpg) |

The canyon region from 800 m up (39.93° N, 173.74° E, looking north): the trunk's walls broken into spurs and blocks,
the plateau as flat as before:

| Before | After |
|---|---|
| ![](cliffD_before.jpg) | ![](cliffD_after.jpg) |

Talus: the desert's new `talus` set, 1 to 7 m blocks on 25 to 45° debris slopes (here 39.80° N, 173.71° E):

![](talusB_after.jpg)

## What it showed

- **A height offset bumps flat ground.** The first try moved the beds' height block by block (the canyon region's
  strata input): the walls barely changed (6 m against 70 m beds) and every plateau was dimpled by the beds' bench
  slope. Masking it by the eroded map's slope (a new channel, `detail.cliffs`) keeps the plateau flat; at 22 m map
  nodes its own effect on the region's walls is modest.
- **A shift along the ground does not.** Moving the canyon's distance-across coordinate by a joint block's value
  moves the whole wall profile horizontally, block by block: walls become columns and fractured blocks, while the flat
  plateau and floor it moves over stay flat. 16 m blocks shifted 5 m were too subtle from a few hundred meters; the
  desert uses 28 m blocks shifted 12 m.
- **The erosion keeps what it is given.** A region's input inherits its feature's params, so the valley it erodes
  carries the desert's joint blocks; the eroded walls come out as spurs, ledges and blocks (the wide shots), far more
  than the cliffs detail on the map adds.
- **Not yet like the references:** the joints are regular (one block size), there are no overhangs (the field is a
  heightfield), and the talus blocks are the generic strata and chipped rocks.
