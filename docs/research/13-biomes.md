# Biomes, terrain features and the planet lab: design

The design behind [ADR 0103](../adr/0103-biomes-and-terrain-features.md) and the [biomes spec](../specs/biomes/spec.md)
(VCH-158). How creators shape a planet's ground from data, how that becomes canonical terrain, what phase 1 built,
and what the later phases add. The how-to is the [guide](../guides/biomes.md).

## Goals

From the owner (2026-11-28): planets are explorable and good to look at; creators modify, extend or build a biome
from scratch; things to place and compose are forests, rocky areas, beaches, swamps, volcanoes, explorable features
(caves, trenches, canyons), coastlines; biomes are data plus Luau, edited live in a planet lab; humans and agents use
the same API; a visual node editor comes much later over the same data (VCH-151).

Constraints from the architecture: terrain shape is canonical (colliders, digs and saved edits sit on it,
[ADR 0043](../adr/0043-determinism-tiers-and-strict-floating-point.md)); field graphs are the per-sample language,
Luau never runs per sample ([ADR 0052](../adr/0052-procgen-runtime.md), [0070](../adr/0070-generator-sandbox-rules.md));
samples are pure functions of position ([0084](../adr/0084-amendments-from-building-procgen.md)); planetary landforms
scale with s_p, meter detail never does ([0049](../adr/0049-scale-model.md)); a body's terrain is pinned when it is
anchored ([0055](../adr/0055-universe-identity-and-versioning.md)); a body shows six surface layers
([0098](../adr/0098-terrain-materials.md)).

## The data model

Three levels, each a file kind or a registered kind:

| Level | What it holds | Where |
|---|---|---|
| **Planet type** (`*.planet.json`) | which bodies it claims (`when`), its climate model's knobs, planet-wide features (the planetary band, volcanism), `finish` features (the meter band), its biomes, cave band depth, sea level | built-ins in `space/biomes/`, a project's `biomes/` |
| **Biome** (`*.biome.json`) | an envelope (windows over temperature, moisture, altitude, an optional noise patch; a priority), terrain features, surface slots and rules, scatter sets, an optional hook | same |
| **Feature kind** (`space:canyons@1`) | parameters with units, lowered to field-graph nodes | C++ in `space/` (and `space:graph@1`: the creator's own nodes) |

A biome is a package: its shape (features), its look (surface slots), its life (scatter) and its logic (hook) travel
together, so a creator who adds a "redwood ravines" biome writes one file. A planet type is the recipe for a kind of
world: the same biome may serve several types (a desert biome on temperate and on arid worlds).

### How features compose

```text
h = planet features in order (continents, basins, volcanoes...)              planetary band, regional landforms
climate(p, h):  T = mean + equator − pole sin²lat − lapse·h/relief ± noise   the climate sees this height
                M = noise, drier up high, scaled per type
for each biome in priority order (ties by id):
    mask_b = window(T) · window(M) · window(h/relief) · window(patch noise)
    h += mask_b · Σ deltas of its features (each feature sees the height so far within the biome)
h = finish features (the meter band)
d = −h on the sphere; caves carve within the cave band below the surface (voxel)
```

- **Masks are smooth windows**, so borders are gradients the creator controls by window width. Blending by priority
  is a partition of unity by construction (the weights of the biomes at a point sum to 1, `[biomes.AC4]`), without a
  division (whose bounds explode where the sum is small).
- **Biomes add deltas, they do not blend heights.** `h + m(h_b − h)` is the same function, but interval arithmetic
  sees `h_b − h` as twice the range of `h`, and five biomes made the slice planet's proven range ±37 km: no chunk
  could be skipped. Deltas keep each biome's range to its features' own.
- **Planet features feed the climate; biome features do not.** Snow sits on volcanoes because they are planet
  features; a canyon does not make itself colder. That breaks a cycle (biome masks depend on climate, climate on
  height) and keeps the lowering a straight list.
- **Point features are a generic node.** `veach:spots@1` scatters candidates in a cubic lattice and keeps those whose
  projection onto the sphere stays in their cell: a function of the direction alone, at most 27 cells per sample,
  bounded slope. Volcanoes and craters are profiles over it; future boulders fields, sinkholes, impact basins,
  geysers' cones and cenotes are too.
- **Heights carry units** (`relief`, `planet_m`, `m`); the realization layer converts them, so no stage reads a scale.

### Distribution: climate fields to biome map

Phase 1 uses the climate stand-in the terrain materials already had (temperature from the body's mean, latitude and
altitude, moisture from continental noise), now inside the field graph, so terrain masks and the surface's fields
are the same canonical numbers. The research's climate stage (B3, energy balance per latitude with moisture from
oceans and rain shadows, [research 03](03-generation-pipeline.md)) replaces the formulas later without changing the
data model: envelopes stay windows over temperature and moisture (Whittaker-style), plus altitude and patches.

### Determinism and versioning

- The lowered graph is canonical; its hash (with the cave band) is the body's **terrain hash**. Committed shape
  hashes at s = 0.01 and s = 1 are checked on macOS and Windows CI (`[biomes.AC3]`).
- Feature kinds are versioned like node types: a changed lowering is `@2` beside `@1`.
- Biome and planet type files have `version`s and content hashes; the catalog has a hash. When persistence lands, a
  save vendors the files its anchored bodies were generated with, by content hash (as ADR 0055 vendors Luau mods),
  and the universe manifest carries the catalog hash. A project edit then changes unanchored bodies only.
- `Universe.terrain = "legacy"` keeps the first slice's graphs runnable; with every feature off, the temperate type
  reproduces them bit for bit (`[biomes.AC2]`), which is how the change was made safe.

### Overrides, extension, from scratch

Built-ins are files compiled into `veach::space`; a project's `biomes/` folder sits over them. Same id replaces;
`"extends"` merges a document onto a base (RFC 7386); extending your own id patches the built-in. A new biome joins a
world by patching the planet type's `biomes` list. "From scratch" is a biome whose features are `space:graph@1`
fragments, or a new planet type. Every error names the file, the field and the fix; a broken file keeps the last good
catalog.

### Luau

Hooks run once per body in the generator sandbox and compute parameters from the body's physical record (more
volcanoes on hot heavy worlds). They never run per sample. Phase 2 can add Luau feature *builders* (the field-graph
builder already exists, `Sandbox::build_graph`) so a creator writes a feature kind in Luau that lowers to nodes, the
same way the C++ kinds do.

### Water: the seam

Beaches, swamps, lakes, coastlines need a water level. Phase 1 records `sea_level` (a fraction of the relief) per
planet type and shapes coasts with `space:flats@1` toward a level; nothing floods and nothing draws water. Water is
VCH-155 (oceans, lakes, rivers, waves, underwater): it will read `sea_level`, add lake levels per basin
([ADR 0054](../adr/0054-terrain-edits-and-water.md): water is levels, not voxels), and give biomes water-aware
inputs (distance to shore, depth below sea level) as climate fields. Coastline shaping (cliffs, fjords, reefs) is a
feature family over that distance (VCH-160).

### Scatter: the seam (owner direction 2026-11-28)

A biome's scatter sets declare what grows or lies where: a density, the same rules as surface slots, and items that
are either **handmade models** (an asset path or id) or **procedural generators** (an id and parameters: a plant
generator with branching, curvature, leaf, color; a rock generator; VCH-152), placed by the same rules. Procedural
meshes and impostors are generated once from the seed and cached on disk per galaxy, evicted for galaxies left
behind and regenerated identically on revisit (VCH-153, versioned per ADR 0055). Items marked `collides` are placed
canonically on the CPU (trees you bump into, rocks you mine); the rest are visual and placed on the GPU (grass,
pebbles), as research 05 §7.4 decided. The scatter engine is VCH-159; phase 1 validates the declarations only.

### The planet lab

Its own app (`apps/planet-lab`), like the slice: a seed and a scale in its startup script, the sun held at an hour
over the camera, a camera from orbit to the ground, switches for the planet type, each biome and each feature, a
live rebuild when a file changes. Its whole state is two components (`PlanetLab`, `PlanetCamera`) and a readout,
so keys, Luau and MCP drive it the same way; `planet_find` aims the camera, `planet_point` checks a place.

## Phases

| Phase | Contents | Status |
|---|---|---|
| 1 | Data model, catalog, built-ins converted from the four biome sets (16 biomes on 4 planet types), feature kinds (continents, basins, detail, volcanoes, craters, canyons and river valleys, mesas, dunes, flats, caves, raw graphs), hooks, hot reload, the lab, the MCP tools, the slice planet on biomes | built (VCH-158) |
| 2 | Scatter engine from scatter sets (VCH-159: built, [ADR 0123](../adr/0123-scatter-as-data-in-tiers.md)); water and coastlines (VCH-155); more features: trenches, overhangs and arches, sinkholes, glacial valleys, swamps with water, erosion-like channels; Luau feature builders; the lab on moons and other bodies (VCH-160) | backlog |
| 3 | The climate stage replacing the stand-in; more surface layers per body (VCH-146); tighter terrain bounds (VCH-161); vendoring files into saves; a visual node editor over the same data (VCH-151) | backlog |

## Measured

- Lowering the slice planet (7 features, 5 biomes) compiles within the interpreter's 16 registers.
- Bounds: the slice planet's density error bound is 6 m (legacy 0.4 m) and its range a few kilometers; with caves a
  box must lie that far below the band to prove solid. Streaming samples more chunks near the surface than before
  (not yet measured in chunks/s; VCH-161).
- Shots, before/after and the hot-reload sequence: [spikes/biomes](spikes/biomes/README.md).

## Alternatives considered

- **Normalized biome weights by division:** unbounded slopes where the sum is small; see the composition above.
- **Height blending per biome:** the same function, unusable bounds; see above.
- **Features only as C++ node types:** every new landform needs engine work; kinds lowered to fragments plus
  `space:graph@1` keep it in data.
- **Biomes chosen per planet (the four sets):** no borders, no regional landforms; kept as `legacy`.
- **A separate biome map stage on a cube map (B4):** right for the climate stage's non-local inputs (rain shadows,
  drainage); for phase 1 the per-sample climate in the graph is simpler, canonical and needs no coarse-map sampling
  node (VCH-121 adds `veach:sample_cubemap@1` when the stage lands).
