# 0141: Scatter items stand on the distance field, sink by their slope and follow the drawn ground; rocks collide as their mesh

Date: 2026-11-30

## Status

Accepted. Amends [0124](0124-scatter-as-data-in-tiers.md) decision 1 (the ground under an instance) and
[0128](0128-scatter-colliders-follow-the-simulated-bodies.md) decision 2 (a rock's shape). Spec:
[scatter](../specs/scatter/spec.md) (`scatter.AC11`, `scatter.AC12`), [first slice](../specs/first-slice/spec.md)
(`slice.AC15`); guide: [scatter](../guides/scatter.md).

## Context

The owner's playtest (2026-11-30): "on steep parts of the hills, sometimes rocks, trees and grass look to be flying",
and "I don't think rocks have collision". Measured on the slice planet (seed 42, s = 0.1, the default start's 900 m,
25,777 trees and rocks; a probe compared each instance's ground with the voxel field):

- **The ground was not the surface.** Placement refined the biome height with two Newton steps `r -= d` on the voxel
  distance. The field is not a unit distance along the radius (3D detail makes it grow about 1.4 per meter in places),
  so the steps overshoot and stop short: 3,226 instances stood more than 0.25 m off the surface, 904 more than 1 m,
  100 more than 3 m, and a few hundred sat inside the rock. The same at s = 1 and in the meadow.
- **Caves under the ground.** The grassland's `space:caves@2` opens where slopes cut its levels; 1,643 instances had
  air within 3 m under them: boulders stuck on a cave mouth's wall, trees on the lip of an overhang.
- **One base point on a slope.** A trunk's downhill side stands off a 30° slope by its radius times tan 30°; rocks
  half-aligned to the slope show their underside.
- **The drawn terrain is coarser than the surface.** Chunks of 2, 4, 8 and 16 m cells sit off the surface by 0.12,
  0.26, 0.52 and 1.0 m at the 90th percentile (2.2 times that at the 99th, more on canyon rims). Near the camera the
  chunks are fine; past the ground map (128 m) an instance stood on a ground that is not drawn.
- **Rocks did collide, but as spheres.** Trees, boulders and the larger scree had colliders; stones of 0.3 to 0.7 m
  and the desert's chipped rocks (0.4 to 1.5 m) had none, and every rock's collider was a sphere of 0.42 of its size
  centered a quarter of its size over its origin: the top of a boulder's collider stood 0.3 of its size above the rock,
  so the pilot walked on air over it.

## Decision

1. **Footing, per item, canonical.** A scatter item may set `footprint` (the radius of what touches the ground, a share
   of its size), `bury` (a share of its size below the ground) and `max_slope` (degrees). An item with a footprint has
   its ground found on the sampler's distance field (`ScatterSampler::distances`, the voxel field for planets): four
   secant steps from the radii's ground, then it must be on the surface (within 5 cm) with rock 0.5 and 2 m under it,
   or it is skipped. Its origin goes down by `sink_m + bury x size + footprint x size x tan(tilt)`, the tilt being the
   angle between its up and the ground's normal, so a base turned off the slope never shows air on its downhill side.
   `max_slope` skips steeper ground. Only `+ - * / sqrt` and `dmath`, refined in batches per cell; an item without
   these keys is placed bit for bit as before (the committed placement hashes hold), and the biomes that use them are
   new versions (grassland 4, desert 5, highlands 5, coast 4).
2. **The data.** Trees lean 0.08 toward the slope with a footprint of 0.03 and stand on 35° at most (palms 30°);
   shrubs 0.08 and 40°; rocks lie along the slope (`align` 0.7 to 1), are buried by 0.1 to 0.15 of their size (their
   origin is their center) with a footprint of 0.35, and stand on 40° (boulders, pebbles) to 50° (chipped rocks).
3. **The drawn ground, visual only.** `InstanceBatch::ground` (the scatter sets it for every non-cover batch) makes
   the batch expansion move each instance along up: on the ground map (128 m around the camera, the chunks drawn from
   above) by the drawn ground's offset from the ground its data stood it on (`BatchInstance::ground_m`, clamped to -2
   and +0.5 m); past it, down by a thousandth of its distance (at most 1.5 m), about the coarse chunks' error, so it is
   sunk a little rather than floating. The map now draws wherever trees or rocks are, not only under grass. Neither
   placement, its hashes nor the colliders move.
4. **Rocks collide as their mesh.** A `collides` rock's collider is its model's coarsest LOD (300 triangles for a
   boulder) as a static mesh at its size and turn; the rock generator is canonical, so the shape is too. Instances
   smaller than `ScatterCollision::min_size_m` (0.4 m) get none. The 0.3 to 0.7 m stones and the desert's chipped
   rocks now collide from 0.4 m.

## Consequences

- At the default start the off-surface instances went from 3,226 to 0, those over air from 1,643 to 36 (on 0.5 to
  2 m crusts), and 1.2 % of the trees and rocks (on cave mouths, cliffs and unresolved spots) are no longer placed.
  At s = 1, in the meadow and in the canyon the same.
- Placement costs a few more field evaluations per placed tree or rock (six: a cell's candidates already cost three
  radii each).
- A box dropped on a 2 m boulder rests on its top; the pilot walking at a 3.5 m boulder stops at it or climbs onto
  its round top, and walks into it with `ScatterCollision.enabled` off. `update_colliders` averaged 0.47 ms a step in
  the test (its first call places cells and generates the rock's model), see the findings for the slice's steady cost.
- The ground map pass now runs in biomes without grass (the highlands), and the far sink lowers distant trees by up
  to 1.5 m, which on concave ground buries their bases a little more.

## Alternatives considered

- **More Newton steps for every radii query:** changes every layer's placement (ground cover and canopies included)
  and costs field evaluations for each candidate, most of which never survive; refining only the survivors of the
  items that ask for it keeps the old hashes and the cost.
- **Snapping trees and rocks to a ground map out to the mid tier (1.5 km):** a second, coarser map would follow the
  drawn chunks exactly, at the cost of drawing every ground chunk within 1.5 km again each frame; a sink of the
  expected error hides the float for nothing and is invisible at that distance.
- **An ellipsoid or a box per rock:** neither is a Jolt shape the engine exposes without a convex-hull builder; a box
  overshoots a round boulder's corners by 40 %, the coarsest LOD is the rock.
