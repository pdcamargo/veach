# 0123: The scatter is data placed canonically per cell and drawn in tiers; entities only on demand

Date: 2026-11-29

## Status

Accepted. Decides VCH-159 (the scatter engine), VCH-184 (grass carpets), VCH-181 (wind), VCH-177 (mesh blending),
VCH-178 (contact shadows), and the far tier of VCH-180 as built (merged canopies; octahedral impostors stay open).
Builds on [0103](0103-biomes-and-terrain-features.md) (scatter sets in biome data),
[0117](0117-procedural-nature-parametric-skeletons.md) (procedural models), [0093](0093-gpu-driven-core.md) (the
GPU-driven path), [0104](0104-far-terrain-weights-and-lod-cross-fades.md) (dither cross-fades),
[0043](0043-determinism-tiers-and-strict-floating-point.md) (determinism tiers), [0054](0054-terrain-edits-and-water.md) (edits as a
journal) and [0113](0113-features-are-reusable-components.md). [Spec](../specs/scatter/spec.md),
[guide](../guides/scatter.md), [findings and screenshots](../research/spikes/scatter/README.md).

## Context

The owner wants dense vegetation planets ("it gives me joy"): forests, meadows with No Man's Sky-like grass carpets,
rocky areas, alien flora, from the ground to orbit; and described the architecture: a tree is data, not an ECS
entity, until it needs to be one. Which trees exist and where must agree across machines and the server (harvesting),
so placement is canonical; how they are drawn is visual. Hundreds of thousands of trees and millions of grass blades
cannot each be an entity, nor a CPU-written GPU record every frame (ADR 0093 measured 31 ms of CPU for 467,767 entity
draws).

## Decision

1. **Placement is a pure function per cell.** A body's sphere is cut into ~64 m cells on a tangent-warped cube
   (`nature::ScatterGrid`). Each layer (a biome scatter set) lays one hashed candidate per slot `spacing_m` apart; it
   survives with probability density x slot area x the layer's cluster noise (forests and clearings) x the sampler's
   weight (the set's rules and its biome's weight, from the body's canonical terrain); its item, variant, size and
   yaw come from the same hash. The instance id is the hash of the seed, the layer, the cell and the slot. Only `+ - *
   /`, `sqrt`, `floor`, `veach::dmath` and counter-based hashing (ADR 0043); hashes are committed in tests. The ground
   radius is the biome height refined by two Newton steps on the voxel density, so instances stand on the surface the
   chunks and colliders are meshed from.
2. **Tiers by distance, one instance path.** Cells within `Scatter::mid_m` are drawn as `render::InstanceBatch`es:
   each cell's instances of one model, uploaded once; every frame a compute pass writes their GPU-scene records, two
   per instance (its LOD by distance and, while it crosses over, the next, dithered against each other as ADR 0104's
   terrain swaps), with a distance window that dithers too. No CPU work per instance per frame; culling, the
   visibility buffer, shadows, shading and temporal AA treat them as any instance. Near (`near_m`) they sway; past it
   they are still. Past `mid_m`, out to `far_m`, the far tier draws each 256 m region's canopy as one merged mesh of
   crowns (HLOD), built on a job from the same layers on a coarser slot grid (visual tier, deterministic); past it the
   terrain's color carries the forest.
3. **Entities on demand.** `collides` instances within `promote_m` of a viewer become entities (a static collider
   where the frame has a physics scene, the model as a child, `ScatterPromoted`) and the batch hides them; they go
   back to data when the viewer leaves.
4. **Removal is a canonical edit.** `ScatterBodies::remove_instance` (or a `ScatterHarvest` tag on a promoted entity)
   appends `{version, instance, tick, seq}` to the body's journal (hashed); every tier and every later placement of
   the cell drops the id.
5. **Ground cover is a cover layer.** A scatter set with `"cover": true` places dense clumps (`veach:grass@1` cards,
   blades drawn by the material) near the viewers only (`cover_m`), from lattices of the ground (2 m) and the rules
   (8 m), items picked in drifts so a field's color varies in patches, thinning in three tiers by id. Cover batches sit
   on the ground as drawn: a ground map (the terrain chunks near the camera rendered from above, depth only) is
   sampled by the batch expansion, because coarse chunks sit off the canonical surface by more than a grass clump is
   tall.
6. **Wind, blending and contact shadows are generic render features.** Meshes carry optional per-vertex branch data
   (`RuntimeMesh::deform`: the branch chain from ADR 0117's hierarchy); one `sway_position` in `fetch()` bends vertices
   for the visibility pass, shadows and the shading's reconstruction alike, with this and last frame's wind in each
   record for motion vectors. `MeshBlend` (and an item's `blend_m`) mixes two blending surfaces' shading across a
   noise-broken band where they meet at nearly the same depth, on the visibility buffer's instance ids; the terrain
   always blends. `ContactShadows` marches toward the main sun through the depth buffer and multiplies its shadow.
   Components per ADR 0113: `Scatter`, `ScatterReadout`, `ScatterPromoted`, `ScatterHarvest`, `MeshBlend`, `Sway`,
   `ContactShadows`.
7. **The engine owns the machinery, the toolbox the data.** `nature::place` and friends (canonical) are in
   `engine/nature`, `ScatterModule` in `engine/runtime`, the batch path and the effects in `engine/render`. The space
   toolbox's `PlanetScatter` turns biome scatter sets into layers and answers the sampler from `PlanetTerrain`; sets
   gain `spacing_m`, `cluster`, `colors` (palette bodies grow alien flora), `cover`, `patch_m` and item `preset`,
   `variants`, `align`, `sink_m`, `wind`, `blend_m`, `draw_m`, `harvestable`.

## Consequences

- From the ground, 200 m, 2 km and orbit the temperate planet shows meadows in grass carpets, forests and clearings,
  boulders and scree, desert rocks and tufts; palette bodies show violet and teal carpets, spiral and tendril trees and
  glowing pods (findings).
- `InstanceRecord` grows from 256 to 304 bytes (wind data, sway height, blend width, two winds).
- A scene with batches is never "still" (cached shadow cascades are redrawn every frame), and each batch instance
  costs two records: the performance pass (VCH-170) owns both, plus per-instance LOD capacity bounds.
- Placement is CPU work on jobs (a 64 m forest cell: hundreds of terrain queries); a viewer arriving somewhere sees
  cells fill in over some frames. The disk cache (VCH-153) and the space-colonization trees (VCH-183) build on the
  same keys.
- Photo mode draws neither batches nor wind (its TLAS is built from CPU records).
- Handmade models in scatter sets are parsed and placed but not drawn yet (follow-up in VCH-159).

## Alternatives considered

- **An entity per tree** (the plant lab's way): simple, but ADR 0093 measured the CPU cost at this scale; entities stay
  for what gameplay touches.
- **CPU-written records per instance per frame** through `MeshDraw`: works for thousands, not for a forest to the
  horizon plus grass; the GPU expansion writes them instead.
- **GPU placement of every layer from a GPU terrain evaluator:** no GPU field evaluator exists yet, and canonical
  placement must run on a server; grass, which is visual, is placed on CPU jobs per cell from lattices (cheap) and
  snapped to the drawn ground on the GPU. A compute generator for grass is a later optimization behind the same
  `InstanceBatch` (VCH-184 follow-up).
- **Octahedral impostors for the far tier:** better silhouettes and colors, but a bake pipeline (materials evaluated
  into an atlas per model) the renderer does not have; merged canopies read as forest from 1.5 km on and are built
  from the same data. Impostors remain VCH-180.
- **Mesh blending by borrowing a GBuffer channel:** the visibility buffer already names each pixel's instance, whose
  record carries the blend width.
