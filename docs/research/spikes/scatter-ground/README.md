# Trees and rocks on the ground, rocks that collide (VCH-218)

[ADR 0141](../../../adr/0141-scatter-footing-and-rock-colliders.md), [scatter guide](../../../guides/scatter.md#scatter-sets-biome-data).
The owner's playtest (2026-11-30): "on steep parts of the hills, sometimes rocks, trees and grass look to be flying"
and "I don't think rocks have collision right now".

Every shot is the planet lab on the slice planet (seed 42, `S:1000400100008000`), release, Metal, headless, 400 frames,
the sun at 15:00, 2560 x 1440 downscaled to 1280. "Before" is the same build with the biomes' previous versions and
the drawn-ground follow off.

## Why they floated

A probe placed every cell within 900 m of the default start (40° N, 60° W, s = 0.1) and compared each tree's and
rock's ground with the voxel field the chunks and colliders are meshed from:

| | Before | After |
|---|---|---|
| trees and rocks | 25,777 | 25,479 |
| ground more than 0.25 m off the surface | 3,226 | 0 |
| more than 1 m off | 904 | 0 |
| more than 3 m off | 100 | 0 |
| air under the ground within 3 m (cave mouths, overhangs) | 1,643 | 36 (on 0.5 to 3 m crusts) |
| base ring more than 0.3 m over the surface | (not measured) | 25 |

- **Newton steps that do not converge.** The ground was the biome height refined by two steps `r -= d` on the field.
  3D detail makes the field grow about 1.4 per meter along the radius in places, so the steps overshoot and stop up to
  meters off. Now an item with a footprint is refined by four secant steps on the field and must end within 5 cm.
- **Caves.** The grassland's cave systems open on slopes; boulders stuck on a cave mouth's wall and trees stood on the
  lip of an overhang. Now a spot with air 0.5 or 2 m under it is skipped.
- **One base point on a slope.** A trunk's downhill side stood off by its radius times the slope's tangent. Now the
  item sinks by its footprint's drop across the tilt between its up and the ground's normal; rocks lie along the slope.
- **Coarser drawn chunks.** Chunks of 2, 4, 8 and 16 m cells sit off the surface by a median of 0.05, 0.10, 0.20 and
  0.42 m (90th percentile 0.12, 0.26, 0.52, 1.0 m; canyon rims up to 4 to 5 m at the 99th). Near the camera (the ground
  map's 128 m) instances now move onto the drawn ground; farther they sink by a thousandth of their distance.

The meadow (0.9° S, 121.2° W), the canyon (39.2° N, 174.1° E) and s = 1 measured the same way: 0 instances off the
surface after (1,078, 205 and 883 before).

## Before and after

A boulder on a cave mouth's wall and rocks and a pine on the lip of its overhang (before); after, the mouth and its lip
are bare and a boulder lies on the floor:

| Before | After |
|---|---|
| ![](float_rock_before.jpg) | ![](float_rock_after.jpg) |

The default start's worst floaters: the pine in the middle stood 4.6 m above the surface (its ground was the radii's,
not the field's), the boulder in front of it 1.4 m:

| Before | After |
|---|---|
| ![](float_tree_before.jpg) | ![](float_tree_after.jpg) |

After, at s = 1 (a pine slope at the default start), in the canyon (a strata block on a 26° sand slope) and from 40 m
over the default start's hills:

![](s1_slope_after.jpg)
![](canyon_rock_after.jpg)
![](mid_after.jpg)

## Rocks that collide

Rocks with `collides` had colliders, but spheres of 0.42 of their size centered a quarter of their size over their
center: the collider's top stood 0.3 of the size over a boulder's, so the pilot stood on air, and the 0.3 to 0.7 m
stones and the desert's chipped rocks had none. Now a rock is its model's coarsest LOD (300 triangles for a boulder)
as a static mesh, every `collides` instance from 0.4 m.

- `scatter.AC12`: a ray down meets a 2 m boulder's collider 0.74 m over its center (the model's half height is
  0.72 m); a 2 t box dropped on it rests 1.23 m over its center.
- `slice.AC15`: at the default start the pilot walking at a 3.5 m boulder climbs onto its round top (0.96 m over its
  center) and never gets closer than 1.08 m to its center; with `ScatterCollision.enabled` off the same walk goes in.

## Cost

Approximate: `tools/scripts/bench.sh` waited its 30 minutes and ran under a load of 20 from other engineers' builds.

| What | Measured |
|---|---|
| `update_colliders` per fixed step over the slice's `flight` benchmark on the ground and low (takeoff, low flight at 80 m, the climb; 3,600 steps) | 0.34 ms on average, 0.23 ms without the first call |
| its first call at the ground start | 0.40 s: 8 cells placed and the first tree and rock models generated (VCH-196's hitch) |
| colliders at once | up to 11 |
| a rock's collider | its coarsest LOD, about 300 triangles, cooked when it is added |

The perf findings measured 0.11 ms a step with spheres for rocks (under a load of 42; the two runs are not comparable
to better than a factor of two). Placement does about six more field evaluations per placed tree or rock.
