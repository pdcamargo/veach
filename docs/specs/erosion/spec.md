# Erosion at generation

**Status:** Implemented (spike VCH-175; inland canyon country and multiple-flow side canyons, VCH-185)
**Area:** procgen, space
**Owner:** dev lead (the owner approved the spike, 2026-11-28)

## Summary

Landforms that look made by water and time: a planet type names regions around landmark features (a canyon system, a
mountain belt) that are eroded once when the body is generated, cached on disk, and read back by the terrain's field
program as maps. Noise still adds the fine detail.

## Motivation

Three noise-only rounds (ADR 0103, 0108, 0114) stayed soft against the owner's canyon references. Rivers, cliff retreat
over hard and soft beds and talus need a simulation over a grid; ADR 0118 decides how that fits a terrain that must stay
canonical and a pure function of position.

## Requirements

- The erosion MUST be canonical: the same bits on every platform and any number of job threads (ADR 0043, 0073).
- A field program MUST read generated data only through maps it carries (`veach:map@1`); a sample MUST stay a pure
  function of its position given those maps (ADR 0074 rule 1).
- Box bounds MUST hold for map nodes, and boxes away from a map SHOULD fold it away (ADR 0114 decision 6).
- A region MUST be generated once per cache key and read back from disk after; the key MUST cover everything the map is
  made from (generator version, body, scale, the region's data, the input terrain).
- Outside its regions, the terrain MUST equal the terrain without erosion, sample for sample.
- Erosion MUST be data (a planet type's `erosion` block), reachable from C++, Luau biome files and the planet MCP
  tools like every feature (ADR 0113).
- A region SHOULD be able to keep its center away from open sea (`inland`) and out of high latitudes, so canyon
  country is dry (ADR 0122).
- The solver SHOULD offer drainage that does not follow the grid's directions and hillslope creep, so side canyons are
  few and deep rather than a comb of rills; both canonical.

## API sketch

```cpp
// engine/procgen
auto eroded = veach::procgen::erode(heights, {.width = 1024, .height = 1024, .cell_m = 22.3, .iterations = 400,
                                              .incision = 0.01, .strata = beds}, &jobs);
auto map = veach::procgen::FieldMap::make(veach::procgen::MapChart::around(dir, cell, 1024, 1024), channels);
veach::procgen::BodyConstants body{.seed = s, .radius_planet_m = r, .maps = {{"erosion.canyon", *map}}};
// graph: {"type": "veach:map@1", "inputs": {"p": "ps"}, "params": {"map": "erosion.canyon", "channel": "delta"}}

// space
veach::space::TerrainOptions options{.erosion_cache = project / ".veach/cache/erosion", .jobs = &jobs};
for (const auto& region : terrain->erosion_regions()) { /* name, place, size, cost, cache file */ }
```

```json
"erosion": { "regions": [ {
  "id": "canyon", "at": "space:desert/canyons", "avoid": ["space:temperate/ranges"],
  "size": { "relief": 12 }, "nodes": 1024,
  "input": { "space:desert/canyons": { "kind": "space:canyons@3", "params": { "profile": "valley", "forks": 0 } } },
  "exclude": ["space:temperate/detail"],
  "erosion": { "iterations": 400, "incision": 0.01, "weathering": 0.06 },
  "strata": { "thickness": 0.03, "cliff": [0.25, 0.55] },
  "detail": { "keep": 0.2 }
} ] }
```

## Acceptance criteria

- **erosion.AC1** — `erode` gives the same bits alone, on 4 threads and on every thread; its hash is committed.
- **erosion.AC2** — Erosion lowers the ground, collects sediment, drains the grid to its outlets and keeps held nodes;
  bad settings fail with `procgen.erosion_invalid`.
- **erosion.AC3** — A field map is a B-spline that is exactly its outside value beyond its grid, whose box ranges hold
  every sample; a ragged border and a truncated cache file fail with `procgen.map_invalid`; a saved map reads back with
  the same hash.
- **erosion.AC4** — `veach:map@1` evaluates to the map's samples, its lattice ranges hold, and a box away from the map
  specializes it to a constant; a missing map fails with `procgen.graph_invalid`.
- **erosion.AC5** — A planet type's region is generated once, written to the cache directory, read back with the same
  terrain hash; switched off it is the noise terrain; outside the region heights are unchanged; map and terrain hashes
  are committed.
- **erosion.AC6** — Multiple-flow drainage with creep gives the same bits alone, on 4 threads and on every thread (hash
  committed) and at most half as many channels across a tilted plane as D8; creep past 0.15 fails with
  `procgen.erosion_invalid`.
- **erosion.AC7** — A region with `inland`, `max_latitude` and `"seek": "area"` is centered under that latitude with no
  open sea on rings out to the inland distance; its `strata.colors` become the surface's beds (white and red ones,
  bench shares under a half) and the slots that ask take them; bad colors fail with `biome.invalid` naming the region.

## Out of scope

- A whole-planet coarse erosion map (continental drainage): after rivers and lakes need it (VCH-155, VCH-185).
- Regions on other planet types, beds that differ between regions or tilt: VCH-185.
- Rivers on canyon floors: VCH-155.
- The GPU field evaluator reading maps as textures (VCH-185).
- Eviction and budgets for the cache: VCH-153.

## Open questions

None.

## Links

- ADRs: [0118](../../adr/0118-terrain-from-generated-erosion-maps.md), [0122](../../adr/0122-rock-beds-broken-rock-and-inland-canyon-country.md), [0114](../../adr/0114-canyon-systems-mountain-chains-and-chunk-programs.md), [0108](../../adr/0108-landforms-on-the-sphere-and-local-box-ranges.md), [0053](../../adr/0053-terrain-density-field.md)
- Backlog: VCH-175, VCH-185, VCH-153, VCH-146, VCH-155
- Guides: [biomes](../../guides/biomes.md#erosion), [procgen](../../guides/procgen.md)
- Findings: [spikes/erosion](../../research/spikes/erosion/README.md), [spikes/terrain-look](../../research/spikes/terrain-look/README.md)
