# 0152: Caves follow the ground and come up to the air; sealed cavities are neither built nor drawn

Date: 2026-12-01

## Status

Accepted. Supersedes [0108](0108-landforms-on-the-sphere-and-local-box-ranges.md) decision 5 (caves on rock-bed
levels) for new bodies; `space:caves@2` stays for saved universes pinned to it. Backlog VCH-235, VCH-240; the owner's
[2026-12-01 feedback](../playtest/2026-12-01-feedback.md). Guides: [biomes](../guides/biomes.md),
[voxel terrain](../guides/voxel-terrain.md).

## Context

The owner's playtest (the meadow at 17:00, s = 0.1): with the camera clipped into a wall, "a lot of terrain surfaces
inside solid ground", walls "very thin and not closing off like a cave would", a small cave cut off with grass
floating where it was cut, a perfect rectangle cut into rock, a hole that does not read as a cave, and "are we paying
for those meshes inside the world geometry?"

Measured (`veach-bench-planet enclosed`: the drawn set around a viewer standing at a place, its triangles split into
connected surfaces welded by lattice position; a closed surface whose normals face in is a sealed cavity):

| | Default start (40° N, 60° W) | Meadow (0.9° S, 121.2° W) |
|---|---|---|
| Triangles drawn | 4,940,068 | 4,031,636 |
| In sealed cavities | 1,183,044 (23.9 %), 8,257 surfaces | 721,540 (17.9 %), 10,291 surfaces |
| Within 500 m | 423,464 of 1,389,782 | 43,240 of 868,070 |
| Chunks with cavity triangles | 573 (199 nothing else) | 443 (87 nothing else) |
| The same with every cave off | 3,615,884, none sealed | |

Every sealed surface came from `space:caves@2`, and the open caves were 135,000 triangles of the 1.3 million the caves
added. Its causes:

- **Levels every 45 m through the 500 m band.** A passage exists wherever a noise's zero line crosses a level, at
  every level, so under the ground eleven stacked mazes run sealed; only where a slope cuts a level does one open.
- **Boxes.** A passage is a slab (its level's thickness) cut by a band (its course's width), a chamber a taller slab
  in a noise's blob: flat roofs and floors, vertical walls. Where a cliff cuts one, the mouth is a perfect rectangle.
- **Shells.** Where a gentle slope grazes a level, the roof between passage and sky thins to nothing over meters: the
  thin walls, and grass standing on a roof that ends in the air.
- **Coarse levels alias passages a few meters wide** into chains of sealed bubbles at 4 to 16 m cells.
- **The grass reads a filtered ground map**: at a roof's edge the height between the roof and the floor below is in
  the air.

A field evaluated point by point cannot know whether a cave connects to the air (the graph has no gradient and no
neighborhood), so "no sealed caves" has to come from how the caves are shaped, with what is left culled where it can
be seen whole.

## Decision

1. **`space:caves@3`: caves follow the ground.** Systems as @2 (`veach:spots@1`, now on the sphere); inside one,
   passages run along a noise's zero lines at a **depth below the generated surface**, not on altitude levels: a second
   noise (`dive`, 400 m) sets the passage's center from `mouth` (2 m) above the ground at its zero lines to `depth`
   (30 m) below it, so along every passage the depth comes back up to the air every few hundred meters (a mouth), and
   toward the system's rim every passage climbs out of the rock (half a meter a meter). The cave node reads the depth
   below the final height (`height - |q| + R`, the carve's -d), so it is built after the whole height
   (`Lowered::cave_at_depth`), in the same graph. Defaults: `width` 6 m, `height` 5 m, `wavelength` 160 m, `depth`
   30 m, `dive` 400 m, `roof` 3 m, `chambers` 0.3, `chamber_height` 14 m, `roughness` 0.6 m, `mouth` 2 m.
2. **Rounded, with a floor.** A passage is an ellipse (`(1 - (b / w)^2 - (a / h)^2) w / 2`, about meters at its wall),
   its floor flat at 0.6 of its half height; a chamber, on a passage where a noise is high, a dome whose half height
   grows as the square root of the way in (to half `chamber_height`), its floor lower; 3D roughness on the walls.
   No box anywhere.
3. **No shells.** A roof thinner than `roof` opens: the cave value gains `max(0, roof - depth)`, so rock thinner than
   3 m between a passage and the sky is air (a skylight, a mouth's lip) instead of a sheet.
4. **The band proves solid below the caves.** The depth is clamped before it is squared, so below `depth` and a
   passage's height a box's cave range is closed. Two engine fixes go with it: a cave's rounding bound no longer
   widens d's margin in `classify` (it already widens the cave's own range) nor the body's `max_extent` (a cave only
   raises d): a cave reading the height carries the height's whole-body bound, which kept big boxes high over the ground
   from proving empty.
5. **Sealed cavities a chunk holds are not drawn** (VCH-240). `voxel::sealed_cavity_triangles` finds a chunk's
   surfaces closed within it whose normals face in; the terrain's render payload leaves them out (so neither the
   visibility buffer nor the shadow cascades see them); colliders, mesh hashes and edits keep them, and a dig that opens
   one remeshes its chunk. They are what coarse levels make of passages: bubbles.
6. **Nothing grows at an opening.** The query gains `cave_open` (the @3 caves at a point); the scatter places nothing
   where it is above -1.5 m (in a mouth, a skylight, within 1.5 m of the lip). The grass shader drops blades where the
   ground map's height steps by more than a meter within 0.6 m (a lip, an overhang's edge): its filtered height there
   is in the air.
7. **The ground under a roof is the top one.** `space::surface_radius` (the slice's height over the ground, its
   flight assist's ground, the planet lab's) bisected to any crossing, so over a cave it found the floor: the owner's
   HUD read "169 m above ground" on a hill. Rock within 48 m above the crossing it finds is a roof: it bisects again
   above it.
8. **Versions.** grassland 6 and desert 8 use `space:caves@3`; their terrain, scatter and the slice's committed hashes
   changed on purpose.

## Consequences

- The default start draws 3,715,170 triangles (was 4,940,068), 11,422 of them in sealed cavities (0.3 %; was 1.18
  million); the meadow 3,260,000 (was 4,031,636), 2,828 sealed (was 721,540). Chunks sampled stay as many as with @2
  (4,575 at the default start, 4,739 before).
- The GPU over the default start (the planet lab, 60 m up, looking over the hills; a loaded machine, so approximate):
  the frame about 26 ms before, 22 ms after; the ground albedo pass (the terrain drawn from above for the ground map)
  2.9 to 0.5-1.0 ms, the visibility pass 2.2 to 1.4-1.7 ms, the ground map 0.45-0.8 to 0.2-0.3 ms.
- Caves are fewer and shallower: entrance pits that lead into arched tunnels, passages 30 m under the ground at most,
  domed chambers along them; no maze under every hill.
- What is left sealed spans chunks at coarse levels (bubbles from aliasing a few hundred meters away); culling those
  needs the drawn set's connectivity, not a chunk's. Not done: they are 0.3 % of the triangles.
- A sealed pocket can still exist where a passage loops without crossing a mouth; the cull catches it when a chunk
  holds it whole.

## Alternatives considered

- **Thinner levels or a shallower band for @2:** fewer sealed mazes, but levels under flat ground are sealed wherever
  the ground does not cut them, and the boxes stay.
- **Culling every sealed surface over the drawn set** (union of the chunks' surfaces across their faces at each
  swap): exact, but millions of triangles a swap on the main thread or a second pass of every chunk's surfaces; the
  field change removed 99 % of it first.
- **Turning caves off at coarse levels:** a sample must be a function of its lattice point alone, or the seams crack.
