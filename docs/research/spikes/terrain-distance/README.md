# Terrain from orbit to the ground (VCH-162): findings

Far terrain's per-pixel layer weights and LOD cross-fades ([spec](../../../specs/terrain-distance/spec.md),
[ADR 0104](../../../adr/0104-far-terrain-weights-and-lod-cross-fades.md)). Seed 42, system S:1000400100008000, M5 Max,
release, the slice's autopilot (`VEACH_SLICE_AUTOPILOT=1`) with the Quixel layers from `local-assets/`. "Before" is
`8fcb1c2` with the measurement switches added; "after" is this change.

## Biome borders from orbit

Half a planet's radius up (the slice's `high` shot), 2560x1440 downsized; then crops at full resolution. Before, snow
lines, beaches and rocky highlands followed the coarsest chunks' triangles (stair steps kilometers wide); after, the
rules are evaluated per pixel past 0.04 to 0.25 m of pixel footprint and borders follow the ground's contours. Up close
nothing changes (the vertices' weights take over within about 60 m at 1440p).

| | Before | After |
|---|---|---|
| s = 1 | ![](s1_high_before.png) | ![](s1_high_after.png) |
| s = 1, crop | ![](s1_high_crop_before.png) | ![](s1_high_crop_after.png) |
| s = 0.01 | ![](s0.01_high_before.png) | ![](s0.01_high_after.png) |
| s = 0.01, crop | ![](s0.01_high_crop_before.png) | ![](s0.01_high_crop_after.png) |

The field map (1024² octahedral, both climate fields at the datum and one relief up) bakes in 0.03 to 0.04 s per body
on the job system, after the first frames; until then far terrain shows the vertices' weights. 4 MB per body.

## The descent

`VEACH_SLICE_STRIP=120` (s = 1) and `=60` (s = 0.01), 1280x720: the strip shots nearest 3,000 km (63 km at s = 0.01)
down to 300 m. Stills cannot show popping (below); they show that nothing else changed on the way down.

| | Before | After |
|---|---|---|
| s = 1 | ![](strip_s1_before.png) | ![](strip_s1_after.png) |
| s = 0.01 | ![](strip_s0.01_before.png) | ![](strip_s0.01_after.png) |

## Popping

**Method.** `VEACH_SLICE_HOLD=m` stops the camera when the descending craft passes m meters above the ground and keeps
it there for 300 frames (1280x720) while terrain streams around where the chase camera would have gone: the craft keeps
descending, so the LOD in view keeps changing under a still camera. Each frame is compared with the one before (FLIP);
temporal AA's jitter (Halton, 8 frames) makes even a still image differ, so each of the 8 jitter phases' median over the
hold is subtracted. What is left is change the camera did not cause: a LOD swap. The table gives the largest such
**per-frame jump** (99.9th percentile of FLIP, the most-changed 0.1 % of pixels), and the largest **change over 8
frames** at the same jitter phase (a still image scores 0.011 to 0.018 there). The first 60 frames (exposure and TAA
settling after the stop) are left out.

| Hold | Per-frame jump, before | after | 8-frame change, before | after |
|---|---|---|---|---|
| s = 1, 100 km | 0.001 | 0.001 | 0.018 | 0.018 |
| s = 1, 10 km | 0.053 | 0.028 | 0.083 | 0.078 |
| s = 1, 1 km | 0.099 | 0.027 | 0.154 | 0.147 |
| s = 1, 100 m | 0.125 | 0.042 | 0.212 | 0.201 |
| s = 0.01, 30 km | 0.038 | 0.009 | 0.086 | 0.069 |
| s = 0.01, 10 km | 0.063 | 0.008 | 0.107 | 0.064 |
| s = 0.01, 1 km | 0.016 | 0.007 | 0.044 | 0.042 |
| s = 0.01, 100 m | 0.026 | 0.007 | 0.059 | 0.055 |

- The per-frame jump at a LOD change drops 2 to 8 times; at 100 km nothing changes level in view at either. Every
  hold logged no error (GPU validation included) and showed no hole.
- The total change is the same (the new LOD is the new LOD): the cross-fade spreads it over 21 frames (0.35 s,
  smoothstep), and temporal AA turns the dither into a blend. Mid-fade frames show no dither pattern.
- What remains at s = 1, 100 m (0.042) is the largest chunk change near the camera spread over the fade; a longer fade
  lowers it further at the cost of latency (`TerrainLook::lod_fade_s`).

A swap at the 1 km hold, s = 1, the region that changes (bottom right of the frame), frames around the change: before,
the detail appears from one frame to the next (third crop); after, over the fade.

| | |
|---|---|
| Before (frames 144, 146, 147, 149, 151) | ![](pop_s1_1km_before.png) |
| After (frames 150, 155, 158, 160, 165) | ![](pop_s1_1km_after.png) |

## On the biome terrain (after merging VCH-158)

Main moved to biome-driven planets (ADR 0103) while this was measured. Rechecked there with the A/B switches
(`VEACH_TERRAIN_NO_FAR_WEIGHTS=1`, `VEACH_TERRAIN_NO_FADE=1`) instead of the old commit:

| s = 1, half a radius up | Far weights off | On |
|---|---|---|
| crop | ![](biomes_s1_high_crop_far_off.png) | ![](biomes_s1_high_crop_far_on.png) |

| Hold | Per-frame jump, fade off | on |
|---|---|---|
| s = 1, 1 km | 0.104 | 0.041 |
| s = 1, 100 m | 0.160 | 0.057 |
| s = 0.01, 10 km | 0.034 | 0.009 |

The field maps bake in 0.13 to 0.23 s per body there (the biome climate program is larger). The built-in biomes give
a slot at most two rules that show on untouched ground, within the four far terrain evaluates; a surface with more
logs a warning.

## Cost (M5 Max, 2560x1440, release)

The machine was shared with other runs, so absolute times are high; A/B pairs were interleaved, 240 frames each, the
median per pass.

| What | Off | On |
|---|---|---|
| Far weights, `shade` at the 100 km hold (every pixel far), three pairs | 5.81, 5.81, 5.81 ms | 7.00, 6.90, 6.87 ms |
| Cross-fade, `visibility` at the 1 km hold (median / max) | 0.61 / 1.55 ms | 0.56 / 1.34 ms |

- **Far weights cost about 1.1 ms on a screen of far terrain at 1440p** (up to 24 rules x 5 table loads and a map read
  per pixel, after an early out on the altitude window). Nothing near the ground. The lever if it matters on smaller
  GPUs: pack the rules into fewer texels (half floats), or a constant buffer per material.
- **The cross-fade costs nothing measurable**: fading chunks go through the alpha-tested pipeline for 21 frames.
- **CPU**: the binding folds the drawn set's serials each frame (a few thousand adds) and builds its sets only when the
  set changes; the field map is 2 M field evaluations on the jobs, once per body.

## What to look at critically

- **The map's fields are coarser than the ground's**: at s = 1 a texel is about 20 km, so a moisture or temperature
  border can sit a little differently past the cross-over (a few hundred meters away) than in the vertices' weights.
  Not seen in the shots.
- **Rocky highlands stay soft from orbit**: their rule is altitude above 42 % of the relief, and the coarse chunks
  flatten peaks, so the per-pixel altitude is the coarse mesh's; the border is smooth but follows the coarse relief.
- **Latency**: new detail lands up to 0.35 s later, or about 0.12 s more when a change waits for a fade. Not visible
  in the descent; if a faster ship shows it, geomorph the finer level instead (VCH-162's follow-ups).
- **Haze untouched**: aerial perspective already follows the air (ADR 0092); thickening it to hide LOD was not needed.

## Reproducing

```sh
cd apps/slice
VEACH_LOCAL_ASSETS=<local-assets> VEACH_SLICE_AUTOPILOT=1 VEACH_SLICE_SHOTS=out VEACH_SLICE_SIZE=1280x720 \
  VEACH_SLICE_HOLD=1000 ../../build/release/apps/slice/veach-slice --rhi metal --headless \
  --script scripts/slice_s1.luau --frames 40000                        # 300 hold frames in out/, then it quits
veach imgdiff out/<frame n-1>.png out/<frame n>.png                   # per pair
VEACH_TERRAIN_NO_FADE=1 ...                                           # the swap of ADR 0086
VEACH_TERRAIN_NO_FAR_WEIGHTS=1 ...                                    # the vertices' weights at every distance
```
