# Weather on the ground and in the storm (VCH-187, VCH-189, VCH-202)

Date: 2026-11-30. Decisions: [ADR 0145](../../../adr/0145-weather-on-the-ground-and-in-the-storm.md). Specs:
[surface weather](../../../specs/surface-weather/spec.md), [clouds](../../../specs/clouds/spec.md) (`clouds.AC14` to
`clouds.AC16`).

All shots: the slice at s = 0.1, 2560 x 1440 at a render scale of 75 %, release, Metal, headless, the owner's scanned
terrain layers (`VEACH_LOCAL_ASSETS`), halved here. "Before" is the same build with the new effects turned off
(`SurfaceWeather.enabled = false`, `Clouds.rain_haze = 0`, `StormLightning.enabled = false`); the storm base's pair is
the build before and after that change. The craft is still the placeholder box.

## What it showed

- **Wet ground reads at once.** Forced rain at the default start (`rain_*`): the ground darkens, saturates and takes a
  sheen in about five seconds of F3 (`WeatherOverride.ground_speed` 120), puddles gather on the level stretches over
  the next half minute. A first version put puddles on slopes up to 17 degrees (the hillside was covered in pale
  sheets); water now stands only within about 5 degrees of level. Porous ground first went to a roughness of 0.35 and
  the crests of the hills glinted white at grazing angles; porous surfaces now stop at 0.6 (the water soaks in) and
  only smooth ones and the puddles turn glossy.
- **Wet grass went grey.** Thin sheets took the same gloss and every blade reflected the overcast; they now keep most of
  their roughness and only darken a little (`meadow_*`).
- **Snow builds in seconds when forced** (`snow_7s`, `snow_15s`, `snow_30s`): F3's snow (1.5 mm/h, 120 times faster)
  whitens the level ground within seven seconds and the slopes over the next ones; under the trees the ground stays
  bare (the sky occlusion's height map).
- **Distant hills fade into the rain** (`thunderstorm_*`): under a forced thunderstorm (16 mm/h) the ridges a few km
  away go grey, with the rain's haze off they stand sharp against the sky. A first try at scud under the storm base
  drew blocks of fog at the camera's height at s = 0.1 (its band reached the ground); it is out.
- **The storm base was grey because the rain shafts closed it.** Looking up at the storm bookmark
  (`storm_base_before`), the shafts' extinction (scaled by 1 / s_a, so 10 times thicker at s = 0.1) made a solid grey
  wall; with the haze carrying the visibility and the shafts at 1 / sqrt(s_a), the base shows darker and lighter
  patches (`storm_base_after`).
- **Lightning is hidden by the rain it falls in**, as it should be mostly; drawn at full extinction it vanished
  entirely 3 km away in 16 mm/h. The channel now shows through a share of the cloud and rain (its glow), and the
  flash lights the scene visibly in a daytime storm (`lightning`: two strokes on the ridge 5 km away).
- **Splashes**: a `surface` emitter around a chase camera keeps a few percent of its tries (most rays from a camera 10
  m up do not land in the box); at the storm bookmark about 1,200 droplets live at once. They are small at chase
  distance; the rings on the puddles and the darkening carry most of the rain on the ground.
- **The rings seen above storm cells** (`storm_from_40km`) are not solved: they are not in the cover (the debug view
  shows clean blobs), nor the far layer's relief shading, nor the anvils' erosion (each turned off on its own, the
  rings stayed). VCH-221.

## Stability

Consecutive frames of a still camera on wet ground with puddles and rings (8 frames, the ground and sky band), mean
and 99th percentile of the luminance difference (0 to 255):

| | 50 % | 75 % |
|---|---|---|
| dry | 0.19 to 0.34, p99 2.3 to 3.9 | 0.26 to 0.33, p99 2.0 to 2.5 |
| wet, puddles, rings (8 mm/h) | 0.15 to 0.25, p99 2.1 to 3.0 | 0.21 to 0.25, p99 2.0 to 2.3 |
| snow 0.6 | 0.07 to 0.10, p99 1.0 to 1.9 | 0.09 to 0.10, p99 2.0 |

The weather adds no frame-to-frame change (wet and white ground hide some of the dry ground's own).

## GPU

Median GPU ms per pass over 60 frames after 400 (`VEACH_GPU_TIMINGS=60,400` through `tools/scripts/bench.sh`), release,
M5 Max, 2560 x 1440 at 75 %, on a machine shared with two other engineers' builds: approximate. "Off" is the same
build with the ground's weather, the rain haze and lightning turned off.

| | storm bookmark, off (load 8.2 to 12.0) | on (load 6.6 to 8.2) | forced thunderstorm, off (load 13.4 to 16.7) | on (load 12.0 to 14.9) |
|---|---|---|---|---|
| shade | 3.22 | 2.36 | 3.51 | 3.16 |
| clouds: march | 0.36 | 0.24 | 4.85 | 4.11 |
| aerial perspective | 0.10 | 0.08 | 0.12 | 0.11 |
| particles (rain, splashes, bolts) | | 0.27 | 0.52 | 0.42 |
| the frame | 10.68 | 7.81 | 22.42 | 19.25 |

Every pass moved with the load (the "off" runs ran under more of it and were slower everywhere): the weather's own cost
is below the run-to-run noise here. To be measured on an idle machine in the performance pass (VCH-170).

## Screenshots

| | before | after |
|---|---|---|
| storm bookmark | ![](storm_before.png) | ![](storm_after.png) |
| forced rain | ![](rain_before.png) | ![](rain_after.png) |
| meadow, heavy rain | ![](meadow_before.png) | ![](meadow_after.png) |
| coast, rain | ![](coast_before.png) | ![](coast_after.png) |
| forced thunderstorm | ![](thunderstorm_before.png) | ![](thunderstorm_after.png) |
| storm base, looking up | ![](storm_base_before.png) | ![](storm_base_after.png) |

![snow after 7 s](snow_7s.png) ![snow after 15 s](snow_15s.png) ![snow after 30 s](snow_30s.png)
![lightning](lightning.png) ![storm from 40 km](storm_from_40km.png)
