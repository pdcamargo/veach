# 0147: Far shadow cascades are redrawn a strip a frame into a second layer and swapped in when whole

Date: 2026-11-30

## Status

Accepted. Amends [0095](0095-sun-shadows.md) (the far cascades' cache) and [0100](0100-sun-shadow-culling.md) (the
occluder pyramids are per layer of the map, not per cascade). Backlog VCH-214; spec:
[sun shadows](../specs/sun-shadows/spec.md) (`shadows.AC9`, `shadows.AC11`, `shadows.AC12`); findings:
[perf](../research/spikes/perf/README.md#far-shadow-cascades-a-strip-a-frame-vch-214).

## Context

The last two of four cascades (62 m to 1 km at the default distance) are cached: drawn whole once, then kept while
nothing over them changes (VCH-170 round 2). Whatever changed, the cache's answer was a whole redraw within one to
three frames, and a whole redraw of the last cascade costs 11 to 15 ms of GPU in the slice's forest and meadow at
2048² (the one before it 5 to 7 ms): every LOD 0 tree near the camera lands in its map too. Streaming changes
something near the camera every few frames for the first half minute in the meadow, the camera moving changes which
LODs the batches pick, render space moving to another 64 m cell dropped every kept map, and the camera turning or
moving past the kept map's margin did too. Measured (loaded machine, windowed meadow while streaming): the far
cascades' casters averaged 2 ms a frame with 15 ms frames; in low fast flight over the forest, 3.9 ms a frame on
average, 15.5 ms at the 99th percentile and 23.6 ms when both were redrawn on one frame.

## Decision

1. **Two layers per cached cascade.** The shadow map array gets a second layer for each cached cascade (lights x
   (cascades + 2) layers at most). The cascade's record in `ShadowFrame` names the layer it is looked up in
   (`ShadowCascade::scale.w`, `shadow_map_layer` in Slang): the shading, the particles and the sky occlusion read that
   layer. Occluder pyramids are per layer of the map; receiver pyramids stay per cascade
   (`PyramidParams::receiver_layer`).
2. **A cycle, not a redraw.** When something changes over a kept cascade (what VCH-170's quiet test sees: a record or
   batch that came, went or changed in its reach, the camera moving past 2 % of its split, the light turning,
   `changed_all`), it stays in use and becomes stale, and its next map is drawn into the other layer a strip a frame:
   strips across the map's x axis, culled by moving the map's two x planes to the strip's edges (a caster across an
   edge is drawn in both: depth is idempotent). The fit is chosen at the cycle's start and held. When the last strip
   is drawn the layers swap on that frame. A change after the start over a strip already drawn makes the new map stale
   at once (another cycle follows); a change over strips still to draw does not.
3. **Strips by cost, count by speed.** 16 strips for the third of four cascades, 24 for the last. The edges are cut
   so each strip costs about as much as the others, from an earlier cycle's strips: their passes' GPU time
   (`Device::last_frame_timings`, frames later), or the meshlets they drew where the device has no timestamps, with
   15 % of the weight spread evenly; the first cycle cuts even strips. Meshlets alone left one strip per cycle at
   2 to 2.5 times the others: the LOD 0 trees around the camera cost more per meshlet (alpha-tested leaves). The slice's sphere
   is tracked per cascade (its center's motion a frame, smoothed; it moves when the camera moves or turns): the held
   fit is placed where the slice will be halfway through the new map's use (1.5 cycles ahead), a fast camera gets
   fewer strips, and when the kept map is about to stop covering the slice (`cascade_slack` over the speed) a frame
   draws as many strips as finishing in time takes. When both of a light's cached cascades are drawing, they take
   turns a frame each, so a frame pays for one strip, unless one of them is short of time (fewer frames left before
   its kept map stops covering than twice its strips left).
4. **Kept across render space moves.** A kept fit and a cycle's fit move with render space to another cell
   (`rebase_cascade`: the same texels in the world); only a change of render frame, lights, resolution, cascade count
   or distance drops them.
5. **A whole redraw only when nothing kept covers the slice**: the first frames, a camera turned or moved past the
   margin faster than a cycle could follow. `VEACH_SHADOW_LOG=1` names each whole redraw and each change that stales a
   map.

## Consequences

- A far cascade's shadows lag a change by up to a cycle and a half (16 to 24 frames, a third of a second at 60 Hz)
  instead of one to three frames. They are 62 m and more from the camera; moving casters near the camera are in the
  first two cascades, drawn every frame.
- A scene that keeps changing keeps cycling: the far cascades then cost about a strip each every frame (0.5 to 1 ms
  each in the meadow, fixed costs included) instead of nothing on most frames and 5 to 15 ms on some. Frame pacing
  prefers the even cost; the mean rises a little in the meadow while it streams.
- 32 MB more of shadow map at 4 cascades of 2048² (two layers of depth32) per shadowed light.
- A whole map made of strips equals the whole redraw of the same scene (`shadows.AC12`, the image within one level
  of 255): the strips' union draws every caster the whole draw draws.
- Not done here: the ocean surface's empty pass when its GPU gate stayed closed (0.2 to 0.3 ms; skipping it needs the
  gate's result on the CPU, a frame or more late, which would drop the water for the frames it comes into view).
