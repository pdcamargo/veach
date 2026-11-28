# 0110: Canonical water: integer wave phases on the cube-sphere chart, the GPU drawing the same band; a transparent stage and the camera medium

Date: 2026-11-28

## Status

Accepted. Builds phases 0, 2 and 3 of the water, sky and weather plan
([study](../research/water-sky-weather-study.md) section 8) for VCH-155, under the owner's decisions of
[0106](0106-water-and-weather-owner-decisions.md). Amends [0054](0054-terrain-edits-and-water.md) (sea level is a
sphere plus a tide) and implements part of [0060](0060-gpu-driven-visibility-buffer.md)'s contract (the `transparent`
stage, `camera_medium`). Spec: [water](../specs/water/spec.md); findings: [spikes/water](../research/spikes/water/README.md).

## Context

Water is gameplay-critical: ships, water bases and underwater exploration need a surface that the server and every
client compute alike (ADR 0043, 0056), and a drawn sea that never disagrees with it. The owner's Zelo Water already
quantizes wave frequencies to a 1000 s period and keeps a CPU replica of the long band; it lives on a flat world in
f32. Veach has round bodies at s = 0.01 to 1, bodies on rails, a biome system that records a sea level, and a GPU-driven
renderer without a forward stage. The weather core (VCH-154) is being built in parallel.

## Decision

1. **Two layers, one wave function.** `engine/water` (core only, headless: `tools/scripts/check_repo.py` enforces it)
   holds the canonical layer; the renderer draws the same long band from data it is handed (`render::OceanFrame`,
   filled by `veach/runtime/ocean.hpp`) and never links it.
2. **Integer phases.** Every ω is m × 2π / 1000 s (the owner's quantization); at tick n a wave's phase index is
   (m n) mod 60,000 and its cis comes from one table built with dmath. The spectrum (JONSWAP, Hasselmann spreading,
   Horvath's swell term) is drawn with dmath, its Gaussian draws from `veach::hash(seed, face, cascade, wave index)`.
   The canonical band is the owner's: cascade 0 (500 m patch) whole and cascade 1 (85 m) to 16 cycles, λ >= 5.3 m, on
   128² and 64² grids through a fixed-order radix-2 FFT with dmath twiddles; queries are Catmull-Rom and invert the
   horizontal displacement in 4 fixed-point steps. The GPU evaluates the same sums (a row then a column sum per band,
   the same integer phase reduced exactly in uint32) and samples them with the same Catmull-Rom.
3. **The chart is the body's cube sphere.** Each of the six faces has its own field in arc meters (R × the face's
   angles); along face edges a band of 1.5 km evaluates the faces it touches with smoothstep weights divided by √Σw²,
   which keeps the variance of independent fields (a plain blend calms the sea along every edge). Height is radial.
   Coordinates are taken modulo each patch in double; the GPU gets the camera's chart coordinates modulo each patch
   and adds each vertex's offset in a form without cancellation (atan u - atan u_c = atan((u - u_c) / (1 + u u_c))).
   The per-cell tangent charts the study weighed are not needed: the face chart agrees with the CPU to 0.05 mm at
   s = 1 and shows no seam by eye.
4. **The sea state comes from the wind through buckets.** `water::WindField` is the input the weather core implements
   (`SteadyWind` stands in, set by the toolbox's `WindStub`). The wind is read at a grid of 8 × 8 cells per face each
   tick, quantized to 1 m/s speed buckets and 16 direction buckets in the face's axes; a point's spectrum is bilinear
   over the cells and the buckets. Spectra of one face share their Gaussian draws, so blends are coherent and the sea
   changes continuously as the wind does. The GPU gets at most 8 sea states (`ocean_max_slots`).
5. **Sea level, mask, tides from generation** (`space/ocean.hpp`). Sea level is the planet type's `sea_level` × the
   relief above the radius. The mask is the ground at the centers of 128 × 128 cells per face (`PlanetTerrain::heights`,
   on the job system): below sea level and connected across face edges is ocean when the region is at least 0.2 % of
   the sphere, a smaller region is a basin that stays dry (ADR 0106: nothing floods; lakes come with drainage). Queries
   find water in ocean cells and the cells touching them; the terrain's own depth decides the shoreline on screen.
   Tides are the equilibrium closed form, Σ A P₂(cos θ), with each raiser's direction from the scaled rails and spin
   and its amplitude from the physical masses, radius and distances, × `Universe.tide` (ADR 0106). The still level is
   the sea-level sphere plus the tide (0054's static level, amended).
6. **The transparent stage** (ADR 0060's `transparent`): `RenderFeature::record_transparent` is called by the real-time
   renderer for every feature after opaque shading and before temporal AA, with the frame's radiance, motion,
   visibility and depth as targets and the shade pass's lighting (sky, lights, shadows, exposure). A forward surface
   writes `forward_surface_bit | id` into visibility, so TAA keeps its history like any surface's. A feature whose
   `reads_opaque_copy()` is true gets a copy of the opaque radiance and depth. Sun shadow maps are fitted to the opaque
   depth before the stage; until forward surfaces join their receivers, the water does not read them.
7. **The camera medium** is `RenderView::medium` (air, vacuum, water, interior; the body; the depth below the water).
   Extraction makes a camera with `SealedInterior` `interior`; the toolbox's ocean extractor makes a camera below the
   canonical surface `water`. Nothing reads it yet; underwater rendering will.

## Consequences

- The first sea draws in the planet lab (`scripts/planet_lab_water.luau`, `biomes/seas.planet.json`) at s = 0.01,
  0.1 and 1: GPU 0.25 ms for the grids, 1.07 ms for the surface at 2560 × 1440 on the M5 Max (Catmull-Rom over every
  sea state per vertex: the lever for phase 5). CPU, release: 1.0 ms per sea state's grids per tick, 2.7 µs per height
  query.
- The canonical layer is pinned by a committed hash (water.AC6) on the macOS gate and Windows CI; the GPU's agreement by
  water.AC10 (27-54 µm against a tolerance of 4.9 cm).
- The built-in temperate type's terrain is almost all above its `sea_level` of 0.02: it has no ocean (0 %; 506 basin
  cells). A sea needs a higher level or lower continents: a biome data decision for the dev lead.
- Every grid a query needs is computed for its tick on the calling thread (a few sea states: a few ms per tick in
  release). Parallel keys on the job system and ticks only where bodies float are the follow-ups when buoyancy lands.
- Changing the spectrum, the buckets, the chart or the table is a determinism contract change (ADR 0055).

## Alternatives considered

- **A tangent-plane chart per sim cell** (6,144 charts): smaller distortion, many more seams and blend bands; the face
  chart's precision and look made it unnecessary.
- **A new spectrum per wind change** (the owner's `refresh_spectrum`): the sea jumps. Buckets with shared draws blend.
- **Uploading the CPU's grids to the GPU**: trivially consistent, but the GPU needs its own cascades for the visual band
  and render-time interpolation between ticks; evaluating the same sums is the design phase 5 extends.
- **A separate forward renderer or a feature recorded after the scene renderer**: too late for TAA (water would smear,
  the owner's own pitfall); the stage hook runs inside the real-time renderer before it.
- **Water in the visibility buffer as a material kind**: it would need refraction and transparency later anyway.
