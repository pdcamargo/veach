# The bright line at the horizon's height (VCH-169)

[ADR 0111](../../adr/0111-aerial-cells-read-by-how-their-rays-end.md). A thin bright line crossed near-ground shots
exactly at the horizon's height, over walls and terrain in front of it: SP-14's cave
([dark adaptation](../dark-adaptation/README.md), [bloom](../bloom/README.md)) and the biome spike's canyon walls
([biomes](../spikes/biomes/README.md)).

## Finding it

SP-14's cave mouth (frame 950, 1280 × 720) with passes turned off one at a time: the line stays without bloom
(`VEACH_DISABLE_BLOOM=1`), temporal AA (`VEACH_DISABLE_TAA=1`) and sky occlusion (`VEACH_DISABLE_SKY_OCCLUSION=1`),
and goes with aerial perspective off (`Sky::aerial_perspective = false`). It is not the sky occlusion's light leak in
caves (a separate fix in the ambient code).

The volume's cells are 16 × 16 pixels; each cell's slices span its own ray's path through the air, and a surface was
read at its own fraction of its own ray's span in all four cells around it. From a 1.7 m eye at real scale a ray just
below the horizon meets the ground 5 km away, one just above it leaves the air 1,100 km away. A wall 10 m away sits
at 0.2 % of its 5 km span, and at 0.2 % the cell above the horizon holds 2 km of sunlit air: the pixels between the
horizon and the next cell row's center blended it in. Against a dark cave wall that is a band of white up to 16 pixels
high; at 1080p the cell rows fell so that it was one or two pixels.

## The fix

Near the horizon, from inside the air, the shade pass reads the four cells itself: at the span fraction where a cell's
ray ends as the pixel's does (both at the ground, or both at the top of the air), at the surface's own distance along
the cell's ray where they differ. Everywhere else (more than a cell's diagonal from the horizon, or from outside) it
is the single trilinear read it was.

| | Before | After |
|---|---|---|
| SP-14's cave mouth (frame 950) | ![](cave_mouth_before.png) | ![](cave_mouth_after.png) |
| SP-14's cave, lit by the headlamp (frame 240) | ![](cave_walk_before.png) | ![](cave_walk_after.png) |
| The slice at s = 1, 200 m up, the horizon (a crop) | ![](slice_horizon_before.png) | ![](slice_horizon_after.png) |

Aerial perspective off, for reference: ![](cave_mouth_no_aerial.png)

Mean FLIP after against before: the slice's tour view 2 (200 m up, haze on far terrain) 0.0092 at s = 1 (the band of
far ground just under the horizon is less bright: it no longer reads the haze of the whole path through the air) and
0.0022 at s = 0.01; SP-14's open ground (frame 150) 0; the cave views 0.05 and 0.13 (the line). The goldens pass
unchanged. `[atmosphere.AC8]` puts a wall across the horizon at 640 × 360 and checks that no row near the horizon
departs from the wall's gradient: 7.2 of 255 before, 0 after.

Cost: Bistro at noon, 2560 × 1440, release, on the M5 Max while other agents shared the GPU: the shade pass measured
1.32 to 2.40 ms before and 1.69 to 1.77 ms after; its share of the frame's GPU time, 22 to 25 % before and 26 %
after. Only pixels within a cell's diagonal of the horizon trace the four cell rays; the rest pay for one elevation
test.

## Reproduce

```sh
VEACH_DISABLE_SKY_OCCLUSION=1 VEACH_SP14=exposure VEACH_SP14_FROM=950 VEACH_SP14_HOLD=1 VEACH_SP14_SIZE=1280x720 \
  build/debug/apps/lab/veach-lab --rhi metal --headless --frames 90 --screenshot cave.png        # from apps/lab
VEACH_SLICE_TOUR=2 build/debug/apps/slice/veach-slice --script scripts/slice_s1.luau --rhi metal --headless \
  --frames 240 --screenshot slice.png                                                             # from apps/slice
build/debug/tests/veach-tests -tc="*atmosphere.AC8*"
```
