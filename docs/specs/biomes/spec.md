# Biomes and terrain features, and the planet lab

**Status:** Implemented (phase 1, VCH-158; phase 2, landforms and cave systems, VCH-160/161: AC11-AC13; phase 3,
canyon systems, mountain chains and specialized chunk programs, VCH-160/168: AC12, AC14, AC15)
**Area:** space, procgen, voxel, apps
**Owner:** dev lead (the owner set the direction on 2026-11-28: biomes are creator data plus Luau, edited live in a
planet lab, one API for humans and agents)

## Summary

A planet's ground is data: a planet type and the biomes it lists, as JSON with optional Luau hooks, built into the
toolbox and overridable, extendable or replaceable by a project's own files. Their terrain features (continents,
volcanoes, craters, canyons and river valleys, mesas, dunes, flats, caves, your own field-graph nodes) lower to one
canonical field graph per body; their surface slots become the body's terrain materials. The planet lab generates a
planet from a seed and a scale, flies a camera over it, switches biomes and features, rebuilds when a file is
edited, and answers MCP queries about any point. Design: [research/13-biomes.md](../../research/13-biomes.md).

## Motivation

The owner's goals: explorable planets, eye candy, and creators who can modify, extend or build a biome from
scratch. Before this, a body's shape was one of two C++ graphs and its look one of four fixed biome sets: no
borders, no regional landforms, nothing a creator could change without C++. VCH-158.

## Requirements

- Biomes and planet types MUST be JSON files with a format version, namespaced ids and versions, validated with
  errors that name the file, the field and the fix (`biome.invalid`, `biome.unknown`, `data.parse_failed`).
- The built-ins MUST be compiled into `veach::space`; a project's `biomes/` files MUST override them by id or
  extend them by RFC 7386 merge patch (`"extends"`), and MAY add new ones.
- A planet type MUST say which bodies it claims (`when` over atmosphere kind, habitability, moon, mean temperature;
  highest priority first), its climate, planet-wide features (before the biomes) and `finish` features (after),
  its biomes, its cave band, and MAY give a sea level (a seam until water, VCH-155).
- A biome MUST have an envelope (windows over temperature, moisture and altitude, an optional noise patch, a
  priority), and MAY have features, surface slots (a layer role and ADR 0098 rules) and scatter sets.
- Scatter sets MUST declare their items as handmade models (an asset path or id) or procedural generators (an id
  and parameters, VCH-152), placed by the same rules; the scatter engine consumes them later (VCH-159).
- Features MUST lower to field-graph nodes; the terrain MUST be canonical (the same bits on macOS arm64 and Windows
  x64) and its hashes committed; a lowering change MUST be a new kind version.
- Hooks MUST run in the generator sandbox (ADR 0070), once per body, with the body's physical record, and write
  declared outputs that feature parameters read.
- The project's files MUST hot reload through the asset system; a broken file MUST keep the previous catalog.
- The realized universe MUST NOT change a body's terrain by itself; the planet lab MUST rebuild on switches and on
  catalog changes.
- MCP MUST answer, for any point, the ground height, climate, biome weights and each feature's contribution, and
  find where a biome or a feature is strongest.

## API sketch

```json
{ "veach_biome": 1, "id": "space:desert", "version": 1,
  "envelope": { "priority": 10, "temperature": { "above": [1, 5] }, "moisture": { "below": [0.2, 0.3] } },
  "features": [{ "id": "canyons", "kind": "space:canyons@1",
                 "params": { "profile": "canyon", "wavelength": { "planet_m": 400000 }, "depth": { "relief": 0.18 } } }],
  "surface": [{ "role": "beach_sand", "palette": "sand",
                "rules": [{ "slope": { "below": [0.12, 0.25] }, "depth": "surface" }] }],
  "scatter": [{ "id": "cacti", "density": 0.0005, "rules": [{ "depth": "surface" }],
                "items": [{ "generator": "space:succulent@1", "params": { "arms": 3 } }, { "model": "models/rock.glb" }] }] }
```

```cpp
auto catalog = veach::space::build_biome_catalog(project_files, hook_reader);   // Result<BiomeCatalog>
auto terrain = veach::space::planet_terrain(system, body, *catalog, {.disabled_features = {"space:desert/mesas"}});
(*terrain)->density();                   // the voxel::ProgramDensity
(*terrain)->terrain_hash();              // what a save pins
(*terrain)->query(position);             // TerrainPoint: height, climate, biome weights, feature meters, cave
(*terrain)->surface(library, palette);   // TerrainSurfaceDesc (ADR 0098)
universe.rebuild_terrain(world, body, options);   // the planet lab's rebuild
```

MCP: `planet_biomes {}`, `planet_point {latitude, longitude, body?}`, `planet_find {biome | feature, count?, body?}`.
Components (planet lab): `PlanetLab {planet_type, disabled_biomes, disabled_features, live, hour}`,
`PlanetCamera {latitude, longitude, altitude, heading, pitch}`, `PlanetLabReadout`. Universe gains `terrain`
(`""` or `"legacy"`) and `planet_type`.

## Acceptance criteria

- **biomes.AC1** — The built-in catalog has four planet types and their biomes; on the slice system the home planet
  is temperate and its moons airless, each body judged by its own B1 and atmosphere records (body i's at i - 1), and
  every solid body's surface fits in six layers.
- **biomes.AC2** — With its features off, the temperate planet's density equals the legacy `space:terrain.rocky`
  terrain bit for bit at 2,000 points.
- **biomes.AC3** — The slice planet's terrain hash and density hash at s = 0.01 and s = 1 are committed; a second
  lowering gives the same.
- **biomes.AC4** — Over a 90 × 180 grid the biome weights sum to 1; volcanoes, canyons and river valleys each change
  the ground by at least their committed share of the relief somewhere; the desert and snowfields dominate somewhere.
- **biomes.AC5** — Errors name the file and the fix: an unknown field (did-you-mean), a window that does not rise, an
  unknown kind (the closest), an unknown parameter (the list), a planet-only kind in a biome, a missing biome, an
  extends of nothing, a scatter item that is neither model nor generator, a hook without outputs, invalid JSON, more
  than six surface layers (the VCH-146 hint).
- **biomes.AC6** — A project file extending its own id patches a built-in (version, features replaced, slots kept,
  the shape changes); a new biome added through an extended planet type, built from scratch with `space:graph@1`,
  shapes the ground where it dominates; disabling a biome removes it, the same switches give the same terrain, a
  forced planet type is used and a misspelled one is refused with the closest.
- **biomes.AC7** — The lava fields' hook runs in the sandbox, its output reaches the graph, two lowerings agree, and
  a hook breaking a sandbox rule (`^`) fails with its file named.
- **biomes.AC8** — Caves carve tunnels within the band below the ground: air above the ground, rock below the band,
  tunnels between; a box well below the band proves solid.
- **biomes.AC9** — The project's files load as assets; an edit reloads into a new catalog generation; a broken edit
  is reported by the reload and keeps the previous catalog; a new file is found by the next rescan.
- **biomes.AC10** — The planet lab starts headless on the null RHI, lowers the slice planet and rebuilds it when a
  script switches a feature off; its types are generated and its scripts type-check.
- **biomes.AC11** — Cave systems (`space:caves@2`, built into the grassland and the desert): over a patch of grassland
  some columns hold passages and most do not, passages open at the ground somewhere, the ground above is air and
  nothing below the band is carved; a 16 m box in the band away from every system proves solid (phase 1's caves
  cannot prove it) and its local rounding bound is no more than the global one.
- **biomes.AC12** — The desert's canyon system (`space:canyons@3` since phase 3) at s = 0.1 is deeper than a quarter
  of the relief, its walls hold at least 6 cliff steps (steeper than 50 degrees) and 20 bench steps (flatter than 9
  degrees) on two transects, and side canyons cut more than a tenth of the relief beyond 4 km from its deepest place.
- **biomes.AC13** — Mountain ranges, rifts and layered mesas each change the slice planet's ground by their committed
  share of the relief (`[biomes.AC4]`); with every new feature off the temperate planet is still the legacy terrain
  (`[biomes.AC2]`); the screenshots, the relief previews and the streaming numbers (VCH-161: chunk jobs per second of
  a governed descent and chunks/s, legacy against features at s = 0.01, 0.1 and 1, `veach-bench-planet`) are in the
  [findings](../../research/spikes/biomes/README.md#phase-2-landforms).
- **biomes.AC14** — A mountain range (`space:ranges@2`) at s = 0.1, on two 40 km transects through its strongest
  place, holds at least 6 crests (the highest point within 1.5 km, 100 m over the lowest on both sides) and 20 steps
  steeper than 0.6, rises more than 0.7 of the relief and spans more than half of it.
- **biomes.AC15** — Chunks at a canyon, a range and plain grassland, at levels 0, 2 and 4, sample the same bit for bit
  with their box's specialized program as with the whole one (VCH-168), and every one of them evaluates fewer noise
  octaves; the streaming numbers and the screenshots against the owner's references are in the
  [findings](../../research/spikes/biomes/README.md#phase-3-canyon-systems-mountain-chains-pruned-chunks).
- **biomes.AC16** — Chunks at a canyon and plain grassland, at levels 0, 5, 8 and 11, sample the same bit for bit (grid
  and every face) in parts specialized again from the chunk's program (`ProgramDensitySettings::tile`, VCH-198) as
  with the chunk's program over the whole grid; `ProgramDensity::distances` (one batch, specialized to the points'
  ball) gives every distance bit-equal to `distance()` one point at a time on 400 points around each place.
- **biomes.AC17** — Caves that follow the ground (`space:caves@3`, the grassland's and the desert's since VCH-235,
  [ADR 0152](../../adr/0152-caves-follow-the-ground-and-sealed-cavities-are-not-drawn.md)): over AC11's patch some
  columns hold passages and most do not, none has air deeper than 40 m under the ground, passages open at the ground
  somewhere, and at those mouths the query's `cave_open` is above -1.5 m (the scatter grows nothing there). The terrain
  hashes of `[biomes.AC3]` changed with it; `veach-bench-planet enclosed` measures the sealed cavities left (0.3 % of
  the drawn triangles at the slice's default start and meadow, from 24 % and 18 %).

## Out of scope

Water bodies and coastline shaping (VCH-155), the scatter engine (VCH-159), the remaining features and the lab on moons
(VCH-160), a heightfield planetary band (VCH-167), more surface layers or fields per body (VCH-146), a visual node editor
(VCH-151), vendoring biome files into saves (with persistence, ADR 0055).

## Links

- ADRs: [0103](../../adr/0103-biomes-and-terrain-features.md), [0108](../../adr/0108-landforms-on-the-sphere-and-local-box-ranges.md),
  [0114](../../adr/0114-canyon-systems-mountain-chains-and-chunk-programs.md), [0052](../../adr/0052-procgen-runtime.md),
  [0070](../../adr/0070-generator-sandbox-rules.md), [0053](../../adr/0053-terrain-density-field.md),
  [0098](../../adr/0098-terrain-materials.md), [0055](../../adr/0055-universe-identity-and-versioning.md)
- Backlog: VCH-158 (this), VCH-159, VCH-160, VCH-161, VCH-155, VCH-146, VCH-151, VCH-152, VCH-153
- Guides: [biomes](../../guides/biomes.md); findings and screenshots: [spikes/biomes](../../research/spikes/biomes/README.md)
