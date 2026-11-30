# 0140: Grass is geometric blades on world tiles, built on the GPU from blade data in every pass

Date: 2026-11-30

## Status

Accepted. Supersedes [0124](0124-scatter-as-data-in-tiers.md) decision 5 for grass (cover cards remain for sparse
cover such as tufts and stalks) and [0133](0133-foliage-that-holds-still-and-reads-green.md) decision 2 where meadows
used it. Builds on [0093](0093-gpu-driven-core.md) (the GPU scene, the visibility buffer), 0124 (the cover lattice, the
ground map, batches), 0133 (transmission, the ground map's anchored grid), [0113](0113-features-are-reusable-components.md)
and [0043](0043-determinism-tiers-and-strict-floating-point.md). Backlog VCH-217; spec: [grass](../specs/grass/spec.md);
research: [grass](../research/grass/README.md); findings and images: [spike](../research/spikes/grass/README.md).

## Context

The owner's playtest (2026-11-30): "our grass sucks visually and it also sparkles way more than the trees ... too
separated, doesn't look natural like a unit ... basically rectangles of grass blades spread in a bunch". Meadows were
clumps of 16 cards, each drawing up to 18 blades by an alpha test, 1.6 clumps a square meter, thinned by dropping whole
clumps in three tiers: tufts with ground between them, and sub-pixel blades in an alpha test, which ADR 0133 could
band-limit but not make solid. The owner pointed at Ghost of Tsushima (blades from vertex ids over a jittered grid, a
Bézier per blade, rounded normals, view-space thickening, a base-to-tip gradient, specular blended toward the ground's
normal with distance, AO, scrolling-noise wind, LOD to quads; about 83k blades drawn in 2.5 ms on a PS4) and No Man's
Sky's continuous carpets. The research ([grass](../research/grass/README.md)) adds Serious Sam 4 (blades take the
splatted ground color: field and ground as one), Outerra (each LOD halves the blades and doubles their width) and
SimonDev (fade by shrinking, never alpha), and Forbidden West's move of foliage into a visibility buffer, which Veach's
renderer already is.

## Decision

1. **A blade tile is a mesh whose vertices are blade data.** `veach:blades@1` (engine/nature, canonical) generates a
   square tile (2 m) of blades on a jittered grid; each vertex carries its blade's root, facing, rank (an 8 x 8 ordered
   dither plus a hash), stiffness and tip shape, width, height, rest lean and hash, and where it is on the blade
   (across, along). Its LODs keep the ranks below 1, 1/2, 1/4 and 1/8 with 4, 3, 2 and 1 segments. The mesh carries
   `MeshData::grass_reach` (`instance_grass` on its records); its bounds stand `grass_reach` above the roots and culling
   grows its meshlet spheres by it.
2. **One function makes the blade in every pass.** `scene.slang`'s `fetch()` (and `vertex_position()` for the
   visibility pass and the shadow casters) calls `veach/grass.slang` for grass records, so the visibility buffer, the
   shadow maps, the shading's reconstruction and motion vectors (last frame's wind) agree. Blades are opaque,
   double-sided geometry: no alpha test. A per-frame `GrassFrame` (an upload buffer every grass record names through
   `InstanceRecord::grass`, which grew from 304 to 336 bytes) holds the camera, the wind, render space's origin, the
   ground map and its albedo, and the trample map.
3. **Tiles abut on the cover lattice; density varies per blade.** A cover set whose items are all blade tiles is laid
   by `place_cover` as one tile per slot, edges along the cell's lattice turned by quarter turns, every slot with any
   weight getting its tile; the weight (rules, biome, clusters, times the set's `density`) is the share of its blades
   that grow (`BatchInstance::weight`). No tile is ever dropped, so the carpet has no holes, and drifts of color and
   height are per blade (noise in the world), not per tile.
4. **Distance thins and widens blades; LOD swaps show nothing.** Half the blades remain at `Grass::thin_m` (18 m),
   fewer as the square of the distance past it (the blades a pixel holds stay about the same), down to 3 %; survivors
   widen up to five times so coverage holds; blades near their rank's cut shrink rather than pop; every blade shrinks to
   nothing toward the cover distance. The scatter hands a tile's LOD k over at `thin_m` x 2^(k/2) (render scale and
   `lod_scale` included, as every LOD), where the thinning has already removed the ranks it drops, with a 2 % band.
5. **The blade.** Its root on the ground map (bilinear, a little sunk) and the slope from two more texels; an up between
   the sky's and the slope's; a cubic Bézier to a tip pushed by its lean, the wind and the trample map (the chord
   shortening as it bends); a taper (pointed, or rounded by `tip`); edges pushed toward the screen's sideways where it
   is seen edge-on; normals rolled across it, settling toward the ground's normal with distance and fully into it where
   it fades into the ground. Seen from behind, only the part of its normal across the blade turns (a far blade's stays
   up).
6. **Field and ground as one.** When grass is drawn, a pass after the ground map's draws the same ground from above
   into an albedo map (the terrain material evaluated per texel, 1 m texels over the ground map's 256 m). Roots take
   `ground` of it; with distance blades converge to it, brightness from a fifth of the range, hue over its last two
   fifths, roughness and normals with them, transmission fading out: past the grass's range the terrain carries the
   field.
7. **Wind and interaction.** The scene's wind (the weather's) drives a gust field rolling downwind (two value noises in
   the wind's frame whose lattices divide 600 s of fronts at 7 m/s, so the phase's wrap never jumps), a flutter per
   blade and the blade's stiffness. `GrassInteractor` bodies stamp a trample map (256 x 256 over 64 m around the camera,
   texels on a world grid, the last frame's moved by whole texels and recovering with a 4 s time constant) that pushes
   blades away from them; a `downwash` body blows a wide ring while it fires low.
8. **Shadows near the camera only.** Blades leave the shadow casters between 21 and 30 m (their shadows there are a
   texel's speck, darker than the terrain the field fades into); nearer they cast into the nearest cascades.
9. **Components.** `Grass` (on a body's frame: `thin_m`, `density`, `wind`, `enabled`) and `GrassInteractor`
   (`radius_m`, `strength`, `reach_m`, `downwash`), reflected and Scriptable, registered by `GrassModule`, which the
   engine imports with the renderer. The slice gives the pilot an interactor and switches the craft's between a
   footprint and its downwash with the engine.

## Consequences

- The meadow is a continuous carpet of curved blades moving in gust fronts, flattening around the pilot, merging into
  the terrain with distance and altitude (findings).
- Grass draws through the same culling, visibility, shadow and shading passes as everything else; a grass vertex costs
  a ground-map, an albedo and a trample sample and two noises, in every pass that reads it, and its reconstruction per
  shaded pixel builds its blade once for its three corners. The ground's albedo evaluates the terrain material over
  256 x 256 texels a frame. GPU costs per pass are in the findings; the performance pass (VCH-170) owns them, with VCH-217.
- Every record is 32 bytes larger (`InstanceRecord::grass` and its tile values), uploads and the batch expansion
  included.
- On a palette body whose carpet's hue differs from its ground's (violet blades on orange ground), the field turns the
  ground's hue over the last part of its range: the terrain does not carry a cover's own hue yet (VCH-216).
- Photo mode draws no batches (as before), and an entity drawing a blade tile on its own is drawn by the real-time
  renderer only (its BLAS holds roots). A dug hole keeps blades on its floor (VCH-217).

## Alternatives considered

- **A compute pass writing per-blade instances each frame (GoT)**: culls per blade and can compact, but it needs its
  own visibility-buffer encoding the shading, mesh blending, TAA ids and shadows would all have to learn; per-tile
  meshlet culling and per-blade thinning in the vertex function get most of it through the existing path. Kept as a
  follow-up if the blades' vertex work dominates (VCH-217).
- **Better cards** (more blades, alpha-to-coverage, hashed alpha): still textures on quads, still the tufted look the
  owner rejected, and alpha tests in a visibility buffer cost overdraw.
- **Rest geometry in the vertices and blade data beside it** (as tree wind data is): bounds for free, but a second
  per-vertex buffer for data the vertex already has room for; the blade is rebuilt from its data every frame anyway.
- **Per-tile ground fit** (a plane through the tile's corners): cheaper, but a 2 m tile on a bumpy slope floats or sinks
  its blades by centimeters; each root samples the ground map instead.
- **Dropping tiles for density** (as clumps were): holes the size of a tile.
