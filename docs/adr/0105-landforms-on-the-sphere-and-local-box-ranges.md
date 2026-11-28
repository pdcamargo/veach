# 0105: Landforms are heightfields on the body's sphere; boxes are proven from local ranges; caves come in systems

Date: 2026-11-28

## Status

Accepted. Amends [0103](0103-biomes-and-terrain-features.md) (feature kinds; decision 6, caves) and
[0086](0086-amendments-from-building-voxel.md) / [0053](0053-terrain-density-field.md) (how a box is proven empty or
solid). Builds on [0052](0052-procgen-runtime.md) and [0071](0071-field-graph-precision-rules.md) (field graphs),
[0055](0055-universe-identity-and-versioning.md) (versioned kinds), [0098](0098-terrain-materials.md) (surface
slots) and [0049](0049-scale-model.md) (relief exponent 0.5). VCH-160, VCH-161,
[spec](../specs/biomes/spec.md), [findings](../research/spikes/biomes/README.md#phase-2-landforms).

## Context

Phase 1's canyons were sets of thin parallel grooves (a window over a noise's zero line, terraced: each riser a
groove); the owner's references are the Grand Canyon: a deep gorge with an inner gorge, walls of alternating cliffs
and talus benches, buttes and temples, side canyons and amphitheaters, irregular rims, red and tan bands. Phase 2
also asked for mountain ranges, rifts, cliffs and caves you can walk into, and for the streaming cost of all of it.

Three engineering problems showed up while building them:

- **Features finer than their height fold over.** Field-graph noise reads the 3D position. A ridge noise of a few
  kilometers (planet_m) raising the ground by a kilometer is sampled at points tens of its wavelengths apart in
  planet_m along the vertical, so the ground at a direction changes with the radius it is evaluated at: in the planet
  lab a range came out as floating slabs.
- **The bounds proved nothing near features.** A box was its center's value plus the program's *global* variation
  and *global* rounding bound. Every masked feature counted everywhere at full strength (a desert canyon's layers
  10,000 km away), and steep chains (a zero line scaled by 37, a terrace, a layer's cliff) multiplied the noise's
  rounding bound up to 1,051 m on the slice planet. With caves on, nothing near the surface proved solid.
- **Caves everywhere in the band cost the whole band.** Phase 1's tunnels were a noise's zero lines anywhere in the
  500 m cave band, so every box in the band near a viewer was sampled; the grassland shipped them disabled.

## Decision

1. **Sphere positions.** A graph may declare inputs `sphere_planet` and `sphere_local`: p projected onto the body's
   sphere (its direction times the radius). A node reading one is the same at every altitude. Lattice evaluation
   projects each batch once (`FieldProgram::sphere_radius_m`); a position port's source word is 1 for a sphere
   position; the bounds treat it as 1.25-Lipschitz (valid where |p| >= 0.8 R, as `veach:axis@1` does). The toolbox's
   2D landforms (canyons@2, ranges, rifts, escarpments) read `ps`/`qs`; the planetary band (continents) keeps p, so
   legacy terrain is unchanged bit for bit.
2. **Landform nodes,** generic and versioned: `veach:strata@1` (rock layers of thickness T over a height: each
   layer's soft part rises at `bench` times the cut's slope, its hard part climbs the rest as a smoothstep cliff, a
   per-layer cliff share from a hash; the output is the offset, bounded by T), `veach:fold@1` (distance to the nearest
   multiple of a period), `veach:altitude@1` (|p| - R, clamped) and `veach:abs@1`.
3. **Layers are horizontal.** A canyon's (and an escarpment's) layers are taken over the absolute height of the cut
   surface, so the same beds run through every wall, butte and side canyon, and a surface rule can follow them.
4. **Boxes are proven from local ranges** (`procgen::lattice_range`): the program runs once at the box's center,
   keeping every op's value; each leaf (noise, spots, axis, altitude) becomes its value plus its variation within the
   radius, and interval arithmetic carries the ranges through the op list (windows and terraces map their range
   exactly, products scale by the other factor's range). A rounding bound is carried the same way, locally: a window
   off its ramps, a terrace on a tread, a clamp past a limit or a factor near 0 passes no input error on. Never wider
   than the global bound (each op is intersected with it). `ProgramDensity::classify` uses it in place of the center
   plus `lattice_variation` and the global margin.
5. **Caves come in systems** (`space:caves@2`): `veach:spots@1` in meters scatters systems; outside one the cave
   output is -60 m (inside a biome or not), so a box there proves closed and the band below the ground proves solid;
   inside, passages and chambers lie on rock-bed levels (the altitude folded, undulating), so they open wherever a
   valley, a slope or a canyon wall cuts a level. Phase 1's `space:caves@1` stays for saved universes pinned to it.
6. **A changed lowering is a new kind** (0055): `space:canyons@2` supersedes `@1` and `space:caves@2` `@1`; the
   built-in biomes that use them bump their versions. New kinds: `space:ranges@1`, `space:rifts@1`,
   `space:escarpments@1`.
7. **A surface slot may carry a tint** (`"tint": [r, g, b]`): painted on every body, scanned or palette, over the
   scan's light and shade. Red sandstone walls over tan benches on a scanned planet; the six-layer limit stays
   (VCH-146): the highlands share the cliffs' layer so the desert's sandstone fits.

## Consequences

- The slice planet's terrain and density hashes change once, on purpose (desert v2, grassland v2 with caves,
  temperate v2 with ranges and rifts, airless v2 with rilles); the slice's landing and dig hashes follow.
- A 16 m box 250 m down in grassland proves solid with every feature and caves on; its local rounding bound is 0.04 m
  against the global 1,051 m. Streaming numbers per scale are in the findings (VCH-161).
- Classification runs the program at each box's center one point at a time and two bound passes per box: more work
  per box than the old single variation pass, fewer boxes sampled.
- The planetary band is still 3D: at s = 0.01 its finest octaves change with the radius by more than the relief
  in places, so a column can hold a pocket of air deep down (pre-existing; VCH-163).
- Layer colors follow strata only as cliff-versus-bench (slope rules) and absolute altitude bands; a field per layer
  index needs more surface fields (VCH-146).

## Alternatives considered

- **Domain warp of 3D positions** for meandering channels and ranges: needs vector registers (VCH-121); zero lines
  of a noise meander well enough and keep the bounds simple.
- **Keeping the global bound and lowering the noise's rounding constant:** the amplification is through slopes
  (a zero line scaled by 37, a cliff's 1.5 / c), not the constant; only a local bound removes it.
- **Affine forms** (each value as a linear form over the box's offset): tighter for long chains of adds, but every op
  would carry a vector; intervals from the center's values got the slice planet's boxes provable.
- **Caves bounded by their own depth below the ground:** the depth below the ground has the ground's whole variation
  in it; scattering systems makes most of the band provably closed with no new op.
- **Terracing the cut's depth instead of its height** (phase 1): layers parallel to the plateau, mismatched across
  buttes and side canyons, and the treads collapse to grooves when the cut is shallow.
