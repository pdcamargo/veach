# Performance pass, round 1: the first slice (VCH-170)

Date: 2026-11-29. Machine: Apple M5 Max (18 cores, 17 job threads), release preset, Metal, the slice's
`slice.luau` seed and bookmarks, local Quixel assets. Every number from `tools/scripts/slice_bench.py` through
`bench.sh` (load before each run 3.1 to 4.0; the load printed after includes the run itself). Decision record:
[ADR 0126](../../../adr/0126-frames-never-wait-on-streaming.md).

## How it is measured

`VEACH_SLICE_BENCH` flies a scripted player ([bench.cpp](../../../../apps/slice/src/bench.cpp)) and the engine writes
one CSV row per frame (`VEACH_FRAME_CSV`, [profiling guide](../../../guides/profiling.md#frame-times-per-frame-veach_frame_csv)):

- **flight** (`slice.luau`): sit 10 s on the ground start (the ground streams in), take off, fly 40 s low (80 m) and
  fast (about 100 m/s, boost), climb to 2.5 times the atmosphere's top, insert into orbit, coast 10 s, warp 1,000x
  and 10,000x, descend to 50 m, land, warp 1,000x and 10,000x on the ground.
- **coast**, **storm**, **canyon** (their bookmarks): sit 10 s, take off, fly 30 s low and fast.
- **warp** (`slice.luau`): sit 10 s, warp 1,000x then 10,000x on the ground.

Windowed runs use a 1280 x 720 point window, which is **2560 x 1440 pixels** on the built-in Retina display
(`VEACH_SLICE_SIZE=1280x720`; the slice's default 2560 x 1440 point window is clamped to the screen and renders
3024 x 1834 pixels there, about 50% more pixels). *frame* is wall clock per frame, *CPU* the main thread's work (the
frame minus GPU waits and pacing), *GPU* the GPU's time for the last completed frame. A windowed run is paced to 60
frames a second at most: the simulation is a fixed 60 Hz without render interpolation, so more frames would repeat
images (VCH-194).

## Baseline and final, windowed at 2560 x 1440

Baseline → **final** (the baseline is the commit before this pass plus the benchmark harness, built and run the same way):

#### flight

| segment | frame ms avg / p99 / max | CPU ms avg / p99 | GPU ms avg / p99 | fps |
|---|---|---|---|---|
| ground_start | 77.3 / 225.9 / 227.1 → **19.1 / 27.3 / 210.9** | 76.9 / 225.5 → **6.5 / 27.3** | 18.3 / 26.2 → **20.6 / 30.0** | 13 → **52** |
| takeoff | 58.2 / 169.4 / 169.4 → **23.0 / 70.8 / 90.1** | 58.0 / 169.3 → **12.2 / 70.7** | 19.7 / 20.7 → **22.6 / 29.7** | 17 → **43** |
| low_flight | 275.3 / 1413.2 / 1864.6 → **27.1 / 107.2 / 244.0** | 275.3 / 1413.1 → **21.2 / 107.2** | 23.3 / 34.2 → **19.4 / 29.3** | 4 → **37** |
| climb | 34.4 / 140.1 / 242.2 → **21.5 / 33.8 / 125.3** | 25.5 / 140.1 → **6.5 / 16.1** | 17.7 / 29.1 → **20.3 / 33.3** | 29 → **47** |
| orbit_insert | 20.3 / 77.6 / 77.6 → **16.7 / 16.7 / 16.7** | 7.2 / 77.6 → **3.5 / 4.9** | 10.2 / 10.5 → **9.8 / 10.8** | 49 → **60** |
| orbit | 18.9 / 18.8 / 99.3 → **16.7 / 16.7 / 49.0** | 4.3 / 5.5 → **2.5 / 4.1** | 7.4 / 8.2 → **8.1 / 12.2** | 53 → **60** |
| orbit_warp_1000 | 19.0 / 29.6 / 63.5 → **16.7 / 16.7 / 30.2** | 5.2 / 29.5 → **2.2 / 3.8** | 7.4 / 8.7 → **8.2 / 12.3** | 53 → **60** |
| orbit_warp_10000 | 23.1 / 53.4 / 71.7 → **16.9 / 28.8 / 38.2** | 15.4 / 53.3 → **2.7 / 28.7** | 7.0 / 10.5 → **7.5 / 11.0** | 43 → **59** |
| descent | 59.4 / 642.3 / 1653.9 → **23.7 / 33.5 / 540.9** | 48.5 / 642.3 → **8.5 / 21.7** | 19.9 / 29.9 → **23.0 / 29.6** | 17 → **42** |
| landing | 130.5 / 622.9 / 816.5 → **24.2 / 33.5 / 86.6** | 130.3 / 622.9 → **19.2 / 26.1** | 21.0 / 26.4 → **24.1 / 29.3** | 8 → **41** |
| landed | 207.7 / 825.5 / 825.5 → **21.8 / 33.0 / 33.1** | 207.6 / 825.4 → **12.4 / 19.2** | 16.7 / 25.3 → **22.4 / 29.2** | 5 → **46** |
| ground_warp_1000 | 19.4 / 43.1 / 639.4 → **24.0 / 33.5 / 47.5** | 17.8 / 43.0 → **14.6 / 23.2** | 16.8 / 18.1 → **24.1 / 29.0** | 52 → **42** |
| ground_warp_10000 | 35.2 / 52.3 / 56.7 → **23.0 / 32.8 / 33.5** | 35.2 / 52.3 → **15.3 / 22.3** | 14.9 / 18.0 → **20.6 / 28.4** | 28 → **44** |
| all | 55.0 / 657.2 / 1864.6 → **22.4 / 70.9 / 540.9** | 47.2 / 657.1 → **10.3 / 70.9** | 16.1 / 29.6 → **19.4 / 30.0** | 18 → **45** |

#### coast

| segment | frame ms avg / p99 / max | CPU ms avg / p99 | GPU ms avg / p99 | fps |
|---|---|---|---|---|
| ground_start | 74.8 / 241.4 / 245.9 → **18.2 / 25.3 / 93.1** | 73.4 / 241.4 → **5.4 / 23.6** | 15.4 / 17.0 → **17.9 / 26.9** | 13 → **55** |
| takeoff | 52.5 / 163.2 / 163.2 → **20.4 / 39.0 / 58.0** | 51.7 / 163.1 → **10.6 / 39.0** | 17.4 / 18.1 → **20.2 / 21.8** | 19 → **49** |
| low_flight | 248.2 / 1127.7 / 1545.6 → **22.2 / 84.5 / 287.0** | 248.1 / 1127.7 → **13.6 / 84.5** | 20.1 / 33.0 → **19.5 / 25.8** | 4 → **45** |
| all | 174.8 / 1060.1 / 1545.6 → **21.0 / 74.5 / 287.0** | 174.2 / 1060.0 → **11.3 / 74.4** | 18.4 / 32.5 → **19.2 / 26.6** | 6 → **48** |

#### storm

| segment | frame ms avg / p99 / max | CPU ms avg / p99 | GPU ms avg / p99 | fps |
|---|---|---|---|---|
| ground_start | 61.1 / 208.7 / 209.6 → **19.1 / 25.2 / 195.0** | 60.3 / 208.6 → **6.3 / 11.6** | 16.6 / 69.5 → **20.2 / 27.2** | 16 → **52** |
| takeoff | 53.7 / 150.1 / 150.1 → **22.8 / 34.0 / 57.1** | 53.4 / 150.1 → **10.8 / 22.0** | 17.6 / 21.0 → **22.9 / 28.5** | 19 → **44** |
| low_flight | 238.5 / 897.0 / 1085.3 → **22.9 / 74.2 / 109.3** | 238.4 / 897.0 → **14.0 / 74.2** | 24.0 / 35.0 → **20.4 / 31.3** | 4 → **44** |
| all | 157.4 / 791.5 / 1085.3 → **21.9 / 68.9 / 195.0** | 157.0 / 791.5 → **11.8 / 68.9** | 20.8 / 34.1 → **20.5 / 31.3** | 6 → **46** |

#### canyon

| segment | frame ms avg / p99 / max | CPU ms avg / p99 | GPU ms avg / p99 | fps |
|---|---|---|---|---|
| ground_start | 102.5 / 243.3 / 273.3 → **17.1 / 16.7 / 223.2** | 100.5 / 243.3 → **5.1 / 6.6** | 11.1 / 20.3 → **9.7 / 10.5** | 10 → **58** |
| takeoff | 83.6 / 156.8 / 156.8 → **16.7 / 16.7 / 16.7** | 83.3 / 156.8 → **6.0 / 7.1** | 11.5 / 19.8 → **10.8 / 11.1** | 12 → **60** |
| low_flight | 777.4 / 7110.4 / 14951.0 → **27.3 / 406.5 / 1372.1** | 775.3 / 7110.4 → **17.2 / 406.5** | 14.1 / 24.8 → **10.2 / 17.9** | 1 → **37** |
| all | 561.1 / 6338.5 / 14951.0 → **24.1 / 307.2 / 1372.1** | 559.2 / 6338.5 → **13.4 / 307.2** | 13.2 / 24.8 → **10.1 / 12.8** | 2 → **42** |

The headless flight (frame-exact; streaming still waits for its jobs there, by design), baseline against final (the
baseline run's load was 5.4: a test from another checkout held one core):

| segment | frame ms avg / p99 / max | CPU ms avg / p99 | GPU ms avg / p99 | fps |
|---|---|---|---|---|
| ground_start | 60.7 / 275.0 / 320.0 → **46.4 / 233.0 / 486.3** | 57.1 / 274.9 → **41.0 / 233.0** | 21.5 / 32.8 → **18.9 / 24.1** | 16 → **22** |
| takeoff | 26.3 / 94.9 / 98.8 → **19.4 / 25.4 / 25.7** | 19.5 / 94.8 → **11.0 / 25.4** | 25.3 / 28.5 → **19.5 / 24.1** | 38 → **52** |
| low_flight | 133.5 / 804.6 / 1176.8 → **70.9 / 672.6 / 2668.8** | 133.4 / 804.6 → **69.6 / 672.5** | 23.3 / 32.8 → **24.1 / 39.1** | 7 → **14** |
| climb | 25.5 / 106.1 / 622.9 → **29.6 / 133.3 / 601.4** | 17.7 / 106.1 → **16.8 / 133.3** | 18.8 / 29.3 → **22.6 / 40.3** | 39 → **34** |
| orbit_insert | 12.1 / 96.5 / 99.0 → **14.8 / 102.7 / 106.0** | 6.7 / 96.5 → **6.0 / 102.7** | 10.2 / 10.4 → **12.7 / 15.2** | 83 → **68** |
| orbit | 7.2 / 8.9 / 123.3 → **8.7 / 10.7 / 152.6** | 3.4 / 5.1 → **2.6 / 3.4** | 6.9 / 7.3 → **8.4 / 9.3** | 139 → **115** |
| orbit_warp_1000 | 7.4 / 28.6 / 86.3 → **8.9 / 9.9 / 98.2** | 4.6 / 28.5 → **2.4 / 3.0** | 6.9 / 9.9 → **8.7 / 13.1** | 134 → **113** |
| orbit_warp_10000 | 16.3 / 55.7 / 140.6 → **15.1 / 102.7 / 209.1** | 15.9 / 55.7 → **10.0 / 102.6** | 6.8 / 9.6 → **9.4 / 23.4** | 61 → **66** |
| descent | 43.7 / 460.7 / 2169.1 → **34.3 / 173.8 / 2132.5** | 33.8 / 460.7 → **20.2 / 173.8** | 20.2 / 32.8 → **23.8 / 34.8** | 23 → **29** |
| landing | 31.5 / 285.1 / 567.3 → **27.0 / 41.5 / 69.6** | 26.5 / 285.1 → **10.5 / 41.5** | 23.5 / 28.3 → **27.0 / 38.2** | 32 → **37** |
| landed | 20.0 / 21.6 / 22.1 → **21.9 / 27.8 / 29.0** | 15.0 / 16.0 → **7.2 / 9.9** | 20.1 / 21.2 → **22.6 / 29.6** | 50 → **46** |
| ground_warp_1000 | 20.8 / 39.4 / 43.6 → **23.5 / 28.7 / 29.5** | 17.0 / 39.4 → **7.1 / 10.0** | 21.0 / 23.2 → **23.6 / 28.9** | 48 → **43** |
| ground_warp_10000 | 36.5 / 64.5 / 69.0 → **24.3 / 56.9 / 73.3** | 36.5 / 64.5 → **13.3 / 38.3** | 15.6 / 21.9 → **23.3 / 35.5** | 27 → **41** |
| all | 48.3 / 513.2 / 2169.1 → **34.9 / 210.2 / 2668.8** | 42.9 / 513.1 → **24.3 / 210.2** | 18.9 / 31.2 → **21.7 / 38.2** | 21 → **29** |

GPU passes at the ground start, windowed 2560 x 1440, median of 120 frames (`VEACH_GPU_TIMINGS=120,500`):

| pass | baseline ms | final ms |
|---|---:|---:|
| shade | 4.22 | 4.22 |
| visibility | 3.27 | 3.28 |
| clouds: march | 2.85 | 2.84 |
| clouds: shadow map | 1.57 | 0.76 (every other frame) |
| mesh blend | 1.16 | 1.17 |
| shadow 3: casters | 1.11 | kept (redrawn every fourth frame) |
| contact shadows | 0.52 | 0.52 |
| taa | 0.49 | 0.48 |
| shadow 2: casters | 0.28 | 0.44 (drawn whole every other frame) |
| sky occlusion, AO traces | 0.82 | 0.82 |
| **total** | **21.2** | **19.7** (run to run: 19.7 to 21.6) |

## What each fix bought

| commit | fix | measured |
|---|---|---|
| perf(slice) | the benchmark and per-frame times | |
| perf(jobs) | job priorities; a waiting thread runs only its own priority or above | the main thread had spent 40 to 70% of low flight inside other systems' streaming jobs picked up while waiting on its own loops |
| perf(terrain) | background classification ahead of the viewer, incremental restriction, unchanged selections reused, no chunk-job waits windowed, collider prefetch | low flight headless 133 -> 88 ms CPU; windowed, update_colliders 50% -> 5% of the main thread |
| perf(clouds) | weather maps on background jobs | ground warp 10,000x headless 36.5 -> 14.7 ms CPU |
| perf(ocean) | sea mask hashed once, stale shore bakes not waited on | 1.5 ms a frame on the ground; 20% of the main thread in low flight |
| perf(scatter) | batches merged per model over 256 m squares; per-model work once a frame in the renderer | 20,410 -> 2,194 batches at the ground start (same 151k GPU records); 6 to 9 ms of renderer CPU in forests |
| perf(engine) | precise pacing; at most four steps a frame | orbit 18.7 -> 16.7 ms (53 -> 60 fps) at 3 ms CPU |
| perf(render) | cloud shadow map every other frame; far cascades kept a few frames while the scene moves | GPU 21.2 -> 19.7 ms at the ground start |
| perf(slice) | the camera's spring arm reused at rest | 11% of the main thread on the ground |
| perf(terrain) | windowed selections defer unclassified splits; per-chunk collider prefetch from three times the probe height | canyon low flight CPU 43 -> 16 ms average, worst frame 6.8 s -> 1.2 s; coast 25.5 -> 13.8 ms |

Images: the ground start at frame 600, headless, baseline against final, FLIP mean 0.0033 (the readout's numbers and
the trees' sway phase rounding; no visible change). Goldens are unchanged (fast and `full` sets pass).

## Where it stands

- **Orbit and space: 60 fps, steady** (frame 16.7 ms, p99 16.7, CPU 2 to 3 ms, GPU 8 to 12 ms); headless it runs at
  113 to 115 fps. Warp in orbit holds 59 to 60.
- **On the ground and in the air below the clouds: GPU-bound at 19 to 25 ms** (40 to 52 fps). The CPU is 5 to 15 ms
  there now (it was 15 to 60). The steady-60 floor is not met on the GPU: see the review packet in the report and
  VCH-195.
- **Low fast flight: 37 to 45 fps with hitches**: p99 75 to 107 ms in the flight, coast and storm runs; the canyon
  keeps a long tail (p99 400 ms, worst 1.4 s) from canonical LOD0 collider meshing near canyon walls, where one chunk
  samples in 30 to 70 ms (VCH-122).
- **Hitches left**: the first frames at the ground start (0.6 s and 0.2 s once loaded: the first colliders under the
  craft, and procedural models generated on the main thread when the scatter first needs them, VCH-196); two 0.5 s
  frames late in the descent, near the ground (not profiled yet); canyon collider bursts. Warp holds: 10,000x in orbit
  is 59 fps (it was 43, p99 53 ms), on the ground 44 fps (it was 28); the weather maps no longer stall it. The
  ground-warp rows at 1,000x show a lower GPU time in the baseline (16.8 against 24.1 ms): its slower run had less
  of the landing site's terrain and scatter streamed in when it warped.

## Next biggest costs

1. GPU on the ground (VCH-195): shade 4.2 ms, visibility 3.3, the clouds' march 2.8, mesh blend 1.2, contact shadows
   0.5 at 2560 x 1440. Exact wins left: mesh blend restricted to tiles holding a seam, the clouds' march every other
   frame with reprojection. Trades for the owner: render scale with temporal upsampling, cloud quality, fewer cascades.
2. Canonical collider meshing near steep ground (VCH-122): pipeline it over the two-tick install delay, reuse the
   drawn LOD0 chunks, cheaper LOD0 sampling of the eroded field.
3. The scene renderer still writes two records per scattered instance and rebuilds headers per batch every frame
   (VCH-191); headless low flight, which waits for its streaming, is 70 ms a frame.
4. 90 to 120 fps needs render interpolation of the fixed 60 Hz simulation (VCH-194) before any frame budget matters.

## Collisions with the scatter (VCH-199)

From VCH-199 on, the craft and the pilot collide with trunks, boulders and large rocks
([ADR 0128](../../../adr/0128-scatter-colliders-follow-the-simulated-bodies.md)): each fixed step in the surface
scene, `ScatterBodies::update_colliders` finds the `collides` instances within 30 m of each body's path over the next
second, places the cells it needs that the stream has not, and adds or removes static bodies. The slice times the
call itself (wall clock, statistics only) and logs it at each benchmark phase (`scatter colliders: ...`).

The `flight` route, release, headless, 2026-11-29, **under a load of 42 from other engineers' builds** (bench.sh
waited its 1,800 s and ran anyway): the frame table of that run is not comparable with the tables above, so it is
not repeated here, and no on/off frame comparison was taken (`VEACH_SLICE_SCATTER_COLLISION=0` turns the colliders
off for one on an idle machine).

| What | Measured |
|---|---|
| `update_colliders` per fixed step, steady (ground, low flight at 80 m, descent, landing) | 0.11 ms on average (6,966 steps) |
| Its first call at the ground start | 1.28 s: 8 cells placed on the spot and the first models of the trees and rocks generated (VCH-196's hitch, moved into the first step) |
| Colliders at once | up to 18 |

So the steady cost is about 0.7 % of a 16.7 ms frame; the hitch is the first step's, where the loading screen
work puts it. Physics with the extra static bodies is in the step's physics time and was not separated.

## Round 2: the owner's Retina window (VCH-195, VCH-194)

Date: 2026-11-30. The owner, after playtesting on the MacBook (release, windowed, dynamic render scale): "about 40-50
FPS, not 60, even at 50%", near dense forest and meadows; the canyon holds 60. Decision record for the pacing and
blending: [ADR 0139](../../../adr/0139-render-interpolation-and-display-paced-frames.md).

**Every number in this section was taken on a loaded machine** (four to five other agents building and running GPU
tests; `bench.sh` loads of 4 to 43). They show where the time goes and the relative size of each fix, not the frame
rate the owner will see. The final tables come from one idle-machine run of the measurement script (main before the
branch against the branch, every scene and configuration below), to be added here.

### What the owner sees (the first baseline, load 4 to 10)

The default `veach-slice --window` on the built-in display is a 2560 x 1440 point window clamped to the screen:
**3024 x 1834 pixels**. `RenderScale` caps it at 75% (1.5 pixels per point) and dynamic resolution's floor is 50%.

| view | fps | frame ms | CPU ms | waiting on the GPU ms | GPU ms | render scale |
|---|---:|---:|---:|---:|---:|---:|
| meadow (`foliage_meadow.luau`) | 41.6 | 24.0 | 6.5 | 17.5 | 24.2 | 50% (the floor) the whole run |
| forest (`foliage_forest.luau`) | 47.0 | 21.3 | 10.4 | 9.5 | 21.4 | 50% the whole run |

GPU-bound, with the controller sitting at its floor: the floor, not the cap or the controller's speed, is the limit
(from 75% it reaches 50% in about 0.7 s, four steps of 11 frames). The drawable is the full 3024 x 1834, the CPU is a
quarter to half of the frame, and the frame time is the GPU's. At 50% of 3024 x 1834 (1512 x 917) a third of the
frame did not depend on the scale at all (medians over 240 frames, meadow):

| fixed cost | ms a frame | why |
|---|---:|---|
| far shadow cascades (2 and 3) | about 6 (13 ms on the frames cascade 3 was drawn) | redrawn every other and every fourth frame: any instance batch made the scene "not still" |
| the clouds' shadow map | 1.6 to 3.9 | 3.3 ms per map at any scale, every other frame |
| the ocean's passes | about 1.9 | run whenever the mask has water within the rings' reach (here 30 km), seen or not |
| after the upsample (TAA, sharpen, display, bloom, metering) | about 1.7 | output resolution |

### Fixes

| commit | fix | measured (loaded machine, per-pass) |
|---|---|---|
| perf(render): the ocean's passes run only when water is in view | a GPU gate tests this frame's depth against the water's shell; the passes dispatch indirectly | meadow and forest: ocean 1.9 → 0.04 ms (the test); the coast and orbit draw the sea as before, images unchanged |
| perf(render): far shadow cascades kept while nothing they draw changed | cascades drawn without the wind stay cached while the batches, the camera (2% of the split) and the CPU's shapes in their reach hold | meadow, headless: cascades 2 + 3 from about 21 to 0.8 ms a frame; windowed, while terrain still streams, 6 → 2.5 |
| perf(clouds): the shadow map drawn a strip a frame | an eighth of the map a frame into a back map, swapped when whole | 1.6 to 3.9 → 0.5 to 0.6 ms, every frame the same |
| feat(runtime): render interpolation (VCH-194) | frames blend between the last two steps, paced to whole display refreshes | orbit at 50%: 110 fps, 468 of 600 frames at 8.3 ms |
| fix(engine): a faster pace is tried only after a hold | no flip-flopping between 120 and 60 | orbit at 75% (GPU 8 ms): an even 60, 564 of 600 frames at 16.7 ms |
| perf(slice): dynamic resolution aims at 15 ms | a tenth of headroom under the 60 Hz frame | |

At the owner's size, under load: the meadow's GPU frame went from 26.1 to 21.7 ms at the 50% floor, the forest's from
23.3 to 20.5, the ground start's from 17.3 to 14.7 (the scale then rose above the floor, 55%), the orbit's from 12.7 to
8.0 ms (75%). Images: headless at frame 600, before against after, mean FLIP 0.006 (meadow), 0.009 (forest), 0.005
(coast; only the readout's numbers above 0.5); the goldens touched (shadows, TAA, twilight, the flight helmet) pass.

### Where it stands, and what is left

- **The meadow and forest do not hold 60 at the 50% floor yet.** What is left at 50% (meadow, means): the visibility
  pass 4.7 ms (the grass cards, being replaced by GPU blades in another branch), shading 3.0, TAA and the output passes
  1.7, instance batches 0.9, shadow cascades 0 and 1 1.3, mesh blend 0.75, the clouds' march 0.7, the shadow culls 1.0.
- **A lower floor:** at a fixed 40% the meadow measured 16.9 ms and the forest 14.3 (loaded). By eye the grass turns
  blotchy and the crowns' edges soft ([50%](floor_forest_50.jpg), [40%](floor_forest_40.jpg)); not changed. With the
  grass replaced the 50% floor may hold on its own; decide after measuring that.
- **90 to 120:** orbit reaches 120 at 50% (GPU 7.0 ms) and holds an even 60 at 75% (8.0 ms: just over a 120 Hz
  frame). On the ground the GPU is 15 to 22 ms: 60 is the ceiling until it halves.
- Far cascades while moving: still redrawn whole every other and fourth frame (13 ms spikes in the forest); drawing
  them a part a frame into a second layer is the next fix (VCH-214). The empty render pass of the ocean surface with the
  gate closed still loads and stores its targets (0.2 to 0.3 ms at 50%).

### Round 2 final: idle machine (2026-11-30)

An exclusive window: no other agents, no builds; `bench.sh` loads 3.7 to 11 (the runs themselves and the desktop; the
limit was raised to 6, the idle machine's floor being 4 to 5). Windowed `veach-slice`, 1200 frames (canyon and orbit
1500), the last 600 measured: 10 to 20 s after the loading screen, while the ground and the scatter still stream in
around a standing camera. **Base** is main before the branch (b64742a); **final** is main with the branch merged
(b1b8c1f), which also brought the GPU grass blades (ADR 0140) and the canyon walls (ADR 0142). No prefix: the owner's
default window, 3024 x 1834 pixels; `q_`: 2560 x 1440. `dyn` is the slice's dynamic resolution, `50`/`75` a fixed scale.
Scenes: `fmeadow` and `fforest` are the foliage bookmarks (the meadow, turned to the forest, no HUD), `smeadow` the
meadow bookmark with its HUD, `start` the default ground start, `canyon`, `coast`, `orbit`. One command ran it all
(`measure.sh`: every scene and configuration with each build, then this table); the loads are before/after each run,
base's then final's.

| scene | output | fps | frame ms avg / p99 / sd | CPU ms avg / p99 | GPU ms avg / p99 | scale | load |
|---|---|---|---|---|---|---|---|
| canyon_75 | 3024x1834 | 60 -> **59** | 16.7 / 16.8 / 0.8 -> **17.0 / 24.1 / 1.3** | 8.6 / 13.8 -> **10.0 / 13.2** | 12.9 / 15.0 -> **17.2 / 20.1** | 0.75 -> 0.75 | 5.46/6.16, 5.72/9.60 |
| canyon_dyn | 3024x1834 | 60 -> **60** | 16.7 / 16.8 / 0.8 -> **16.7 / 17.0 / 0.1** | 9.3 / 14.2 -> **9.7 / 13.0** | 13.1 / 14.4 -> **13.5 / 17.8** | 0.75 -> 0.57 | 5.84/8.77, 5.71/8.32 |
| coast_dyn | 3024x1834 | 60 -> **59** | 16.7 / 16.8 / 0.8 -> **16.9 / 18.4 / 1.2** | 7.4 / 10.9 -> **14.6 / 18.3** | 14.2 / 16.9 -> **12.9 / 14.5** | 0.56 -> 0.55 | 5.30/8.26, 5.49/9.01 |
| fforest_50 | 3024x1834 | 46 -> **60** | 21.8 / 33.5 / 5.2 -> **16.7 / 17.2 / 0.1** | 8.5 / 16.9 -> **7.1 / 9.6** | 22.0 / 32.3 -> **12.2 / 16.4** | 0.50 -> 0.50 | 5.66/7.07, 5.28/7.14 |
| fforest_75 | 3024x1834 | 37 -> **45** | 27.2 / 34.2 / 4.2 -> **22.2 / 33.5 / 5.3** | 7.5 / 13.1 -> **8.5 / 13.7** | 27.5 / 36.8 -> **22.7 / 32.8** | 0.75 -> 0.75 | 5.50/5.21, 5.68/6.05 |
| fforest_dyn | 3024x1834 | 45 -> **60** | 22.0 / 33.2 / 5.0 -> **16.7 / 16.8 / 0.1** | 12.5 / 20.1 -> **7.4 / 9.8** | 22.2 / 29.9 -> **13.4 / 22.5** | 0.50 -> 0.52 | 4.78/7.39, 5.88/7.01 |
| fmeadow_50 | 3024x1834 | 45 -> **54** | 22.5 / 33.6 / 5.8 -> **18.7 / 31.9 / 3.8** | 9.6 / 18.8 -> **8.5 / 13.3** | 22.6 / 31.5 -> **19.1 / 29.3** | 0.50 -> 0.50 | 5.01/6.20, 5.05/7.56 |
| fmeadow_75 | 3024x1834 | 36 -> **40** | 28.1 / 41.7 / 5.3 -> **25.0 / 37.3 / 5.6** | 9.7 / 19.7 -> **10.0 / 14.8** | 28.3 / 38.4 -> **25.4 / 36.1** | 0.75 -> 0.75 | 5.39/7.11, 5.98/7.54 |
| fmeadow_dyn | 3024x1834 | 46 -> **52** | 21.9 / 33.5 / 5.7 -> **19.3 / 33.3 / 4.5** | 8.2 / 16.0 -> **9.4 / 13.8** | 22.0 / 30.9 -> **19.6 / 31.2** | 0.50 -> 0.50 | 4.14/5.01, 5.79/6.35 |
| orbit_50 | 3024x1834 | 60 -> **120** | 16.7 / 16.7 / 0.0 -> **8.3 / 8.4 / 0.0** | 2.7 / 4.0 -> **1.7 / 2.7** | 8.3 / 12.3 -> **5.9 / 6.3** | 0.50 -> 0.50 | 4.64/3.67, 5.20/5.60 |
| orbit_dyn | 3024x1834 | 60 -> **120** | 16.7 / 16.7 / 0.1 -> **8.3 / 8.4 / 0.0** | 2.6 / 3.8 -> **1.7 / 2.9** | 8.9 / 12.3 -> **7.2 / 7.5** | 0.75 -> 0.75 | 5.64/4.64, 5.58/5.20 |
| q_canyon_dyn | 2560x1440 | 60 -> **58** | 16.7 / 16.7 / 0.1 -> **17.4 / 26.2 / 2.2** | 8.3 / 13.7 -> **12.2 / 17.6** | 8.4 / 9.2 -> **13.6 / 17.0** | 0.75 -> 0.74 | 5.50/8.87, 5.40/11.29 |
| q_fforest_dyn | 2560x1440 | 55 -> **60** | 18.1 / 31.5 / 3.3 -> **16.7 / 17.0 / 0.1** | 7.3 / 11.4 -> **7.3 / 10.0** | 18.2 / 27.1 -> **13.0 / 22.3** | 0.50 -> 0.65 | 5.54/6.39, 5.73/6.02 |
| q_fmeadow_75 | 2560x1440 | 41 -> **49** | 24.3 / 41.5 / 6.6 -> **20.2 / 33.3 / 5.1** | 7.9 / 13.5 -> **8.4 / 11.9** | 24.3 / 37.5 -> **20.5 / 31.2** | 0.75 -> 0.75 | 4.04/6.86, 5.70/6.40 |
| q_fmeadow_dyn | 2560x1440 | 50 -> **57** | 19.9 / 33.3 / 5.1 -> **17.5 / 24.9 / 2.1** | 7.2 / 11.4 -> **8.6 / 12.8** | 19.9 / 31.8 -> **17.1 / 25.9** | 0.50 -> 0.50 | 3.67/4.04, 5.60/6.97 |
| q_start_dyn | 2560x1440 | 60 -> **60** | 16.8 / 18.1 / 1.0 -> **16.7 / 16.8 / 0.8** | 8.7 / 12.6 -> **9.4 / 13.9** | 14.6 / 17.5 -> **13.7 / 17.7** | 0.58 -> 0.74 | 5.71/10.14, 5.48/6.01 |
| smeadow_dyn | 3024x1834 | 43 -> **53** | 23.3 / 39.9 / 6.2 -> **18.8 / 31.2 / 3.6** | 8.1 / 15.9 -> **8.3 / 12.5** | 23.5 / 35.7 -> **19.1 / 29.3** | 0.50 -> 0.50 | 5.60/4.78, 5.51/8.43 |
| start_50 | 3024x1834 | 57 -> **57** | 17.5 / 25.4 / 2.5 -> **17.6 / 26.3 / 2.5** | 10.5 / 15.3 -> **11.5 / 16.9** | 17.2 / 19.3 -> **14.9 / 20.2** | 0.50 -> 0.50 | 5.84/8.73, 5.86/7.91 |
| start_75 | 3024x1834 | 48 -> **49** | 20.6 / 25.3 / 3.9 -> **20.5 / 25.1 / 3.6** | 8.4 / 15.7 -> **11.1 / 16.6** | 20.6 / 24.5 -> **20.6 / 25.2** | 0.75 -> 0.75 | 5.93/7.38, 5.89/8.65 |
| start_dyn | 3024x1834 | 54 -> **58** | 18.5 / 26.6 / 3.5 -> **17.3 / 25.9 / 2.1** | 12.0 / 17.8 -> **11.5 / 16.6** | 15.2 / 17.4 -> **15.4 / 20.9** | 0.50 -> 0.50 | 5.21/8.65, 5.59/7.17 |

GPU and frame are averages and 99th percentiles over the 600 frames; sd is the frame time's spread (0.0 to 0.1: every
frame on time).

- **The forest holds an even 60 at the owner's window** (45 → 60 fps, p99 33.2 → 16.8 ms, GPU 22.2 → 13.4 ms at 50 to
  52%), and at 2560 x 1440 (55 → 60, the scale rising to 65%).
- **Orbit runs at 120** on the 120 Hz display (60 → 120 fps, every frame 8.3 ms), at 75% and at 50%.
- **The meadow gains 6 to 10 fps but misses 60 while it streams** (46 → 52 dynamic, 43 → 53 with the HUD; GPU 22 → 19
  ms at the 50% floor). Each new cell or terrain chunk near the camera invalidates the far shadow cascades, which are
  redrawn whole (cascade 3 alone 13 ms on its frames): 3.9 to 4.6 ms a frame on average. **Once streaming settles
  (frames 2000 to 2240, 33 s in) the meadow holds an even 60**: 46 → 60 fps, frame p99 33.3 → 16.7, GPU 21.8 → 13.2
  ms at 50% (far cascades 0.25 ms a frame, the grass's visibility pass 3.75, shading 2.3).
- The ground start reaches 58 (from 54); the canyon and the coast were already 60 and stay so (the canyon's GPU rises
  12.9 → 17.2 ms at 75% with ADR 0142's walls; dynamic resolution takes it to 57%).
- CPU per frame stays 7 to 12 ms on the ground: the GPU is the limit everywhere.

One fix round in the same window, on the meadow's biggest remaining cost (the far cascades while streaming) and the
grass's ground albedo: far cascades now redraw only for changes over them (records matched by entity, batches tracked
by key, the grass's per-frame GrassFrame handle not counted as shape), and the ground map and its albedo are kept
while nothing over them changes (0.56 → 0.20 ms). In the streaming window the meadow measured 48 to 55 fps across runs
both before and after (the streaming's timing varies more than the change); its far cascades' mean fell from 4.6 to
3.6 ms. Drawing the far cascades a part a frame (VCH-214) is what removes the rest.

| fix round (the branch's last two commits), owner's window | fps | frame ms avg / p99 | GPU ms avg / p99 | load |
|---|---:|---|---|---|
| meadow, dynamic, streaming (frames 600 to 1200) | 48 | 21.0 / 33.4 | 20.8 / 32.8 | 5.7 / 8.3 |
| meadow with the HUD, dynamic | 51 | 19.4 / 32.7 | 19.8 / 29.9 | 5.9 / 8.2 |
| forest, dynamic | 59 | 16.9 / 23.5 | 15.0 / 24.3 | 5.6 / 8.9 |
| meadow, settled (frames 2000 to 2400) | 60 | 16.7 / 16.7 | 13.2 / 23.8 | 5.6 / 6.4 |
| meadow at 2560 x 1440, dynamic | 58 | 17.3 / 25.2 | 16.3 / 26.2 | 5.5 / 6.5 |

## Far shadow cascades a strip a frame (VCH-214)

Date: 2026-11-30. Decision record: [ADR 0144](../../../adr/0144-far-shadow-cascades-drawn-a-strip-a-frame.md). After
round 2, a kept far cascade was still redrawn whole within one to three frames of any change over it: 5 to 7 ms of GPU
for the third cascade and 11 to 15 ms for the last in the slice's forest and meadow (2048², every LOD 0 tree around
the camera lands in the last map too), and whole again when render space moved a cell or the camera moved or turned
past the map's margin. Now a changed cascade stays in use while its next map is drawn a strip a frame into a second
layer (16 strips for the third, 24 for the last, cut by an earlier cycle's GPU time per strip so each costs about the
same), the two cascades take turns a frame each, the held fit is placed where the slice will be, and kept maps follow
render space to the next cell. Only a map that no longer covers the slice is redrawn whole.

**Measured on a loaded machine** (other engineers building and running GPU tests; `bench.sh` loads 14 to 26), release,
Metal, per-frame pass times from `VEACH_GPU_PASS_CSV`. "Far casters" is the sum of the casters passes of cascades 2
and 3 (both phases) per frame. Main (732719b) against the branch, run back to back:

| scene | far casters ms, mean / p99 / worst | frames over 2 ms | GPU passes ms, mean / p99 | load before / after |
|---|---|---|---|---|
| forest low flight (`foliage_forest.luau`, `VEACH_SLICE_BENCH=low`, headless, the 1,800 frames at 80 m and 100 m/s), main | 5.14 / 18.3 / 22.8 | 1,159 of 1,596 | 43.2 / 71.4 | 14.5 / 23.3 |
| the same, branch | **0.80 / 1.85 / 2.58** | **6 of 1,615** | 37.5 / 53.3 | 15.4 / 23.7 |
| meadow while it streams (`foliage_meadow.luau`, the owner's window, frames 800 to 1,500), main | 0.62 / 11.6 / 12.4 | 44 of 613 | 14.8 / 27.1 | 20.0 / 26.0 |
| the same, branch | **0.76 / 1.63 / 2.14** | **1 of 525** | 16.2 / 23.1 | 23.7 / 22.5 |

- The worst frames go from a whole map (12 to 23 ms, both cascades on one frame in flight) to one strip (0.4 to
  1.5 ms); the frames still just over 2 ms are a strip of each cascade on one frame (when one is short of time) or
  another engineer's GPU work slowing every pass of that frame. The ADR's target (no frame over 2 ms) holds on
  frames the contention left alone (a filter on the other passes' time: worst 2.07 ms in flight, 2.14 in the meadow).
- In the streaming meadow the mean rises slightly (0.62 → 0.76 ms): a scene that keeps changing keeps cycling,
  an even cost instead of nothing on most frames and 12 ms on some. In flight the mean falls 5.1 → 0.8 ms.
- No whole redraw after the first two frames in the flight (`VEACH_SHADOW_LOG=1`): render space moving a cell no
  longer drops the kept maps, and no strip cycle fell short of the kept map's margin at 100 m/s.
- Cutting strips by meshlets drawn left one strip per cycle at 2 to 2.5 times the others (the LOD 0 trees around the
  camera cost more per meshlet); cutting by the strips' GPU time evens them out.

The same frame of the low flight, main and branch (frame 1,500, headless): the far cascades' shadows under the trees
and on the clearing are the same; the error map is a mean FLIP of 0.022, along canopy shadow edges where the two maps
were drawn on different frames (the branch's is a cycle older) and on a texel grid anchored at another cell.

![Main](vch214_flight_before.jpg)
![Branch](vch214_flight_after.jpg)

`shadows.AC12` checks that a map built from strips shadows exactly as a whole redraw of the same scene does (the
image within one level of 255).

Left: the ocean surface's render pass still runs (its targets' load and store, 0.2 to 0.3 ms) when its GPU gate is
closed; skipping it needs the gate's answer on the CPU, a frame or more late, which would drop the water on the frames
it comes into view.
