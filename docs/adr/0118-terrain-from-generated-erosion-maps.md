# 0118: Terrain reads erosion simulated once at generation and cached; field programs read generated maps

Date: 2026-11-28

## Status

Accepted (spike VCH-175, owner-approved 2026-11-28). Amends [0053](0053-terrain-density-field.md) (the generator is
no longer noise alone) and [0103](0103-biomes-and-terrain-features.md) (planet types gain erosion regions). Keeps
[0074](0074-amendments-from-sp-08.md) rule 1: a density sample is still a pure function of its position, given the
body's generated maps. Builds on [0052](0052-procgen-runtime.md) and [0108](0108-landforms-on-the-sphere-and-local-box-ranges.md)
(field programs, local box ranges), [0114](0114-canyon-systems-mountain-chains-and-chunk-programs.md) (specialized chunk
programs), [0055](0055-universe-identity-and-versioning.md) (versions, the save), [0043](0043-determinism-tiers-and-strict-floating-point.md)
and [0073](0073-job-system-enkits.md). Spec: [erosion](../specs/erosion/spec.md); findings:
[spikes/erosion](../research/spikes/erosion/README.md).

## Context

Three rounds of noise-only landforms (ADR 0103, 0108, 0114) stayed soft and clay-like against the owner's Grand Canyon
references: no sharp cliff edges, no talus, shallow pale canyons from the air, ranges like dunes. Real canyon and
mountain landforms are made by erosion acting over time: rivers carving drainage networks, soft beds retreating under
hard ones, debris piling at the angle of repose. That is not a function of one position; it needs a grid, a solver,
time, and somewhere to keep the result.

## Decision

1. **Erosion runs once, at generation, over regions.** A planet type's `"erosion": {"regions": [...]}` names squares
   of ground around landmark features (`"at": "space:desert/canyons"`: where that feature changes the ground most,
   less what the `avoid` features change). When the body's terrain is first built (game creation or the first visit),
   each region is sampled from the terrain with the region's `input` params (a canyon starts as a valley network; the
   meter band `exclude`d), eroded by `veach::procgen::erode`, and kept as a map. The temperate type erodes one canyon
   system and one mountain belt, each 12 reliefs square on 1,024 x 1,024 nodes (22 m apart at s = 0.1, 70 m at s = 1).
   No whole-planet coarse map yet: decided from cost and result in the findings (a cube-sphere grid needs seams the
   solver and the map would have to handle, and at kilometer cells it shapes nothing the eye reads from the ground).
2. **The solver** (`engine/procgen`, generic): stream power along the steepest-descent drainage tree with an implicit
   update (Braun and Willett 2013) above a channel area; weathering of exposed faces by rock; collapse of rock and of
   loose debris at their own angles; depressions breached toward a lower outlet (Lindsay 2016), filled only below
   every outlet; sediment that thins. Rock comes from a column of beds over absolute height, each a soft part under a
   hard part; the same beds a `veach:strata@1` node then lays over the eroded ground, so the hard beds the erosion left
   steep become sheer cliff bands at any grid spacing.
3. **Canonical.** Double `+ - * / sqrt`, fixed iteration order; the parallel steps compute every node from the previous
   state and gather in a fixed neighbor order on `veach::JobSystem`; the priority flood pops by (height, index), a
   strict order every standard library pops the same. Lengths and rates follow the body's relief, so a region keeps its
   proportions at every scale. A committed hash checks Mac against Windows.
4. **Field programs read generated maps.** `veach:map@1` samples a `FieldMap` channel at p's direction: a gnomonic patch
   of the sphere, a cubic B-spline of float nodes in double, the outer two rings holding the outside value. A program
   carries its maps (`FieldProgram::maps`); its identity is its graph hash plus the maps' hashes. Box ranges come from
   the min and max of the nodes under the box's footprint (a pyramid), so chunks outside a region fold the whole region
   away (ADR 0114 decision 6) and a chunk's samples are bit for bit what they were without erosion.
5. **The terrain over a region**: the features a region overrides blend their own and the input lowering by the
   region's weight (`w in + (1 - w) own`, the own subtree dropping out of chunk programs inside); the eroded change
   (faded to 0 over the border band) is added after the meter band; the region's beds sharpen the eroded ground; the
   surface's climate fields see the eroded altitude, and drainage can make the ground wetter (greener valleys).
6. **Cache and versioning.** A region's map is cached as `<project>/.veach/cache/erosion/<region>-<key>.vmap`
   (`VEACH_CACHE_DIR` overrides, for tests and tools), the key hashing the generator version (`space:erosion@1`), the
   body's terrain seed, radius, relief and scale, the region's data and the input terrain's hash. It is a cache, not
   save data: same key, same bits, so any machine regenerates it identically (VCH-153 generalizes the cache per galaxy).
   A changed solver, schedule or channel set bumps the generator version; a changed region bumps the planet type's
   (temperate v5).
7. **What this changes for saves and generation** (product-visible, stated for the owner): terrain is no longer pure
   on-the-fly noise. A body with erosion regions costs seconds to generate the first time (7 to 16 s per region on
   the M5 Max, about 18 s for the temperate planet's two at s = 1 on a near-quiet machine; numbers in the findings) and
   16.8 MB of cache per region; later runs read a region back in under 0.1 s. Collision and digging depend on the
   cached data, so a server and its clients must hold the same maps: they regenerate them from the same seed and
   version (the fingerprint of ADR 0055 covers both), never ship them.

## Consequences

- The slice planet's terrain hash changes (temperate v5); away from the two regions every density sample is unchanged
  bit for bit, so the slice's landing and dig hashes are unchanged unless they fall in a region.
- Every app or test that builds the slice planet generates its regions once per cache directory; the unit tests share
  one under the build tree (`VEACH_CACHE_DIR`).
- The canyon reads as layered walls over talus with flat-topped mesas from low and middle distances; from far away the
  bands are geometry only (a color per bed still needs VCH-146). Ranges get dendritic ridges and graded valleys; snow
  and wetness follow the eroded ground.
- New errors `procgen.map_invalid` and `procgen.erosion_invalid`. Erosion data is biome data (C++, Luau through biome
  files, MCP through the planet tools), per ADR 0113.
- The GPU field evaluator, when it comes, needs the maps as textures (the op list does not carry them).

## Alternatives considered

- **More noise features** (a fourth round): every round fixed one look and kept the softness; the references are
  products of processes that noise does not run.
- **Erosion at runtime per chunk** (GPU or CPU): not a pure function of position, different results by chunk order,
  and the cost lands on streaming.
- **A particle (droplet) hydraulic simulation:** good at fine gullies, poor at drainage networks and cliff retreat,
  order-dependent (hard to make canonical in parallel).
- **A whole-planet cube-sphere erosion map at kilometer cells:** continental drainage, but it changes nothing a player
  sees near the ground and adds face seams to the solver and the map's bounds; left until rivers and lakes (VCH-155)
  need continental drainage.
- **Shipping the maps in saves:** large, and redundant with a canonical generator; the save keeps the version.
