# 0110: Aerial perspective reads each cell by how its ray ends: the span fraction alike, the distance across the horizon

Date: 2026-11-28

## Status

Accepted. Amends [0092](0092-aerial-perspective-follows-the-air.md) decision 2 (how a surface reads the volume).
Backlog VCH-169, [spec](../specs/planet-atmosphere/spec.md) (`atmosphere.AC8`),
[findings](../research/aerial-horizon/README.md).

## Context

A thin bright line crossed many near-ground screenshots exactly at the horizon's height, drawn over walls and terrain
standing in front of the horizon: SP-14's cave walls, the canyon walls of the biome spike (VCH-160), the bloom and
dark-adaptation shots. Turning passes off located it: it stays without bloom, temporal AA and sky occlusion, and goes
with aerial perspective.

0092 gives each of the volume's cells (16 × 16 pixels) a depth range spanning its own ray's path through the air, and
a surface reads the volume at its own fraction of its own ray's span with one trilinear sample, so the hardware blends
the four cells around the pixel at that same fraction. From inside the atmosphere the span jumps at the horizon: a
ray just below it meets the ground a few km away (5 km from a 1.7 m eye at real scale), one just above leaves through
the top of the air 1,100 km away. A wall 10 m away, seen just below the horizon, sits at 0.2 % of its own span; the
cell above the horizon holds 2 km of air at that fraction. The pixels between the horizon and the next cell row's
center blended in that haze: a band up to 16 pixels high, bright wherever the surface is dark (a cave, shade). The
same read put up to a thousand km of haze on far ground just below the horizon.

## Decision

1. **`aerial_ray` reports how a ray ends** (`AerialRay::ground`): 1 where it ends at the ground (or at its lowest
   point, from outside), 0 at the shell's exit (from inside, above the horizontal), and in between where its end
   already slides from one to the other (below the horizontal, above the ground's tangent), so it is continuous.
2. **Cells whose rays end alike are read at the span fraction; the others at the surface's distance.** Near the
   horizon, from inside, `aerial_perspective` reads the four cells around the pixel by hand: each cell's own ray
   (`aerial_ray`), its own depth `x = lerp(distance / cell span, pixel's fraction, 1 - |cell.ground - pixel.ground|)`,
   bilinear weights. Where the rays end alike this is 0092's read; across the horizon it is the air along the cell's
   own ray up to the surface, which is what the pixel sees.
3. **Everywhere else, one trilinear read, as before.** From outside every ray ends at the ground or its lowest point.
   From inside, a pixel whose elevation is more than one cell's diagonal (`SkyFrame::camera.y`, the largest angle
   between rays a cell's diagonal apart, from the view's projection) above the horizontal or below the ground's
   tangent has all four cells ending as its own ray does.

## Consequences

- The line is gone from walls, terrain and the far ground at the horizon; the haze at the horizon on distant terrain
  is the haze of its own distance (the band just under the horizon at 200 m in the slice is a little less bright).
- Only pixels within a cell's diagonal of the horizon trace the four cell rays; the rest pay for one elevation test.
  Bistro at noon (1440p, a shared GPU): the shade pass's share of the frame 26 % after, 22 to 25 % before.
- `SkyFrame` carries the volume's cell counts (`aerial_cells`) and the cell angle (`camera.y`).
- A grazing view of terrain that meets the ground and the shell's exit within one cell row is now read by distance in
  the exit's cells: the end of the ground's ray is not shared with a ray that has none.

## Alternatives considered

- **The physical distance in every cell** (0092's rejected classic froxels): bands on grazing ground where neighboring
  rows meet the ground kilometers apart, as 0092 found.
- **Bilateral weights by span ratio** (drop the cells whose span differs most): a heuristic threshold, and the
  surviving cells near the horizon still differ by a factor of three or more in span.
- **Widening the span's slide across the horizon to a cell's height:** a mountain just above the horizon would read
  past its shortened span, at the whole path through the air.
