# Water foundations: the canonical sea, the transparent stage, the camera medium

**Status:** Implemented (phases 0, 2 and 3 of the [plan](../../research/water-sky-weather-study.md#8-phased-plan-for-vch-154-and-vch-155))
**Area:** water, render, space
**Owner:** dev lead

## Summary

The sea of a round body as gameplay, physics and the server read it: its height, normal and velocity at any point
and tick, from a mean sea level, the tide, the wind and a mask of where water is, the same bits on every machine
(ADR 0043). The GPU draws the same long waves from the same coefficients, so a ship will float on the water players
see. Built with it: the renderer's transparent stage (forward surfaces with depth, motion and a surface id) and the
camera's medium, which the visual ocean and underwater rendering need. Decisions: [ADR 0110](../../adr/0110-canonical-water-foundations.md).

## Motivation

Water is gameplay-critical (VCH-155, owner 2026-11-28): water bases, ships, underwater exploration. What physics and
the server read must be canonical like terrain (ADR 0056); what is drawn on top must never disagree with it. The study
put a spike on canonical waves on a sphere first, because it carries the most risk.

## Requirements

- The canonical layer MUST be a pure function of the seed, the tick and canonical inputs, computed with `veach::dmath`,
  `veach::hash` and IEEE `+ - * / sqrt` only, and give the same bits on macOS and Windows.
- A wave's phase at a tick MUST be exact for any tick: every ω is a whole multiple of 2π / 1000 s, so the phase is the
  integer (m n) mod 60,000 and its cis comes from one table. No transcendental per step.
- The waves MUST live on the body's cube-sphere chart (six faces, arc meters), with a blend band along face edges that
  keeps the sea's variance; heights are radial, so curvature is exact.
- The sea state MUST follow a wind input (an interface the weather core implements) and change continuously in space
  and time: spectra are bucketed by speed and direction, share their random draws, and blend.
- A height query MUST invert the waves' horizontal displacement, so it is the surface right over the point.
- The GPU MUST evaluate the same canonical band from the same coefficients, chart and integer phases; its displacement
  at fixed points MUST match the CPU's within 1 cm plus 1 % of the significant wave height, at s = 0.01 and s = 1.
- Sea level MUST come from the planet type (`sea_level`, ADR 0103); the ocean mask from the body's ground below it,
  connected across face edges; a cut-off basin below sea level stays dry (ADR 0106: nothing floods).
- Tides MUST keep real heights in meters at every scale, timed by the scaled orbits and spin, times a creator
  multiplier (ADR 0106).
- The renderer MUST offer a transparent stage before temporal AA where forward surfaces write depth, motion and a
  surface id, read the lighting the shade pass uses, and MAY read a copy of the opaque image and depth.
- Each view MUST carry its camera's medium (air, vacuum, water, interior); a sealed interior stays dry.

## API sketch

```cpp
// engine/water (canonical, headless): veach/water/waves.hpp, veach/water/ocean.hpp
water::Ocean ocean({.radius_m = r, .waves = {.seed = s, .gravity = g}, .wind = wind, .tide = tide, .mask = mask});
std::optional<water::WaterSample> w = ocean.sample(body_fixed_point, tick);  // height_m, normal, velocity, depth_m
class water::WindField { virtual math::dvec3 wind_at(const math::dvec3& body_fixed, std::int64_t tick) const = 0; };

// engine/render: veach/render/renderer.hpp, veach/render/ocean.hpp
virtual void RenderFeature::record_transparent(RenderGraph&, const FrameContext&, const TransparentStage&);
virtual bool RenderFeature::reads_opaque_copy() const;
RenderView::medium;      // CameraMedium {kind, body, depth_m}
struct SealedInterior;   // on a camera: its medium stays `interior`
render::OceanFrame;      // what an extractor hands render::OceanSurface

// engine/runtime: veach/runtime/ocean.hpp
OceanFrames::build(ocean, view);                // the OceanFrame of a water::Ocean seen by a camera
apply_camera_medium(ocean, camera, tick, body, medium);

// space: veach/space/ocean.hpp, universe.hpp
space::body_ocean(system, body, terrain, wind, settings);  // sea level, mask, OrbitalTide
UniverseWorld::ocean(body); UniverseWorld::set_wind(body, wind);
Universe.tide;   // the creator's tide multiplier
WindStub;        // the stand-in wind until VCH-154 (Scriptable, on the Universe entity)
```

## Acceptance criteria

- **water.AC1** — A wave's phase is an exact integer index, periodic in 60,000 ticks; spectra follow the wind (more
  wind, higher sea, longer peak) and share their Gaussian draws across sea states of a face.
- **water.AC2** — The FFT grids equal the wave-by-wave sum at grid nodes and are within 3 % of the significant height
  between them, also 10,000 km from the chart's origin.
- **water.AC3** — The chart blends faces with weights whose squares sum to 1, continuously; three faces at a corner;
  the surface is continuous across a face edge.
- **water.AC4** — The height over a point inverts the forward displacement (within 5 mm).
- **water.AC5** — The sea changes continuously as the wind crosses a bucket; a calm sea is flat.
- **water.AC6** — Heights, velocities and normals at fixed points and ticks hash to a committed value on macOS and
  Windows.
- **water.AC7** — The CPU cost of a tick's grids and of a query is measured.
- **water.AC8** — The equilibrium tide's closed form; tides from the rails have the same amplitude at s = 0.01 and
  s = 1, scale with the creator's multiplier, and average to zero over the sphere.
- **water.AC9** — The mask: below sea level and connected is ocean, cut off is a dry basin, queries find water only
  where the mask reaches; sea level and the mask come from a planet type and its terrain.
- **water.AC10** — The GPU's displacement at fixed points matches the CPU's within 1 cm + 1 % of Hs at s = 0.01 and 1.
- **water.AC11** — The camera's medium is water under the canonical surface; a sealed interior stays `interior`.
- **water.AC12** — A forward surface in the transparent stage is depth-tested against the opaque scene, writes its
  surface id, and a feature that asks gets the opaque copy.

## Out of scope

The visual ocean (short waves, foam, whitecaps, reflections, refraction, swash and surf, far BRDF: phase 5), underwater
rendering (phase 6), the query API's currents, canonical wakes and buoyancy (phase 4), lakes and rivers (drainage),
flooding (VCH-164), the weather core's wind (VCH-154), sun shadow maps on forward surfaces. All VCH-155 unless noted.

The owner's quality bar for the visual phases (2026-11-28, Unreal's water as the reference), recorded here so phase 5
starts from it: no straight lines and no dead water; a natural land-to-water transition (wet sand, shallow tint, depth
fade); waves running up and back on beaches (swash) with foam; water color from where it is (depth, the bottom, what it
reflects, sediment, the surroundings).

## Open questions

None for this phase. Decisions for the owner are in the summary of the commit series (VCH-155).

## Links

- ADRs: [0110](../../adr/0110-canonical-water-foundations.md), [0106](../../adr/0106-water-and-weather-owner-decisions.md),
  [0060](../../adr/0060-gpu-driven-visibility-buffer.md), [0054](../../adr/0054-terrain-edits-and-water.md),
  [0103](../../adr/0103-biomes-and-terrain-features.md)
- Backlog: VCH-155 (and VCH-154, VCH-164)
- Guides: [water](../../guides/water.md), [rendering](../../guides/rendering.md)
- Findings: [spikes/water](../../research/spikes/water/README.md)
