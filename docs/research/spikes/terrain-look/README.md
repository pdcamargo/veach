# Terrain look after the erosion spike: rock beds, broken rock, canyon country inland (VCH-185)

[ADR 0122](../../../adr/0122-rock-beds-broken-rock-and-inland-canyon-country.md), specs [erosion](../../../specs/erosion/spec.md)
(AC6, AC7) and [terrain materials](../../../specs/terrain-materials/spec.md) (AC7), guides [biomes](../../../guides/biomes.md#erosion)
and [terrain materials](../../../guides/terrain-materials.md#rock-beds-and-broken-rock). Follows the
[erosion spike](../erosion/README.md), whose canyon was one color, smooth up close, drowned by the sea and combed by
parallel rills.

Every shot is the planet lab on the slice planet (seed 42, `S:1000400100008000`), release, Metal, headless, 300 frames
(400 at s = 1), the sun held at 15:00, the Quixel scans from `local-assets/` (the spike's shots had the procedural
stand-ins), 2560 x 1440 downscaled to 1280. "Off" is the same view with the canyon region switched off
(`disabled_features = "space:temperate/erosion.canyon"`): the noise terrain there, no beds and so no bands.

## What changed

- **Colored beds.** The canyon region's beds carry colors (`strata.colors`: cream caprock, white, two reds, a
  red-stained grey, a grey-green shale, brown, dark basement; the list repeating below). The desert's wall slot paints
  them per pixel by altitude, so they show from orbit as bands and up close as distinct beds; debris slopes take the
  mean of the beds above them. No slots: the beds are three rows of the layer table.
- **Broken rock.** Steep faces of the desert's walls and of the cliffs elsewhere break into blocks (vertical joints,
  courses), facets, laminae and varnish streaks within a few hundred meters, over the scans.
- **Inland, by area, under 45°.** The canyon region is centered where the desert's canyons change the most ground over
  its square, with no open sea within 8 reliefs: 39.21° N, 174.12° E at s = 0.1 (15.59° N, 84.09° E at s = 1), the
  trunk's floor 1.2 km below the plateau, dry (below sea level but cut off from the ocean, ADR 0106).
- **Side canyons from the solver.** The input is the trunk alone (no noise tributaries), 0.6 reliefs deep; the erosion
  routes water by multiple flow directions and lets gentle ground creep, so a few deep side canyons grow back from the
  trunk instead of a comb of rills.

## The canyon at s = 0.1

| Owner's reference | Off (noise terrain at this place) | Now |
|---|---|---|
| ![](../../references/canyons/owner_ref_1.png) | ![](02_canyon_rim_s0.1_off.png) | ![](01_canyon_rim_s0.1.png) 150 m over the rim: walls banded cream, red, grey and white, 1.2 km deep. |
| ![](../../references/canyons/owner_ref_4.png) | ![](04_canyon_air_s0.1_off.png) | ![](03_canyon_air_s0.1.png) 3 km up: the trunk and its side canyons, bands along every wall. |
| ![](../../references/canyons/owner_ref_2.png) | | ![](05_canyon_inside_s0.1.png) 60 m over the dry floor: beds as benches and cliffs, each its own color. |
| ![](../../references/canyons/owner_ref_3.png) | | ![](06_canyon_wall_s0.1.png) 8 m over the floor: laminae, ledges and joints in the wall. |

From 12 km up, the bands still read along the walls: ![](07_canyon_far_s0.1.png)

The erosion (input, eroded, sediment, drainage; compare the spike's comb, [40](../erosion/40_canyon_erosion_s0.1.png)):
![](40_canyon_erosion_s0.1.png)

## The canyon at s = 1

| Off | Now |
|---|---|
| ![](12_canyon_air_s1_off.png) | ![](11_canyon_air_s1.png) 3 km up: the trunk's wall as a banded escarpment. |
| | ![](13_canyon_inside_s1.png) 60 m over the floor. |

At s = 1 the canyon system's valley (its width in planet meters) is three times wider for the region (its size in
reliefs), so the region holds one wall of a broad valley: it reads as an escarpment (Vermilion Cliffs) more than a
canyon. Scaling the input with the relief is left to VCH-185.

## The range at s = 0.1

| | |
|---|---|
| ![](21_range_air_s0.1.png) 3 km up | ![](22_range_valley_s0.1.png) 120 m over a valley |
| ![](23_range_rock_s0.1.png) 40 m over a summit, looking down a rock face: the granite scan with joints and facets. | |

## What it showed

- **Bands are what the references read as from far away.** Geometry beds alone (the spike) stayed one color; per-pixel
  bed colors by altitude show the formations at every distance, and averaging the beds a pixel spans keeps them steady
  where a bed is thinner than a pixel.
- **Broken rock needs restraint.** The first versions (joint cells with dark outlines on two scales, block tilts of
  0.35) read as masonry and crazy paving, worst on 35° slopes seen from above. Sparse open joints, tilts of 0.14 and
  faces only from 45° read as rock; the scans carry the fine grain.
- **Placing by one point was fragile.** The coarse grid (1.8°) samples narrow canyons by chance, so the inland place
  jumped between a weak canyon near the equator and a dark one at 65° S. Scoring the mean change over the region's
  square and bounding the latitude gave a stable, sunlit canyon country.
- **Creep sets the side canyons' spacing.** With multiple-flow drainage alone the plateau still grew many evenly spaced
  tributaries; creep at 0.15 (the stable limit) left a few deep ones. They end in branching gullies, not amphitheaters:
  that needs sapping under the caprock (VCH-185).
- **Not yet like the references:** the haze and blue sky light wash the reds toward pink in the sun (the atmosphere's,
  not the beds'); the floor is dry sand without a river (VCH-155); the plateau is one tint.

## Cost

Approximate (other engineers were building on the same machine; not measured with `bench.sh`, VCH-170 owns it): the
canyon region generates in 15 to 25 s at 1024² (was 11 to 16 s), multiple-flow drainage (a radix sort of the heights
and the spread) taking 7 to 10 s of it; read back from the cache as before. The material's strata cost two table reads
per bed lookup (three lookups a pixel on strata slots); the rock detail two 27-cell searches a pixel on steep faces
near the camera.
