# Foliage that holds still and reads green (VCH-204)

Date: 2026-11-30. Machine: Apple M5 Max, release preset, Metal, local Quixel assets, headless at 2560 x 1440. Decision
record: [ADR 0133](../../../adr/0133-foliage-that-holds-still-and-reads-green.md). Before is main at cf5a4e7 (after
ADR 0132's frame order); after is this round. Another engineer was building and testing during every run: image
numbers are exact, timings approximate (the load is printed with each table).

The owner's playtest after ADR 0129 (release, Retina window, dynamic render scale near 75%):

1. "The grass and tree leaves still flicker a bit with the dot pixels; that one annoys the crap out of me."
2. "Vegetation (especially the tree foliage) looks a bit pale."
3. About 40 fps near dense forest and grass, where the canyon holds 60.

## How it was measured

Bookmarks in `apps/slice/scripts/`: `foliage_meadow.luau` (the meadow bookmark without the HUD, whose changing text
counted as flicker before), `foliage_forest.luau` (the same place turned to the forest), `foliage_backlit.luau` (turned
toward the sun) and `foliage_turn.luau` (the meadow with the camera turning 1.5 degrees a second: slow motion). Each run
writes frames 597 to 600 (`VEACH_SCREENSHOT_FRAMES=4`, new: the last n frames of a `--screenshot` run) at a fixed 75%
(`VEACH_RENDER_SCALE=0.75`).

- **Frame to frame:** `veach imgdiff` of each frame against the next, mean FLIP and the pixels above 0.5 (the blinking
  dots), averaged over the three pairs.
- **Flicker:** the luma's second difference over three frames, |2 f(n) - f(n-1) - f(n+1)| (0 to 255), pixels above 48:
  smooth motion (a turning camera, the sway) cancels to first order, a pixel that blinks does not.

## The blinking dots

| view | mean FLIP, frame to next | pixels above 0.5 | flicker pixels |
|---|---|---|---|
| meadow, 75% | 0.0485 → **0.0302** | 3,038 → **91** | 14,254 → **1,657** |
| forest, 75% | 0.0506 → **0.0311** | 2,321 → **109** | 14,248 → **2,079** |
| backlit, 75% | 0.0423 → **0.0283** | 1,160 → **37** | 8,006 → **1,478** |
| meadow, native | 0.0542 → **0.0358** | 1,637 → **56** | 15,552 → **2,985** |
| turning 1.5°/s, 75% | 0.1026 → **0.0854** | 6,009 → **1,169** | 99,302 → **42,769** |

Two consecutive frames (599 and 600), 2x crops of the grass under the oak, before:

![before, 599](dots_before_599.jpg) ![before, 600](dots_before_600.jpg)

After:

![after, 599](dots_after_599.jpg) ![after, 600](dots_after_600.jpg)

What changed from frame 599 to 600 (FLIP maps, whole frame), before and after:

![before](dots_before_diff.jpg) ![after](dots_after_diff.jpg)

### Each source, and what it was worth

Taking each suspect out alone (temporary switches, not committed), at the meadow, 75%, pixels above 0.5:

| suspect | effect |
|---|---|
| the wind's sway | none (2,314 with it, 2,390 without) |
| the LOD cross-fades' per-frame dither | none (2,409 with it fixed) |
| the sun turning (shadow direction quantized) | none (TAA off: 0.045 → 0.042) |
| the clouds | none |
| **alpha tests at mip 0, procedural blades unfiltered** | 2,314 → 406 once filtered |
| **the sky occlusion's sunlit tests** | 406 → 124 once filtered (74 with no sunlit tests at all) |
| contact shadows (per-frame start, binary hits) | about 50 (kept: a softer hit changed the look) |

1. **Alpha tests at mip 0.** The visibility and shadow passes evaluated a material's alpha with no UV gradients, so a
   leaf atlas was tested at its finest mip at any distance, and a grass card's forty procedural blades at the pixel's
   center: sub-pixel blades sampled at a new point every frame of jitter. That makes a moiré, stripes wider than temporal
   AA's 3 x 3 neighborhood, which its clip cannot hold: the history is dragged to each frame's stripes. Fix: the passes
   hand the material the UV's screen derivatives (times the render scale in the visibility pass), so scans test the
   mip their color comes from (cooked to keep a cutout's coverage), and `NatureGrass` merges its blades in pairs once a
   blade and its gap span under four pixels (fewer, wider blades, the same coverage; two pixels left a 2-pixel
   corduroy that still crawled: 124 → 93 dots), fronds' leaflets and leaves' lobes and teeth fading into their average
   width. `tests/foliage_tests.cpp` (`nature.AC6`): a far card of forty blades holds its coverage within 20% as the
   camera moves by eighths of a pixel; with every blade drawn it swung from 0.12 to 0.23 of the card.
2. **The sky occlusion's sunlit tests.** For each 8 x 8 cell the trace asks whether three points in the air per
   azimuth are in the sun, one 2 x 2 comparison of the nearest cascade (centimeter texels): whichever leaf the point
   fell behind, which the jitter (the cell's pixel shows a leaf or the ground) and the sway changed every frame:
   blobs of a cell's size blinking on foliage. Fix: those tests read the first cascade with texels of 15 cm or more,
   four comparisons a texel apart. The terrain goldens change slightly (mean FLIP 0.019 and 0.014: the caves' bounce),
   regenerated and inspected; the SP-14 cave stays within a stop of the path tracer (`skyocc.AC7`).
3. **The ground map** snapping cover sits on was centered on the camera, so its texels slid under the ground with every
   move and each clump's bilinear height changed by millimeters to centimeters: the carpet crawled in motion. Fix: a grid
   anchored near the camera, as the shadow cascades' (`scatter.AC9`).
4. **Temporal AA in slow motion** (a TAA internal, minimal): the blend weighed this frame by up to 0.5 at one pixel a
   frame, so at half a pixel a frame each frame's raw foliage was 0.29 of the image. Now it reaches 0.5 at four pixels a
   frame; disocclusion, edges and trails are unchanged. In the turning view the fixes above left the flicker at 97,000
   pixels; this took it to 41,000. What is left there is the reprojection's resampling: with sub-pixel motion the
   history's filter alternates between sharp and soft every frame (a follow-up in VCH-204).
5. **Far shadow speckle.** Instances under 2.5 texels of a cascade no longer cast into it (grass clumps and pebbles in
   the far cascades: one or two texels of shadow that blinked), and cascades with texels of 10 cm or more draw their
   casters without the sway.

## Pale leaves

Rendering the meadow's terms one at a time (albedo; no specular; ambient alone; ambient specular alone) showed the
albedo green and saturated, as the Quixel scans' own previews, and the ambient **specular** making the leaves
grey-white: 30 to 50% of a leaf pixel's light, against 10 to 20% on the grass.

- **The cause was the leaves' normals seen from behind.** Leaf vertex normals lean out of the crown (`leaves.normals`,
  0.55) so a canopy shades like a volume. A double-sided card seen from behind turned its whole normal, the crown's lean
  with it, so half the leaves had normals facing away from the camera; the shading bent those to grazing, where the
  sky's reflection is at its Fresnel peak. Fix: the part of the normal across the card follows the side seen; the
  lean along it stays the crown's (`nature.AC7`).
- **Nothing let light through a leaf**: backlit foliage was as dark as bark. Leaves and blades now transmit (0.4 and 0.3
  of their color, deepened in hue, as a leaf's transmittance spectrum is its reflectance's, more saturated): a light
  behind a card and the sky's diffuse light on its far side come through (`nature.AC7`: a backlit leaf is over 1.3
  times as bright as an opaque sheet of its color). 0.8 made forests seen from the air a pale yellow-green fluff
  brighter than the meadows around them; 0.4 keeps them darker than the meadows, as real canopies are.
- The far tier's merged canopies (opaque, no transmission) are 1.5 times the leaves' color (1.25 before), so the band
  at 1.4 km meets the mid-distance trees.

Meadow, before and after:

![before](meadow_before.jpg) ![after](meadow_after.jpg)

Forest:

![before](forest_before.jpg) ![after](forest_after.jpg)

Backlit:

![before](backlit_before.jpg) ![after](backlit_after.jpg)

Under rain (`VEACH_SLICE_WEATHER=rain:2`, overcast):

![before](rain_before.jpg) ![after](rain_after.jpg)

From the air (`VEACH_SLICE_BENCH=low`, frame 1600, low over the forest):

![before](air_before.jpg) ![after](air_after.jpg)

## Frame rate in forest and meadow

`VEACH_GPU_TIMINGS=120,480` through `tools/scripts/bench.sh` (load before each run 3.3 to 3.9, after 4.3 to 8.7: the
other engineer's builds): the median of frames 480 to 600, per pass. A cached cascade's pass is the median of the
frames that draw it; the total is the median frame's.

| pass | forest 75% | meadow 75% | forest 50% | meadow 50% |
|---|---:|---:|---:|---:|
| visibility | 3.71 → **3.00** | 4.63 → **4.00** | 3.61 → **2.45** | 4.51 → **3.48** |
| shade | 2.92 → 3.07 | 2.98 → 3.18 | 1.45 → 1.59 | 1.48 → 1.61 |
| shadow 2: casters | 2.91 → **2.14** | 3.27 → **2.48** | 2.87 → **2.08** | 3.19 → **2.40** |
| shadow 1: casters | 0.95 → **0.77** | 0.98 → **0.69** | 0.92 → **0.69** | 0.94 → **0.57** |
| shadow 0: casters | 0.47 → 0.45 | 0.40 → 0.38 | 0.46 → 0.38 | 0.38 → 0.32 |
| clouds: shadow map | 1.43 → 1.39 | 1.42 → 1.48 | 1.38 → 1.37 | 1.36 → 1.38 |
| clouds: march | 0.97 → 0.93 | 0.64 → 0.63 | 0.65 → 0.64 | 0.46 → 0.45 |
| instance batches | 0.77 → 0.77 | 0.79 → 0.79 | 0.77 → 0.77 | 0.78 → 0.78 |
| mesh blend | 0.76 → 0.73 | 0.83 → 0.82 | 0.33 → 0.34 | 0.36 → 0.37 |
| ocean (every pass) | 1.62 → 1.58 | 1.61 → 1.64 | 1.51 → 1.51 | 1.51 → 1.51 |
| **total** | **21.30 → 19.34** | **22.54 → 20.84** | **18.34 → 15.58** | **18.96 → 16.64** |

What bought it:

| change | measured (forest, 75% unless said) |
|---|---|
| LODs by rendered pixels: batches hand LODs over sooner by the render scale | 20.3 → 19.4 ms; at 50% 16.7 → 15.4 (visibility 3.4 → 2.4) |
| a batch's shadow from its next coarser LOD past 60 m, its coarsest past 240 m (`Scatter::shadow_lod_m`) | shadow 2 2.72 → 2.40 |
| no instance under 1.5 (then 2.5) texels in a cascade; cover's fine LODs 3 times farther, not 6 | 20.6 → 20.3 |
| the transmitted sky light in the ambient call, not a second one | shade 3.44 → 3.07 (the first version cost 0.5 ms) |
| filtered alpha tests | visibility 4.63 → 4.44 in the meadow (lower mips) |

Taking grass out of the forest view saves 3.1 ms (visibility, shading, cascades 0 and 1, the batch expansion) and
the trees past 150 m 3.4 ms (visibility 1.1, the last cascade 1.6), measured with the scatter's knobs.

**Where it stands.** At 2560 x 1440 output, dynamic resolution's floor (50%) now holds 60 fps in the forest (15.6 ms)
and just about in the meadow (16.6). On the owner's Retina window the drawable is 3024 x 1834, capped at 75%: about
the pixels of 2560 x 1440 at 85%. The visibility pass and the shadow casters (vertex work) and the clouds' shadow map,
the ocean (1.5 ms in a forest with no sea in view) and the batch expansion do not shrink with the scale: about 9 ms of
every frame on the ground. The next wins, outside foliage: the ocean's passes when no sea is in view, the clouds'
shadow map every other frame (VCH-195), the batch expansion's two records per instance (VCH-191).
