# Scatter: vegetation, rocks and ground cover on bodies

**Status:** Implemented (first version; follow-ups in the backlog; canonical colliders for simulated bodies, VCH-199)
**Area:** nature, runtime, render, space
**Owner:** dev lead

## Summary

Trees, bushes, rocks, flora and grass carpets placed on a body by its biomes' scatter sets, canonically where gameplay
depends on it, and drawn in tiers from eye height to orbit without an entity per instance. Decision:
[ADR 0124](../../adr/0124-scatter-as-data-in-tiers.md). Guide: [scatter](../../guides/scatter.md).

## Motivation

The owner's direction (2026-11-29): dense vegetation planets, grass like No Man's Sky, forests seen from the ground,
200 m, 2 km and orbit, alien flora on alien-looking worlds; a tree is data until it needs to be an entity; harvesting
agrees across machines. VCH-159, VCH-184, VCH-181, VCH-177, VCH-178, VCH-180 (far tier).

## Requirements

- Placement MUST be a pure, canonical function of the seed, the layers and the ground, per cell, with stable,
  unique instance ids (ADR 0043: hashes committed).
- Instances MUST stand on the voxel surface the terrain is meshed from. Items with a footing
  ([ADR 0141](../../adr/0141-scatter-footing-and-rock-colliders.md)) MUST stand on its distance field within 5 cm with
  rock under them, never on steeper ground than their `max_slope`, sunk by their footprint's drop across the slope; trees
  and rocks MUST follow the ground as drawn (visual only), never floating over a coarser chunk.
- Drawing MUST NOT need an entity or a CPU-written record per instance per frame; LOD changes and distance windows MUST
  cross-fade with the terrain's dither.
- `collides` instances near a viewer MUST become entities with colliders where the frame simulates physics, and go
  back to data when the viewer leaves.
- The bodies a game simulates MUST collide with `collides` instances canonically ([ADR 0128](../../adr/0128-scatter-colliders-follow-the-simulated-bodies.md)):
  `ScatterBodies::update_colliders(frame, physics, scene, probes)` in the fixed step gives every such instance within
  `ScatterCollision::radius_m` of a probe's path (its velocity over `lookahead_s`) a static collider (a trunk capsule
  `trunk_height` of the tree's size, a rock's coarsest mesh at its size, none under `min_size_m`), placing the cells
  it needs on the spot, in instance-id
  order; never from the camera or the frame rate. A frame with a `ScatterCollision` gets no colliders from the
  viewers' promotion.
- A removal MUST be a canonical edit in a hashed journal that every tier and every later placement respects.
- Ground cover MUST cover the ground continuously near the camera, vary in color in patches, thin with distance and
  sit on the ground as drawn, the ground map's texels on a grid anchored near the camera so a clump's height never
  changes as the camera moves ([ADR 0133](../../adr/0133-foliage-that-holds-still-and-reads-green.md)).
- A cover set of `veach:blades@1` items MUST be laid as abutting grass tiles whose blades thin, never the tiles: the
  [grass spec](../grass/spec.md) ([ADR 0140](../../adr/0140-grass-is-geometric-blades-on-world-tiles.md)).
- Shadows MUST cost what the cascades can show: beyond `Scatter::shadow_lod_m` an instance casts from its next coarser
  LOD (its coarsest from four times as far), drawn into the shadow maps alone; LODs hand over sooner by the render
  scale (LODs by rendered pixels, ADR 0133).
- Plants MUST sway in the scene's wind from their branch hierarchy, the same in the visibility pass, shadows and
  shading, with motion vectors.
- Mesh blending and contact shadows MUST be components usable on any entity or camera.
- Bodies drawn in palette colors SHOULD grow alien flora (`"colors": "palette"` sets), Earth-like ones Earth-like flora.
- The far tier SHOULD show forests and clearings from 2 km; from orbit the terrain's color carries them.
- Far trees MUST be drawn as impostors baked from their own models and materials, per item variant
  ([ADR 0149](../../adr/0149-far-trees-are-impostors-baked-from-their-models.md)): the mid tier hands a tree over to its
  impostor with the LOD dither, the far tier draws the same impostors, and the bake keeps each mip's coverage.

## API sketch

```cpp
engine.import<veach::NatureModule>();
engine.import<veach::ScatterModule>();
veach::services(world).get<veach::ScatterBodies>().add(frame, source);  // a ScatterSource (space::PlanetScatter)
frame.set(veach::Scatter{.near_m = 150, .mid_m = 1500, .far_m = 5000, .cover_m = 150});
promoted_tree.add<veach::ScatterHarvest>();                              // chopped: a canonical edit
rock.set(veach::MeshBlend{.width_m = 0.3f});
camera.set(veach::ContactShadows{.length_m = 0.6f});
```

```json
{ "id": "forest", "density": 0.032, "spacing_m": 4.5, "cluster": {"wavelength_m": 520, "cover": 0.5},
  "colors": "scanned", "rules": [ ... ],
  "items": [{"preset": "veach:oak", "size_m": [10, 17], "variants": 4, "collides": true, "harvestable": true,
             "wind": 1, "blend_m": 0.25}] }
{ "id": "meadow", "cover": true, "patch_m": 16, "density": 1.6, "spacing_m": 0.6, "items": [ ... ] }
```

## Acceptance criteria

- **scatter.AC1** — Placing a cell twice gives the same instances; the hash for a fixed test ground is committed.
- **scatter.AC2** — Instance ids are unique; every instance stands on the ground (within 5 cm) inside its cell.
- **scatter.AC3** — A flat, full-weight layer places density x area instances within 20 %.
- **scatter.AC4** — A cell's center lies in that cell; cells near a point on a cube edge come from both faces.
- **scatter.AC5** — Ground cover and far canopies are deterministic; their hashes are committed.
- **scatter.AC6** — A removal is one journal edit (idempotent), hidden from every query and from a re-placed cell;
  the journal hash is committed; a frame without scatter is `scatter.unknown_body`.
- **scatter.AC7** — The planet lab shows the temperate planet's meadow, forest, desert and alien flora from the ground,
  200 m, 2 km and orbit (screenshots in the findings).
- **scatter.AC8** — `update_colliders` gives exactly the trees within 30 m of a probe at rest a collider (a ray across
  a trunk hits it), in ascending ids, and does nothing on a repeat; a probe at 100 m/s gets the trees 90 m ahead of
  it and not those behind; a harvest drops its collider; `enabled = false` drops all; two fresh engines make the same
  colliders; a 20 t box at 100 m/s at a trunk 150 m ahead finds it promoted 60 m out and stops at it.
- **scatter.AC9** — The ground map keeps its texel grid while the camera moves by fractions of a texel and when render
  space moves to the next 64 m cell; it stays centered within a texel of the camera (`tests/foliage_tests.cpp`).
- **scatter.AC10** — At the meadow and a forest beside it (frame 600, 2560 x 1440, 75%), consecutive frames differ by
  a mean FLIP under 0.035 with under 200 pixels above 0.5 (they were 0.049 and 3,000), and the forest renders in under
  16.6 ms of GPU at 50% (dynamic resolution's floor); measured in the
  [foliage findings](../../research/spikes/foliage/README.md) (VCH-204).

- **scatter.AC11** — Items with a footing stand on the sampler's distance field within 5 cm (where the radii are 0.8 m
  off and the field grows 1.4 per meter), never over a cave (rock 0.5 and 2 m under them), never steeper than their
  `max_slope`, sink by at least `bury` of their size; the plain placement of the same layer does put rocks over the cave
  and on steep ground; the hash is committed.
- **scatter.AC12** — A `collides` rock gets its mesh as a collider: a ray down meets its top within 0.15 to 0.45 of its
  size over its center, a 2 t box dropped on it comes to rest on it; a rock under `min_size_m` gets none.
- **scatter.AC13** — Impostor frames lie on the hemi-octahedral grid (straight up at its center, the horizon on its
  border); an impostor quad carries its model's frame and radius; an atlas keeps the share of texels passing the alpha
  cutoff within a quarter in every mip and carries the model's color into the texels around it.
- **scatter.AC14** — A layer whose `cluster.with` names another follows that layer's clusters (the same patches, its
  own floor inside them); with `outside` it grows in their clearings instead.

## Out of scope

- The disk cache of models and impostor atlases (VCH-153), handmade models in scatter sets
  (VCH-159 follow-up), a GPU grass generator, player interaction with grass, seabed and cave sets, a forest tint on the
  terrain seen from orbit, and the performance pass (VCH-170).

## Open questions

None.

## Links

- ADRs: [0124](../../adr/0124-scatter-as-data-in-tiers.md), [0149](../../adr/0149-far-trees-are-impostors-baked-from-their-models.md), [0117](../../adr/0117-procedural-nature-parametric-skeletons.md),
  [0103](../../adr/0103-biomes-and-terrain-features.md), [0093](../../adr/0093-gpu-driven-core.md)
- Backlog: VCH-159, VCH-184, VCH-181, VCH-177, VCH-178, VCH-180, VCH-153
- Guides: [scatter](../../guides/scatter.md), [procedural nature](../../guides/procedural-nature.md),
  [biomes](../../guides/biomes.md)
