# Scatter: vegetation, rocks and ground cover on bodies

**Status:** Implemented (first version; follow-ups in the backlog)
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
- Instances MUST stand on the voxel surface the terrain is meshed from.
- Drawing MUST NOT need an entity or a CPU-written record per instance per frame; LOD changes and distance windows MUST
  cross-fade with the terrain's dither.
- `collides` instances near a viewer MUST become entities with colliders where the frame simulates physics, and go
  back to data when the viewer leaves.
- A removal MUST be a canonical edit in a hashed journal that every tier and every later placement respects.
- Ground cover MUST cover the ground continuously near the camera, vary in color in patches, thin with distance and
  sit on the ground as drawn.
- Plants MUST sway in the scene's wind from their branch hierarchy, the same in the visibility pass, shadows and
  shading, with motion vectors.
- Mesh blending and contact shadows MUST be components usable on any entity or camera.
- Bodies drawn in palette colors SHOULD grow alien flora (`"colors": "palette"` sets), Earth-like ones Earth-like flora.
- The far tier SHOULD show forests and clearings from 2 km; from orbit the terrain's color carries them.

## API sketch

```cpp
engine.import<veach::NatureModule>();
engine.import<veach::ScatterModule>();
veach::services(world).get<veach::ScatterBodies>().add(frame, source);  // a ScatterSource (space::PlanetScatter)
frame.set(veach::Scatter{.near_m = 150, .mid_m = 1500, .far_m = 5000, .cover_m = 110});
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

## Out of scope

- Octahedral impostors (VCH-180), the disk cache of models and canopies (VCH-153), handmade models in scatter sets
  (VCH-159 follow-up), a GPU grass generator, player interaction with grass, seabed and cave sets, a forest tint on the
  terrain seen from orbit, and the performance pass (VCH-170).

## Open questions

None.

## Links

- ADRs: [0124](../../adr/0124-scatter-as-data-in-tiers.md), [0117](../../adr/0117-procedural-nature-parametric-skeletons.md),
  [0103](../../adr/0103-biomes-and-terrain-features.md), [0093](../../adr/0093-gpu-driven-core.md)
- Backlog: VCH-159, VCH-184, VCH-181, VCH-177, VCH-178, VCH-180, VCH-153
- Guides: [scatter](../../guides/scatter.md), [procedural nature](../../guides/procedural-nature.md),
  [biomes](../../guides/biomes.md)
