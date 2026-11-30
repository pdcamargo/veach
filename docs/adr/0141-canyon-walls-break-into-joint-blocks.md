# 0141: Canyon walls break into joint blocks in the canonical field; talus blocks are scattered

Date: 2026-11-30

## Status

Accepted. Continues [0122](0122-rock-beds-broken-rock-and-inland-canyon-country.md) (whose "rock detail as geometry"
alternative it takes up for the walls only) and [0114](0114-canyon-systems-mountain-chains-and-chunk-programs.md).
Backlog VCH-185; findings: [spikes/canyon-rock](../research/spikes/canyon-rock/README.md). Spec:
[procgen](../specs/procgen/spec.md) (`procgen.AC17`).

## Context

The owner's playtest and the dev lead's review: the canyons have good colored beds but read as smooth, plastic walls
next to the references ([references/canyons](../research/references/canyons/)): vertical faces with ledges,
fractured blocks, talus at the foot, blocky jointing. ADR 0122 broke the rock up in the shading only (joints, facets,
varnish); the geometry stayed a smooth profile: `space:canyons@3` cuts a smooth potential across each canyon, the beds
(veach:strata@1) turn it into long, perfectly even bands of cliff and bench, and the eroded region samples a map whose
nodes are 22 m apart. Shading cannot move a silhouette, a ledge's shadow or a wall's rim.

The density is a heightfield along the radius (`|p| - R - h(sphere point)`), and the graph has no gradient: a detail
added to the height also bumps the flat plateau and floors (a first try, a per-block offset of the beds' height,
dimpled every plateau). What a wall needs is a shift along the ground, which leaves flat ground flat.

## Decision

1. **`veach:blocks@1`, a joint-block field.** A value in [-1, 1] per Voronoi cell of a jittered cubic lattice (on the
   sphere: columns through every bed), crossing to its neighbors' over `joint` of a cell at the walls between them:
   the values weighted by `1 - smoothstep(0, joint, d_k - d_1)`, so it is flat inside a block and continuous
   everywhere (8 / joint per cell bounds its slope for the interval bounds). Canonical: double `+ - * / sqrt floor` and
   integer hashing, the same cell points as `veach:cells@1`. Hash committed.
2. **`space:canyons@4`: walls shifted block by block.** canyons@3 plus `blocks` (a block's width, 16 m) and
   `block_shift` (5 m; the desert uses 28 m blocks shifted 12 m): every distance across a canyon (the main canyon's,
   the side canyons' and the forks') moves by the block's value times the shift. The whole wall profile (its cut, beds
   and cliffs) stands out or back block by block, a shift along the ground: plateaus and floors stay as they were, and a
   wall becomes columns and fractured blocks with ledges that step across the joints. canyons@3 is unchanged; a valley
   has no blocks unless its params give a shift.
3. **Eroded regions erode jointed walls.** A region's input inherits its feature's params (ADR 0118), so the canyon
   region's valley carries the desert's blocks and the erosion keeps them: its eroded walls come out as spurs, ledges
   and blocks. Over that, a region's `detail.cliffs` adds a `slope` channel to its map (the
   eroded ground's rise over run; a region without it keeps its four channels bit for bit, and only the presence of
   `cliffs` is in the cache key), and over ground steeper than `slope` it jitters the beds' height by joint blocks and
   adds thin beds (`beds_m`) that break the walls into ledges.
4. **Talus as scattered blocks.** The desert's `talus` set lays 1 to 7 m strata and chipped blocks (colliding, with
   ADR 0140's footing) on slopes of 25 to 45°: the debris aprons under the walls and the benches between them.
5. **Versions.** desert 6 (canyons@4, talus), temperate 7 (the region's input is canyons@4 as a valley, and its
   cliffs); the slice planet's committed terrain, density and replay hashes changed on purpose.

## Consequences

- At walking and flying distance the desert's canyon walls read as jointed rock: columns, fractured blocks, ledges
  stepping across the joints, deep shadows in the joints (findings). From far away the bands are as before.
- The blocks are geometry: colliders, scatter placement and the terrain's LODs see them. A chunk evaluates one more
  27-cell search per sample wherever the desert's canyons are evaluated (VCH-170, the performance pass, owns it).
- The canyon region is eroded again (its input changed): its trunk and side canyons moved a little; its center did
  not. The slice's canyon bookmark now picks another rim (39.8° N, 173.2° E).
- Still open in VCH-185: overhangs (the field is a heightfield), amphitheater heads, varied joint sizes.

## Alternatives considered

- **A per-block offset of the beds' height:** shifts ledges up and down, but bumps flat ground as much as walls.
- **Tessellated displacement on the drawn mesh (visual only):** changes the silhouette without the colliders and
  scatter, so trees and the pilot would stand in or above rock that is not drawn; and the visibility buffer has no
  tessellation stage.
- **A 3D density detail (true overhangs):** the field stops being a heightfield; Newton steps, classification bounds
  and the scatter's ground all assume one surface along the radius. Kept for later with the cave system.
- **Rock outcrop meshes over the walls:** scale and joints from scattered meshes do not follow the beds; used for the
  talus only.
