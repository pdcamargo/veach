# 0122: Terrain shows its rock beds and broken rock; canyon country is inland, its side canyons carved by multiple-flow erosion

Date: 2026-11-29

## Status

Accepted (VCH-185, VCH-146 in part). Builds on [0098](0098-terrain-materials.md) (terrain materials),
[0104](0104-far-terrain-weights-and-lod-cross-fades.md) (rules per pixel far away), [0118](0118-terrain-from-generated-erosion-maps.md)
(erosion regions, the strata the erosion runs over), [0115](0115-moons-by-formation-and-seas-by-cover.md) (seas by
cover), [0055](0055-universe-identity-and-versioning.md) (versions) and [0043](0043-determinism-tiers-and-strict-floating-point.md).
Findings: [spikes/terrain-look](../research/spikes/terrain-look/README.md).

## Context

The erosion spike (ADR 0118) gave the canyon its shape but not its look, against the owner's references
([references/canyons](../research/references/canyons/)):

- **One color per wall.** The beds the erosion ran over were geometry only: a canyon wall was one tinted sandstone
  slot, so the red, white and grey bands that make a canyon read from far away were missing, and the talus at the foot of
  a wall looked like the plateau.
- **Plastic cliffs up close.** Between 1 and 20 m a cliff was a smooth surface with a 2 m scan tiled over it.
- **Drowned canyons.** The region was placed on dry ground but its trunk opened to the sea, which filled it.
- **A comb of rills.** On a plateau without inherited drainage the steepest-descent (D8) router cut parallel rills along
  the grid's directions instead of a few deep side canyons.

## Decision

1. **Colored beds over altitude, per pixel.** `TerrainSurfaceDesc::strata` is a column of beds (base altitude, bed
   height, each bed's soft and hard color and where its hard part starts); `TerrainSlot::strata` (0 to 1) says how
   much a slot paints its rock with them. The beds travel as three extra rows of the layer table (colors, hard share,
   running color sums), so they need no vertex data and no slots: the six-slot limit (VCH-146) stays and the bands
   cost nothing in the vertex format. Per pixel the material finds the bed from the altitude (the chunk origin's
   altitude plus the pixel's offset along up, so it is exact within a chunk), averages the beds the pixel spans
   (two running-sum reads: thin bands blend far away instead of shimmering) and, on ground gentler than bare rock, shows
   the mean of the beds above it: debris is the color of what fell on it. Display data, not canonical.
2. **The toolbox colors a region's beds.** An erosion region's `strata.colors` lists formations from the plateau down,
   each a color and a run of beds; the list repeats below. The plateau is the region's 90th-percentile height (read from
   the terrain), so the first formation caps the mesas; each bed's hard share is veach:strata@1's, so color bands land on
   the cliffs and benches the geometry has. Colors are not part of the erosion's cache key.
3. **Broken rock up close.** `TerrainSlot::rock` (0 to 1) adds, on steep faces and within a few block widths of a
   pixel, vertical joints crossed by the bedding's courses (each block turned its own way, cracks that gape here and
   there), fracture facets inside blocks, laminae that step, and desert-varnish streaks: normals and shade only, faded
   by the pixel's footprint. The scans stay the texture under it.
4. **Canyon country inland.** A region may ask for `inland` (no open sea, by the ocean mask, on rings out to that many
   reliefs from its center: a dry basin below sea level is land, ADR
   [0106](0106-water-and-weather-owner-decisions.md)), `max_latitude`, and `seek: "area"` (the most of the feature over
   the region's square, not its deepest point). Places are tried best first until one passes. The temperate canyon is 8 reliefs inland, under 45°, by area: its rivers leave through the region's border.
5. **Side canyons from the solver.** `veach::procgen::erode` gains multiple-flow drainage (Quinn: water to every lower
   neighbor by slope times contour length, from the highest node down, ordered by an LSD radix sort of the heights'
   bits; rivers still cut toward their steepest neighbor) and hillslope creep (diffusion across gentle slopes,
   cliffs untouched, mass conserved pairwise). Creep fills rills faster than water cuts them, so only channels that
   gather enough water grow: their spacing comes from the two rates, not the grid. Both off by default (the D8 hash of
   ADR 0118 holds); the temperate canyon uses them (`"routing": "mfd"`, `"diffusion": 0.15`), starts from its trunk
   alone (no noise tributaries) and a deeper valley. Canonical: double + - * / sqrt, a total order (height bits,
   index), the creep gathered per node from the previous state.
6. **Versions.** The erosion generator is `space:erosion@2`; temperate v6, desert v4, grassland v3, highlands v4.

## Consequences

- From orbit to the foot of a wall the canyon shows cream caprock over red and grey formations; talus takes the beds'
  colors; cliffs break into blocks and ledges at walking distance. Screenshots: the findings.
- The slice planet's canyon region moved inland (39.2° N, 174.1° E at s = 0.1; 15.6° N, 84.1° E at s = 1); its terrain
  hash, the erosion test hashes and the slice's hashes changed on purpose.
- Multiple-flow drainage is the costliest phase: about 7 to 10 s of a region's 15 to 25 s at 1024² (approximate, under
  load), once per seed and version; the performance pass (VCH-170) owns it.
- Bands are per pixel and horizontal: tilted or folded beds, and beds that differ between regions, need more than one
  column per body (VCH-185).
- There is still no river on a canyon floor: water other than the sea is VCH-155's.

## Alternatives considered

- **More slots per body for bed colors** (VCH-146's second weight stream): each bed would be a layer with weights per
  vertex, blocky from orbit, and a bed column needs dozens; color by altitude needs none.
- **Bed colors baked into a texture over the region:** resolution tied to texels, a texture per region to stream, and
  the beds are a function of altitude anyway.
- **Rock detail as geometry** (density noise on cliffs): canonical cost on every chunk and collision changes for a look
  the normals give.
- **D-infinity routing:** spreads to two neighbors, still needs the height order; multiple-flow spreads more on plateaus,
  which is what breaks the comb. **Base-level fall at the border** (uplift relative to the outlets): drains every side to
  the border and leaves a step where the region meets the outside.
- **Placing by distance to the sea from the coarse grid alone:** cheap but counts dry basins below sea level as sea.
