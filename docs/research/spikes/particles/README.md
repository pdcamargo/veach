# Particles: findings (VCH-174)

What the particle system ([spec](../../../specs/particles/spec.md), [ADR 0117](../../../adr/0117-particles.md),
[guide](../../../guides/particles.md)) looks like and costs. Screenshots from the lab (960 x 540, debug build) and the
slice's autopilot demo at s = 0.01 (2560 x 1440, release), on the M5 Max.

## The demos

| | |
|---|---|
| ![](01_lab_dust_and_ash.png) | **Dust and ash** (`particles_puffs.luau`): a lit dust plume (alpha, sorted, soft against the ground, shadowed) and a dark ash plume, both drifting in a steady push. Also the golden `particles_puffs` (particles.AC6). |
| ![](02_lab_dig_debris_and_sparks.png) | **Digging** (`particles_sparks.luau`): a burst a second at the dig: clods that bounce off the depth buffer, a dust puff, additive sparks streaked along their motion. |
| ![](03_lab_rain.png) | **Rain** (`particles_rain.luau`): a wrap box ahead of the camera (`axes = "up"`), 18,000 drops/s at a 7 m/s terminal speed, streaks 0.03 s long, killed by the depth buffer. |
| ![](04_lab_snow.png) | **Snow** (`particles_snow.luau`): flakes the drag holds at 1.2 m/s while swirls and a push move them. |
| ![](05_lab_spray.png) | **Spray** (`particles_spray.luau`): droplets thrown up and falling back, and a mist the push carries; the seam the ocean will drive (VCH-155 phase 4). |
| ![](06_slice_entry_streaks_and_exhaust_trail.png) | **Entry** (slice, about 4 km up at about 400 m/s): speed streaks hanging in the air around the camera, their rate from the dynamic pressure; the exhaust's trail left above the braking craft (births spread along its path). |
| ![](07_slice_exhaust_hover.png) | **Exhaust** (slice, hovering at 50 m): opposite the commanded acceleration, as strong as the thrust, additive and emissive. |
| ![](08_slice_dig_debris_dust_sparks.png) | **The dig** (slice): every brush op throws debris, dust and sparks from the hole. |
| ![](09_slice_weather_rain.png) | **Weather** (slice, `VEACH_SLICE_WEATHER=rain:6`): `WeatherParticles` on the camera turns the precipitation into rain; with the real weather the landing site is clear. |

## Cost

GPU ms at 2560 x 1440 on the M5 Max, release, `VEACH_GPU_TIMINGS=120,300` (the median of 120 frames after 300) through
`tools/scripts/bench.sh`, scripts `particles_bench_{10k,100k,1m}.luau`: two emitters of N particles each in a
40 x 16 x 40 m wrap box in front of the camera, the passes of each summed.

| Particles per emitter | Lit, sorted, colliding (alpha) | of which: update / sort / draw | Additive streaks | of which: update / draw | Load (1 min) |
|---|---|---|---|---|---|
| 10k | 0.13 ms | 0.03 / 0.01 / 0.08 | 0.10 ms | 0.03 / 0.06 | 3.8 |
| 100k | 0.80 ms | 0.18 / 0.05 / 0.55 | 0.63 ms | 0.17 / 0.44 | 8.4 |
| 1M | 6.84 ms | 1.39 / 0.39 / 5.04 | 5.49 ms | 1.25 / 4.22 | 14.4 |

The 10k run had the machine nearly to itself; the 100k and 1M runs were taken while other engineers built and tested
(load 8 and 14): those numbers are approximate, and VCH-170's clean pass should repeat them. The begin, spawn and
finish passes cost 0.01 to 0.02 ms an emitter at every count.

The bench box is deliberately dense (1M particles of 10 cm in 40 x 16 x 40 m in front of the camera fill the screen
many times over): the draw is fill-bound, a lit particle's update about 1.4 ns. A real effect of 100k (rain around the
camera, `particles_rain.luau`: at most 47,000 alive) covers far less of the screen.

## Notes

- The update kernel (simulation, collision, lighting, compaction) dominates; lighting is once per particle, not per
  vertex or pixel. The draw is overdraw-bound: big soft particles cost per pixel, small ones per particle.
- Every emitter runs its few passes even when small: dozens of emitters are cheap, hundreds would want shared pools.
- The counting sort keeps no order inside a depth bucket (0.3 % of depth wide): two runs of the golden differ by a mean
  FLIP of 0.0004.
- Exhaust and speed streaks are visual only: the slice's landing and dig hashes are the committed ones with and without
  rain (`[slice.AC5] [slice.AC6]`).
