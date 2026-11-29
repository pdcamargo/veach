# Stable foliage and render scale (VCH-197, VCH-198)

Date: 2026-11-29. Machine: Apple M5 Max, release preset, Metal, local Quixel assets. The slice at its bookmarks,
headless at 2560 x 1440 unless said otherwise. Other engineers were building on the machine during every
measurement (load averages 20 to 50): frame-to-frame image numbers are exact, timings approximate.
Decision records: [ADR 0127](../../../adr/0127-stable-foliage-shadow-grid-and-taa-history.md) (the blinking dots).

## The blinking dots

The owner's playtest: leaves and grass "blink on darker dots every frame". How it was measured: four consecutive
frames from 600 at the meadow (`--script scripts/slice_meadow.luau --frames N --screenshot`, separate runs, so
each frame is exactly what a run renders), each against the next with `veach imgdiff` (mean FLIP; pixels above 0.5
are the blinking ones). The camera is still; the wind sways the plants.

| build | mean FLIP, frame to next | pixels above 0.5 |
|---|---|---|
| before (main at 2676e98) | 0.078 / 0.088 / 0.083 | 9,884 / 13,519 / 12,530 |
| after | 0.047 / 0.053 / 0.049 | 3,419 / 3,061 / 4,216 |

Suspects taken out one at a time (temporary switches, not committed), the scene still (wind off) and TAA off, so
only per-frame noise is left:

| what was off | mean FLIP, frame to next |
|---|---|
| nothing (wind and TAA off) | 0.073 |
| the LOD dither's per-frame shift too | 0.070 |
| contact shadows, mesh blend, the shadow caches, receiver and occlusion culling (each) | 0.069 to 0.070 |
| sun shadows (`SunShadows { suns = 0 }`) | 0.032 |
| **after the fix** (dither fixed, wind and TAA off) | **0.011** |

**Cause 1, the shadow maps:** each cascade snaps to a texel grid measured from the render frame's origin, which on
a planet is its center, 640 km away; the sun turns with the planet by 6.6e-7 rad a frame, so the grid slid 0.42 m
against the ground each frame, a random fraction of a 1 cm texel, and every blade and leaf re-rasterized into new
shadow speckles. **Cause 2, TAA:** a debug view of the history (reset in red, under 8 samples in blue) lit the whole
grass field and every far canopy: a thin blade or needle comes and goes from a pixel with the jitter, the 3x3 history
texels showed the ground behind it or the crown's other side, and the pixel started over with its raw, aliased
sample. The fix (ADR 0127): the grid anchored near the camera; history kept for a surface in front of what was there
and for pixels that did not move over history that did not; a wider clip for still pixels.

Before, two consecutive frames (3x crops of the oak and the ferns under it): the specks change every frame.

![before, frame 601](dots_before_frame0.jpg) ![before, frame 602](dots_before_frame1.jpg)

After:

![after, frame 601](dots_after_frame0.jpg) ![after, frame 602](dots_after_frame1.jpg)

What changed from frame 601 to 602 (FLIP maps, whole frame), before and after:

![before](dots_before_diff.jpg) ![after](dots_after_diff.jpg)
