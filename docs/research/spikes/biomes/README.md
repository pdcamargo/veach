# Biomes and terrain features: findings (phase 1, VCH-158; phase 2, VCH-160 and VCH-161; phase 3, VCH-160 and VCH-168)

VCH-158, [spec](../../../specs/biomes/spec.md), [ADR 0103](../../../adr/0103-biomes-and-terrain-features.md),
[design](../../13-biomes.md). Every shot is the planet lab on the slice planet (seed 42, `S:1000400100008000`,
s = 0.1), release build, Metal, headless, 300 frames per view with the sun held at 10:00 local time, aimed with
`planet_find` over MCP (the driver is in the session scratchpad; the same tools any agent has). Scans from
`local-assets/` where present. Downscaled to 1280 px.

## The temperate planet

| | |
|---|---|
| ![](01_orbit_temperate.png) | From 1,400 km: continents, snow toward the poles and on the heights, deserts (sand) where it is dry and warm. |
| ![](06_desert_region.png) | From 120 km over the desert: its border with the grassland follows the moisture window; canyons meander through it. |
| ![](06_desert_region_legacy.png) | The same view on the legacy terrain (`Universe.terrain = "legacy"`): no desert, no canyons. |

## Volcanoes (`space:volcanoes@1` on `veach:spots@1`)

| | |
|---|---|
| ![](02_volcano.png) | A volcano at 48° S, 1.5 km up: concave flanks, a caldera with a flat floor, snow from the climate (the planet feature raises the ground the climate sees); another on the horizon. |
| ![](02_volcano_legacy.png) | The legacy terrain there: rolling lowland. |
| ![](03_volcano_switched_off.png) | The planet lab with `disabled_features = "space:temperate/volcanoes"` (F2 in a window): rebuilt, the cone gone, the rest identical. |
| ![](10_arid_lava_volcano.png) | The arid planet type forced on the same body (`PlanetLab.planet_type`): the lava fields' volcanoes, their chance from the biome's Luau hook. |

## Canyons, dunes, craters

| | |
|---|---|
| ![](05_canyon_wide.png) | The desert's terraced canyons (`profile: canyon`, 4 steps) from 2.5 km. |
| ![](05_canyon_wide_legacy.png) | The legacy terrain at the same place. |
| ![](04_canyon.png) | 250 m over a canyon rim, looking along it. |
| ![](08_inside_the_canyon.png) | Down on the canyon floor: stepped walls on both sides. |
| ![](11_arid_dunes.png) | The dune sea on the arid type, 60 m up (`space:dunes@1`, meter band, 12 m crests). |
| ![](09_arid_orbit.png) | The arid type from orbit: dune seas, lava fields on the heights, salt in the lowest basins. |
| ![](13_airless_craters.png) | The airless type forced on the home planet: a crater's bowl and rim (seen through home's air; the lab on real moons is VCH-160). |

## Hot reload

| | |
|---|---|
| ![](14_reload_before.png) | A scratch copy of the lab project, before. |
| ![](15_reload_after_deeper_wider_canyons.png) | After writing `biomes/desert.biome.json` (`"extends": "space:desert"`, wider and deeper canyons, 6 steps) and calling `reload` and `planet_biomes`: rebuilt in place, terrain hash `b1c14b43…` → `d8618352…`. |

## What it showed

- **Composition by deltas, not heights.** Blending each biome's height with the height under it (`h + m (h_b − h)`)
  is the same function, but interval arithmetic counted `h_b − h` as twice the range of `h`: with five biomes the
  slice planet's proven density range was ±37 km and its rounding bound 1.7 km, so no chunk could be skipped.
  Adding `mask × Σ deltas` brought it to −5.6 to +1.6 km and 6 m. Two features needed care too: a canyon channel as
  a window over n² (slope ×700 on the noise's error) became a window over n, and `space:flats@1` got a `reach` clamp.
  The legacy terrain's bound is 0.4 m: tighter bounds are VCH-161.
- **Caves and classification.** With caves a box proves solid only once it is below the cave band by the field's
  whole proven range (the test proves a box 8 km down on the slice planet at s = 0.01; 2 km down proves only without
  caves): chunks under the band are
  sampled near viewers. The built-in grassland ships caves disabled; VCH-161.
- **The planetary band is 3D.** Continents sample `p_planet` in three dimensions, so the ground height at a direction
  moves with the radius it is evaluated at (tens of meters at s = 0.01); queries refine the radius a few times.
- **River valleys are too shallow to read** at s = 0.1 (0.06 relief, 114 m over kilometers): the shot showed
  nothing. Tune with the water work (VCH-155), when valleys carry rivers.
- **A surface coverage gap**: cold and dry ground matched no slot (grey). The grassland now has a dry-soil rule.
- **An off-by-one**: the surface read the next body's B1 and atmosphere records (`physics` and `atmospheres` start
  at body 1). Fixed with accessors and a test; the legacy surface's committed weights hash changed once.
- **The legacy terrain is reproducible**: with every feature off, the temperate type's density equals the legacy
  graph's bit for bit (`[biomes.AC2]`), so the switch to biomes changed exactly the features.
- **The slice still lands and digs** on the biome terrain at s = 0.01 and s = 1, recorded and replayed; its landing
  and dig hashes changed once, on purpose.

## Phase 2: landforms

VCH-160 and VCH-161, [ADR 0108](../../../adr/0108-landforms-on-the-sphere-and-local-box-ranges.md). Same lab and
driver as above; the sun held at 12:00 to 16:00 for low light on relief; s = 0.1 unless the name says s1. The
owner's references are in [references/canyons](../../references/canyons/).

### Canyons (`space:canyons@2`)

| Owner's reference | Phase 2 |
|---|---|
| ![](../../references/canyons/owner_ref_4.png) | ![](21_canyon_air_s0.1.png) The desert's canyon from 2.2 km at 16:00: red walls in layers, side canyons eaten back into the plateau, a butte standing in the canyon, a mesa on the horizon. |
| ![](../../references/canyons/owner_ref_1.png) | ![](23_canyon_walls_s0.1.png) A canyon wall from across a side canyon: the same beds through every wall (cliffs of red sandstone over tan benches, layered over absolute height). |
| ![](../../references/canyons/owner_ref_3.png) | ![](22_canyon_along_s0.1.png) Along the canyon from 900 m: stepped walls, spurs and amphitheaters between side canyons, the inner gorge. |
| ![](05_canyon_wide.png) phase 1 (the grooves) | ![](24_canyon_air_s1.png) s = 1: 36 km rim to rim, 1.8 km deep; side canyons and layered walls read, the floor is broad. |
| | ![](25_canyon_inside_s1.png) s = 1, 600 m over the floor: a layered wall a kilometer and a half high. |

What changed: phase 1 terraced a window over a noise's zero line, and every riser was a groove. Now the erosion
falls as 1 − x² from the river to the rim (steep upper walls, a broad floor), side canyons and gullies cut into it,
buttes stay where a noise is high, and `veach:strata@1` layers the cut surface over its absolute height. The desert's
walls are `sandstone` tinted red (a slot's `tint`), its benches tan `beach_sand`; the highlands now share the `cliff`
layer so the temperate planet stays at six (VCH-146).

Still short of the references: the walls are smoother than real ones (no fluting or talus beyond the scans), the beds
are one thick and one thin series per canyon rather than a sequence of formations, color bands are only cliff
against bench (a field per bed needs VCH-146), and the inner gorge reads as a groove from high up.

### Mountain ranges, rifts

| | |
|---|---|
| ![](31_ranges_orbit_s0.1.png) | A range from 150 km (`space:ranges@1`): a pale band across the continent, not yet a chain. |
| ![](32_ranges_air_s0.1.png) | A range in the desert from 3 km: ridged peaks, saddles and valleys, red rock on the steep faces. |
| ![](41_rift_wall_s0.1.png) | A rift's fault wall from its floor (`space:rifts@1`, 760 m deep at s = 0.1). |
| ![](42_rift_steps_s0.1.png) | The same rift from 900 m: its walls step down in fault blocks. |

Ranges are the weakest result. A fold of the belt noise first gave parallel crests that read from orbit as concentric
rings; the crests are now a ridged multifractal with only a trace of the belt's grain, and from orbit a range is a
pale band rather than a chain. Where they rise out of cold ground snow covers them almost whole (the climate's lapse
rate over 0.75 of the relief), which hides their form; in the desert (above) their rock shows. Rifts read from their
floor and from low flight; from high up their floor is too wide where the noise is flat (the width follows its slope).

### Caves (`space:caves@2`)

| | |
|---|---|
| ![](51_cave_mouth_s0.1.png) | A cave mouth in a canyon slope: a passage on a rock-bed level comes out where the slope cuts it. |
| ![](52_cave_chamber_s0.1.png) | Inside a chamber 125 m down: ceiling, walls, a sandy floor, a passage leading off. |

Passages run on rock-bed levels 45 m apart in absolute altitude, so they come out wherever a slope, a valley or a
canyon wall cuts a level; chambers are taller slabs on the levels. They are lit like the outside (sky occlusion does
not reach into caves yet).

### Streaming cost (VCH-161)

`veach-bench-planet stream` (release, M5 Max, 17 job threads): a governed descent (ADR 0059) from 10 km to 10 m over
the lab's default place (20° N, 0°, grassland), then a 10 s skim at 10 m; the chunk jobs launched (all of them: the
demand), then chunks/s of the sampling and meshing jobs over the 100 m selection.

| s | Terrain | Noise octaves, words per sample | Descent jobs (per s: mean, peak) | Chunks at 100 m | Chunks/s | Sampling ms per chunk |
|---|---|---|---|---|---|---|
| 0.01 | legacy | 19, 157 | 8,336 (271, 658) | 1,120 | 2,478 | 6.6 |
| 0.01 | features, caves off | 66, 1,784 | 8,570 (279, 662) | 1,231 | 585 | 28.1 |
| 0.01 | features and caves | 78, 2,140 | 8,686 (283, 662) | 1,283 | 445 | 37.1 |
| 0.1 | legacy | 19, 157 | 8,321 (271, 754) | 1,385 | 2,563 | 6.3 |
| 0.1 | features, caves off | 66, 1,784 | 8,344 (272, 770) | 1,401 | 628 | 25.9 |
| 0.1 | features and caves | 78, 2,140 | 8,408 (274, 785) | 1,432 | 386 | 42.8 |
| 1 | legacy | 19, 157 | 8,236 (271, 955) | 1,577 | 2,541 | 6.4 |
| 1 | features, caves off | 66, 1,784 | 8,252 (271, 962) | 1,585 | 649 | 25.7 |
| 1 | features and caves | 78, 2,140 | 8,792 (288, 979) | 1,663 | 409 | 40.3 |

All rows use the local box ranges (ADR 0108). Every feature on and caves on, the descent asks for 1 to 7 % more chunk
jobs than the legacy terrain; each job samples four to six times longer. Against the mean demand (about 280 jobs per
second) the M5 Max keeps up with 390 to 450 chunks/s; the one-second peaks of the descent's last kilometer (660 to
980 per second) are a few seconds' backlog, as SP-09 measured for the legacy terrain on an M1-class budget.

What it showed:

- **The bounds were the first problem.** With the global variation and the global rounding bound, the features made
  the slice planet's density rounding bound 1,051 m (the noise's 1e-5 multiplied through zero lines scaled by 37,
  terraces and cliffs), and nothing near the surface proved solid. `lattice_range` (ADR 0108) carries ranges and
  rounding bounds from the box's center: the same box's local bound is 0.04 m. It also halved the legacy terrain's
  descent jobs (17,018 to 8,336 at s = 0.01).
- **Caves no longer cost the band.** Away from a system the cave output is −60 m and proves closed: caves on adds 1 to 7 % chunk jobs. Their cost is the 12 more noise octaves per sample, everywhere (35 to 40 % fewer chunks/s).
- **The cost is per sample, not per chunk.** The feature-rich program has 66 noise octaves and 1,784 words per
  sample against the legacy 19 and 157, so chunks/s drops about four times at about the same demand. Pruning a
  chunk's program to the features its box can see (a biome's mask provably 0 silences its whole subtree) is the next
  lever (VCH-168).
- **Features folded over themselves** until they moved onto the sphere: a kilometer-high range a few kilometers
  across, sampled in 3D, came out as floating slabs in the lab. `sphere_planet` inputs make them heightfields. The
  legacy planetary band stays 3D and at s = 0.01 can leave pockets of air deep under high ground (VCH-167).
- **A bright horizontal line** crosses many near-ground shots at the horizon's height: a renderer artifact, not the
  terrain. It was aerial perspective; fixed by VCH-169 ([findings](../../aerial-horizon/README.md)).

## Phase 3: canyon systems, mountain chains, pruned chunks

VCH-160 phase 3 and VCH-168, [ADR 0114](../../../adr/0114-canyon-systems-mountain-chains-and-chunk-programs.md).
The dev lead's review of phase 2: canyon walls smooth and plastic with wavy bands, a narrow straight trench from the
air, ranges a pale band from orbit and buried in snow. Same lab as above (release, Metal, headless, 300 frames at
s = 0.1 and 400 at s = 1); the sun at 17:00 over the canyons, 15:00 over the ranges. The canyon shots are all one
place (2.7°, −168.24°), the ranges one temperate place (27.9°, −31.7°) and one arctic (69.3°, −2.57°). The relief
previews are `veach-bench-planet preview` (shaded heights, 30 km square, true scale).

### Canyon systems (`space:canyons@3`)

| Owner's reference | Phase 3 |
|---|---|
| ![](../../references/canyons/owner_ref_4.png) | ![](61_canyon_air_s0.1.png) From 4 km at s = 0.1: side canyons and their forks eaten back into the plateau, stepped buttes and temples, the main canyon meandering off to the horizon. |
| ![](../../references/canyons/owner_ref_3.png) | ![](62_canyon_system_s0.1.png) From 9 km: a branching system with an irregular rim and promontories, not one trench. |
| ![](../../references/canyons/owner_ref_1.png) | ![](63_canyon_rim_s0.1.png) From the rim, 150 m up: walls of beds inside formations, sheer cliff bands over talus and benches, notched along joints into buttresses and slots. |
| ![](../../references/canyons/owner_ref_2.png) | ![](64_canyon_inside_s0.1.png) Inside, 50 m over the floor: stepped walls on the left, a broad lumpy floor, temples and walls down the canyon. |
| ![](21_canyon_air_s0.1.png) phase 2 | ![](65_canyon_air_s1.png) s = 1 from 12 km: the same system 50 km wide and 1.8 km deep, layered walls along every side canyon. |
| ![](23_canyon_walls_s0.1.png) phase 2 | ![](66_canyon_rim_s1.png) s = 1 from 500 m: the far walls stepped in beds and formations. |
| | ![](67_canyon_inside_s1.png) s = 1 on the floor: the floor is broad and bumpy, the walls far off. |
| | ![](60_canyon_relief_s0.1.png) The plan from above (30 km): the main canyon, side canyons, forks, buttes, an amphitheater where the course's noise is flat. |

What changed: the erosion is a drainage network (main canyon, side canyons whose floors rise to the plateau,
forks, chutes) instead of one zero line with grooves; the wall profile is never flat, so cliffs spread over the whole
wall; buttes fall off over a wide ramp, so they stand stepped like temples instead of as sheer blocks; the beds are
sheer (cliff shares 0.1 to 0.4) and sit inside thicker formations; joints from `veach:cells@1` notch the cut surface;
the desert's escarpments are gone from its canyons (they stood as smooth blocks inside them) and its caves are
sparser (their mouths pocked every wall).

Still short of the references: color is two slots (red cliffs, tan benches), so formations do not get their own
bands (VCH-146); the plateau keeps the meter band's bumps, so it reads lumpy where the references are flat; from high
up the light is hazy and pale where the references are deep red in low sun; at s = 1 the canyon is wide and shallow
for its width (the relief exponent) and its floor dominates from inside; side canyons far from the river are
sometimes cut off from it (their noise's lines need not reach the main canyon).

### Mountain chains (`space:ranges@2`)

| | |
|---|---|
| ![](31_ranges_orbit_s0.1.png) phase 2 | ![](71_ranges_orbit_s0.1.png) From 150 km at s = 0.1: a chain with snow on its crest line, not a pale band. |
| ![](32_ranges_air_s0.1.png) phase 2 | ![](72_ranges_air_s0.1.png) From 3.5 km: peaks and divides with V valleys between, rock on the faces. |
| | ![](73_ranges_valley_s0.1.png) From a valley, 400 m up: peaks, a pass, valleys running off. |
| | ![](74_ranges_arctic_air_s0.1.png) At 69° N: snow on the gentle slopes, rock on the steep faces. |
| | ![](75_ranges_orbit_s1.png) s = 1 from 600 km: a field of massifs, snow only on the highest. |
| | ![](76_ranges_air_s1.png) s = 1 from 10 km: the same ranges, gentler (slopes fall with the relief exponent). |
| | ![](77_ranges_valley_s1.png) s = 1 from a valley. |
| | ![](70_ranges_relief_s0.1.png) The plan (30 km): a network of valleys joined as drainage is, divides between. |

The first try here (ridged multifractal over the belt, stronger) made a net of crests around closed pits: from
above, a plateau of craters. Carving the coarse octaves as min(|n|, |m|) of two noises gives V valleys along either
noise's lines, joined into one network, with a sharp divide where the two meet. Short of real ranges: the summits are
rounded domes between valleys, and the highlands slot paints most of a range one pale grey; at s = 1 they read as
hills (relief exponent: the same wavelengths, a third of the slope).

### Streaming cost (VCH-168)

`veach-bench-planet stream --descent 0` (release, M5 Max, 17 job threads): the chunks of the selection 100 m over
the place, sampled and meshed by the whole program and by each chunk's specialized one, interleaved; then every
chunk's samples compared (all identical, bit for bit, at every scale and place), and on one thread each chunk's grid
evaluated by both programs in turn. The machine was shared with other builds (load about 30), so the parallel chunks/s
swing by ±20 % run to run (the legacy terrain, where nothing folds, measured 921 against 1,139); the one-thread
interleaved times are the comparison.

| s | Place | Noise octaves per sample (whole: 83) | One thread, ms per chunk grid (specialized / whole) | Speedup |
|---|---|---|---|---|
| 0.01 | grassland (20°, 0°) | 74.2 | 44.1 / 46.6 | 1.06 |
| 0.01 | the desert canyon | 61.7 | 67.0 / 78.2 | 1.17 |
| 0.1 | grassland | 62.8 | 43.8 / 51.7 | 1.18 |
| 0.1 | the desert canyon | 58.5 | 62.4 / 73.8 | 1.18 |
| 1 | grassland | 53.0 | 47.4 / 61.2 | 1.29 |
| 1 | the desert canyon | 54.6 | 33.7 / 40.7 | 1.21 |
| 0.1 | legacy terrain (nothing to fold) | 19 | 4.6 / 4.6 | 1.00 |

What it showed:

- **Near the ground a chunk evaluates a fraction of the program**: the first chunk of the grassland selection kept
  21 of 83 octaves (the continents, a volcano's size noise and the meter band). The average stays high because the
  selection's coarse chunks are kilometers across (hundreds of km in planet meters at s = 0.01): they see every biome
  and feature, and they are as many as the fine ones. Specializing per sub-box of a coarse chunk is the next lever.
- **Specializing costs 0.01 to 0.05 ms a chunk** against 40 to 80 ms of sampling.
- **The canyon system costs more than phase 2's** (83 octaves and 2,467 words for the whole program against 78 and
  2,140, and two `veach:cells@1` nodes at 27 hashed cells a sample), paid only where a chunk can see a desert.
