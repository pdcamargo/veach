# Biomes and terrain features, phase 1: findings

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
