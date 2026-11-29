# Water spike: canonical waves on a sphere (VCH-155 phases 0, 2, 3)

Date: 2026-11-28. Decisions: [ADR 0110](../../../adr/0110-canonical-water-foundations.md); spec:
[water](../../../specs/water/spec.md); plan: [study](../../water-sky-weather-study.md) section 8.

## Question

Can the owner's quantized-frequency waves be made canonical on a round body at any scale, with a cube-face chart, and
can the GPU draw the very same long waves? What does it cost, and how does it look?

## Answers

| | Result |
|---|---|
| Canonical | Heights, velocities and normals at 5 points × 4 ticks (up to tick 2^40) hash to `04233ec8ca19b4f6` in debug and release on macOS (water.AC6); Windows CI checks the same value |
| Phase | (m n) mod 60,000 into a dmath table: tick and tick + k × 60,000 give identical grids (water.AC1) |
| FFT vs exact sum | Equal at grid nodes (< 1e-9 m); Catmull-Rom between them within 3 % of Hs, also 10,000 km from the chart's origin (water.AC2) |
| GPU vs CPU | Worst height difference 27 µm at s = 0.01 and 54 µm at s = 1 over 24 points out to 2 km; horizontal 24 µm and 19 µm; the canonical height over the GPU's displaced point 42 µm and 0.18 mm. Tolerance 1 cm + 1 % Hs = 4.9 cm (water.AC10) |
| Face edges | Variance-keeping blend: weights' squares sum to 1; heights 1 m apart across an edge differ by < 0.5 m in a 3.9 m Hs sea (water.AC3); no seam by eye (06) |
| Wind | 1 m/s and 22.5° buckets, shared draws: height changes < 5 cm per 5 cm/s of wind across a bucket edge (water.AC5). Hs 0.35 m at 4 m/s, 3.9 m at 12 m/s, 6.7 m at 20 m/s |
| CPU, release (M5 Max) | One sea state's grids (128² + 64², three fields) 1.0 ms per tick; the first query of a tick with 4 sea states 4.1 ms; then 2.7 µs a query |
| GPU, M5 Max, 2560 × 1440 | Grids 0.25 ms (rows and columns, both bands, 4-8 sea states); the surface 1.07 ms (256 rings × 192 segments, Catmull-Rom of every sea state per vertex); frame 5.7 ms |
| Mask | 128² cells per face (98,304) from `PlanetTerrain::heights` in 0.2 s on the job system at startup |
| Tides | Same amplitude in meters at s = 0.01 and 1 (water.AC8). The slice's home: star 0.14 m, its moon 39.3 m (0.46 % of home's mass at 10.5 radii; Earth's Moon gives 0.54 m) |

## Findings

1. **The cube-face chart is enough.** At s = 1 a face is 10,000 km across; taking chart meters modulo each patch in
   double and adding each vertex's offset in a cancellation-free form keeps the GPU within 0.05 mm of the CPU. The
   per-cell tangent charts the study weighed (6,144 charts, more seams) are not needed.
2. **The blend must keep the variance.** A plain crossfade of two independent fields is 29 % calmer at the edge; dividing
   the weights by √Σw² removes the calm stripe.
3. **The built-in temperate planet has no sea.** Its `sea_level` 0.02 lies under almost all of its ground (10th
   percentile 277 m above it at s = 0.1): 0 % ocean, 506 dry basin cells. The lab's `lab:seas` type (sea level 0.28 of
   the relief) gives 37 % ocean at every scale. Which way to fix it (raise the level, lower the continents, tie the
   coast biome to the level) is a biome-data decision. Since [ADR 0114](../../../adr/0114-moons-by-formation-and-seas-by-cover.md) the
   temperate type draws a cover of a third to three quarters per body (home: 54.5 % ocean) and altitude is measured
   from the sea ([spikes/seas](../seas/README.md)).
4. **A close moon makes 39 m tides.** Real heights at every scale (ADR 0106) on the slice's home mean a 79 m range
   between bulge and trough; coasts would move kilometers. The creator's multiplier (`Universe.tide`) exists; whether
   the generator should keep moons this close to habitable planets is a question for the dev lead. Since ADR 0114 (S1 v2) moons
   form as real ones do: home's moon is at 53 radii and raises 0.31 m; habitable planets that turn see 0.5 m at the
   median.
5. **Sun shadow maps and forward surfaces.** The cascades are fitted to the opaque depth before the transparent stage
   (receivers: the sea floor), and shaded the water above it in texel stairs (08). The water does not read them until
   forward surfaces join the receivers (VCH-155).
6. **The terrain draws the shoreline.** Water is drawn wherever the mask reaches (ocean cells and their neighbors) and the
   terrain's depth cuts it: no straight mask edges at the coast (05, 06).
7. **Sea states in view.** The first selection (every cell within reach plus a margin) found 14 sea states for 8 slots;
   taking only the cells whose bilinear quads the rings touch keeps it to 2-8.
8. **Cost lever.** The surface's vertex shader is the cost (1.07 ms): phase 5's GPU cascades with hardware filtering and
   the owner's detail-only-where-visible rule replace Catmull-Rom per sea state.

## Screenshots

Planet lab, `lab:seas`, 10 m/s wind toward 60°, 16:00 local time (`scripts/planet_lab_water.luau`; release build, 320
frames so the terrain streams in). A plain shaded surface: no foam, reflections, refraction or swash yet.

| | |
|---|---|
| ![](01_open_sea_6m_s0.1.png) 01: 6 m over the sea, s = 0.1 | ![](02_shore_25m_s0.1.png) 02: 25 m, a coast 5 km off, s = 0.1 |
| ![](03_shore_25m_s0.01.png) 03: the same place at s = 0.01 | ![](04_shore_25m_s1.png) 04: the same place at s = 1 |
| ![](05_coast_3km_s0.1.png) 05: from 3 km: the terrain cuts the shoreline | ![](06_face_edge_s0.1.png) 06: 300 m from a cube-face edge, looking across it |
| ![](07_gale_20ms_s0.1.png) 07: 20 m/s | ![](08_shadow_stairs_before_fix.png) 08: before the fix: sun shadow maps on the water |
