# The canonical weather: findings (VCH-154 phase 1)

Date: 2026-11-28. Spec: [weather](../../specs/weather/spec.md), [ADR 0112](../../adr/0112-canonical-weather.md),
[guide](../../guides/weather.md).

## What the slice system's bodies get

The slice's system (seed 42, `S:1000400100008000`) has seven bodies with air. Their weather constants, from their
records (s = 0.01; the band count and the system sizes are the same at every scale):

| Body | Air | Condenses | Day | Cells per hemisphere (Hadley edge) | Surface wind scale | What falls |
|---|---|---|---|---|---|---|
| b1 (home) | N2/O2, 0.93 bar, 1.14 kg/m³ | water | 35.3 h | 2 (44°) | 7.1 m/s | rain, sleet, snow; tropical cyclones form |
| b2 | N2/O2, 0.84 bar | water | 45.1 h | 1 (67°) | 2.1 m/s, a 45 m/s superrotating jet | rain and snow |
| b3 | CO2, 587 Pa, 0.019 kg/m³ | CO2 frost | 35.5 h | 4 (25°) | 14 m/s (thin air blows harder) | CO2 snow, dust storms above 20 m/s |
| b4 | CO2, 3.3 kPa | CO2 frost | 47.0 h | 4 (26°) | 10 m/s | CO2 snow, dust |
| b5 | N2/CH4, 3.4 bar, 9.9 kg/m³ | methane | 47.7 h | 2 (41°) | 2.5 m/s (dense air barely moves) | methane rain and snow |
| b6 | N2/CH4, 3.5 bar | methane | 12.4 h | 7 (11°) | 2.3 m/s | methane rain |
| b8 | N2/CH4, 7.2 bar, 39 kg/m³ | methane | 15.0 h | 7 (7°) | 1.2 m/s | methane drizzle |

On the home planet over a sample of cells: a third to half of the sky clouded, rain over about 13 % of the cells at a
time, thunderstorms in under 1 %, gales rare; winds at 10 m up to 17 m/s in the strongest lows.

## From orbit (the planet lab's overlay)

`veach-planet-lab --script scripts/planet_lab_weather.luau`, the slice planet at s = 0.1, 30° N, 1,600 km up, the sun
held at 11:00 under the camera.

- [overlay_all.png](overlay_all.png): every layer. The trade easterlies across the tropics (cyan, about 5 m/s), the
  westerlies poleward of 45° in the north (the planet has two cells per hemisphere), rain belts (blue) along the
  thermal equator, which the season has moved south, with thunderstorm cells (magenta), and lows (red) and a high
  (blue) at their centers in the north.
- [overlay_cyclone.png](overlay_cyclone.png): the same planet 140 hours later over 20° S, 104° W: a tropical cyclone
  (magenta center) at 28 m/s, turning clockwise as southern lows do, with its rain and storm cells; the trades north
  of it and the westerlies south of it (`weather_hours = 140`; found with `weather_systems` from Luau).
- [overlay_pressure.png](overlay_pressure.png): the pressure anomaly per sim cell, 3.5 hPa and more (light) and 8 hPa
  and more (strong): a deep extratropical low in the north. The semi-permanent belts (±2.8 hPa) stay under the first
  bin, so the moving systems read on their own.
- [overlay_precipitation.png](overlay_precipitation.png): the southern hemisphere's day side: scattered afternoon
  showers and thunderstorm cells (magenta) where the planet is warm and wet.

The overlay is a debug view (a runtime mesh of colored patches and arrows over the planet, under the atmosphere's
haze); the weather's look (clouds, rain, dust) comes in later phases.

## Cost (debug build, M5 Max)

| What | Time |
|---|---|
| A tick's systems (`at`) | 0.06-0.09 ms |
| One air sample (what flight reads each step) | 4-7 µs |
| The climate bake from the biomes (6,144 cells, on the jobs) | 34-78 ms |
| Every sim cell's channels (6,144 samples) | 36-41 ms |

Optimized builds are several times faster. Flight samples one point per step; maps are rebuilt per half hour of game
time.

## Flight

A 20 t craft with C_dA = 8 m² in 10 m/s of wind feels 490 N, 0.025 m/s²: its assist absorbs it with a drift of about
1 cm/s. The slice still lands within its checks (hover between 45 and 55 m, touchdown under 1.5 m/s, within 10 m of the
site) at s = 0.01 and 1, recorded and replayed; its landing and dig hashes moved. Light craft and sails will feel the
same wind more.
