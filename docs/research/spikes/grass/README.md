# Grass as geometric blades on world tiles (VCH-215)

Date: 2026-11-30. Machine: Apple M5 Max, release preset, Metal, headless at 2560 x 1440, render scale fixed at 75%
(`VEACH_RENDER_SCALE=0.75`). Decision record: [ADR 0140](../../../adr/0140-grass-is-geometric-blades-on-world-tiles.md);
research: [grass](../../grass/README.md); spec: [grass](../../../specs/grass/spec.md). Before is main at b64742a (cover
cards, ADR 0124 and 0133); after is this branch. Four other engineers were building and testing during every run
(load averages 30 to 40): image numbers are exact, timings approximate.

The owner, after playtesting: "our grass sucks visually and it also sparkles way more than the trees ... too separated,
doesn't look natural like a unit ... basically rectangles of grass blades spread in a bunch".

## Looks

The meadow bookmark (`apps/slice/scripts/foliage_meadow.luau`, the chase camera over the landed craft), before (cards:
tufts with ground between them) and after (a carpet of blades):

![before](meadow_before.jpg) ![after](meadow_after.jpg)

At eye level, the pilot walking in the meadow (`VEACH_SLICE_AUTOPILOT=1`, frame 1500), before (cards: tufts, ground
between them, sparkling bands of sub-pixel blades) and after (blades leaning in the wind's gust fronts, darker low and
in the dense parts, the field reaching the trees as one surface):

![before](walk_before.jpg) ![after](walk_after.jpg)

The wind cannot be judged from stills: frames 30 apart (`VEACH_SCREENSHOT_FRAMES`, `VEACH_SCREENSHOT_STEP`) show
the lean changing in patches several meters wide that move downwind, and each blade's own small flutter.

The pilot's trample map: blades bend away from where the pilot stands, a ring of laid-down grass around its feet that
stands back up over a few seconds once it walks on (frame 1560, after the dig):

![trample](pilot_trample.jpg)

From the air: the craft at 18 m (frame 660 of the same run; the meadow on the right reads as a carpet fading into the
terrain's color by 80 m), then coming down from about 300 m and at 55 m over the meadows beside the forest
(`grass_landing.luau`): past the grass's range the terrain carries the field, with no line where blades end:

![18 m](craft_18m.jpg) ![300 m](air_300m.jpg) ![55 m](air_55m.jpg)

A palette body's grassland (`grass_alien.luau`), before (violet and teal card clumps on orange ground) and after (a
carpet of wide, rounded violet fronds, `veach:alien_blades`, with teal-tipped drifts and the glowing stalks); the
carpet keeps its hue most of its range and turns the orange ground's hue at its end, since the terrain does not carry
the carpet's hue (VCH-216):

![before](alien_before.jpg) ![after](alien_after.jpg)

## Holding still

Consecutive frames 597 to 600 of a run (`VEACH_SCREENSHOT_FRAMES=4`); `veach imgdiff` of each frame against the next
(mean FLIP, pixels above 0.5) over the whole image, and over the rows that are grass (1000 to 1440: the bottom third)
the luma's mean step from frame to frame and its second difference |2 f(n) - f(n-1) - f(n+1)| above 48 (blinking:
smooth motion such as the sway cancels to first order).

| view | mean FLIP, whole | pixels above 0.5, whole | grass rows: mean luma step | grass rows: flicker pixels |
|---|---|---|---|---|
| meadow bookmark, frames 597-600 | 0.0362 → **0.0347** | 358 → 297 | 1.03 → **0.92** | 548 → **388** |
| landed, frames 1357-1360 | 0.0368 → **0.0349** | 325 → 431 | 1.14 → **0.98** | 648 → **352** |

The blades blink about half as much as the cards did, while they now move (the wind sways every blade; the cards'
sway was a whole clump's). The whole-frame numbers are dominated by the tree foliage above (the FLIP maps' bright
specks are leaves, findings of [foliage](../foliage/README.md)), which this work does not touch; its pixels above 0.5
are within run-to-run noise of the trees.

## GPU

`VEACH_GPU_TIMINGS=100,480` through `tools/scripts/bench.sh` at the meadow bookmark (frame 600, 2560 x 1440, the
render scale fixed): the median of frames 480 to 580 per pass, main and this branch run back to back. **Approximate:
four other engineers' builds and GPU tests ran throughout** (the load before each run is given), and passes this work
does not touch (ocean, clouds, temporal AA) moved by up to a quarter between runs with it.

| pass | 75% before | 75% after | 50% before | 50% after |
|---|---:|---:|---:|---:|
| visibility | 3.71 | 4.55 | 4.06 | 4.48 |
| shade | 3.21 | 4.46 | 2.20 | 2.50 |
| shadow 2: casters | 2.79 | 3.79 | 3.66 | 3.89 |
| shadow 1: casters | 0.87 | 0.92 | 0.98 | 0.94 |
| shadow 0: casters | 0.45 | 0.55 | 0.52 | 0.49 |
| instance batches (the expansion) | 0.82 | **0.51** | 0.82 | **0.52** |
| culling: instances, shadow instances, shadow meshlets | 1.05 | **0.87** | 1.12 | **0.89** |
| ground map / ground albedo (new) | 0.16 / - | 0.19 / 0.60 | 0.20 / - | 0.21 / 0.69 |
| untouched: ocean vertices, clouds' shadow map and march, TAA | 3.01 | 3.81 | 3.85 | 4.10 |
| **frame** | 20.75 | 26.55 | 22.86 | 24.28 |
| load before the run | 6.8 | 11.9 | 15.4 | 24.2 |

Scaled by the untouched passes' drift (x 1.27 at 75%, x 1.07 at 50%), the frame is about the same as with cards:
20.9 ms against 20.75 at 75%, 22.8 against 22.9 at 50%. An earlier pair of runs at closer loads (12 to 19), before
the blade was shared by a triangle's corners, measured 32.7 → 32.2 ms at 75% and 25.8 → 26.3 at 50% (every pass
slower under that load). So: about the cards' cost, for a field several times denser in blades on screen; the batch
expansion and culling are cheaper (a 2 m tile replaces ~6 clumps), the shading and the visibility pass a little dearer
(each grass vertex samples the ground map, its albedo and the trample map and evaluates two noises), and the ground's
albedo is a new 0.6 to 0.7 ms (VCH-217: cache it while the map does not move). The performance pass (VCH-170) should
measure on an idle machine.

## What it took

- **Vertices as blade data.** A tile's vertex holds its blade (root, facing, rank, stiffness and tip, width, height,
  lean, hash, where on the blade), and `fetch()` builds the blade in every pass from it and this frame's `GrassFrame`.
  No new visibility-buffer encoding, no compute pass: culling, the visibility buffer, shadows, the shading's
  reconstruction, temporal AA's ids and motion vectors all take blades as any instance. Meshlet spheres grow by the
  blades' reach.
- **No holes.** Tiles never drop (the clumps' three thinning tiers removed whole clumps, leaving ground between them);
  density is per blade by rank (an 8 x 8 ordered dither), so a field thins evenly.
- **Thinning that never pops.** Blades are removed by rank as the square of the distance (the blades a pixel holds
  stay about constant), shrinking near their cut; the LOD meshes drop only the ranks already gone. First tries thinned
  from 7 m and widened survivors by the 0.6 power of the thinning: from the chase camera the meadow was triangles on
  ground; from 18 m (`thin_m`) with full widening (up to five times) it is a carpet.
- **Pale in the sun.** The first colors (the cards' tip `[0.3, 0.42, 0.1]`) were pale yellow-green where lit, as real
  meadow grass is darker: the tip is now `[0.11, 0.2, 0.035]`, the root `[0.03, 0.085, 0.012]`.
- **Shards from above.** Seen from 20 to 60 m, far blades (one segment, widened) darker than the terrain made a speckle;
  blades now converge to the ground's albedo (the ground map's new color target) and its normal with distance and stop
  casting shadows past 30 m.
- **An alien carpet on orange ground.** Converging blades to the ground's albedo turned a violet carpet brown a few tens
  of meters out; brightness now converges from a fifth of the range and hue only over its last two fifths.

## Patches and angles (VCH-225, 2026-12-01)

The owner's second session: "uniform: full everywhere, barely any color or height variation, no bare areas, no wild
tall patches"; "from some camera angles blades rotate, twist or disappear"; "the blade technique should allow grass
much farther away". Views from the planet lab at the meadow (`latitude -0.9, longitude -121.2`, 10:00).

| | Before | After |
|---|---|---|
| From 14 m | ![](patches_before_14m.jpg) | ![](patches_after_14m.jpg) |
| Eye height | ![](patches_before_eye.jpg) | ![](patches_after_eye.jpg) |

Alien carpet after: ![](patches_after_alien.jpg); looking down at one's feet after: ![](patches_after_down.jpg).

- **Patch fields** ([grass guide](../../../guides/grass.md#patches-a-meadow-not-a-lawn)): bare openings, short and
  wild patches (to about twice the height), lush/plain/dry tones over 11 and 57 m drifts, brightness over 9 m, and
  flowering patches, all world-anchored noise per blade from the tile's `bare`, `wild`, `flowers` (packed in
  `InstanceRecord::grass_patches`, which was padding) and `flower_color` (the blade material's alpha).
- **Twisting and vanishing.** The edge-on thickening measured how edge-on a blade was on the horizontal plane and
  pushed its edges along a horizontal sideways direction: looking down, both are ill-defined (a normalized near-zero
  vector), so blades thickened and spun as the camera turned. It now measures the blade's width along the view in 3D
  and pushes across both the blade and the view. A blade pushed along its own width (gusts, trampling from the side)
  folded into a sliver that vanished; its width now turns across its bend. Blades could also outgrow their culling
  reach (the height drift reached 1.3 times the tallest blade against a reach of 1.1): the reach now holds the drift
  and the wild patches, so meshlets at the screen's edge no longer drop blades.
- **Farther.** `Scatter::cover_m` 110 to 150 m, the ground map 256 to 320 m across (640 texels, 0.5 m as before) so
  every blade still sits on the drawn ground and fades into its albedo.
- **GPU** (approximate: other engineers' builds and renders kept the load at 29 to 61): the open meadow bookmark
  (`slice_meadow_open.luau`), before and after interleaved twice, mean of the last 120 of 420 frames at 75 %: the whole
  frame 14.4 and 14.3 ms before, 21.2 and 17.7 after, but the clouds' march (untouched) rose 20 to 30 % in the same
  runs. Against it, the visibility pass grew about 5 to 13 % (0.2 to 0.4 ms of 2.7), the ground map and its albedo
  about 0.2 ms together (a larger area). The performance pass (VCH-170) should remeasure on an idle machine.
- **Left:** the ground under bare patches is the terrain's grass layer (a short lawn) on Earth-like bodies, not soil;
  fresher green near water and in shade needs moisture or occlusion at the blade (neither reaches the vertex today).
