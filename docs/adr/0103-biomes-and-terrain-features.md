# 0103: Biomes and terrain features are creator data lowered to one canonical field graph per body

Date: 2026-11-28

## Status

Accepted. Builds on [0052](0052-procgen-runtime.md) and [0084](0084-amendments-from-building-procgen.md) (field
graphs), [0070](0070-generator-sandbox-rules.md) (generator hooks), [0053](0053-terrain-density-field.md) (the cave
band), [0098](0098-terrain-materials.md) (surface layers and rules) and [0055](0055-universe-identity-and-versioning.md)
(pinned terrain). VCH-158, [spec](../specs/biomes/spec.md), [design](../research/13-biomes.md),
[guide](../guides/biomes.md).

## Context

The owner's decision (2026-11-28): biomes are creator data plus Luau, edited live in a planet lab; humans and agents
use the same API; a visual node editor is a later human layer over the same data (VCH-151). Planets must be
explorable and good to look at, and creators must be able to modify, extend or build a biome from scratch: forests,
rocky areas, beaches, swamps, volcanoes, caves, trenches, canyons, coastlines.

Until now a body's terrain was one of two fixed graphs in C++ (`space:terrain.rocky`, `space:terrain.moon`) and its
surface one of four fixed biome sets (temperate, arid, cold, airless) chosen per planet. Terrain shape is canonical:
colliders, digs and saved edits rest on it, bit for bit on Mac and Windows ([0043](0043-determinism-tiers-and-strict-floating-point.md)).

## Decision

1. **Two data kinds, JSON with schemas.** A *planet type* (`<name>.planet.json`: which bodies it claims, its
   climate, planet-wide features, its biomes, cave band, sea level) and a *biome* (`<name>.biome.json`: an envelope
   over temperature, moisture, altitude and an optional noise patch with a priority; terrain features; surface slots
   with ADR 0098 rules; scatter sets; an optional hook). Ids are namespaced (`space:desert`, `mygame:jungle`).
   `veach schemas` writes their schemas from the parser's side (`space::biome_schema()`), since reflection has no
   arrays yet.
2. **A feature is a versioned kind with parameters, lowered to field-graph nodes.** Kinds are registered in
   `space/` (`space:volcanoes@1`, `space:canyons@1`, ... and `space:graph@1`, the creator's own nodes); each lowers
   to a fragment over existing node types. What needs new per-sample code becomes a generic engine node
   (`veach:spots@1` places point features on the body's sphere; `veach:window@1`, `veach:terrace@1`,
   `veach:axis@1`, `veach:min@1`, `veach:max@1`). No per-sample Luau. A changed lowering is a new kind version.
3. **Composition order is fixed:** the planet type's features, then the climate from that height (temperature
   from latitude, altitude and a noise; moisture from noise, scaled per type), then each biome's features summed into
   one delta and added times its mask, biomes in priority order (ties by id), then the planet type's `finish`
   features (the meter band), then caves. A biome adds `mask × Σ deltas`, never blends two heights: blending heights
   made the interval bounds double per biome, so classification proved nothing.
4. **Heights and lengths carry units.** Horizontal lengths are `planet_m` (scale with the planet, sampled at
   `p_planet`) or `m` (never scale) as in 0052; heights may also be `relief` (a fraction of the body's realized
   relief). The realization layer turns heights into meters; no stage reads a scale.
5. **One graph per body is its terrain identity.** `space::planet_terrain` lowers the body's type and biomes to one
   field graph; its hash (with the cave band) is the terrain hash a save pins (0055). The same nodes compile into
   the surface's climate program and the query programs, so what an agent reads is what the terrain is.
6. **Caves are a voxel feature, generic.** `ProgramDensitySettings::cave_output` carves within a band below the
   generated surface; the toolbox's `space:caves@1` makes the output.
7. **Creators override by id and extend by merge patch.** A project's `biomes/` folder is loaded through the asset
   system (compound extensions `.biome.json`, `.planet.json`, `.biome.luau`); a project file with a built-in's id
   replaces it, `"extends"` merges onto a base (RFC 7386: objects merge, arrays replace; extending your own id
   patches the built-in). A broken file keeps the previous catalog and reports the error.
8. **Hooks are per body, in the generator sandbox:** a biome's `.biome.luau` gets the body's physical record and
   writes named numbers that feature parameters read (`{"hook": "volcano_chance"}`). Never per sample.
9. **The surface comes from the biomes' slots,** one slot per layer role across the planet type, each rule inside
   its biome's envelope (temperature and moisture are the surface's two fields). At most six roles per planet type
   until VCH-146; more is `biome.invalid` with that hint.
10. **The realized universe never changes its terrain by itself.** UniverseModule builds terrain from the world's
    catalog at genesis; only the planet lab rebuilds a body (`UniverseWorld::rebuild_terrain`) when switches change
    or a file reloads. `Universe.terrain = "legacy"` keeps the first slice's graphs runnable.
11. **The planet lab is its own app** (`apps/planet-lab`), like the slice (0088 rule 7): its own project, camera,
    keys and MCP-driven workflow.

## Consequences

- With every feature off, the temperate planet's density is the legacy terrain's bit for bit (`[biomes.AC2]`); with
  them, the shape hashes at s = 0.01 and s = 1 are committed and checked on both platforms.
- Creators and agents change a planet by editing JSON or Luau and see it rebuilt; `planet_find` and `planet_point`
  aim and verify, and screenshots confirm.
- The bounds are looser than the legacy graph's (the slice planet's density error bound is 6 m against 0.4 m; cave
  bands need the field's range below them to prove solid): more chunks sampled near the surface. VCH-161.
- Biome masks that use a noise patch shape the terrain exactly but the surface only by its climate windows: the
  rules see two fields. VCH-146 covers more fields or layers.
- Saved universes must vendor the biome files they were generated with (by content hash, as 0055 does for Luau
  mods) before persistence ships: the catalog hash and each file's content hash are already computed.

## Alternatives considered

- **Biome masks normalized by division** (each weight over their sum): needs a division node whose bounds explode
  near zero sums; the ordered additive blend is a partition of unity by construction.
- **Features as new C++ node types only:** every creator idea would need engine code; kinds lowered to fragments
  keep the engine generic and let `space:graph@1` express new shapes from data.
- **Per-sample Luau hooks:** too slow and not canonical (0052, 0070).
- **A planet lab mode of veach-lab:** the slice's precedent (0088) applies; a separate project and module keep the
  lab's spikes apart.
- **One biome set per planet (today's four):** no borders, no regional features; kept only as `legacy`.
