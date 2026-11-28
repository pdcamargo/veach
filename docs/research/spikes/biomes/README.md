# Biomes and terrain features: findings (phase 1, VCH-158; phase 2, VCH-160 and VCH-161)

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
