# Lakes and rivers from drainage; a coastline that stays one line

**Status:** Implemented (first pass: in eroded regions)
**Area:** procgen, space, render, apps
**Owner:** dev lead (lakes and rivers approved by the owner, 2026-11-30)

## Summary

Inland water made from the drainage an erosion region already carves: rivers along its channels down to the sea or a
lake, lakes in closed basins and dug hollows filled to their spill level, canonical data queries like the sea's, and
fresh water drawn with its own look. And the coast: the sea meets the land along one continuous shoreline, without
the sandbars and islets the meter band made on flat coasts.

## Motivation

The owner's playtest of 2026-11-30 ([feedback](../../playtest/2026-11-30-b-feedback.md)): "the coast doesn't read as
looking at the ocean: the sea doesn't extend continuously, and there are small sandy islands instead of a shoreline";
lakes and rivers approved as next (VCH-155). Home must look alive before more planets.

## Requirements

- The meter band MUST NOT move ground across the sea level where a planet type asks (`space:detail@1`'s `shore`), and
  SHOULD fade within that height of it; a coast feature MUST be able to steepen the ground through the waterline
  without moving it (`space:shore@1`).
- An erosion region MAY have `"water"`; the hydrology MUST be canonical (`veach::procgen::hydrology`, committed hash).
- Lakes MUST stand at their spill level (flat), in natural depressions deep and large enough and in `lakes.count`
  basins dug behind dams on gentle valley floors.
- Rivers MUST follow the drainage where its area passes `rivers.area` of the region, run down to an outlet (the sea,
  a lake, the border), widen and deepen with the area, and cut their channels into the ground.
- `PlanetTerrain::inland_water` MUST give depth, surface level and flow at any point; regions without water MUST keep
  their maps and cache keys.
- Nothing scattered MAY stand in the water or on its nearest banks.
- The renderer MUST draw the water's surface with no visible edge where it meets the ground (the terrain hides the
  surface under the banks); its look MUST be a Scriptable component (`InlandWaterLook`).
- The slice MUST offer `site = "river"` and `"lake"` on home.

## API sketch

```json
{ "id": "detail", "kind": "space:detail@1", "params": { "shore": { "m": 14 }, "shore_keep": 0.1 } }
{ "id": "shoreline", "kind": "space:shore@1", "params": { "rise": { "m": 4 }, "band": { "m": 0.6 } } }
"water": {
  "rivers": { "area": 0.012, "full": 0.15, "width_m": [12, 48], "depth_m": [1.2, 4.5], "bank_m": 0.7 },
  "lakes": { "count": 3, "radius_m": [220, 400], "depth_m": [6, 12], "rise_m": [4, 9], "on": [0.01, 0.1] },
  "calm_m": [12, 50], "banks_m": 60, "wetness": 0.5
}
```

```cpp
procgen::HydrologyResult r = *procgen::hydrology(heights, settings);    // ground, level, flow, distance, kind
std::vector<space::InlandWater> w = terrain->inland_water(points);       // depth_m, level_m, flow, bank
space::InlandWaterPatch patch = space::inland_water_patch(*map, radius, datum);  // the drawn mesh
```

```lua
veach.spawn("look"):set(c.InlandWaterLook, { clarity = 1, ripples = 1, foam = 1, tint = vector.one })
veach.spawn("slice"):set(c.Slice, { start = "ground", site = "lake" })
```

## Acceptance criteria

- **lakes-rivers.AC1** — On a valley with a closed hollow, the hollow fills to one flat level above its ground, a river
  reaches the outlet, dry nodes keep the level under their ground, the result is the same twice and its hash is
  committed.
- **lakes-rivers.AC2** — Dug basins hold lakes larger than the natural hollow alone; out-of-range settings fail.
- **lakes-rivers.AC3** — A temperate test planet's region with water has the water channels; at its deepest node the
  canonical query finds water with its surface at the ground plus the depth; far away none; the drawn mesh is built;
  the map's hash is committed.
- **lakes-rivers.AC4** — On home, in a 6 km square around the coast bookmark's beach, land and sea each come in few
  pieces: at most three islets and three puddles under a hectare and a half.

## Out of scope

- A whole-planet drainage, so rivers run everywhere and cross region borders (VCH-233).
- Buoyancy, swimming and currents that push (VCH-155 phase 4); waterfalls and rapids' spray (particles, VCH-188).
- Reeds and water plants (a scatter rule on the banks' wetness, VCH-233); underwater rendering (VCH-155 phase 6).

## Links

- ADRs: [0149](../../adr/0149-lakes-and-rivers-from-drainage.md), [0118](../../adr/0118-terrain-from-generated-erosion-maps.md),
  [0110](../../adr/0110-canonical-water-foundations.md), [0116](../../adr/0116-visual-ocean.md)
- Backlog: VCH-155, VCH-227, VCH-233
- Guides: [water](../../guides/water.md), [biomes](../../guides/biomes.md)
