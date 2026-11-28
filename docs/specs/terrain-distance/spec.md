# Terrain from orbit to the ground: smooth biome borders at any distance, LOD changes without pops

**Status:** Implemented
**Area:** render, runtime, space
**Owner:** dev lead

## Summary

A planet must look right from orbit and keep looking right all the way down while the ship flies in. Two render-side
changes do it: far terrain evaluates its layer weights per pixel from the surface's rules (the climate fields from a
map baked once per body), so biome borders follow the ground's contours instead of coarse chunks' triangles; and a
change of terrain LOD cross-fades with a dither between the two complete chunk sets, which temporal AA turns into a
blend, instead of swapping in one frame. Visual tier only (ADR 0043): the canonical samples, meshes, weights and
colliders are untouched.

## Motivation

The owner's request (VCH-158): seen from orbit the slice's planet had blocky biome borders, because the six layer
weights live on chunk vertices ([ADR 0098](../../adr/0098-terrain-materials.md)) and the coarsest chunks' triangles
span kilometers; and descending, terrain popped when the streamed selection swapped whole
([ADR 0086](../../adr/0086-amendments-from-building-voxel.md) rule 2): shape, normals and colors of a region changed
from one frame to the next.

## Requirements

- Beyond a pixel footprint the surface names (`far_from_m` to `far_to_m`, meters per pixel), the terrain material MUST
  take its slot weights from the slots' rules evaluated per pixel (altitude and slope from the pixel's interpolated
  position and normal, the fields from the field map, depth 0), cross-fading with the vertices' weights; nearer, the
  vertices' weights (canonical, with depth) stay.
- A finite rule window narrower than the altitude's change across the pixel MUST be widened to it: a border is never
  thinner than a pixel.
- A radial body with fields MUST get a field map: an octahedral RGBA8 texture over its directions holding both fields
  at the datum and at `field_map_height_m` above it (each field's range in the layer table), baked once on the job
  system without stalling a frame; the material reads it once it is attached and uses the vertices' weights before.
  A flat body with fields keeps the vertices' weights at every distance; a body without fields needs no map.
- The material MUST reconstruct the body-frame position from `MeshDraw::material_wraps` (whole periods) and
  `material_origin`.
- A change of a body's drawn chunk set MUST cross-fade over `TerrainLook::lod_fade_s` (0.35 s by default): the chunks
  new to the set dither in while the ones it drops dither out with the complementary pattern, so each pixel shows
  exactly one of two complete, crack-free sets (never a hole); chunks in both sets are drawn whole.
- A chunk remeshed in place by an edit (the same slot) MUST be swapped at once, without a fade.
- Changes arriving during a fade MUST wait for it (it then runs three times faster) and be adopted together after it.
- Evicted chunks' meshes MUST stay in the MeshStore while a fade still draws them.
- Shadows MUST draw exactly one of the two sets (the appearing one from halfway); photo mode MUST skip disappearing
  chunks.
- `lod_fade_s = 0` MUST restore the swap of ADR 0086.

## API sketch

```cpp
veach::TerrainSurfaceDesc desc{...};
desc.far_from_m = 0.04f;              // footprint where per-pixel weights start
desc.far_to_m = 0.25f;                // ... and take over
desc.field_map_size = 1024;           // octahedral texels a side; 0: none
desc.field_map_height_m = relief;     // the upper shell (fields linear in altitude between)

terrain.add(frame, body, {.materials = {...}, .surface = surface, .lod_fade_s = 0.35});

veach::render::MeshDraw draw{..., .material_wraps = {wx, wy, wz}, .dissolve = 0.4f};  // appearing at 40 %
```

## Acceptance criteria

- **terrain_distance.AC1** — The field map round-trips directions (octahedral), its texels are the fields at their
  direction at both shells, attaching it points the material's base-color slot at it with each field's range in the
  table, and the table carries each slot's far rules (depth folded into the strength, dig-only rules left out); a flat
  body with fields has no map.
- **terrain_distance.AC2** — `TerrainLodFade`: the first set is adopted at once; a change fades (kept, appearing and
  disappearing chunks); later changes wait and the fade speeds up; an edit's remesh swaps at once; disappearing chunks
  stay shown until the fade ends; no fade time swaps at once.
- **terrain_distance.AC3** — From orbit, at s = 1 and s = 0.01, biome borders are smooth (before and after screenshots
  in the [findings](../../research/spikes/terrain-distance/README.md)); the golden `terrain_materials` is regenerated.
- **terrain_distance.AC4** — Holding the camera still at 100 km (30 km at s = 0.01), 10 km, 1 km and 100 m while terrain
  streams around the descending craft, the largest per-frame jump at a LOD change (99.9th-percentile FLIP, net of the
  temporal AA jitter) drops against the swap at every hold where the LOD changes in view, with no hole and no GPU error
  ([findings](../../research/spikes/terrain-distance/README.md): 2 to 8 times).

## Out of scope

- Geomorphing vertices toward the coarser level (the dither cross-fade covers shape, normals and colors at once without
  matching transition cells; VCH-158's follow-ups).
- A per-subtree swap policy instead of whole selections (ADR 0086 rule 2 stands).
- More than four far rules per slot, per-pixel depth (digs are near), and field maps for flat bodies.

## Open questions

None.

## Links

- ADRs: [0103](../../adr/0103-far-terrain-weights-and-lod-cross-fades.md), [0098](../../adr/0098-terrain-materials.md),
  [0086](../../adr/0086-amendments-from-building-voxel.md), [0097](../../adr/0097-temporal-aa-as-built.md)
- Backlog: VCH-158
- Guides: [terrain materials](../../guides/terrain-materials.md), [voxel terrain](../../guides/voxel-terrain.md)
