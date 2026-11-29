# Visual ocean (VCH-155 phase 5, the shore of phase 9)

Date: 2026-11-28. Decisions: [ADR 0116](../../../adr/0116-visual-ocean.md); spec:
[visual-ocean](../../../specs/visual-ocean/spec.md); before it: [spikes/water](../water/README.md) (the plain first
surface).

## Question

Can the canonical sea of ADR 0110 look like the owner's bar (Unreal's water: a natural transition between land and
water with no straight lines, waves running up and back on beaches with foam, no dead water, the water's color from
where it is) within the M5 Max budget, without the drawn sea disagreeing with the canonical one?

## Answers

| | Result |
|---|---|
| Canonical band | Unchanged: the GPU's displacement still matches the CPU's within 54 µm (water.AC10), except where waves break (depth < 1.6 × 1.3 Hs), by decision |
| Short waves | Cascade 1 past the canonical square and cascade 2 (λ 0.4 to 5.3 m), from the same draws; at 10 m/s the drawn bands hold 0.020 of Cox and Munk's 0.054 slope variance, the rest is the glint's roughness |
| Shore map | Two 256² squares (1 km, 16 km), the terrain's height field three times (datum, then where the ground is); within 0.1 m of the voxel density's surface at the test point (visual_ocean.AC5); on jobs, the first bake waiting |
| From orbit | Drawn up to 64 radii; the glitter path and the coastline from the mask's interpolated ground (08) |
| GPU, M5 Max, 2560 × 1440 | Approximate: measured through `tools/scripts/bench.sh` under a 1-minute load of 18 to 31 (other agents' builds and GPU runs; the lock gave up waiting for a quiet machine), median of 300 frames. All water (every `ocean:` pass, the surface and the opaque copy): beach from 20 m 3.45 ms, open sea 3 m/s 2.96 ms, 20 m/s 3.95 ms, from 2,000 km 2.33 ms; the surface pass 2.36, 2.09, 2.75, 1.24 ms; the vertices 0.27 to 0.37 ms; the visual band's rows 0.24 to 0.27 ms. Taken before the per-pixel slopes moved into the local sea's grids and the rings became an indexed draw (commit `perf(render)`), not yet re-measured: over the 1.5 ms target, see Not yet |

## Findings

1. **Thin water is the transition.** Refraction of the opaque image attenuated by the path and the bottom's depth
   makes the last meters of water transparent: no line is drawn at the coast; the shallows turn turquoise over sand on
   their own (02, 03, 14). The last 12 cm fade into wet ground so a flat beach's facets never print a waterline.
2. **The terrain's height field is 3D.** Read once at the datum, `PlanetTerrain::heights` was 10 to 20 m off on coasts
   (the surface sits elsewhere in the 3D field); three reads converge to within decimeters of the drawn surface.
3. **Nothing on the beach may depend on the grid.** A swash factor that depended on the waves at each vertex, a
   discard per triangle, the surf's crests sampled by vertices too sparse for them: each printed the polar grid's
   quads as stairs along the shore. Every factor now depends on the ground alone, the beach is blended by the
   vertices' factor, and surf amplitude needs ten vertices a wavelength.
4. **From altitude the long waves need the fragment shader.** With rings tens of meters apart the vertices can carry
   only the longest waves; the sea went glassy from 400 m. Sampling the local sea's canonical grids per pixel where
   the vertices cannot brings it back (13).
5. **Swash belongs near the shoreline.** By height alone the swash flooded hollows inland and the whole of flat
   shelves; the shore map's signed distance limits it to its excursion up the beach, and only the 1 km level draws it.
6. **Coasts from orbit follow the mask's ground.** Far terrain is coarser than its coasts and sinks under the water,
   so the sea's edge showed the mask's 7.8 km cells as steps; interpolating the mask's ground where a pixel covers
   more than 200 m draws smooth coasts (08).
7. **The weather's wind varies the sea** (12), and with it the number of sea states: from orbit the rings touched every
   cell of the hemisphere, 249 sea states, each drawing its spectra (the slice's tests timed out in debug). Waves now
   come only from cells near the footpoint (8 km or a camera height; above 30 km the footpoint's alone), and the
   camera's medium skips the canonical query when the camera is 30 m or more above the water. Near a coast a varied
   wind still brings up to 20 into view; the GPU draws the 8 heaviest.

## Not yet

- **GPU budget**: the measured 3 to 4 ms (under load) is over ADR 0105's ~1.5 ms. Measure again on a quiet machine
  after the perf commit; the levers left are the visual band's per-slot row sums (precompute the local sea's h0 once),
  the fragment shader's ambient call where the slopes are rough, and fewer rings far away.

- **Underwater** (phase 6): from below the surface is drawn as from above; no fog, Snell's window or waterline.
- **Sun shadows on the water** and **reflections of the land** (SSR): the water mirrors the sky only, so a cliff over
  the sea is not mirrored and the water in its shadow is sunlit (VCH-155).
- **Surf heights** are small: the surf's crests need ten vertices a wavelength, which the rings give only within some
  tens of meters; beyond that the surf is foam and normals only. A finer grid near the shore (a clipmap patch around
  the camera's shore) is the lever.
- **Tides** move the shoreline; the beach biome does not move with them.
- **No terrain-material change**: wet sand is the water's own pass over the opaque copy, so it follows the tide and
  the swash; the static terrain material could not (the seam the task proposed was not needed).

## Screenshots

The slice's home at s = 0.1 with the built-in temperate type (ADR 0115's seas), real tides, a 10 m/s steady wind
(`WindStub`, heading 60) unless said, 11:00 local time; release build, 2560 × 1440, 320 frames (`veach-planet-lab
--headless`, `scripts/planet_lab_water.luau` with its `PlanetCamera` set as given: latitude, longitude, altitude,
heading, pitch).

| | |
|---|---|
| ![](01_beach_2m.png) 01: a beach from 2 m (-34.0792, 43.8, 2, 0, -1) | ![](02_beach_20m.png) 02: from 20 m (-34.081, 43.8, 20, 0, -5) |
| ![](03_beach_200m.png) 03: from 200 m (-34.087, 43.8, 200, 0, -10) | ![](14_seas_coast_3km.png) 14: a coast from 3 km (-34.8, 43.9, 3000, 45, -22) |
| ![](05_open_calm.png) 05: open sea toward the sun, 3 m/s (-34.72, 44.25, 6, 0, -5) | ![](06_open_gale.png) 06: the same at 20 m/s |
| ![](07_steep_coast.png) 07: a steeper coast (-33.99, 43.8, 20, 0, -6) | ![](08_orbit_glint.png) 08: from 2,000 km (30, -60, 2000000, 0, -90) |
| ![](09_sunset.png) 09: 17:42, toward the sun (-34.081, 43.8, 20, 270, -3) | ![](10_open_s0.01.png) 10: open sea at s = 0.01 (as 05, 10 m/s) |
| ![](11_open_s1.png) 11: open sea at s = 1 (as 05, 10 m/s) | ![](12_weather_wind.png) 12: the weather's wind, no WindStub (as 02) |
| ![](13_seas_coast_400m.png) 13: ADR 0115's coast from 400 m (its 03), now with the visual ocean: the shelves are under water (-34.76, 43.945, 400, 45, -10) | |
