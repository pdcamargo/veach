# Water: the canonical sea

How to give a body a sea, query it, and see it. Design: [ADR 0110](../adr/0110-canonical-water-foundations.md),
[spec](../specs/water/spec.md), the owner's decisions in [ADR 0106](../adr/0106-water-and-weather-owner-decisions.md).
Today: sea level, the ocean mask, tides, the long waves from the wind, height queries, a plain first surface. Not yet:
the visual ocean (foam, reflections, swash), underwater, currents, wakes, buoyancy, lakes (VCH-155), flooding (VCH-164).

## A sea on a planet

A planet type's `sea_level` (a fraction of the body's relief above its radius, [biomes guide](biomes.md)) gives every
body it claims a sea. `UniverseModule` builds it with the body's terrain: the mask from the ground at 128 × 128 cells
per cube face, tides from the rails. The log says how much of the surface is ocean:

```text
space: b1: sea level 531.3 m above the radius, ocean 37.1 % of the surface (36462 cells), 3299 basin cells stay dry;
       the ground's 10th, 50th and 90th percentiles -216, 70, 1097 m above sea level
```

The built-in temperate type (0.02) is nearly dry: its continents stand above that. The planet lab's
`biomes/seas.planet.json` derives one with a third of the ground under water; `scripts/planet_lab_water.luau` puts the
camera on its coast:

```sh
build/release/apps/planet-lab/veach-planet-lab --script scripts/planet_lab_water.luau --window
```

Over a sea `PlanetCamera.altitude` is above the water's still level, and `PlanetLabReadout.sea_m` is the canonical
surface under the camera.

## The wind and the tide

The sea follows `water::WindField` (VCH-154's weather core will provide it). Until then a `WindStub` on the Universe
entity sets one wind everywhere over home: `speed` (m/s) and `heading` (degrees from north, where it blows to).

```lua
universe:set(c.WindStub, { speed = 15, heading = 200 })  -- the sea grows toward it over the next frames
```

Tides keep their physical height in meters at every scale (ADR 0106), timed by the scaled orbits; `Universe.tide`
multiplies them (genesis, like the other Universe settings). A close moon makes large tides: the slice's home has a
moon at 10.5 radii raising a 39 m bulge.

## Queries (C++)

```cpp
const auto& u = veach::services(world).get<veach::space::UniverseWorld>();
if (auto ocean = u.ocean(u.home().index)) {
    if (auto w = ocean->sample(body_fixed_point, u.tick())) {
        // w->height_m above ocean->desc().radius_m: tide and waves; w->normal, w->velocity, w->depth_m
    }
}
```

`sample` and `height_at` are canonical (the same bits on every machine) and give the surface right over the point.
The first query of a tick evolves the grids of the sea states there (about 1 ms each in release); later ones cost a
few microseconds. An engine-only game builds a `water::Ocean` itself from a radius, a wind, a tide and a mask.

## Drawing it

`UniverseModule` registers `render::OceanSurface` and an extractor that fills a `render::OceanFrame` from the sea under
the camera; the surface draws in the transparent stage ([rendering guide](rendering.md#the-transparent-stage-forward-surfaces)).
A game with its own `water::Ocean` does the same with `veach::OceanFrames::build` and `apply_camera_medium`
(`veach/runtime/ocean.hpp`).
