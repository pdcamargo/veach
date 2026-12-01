# Grass: geometric blades on world tiles

**Status:** Implemented (first version; follow-ups VCH-216, VCH-217)
**Area:** nature, render, runtime, space
**Owner:** dev lead

## Summary

Meadows and alien carpets as fields of real blades: each a curved, tapered strip the GPU bends in the wind, sets on the
ground as drawn, flattens under bodies and thins with distance until the field is the terrain's own color. They replace
the cover cards of [ADR 0124](../../adr/0124-scatter-as-data-in-tiers.md) in biomes' grass sets. Decision:
[ADR 0140](../../adr/0140-grass-is-geometric-blades-on-world-tiles.md); research:
[grass](../../research/grass/README.md); findings: [spike](../../research/spikes/grass/README.md); guide:
[grass](../../guides/grass.md).

## Motivation

The owner's playtest (2026-11-30): "our grass sucks visually and it also sparkles way more than the trees ... too
separated, doesn't look natural like a unit ... basically rectangles of grass blades spread in a bunch", pointing at
Ghost of Tsushima's procedural grass and No Man's Sky's carpets. Cards of alpha-tested blades read as tufts with ground
between them and alias where their blades are thinner than a pixel. VCH-215.

## Requirements

- A cover set whose items are `veach:blades@1` tiles MUST be laid as abutting square tiles on the cover lattice (one per
  slot, edges along the lattice, quarter turns), every slot with weight getting its tile; density MUST vary per blade
  (the tile's weight is the share of its blades that grow), never by dropping tiles.
- Blades MUST be geometry (no alpha test), double-sided, through the visibility buffer, the shadow casters and the
  shading's reconstruction alike (one function makes a blade from its data in every pass), with motion vectors.
- Each blade MUST be a cubic Bézier from its root to a tip pushed by its rest lean, the wind and the trample map,
  tapered (pointed, or rounded for wide fronds), with normals rolled across it and turned toward the ground's normal
  with distance, and thickened in view space where it is seen edge-on.
- Roots MUST sit on the ground as drawn (the ground map), on slopes too, a little sunk; blades MUST lean partly with
  the slope and stay mostly upright.
- Distance MUST thin blades by rank, as the square of the distance past `Grass::thin_m` (render scale and
  `Scatter::lod_scale` moving it as every LOD), widening survivors, and shrink every blade to nothing before the cover
  distance; the tile's LOD meshes MUST drop only blades the thinning has removed, so LOD swaps show nothing.
- The field MUST read as one surface with its ground: roots take the ground's albedo (the ground map's color), and with
  distance blades converge to it, brightness first and hue over the last stretch, with normals and roughness converging
  to the ground's, so where grass ends nothing changes on Earth-like bodies.
- The wind MUST come from the scene's wind (the weather's on planets), with gust fronts rolling downwind across the
  field and a flutter per blade, scaled by stiffness and `Grass::wind`.
- `GrassInteractor` bodies MUST flatten blades around them into a trample map that follows the camera on a world grid
  and recovers over a few seconds; a craft's downwash flattens a wide ring while it fires low.
- Blades MUST cast shadows near the camera only (they fade out of the casters by 30 m).
- A tile's patch fields (`bare`, `wild`, `flowers`) MUST shape the field by world-anchored noise per blade: bare
  openings, short and wild patches, lush and dry tones, flowering patches whose flowers face the camera; edge-on
  thickening MUST follow the blade's width along the view in 3D and a pushed blade's width MUST stay across its bend,
  so no camera angle turns, twists or hides blades (VCH-225).
- Placement stays deterministic (visual tier, ADR 0043); the blades are GPU output nothing in gameplay reads.

## API sketch

```json
{"id": "meadow", "cover": true, "spacing_m": 2, "density": 1, "patch_m": 16, "rules": [...],
 "items": [{"preset": "veach:meadow_blades", "params": {"height_m": 0.6}, "size_m": [2, 2], "variants": 3, "wind": 2.5}]}
```

```cpp
frame.set(veach::Grass{.thin_m = 18.0f, .density = 1.0f, .wind = 1.0f});   // on a body's frame entity
pilot.set(veach::GrassInteractor{.radius_m = 0.55f, .strength = 0.95f, .reach_m = 1.4f});
craft.set(veach::GrassInteractor{.radius_m = 9.0f, .strength = 0.95f, .reach_m = 14.0f, .downwash = true});
```

```luau
local rover = veach.spawn("rover")  -- with its Transform and mesh; it flattens the grass it drives over
rover:set(c.GrassInteractor, { radius_m = 1.5, strength = 1, reach_m = 1.5 })
```

`veach:blades@1` parameters: `tile_m`, `density` (blades per m²), `height_m`, `height_v`, `width_m`, `width_v`, `lean`,
`lean_v`, `tip`, `stiffness`, `segments`, `color`, `color_tip`, `color_dry`, `dry`, `color_v`, `root_dark`, `ground`,
`normals`, `roughness`, `translucency`, `glow`.

## Acceptance criteria

- **grass.AC1** — A `veach:blades@1` tile is a jittered grid of blades as data; its four LODs keep the ranks below 1, 1/2,
  1/4 and 1/8 evenly, with 7 triangles a blade at the finest; presets' hashes are committed (`nature.AC1`).
- **grass.AC2** — Grass tiles abut along the cover lattice: every slot with weight gets one, upright on the radial up,
  neighbors a tile apart with parallel or perpendicular edges, weights in (0, 1]; the placement's hash is committed.
- **grass.AC3** — Blades are geometry: a tile seen from the side covers thousands of pixels above the camera's
  horizon, and its coverage holds within 3 % as the camera moves by eighths of a pixel (no sparkle).
- **grass.AC4** — A body lays the blades around it down: from the side, the tile covers less and lower.
- **grass.AC5** — `Grass` and `GrassInteractor` are components the engine registers (reflected and Scriptable: in the generated Luau types).
- **grass.AC6** — A tile's patch fields ride to the renderer packed with the mesh (`InstanceRecord::grass_patches`),
  the flowers' color in its material, and its culling reach grows with its wild grass.

## Out of scope

- The terrain carrying a cover's own hue where it differs from the terrain's (a palette body's violet carpet on orange
  ground fades to orange at the end of its range): VCH-216.
- A compute pass culling and compacting blades per frame (GoT's), blade clumping, and per-pass cost tuning: VCH-217.
- Grass reacting to terrain edits (a dug hole keeps its blades on its floor), photo mode drawing blades (its ray
  tracing sees roots): VCH-217.

## Open questions

None.

## Links

- ADRs: [0140](../../adr/0140-grass-is-geometric-blades-on-world-tiles.md), [0124](../../adr/0124-scatter-as-data-in-tiers.md),
  [0133](../../adr/0133-foliage-that-holds-still-and-reads-green.md), [0093](../../adr/0093-gpu-driven-core.md)
- Backlog: VCH-215, VCH-216, VCH-217
- Guides: [grass](../../guides/grass.md), [scatter](../../guides/scatter.md)
