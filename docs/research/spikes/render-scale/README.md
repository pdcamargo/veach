# Stable foliage and render scale (VCH-199, VCH-200)

Date: 2026-11-29. Machine: Apple M5 Max, release preset, Metal, local Quixel assets. The slice at its bookmarks,
headless at 2560 x 1440 unless said otherwise. Other engineers were building on the machine during every
measurement (load averages 20 to 50): frame-to-frame image numbers are exact, timings approximate.
Decision records: [ADR 0128](../../../adr/0128-stable-foliage-shadow-grid-and-taa-history.md) (the blinking dots),
[ADR 0129](../../../adr/0129-render-scale-and-dynamic-resolution.md) (render scale); spec:
[render scale](../../../specs/render-scale/spec.md).

## The blinking dots

The owner's playtest: leaves and grass "blink on darker dots every frame". How it was measured: four consecutive
frames from 600 at the meadow (`--script scripts/slice_meadow.luau --frames N --screenshot`, separate runs, so
each frame is exactly what a run renders), each against the next with `veach imgdiff` (mean FLIP; pixels above 0.5
are the blinking ones). The camera is still; the wind sways the plants.

| build | mean FLIP, frame to next | pixels above 0.5 |
|---|---|---|
| before (main at 2676e98) | 0.078 / 0.088 / 0.083 | 9,884 / 13,519 / 12,530 |
| after | 0.047 / 0.053 / 0.049 | 3,419 / 3,061 / 4,216 |
| after, the slice's default 75%, eight frames | 0.042 / 0.045 / 0.045 / 0.043 / 0.044 / 0.046 / 0.058 | 4,465 / 5,010 / 4,974 / 5,073 / 4,645 / 4,702 / 4,306 |

The ground start (`slice.luau`), the same way, native resolution:

| build | mean FLIP, frame to next | pixels above 0.5 |
|---|---|---|
| before | 0.017 / 0.022 / 0.018 | 2,655 / 2,897 / 2,414 |
| after | 0.013 / 0.017 / 0.014 | 1,902 / 492 / 1,209 |

The readout's numbers (fps, frame times) change every frame too: a few hundred to a few thousand of the pixels above
0.5 are its text.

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
sample. The fix (ADR 0128): the grid anchored near the camera; history kept for a surface in front of what was there
and for pixels that did not move over history that did not; a wider clip for still pixels.

Before, two consecutive frames (3x crops of the oak and the ferns under it): the specks change every frame.

![before, frame 601](dots_before_frame0.jpg) ![before, frame 602](dots_before_frame1.jpg)

After:

![after, frame 601](dots_after_frame0.jpg) ![after, frame 602](dots_after_frame1.jpg)

What changed from frame 601 to 602 (FLIP maps, whole frame), before and after:

![before](dots_before_diff.jpg) ![after](dots_after_diff.jpg)

## Render scale: GPU time

`VEACH_GPU_TIMINGS=120,480` (median of frames 480 to 600, headless, the ground start of each bookmark), through
`tools/scripts/bench.sh`. **Approximate:** other engineers were building and testing at a load of 23 to 44 the whole
time, and the GPU was shared, so every number is about twice the idle machine's (the performance pass measured the
ground start at 19.7 ms on an idle machine at 2560 x 1440). Ratios between rows of the same view hold better than the
numbers. Dynamic: `VEACH_RENDER_SCALE_ADAPT=1` with the slice's settings (16.6 ms target, from 75%, 50 to 100%); on
the loaded machine it could not make the target and went to the floor, 50%.

| view, output | 100% | 75% | dynamic (scale reached) |
|---|---:|---:|---:|
| meadow, 2560 x 1440 | 39.8 ms | 33.4 ms | 28.7 ms (50%) |
| coast, 2560 x 1440 | 27.6 ms | 24.3 ms | 21.9 ms (50%) |
| ground start, 2560 x 1440 | 30.7 ms | 25.6 ms | 21.7 ms (50%) |
| meadow, 3024 x 1834 (the owner's Retina window) | 66.7 ms | 38.1 ms | |

Loads before each run: 27.5, 27.9, 29.9 (meadow); 31.3, 31.6, 28.4 (coast); 23.3, 38.2, 43.9 (start); 40.7, 37.0
(Retina).

The meadow's passes (ms):

| pass | 3024 x 1834, 100% | 75% | 2560 x 1440, 100% | 75% | 50% |
|---|---:|---:|---:|---:|---:|
| shade | 14.59 | 6.32 | 7.30 | 4.47 | 2.23 |
| visibility | 11.23 | 6.74 | 7.35 | 6.51 | 6.51 |
| mesh blend | 5.27 | 1.93 | 2.19 | 1.29 | 0.55 |
| shadow 2: casters | 4.92 | 4.56 | 4.65 | 4.70 | 4.48 |
| contact shadows | 2.24 | 0.80 | 0.86 | 0.45 | 0.21 |
| taa | 2.04 | 1.10 | 0.70 | 0.73 | 0.71 |
| shadow 1: casters | 1.68 | 1.34 | 1.44 | 1.44 | 1.37 |
| clouds: march | 1.33 | 1.08 | 0.91 | 0.94 | 0.91 |
| ao: trace | 1.14 | 0.57 | 0.62 | 0.33 | 0.14 |
| sky occlusion: trace | 1.10 | 0.64 | 0.67 | 0.44 | 0.22 |
| total | 68.65 | 38.81 | 40.15 | 34.25 | 28.89 |

What it shows: the pixel-bound passes (shade, mesh blend, contact shadows, AO, sky occlusion, the shadows'
receivers) shrink with the pixel count; the visibility pass stops shrinking below 75% at 1440p (the meadow's dense
foliage makes it vertex- and meshlet-bound), and the second cascade's casters and the clouds don't follow the scale at
all. Those are the next exact wins of VCH-195. At the owner's Retina size the visibility pass is still pixel-bound, and
75% saves 43% of the frame.

## Render scale: image quality

Frame 600 of each bookmark (still, the wind swaying the plants) and the meadow's benchmark flight at frame 700 (rising
through the canopy at 19 m/s) and 1100 (80 m over the forest at 100 m/s), each scale against 100% by FLIP. The readout's
numbers differ between runs (frame time, `render NN%`): a few thousand of the pixels above 0.5 are the text. For scale,
two consecutive native frames at the meadow differ by 0.05 (wind and TAA, after the fix above).

| view | 75% vs 100% | 50% vs 100% |
|---|---|---|
| meadow, still | 0.145 | 0.174 |
| coast, still | 0.023 | 0.034 |
| ground start, still | 0.040 | 0.061 |
| meadow, rising through the canopy | 0.124 | 0.144 |
| meadow, low fast flight | 0.107 | 0.129 |
| coast, low fast flight | 0.019 | 0.032 |

By eye: the ground, rocks, the craft, the sky, silhouettes, the stars and the readout are the same at 75%; the texture
gradients follow the output (a mip bias), so ground textures keep their detail. What 75% loses is the finest
sub-pixel foliage: grass blades and fern pinnae are softer, with a little moiré in the ferns that native TAA averages
away better. Nothing ghosts or smears in the flights beyond what native TAA does. 50% is visibly softer in the meadow
and the right floor only for dynamic resolution's worst moments.

The meadow, 1:1 crops, 100%, 75%, 50%:

![100%](scale_meadow_100.jpg) ![75%](scale_meadow_75.jpg) ![50%](scale_meadow_50.jpg)

Rising through the canopy (benchmark flight, frame 700), 100%, 75%, 50%:

![100%](scale_low_100.jpg) ![75%](scale_low_75.jpg) ![50%](scale_low_50.jpg)

The ground start and the coast, whole frames, 100% and 75%:

![100%](scale_start_100.jpg) ![75%](scale_start_75.jpg)

![100%](scale_coast_100.jpg) ![75%](scale_coast_75.jpg)
